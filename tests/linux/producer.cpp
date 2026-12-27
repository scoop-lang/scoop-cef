// Synthetic CEF producer, real EGL dma-buf export/import and GL reads.
#include "surface.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <libdrm/drm_fourcc.h>
#include <thread>
#include <unistd.h>
#include <vector>

extern "C" void sc_collect_frames(const void *display);

void SetError(std::string reason) {
  std::fprintf(stderr, "%s\n", reason.c_str());
  std::abort();
}

namespace {
void Check(bool ok, const char *reason) {
  if (!ok)
    SetError(reason);
}

std::atomic<int> returned, skipped, early;
CefRefPtr<Surface> surface;
constexpr int kSize = 128;
using Pixel = std::array<uint8_t, 4>;

class Frame final : public CefAcceleratedPaintFrame {
public:
  explicit Frame(EGLDisplay display, int index)
      : display_(display), index_(index) {
    auto query = reinterpret_cast<PFNEGLEXPORTDMABUFIMAGEQUERYMESAPROC>(
        eglGetProcAddress("eglExportDMABUFImageQueryMESA"));
    auto export_fd = reinterpret_cast<PFNEGLEXPORTDMABUFIMAGEMESAPROC>(
        eglGetProcAddress("eglExportDMABUFImageMESA"));
    Check(query && export_fd, "EGL_MESA_image_dma_buf_export is required");

    std::vector<Pixel> pixels(kSize * kSize);
    for (int y = 4; y < 124; ++y)
      for (int x = 2; x < 126; ++x)
        pixels[y * kSize + x] = Pixel{uint8_t(index), 100, 192, 255};
    GLuint source = 0;
    glGenTextures(1, &source);
    glBindTexture(GL_TEXTURE_2D, source);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kSize, kSize, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, pixels.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    EGLAttrib attrs[]{EGL_IMAGE_PRESERVED, EGL_TRUE, EGL_NONE};
    auto image = eglCreateImage(
        display, eglGetCurrentContext(), EGL_GL_TEXTURE_2D,
        reinterpret_cast<EGLClientBuffer>(uintptr_t(source)), attrs);
    Check(image != EGL_NO_IMAGE, "Cannot export producer GL texture");
    int format = 0, count = 0;
    EGLuint64KHR modifiers[kAcceleratedPaintMaxPlanes]{};
    Check(query(display, image, &format, &count, modifiers) && count > 0 &&
              count <= kAcceleratedPaintMaxPlanes,
          "Cannot query exported dma-buf planes");
    Check(format == DRM_FORMAT_ABGR8888 || format == DRM_FORMAT_ARGB8888,
          "Unsupported exported dma-buf format");
    info.format = format == DRM_FORMAT_ABGR8888 ? CEF_COLOR_TYPE_RGBA_8888
                                                : CEF_COLOR_TYPE_BGRA_8888;
    info.extra.coded_size = {kSize, kSize};
    info.extra.visible_rect = {2, 4, 124, 120};
    info.modifier = modifiers[0];
    info.plane_count = count;
    int fds[kAcceleratedPaintMaxPlanes]{};
    EGLint strides[kAcceleratedPaintMaxPlanes]{},
        offsets[kAcceleratedPaintMaxPlanes]{};
    Check(export_fd(display, image, fds, strides, offsets),
          "Cannot export dma-buf FDs");
    for (int i = 0; i < count; ++i) {
      info.planes[i].fd = fds[i];
      info.planes[i].stride = strides[i];
      info.planes[i].offset = offsets[i];
    }
    eglDestroyImage(display, image);
    glDeleteTextures(1, &source);
    if (index > 0) {
      ready_ = eglCreateSync(display_, EGL_SYNC_FENCE, nullptr);
      Check(ready_ != EGL_NO_SYNC, "Cannot fence producer writes");
    }
    glFlush();
  }
  ~Frame() override {
    for (int i = 0; i < info.plane_count; ++i)
      close(info.planes[i].fd);
    if (index_ > 0) {
      // A producer fence is a lower bound on the GPU work covered by Skia.
      // Inspect it without waiting, including when release is off-thread.
      if (eglClientWaitSync(display_, ready_, 0, 0) != EGL_CONDITION_SATISFIED)
        ++early;
      eglDestroySync(display_, ready_);
      ++returned;
    } else if (index_ == 0) {
      ++skipped;
    }
  }
  CefAcceleratedPaintInfo info;

private:
  const EGLDisplay display_;
  const int index_;
  EGLSync ready_ = EGL_NO_SYNC;
  IMPLEMENT_REFCOUNTING(Frame);
};

void Publish(EGLDisplay display, CefRenderHandler::PaintElementType type,
             int index) {
  CefRefPtr<Frame> frame = new Frame(display, index);
  Check(surface->OnAcceleratedPaintWithFrame(nullptr, type, {}, frame->info,
                                             frame),
        "Deferred frame was not accepted");
}

// Check the release path when Skia uses a thread without a current GL context.
void CheckCleanupThread(EGLDisplay display) {
  Publish(display, PET_VIEW, -1);
  auto view = surface->Acquire(false, display);
  Check(view.texture && sc_frame_shared(view.owner.payload),
        "Missing cleanup test texture");
  auto texture = GLuint(reinterpret_cast<uintptr_t>(view.texture));
  view.owner.retain(view.owner.payload);
  sc_frame_release(view.owner.payload);
  surface->SetVisible(false);
  Check(Surface::HasDeferredFrames(),
        "Frame was returned before the import owner released it");
  std::thread([&] { view.owner.release(view.owner.payload, 0); }).join();
  Check(!Surface::HasDeferredFrames(), "Frame still retained after callback");
  sc_collect_frames(display);
  Check(!glIsTexture(texture), "GL name not retired on its original context");
}
} // namespace

extern "C" void test_block() {
  surface = new Surface(kSize, kSize, 1.0f, true);
}

extern "C" ScFrame test_take(int index) {
  auto display = eglGetCurrentDisplay();
  Check(display && eglGetCurrentContext(), "GLES context must be current");
  if (index == 1) {
    std::fprintf(stderr, "GLES renderer %s\n", glGetString(GL_RENDERER));
    CheckCleanupThread(display);
  }
  const auto type = index % 2 ? PET_VIEW : PET_POPUP;
  surface->SetVisible(true);
  Publish(display, type, 0);
  Publish(display, type, index);
  auto view = surface->Acquire(type == PET_POPUP, display);
  Check(view.texture && view.format == GL_RGBA8 && !view.pixels &&
            sc_frame_shared(view.owner.payload),
        "Expected an imported GLES texture");
  const auto r = sc_frame_visible(view.owner.payload);
  Check(view.width == kSize && view.height == kSize && r.x == 2 && r.y == 4 &&
            r.width == 124 && r.height == 120,
        "Unexpected texture bounds");
  surface->SetVisible(false);
  return view;
}

extern "C" int test_progress(int stage) {
  std::fprintf(stderr, "stage=%d returned=%d skipped=%d early=%d\n", stage,
               returned.load(), skipped.load(), early.load());
  if (stage == 2)
    surface = nullptr;
  return early == 0 && skipped == (stage == 0 ? 3 : 64) &&
         (stage != 2 || (returned == 64 && !Surface::HasDeferredFrames()));
}
