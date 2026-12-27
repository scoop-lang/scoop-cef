#include "paint.h"
#include <algorithm>
#include <atomic>

#ifdef SC_CEF_DEFERRED
namespace {
std::atomic<int> outstanding{0};
}

void Paint::Hold(CefRefPtr<CefAcceleratedPaintFrame> value) {
  if (!frame && value)
    ++outstanding;
  frame = std::move(value);
}
#endif

Paint::~Paint() {
#ifdef SC_CEF_DEFERRED
  if (frame) {
    frame = nullptr;
    --outstanding;
  }
#endif
}

ScFrame Paint::Acquire(const void *) {
  if (pixels.empty())
    return {};
  ScFrame view{};
  view.pixels = pixels.data();
  return Retain(view);
}

ScFrame Paint::Retain(ScFrame view) {
  view.width = width;
  view.height = height;
  AddRef();
  view.owner = {this, [](void *p) { static_cast<Paint *>(p)->AddRef(); },
                [](void *p, uint32_t) { static_cast<Paint *>(p)->Release(); }};
  return view;
}

void Surface::Publish(PaintElementType type, CefRefPtr<Paint> image) {
  if (!storage_ || !visible)
    return;
  (type == PET_POPUP ? storage_->popup : storage_->view) = std::move(image);
  ++revision;
}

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
  Publish(type, std::move(image));
}

ScFrame Surface::Acquire(bool is_popup, const void *device) {
  if (!storage_ || !visible)
    return {};
  auto &image = is_popup ? storage_->popup : storage_->view;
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
  return frame && static_cast<Paint *>(frame)->Shared() ? 1 : 0;
}
void sc_frame_release(void *frame) {
  if (frame)
    static_cast<Paint *>(frame)->Release();
}
}
