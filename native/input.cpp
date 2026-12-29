#include "page.h"
#include <algorithm>
#include <climits>

namespace {
uint32_t Modifiers(int flags) {
  uint32_t result = 0;
  if (flags & 1)
    result |= CEF_EVENTFLAG_SHIFT_DOWN;
  if (flags & 2)
    result |= CEF_EVENTFLAG_CONTROL_DOWN;
  if (flags & 4)
    result |= CEF_EVENTFLAG_ALT_DOWN;
  if (flags & 8)
    result |= CEF_EVENTFLAG_COMMAND_DOWN;
  if (flags & 16)
    result |= CEF_EVENTFLAG_LEFT_MOUSE_BUTTON;
  if (flags & 32)
    result |= CEF_EVENTFLAG_MIDDLE_MOUSE_BUTTON;
  if (flags & 64)
    result |= CEF_EVENTFLAG_RIGHT_MOUSE_BUTTON;
  return result;
}

int Cursor(cef_cursor_type_t type) {
  switch (type) {
  case CT_IBEAM:
  case CT_VERTICALTEXT:
    return 1;
  case CT_HAND:
    return 2;
  case CT_CROSS:
    return 3;
  case CT_MOVE:
    return 4;
  case CT_NOTALLOWED:
  case CT_NODROP:
    return 5;
  case CT_EASTRESIZE:
  case CT_WESTRESIZE:
  case CT_EASTWESTRESIZE:
  case CT_COLUMNRESIZE:
    return 6;
  case CT_NORTHRESIZE:
  case CT_SOUTHRESIZE:
  case CT_NORTHSOUTHRESIZE:
  case CT_ROWRESIZE:
    return 7;
  case CT_WAIT:
  case CT_PROGRESS:
    return 8;
  default:
    return 0;
  }
}
} // namespace

bool Page::OnCursorChange(CefRefPtr<CefBrowser>, CefCursorHandle,
                          cef_cursor_type_t type, const CefCursorInfo &) {
  int cursor = Cursor(type);
  if (cursor != surface->cursor) {
    surface->cursor = cursor;
    ++surface->revision;
  }
  return true;
}

extern "C" {
int32_t sc_page_cursor(void *handle) {
  auto *page = FindPage(handle);
  return page ? page->surface->cursor : 0;
}

void sc_page_origin(void *handle, int32_t x, int32_t y) {
  if (auto *page = FindPage(handle)) {
    page->surface->screen_x = x;
    page->surface->screen_y = y;
  }
}

void sc_page_focus(void *handle, int32_t focused) {
  if (auto *page = FindPage(handle)) {
    page->focused = focused != 0;
    if (!focused)
      page->FinishMenu();
    if (auto host = page->Host())
      host->SetFocus(page->focused);
  }
}

void sc_page_visible(void *handle, int32_t visible) {
  if (auto *page = FindPage(handle)) {
    if (!visible)
      page->FinishMenu();
    page->surface->SetVisible(visible != 0);
    if (auto host = page->Host()) {
      host->WasHidden(!visible);
      if (visible)
        host->Invalidate(PET_VIEW);
    }
  }
}

int32_t sc_page_attach(void *handle) {
  auto *page = FindPage(handle);
  if (!page || page->surface->attached)
    return 0;
  if (!page->surface->CapturesFrames())
    return -1;
  page->surface->attached = true;
  sc_page_visible(handle, 1);
  return 1;
}

void sc_page_detach(void *handle) {
  auto *page = FindPage(handle);
  if (!page || !page->surface->attached)
    return;
  page->surface->attached = false;
  sc_page_focus(handle, 0);
  sc_page_visible(handle, 0);
}

void sc_page_pointer(void *handle, int32_t kind, float x, float y,
                     int32_t button, int32_t clicks, int32_t flags, float dx,
                     float dy) {
  auto *page = FindPage(handle);
  if (!page || !page->Host())
    return;
  auto host = page->Host();
  if (kind == 5) {
    host->SendCaptureLostEvent();
    return;
  }
  if (kind == 4) {
    CefWheelInputEvent wheel;
    wheel.x = x;
    wheel.y = y;
    wheel.screen_x = page->surface->screen_x + x;
    wheel.screen_y = page->surface->screen_y + y;
    wheel.delta_x = dx;
    wheel.delta_y = dy;
    wheel.delta_units = CEF_GESTURE_SCROLL_PRECISE_PIXEL;
    wheel.modifiers = Modifiers(flags);
    host->SendWheelEvent(wheel);
    return;
  }
  CefMouseInputEvent mouse;
  mouse.x = x;
  mouse.y = y;
  mouse.screen_x = page->surface->screen_x + x;
  mouse.screen_y = page->surface->screen_y + y;
  mouse.pointer_type = CEF_POINTER_TYPE_MOUSE;
  mouse.pointer_id = INT_MAX;
  mouse.device_id = -1;
  mouse.button = button >= 1 && button <= 3
                     ? static_cast<cef_mouse_button_type_t>(button - 1)
                     : CEF_MOUSE_BUTTON_NONE;
  mouse.modifiers = Modifiers(flags);
  mouse.click_count = std::max(0, clicks);
  switch (kind) {
  case 0:
    mouse.type = CEF_MOUSE_EVENT_MOVE;
    break;
  case 1:
    mouse.type = CEF_MOUSE_EVENT_DOWN;
    break;
  case 2:
    mouse.type = CEF_MOUSE_EVENT_UP;
    break;
  case 3:
    mouse.type = CEF_MOUSE_EVENT_LEAVE;
    break;
  default:
    return;
  }
  host->SendMouseEvent(mouse);
}

void sc_page_key(void *handle, int32_t kind, int32_t vk, int32_t code,
                 int32_t text, int32_t flags) {
  auto *page = FindPage(handle);
  if (!page || !page->Host())
    return;
  CefKeyEvent key;
  key.size = sizeof(cef_key_event_t);
  key.type = kind == 0   ? CEF_KEY_EVENT_RAWKEYDOWN
             : kind == 1 ? CEF_KEY_EVENT_KEYUP
                         : CEF_KEY_EVENT_CHAR;
  key.windows_key_code = vk;
#if defined(_WIN32)
  // CEF expects the native WM_KEYDOWN/WM_KEYUP lParam, including E0, Alt
  // and transition flags. Text events are delivered separately.
  UINT scan = static_cast<UINT>(code);
  if (!scan) {
    const UINT mapped = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX);
    scan = (mapped & 0xff) | ((mapped & 0xff00) == 0xe000 ? 0x100 : 0);
  }
  key.native_key_code = static_cast<int>(1u | ((scan & 0x1ffu) << 16) |
                                         ((flags & 4) ? (1u << 29) : 0) |
                                         (kind == 1 ? 0xc0000000u : 0));
  key.is_system_key = (flags & 4) != 0;
#else
  key.native_key_code = code;
#endif
  key.character = key.unmodified_character = static_cast<char16_t>(text);
  key.modifiers = Modifiers(flags);
  page->Host()->SendKeyEvent(key);
}

void sc_page_text(void *handle, int32_t kind, const char *text, int32_t start,
                  int32_t end) {
  auto *page = FindPage(handle);
  if (!page || !page->Host())
    return;
  auto host = page->Host();
  const CefString value(text ? text : "");
  const auto replace = CefRange::InvalidRange();
  switch (kind) {
  case 0:
    host->ImeCommitText(value, replace, 0);
    break;
  case 1: {
    const int length = static_cast<int>(value.length());
    const CefRange selection(std::clamp(start, 0, length),
                             std::clamp(end, 0, length));
    CefCompositionUnderline line;
    line.range = CefRange(0, length);
    line.color = 0xff202020;
    host->ImeSetComposition(value, {line}, replace, selection);
    break;
  }
  case 2:
    host->ImeCancelComposition();
    break;
  case 3:
    host->ImeFinishComposingText(false);
    break;
  }
}

void sc_page_edit(void *handle, int32_t action) {
  auto *page = FindPage(handle);
  if (!page || !page->browser)
    return;
  auto frame = page->browser->GetFocusedFrame();
  if (!frame)
    return;
  switch (action) {
  case 0:
    frame->SelectAll();
    break;
  case 1:
    frame->Copy();
    break;
  case 2:
    frame->Cut();
    break;
  case 3:
    frame->Paste();
    break;
  case 4:
    frame->Undo();
    break;
  case 5:
    frame->Redo();
    break;
  }
}
}
