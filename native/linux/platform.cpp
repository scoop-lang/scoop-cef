#include "platform.h"
#include "page.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <unistd.h>

namespace {
bool Enabled(const char *name, const char *value = "1") {
  const char *setting = std::getenv(name);
  return setting && !std::strcmp(setting, value);
}
} // namespace

bool PlatformSupportsSharedTextures() {
#ifdef SC_CEF_DEFERRED
  // Auto can pick Vulkan. Only enable dma-buf when the caller requests the
  // EGL/GLES renderer that can import those planes.
  return Enabled("SCOOP_RENDERER", "gles");
#else
  return false;
#endif
}

void ConfigurePlatform(CefRefPtr<CefCommandLine> command, bool ui) {
  if (Enabled("SCOOP_CEF_TEST"))
    command->AppendSwitchWithValue("password-store", "basic");
  if (!ui) {
    command->AppendSwitchWithValue("ozone-platform", "headless");
    command->AppendSwitch("disable-gpu");
  } else {
    // Scoop's window host uses GTK 4. Avoid loading GTK 3 in the same process.
    command->AppendSwitchWithValue("gtk-version", "4");
    command->AppendSwitchWithValue("ozone-platform",
                                   std::getenv("SCOOP_WINDOW_BACKEND"));
  }
}

bool InitializePlatform(CefSettings &settings, CefRefPtr<CefApp> app, bool ui) {
  std::error_code error;
  const auto path = std::filesystem::read_symlink("/proc/self/exe", error);
  const auto helper = path.parent_path() / "cef-helper";
  if (error || access(helper.c_str(), X_OK) != 0) {
    SetError("Expected executable cef-helper beside the application");
    return false;
  }
  CefString(&settings.browser_subprocess_path) = helper.string();
  if (ui) {
    // Match scoop.window's default before Chromium probes the desktop. Its
    // probe can set WAYLAND_DISPLAY=wayland-0 even for an X11-only process.
    auto backend = std::getenv("SCOOP_WINDOW_BACKEND");
    if (!backend || !*backend) {
      if (setenv("SCOOP_WINDOW_BACKEND",
                 std::getenv("WAYLAND_DISPLAY") ? "wayland" : "x11", 1)) {
        SetError("Cannot select the GTK display backend");
        return false;
      }
    } else if (std::strcmp(backend, "x11") && std::strcmp(backend, "wayland")) {
      SetError("SCOOP_WINDOW_BACKEND must be x11 or wayland");
      return false;
    }
  }
  // Restricted CI environments can explicitly opt out only for local tests.
  settings.no_sandbox =
      Enabled("SCOOP_CEF_TEST") && Enabled("SCOOP_CEF_NO_SANDBOX");
  auto name = path.string();
  char *argv[] = {name.data(), nullptr};
  if (!CefInitialize(CefMainArgs(1, argv), settings, app, nullptr)) {
    SetError("CefInitialize failed (exit code " +
             std::to_string(CefGetExitCode()) + ")");
    return false;
  }
  return true;
}
