#pragma once
#include "surface.h"
#include <vector>

class Paint : public CefBaseRefCounted {
public:
  Paint(int w, int h) : width(w), height(h), visible{0, 0, w, h} {}
  const int width, height;
  ScRect visible;
  std::vector<uint8_t> pixels;
#ifdef SC_CEF_DEFERRED
  void Hold(CefRefPtr<CefAcceleratedPaintFrame> value);
  bool Shared() const { return !!frame; }
#else
  bool Shared() const { return false; }
#endif
  virtual ScFrame Acquire(const void *device);
  ScFrame Retain(ScFrame view);

protected:
  ~Paint() override;
#ifdef SC_CEF_DEFERRED
  CefRefPtr<CefAcceleratedPaintFrame> Frame() const { return frame; }
#endif
private:
#ifdef SC_CEF_DEFERRED
  CefRefPtr<CefAcceleratedPaintFrame> frame;
#endif
  IMPLEMENT_REFCOUNTING(Paint);
};
