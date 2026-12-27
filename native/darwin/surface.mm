#include "page.h"
#include "paint.h"
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#include <algorithm>

namespace {
class MetalPaint final : public Paint {
public:
  using Paint::Paint;
  id<MTLTexture> texture = nil;
  ScFrame Acquire(const void *raw_device) override {
    ScFrame view{};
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
    return Retain(view);
  }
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

struct Surface::Metal {
  id<MTLDevice> device = nil;
  id<MTLCommandQueue> copies = nil;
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
    if (!metal_)
      metal_ = std::make_shared<Metal>();
    auto texture = metal_->Open(info);
    if (!texture)
      return true;
    auto r = info.extra.visible_rect;
    // Skia samples the visible subrectangle of the original padded texture.
    CefRefPtr<MetalPaint> image =
        new MetalPaint(int(texture.width), int(texture.height));
    image->visible = {r.x, r.y, r.width, r.height};
    image->texture = texture;
    image->Hold(std::move(frame));
    Publish(type, std::move(image));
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
    if (!metal_)
      metal_ = std::make_shared<Metal>();
    auto source = metal_->Open(info);
    if (!source)
      return;
    auto r = info.extra.visible_rect;
    // Stock CEF recycles the IOSurface on callback return. Only wait for this
    // blit, on a separate queue. Never wait on the application's render queue.
    if (!metal_->copies)
      metal_->copies = [metal_->device newCommandQueue];
    auto desc = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:source.pixelFormat
                                     width:r.width
                                    height:r.height
                                 mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead;
    desc.storageMode = MTLStorageModeShared;
    auto texture = [metal_->device newTextureWithDescriptor:desc];
    auto command = [metal_->copies commandBuffer];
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
    CefRefPtr<MetalPaint> image = new MetalPaint(r.width, r.height);
    image->texture = texture;
    Publish(type, std::move(image));
  }
}
