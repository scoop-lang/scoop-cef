#include "page.h"
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#include <algorithm>
#include <atomic>
#include <vector>

namespace {
#ifdef SC_CEF_DEFERRED
std::atomic<int> outstanding{0};
#endif

class Paint final : public CefBaseRefCounted {
public:
  Paint(int w, int h) : width(w), height(h), visible{0, 0, w, h} {}
  const int width, height;
  ScRect visible;
  id<MTLTexture> texture = nil;
  std::vector<uint8_t> pixels;
#ifdef SC_CEF_DEFERRED
  CefRefPtr<CefAcceleratedPaintFrame> frame;
  ~Paint() override {
    if (frame) {
      texture = nil;
      frame = nullptr;
      --outstanding;
    }
  }
#endif

  ScFrame Acquire(const void *raw_device) {
    ScFrame view{};
    view.width = width;
    view.height = height;
    if (texture && raw_device &&
        texture.device == (__bridge id<MTLDevice>)raw_device) {
      view.texture = (__bridge const void *)texture;
      view.format = texture.pixelFormat;
    } else {
      if (texture && pixels.empty()) {
        // A raster view or a different device explicitly requested CPU pixels.
        pixels.resize(size_t(width) * height * 4);
        [texture getBytes:pixels.data()
              bytesPerRow:size_t(width) * 4
               fromRegion:MTLRegionMake2D(0, 0, width, height)
              mipmapLevel:0];
        if (texture.pixelFormat == MTLPixelFormatRGBA8Unorm)
          for (size_t i = 0; i < pixels.size(); i += 4)
            std::swap(pixels[i], pixels[i + 2]);
      }
      if (pixels.empty())
        return {};
      view.pixels = pixels.data();
    }
    AddRef();
    view.owner = {
        this, [](void *p) { static_cast<Paint *>(p)->AddRef(); },
        [](void *p, uint32_t) { static_cast<Paint *>(p)->Release(); }};
    return view;
  }

private:
  IMPLEMENT_REFCOUNTING(Paint);
};

id<MTLTexture> OpenTexture(id<MTLDevice> device,
                           const CefAcceleratedPaintInfo &info) {
  auto surface = static_cast<IOSurfaceRef>(info.shared_texture_io_surface);
  if (!surface || !device)
    return nil;
  MTLPixelFormat format;
  switch (info.format) {
  case CEF_COLOR_TYPE_BGRA_8888:
    format = MTLPixelFormatBGRA8Unorm;
    break;
  case CEF_COLOR_TYPE_RGBA_8888:
    format = MTLPixelFormatRGBA8Unorm;
    break;
  default:
    return nil;
  }
  auto desc = [MTLTextureDescriptor
      texture2DDescriptorWithPixelFormat:format
                                   width:IOSurfaceGetWidth(surface)
                                  height:IOSurfaceGetHeight(surface)
                               mipmapped:NO];
  desc.usage = MTLTextureUsageShaderRead;
  desc.storageMode = MTLStorageModeShared;
  auto texture = [device newTextureWithDescriptor:desc
                                        iosurface:surface
                                            plane:0];
  return texture.iosurface == surface ? texture : nil;
}
} // namespace

struct Surface::Storage {
  CefRefPtr<Paint> view, popup;
  id<MTLDevice> device = nil;
  id<MTLCommandQueue> copies = nil;

  void Publish(PaintElementType type, CefRefPtr<Paint> image) {
    (type == PET_POPUP ? popup : view) = std::move(image);
  }

  id<MTLTexture> Open(const CefAcceleratedPaintInfo &info) {
    if (!device)
      device = MTLCreateSystemDefaultDevice();
    auto texture = OpenTexture(device, info);
    auto r = info.extra.visible_rect;
    if (!texture || texture.width > INT_MAX || texture.height > INT_MAX ||
        r.x < 0 || r.y < 0 || r.width <= 0 || r.height <= 0 ||
        size_t(r.x) + r.width > texture.width ||
        size_t(r.y) + r.height > texture.height) {
      SetError("Invalid CEF IOSurface or visible rectangle");
      return nil;
    }
    return texture;
  }
};

Surface::Surface(int width, int height, float scale, bool capture)
    : bounds(0, 0, width, height), scale(scale),
      storage_(capture ? std::make_unique<Storage>() : nullptr) {}
Surface::~Surface() = default;

bool Surface::HasDeferredFrames() {
#ifdef SC_CEF_DEFERRED
  return outstanding.load() != 0;
#else
  return false;
#endif
}

void Surface::GetViewRect(CefRefPtr<CefBrowser>, CefRect &rect) {
  rect = bounds;
}
bool Surface::GetScreenInfo(CefRefPtr<CefBrowser>, CefScreenInfo &info) {
  info.device_scale_factor = scale;
  info.rect = info.available_rect =
      CefRect(0, 0, std::max(1280, bounds.width), std::max(720, bounds.height));
  return true;
}
bool Surface::GetScreenPoint(CefRefPtr<CefBrowser>, int x, int y, int &sx,
                             int &sy) {
  sx = screen_x + x;
  sy = screen_y + y;
  return true;
}

void Surface::SetVisible(bool value) {
  if (value == visible)
    return;
  visible = value;
  if (!visible && storage_) {
    storage_->view = storage_->popup = nullptr;
    popup = {};
  }
  ++revision;
}
void Surface::Resize(int width, int height, float value) {
  bounds = CefRect(0, 0, width, height);
  scale = value;
  if (storage_)
    storage_->popup = nullptr;
  popup = {};
  ++revision;
}
void Surface::OnPopupShow(CefRefPtr<CefBrowser> browser, bool shown) {
  if (!shown) {
    popup = {};
    if (storage_)
      storage_->popup = nullptr;
    if (visible)
      browser->GetHost()->Invalidate(PET_VIEW);
  }
  ++revision;
}
void Surface::OnPopupSize(CefRefPtr<CefBrowser>, const CefRect &rect) {
  popup = {rect.x, rect.y, rect.width, rect.height};
  ++revision;
}
void Surface::OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>,
                                           const CefRange &,
                                           const RectList &positions) {
  if (positions.empty()) {
    caret = {};
  } else {
    auto &r = positions.back();
    caret = {r.x + r.width, r.y, 1, r.height};
  }
  ++revision;
}

void Surface::OnPaint(CefRefPtr<CefBrowser>, PaintElementType type,
                      const RectList &, const void *pixels, int width,
                      int height) {
  if (!storage_ || !visible || !pixels || width <= 0 || height <= 0)
    return;
  CefRefPtr<Paint> image = new Paint(width, height);
  auto *begin = static_cast<const uint8_t *>(pixels);
  image->pixels.assign(begin, begin + size_t(width) * height * 4);
  storage_->Publish(type, std::move(image));
  ++revision;
}

#ifdef SC_CEF_DEFERRED
bool Surface::OnAcceleratedPaintWithFrame(
    CefRefPtr<CefBrowser>, PaintElementType type, const RectList &,
    const CefAcceleratedPaintInfo &info,
    CefRefPtr<CefAcceleratedPaintFrame> frame) {
  if (!storage_ || !visible)
    return true;
  if (!frame)
    return false;
  @autoreleasepool {
    auto texture = storage_->Open(info);
    if (!texture)
      return true;
    auto r = info.extra.visible_rect;
    // Skia samples the visible subrectangle of the original padded texture.
    CefRefPtr<Paint> image = new Paint(int(texture.width), int(texture.height));
    image->visible = {r.x, r.y, r.width, r.height};
    image->texture = texture;
    image->frame = std::move(frame);
    ++outstanding;
    storage_->Publish(type, std::move(image));
    ++revision;
    return true;
  }
}
#endif

void Surface::OnAcceleratedPaint(CefRefPtr<CefBrowser>, PaintElementType type,
                                 const RectList &,
                                 const CefAcceleratedPaintInfo &info) {
  if (!storage_ || !visible)
    return;
  @autoreleasepool {
    auto source = storage_->Open(info);
    if (!source)
      return;
    auto r = info.extra.visible_rect;
    // Stock CEF recycles the IOSurface on callback return. Only wait for this
    // blit, on a separate queue. Never wait on the application's render queue.
    if (!storage_->copies)
      storage_->copies = [storage_->device newCommandQueue];
    auto desc = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:source.pixelFormat
                                     width:r.width
                                    height:r.height
                                 mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead;
    desc.storageMode = MTLStorageModeShared;
    auto texture = [storage_->device newTextureWithDescriptor:desc];
    auto command = [storage_->copies commandBuffer];
    auto blit = [command blitCommandEncoder];
    if (!texture || !blit) {
      SetError("Could not allocate the Metal frame copy");
      return;
    }
    [blit copyFromTexture:source
              sourceSlice:0
              sourceLevel:0
             sourceOrigin:MTLOriginMake(r.x, r.y, 0)
               sourceSize:MTLSizeMake(r.width, r.height, 1)
                toTexture:texture
         destinationSlice:0
         destinationLevel:0
        destinationOrigin:MTLOriginMake(0, 0, 0)];
    [blit endEncoding];
    [command commit];
    [command waitUntilCompleted];
    if (command.status != MTLCommandBufferStatusCompleted) {
      SetError("Metal failed to copy the CEF IOSurface");
      return;
    }
    CefRefPtr<Paint> image = new Paint(r.width, r.height);
    image->texture = texture;
    storage_->Publish(type, std::move(image));
    ++revision;
  }
}

ScFrame Surface::Acquire(bool popup, const void *device) {
  if (!storage_ || !visible)
    return {};
  auto &image = popup ? storage_->popup : storage_->view;
  return image ? image->Acquire(device) : ScFrame{};
}

extern "C" {
int32_t sc_frame_mode() {
#ifdef SC_CEF_DEFERRED
  return 2;
#else
  return 1;
#endif
}
ScRect sc_frame_visible(void *frame) {
  return frame ? static_cast<Paint *>(frame)->visible : ScRect{};
}
int32_t sc_frame_shared(void *frame) {
#ifdef SC_CEF_DEFERRED
  return frame && static_cast<Paint *>(frame)->frame ? 1 : 0;
#else
  return 0;
#endif
}
void sc_frame_release(void *frame) {
  if (frame)
    static_cast<Paint *>(frame)->Release();
}
}
