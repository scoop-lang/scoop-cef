// CEF links against a libgcc unwinder and a pre-glibc-2.34 libpthread ABI.
// Load that C++ dependency graph locally, across the bridge's plain C boundary.
// Keep the module loaded for the lifetime of the process, as required by CEF.
#include "cef_bridge.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>

#define SC_FUNCTIONS(X)                                                        \
  X(int32_t, sc_pump, (void), (), -1)                                          \
  X(int32_t, sc_shutdown, (void), (), 0)                                       \
  X(void *, sc_context_create, (const char *name), (name), NULL)               \
  X(void, sc_context_release, (void *value), (value), (void)0)                 \
  X(void *, sc_page_create,                                                    \
    (void *ctx, int32_t w, int32_t h, float scale, int32_t gpu),               \
    (ctx, w, h, scale, gpu), NULL)                                             \
  X(int32_t, sc_page_ready, (void *p), (p), -1)                                \
  X(void, sc_page_close, (void *p), (p), (void)0)                              \
  X(int32_t, sc_page_resize, (void *p, int32_t w, int32_t h, float scale),     \
    (p, w, h, scale), 0)                                                       \
  X(int32_t, sc_page_loaded, (void *p), (p), -1)                               \
  X(const char *, sc_page_url, (void *p), (p), NULL)                           \
  X(const char *, sc_page_title, (void *p), (p), NULL)                         \
  X(int32_t, sc_page_call, (void *p, const char *method, const char *json),    \
    (p, method, json), 0)                                                      \
  X(int32_t, sc_page_result, (void *p, int32_t id), (p, id), -1)               \
  X(const char *, sc_page_json, (void *p, int32_t id), (p, id), NULL)          \
  X(void, sc_page_forget, (void *p, int32_t id), (p, id), (void)0)             \
  X(int32_t, sc_page_attach, (void *p), (p), 0)                                \
  X(void, sc_page_detach, (void *p), (p), (void)0)                             \
  X(void, sc_page_visible, (void *p, int32_t visible), (p, visible), (void)0)  \
  X(void, sc_page_focus, (void *p, int32_t focused), (p, focused), (void)0)    \
  X(void, sc_page_origin, (void *p, int32_t x, int32_t y), (p, x, y), (void)0) \
  X(int64_t, sc_page_revision, (void *p), (p), 0)                              \
  X(ScRect, sc_page_popup, (void *p), (p), (ScRect){0})                        \
  X(ScContextMenu, sc_page_menu, (void *p), (p), (ScContextMenu){0})           \
  X(ScMenuItem, sc_page_menu_item, (void *p, int32_t index), (p, index),       \
    (ScMenuItem){0})                                                           \
  X(void, sc_page_menu_finish, (void *p, uint64_t id, int32_t index),          \
    (p, id, index), (void)0)                                                   \
  X(ScFrame, sc_page_frame, (void *p, int32_t popup, const void *device),      \
    (p, popup, device), (ScFrame){0})                                          \
  X(ScRect, sc_frame_visible, (void *frame), (frame), (ScRect){0})             \
  X(int32_t, sc_frame_shared, (void *frame), (frame), 0)                       \
  X(void, sc_frame_release, (void *frame), (frame), (void)0)                   \
  X(int32_t, sc_frame_mode, (void), (), 0)                                     \
  X(void, sc_page_pointer,                                                     \
    (void *p, int32_t kind, float x, float y, int32_t button, int32_t clicks,  \
     int32_t flags, float dx, float dy),                                       \
    (p, kind, x, y, button, clicks, flags, dx, dy), (void)0)                   \
  X(void, sc_page_key,                                                         \
    (void *p, int32_t kind, int32_t vk, int32_t code, int32_t text,            \
     int32_t flags),                                                           \
    (p, kind, vk, code, text, flags), (void)0)                                 \
  X(void, sc_page_text,                                                        \
    (void *p, int32_t kind, const char *text, int32_t start, int32_t end),     \
    (p, kind, text, start, end), (void)0)                                      \
  X(ScRect, sc_page_caret, (void *p), (p), (ScRect){0})                        \
  X(void, sc_page_edit, (void *p, int32_t action), (p, action), (void)0)       \
  X(int32_t, sc_page_cursor, (void *p), (p), 0)                                \
  X(void, sc_collect_frames, (const void *display), (display), (void)0)

#define DECLARE(type, name, params, args, fallback)                            \
  static type(*name##_impl) params;
SC_FUNCTIONS(DECLARE)
static __typeof__(sc_initialize) *sc_initialize_impl;
static __typeof__(sc_error) *sc_error_impl;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static char failure[1024];

static void load(void) {
  void *module = dlopen("$ORIGIN/libscoop_cef_impl.so", RTLD_NOW | RTLD_LOCAL);
  if (!module)
    goto fail;
#define LOAD(type, name, params, args, fallback)                               \
  if (!(name##_impl = dlsym(module, #name)))                                   \
    goto fail;
  LOAD(, sc_initialize, , , )
  LOAD(, sc_error, , , )
  SC_FUNCTIONS(LOAD)
  return;

fail:
  snprintf(failure, sizeof(failure), "Cannot load CEF bridge: %s", dlerror());
}

static int available(void) {
  pthread_once(&once, load);
  return !failure[0];
}

int32_t sc_initialize(const char *root, int32_t ui) {
  return available() ? sc_initialize_impl(root, ui) : 0;
}

const char *sc_error(void) { return available() ? sc_error_impl() : failure; }

#define FORWARD(type, name, params, args, fallback)                            \
  type name params { return available() ? name##_impl args : fallback; }
SC_FUNCTIONS(FORWARD)
