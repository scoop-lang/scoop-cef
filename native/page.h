#pragma once
#include "include/cef_client.h"
#include "surface.h"
#include <map>
#include <string>
#include <vector>

class Page final : public CefClient,
                   public CefLifeSpanHandler,
                   public CefContextMenuHandler,
                   public CefLoadHandler,
                   public CefRequestHandler,
                   public CefDisplayHandler,
                   public CefDevToolsMessageObserver {
public:
  explicit Page(CefRefPtr<Surface> target) : surface(target) {}
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefRenderHandler> GetRenderHandler() override { return surface; }
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override {
    return this;
  }
  bool RunContextMenu(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
                      CefRefPtr<CefContextMenuParams> params,
                      CefRefPtr<CefMenuModel> model,
                      CefRefPtr<CefRunContextMenuCallback> callback) override;
  void OnContextMenuDismissed(CefRefPtr<CefBrowser>,
                              CefRefPtr<CefFrame>) override;
  ScContextMenu PendingMenu() const;
  ScMenuItem MenuItem(int32_t index) const;
  void FinishMenu(int32_t index = -1);

  // A new top-level browser needs its own Page and explicit owner. Select
  // menus are OSR paint layers and do not pass through this hook.
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int,
                     const CefString &, const CefString &,
                     CefLifeSpanHandler::WindowOpenDisposition, bool,
                     const CefPopupFeatures &, CefWindowInfo &,
                     CefRefPtr<CefClient> &, CefBrowserSettings &,
                     CefRefPtr<CefDictionaryValue> &, bool *) override {
    return true;
  }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser>) override;
  void OnLoadingStateChange(CefRefPtr<CefBrowser>, bool loading, bool,
                            bool) override;
  void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                   ErrorCode code, const CefString &message,
                   const CefString &url) override;
  void OnTitleChange(CefRefPtr<CefBrowser>, const CefString &value) override {
    title = value;
  }
  void OnAddressChange(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                       const CefString &address) override;
  bool OnCursorChange(CefRefPtr<CefBrowser>, CefCursorHandle, cef_cursor_type_t,
                      const CefCursorInfo &) override;
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int id, bool success,
                              const void *data, size_t length) override;
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>,
                                 TerminationStatus status, int code,
                                 const CefString &message) override;
  void Close();
  void FailPending(const std::string &reason);
  int Call(const char *method, const char *json);
  CefRefPtr<CefBrowserHost> Host() const {
    return browser && !closing ? browser->GetHost() : nullptr;
  }

  struct Reply {
    int status = 0;
    std::string json;
  };
  std::map<int, Reply> replies;
  CefRefPtr<Surface> surface;
  CefRefPtr<CefBrowser> browser;
  bool ready = false, closing = false, closed = false, released = false;
  bool focused = false, loaded = false;
  std::string title, url, load_error, fatal_error;

private:
  struct MenuEntry {
    std::string label;
    int32_t parent, command, kind;
    bool enabled, checked;
  };
  std::vector<MenuEntry> menu_items_;
  ScContextMenu menu_{};
  CefRefPtr<CefRunContextMenuCallback> menu_callback_;
  void AppendMenu(CefRefPtr<CefMenuModel> model, int32_t parent);

  int last_request_ = 0;
  bool dispatching_ = false;
  CefRefPtr<CefRegistration> observer_;
  void CloseHost();
  IMPLEMENT_REFCOUNTING(Page);
};

// Handles are validated on the browser UI thread. No CEF callback enters Scoop.
Page *FindPage(void *handle);
void SetError(std::string error);
bool ValidSize(int width, int height, float scale);
