#include "page.h"
#include "paint.h"
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <mutex>
#include <unordered_map>
#ifdef SC_CEF_DEFERRED
#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>
#include <climits>
#include <libdrm/drm_fourcc.h>
#include <string_view>
#endif

namespace {
// Owner callbacks can run on cleanup threads without a current GL context.
// Queue only the GL object names. GPU completion already permits returning the
// corresponding CEF frame to Viz.
std::mutex texture_mutex;
std::unordered_map<EGLContext, std::vector<GLuint>> retired;
} // namespace

extern "C" void sc_collect_frames(const void *display) {
  const auto context = eglGetCurrentContext();
  if (!context || !display || eglGetCurrentDisplay() != display)
    return;
  std::vector<GLuint> ids;
  {
    std::lock_guard lock(texture_mutex);
    auto it = retired.find(context);
    if (it == retired.end())
      return;
    ids = std::move(it->second);
    retired.erase(it);
  }
  glDeleteTextures(static_cast<GLsizei>(ids.size()), ids.data());
}

void Surface::OnAcceleratedPaint(CefRefPtr<CefBrowser>, PaintElementType,
                                 const RectList &,
                                 const CefAcceleratedPaintInfo &) {
  // Stock builds request OnPaint instead. The fd in this callback would be
  // recycled by CEF before Scoop can sample the resulting texture.
  SetError("CEF dma-buf imports require deferred frame ownership");
}

#ifdef SC_CEF_DEFERRED
namespace {
class TexturePaint final : public Paint {
public:
  TexturePaint(int width, int height, GLuint texture)
      : Paint(width, height), context_(eglGetCurrentContext()),
        texture_(texture) {}
  ~TexturePaint() override {
    if (eglGetCurrentContext() == context_) {
      glDeleteTextures(1, &texture_);
    } else {
      std::lock_guard lock(texture_mutex);
      retired[context_].push_back(texture_);
    }
  }

private:
  const EGLContext context_;
  const GLuint texture_;
};

bool HasExtension(const char *list, std::string_view name) {
  if (!list)
    return false;
  std::string_view names(list);
  while (!names.empty()) {
    auto end = names.find(' ');
    if (names.substr(0, end) == name)
      return true;
    if (end == names.npos)
      break;
    names.remove_prefix(end + 1);
  }
  return false;
}

struct PlaneAttributes {
  EGLint fd, offset, pitch, modifier_low, modifier_high;
};
constexpr PlaneAttributes planes[] = {
    {EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE0_OFFSET_EXT,
     EGL_DMA_BUF_PLANE0_PITCH_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
     EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT},
    {EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT,
     EGL_DMA_BUF_PLANE1_PITCH_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
     EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT},
    {EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE2_OFFSET_EXT,
     EGL_DMA_BUF_PLANE2_PITCH_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT,
     EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT},
    {EGL_DMA_BUF_PLANE3_FD_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT,
     EGL_DMA_BUF_PLANE3_PITCH_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT,
     EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT},
};

GLuint ImportTexture(EGLDisplay display,
                     const cef_accelerated_paint_info_t &info) {
  const auto *extensions = eglQueryString(display, EGL_EXTENSIONS);
  const bool modifiers =
      HasExtension(extensions, "EGL_EXT_image_dma_buf_import_modifiers");
  if (!HasExtension(extensions, "EGL_EXT_image_dma_buf_import") ||
      !HasExtension(reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS)),
                    "GL_OES_EGL_image") ||
      (!modifiers && info.modifier != DRM_FORMAT_MOD_INVALID &&
       info.modifier != DRM_FORMAT_MOD_LINEAR))
    return 0;
  auto create = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(
      eglGetProcAddress("eglCreateImageKHR"));
  auto destroy = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
      eglGetProcAddress("eglDestroyImageKHR"));
  auto bind = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
      eglGetProcAddress("glEGLImageTargetTexture2DOES"));
  if (!create || !destroy || !bind)
    return 0;

  const EGLint format = info.format == CEF_COLOR_TYPE_BGRA_8888
                            ? DRM_FORMAT_ARGB8888
                            : DRM_FORMAT_ABGR8888;
  std::vector<EGLint> attributes = {EGL_WIDTH,
                                    info.extra.coded_size.width,
                                    EGL_HEIGHT,
                                    info.extra.coded_size.height,
                                    EGL_LINUX_DRM_FOURCC_EXT,
                                    format};
  for (int i = 0; i < info.plane_count; ++i) {
    const auto &plane = info.planes[i];
    const auto &key = planes[i];
    if (plane.fd < 0 || plane.offset > INT_MAX || plane.stride == 0 ||
        plane.stride > INT_MAX)
      return 0;
    attributes.insert(attributes.end(),
                      {key.fd, plane.fd, key.offset, EGLint(plane.offset),
                       key.pitch, EGLint(plane.stride)});
    if (modifiers && info.modifier != DRM_FORMAT_MOD_INVALID)
      attributes.insert(attributes.end(),
                        {key.modifier_low, EGLint(info.modifier & 0xffffffffu),
                         key.modifier_high, EGLint(info.modifier >> 32)});
  }
  attributes.push_back(EGL_NONE);
  auto image = create(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr,
                      attributes.data());
  if (image == EGL_NO_IMAGE_KHR)
    return 0;
  GLuint texture = 0;
  glGenTextures(1, &texture);
  if (texture) {
    GLint previous = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    bind(GL_TEXTURE_2D, image);
    glBindTexture(GL_TEXTURE_2D, GLuint(previous));
    if (glGetError() != GL_NO_ERROR) {
      glDeleteTextures(1, &texture);
      texture = 0;
    }
  }
  // GL keeps the imported storage alive after destroying the EGLImage handle.
  destroy(display, image);
  return texture;
}

class DmaBufPaint final : public Paint {
public:
  explicit DmaBufPaint(const cef_accelerated_paint_info_t &info)
      : Paint(info.extra.coded_size.width, info.extra.coded_size.height),
        info_(info) {
    auto r = info.extra.visible_rect;
    visible = {r.x, r.y, r.width, r.height};
  }

  ScFrame Acquire(const void *device) override {
    auto display = eglGetCurrentDisplay();
    if (!device || display != device || !eglGetCurrentContext()) {
      SetError("CEF dma-buf requires a current GLES context on the requested "
               "display");
      return {};
    }
    sc_collect_frames(device);
    GLuint texture = ImportTexture(display, info_);
    if (!texture) {
      SetError("Cannot import the CEF dma-buf on this GLES device");
      return {};
    }
    // Each import has its own GL object and a reference to the same CEF frame.
    // Reattaching a browser to another view can use a different EGL context.
    CefRefPtr<TexturePaint> image = new TexturePaint(width, height, texture);
    image->visible = visible;
    image->Hold(Frame());
    ScFrame view{};
    view.texture = reinterpret_cast<const void *>(uintptr_t(texture));
    view.format = GL_RGBA8;
    return image->Retain(view);
  }

private:
  // Frame() owns the fds. Copy the callback-scoped metadata by value.
  const cef_accelerated_paint_info_t info_;
};
} // namespace

bool Surface::OnAcceleratedPaintWithFrame(
    CefRefPtr<CefBrowser>, PaintElementType type, const RectList &,
    const CefAcceleratedPaintInfo &info,
    CefRefPtr<CefAcceleratedPaintFrame> frame) {
  if (!CapturesFrames() || !visible)
    return true;
  const auto size = info.extra.coded_size;
  const auto r = info.extra.visible_rect;
  if (!frame || info.plane_count <= 0 ||
      info.plane_count > kAcceleratedPaintMaxPlanes ||
      (info.format != CEF_COLOR_TYPE_BGRA_8888 &&
       info.format != CEF_COLOR_TYPE_RGBA_8888) ||
      size.width <= 0 || size.height <= 0 || r.x < 0 || r.y < 0 ||
      r.width <= 0 || r.height <= 0 || r.x > size.width - r.width ||
      r.y > size.height - r.height) {
    SetError("Invalid CEF dma-buf frame or visible rectangle");
    return true;
  }
  CefRefPtr<DmaBufPaint> image = new DmaBufPaint(info);
  image->Hold(std::move(frame));
  Publish(type, std::move(image));
  return true;
}
#endif
