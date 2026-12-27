#pragma once
#include "cef_bridge.h"
#include "include/cef_render_handler.h"
#include <memory>

class Paint;

// CEF owns the render handler while the browser is alive. Each image imported
// by the UI owns its own frame reference, independent of the page and view.
class Surface final : public CefRenderHandler {
public:
  Surface(int width, int height, float scale, bool capture);
  ~Surface() override;
  void GetViewRect(CefRefPtr<CefBrowser>, CefRect &rect) override;
  bool GetScreenInfo(CefRefPtr<CefBrowser>, CefScreenInfo &info) override;
  bool GetScreenPoint(CefRefPtr<CefBrowser>, int x, int y, int &sx,
                      int &sy) override;
  void OnPopupShow(CefRefPtr<CefBrowser>, bool shown) override;
  void OnPopupSize(CefRefPtr<CefBrowser>, const CefRect &rect) override;
  void OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>,
                                    const CefRange &selection,
                                    const RectList &bounds) override;
  void OnPaint(CefRefPtr<CefBrowser>, PaintElementType, const RectList &,
               const void *, int, int) override;
  void OnAcceleratedPaint(CefRefPtr<CefBrowser>, PaintElementType,
                          const RectList &,
                          const CefAcceleratedPaintInfo &info) override;
#ifdef SC_CEF_DEFERRED
  bool OnAcceleratedPaintWithFrame(
      CefRefPtr<CefBrowser>, PaintElementType, const RectList &,
      const CefAcceleratedPaintInfo &info,
      CefRefPtr<CefAcceleratedPaintFrame> frame) override;
#endif
  void SetVisible(bool visible);
  void Resize(int width, int height, float scale);
  ScFrame Acquire(bool is_popup, const void *device);
  bool CapturesFrames() const { return storage_ != nullptr; }
  static bool HasDeferredFrames();

  CefRect bounds;
  float scale;
  int screen_x = 0, screen_y = 0;
  int64_t revision = 0;
  int cursor = 0;
  ScRect popup{}, caret{};
  bool visible = true, attached = false;

private:
  struct Storage {
    CefRefPtr<Paint> view, popup;
  };
  std::unique_ptr<Storage> storage_;
#ifdef __APPLE__
  struct Metal;
  std::shared_ptr<Metal> metal_;
#endif
  void Publish(PaintElementType type, CefRefPtr<Paint> image);
  IMPLEMENT_REFCOUNTING(Surface);
};
