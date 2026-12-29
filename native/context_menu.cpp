#include "page.h"

namespace {
// Chromium labels use '&' for keyboard mnemonics and '&&' for a literal '&'.
// The window menu API expects plain display text.
std::string MenuLabel(const CefString &label) {
  auto text = label.ToString();
  size_t out = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '&' && i + 1 < text.size())
      ++i;
    text[out++] = text[i];
  }
  text.resize(out);
  return text;
}
} // namespace

// CEF lends the model and its children only for the duration of RunContextMenu.
// Keep display order, including each submenu's parent, and retain only the
// continuation while the window handles the popup.
void Page::AppendMenu(CefRefPtr<CefMenuModel> model, int32_t parent) {
  for (size_t i = 0; i < model->GetCount(); ++i) {
    const auto kind = model->GetTypeAt(i);
    if (!model->IsVisibleAt(i) || kind == MENUITEMTYPE_NONE)
      continue;
    const auto index = static_cast<int32_t>(menu_items_.size());
    menu_items_.push_back({MenuLabel(model->GetLabelAt(i)), parent,
                           model->GetCommandIdAt(i), kind,
                           model->IsEnabledAt(i), model->IsCheckedAt(i)});
    if (kind == MENUITEMTYPE_SUBMENU)
      AppendMenu(model->GetSubMenuAt(i), index);
  }
}

bool Page::RunContextMenu(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
                          CefRefPtr<CefContextMenuParams> params,
                          CefRefPtr<CefMenuModel> model,
                          CefRefPtr<CefRunContextMenuCallback> callback) {
  if (closing || !focused || !surface->attached || !surface->visible) {
    callback->Cancel();
    return true;
  }
  menu_items_.clear();
  AppendMenu(model, -1);
  if (menu_items_.empty()) {
    callback->Cancel();
    return true;
  }
  menu_ = {menu_.serial + 1, params->GetXCoord(), params->GetYCoord(),
           static_cast<int32_t>(menu_items_.size())};
  menu_callback_ = std::move(callback);
  return true;
}

void Page::OnContextMenuDismissed(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>) {
  menu_callback_ = nullptr;
  menu_items_.clear();
}

ScContextMenu Page::PendingMenu() const {
  return menu_callback_ ? menu_ : ScContextMenu{};
}

ScMenuItem Page::MenuItem(int32_t index) const {
  if (!menu_callback_ || index < 0 || index >= menu_.count)
    return {};
  const auto &item = menu_items_[index];
  return {item.label.c_str(), item.parent, item.kind, item.enabled,
          item.checked};
}

void Page::FinishMenu(int32_t index) {
  // Continue and Cancel can synchronously re-enter OnContextMenuDismissed.
  auto callback = std::move(menu_callback_);
  if (!callback)
    return;
  if (index >= 0 && index < menu_.count) {
    const auto &item = menu_items_[index];
    if (item.enabled && item.kind != MENUITEMTYPE_SEPARATOR &&
        item.kind != MENUITEMTYPE_SUBMENU) {
      callback->Continue(item.command, CEF_EVENTFLAG_NONE);
      return;
    }
  }
  callback->Cancel();
}

extern "C" {
ScContextMenu sc_page_menu(void *handle) {
  auto *page = FindPage(handle);
  return page ? page->PendingMenu() : ScContextMenu{};
}

ScMenuItem sc_page_menu_item(void *handle, int32_t index) {
  auto *page = FindPage(handle);
  return page ? page->MenuItem(index) : ScMenuItem{};
}

void sc_page_menu_finish(void *handle, uint64_t serial, int32_t index) {
  auto *page = FindPage(handle);
  if (page && page->PendingMenu().serial == serial)
    page->FinishMenu(index);
}
}
