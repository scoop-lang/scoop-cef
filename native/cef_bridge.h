#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// Single runtime per process, on the OS main thread. All strings are UTF-8
// NUL-terminated. Success = 1 unless noted. Call before creating UI windows.
// root may be empty for a temporary profile. UI = 0 for a headless process.
int32_t sc_initialize(const char *root, int32_t ui);
const char *sc_error(void); // Last failure, copy immediately.
int32_t sc_pump(void); // Suggested milliseconds until next pump, -1 on failure.
int32_t sc_shutdown(void); // Closes remaining pages and drains CEF.
void *sc_context_create(
    const char *name); // Empty = new in-memory session, else profile name.
void sc_context_release(void *context);
void *sc_page_create(void *context, int32_t width, int32_t height, float scale,
                     int32_t accelerated);
int32_t sc_page_ready(void *page); // 0 starting, 1 ready, -1 failed or closed
void sc_page_close(
    void *page); // Consumes the handle, browser closes asynchronously.
int32_t sc_page_resize(void *page, int32_t width, int32_t height, float scale);
int32_t sc_page_loaded(void *page); // 0 pending, 1 done, -1 failed
// Both borrowed strings are null on a closed or invalid page.
const char *sc_page_url(void *page);
const char *sc_page_title(void *page);
int32_t sc_page_call(void *page, const char *method,
                     const char *params_json); // id > 0, 0 on failure
int32_t
sc_page_result(void *page,
               int32_t id); // 0 pending, 1 success, -1 error via sc_error
const char *sc_page_json(void *page, int32_t id); // Success JSON until forget.
void sc_page_forget(void *page,
                    int32_t id); // Use in finally, including on cancellation.

// Browser view. Coordinates and sizes are in DIPs. popup = 0 (view) or 1
// (popup).
int32_t sc_page_attach(void *page); // 0 if unavailable, -1 if headless.
void sc_page_detach(void *page);
void sc_page_visible(void *page, int32_t visible);
void sc_page_focus(void *page, int32_t focused);
void sc_page_origin(void *page, int32_t screen_x, int32_t screen_y);
int64_t
sc_page_revision(void *page); // Changes on paint and popup geometry/visibility.
typedef struct {
  int32_t x, y, width, height;
} ScRect;
ScRect sc_page_popup(void *page); // Empty when hidden.
// Only one native menu is active per page. It is separate from PET_POPUP.
// Coordinates are view-local DIPs. A zero serial means no pending menu.
typedef struct {
  uint64_t serial;
  int32_t x, y, count;
} ScContextMenu;
typedef struct {
  const char *label; // Borrowed until the next bridge call.
  int32_t parent;    // Index of an earlier submenu, or -1 for a root item.
  int32_t kind;      // 1 command, 2 checkbox, 3 radio, 4 separator, 5 submenu.
  int32_t enabled, checked;
} ScMenuItem;
ScContextMenu sc_page_menu(void *page);
ScMenuItem sc_page_menu_item(void *page, int32_t index);
// Complete the matching request exactly once. A negative index cancels it.
void sc_page_menu_finish(void *page, uint64_t serial, int32_t index);

typedef struct {
  void *payload;
  void (*retain)(void *);
  void (*release)(void *, uint32_t);
} ScOwner;
// A successful acquire owns one reference. Release it after import/copy.
// Device is an MTLDevice, ID3D12Device or current EGLDisplay. A GPU import
// returns a texture pointer (GLES name encoded in uintptr_t) and native format.
// Software frames carry BGRA premultiplied pixels. Width = 0 means no frame.
typedef struct {
  int32_t width, height;
  const void *texture;
  uint64_t format;
  const uint8_t *pixels;
  ScOwner owner;
} ScFrame;
ScFrame sc_page_frame(void *page, int32_t popup, const void *device);
// Subrectangle in texture pixels, excluding alignment padding.
ScRect sc_frame_visible(void *payload);
int32_t sc_frame_shared(void *payload);
void sc_frame_release(void *payload);
int32_t sc_frame_mode(void); // 1 stock SDK, 2 deferred SDK.
// Pointer kind: 0 move, 1 down, 2 up, 3 leave, 4 wheel, 5 capture lost. Button:
// 0 none, 1 left, 2 middle, 3 right. Flags: 1 shift, 2 ctrl, 4 alt, 8 cmd, 16
// left, 32 middle, 64 right. Wheel deltas in Chromium pixels.
void sc_page_pointer(void *page, int32_t kind, float x, float y, int32_t button,
                     int32_t clicks, int32_t flags, float wheel_x,
                     float wheel_y);
// Key kind: 0 raw down, 1 up, 2 char. vk = Windows virtual key.
// native_code = platform scan code. text = UTF-16 code unit (or 0).
void sc_page_key(void *page, int32_t kind, int32_t vk, int32_t native_code,
                 int32_t text, int32_t flags);
// Text kind: 0 commit, 1 compose, 2 cancel, 3 finish. Selection in UTF-16.
void sc_page_text(void *page, int32_t kind, const char *text,
                  int32_t selection_start, int32_t selection_end);
ScRect sc_page_caret(void *page);
void sc_page_edit(void *page, int32_t command);
int32_t sc_page_cursor(void *page);
#ifdef __cplusplus
}
#endif
