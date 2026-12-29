#include "page.h"
#include "include/base/cef_bind.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include <cmath>

bool ValidSize(int width, int height, float scale) {
  return width > 0 && height > 0 && std::isfinite(scale) && scale > 0 &&
         width * double(scale) <= INT_MAX && height * double(scale) <= INT_MAX;
}

void Page::OnAfterCreated(CefRefPtr<CefBrowser> value) {
  browser = value;
  if (closing) {
    CefPostTask(TID_UI,
                base::BindOnce(&Page::CloseHost, CefRefPtr<Page>(this)));
    return;
  }
  auto host = browser->GetHost();
  observer_ = host->AddDevToolsMessageObserver(this);
  if (!observer_) {
    fatal_error = "Could not attach the DevTools observer";
    Close();
    return;
  }
  if (!surface->visible)
    host->WasHidden(true);
  if (focused)
    host->SetFocus(true);
}

void Page::Close() {
  if (closing)
    return;
  closing = true;
  FinishMenu();
  surface->SetVisible(false);
  FailPending("Page closed");
  // Do not destroy the DevTools target from inside one of its own callbacks.
  if (browser)
    CefPostTask(TID_UI,
                base::BindOnce(&Page::CloseHost, CefRefPtr<Page>(this)));
}

void Page::CloseHost() {
  observer_ = nullptr;
  if (browser)
    browser->GetHost()->CloseBrowser(true);
}

void Page::OnBeforeClose(CefRefPtr<CefBrowser>) {
  closing = closed = true;
  surface->SetVisible(false);
  observer_ = nullptr;
  browser = nullptr;
  FailPending("Browser closed");
}

void Page::OnAddressChange(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                           const CefString &value) {
  if (frame->IsMain())
    url = value;
}

void Page::OnLoadingStateChange(CefRefPtr<CefBrowser> value, bool loading, bool,
                                bool) {
  if (closing)
    return;
  loaded = !loading;
  if (loading) {
    FinishMenu();
    load_error.clear();
  } else {
    if (auto frame = value->GetMainFrame())
      url = frame->GetURL();
    ready = true;
  }
}

void Page::OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                       ErrorCode code, const CefString &message,
                       const CefString &address) {
  if (frame->IsMain() && code != ERR_ABORTED)
    load_error = message.ToString() + " (" + std::to_string(code) +
                 "): " + address.ToString();
}

void Page::FailPending(const std::string &reason) {
  for (auto &[id, reply] : replies)
    if (!reply.status)
      reply = {-1, reason};
}

void Page::OnRenderProcessTerminated(CefRefPtr<CefBrowser>,
                                     TerminationStatus status, int code,
                                     const CefString &message) {
  if (closing)
    return;
  fatal_error = "Renderer terminated (" + std::to_string(status) + ", " +
                std::to_string(code) + "): " + message.ToString();
  FailPending(fatal_error);
  Close();
}

void Page::OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) {
  FailPending("DevTools agent detached");
}

int Page::Call(const char *method, const char *json) {
  if (!ready || !Host() || !method || !*method || !json) {
    SetError("Page is not ready or the DevTools method is empty");
    return 0;
  }
  auto params = CefParseJSON(CefString(json), JSON_PARSER_RFC);
  if (!params || params->GetType() != VTYPE_DICTIONARY) {
    SetError("DevTools parameters must be a JSON object");
    return 0;
  }
  if (last_request_ >= INT_MAX - 1) {
    SetError("DevTools message ID overflow");
    return 0;
  }
  // Let CEF allocate the ID. A method may reply inline during dispatch.
  dispatching_ = true;
  const int id =
      Host()->ExecuteDevToolsMethod(0, method, params->GetDictionary());
  dispatching_ = false;
  if (id <= 0) {
    SetError("Could not dispatch DevTools method " + std::string(method));
    return 0;
  }
  last_request_ = id;
  replies.try_emplace(id);
  return id;
}

void Page::OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int id, bool success,
                                  const void *data, size_t length) {
  // Only a new ID can be a synchronous reply. Never resurrect a cancelled
  // request that happens to finish while a different call is dispatched.
  if (dispatching_ && id > last_request_)
    replies.try_emplace(id);
  auto it = replies.find(id);
  if (it == replies.end() || it->second.status)
    return;
  it->second.status = success ? 1 : -1;
  it->second.json =
      length ? std::string(static_cast<const char *>(data), length) : "{}";
}

extern "C" {
int32_t sc_page_ready(void *handle) {
  auto *page = FindPage(handle);
  return page ? int(page->ready) : -1;
}

int32_t sc_page_resize(void *handle, int32_t width, int32_t height,
                       float scale) {
  auto *page = FindPage(handle);
  if (!page)
    return 0;
  if (!ValidSize(width, height, scale)) {
    SetError("Invalid viewport dimensions or scale");
    return 0;
  }
  auto &surface = *page->surface;
  if (surface.bounds.width == width && surface.bounds.height == height &&
      surface.scale == scale)
    return 1;
  const bool changed = surface.scale != scale;
  surface.Resize(width, height, scale);
  if (auto host = page->Host()) {
    if (changed)
      host->NotifyScreenInfoChanged();
    host->WasResized();
  }
  return 1;
}

int32_t sc_page_loaded(void *handle) {
  auto *page = FindPage(handle);
  if (!page)
    return -1;
  if (!page->load_error.empty()) {
    SetError(page->load_error);
    return -1;
  }
  return int(page->loaded);
}

const char *sc_page_url(void *handle) {
  auto *page = FindPage(handle);
  return page ? page->url.c_str() : nullptr;
}
const char *sc_page_title(void *handle) {
  auto *page = FindPage(handle);
  return page ? page->title.c_str() : nullptr;
}
int32_t sc_page_call(void *handle, const char *method, const char *params) {
  auto *page = FindPage(handle);
  return page ? page->Call(method, params) : 0;
}
int32_t sc_page_result(void *handle, int32_t id) {
  auto *page = FindPage(handle);
  if (!page)
    return -1;
  auto reply = page->replies.find(id);
  if (reply == page->replies.end()) {
    SetError("Unknown DevTools request");
    return -1;
  }
  if (reply->second.status < 0)
    SetError(reply->second.json);
  return reply->second.status;
}
const char *sc_page_json(void *handle, int32_t id) {
  auto *page = FindPage(handle);
  if (!page)
    return nullptr;
  auto reply = page->replies.find(id);
  return reply != page->replies.end() && reply->second.status == 1
             ? reply->second.json.c_str()
             : nullptr;
}
void sc_page_forget(void *handle, int32_t id) {
  if (auto *page = FindPage(handle))
    page->replies.erase(id);
}
ScFrame sc_page_frame(void *handle, int32_t popup, const void *device) {
  auto *page = FindPage(handle);
  return page ? page->surface->Acquire(popup, device) : ScFrame{};
}
int64_t sc_page_revision(void *handle) {
  auto *page = FindPage(handle);
  return page ? page->surface->revision : 0;
}
ScRect sc_page_popup(void *handle) {
  auto *page = FindPage(handle);
  return page ? page->surface->popup : ScRect{};
}
ScRect sc_page_caret(void *handle) {
  auto *page = FindPage(handle);
  return page ? page->surface->caret : ScRect{};
}
}
