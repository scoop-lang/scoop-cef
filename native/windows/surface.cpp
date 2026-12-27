#include "page.h"
#include "paint.h"
#include "platform.h"
#include <algorithm>
#include <cstring>
#include <d3d12.h>
#include <wrl/client.h>

namespace {
using Microsoft::WRL::ComPtr;
using Resource = ComPtr<ID3D12Resource>;

// The stock callback releases the source to the producer on return. Only that
// path and explicit CPU readback use this copy queue. The deferred path submits
// no copy commands and waits on no fences.
struct Copies {
  ComPtr<ID3D12CommandQueue> queue;
  ComPtr<ID3D12CommandAllocator> allocator;
  ComPtr<ID3D12GraphicsCommandList> commands;
  ComPtr<ID3D12Fence> fence;
  uint64_t submitted = 0;

  bool Copy(ID3D12Device *device, ID3D12Resource *source, ID3D12Resource *dest,
            const D3D12_PLACED_SUBRESOURCE_FOOTPRINT *footprint = nullptr) {
    constexpr auto type = D3D12_COMMAND_LIST_TYPE_COPY;
    if (!commands) {
      D3D12_COMMAND_QUEUE_DESC desc{};
      desc.Type = type;
      if (FAILED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))) ||
          FAILED(
              device->CreateCommandAllocator(type, IID_PPV_ARGS(&allocator))) ||
          FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                     IID_PPV_ARGS(&fence))) ||
          FAILED(device->CreateCommandList(0, type, allocator.Get(), nullptr,
                                           IID_PPV_ARGS(&commands))))
        return false;
    } else if (FAILED(allocator->Reset()) ||
               FAILED(commands->Reset(allocator.Get(), nullptr))) {
      return false;
    }
    if (footprint) {
      D3D12_TEXTURE_COPY_LOCATION from{}, to{};
      from.pResource = source;
      from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      to.pResource = dest;
      to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      to.PlacedFootprint = *footprint;
      commands->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    } else {
      commands->CopyResource(dest, source);
    }
    if (FAILED(commands->Close()))
      return false;
    ID3D12CommandList *lists[] = {commands.Get()};
    queue->ExecuteCommandLists(1, lists);
    return SUCCEEDED(queue->Signal(fence.Get(), ++submitted)) &&
           SUCCEEDED(fence->SetEventOnCompletion(submitted, nullptr)) &&
           fence->GetCompletedValue() != UINT64_MAX;
  }
};

struct Graphics {
  ComPtr<ID3D12Device> device;
  Copies copies;
};

// CEF dispatches paints and the consumer requests frames on the same thread.
// D3D12CreateDevice returns the process singleton for the default adapter.
std::shared_ptr<Graphics> OpenDevice() {
  static std::weak_ptr<Graphics> cached;
  auto gpu = cached.lock();
  if (!gpu) {
    gpu = std::make_shared<Graphics>();
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0,
                                 IID_PPV_ARGS(&gpu->device))))
      return {};
    cached = gpu;
  }
  return gpu;
}

class Texture final : public Paint {
public:
  Texture(std::shared_ptr<Graphics> gpu, Resource texture,
          const D3D12_RESOURCE_DESC &desc)
      : Paint(static_cast<int>(desc.Width), static_cast<int>(desc.Height)),
        gpu_(std::move(gpu)), resource_(std::move(texture)),
        format_(desc.Format) {}

  ScFrame Acquire(const void *device) override {
    if (device == gpu_->device.Get()) {
      ScFrame view{};
      view.texture = resource_.Get();
      view.format = format_;
      return Retain(view);
    }
    if (pixels.empty() && !ReadPixels()) {
      SetError("Cannot read CEF D3D12 texture pixels");
      return {};
    }
    return Paint::Acquire(nullptr);
  }

private:
  bool ReadPixels() {
    auto desc = resource_->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT64 bytes = 0;
    gpu_->device->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr,
                                        nullptr, &bytes);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = bytes;
    buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Resource staging;
    if (FAILED(gpu_->device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &buffer,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&staging))) ||
        !gpu_->copies.Copy(gpu_->device.Get(), resource_.Get(), staging.Get(),
                           &layout))
      return false;
    void *mapped = nullptr;
    if (FAILED(staging->Map(0, nullptr, &mapped)))
      return false;
    const auto *base = static_cast<const uint8_t *>(mapped) + layout.Offset;
    const size_t stride = size_t(width) * 4;
    pixels.resize(stride * height);
    for (int row = 0; row < height; ++row)
      std::memcpy(pixels.data() + stride * row,
                  base + size_t(row) * layout.Footprint.RowPitch, stride);
    const D3D12_RANGE written{};
    staging->Unmap(0, &written);
    if (format_ == DXGI_FORMAT_R8G8B8A8_UNORM)
      for (size_t i = 0; i < pixels.size(); i += 4)
        std::swap(pixels[i], pixels[i + 2]);
    return true;
  }

  std::shared_ptr<Graphics> gpu_;
  Resource resource_;
  DXGI_FORMAT format_;
};

CefRefPtr<Paint> Import(const CefAcceleratedPaintInfo &info, bool shared) {
  auto gpu = OpenDevice();
  Resource texture;
  if (!gpu || !info.shared_texture_handle ||
      FAILED(gpu->device->OpenSharedHandle(info.shared_texture_handle,
                                           IID_PPV_ARGS(&texture)))) {
    SetError("Cannot open the CEF DXGI texture on the D3D12 adapter");
    return nullptr;
  }
  auto desc = texture->GetDesc();
  const auto r = info.extra.visible_rect;
  if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
      desc.DepthOrArraySize != 1 || desc.MipLevels != 1 ||
      desc.SampleDesc.Count != 1 ||
      (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM &&
       desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM) ||
      desc.Width > INT_MAX || desc.Height > INT_MAX || r.x < 0 || r.y < 0 ||
      r.width <= 0 || r.height <= 0 || size_t(r.x) + r.width > desc.Width ||
      size_t(r.y) + r.height > desc.Height) {
    SetError("Invalid CEF D3D12 texture or visible rectangle");
    return nullptr;
  }
  // Simultaneous-access textures decay to COMMON when ExecuteCommandLists
  // finishes, including explicit transitions by Skia. The shared frame owner
  // is released after that point, so D3D11 can reuse the resource as-is.
  if (shared) {
    if (!(desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS) ||
        (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE))
      return nullptr;
  } else {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    Resource copy;
    if (FAILED(gpu->device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
            nullptr, IID_PPV_ARGS(&copy))) ||
        !gpu->copies.Copy(gpu->device.Get(), texture.Get(), copy.Get())) {
      SetError("Cannot copy the callback-scoped CEF D3D12 texture");
      return nullptr;
    }
    texture = std::move(copy);
  }
  CefRefPtr<Paint> image =
      new Texture(std::move(gpu), std::move(texture), desc);
  image->visible = {r.x, r.y, r.width, r.height};
  return image;
}
} // namespace

bool PlatformSupportsSharedTextures() { return !!OpenDevice(); }

void Surface::OnAcceleratedPaint(CefRefPtr<CefBrowser>, PaintElementType type,
                                 const RectList &,
                                 const CefAcceleratedPaintInfo &info) {
  if (!CapturesFrames() || !visible)
    return;
  if (auto image = Import(info, false))
    Publish(type, std::move(image));
}

#ifdef SC_CEF_DEFERRED
bool Surface::OnAcceleratedPaintWithFrame(
    CefRefPtr<CefBrowser>, PaintElementType type, const RectList &,
    const CefAcceleratedPaintInfo &info,
    CefRefPtr<CefAcceleratedPaintFrame> frame) {
  if (!CapturesFrames() || !visible)
    return true;
  auto image = Import(info, true);
  if (!image || !frame)
    return false;
  image->Hold(std::move(frame));
  Publish(type, std::move(image));
  return true;
}
#endif
