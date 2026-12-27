#include "include/cef_app.h"
#include "include/cef_application_mac.h"
#include "include/wrapper/cef_library_loader.h"
#include "page.h"
#import <Cocoa/Cocoa.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <unordered_map>

// CEF and Scoop both use the main application. Install CEF's event guard
// before the window layer asks AppKit for the singleton.
@interface ScoopCefApplication : NSApplication <CefAppProtocol>
@property(nonatomic, getter=isHandlingSendEvent) BOOL handlingSendEvent;
@end
@implementation ScoopCefApplication
- (void)sendEvent:(NSEvent *)event {
  CefScopedSendingEvent scope;
  [super sendEvent:event];
}
@end

namespace {
using Clock = std::chrono::steady_clock;
int64_t Milliseconds() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             Clock::now().time_since_epoch())
      .count();
}

class App final : public CefApp, public CefBrowserProcessHandler {
public:
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override {
    return this;
  }
  void OnContextInitialized() override { ready = true; }
  void
  OnBeforeCommandLineProcessing(const CefString &,
                                CefRefPtr<CefCommandLine> command) override {
    command->AppendSwitch("no-first-run");
    // Sandboxed helpers cannot write to the browser's profile directory.
    command->AppendSwitchWithValue("enable-logging", "stderr");
    if (const char *test = getenv("SCOOP_CEF_TEST");
        test && !strcmp(test, "1")) {
      command->AppendSwitch("disable-background-networking");
      command->AppendSwitch("disable-component-update");
      command->AppendSwitch("use-mock-keychain");
    }
  }
  void OnScheduleMessagePumpWork(int64_t delay) override {
    // This callback can run on any thread. Never enter Scoop or CEF here.
    const auto due = Milliseconds() + std::clamp<int64_t>(delay, 0, 33);
    auto previous = next.load();
    while (due < previous && !next.compare_exchange_weak(previous, due)) {
    }
    CFRunLoopWakeUp(CFRunLoopGetMain());
  }
  bool ready = false;
  std::atomic<int64_t> next{0};

private:
  IMPLEMENT_REFCOUNTING(App);
};

struct Runtime {
  CefScopedLibraryLoader loader;
  CefRefPtr<App> app;
  NSString *root = nil;
  bool temporary = false;
  bool ui = false;
  bool pumping = false;
  using Context = CefRefPtr<CefRequestContext>;
  std::unordered_map<void *, std::unique_ptr<Context>> contexts;
  std::unordered_map<void *, CefRefPtr<Page>> pages;

  ~Runtime() {
    if (temporary && root)
      [NSFileManager.defaultManager removeItemAtPath:root error:nil];
  }

  bool PrepareProfile(const char *path) {
    NSFileManager *files = NSFileManager.defaultManager;
    temporary = !path || !*path;
    if (temporary) {
      root = [NSTemporaryDirectory()
          stringByAppendingPathComponent:
              [@"scoop-cef-" stringByAppendingString:NSUUID.UUID.UUIDString]];
    } else {
      root = [NSString stringWithUTF8String:path];
      if (!root.isAbsolutePath) {
        SetError("CEF profile root must be an absolute path");
        return false;
      }
    }
    NSError *error = nil;
    if (![files createDirectoryAtPath:root
            withIntermediateDirectories:YES
                             attributes:nil
                                  error:&error]) {
      SetError(error.localizedDescription.UTF8String);
      return false;
    }
    return true;
  }

  int Pump() {
    if (pumping)
      return 1;
    pumping = true;
    app->next = Milliseconds() + 33;
    @autoreleasepool {
      CefDoMessageLoopWork();
      std::erase_if(pages, [](const auto &entry) {
        return entry.second->released && entry.second->closed;
      });
    }
    pumping = false;
    return int(std::clamp<int64_t>(app->next.load() - Milliseconds(), 1, 33));
  }
};

// CEF is initialized only once. Explicit teardown releases all handles before
// unloading libcef, including when closing a page mid-creation.
Runtime *runtime = nullptr;
bool started = false;
thread_local std::string last_error;

bool Active() {
  if (![NSThread isMainThread]) {
    SetError("CEF operations must run on the macOS main thread");
    return false;
  }
  if (!runtime) {
    SetError("CEF is not running");
    return false;
  }
  return true;
}
} // namespace

void SetError(std::string error) { last_error = std::move(error); }

Page *FindPage(void *handle) {
  if (!Active())
    return nullptr;
  auto it = runtime->pages.find(handle);
  if (it == runtime->pages.end()) {
    SetError("Page has been released");
    return nullptr;
  }
  auto *page = it->second.get();
  if (page->closing) {
    SetError(page->fatal_error.empty() ? "Page closed" : page->fatal_error);
    return nullptr;
  }
  return page;
}

extern "C" {
const char *sc_error() { return last_error.c_str(); }

int32_t sc_initialize(const char *root, int32_t ui) {
  @autoreleasepool {
    if (![NSThread isMainThread] || started) {
      SetError("Initialize CEF once, on the main thread");
      return 0;
    }
    auto state = std::make_unique<Runtime>();
    if (!state->PrepareProfile(root))
      return 0;
    if (!state->loader.LoadInMain()) {
      SetError(
          "CEF framework not found in the application's Contents/Frameworks");
      return 0;
    }
    [ScoopCefApplication sharedApplication];
    if (![NSApp isKindOfClass:ScoopCefApplication.class]) {
      SetError("Call CefRuntime.start before creating the AppKit application");
      return 0;
    }
    state->ui = ui != 0;
    if (!ui)
      [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    std::string path =
        NSBundle.mainBundle.executablePath.fileSystemRepresentation;
    char *args[] = {path.data(), nullptr};
    CefSettings settings;
    settings.windowless_rendering_enabled = true;
    settings.external_message_pump = true;
    settings.command_line_args_disabled = true;
    CefString(&settings.root_cache_path) = state->root.fileSystemRepresentation;
    // The CLI reserves stdout for JSON. Keep Chromium diagnostics opt-in
    // while CEF still reports fatal errors and the bridge propagates failures.
    const char *log = getenv("SCOOP_CEF_LOG");
    settings.log_severity =
        (log && !strcmp(log, "1")) ? LOGSEVERITY_WARNING : LOGSEVERITY_DISABLE;
    state->app = new App;
    started = true;
    if (!CefInitialize(CefMainArgs(1, args), settings, state->app, nullptr)) {
      SetError("CefInitialize failed (exit code " +
               std::to_string(CefGetExitCode()) + ")");
      return 0;
    }
    runtime = state.release();
    auto deadline = Clock::now() + std::chrono::seconds(30);
    while (!runtime->app->ready) {
      if (Clock::now() >= deadline) {
        sc_shutdown();
        SetError("Timed out initializing the CEF browser context");
        return 0;
      }
      runtime->Pump();
      if (!runtime->app->ready)
        [NSThread sleepForTimeInterval:0.001];
    }
    return 1;
  }
}

int32_t sc_pump() { return Active() ? runtime->Pump() : -1; }

void *sc_context_create(const char *name) {
  if (!Active())
    return nullptr;
  @autoreleasepool {
    CefRequestContextSettings settings;
    if (name && *name) {
      NSString *component = [NSString stringWithUTF8String:name];
      if (!component || [component containsString:@"/"] ||
          [component isEqualToString:@".."] ||
          [component isEqualToString:@"."]) {
        SetError("Use a single profile directory name");
        return nullptr;
      }
      CefString(&settings.cache_path) =
          [runtime->root stringByAppendingPathComponent:component]
              .fileSystemRepresentation;
    }
    auto context = CefRequestContext::CreateContext(settings, nullptr);
    if (!context) {
      SetError("Could not create CEF request context");
      return nullptr;
    }
    auto value = std::make_unique<Runtime::Context>(context);
    auto *handle = value.get();
    runtime->contexts.emplace(handle, std::move(value));
    return handle;
  }
}

void sc_context_release(void *context) {
  if (Active())
    runtime->contexts.erase(context);
}

void *sc_page_create(void *context, int32_t width, int32_t height, float scale,
                     int32_t accelerated) {
  if (!Active())
    return nullptr;
  auto it = runtime->contexts.find(context);
  if (it == runtime->contexts.end() || !ValidSize(width, height, scale)) {
    SetError("Invalid browser context or viewport");
    return nullptr;
  }
  @autoreleasepool {
    CefWindowInfo window;
    window.SetAsWindowless(nullptr);
    window.shared_texture_enabled = runtime->ui && accelerated;
    CefBrowserSettings settings;
    settings.windowless_frame_rate = 60;
    CefRefPtr<Page> page =
        new Page(new Surface(width, height, scale, runtime->ui));
    page->focused = !runtime->ui;
    if (!CefBrowserHost::CreateBrowser(window, page, "about:blank", settings,
                                       nullptr, *it->second)) {
      SetError("Could not create an offscreen browser");
      return nullptr;
    }
    runtime->pages.emplace(page.get(), page);
    return page.get();
  }
}

void sc_page_close(void *handle) {
  if (!Active())
    return;
  auto it = runtime->pages.find(handle);
  if (it == runtime->pages.end())
    return;
  it->second->released = true;
  it->second->Close();
}

int32_t sc_shutdown() {
  if (!Active())
    return 0;
  if (runtime->pumping) {
    SetError("Cannot shut down CEF during a message pump callback");
    return 0;
  }
  @autoreleasepool {
    for (auto &[id, page] : runtime->pages) {
      page->released = true;
      page->Close();
    }
    runtime->contexts.clear();
    auto deadline = Clock::now() + std::chrono::seconds(15);
    while (!runtime->pages.empty() || Surface::HasDeferredFrames()) {
      if (Clock::now() >= deadline) {
        SetError(
            "Timed out waiting for browsers or imported GPU frames to close");
        return 0;
      }
      runtime->Pump();
      [NSThread sleepForTimeInterval:0.001];
    }
    // Let tasks posted by the final frame destructors run on the CEF UI thread.
    runtime->Pump();
    CefShutdown();
    delete runtime;
    runtime = nullptr;
    return 1;
  }
}
}
