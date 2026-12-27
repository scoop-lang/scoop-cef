#include "include/cef_app.h"

#include <cstdlib>
#include <cstring>

int main(int argc, char **argv) {
#ifdef SC_CEF_DEFERRED
  // Intel CCS adds an auxiliary dma-buf plane on Wayland. Chromium 158's
  // VideoFrame expects exactly one plane for BGRA and rejects the frame before
  // CEF can export it. Scope the Mesa option to CEF helpers and respect user
  // overrides.
  const auto *backend = std::getenv("SCOOP_WINDOW_BACKEND");
  const auto *renderer = std::getenv("SCOOP_RENDERER");
  if (backend && !std::strcmp(backend, "wayland") && renderer &&
      !std::strcmp(renderer, "gles"))
    setenv("INTEL_DEBUG", "noccs", 0);
#endif
  return CefExecuteProcess(CefMainArgs(argc, argv), nullptr, nullptr);
}
