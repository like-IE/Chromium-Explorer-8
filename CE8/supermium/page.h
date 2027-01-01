#pragma once

#include <memory>
#include <string>

#include "ce8/src/engine.h"
#include "content/public/browser/web_contents_delegate.h"
#include "content/public/browser/web_contents_observer.h"

namespace content {
class BrowserContext;
}

namespace views {
class Widget;
}

namespace ce8 {
// Owned and destroyed on Chromium's UI thread. Win32 owns only the parent.
class Page final : public content::WebContentsDelegate,
                   public content::WebContentsObserver {
 public:
  Page(const Host& host, HWND parent);
  ~Page() override;
  bool Attach(content::BrowserContext* context);
  void Execute(Action action, int value, const std::wstring& text);

 private:
  void Emit(EventType event, int value = 0, const std::wstring& text = L"",
            const std::wstring& detail = L"");
  void LoadingState();
  bool FocusNativeWindow();
  void OpenTab(const GURL& url, WindowOpenDisposition disposition, bool gesture);
  void DidStartLoading() override;
  void DidStopLoading() override;
  void DidFinishNavigation(content::NavigationHandle* handle) override;
  void LoadProgressChanged(double progress) override;
  void TitleWasSet(content::NavigationEntry*) override;
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override;
  void UpdateTargetURL(content::WebContents*, const GURL& url) override;
  bool IsContentsActive(content::WebContents*) override;
  bool HandleContextMenu(content::RenderFrameHost&,
                         const content::ContextMenuParams&) override;
  void ContentsMouseEvent(content::WebContents*, const ui::Event& event) override;
  void CloseContents(content::WebContents*) override;
  void CanDownload(const GURL&, const std::string&,
                   base::OnceCallback<void(bool)> callback) override;
  content::KeyboardEventProcessingResult PreHandleKeyboardEvent(
      content::WebContents*, const input::NativeWebKeyboardEvent&) override;
  content::WebContents* OpenURLFromTab(
      content::WebContents*, const content::OpenURLParams&,
      base::OnceCallback<void(content::NavigationHandle&)>) override;
  content::WebContents* AddNewContents(
      content::WebContents*, std::unique_ptr<content::WebContents>,
      const GURL&, WindowOpenDisposition, const blink::mojom::WindowFeatures&,
      bool gesture, bool* blocked) override;

  Host host_;
  HWND parent_;
  std::unique_ptr<content::WebContents> contents_;
  std::unique_ptr<views::Widget> widget_;
  int find_id_ = 0;
  bool active_ = false;
  bool alt_only_ = false;
};

void Submit(Action action, HWND parent, int value, const wchar_t* text);
}  // namespace ce8
