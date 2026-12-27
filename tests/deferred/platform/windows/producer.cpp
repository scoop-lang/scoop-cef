// Only the CEF producer is synthetic. The NT handle, D3D11 source, D3D12
// consumer, blocked Skia queue and deferred callback are real.
#include "surface.h"
#include <atomic>
#include <cstdio>
#include <d3d11_4.h>
#include <d3d12.h>
#include <thread>
#include <vector>
#include <wrl/client.h>

void SetError(std::string message) {
  std::fprintf(stderr, "%s\n", message.c_str());
  ExitProcess(1);
}

namespace {
using Microsoft::WRL::ComPtr;
ComPtr<IDXGIAdapter1> adapter;
ComPtr<ID3D11Device> producer;
ComPtr<ID3D11DeviceContext> context;
ComPtr<ID3D12Device> device;
ComPtr<ID3D12CommandQueue> queue;
ComPtr<ID3D12Resource> target;
ComPtr<ID3D12Fence> gate;
std::atomic_int returned, skipped, early;
CefRefPtr<Surface> surface;
std::thread watchdog;
HANDLE unblocked;

void Check(HRESULT result) {
  if (FAILED(result))
    SetError("D3D test failed with HRESULT " + std::to_string(result));
}

class Frame final : public CefAcceleratedPaintFrame {
public:
  explicit Frame(int index) : skipped_(index == 0) {
    std::vector<uint32_t> pixels(128 * 128);
    for (int y = 0; y < 128; ++y) {
      for (int x = 0; x < 128; ++x) {
        const bool padding =
            !(index % 2) && (x < 2 || x >= 126 || y < 4 || y >= 124);
        pixels[y * 128 + x] =
            0xff006400u | (uint32_t(index) << 16) | (padding ? 0 : 192);
      }
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = 128;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags =
        D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED;
    const D3D11_SUBRESOURCE_DATA data{pixels.data(), 128 * 4, 0};
    Check(producer->CreateTexture2D(&desc, &data, &texture_));
    ComPtr<IDXGIResource1> resource;
    Check(texture_.As(&resource));
    Check(resource->CreateSharedHandle(
        nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
        nullptr, &handle));
    context->Flush();
  }

  ~Frame() override {
    CloseHandle(handle);
    if (skipped_) {
      ++skipped;
    } else {
      if (!gate->GetCompletedValue())
        ++early;
      ++returned;
    }
  }
  HANDLE handle = nullptr;

private:
  bool skipped_;
  ComPtr<ID3D11Texture2D> texture_;
  IMPLEMENT_REFCOUNTING(Frame);
};

void Publish(int index) {
  CefRefPtr<Frame> frame = new Frame(index);
  CefAcceleratedPaintInfo info;
  info.shared_texture_handle = frame->handle;
  info.format = CEF_COLOR_TYPE_BGRA_8888;
  info.extra.coded_size = {128, 128};
  info.extra.visible_rect =
      index % 2 ? cef_rect_t{0, 0, 128, 128} : cef_rect_t{2, 4, 124, 120};
  if (!surface->OnAcceleratedPaintWithFrame(nullptr, PET_VIEW, {}, info, frame))
    SetError("Direct D3D12 import rejected");
  auto view = surface->Acquire(false, device.Get());
  if (!view.texture || !sc_frame_shared(view.owner.payload) ||
      view.width != 128 || view.height != 128 ||
      view.format != DXGI_FORMAT_B8G8R8A8_UNORM)
    SetError("Expected 128x128 shared BGRA texture");
  const auto visible = sc_frame_visible(view.owner.payload);
  const auto r = info.extra.visible_rect;
  if (visible.x != r.x || visible.y != r.y || visible.width != r.width ||
      visible.height != r.height)
    SetError("Incorrect D3D12 frame crop");
  sc_frame_release(view.owner.payload);
}
} // namespace

struct Setup {
  void *adapter, *device, *queue, *target;
};

extern "C" Setup test_setup() {
  Check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                          D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                          D3D11_SDK_VERSION, &producer, nullptr, &context));
  ComPtr<IDXGIDevice> dxgi;
  Check(producer.As(&dxgi));
  ComPtr<IDXGIAdapter> base;
  Check(dxgi->GetAdapter(&base));
  Check(base.As(&adapter));
  Check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                          IID_PPV_ARGS(&device)));
  D3D12_COMMAND_QUEUE_DESC queue_desc{};
  queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  Check(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)));
  Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate)));
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC desc{};
  desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  desc.Width = desc.Height = 128;
  desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
  Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                        D3D12_RESOURCE_STATE_COMMON, nullptr,
                                        IID_PPV_ARGS(&target)));
  surface = new Surface(128, 128, 1.f, true);
  return {adapter.Get(), device.Get(), queue.Get(), target.Get()};
}

extern "C" void test_block() {
  unblocked = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!unblocked)
    SetError("Cannot create queue gate event");
  Check(queue->Wait(gate.Get(), 1));
  watchdog = std::thread([] {
    if (WaitForSingleObject(unblocked, 5000) != WAIT_OBJECT_0)
      Check(gate->Signal(2));
  });
}

extern "C" ScFrame test_take(int index) {
  surface->SetVisible(true);
  Publish(0);
  Publish(index);
  auto image = surface->Acquire(false, device.Get());
  surface->SetVisible(false);
  return image;
}

extern "C" int test_progress(int stage) {
  if (stage == 2) {
    surface = nullptr;
    for (int i = 0; i < 5000 && Surface::HasDeferredFrames(); ++i)
      Sleep(1);
  }
  const int n = returned;
  std::fprintf(stderr, "stage=%d returned=%d skipped=%d early=%d\n", stage, n,
               skipped.load(), early.load());
  if (stage == 0) {
    SetEvent(unblocked);
    watchdog.join();
    CloseHandle(unblocked);
    const bool ok = !gate->GetCompletedValue() && n == 0 && skipped == 3;
    Check(gate->Signal(1));
    return ok;
  }
  return early == 0 && (stage == 1 || (!Surface::HasDeferredFrames() &&
                                       n == 64 && skipped == 64));
}
