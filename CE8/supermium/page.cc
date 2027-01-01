#include "ce8/page.h"

#include <cmath>
#include <utility>

#include "base/functional/callback.h"
#include "base/strings/utf_string_conversions.h"
#include "components/input/native_web_keyboard_event.h"
#include "content/public/browser/host_zoom_map.h"
#include "content/public/browser/keyboard_event_processing_result.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/stop_find_action.h"
#include "net/base/net_errors.h"
#include "third_party/blink/public/mojom/frame/find_in_page.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/events/event.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/widget/widget.h"
#include "ui/views/win/hwnd_util.h"
#include "url/gurl.h"

namespace ce8 {
using content::NavigationController;
using content::WebContents;

Page::Page(const Host& host, HWND parent) : host_(host), parent_(parent) {}

Page::~Page() {
  Observe(nullptr);
  if (contents_) {
    contents_->SetDelegate(nullptr);
  }
  // Destroy the WebView before its non-owned WebContents.
  widget_.reset();
}

bool Page::Attach(content::BrowserContext* context) {
  RECT bounds = {};
  DWORD process = 0;
  if (!GetWindowThreadProcessId(parent_, &process) ||
      process != GetCurrentProcessId() || !GetClientRect(parent_, &bounds)) {
    return false;
  }
  WebContents::CreateParams create(context);
  create.initially_hidden = true;
  contents_ = WebContents::Create(create);
  if (!contents_) {
    return false;
  }

  widget_ = std::make_unique<views::Widget>();
  using Params = views::Widget::InitParams;
  Params params(Params::CLIENT_OWNS_WIDGET, Params::TYPE_WINDOW_FRAMELESS);
  params.bounds = gfx::Rect(0, 0, bounds.right, bounds.bottom);
  params.remove_standard_frame = true;
  widget_->Init(std::move(params));
  // A Win32 STATIC cannot be passed as an Aura NativeView. Reparent the
  // hidden native widget before the first Show so no top-level view flashes.
  HWND child = views::HWNDForWidget(widget_.get());
  if (!child) {
    return false;
  }
  LONG_PTR style = GetWindowLongPtrW(child, GWL_STYLE);
  style &= ~(WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_SYSMENU);
  SetWindowLongPtrW(child, GWL_STYLE, style | WS_CHILD | WS_CLIPSIBLINGS);
  SetParent(child, parent_);
  if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_CHILD) ||
      GetParent(child) != parent_ ||
      !SetWindowPos(child, nullptr, 0, 0, bounds.right, bounds.bottom,
                    SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED)) {
    return false;
  }
  auto* view = widget_->SetContentsView(std::make_unique<views::WebView>(context));
  view->SetWebContents(contents_.get());
  contents_->SetDelegate(this);
  Observe(contents_.get());
  return true;
}

bool Page::IsContentsActive(WebContents* contents) {
  return active_ && contents == contents_.get();
}

bool Page::HandleContextMenu(content::RenderFrameHost&,
                             const content::ContextMenuParams&) {
  // The sample shell's only menu item needs its debugging HTTP server.
  // Use the frame's existing page commands instead.
  if (active_) {
    Emit(PageMenu);
  }
  return true;
}

bool Page::FocusNativeWindow() {
  // Aura focus alone does not move Win32 keyboard input from an address edit
  // to a reparented HWND. Ignore requests queued before a tab/app switch.
  HWND child = views::HWNDForWidget(widget_.get());
  if (!active_ || !child || !IsWindowVisible(child) || GetParent(child) != parent_ ||
      GetAncestor(child, GA_ROOT) != GetForegroundWindow()) {
    return false;
  }
  if (GetFocus() != child) {
    ::SetFocus(child);
  }
  return GetFocus() == child;
}

void Page::ContentsMouseEvent(WebContents*, const ui::Event& event) {
  // The renderer handles the clicked frame and element itself.
  if (event.type() == ui::EventType::kMousePressed) {
    FocusNativeWindow();
  }
}

void Page::Emit(EventType event, int value, const std::wstring& text,
                const std::wstring& detail) {
  host_.notify(host_.context, event, parent_, value, text.c_str(), detail.c_str());
}

void Page::Execute(Action action, int value, const std::wstring& text) {
  auto& controller = contents_->GetController();
  switch (action) {
    case Navigate: {
      GURL url(base::WideToUTF16(text));
      const auto allowed = [](const GURL& target) {
        return target.is_valid() && (target.SchemeIsHTTPOrHTTPS() ||
                                     target.SchemeIsFile() || target.IsAboutBlank());
      };
      if (!allowed(url) && !(url.is_valid() && url.SchemeIs("view-source") &&
                             allowed(GURL(url.GetContent())))) {
        Emit(LoadFailed, 0, text, L"无法打开此地址。");
        return;
      }
      NavigationController::LoadURLParams params(url);
      params.transition_type = ui::PageTransitionFromInt(
          ui::PAGE_TRANSITION_TYPED | ui::PAGE_TRANSITION_FROM_ADDRESS_BAR);
      controller.LoadURLWithParams(params);
      break;
    }
    case SetVisible:
      // CE8 shows at most one WebContents. Update the delegate before Views
      // can synchronously query the active tab while showing or hiding it.
      active_ = value != 0;
      if (active_) {
        widget_->ShowInactive();
        // Track the initial transition as well as later tab activations.
        contents_->UpdateWebContentsVisibility(content::Visibility::VISIBLE);
      } else {
        alt_only_ = false;
        contents_->UpdateWebContentsVisibility(content::Visibility::HIDDEN);
        widget_->Hide();
      }
      break;
    case Focus:
      if (CanFocusPage(parent_) && FocusNativeWindow()) {
        widget_->GetContentsView()->RequestFocus();
        contents_->Focus();
      }
      break;
    case Back:
      if (controller.CanGoBack()) {
        controller.GoBack();
      }
      break;
    case Forward:
      if (controller.CanGoForward()) {
        controller.GoForward();
      }
      break;
    case Refresh:
      controller.Reload(content::ReloadType::NORMAL, true);
      break;
    case Stop:
      contents_->Stop();
      break;
    case Zoom:
      if (value > 0) {
        content::HostZoomMap::SetZoomLevel(contents_.get(),
                                          std::log(value / 100.0) / std::log(1.2));
      }
      break;
    case Find: {
      auto options = blink::mojom::FindOptions::New();
      options->forward = (value & 1) != 0;
      options->new_session = (value & 2) == 0;
      contents_->Find(++find_id_, base::WideToUTF16(text), std::move(options), true);
      break;
    }
    case StopFind:
      contents_->StopFinding(content::STOP_FIND_ACTION_CLEAR_SELECTION);
      break;
    case Source:
      if (controller.CanViewSource()) {
        Emit(Popup, 1, L"view-source:" +
                           base::UTF8ToWide(contents_->GetLastCommittedURL().spec()));
      }
      break;
    case Print:
      Emit(LinkHover, 0, L"此开发版本暂不支持打印。");
      break;
    case Undo:
      contents_->Undo();
      break;
    case Cut:
      contents_->Cut();
      break;
    case Copy:
      contents_->Copy();
      break;
    case Paste:
      contents_->Paste();
      break;
    case SelectAll:
      contents_->SelectAll();
      break;
    default:
      break;
  }
}

void Page::LoadingState() {
  auto& controller = contents_->GetController();
  Emit(Loading, (contents_->IsLoading() ? 1 : 0) |
                    (controller.CanGoBack() ? 2 : 0) |
                    (controller.CanGoForward() ? 4 : 0));
}

void Page::DidStartLoading() {
  LoadingState();
}

void Page::DidStopLoading() {
  LoadingState();
}

void Page::DidFinishNavigation(content::NavigationHandle* handle) {
  if (!handle->IsInPrimaryMainFrame()) {
    return;
  }
  auto error = handle->GetNetErrorCode();
  if (error != net::ERR_ABORTED && (error != net::OK || handle->IsErrorPage())) {
    Emit(LoadFailed, 0, base::UTF8ToWide(handle->GetURL().spec()),
         base::UTF8ToWide(net::ErrorToString(error)));
  } else if (handle->HasCommitted()) {
    Emit(UrlChanged, 0, base::UTF8ToWide(contents_->GetVisibleURL().spec()));
  }
}

void Page::LoadProgressChanged(double progress) {
  Emit(Progress, static_cast<int>(progress * 100));
}

void Page::TitleWasSet(content::NavigationEntry*) {
  Emit(TitleChanged, 0, base::UTF16ToWide(contents_->GetTitle()));
}

void Page::PrimaryMainFrameRenderProcessGone(base::TerminationStatus) {
  Emit(LoadFailed, 0, base::UTF8ToWide(contents_->GetVisibleURL().spec()),
       L"网页进程已退出，请刷新重试。");
}

void Page::UpdateTargetURL(WebContents*, const GURL& url) {
  Emit(LinkHover, 0, base::UTF8ToWide(url.spec()));
}

void Page::CloseContents(WebContents*) {
  // Defer deletion until this callback has returned.
  Submit(ClosePage, parent_, 0, L"");
}

void Page::CanDownload(const GURL& url, const std::string& method,
                       base::OnceCallback<void(bool)> callback) {
  const auto& page = contents_->GetLastCommittedURL();
  const bool allowed = active_ && method == "GET" && page.SchemeIsHTTPOrHTTPS() &&
      url.is_valid() && url.SchemeIsHTTPOrHTTPS() && !url.has_username() &&
      !url.has_password() && (!page.SchemeIsCryptographic() || url.SchemeIsCryptographic());
  std::move(callback).Run(allowed);
}

content::KeyboardEventProcessingResult Page::PreHandleKeyboardEvent(
    WebContents*, const input::NativeWebKeyboardEvent& event) {
  using Input = blink::WebInputEvent;
  using Result = content::KeyboardEventProcessingResult;
  int command = 0;
  if (event.GetType() == Input::Type::kRawKeyDown ||
      event.GetType() == Input::Type::kKeyDown) {
    alt_only_ = event.windows_key_code == VK_MENU;
    if (!alt_only_) {
      const int modifiers = event.GetModifiers();
      command = host_.shortcut(event.windows_key_code,
                               (modifiers & Input::kControlKey) != 0,
                               (modifiers & Input::kShiftKey) != 0,
                               (modifiers & Input::kAltKey) != 0);
    }
  } else if (alt_only_ && event.GetType() == Input::Type::kKeyUp &&
             event.windows_key_code == VK_MENU) {
    alt_only_ = false;
    command = host_.shortcut(VK_F10, false, false, false);
  }
  if (!command) {
    return Result::NOT_HANDLED;
  }
  Emit(Shortcut, command);
  return Result::HANDLED;
}

void Page::OpenTab(const GURL& url, WindowOpenDisposition disposition, bool gesture) {
  if (gesture && url.is_valid() && url.SchemeIsHTTPOrHTTPS() &&
      (disposition == WindowOpenDisposition::NEW_FOREGROUND_TAB ||
       disposition == WindowOpenDisposition::NEW_BACKGROUND_TAB ||
       disposition == WindowOpenDisposition::NEW_WINDOW ||
       disposition == WindowOpenDisposition::NEW_POPUP)) {
    Emit(Popup, disposition != WindowOpenDisposition::NEW_BACKGROUND_TAB,
         base::UTF8ToWide(url.spec()));
  }
}

WebContents* Page::OpenURLFromTab(
    WebContents* source, const content::OpenURLParams& params,
    base::OnceCallback<void(content::NavigationHandle&)> callback) {
  if (params.disposition != WindowOpenDisposition::CURRENT_TAB) {
    OpenTab(params.url, params.disposition, params.user_gesture);
    return nullptr;
  }
  // WebContentsDelegate permits a null source for a current-tab navigation.
  auto* target = source ? source : contents_.get();
  if (!target) {
    return nullptr;
  }
  auto handle = target->GetController().LoadURLWithParams(
      NavigationController::LoadURLParams(params));
  if (callback && handle) {
    std::move(callback).Run(*handle);
  }
  return target;
}

WebContents* Page::AddNewContents(
    WebContents*, std::unique_ptr<WebContents>, const GURL& url,
    WindowOpenDisposition disposition, const blink::mojom::WindowFeatures&,
    bool gesture, bool* blocked) {
  if (blocked) {
    *blocked = true;
  }
  OpenTab(url, disposition, gesture);
  return nullptr;
}
}  // namespace ce8
