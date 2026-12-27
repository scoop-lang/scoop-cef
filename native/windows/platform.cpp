#include "platform.h"
#include "page.h"

namespace {
void *sandbox = nullptr;
DWORD owner = 0;
} // namespace

// bootstrapc.exe supplies the sandbox to every process. Dispatch subprocesses
// before loading the Scoop runtime, whose entry point only runs in the browser.
extern "C" __declspec(dllexport) int sc_windows_dispatch(void *info) {
  if (!info)
    return 1;
  const int result =
      CefExecuteProcess(CefMainArgs(GetModuleHandleW(nullptr)), nullptr, info);
  if (result < 0) {
    sandbox = info;
    owner = GetCurrentThreadId();
  }
  return result;
}

bool InitializePlatform(CefSettings &settings, CefRefPtr<CefApp> app, bool) {
  if (!sandbox || GetCurrentThreadId() != owner) {
    SetError("Start CEF on the Windows bootstrap main thread");
    return false;
  }
  if (!CefInitialize(CefMainArgs(GetModuleHandleW(nullptr)), settings, app,
                     sandbox)) {
    SetError("CefInitialize failed (exit code " +
             std::to_string(CefGetExitCode()) + ")");
    return false;
  }
  return true;
}

void ConfigurePlatform(CefRefPtr<CefCommandLine> command, bool ui) {
  if (ui)
    command->AppendSwitchWithValue("use-angle", "d3d11");
}
