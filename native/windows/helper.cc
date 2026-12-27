#include "include/cef_sandbox_win.h"
#include "scoop_app.h"
#include <cstdio>
#include <shellapi.h>
#include <string>
#include <vector>

extern "C" __declspec(dllimport) int sc_windows_dispatch(void *info);

namespace {
struct Arguments {
  int64_t count;
  const char *const *values;
};

// Read Unicode arguments from the process command line, including argv[0].
// The narrow CRT argv passed by bootstrapc uses the machine's active code page.
int RunApplication() {
  HMODULE module = LoadLibraryExW(L"scoop_app.dll", nullptr,
                                  LOAD_LIBRARY_SEARCH_APPLICATION_DIR |
                                      LOAD_LIBRARY_SEARCH_SYSTEM32);
  auto init = module ? reinterpret_cast<decltype(&scoop_app_init)>(
                           GetProcAddress(module, "scoop_app_init"))
                     : nullptr;
  if (!init) {
    std::fprintf(stderr, "Cannot load scoop_app.dll (Win32 error %lu)\n",
                 GetLastError());
    return 1;
  }
  int count = 0;
  auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
  if (!argv)
    return 1;
  std::vector<std::string> arguments(count);
  std::vector<const char *> values;
  for (int i = 0; i < count; ++i) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0,
                                         nullptr, nullptr);
    arguments[i].resize(size);
    if (!size ||
        !WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, arguments[i].data(), size,
                             nullptr, nullptr)) {
      LocalFree(argv);
      return 1;
    }
    values.push_back(arguments[i].c_str());
  }
  LocalFree(argv);
  const Arguments args{count, values.data()};
  ScoopAppError error{};
  int32_t result = 1;
  if (init(&args, &result, &error) != SCOOP_APP_INIT_OK) {
    if (error.length)
      std::fwrite(error.bytes, 1, error.length, stderr);
    std::fputs("\nScoop application initialization failed\n", stderr);
    return 1;
  }
  return result;
}
} // namespace

CEF_BOOTSTRAP_EXPORT int RunConsoleMain(int, char *[], void *sandbox,
                                        cef_version_info_t *) {
  const int result = sc_windows_dispatch(sandbox);
  return result < 0 ? RunApplication() : result;
}
