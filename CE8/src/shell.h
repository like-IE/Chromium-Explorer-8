#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string>
#include <vector>
#include <map>

#include "include/cef_app.h"
#include "include/cef_client.h"
#include "include/cef_browser.h"
#include "include/cef_command_line.h"
#include "include/cef_display_handler.h"
#include "include/cef_load_handler.h"
#include "include/wrapper/cef_helpers.h"

class Shell : public CefClient,
              public CefLifeSpanHandler,
              public CefLoadHandler,
              public CefDisplayHandler {
 public:
  explicit Shell(HINSTANCE hInstance);
  ~Shell() override;

  int Run(int nCmdShow, LPTSTR lpCmdLine);

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }

  // CefLifeSpanHandler
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

  // CefLoadHandler
  void OnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                   TransitionType transition_type) override;
  void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                 int httpStatusCode) override;
  void OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool isLoading,
                            bool canGoBack, bool canGoForward) override;
  void OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                   ErrorCode errorCode, const CefString& errorText,
                   const CefString& failedUrl) override;

  // CefDisplayHandler
  void OnTitleChange(CefRefPtr<CefBrowser> browser,
                     const CefString& title) override;

  // window helpers
  static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
  void CreateBrowser(const std::wstring& url);
  void ResizeBrowser();
  void Navigate(const std::wstring& url);
  void UpdateButtons();
  void ShowMenu(int cmdId, HMENU menu);
  void OnTabClick(int x);
  void OnTabMiddleClick(int x);
  void OnTabRightClick(POINT pt);
  void OnTabDragStart(int x);
  void OnTabDragMove(int x, int y);
  void OnTabDragEnd(int x, int y);
  int TabIndexAt(int x) const;
  int TabWidth() const;
  bool dragArmed_ = false;
  bool closingLock_ = false;
  // --- toolbar icon hover animation ---
  struct HoverBtn {
    HWND hwnd = nullptr;
    int anim = 0;        // 0..100
    int target = 0;      // 0 or 100
    HBITMAP bmpDim = nullptr;
    HBITMAP bmpColor = nullptr;
    HBRUSH brushBg = nullptr;
  };
  HoverBtn hov_[8];
  int hovCount_ = 0;
  int hoverIndex_ = -1;
  void PaintHoverButton(int idx, HDC dc, const RECT& rc);
  int HitHoverButton(HWND hwnd);
  void UpdateHoverAnimation();
  int dragFrom_ = -1;
  int dragX_ = 0;
  void SetStatus(const wchar_t* text);

 private:
  HINSTANCE hInst_;
  HFONT hFont_ = nullptr;   // Microsoft YaHei UI for the whole shell
  HWND hWnd_ = nullptr;
  HWND hPage_ = nullptr;         // child window hosting CEF browser
  HWND hAddr_ = nullptr;         // address edit
  HWND hSearch_ = nullptr;       // search box
  HWND hStatus_ = nullptr;       // status text
  HWND hZoom_ = nullptr;         // zoom combo
  HWND hBtnBack_ = nullptr;
  HWND hBtnFwd_ = nullptr;
  HWND hBtnRefresh_ = nullptr;
  HWND hBtnStop_ = nullptr;
  HWND hBtnGo_ = nullptr;
  HWND hBtnSearch_ = nullptr;
  HWND hTabStrip_ = nullptr;     // tab strip (owner drawn)
  HWND hBtnNewTab_ = nullptr;
  HWND hFavBar_ = nullptr;       // favourites bar placeholder
  HWND hCmdBar_ = nullptr;       // command bar placeholder
  std::vector<HWND> hMenuButtons_;
  std::vector<HWND> hIconButtons_;   // buttons that can show icons
  std::map<int, int> zoomPercent_;
  int zoomIndex_ = 3;
  int statusHeight_ = 22;
  int tabsHeight_ = 26;
  int favHeight_ = 24;
  int cmdHeight_ = 22;
  int menuHeight_ = 22;
  int toolHeight_ = 40;
  bool loading_ = false;
  bool canBack_ = false;
  bool canForward_ = false;
  int activeTab_ = 0;
  std::wstring pageTitle_;
  struct Tab {
    CefRefPtr<CefBrowser> browser;
    std::wstring title;
    std::wstring url;
    HWND host = nullptr;   // per-tab CEF parent window
    int width = 0;
    bool canBack = false;
    bool canForward = false;
    bool loading = false;
  };
  std::vector<Tab> tabs_;
  int active_ = -1;
  HWND pendingTabHost_ = nullptr;
  int pendingTabIndex_ = -1;
  void CreateTab(const std::wstring& url, bool activate = true);
  void ActivateTab(int index);
  void CloseTab(int index);
  void UpdateTabTitles();
  CefRefPtr<CefBrowser> browser_;
  std::wstring pendingUrl_;

  IMPLEMENT_REFCOUNTING(Shell);
  DISALLOW_COPY_AND_ASSIGN(Shell);
};
