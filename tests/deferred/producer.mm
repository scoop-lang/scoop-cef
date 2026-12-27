// Exercise the production deferred callback without loading an unpatched CEF.
// Only the producer is synthetic. IOSurface, Metal, Skia and the bridge are
// real.
#include "surface.h"
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>

void SetError(std::string message) {
  fprintf(stderr, "%s\n", message.c_str());
  abort();
}

namespace {
id<MTLDevice> device;
id<MTLCommandQueue> queue;
id<MTLTexture> target;
id<MTLSharedEvent> gate;
std::atomic_int returned, early, skipped;
CefRefPtr<Surface> surface;

class Frame final : public CefAcceleratedPaintFrame {
public:
  explicit Frame(int index) : skipped_(index == 0) {
    pixels = IOSurfaceCreate((__bridge CFDictionaryRef) @{
      (__bridge NSString *)kIOSurfaceWidth : @128,
      (__bridge NSString *)kIOSurfaceHeight : @128,
      (__bridge NSString *)kIOSurfaceBytesPerElement : @4,
      (__bridge NSString *)kIOSurfacePixelFormat : @(0x42475241)
    });
    if (!pixels || IOSurfaceLock(pixels, 0, nullptr))
      abort();
    auto *data = static_cast<uint8_t *>(IOSurfaceGetBaseAddress(pixels));
    for (int y = 0; y < 128; ++y) {
      auto *row = data + y * IOSurfaceGetBytesPerRow(pixels);
      for (int x = 0; x < 128; ++x) {
        const bool padding =
            !(index % 2) && (x < 2 || x >= 126 || y < 4 || y >= 124);
        row[x * 4] = padding ? 0 : 192;
        row[x * 4 + 1] = 100;
        row[x * 4 + 2] = index;
        row[x * 4 + 3] = 255;
      }
    }
    if (IOSurfaceUnlock(pixels, 0, nullptr))
      abort();
  }
  ~Frame() override {
    if (skipped_)
      ++skipped;
    else {
      if (!gate.signaledValue)
        ++early;
      ++returned;
    }
    CFRelease(pixels);
  }
  IOSurfaceRef pixels;

private:
  bool skipped_;
  IMPLEMENT_REFCOUNTING(Frame);
};

void Publish(int index) {
  CefRefPtr<Frame> frame = new Frame(index);
  CefAcceleratedPaintInfo info;
  info.shared_texture_io_surface = frame->pixels;
  info.format = CEF_COLOR_TYPE_BGRA_8888;
  info.extra.coded_size = {128, 128};
  info.extra.visible_rect =
      index % 2 ? cef_rect_t{0, 0, 128, 128} : cef_rect_t{2, 4, 124, 120};
  if (!surface->OnAcceleratedPaintWithFrame(nullptr, PET_VIEW, {}, info, frame))
    abort();
  auto view = surface->Acquire(false, (__bridge void *)device);
  if (!view.texture ||
      ((__bridge id<MTLTexture>)view.texture).iosurface != frame->pixels ||
      !sc_frame_shared(view.owner.payload))
    abort();
  const auto visible = sc_frame_visible(view.owner.payload);
  const auto expected = info.extra.visible_rect;
  if (visible.x != expected.x || visible.y != expected.y ||
      visible.width != expected.width || visible.height != expected.height ||
      view.width != 128 || view.height != 128)
    abort();
  sc_frame_release(view.owner.payload);
}
} // namespace

struct Setup {
  void *device, *queue, *texture;
};

extern "C" Setup test_setup() {
  @autoreleasepool {
    device = MTLCreateSystemDefaultDevice();
    queue = [device newCommandQueue];
    gate = [device newSharedEvent];
    surface = new Surface(128, 128, 1.0f, true);
    auto desc = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                     width:128
                                    height:128
                                 mipmapped:NO];
    desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    target = [device newTextureWithDescriptor:desc];
    if (!gate || !queue || !target || sc_frame_mode() != 2)
      abort();
    return {(__bridge void *)device, (__bridge void *)queue,
            (__bridge void *)target};
  }
}

extern "C" void test_block() {
  @autoreleasepool {
    auto command = [queue commandBuffer];
    [command encodeWaitForEvent:gate value:1];
    [command commit];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC),
                   dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
                     if (!gate.signaledValue)
                       gate.signaledValue = 2;
                   });
  }
}

extern "C" ScFrame test_take(int index) {
  @autoreleasepool {
    surface->SetVisible(true);
    Publish(0);
    Publish(index);
    auto image = surface->Acquire(false, (__bridge void *)device);
    surface->SetVisible(false);
    return image;
  }
}

extern "C" int test_progress(int stage) {
  const int n = returned;
  fprintf(stderr, "stage=%d returned=%d skipped=%d early=%d\n", stage, n,
          skipped.load(), early.load());
  if (stage == 0) {
    const bool ok = !gate.signaledValue && n == 0 && skipped == 3;
    gate.signaledValue = 1;
    return ok;
  }
  if (stage == 1)
    return early == 0;
  surface = nullptr;
  return !Surface::HasDeferredFrames() && n == 64 && skipped == 64 &&
         early == 0;
}
