#include "chrome.h"
#include <dwmapi.h>
#include <versionhelpers.h>
#include <cstdio>
#pragma comment(lib,"dwmapi.lib")
#include <uxtheme.h>
#pragma comment(lib,"uxtheme.lib")
#pragma comment(lib,"comctl32.lib")
#pragma comment(linker,"/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

using namespace chrome;

std::wstring ModuleDir() {
  wchar_t file[MAX_PATH] = {};
  GetModuleFileNameW(nullptr,file,MAX_PATH);
  std::wstring path(file);
  return path.substr(0,path.find_last_of(L'\\'));
}

namespace {
const wchar_t kClass[] = L"CELikeIE8Shell";
const UINT kStart = WM_APP + 9;
void Trace(const char* phase) {
  if (!GetEnvironmentVariableW(L"CE8_STARTUP_TRACE",nullptr,0)) return;
  FILE* file = nullptr;
  if (!_wfopen_s(&file,(ModuleDir()+L"\\startup.log").c_str(),L"a")) {
    fprintf(file,"%lu %llu %s\n",GetCurrentProcessId(),GetTickCount64(),phase);
    fclose(file);
  }
}

int KeyCommand(int key, bool ctrl, bool shift, bool alt) {
  if (ctrl && !alt) {
    if (key>='1' && key<='9') return TabNumber+key-'1';
    switch (key) {
      case 'L': case 'O': return FocusAddress;
      case 'E': return FocusSearch;
      case 'T': return shift ? Reopen : NewTab;
      case 'K': return Duplicate;
      case 'W': case VK_F4: return CloseTabCmd;
      case VK_TAB: return shift ? PreviousTab : NextTab;
      case 'Q': return QuickTabs;
      case 'D': return AddFavorite;
      case 'I': return Favorites;
      case 'H': return History;
      case 'F': return Find;
      case 'P': return Print;
      case 'U': return Source;
      case 'R': return Refresh;
      case VK_ADD: case VK_OEM_PLUS: return ZoomIn;
      case VK_SUBTRACT: case VK_OEM_MINUS: return ZoomOut;
      case '0': case VK_NUMPAD0: return ZoomReset;
    }
  } else if (alt && !ctrl) {
    switch (key) {
      case VK_LEFT: return Back;
      case VK_RIGHT: return Forward;
      case VK_HOME: return Home;
      case 'D': return FocusAddress;
      case 'F': return MenuFile;
      case 'E': return MenuEdit;
      case 'V': return MenuView;
      case 'A': return MenuFav;
      case 'T': return MenuTools;
      case 'H': return MenuAssistance;
      case 'P': return Page;
      case 'S': return Safety;
      case 'O': return Tools;
      case 'C': return Favorites;
      case VK_F4: return ExitShell;
    }
  } else if (!ctrl && !alt) {
    switch (key) {
      case VK_ESCAPE: return Stop;
      case VK_F1: return HelpPage;
      case VK_F3: return Find;
      case VK_F4: return AddressList;
      case VK_F5: return Refresh;
      case VK_F6: return FocusAddress;
      case VK_F10: return shift ? 0 : TempMenu;
      case VK_F11: return Fullscreen;
    }
  }
  return 0;
}
}

int Shell::Run(int show) {
  // Keep the standard non-client area on Windows 7, including Basic mode.
  nativeFrame_ = IsWindows7OrGreater() && !IsWindows8OrGreater();
  BufferedPaintInit();
  INITCOMMONCONTROLSEX cc = {sizeof(cc),ICC_WIN95_CLASSES};
  InitCommonControlsEx(&cc);
  icon_ = StartArt();
  WNDCLASSEXW wc = {sizeof(wc)};
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = instance_;
  wc.hCursor = LoadCursor(nullptr,IDC_ARROW);
  wc.lpszClassName = kClass;
  wc.hIcon = icon_ ? icon_ : LoadIcon(nullptr,IDI_APPLICATION);
  wc.hIconSm = wc.hIcon;
  RegisterClassExW(&wc);

  HWND hwnd = CreateWindowExW(0,kClass,L"Windows Chromium Explorer",
      WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,1024,720,
      nullptr,nullptr,instance_,this);
  if (hwnd) {
    SetWindowPos(hwnd,nullptr,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_FRAMECHANGED);
    CreateTab(home_);
    UpdateGlass();
    ShowWindow(hwnd,show);
    RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
    GdiFlush();
    if (glass_) DwmFlush();
    Trace("frame-painted");
    PostMessageW(hwnd,kStart,0,0);
    MSG msg = {};
    while (GetMessageW(&msg,nullptr,0,0)>0) {
      if (msg.message==WM_SYSKEYUP && msg.wParam==VK_MENU && alt_) {
        alt_ = false;
        Command(TempMenu);
        continue;
      }
      if (msg.message==WM_KEYDOWN || msg.message==WM_SYSKEYDOWN) {
        alt_ = msg.wParam==VK_MENU;
        if (alt_) continue;
        int cmd = KeyCommand((int)msg.wParam,GetKeyState(VK_CONTROL)<0,
                             GetKeyState(VK_SHIFT)<0,GetKeyState(VK_MENU)<0);
        if (cmd) { Command(cmd); continue; }
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  if (worker_.joinable()) worker_.join();
  BufferedPaintUnInit();
  UnregisterClassW(kClass,instance_);
  if (icon_) DestroyIcon(icon_);
  StopArt();
  return hwnd ? 0 : 1;
}

void Shell::UpdateGlass() {
  if (!nativeFrame_) return;
  BOOL active = FALSE;
  glass_ = !fullscreen_ && SUCCEEDED(DwmIsCompositionEnabled(&active)) && active && IsThemeActive();
  MARGINS margins = {0,0,glass_ ? m_.nav : 0,0};
  if (FAILED(DwmExtendFrameIntoClientArea(window_,&margins))) glass_ = false;
  RedrawWindow(window_,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}

void Shell::StartEngine() {
  if (closing_ || (state_!=State::Waiting && state_!=State::Failed)) return;
  if (worker_.joinable()) worker_.join();
  state_ = State::Starting;
  engineError_.clear();
  for (auto& t : tabs_) if (!t.start) {
    t.title = L"正在连接...";
    t.error.clear();
  }
  Sync(false);
  ResizeBrowser();
  worker_ = std::thread([this] {
    Trace("load-engine");
    const auto* api = LoadEngine();
    int result = 0;
    if (api) {
      std::wstring path = ModuleDir();
      ce8::Host host = {this,[](void* ctx, ce8::EventType kind, HWND hwnd, int value,
                                const wchar_t* text, const wchar_t* detail) {
        static_cast<Shell*>(ctx)->Post({kind,hwnd,value,text?text:L"",detail?detail:L""});
      },KeyCommand,path.c_str()};
      // Publication is synchronized by Post/DrainEvents' mutex at Ready.
      engine_ = api;
      result = api->run(instance_,&host);
    } else result = GetLastError();
    Post({ce8::Ended,nullptr,result,api?L"浏览器内核已退出":L"无法加载 ce8_engine.dll 或其依赖项",L""});
  });
}

void Shell::Send(ce8::Action cmd, const Tab& tab, int value, const std::wstring& text) {
  if (state_==State::Running && (tab.live || cmd==ce8::Create))
    engine_->submit(cmd,tab.host,value,text.c_str());
}

void Shell::SubmitTab(Tab& tab) {
  if (state_!=State::Running || tab.submitted || closing_) return;
  tab.submitted = true;
  ++outstanding_;
  Send(ce8::Create,tab,0,tab.url);
}

void Shell::FinishClose() {
  if (!closing_ || outstanding_) return;
  if (state_==State::Running) {
    state_ = State::Stopping;
    engine_->submit(ce8::Quit,nullptr,0,L"");
  } else if (state_==State::Waiting || state_==State::Failed) {
    DestroyWindow(window_);
  }
}

// Engine callbacks copy data. Only the window thread touches the tabs.
void Shell::Post(Event e) {
  std::lock_guard<std::mutex> lock(eventLock_);
  bool wake = events_.empty();
  events_.push_back(std::move(e));
  if (wake) PostMessageW(window_,kEvents,0,0);
}

void Shell::DrainEvents() {
  std::deque<Event> pending;
  {
    std::lock_guard<std::mutex> lock(eventLock_);
    pending.swap(events_);
  }
  for (const auto& e : pending) ApplyEvent(e);
  FinishClose();
}

Shell::Tab* Shell::Current() {
  return active_>=0 && active_<(int)tabs_.size() ? &tabs_[active_] : nullptr;
}

void Shell::ApplyEvent(const Event& e) {
  if (e.kind==ce8::Ready) {
    Trace("engine-ready");
    state_ = State::Running;
    capabilities_ = e.value;
    engineName_ = e.text;
    for (auto& t : tabs_) SubmitTab(t);
    if (!closing_) { Sync(false); ResizeBrowser(); }
    return;
  }
  if (e.kind==ce8::Ended) {
    if (worker_.joinable()) worker_.join();
    engine_ = nullptr;
    capabilities_ = 0;
    state_ = State::Failed;
    engineName_.clear();
    engineError_ = e.text+L" ("+std::to_wstring(e.value)+L")";
    outstanding_ = 0;
    for (auto h : retired_) DestroyWindow(h);
    retired_.clear();
    for (auto& t : tabs_) {
      t.submitted = t.live = t.loading = t.visible = false;
      t.queued.clear();
      if (!t.start) { t.error = engineError_; t.title = L"内核未就绪"; }
    }
    if (!closing_) { Sync(false); ResizeBrowser(); }
    Trace("engine-ended");
    return;
  }
  if (e.kind==ce8::Closed || e.kind==ce8::CreateFailed) {
    if (outstanding_>0) --outstanding_;
    auto it = std::find(retired_.begin(),retired_.end(),e.host);
    if (it!=retired_.end()) { DestroyWindow(*it); retired_.erase(it); }
    for (int i=0; i<(int)tabs_.size(); ++i) if (tabs_[i].host==e.host) {
      auto& t = tabs_[i];
      t.submitted = t.live = t.visible = false;
      if (e.kind==ce8::Closed) Close(i);
      else {
        t.error = L"无法创建浏览器，请刷新重试。";
        t.title = L"无法显示此网页";
        t.queued.clear();
        Sync(false); ResizeBrowser();
      }
      break;
    }
    return;
  }
  if (e.kind==ce8::Created) {
    auto it = std::find(retired_.begin(),retired_.end(),e.host);
    if (it!=retired_.end()) {
      if (capabilities_ & ce8::ExplicitClose) {
        engine_->submit(ce8::ClosePage,e.host,0,L"");
        return;
      }
      DestroyWindow(*it);
      retired_.erase(it);
      return;
    }
    for (auto& tab : tabs_) if (tab.host==e.host) {
      Trace("tab-created");
      tab.live = true;
      ResizeBrowser();
      if (!tab.queued.empty()) {
        Send(ce8::Navigate,tab,0,tab.queued);
        tab.queued.clear();
      }
      if (&tab==Current() && GetFocus()!=Item(Address) && GetFocus()!=Item(Search) &&
          GetFocus()!=Item(FindBox)) FocusPage();
      return;
    }
    return;
  }
  if (closing_) return;
  for (auto& t : tabs_) {
    if (!t.live || t.host!=e.host) continue;
    bool active = &t==Current();
    switch (e.kind) {
      case ce8::Shortcut: if (active) Command(e.value); return;
      case ce8::PageMenu: {
        if (!active || !t.visible || menuOpen_ || GetForegroundWindow()!=window_) return;
        RECT bounds = {};
        if (!GetWindowRect(t.host,&bounds) || IsRectEmpty(&bounds)) return;
        POINT pos = {};
        if (!GetCursorPos(&pos) || !PtInRect(&bounds,pos))
          pos = {bounds.left+Width(bounds)/2,bounds.top+Height(bounds)/2};
        Menu(Page,&pos);
        return;
      }
      case ce8::Popup: CreateTab(e.text,e.value!=0); return;
      case ce8::TitleChanged:
        if (!t.start && t.error.empty()) t.title = e.text.empty()?t.url:e.text;
        if (!t.loading && t.error.empty() && IsWeb(t.url)) Remember({t.title,t.url});
        break;
      case ce8::UrlChanged:
        if (!e.text.empty()) t.url = e.text;
        t.start = t.url==L"about:blank";
        if (t.start) t.title = L"新建选项卡";
        t.status.clear();
        break;
      case ce8::Loading:
        t.loading = !!(e.value&1);
        t.back = !!(e.value&2);
        t.forward = !!(e.value&4);
        if (t.loading) {
          t.error.clear();
          t.percent = 0;
          t.status.clear();
          SetTimer(window_,kSpinner,85,nullptr);
        } else {
          t.percent = 100;
          if (t.error.empty() && IsWeb(t.url)) Remember({t.title,t.url});
          Send(ce8::Zoom,t,zoom_);
        }
        break;
      case ce8::LoadFailed:
        t.start = false;
        t.url = e.text;
        t.title = L"无法显示此网页";
        t.error = e.detail.empty()?L"加载失败":e.detail;
        break;
      case ce8::LinkHover: t.status = e.text; if (active) UpdateStatus(); return;
      case ce8::Progress: t.percent = e.value; if (active) Redraw(Status); return;
      default: return;
    }
    Redraw(Tabs);
    if (quick_) Redraw(Content);
    if (active) {
      Sync(!typing_ && (e.kind==ce8::UrlChanged || e.kind==ce8::LoadFailed));
      if (e.kind!=ce8::TitleChanged) ResizeBrowser();
    }
    return;
  }
}

void Shell::CreateTab(const std::wstring& url, bool activate) {
  if (closing_ || tabs_.size()>=1000) return;
  RECT rc;
  GetClientRect(page_,&rc);
  Tab t;
  t.start = url==L"about:blank";
  t.title = t.start?L"新建选项卡":L"正在连接...";
  t.url = url;
  t.host = CreateWindowW(L"STATIC",L"",WS_CHILD|WS_CLIPCHILDREN,0,0,Width(rc),Height(rc),
                         page_,nullptr,instance_,nullptr);
  if (!t.host) return;
  tabs_.push_back(t);
  SubmitTab(tabs_.back());
  if (state_==State::Failed && !t.start) StartEngine();
  if (activate || active_<0) Activate((int)tabs_.size()-1);
  else Layout();
}

void Shell::Activate(int index, bool focus) {
  if (index<0 || index>=(int)tabs_.size()) return;
  if (finding_) ShowFind(false);
  quick_ = false;
  active_ = index;
  Sync(true);
  Layout();
  if (focus) {
    if (Current()->start) Command(FocusAddress);
    else FocusPage();
  }
}

void Shell::Close(int index) {
  if (index<0 || index>=(int)tabs_.size()) return;
  const bool closingActive = index==active_;
  Tab tab = tabs_[index];
  if (!closing_ && !tab.start && IsWeb(tab.url)) {
    closed_.insert(closed_.begin(),{tab.title,tab.url});
    if (closed_.size()>15) closed_.pop_back();
  }
  tabs_.erase(tabs_.begin()+index);
  if (active_>index) --active_;
  if (active_>=(int)tabs_.size()) active_ = (int)tabs_.size()-1;
  // Keep an asynchronous engine's HWND valid (and unavailable for reuse)
  // until the engine has released the page, even during window shutdown.
  if (!tab.submitted || (tab.live && !(capabilities_ & ce8::ExplicitClose))) {
    DestroyWindow(tab.host);
  } else {
    retired_.push_back(tab.host);
    ShowWindow(tab.host,SW_HIDE);
    if (tab.live) Send(ce8::ClosePage,tab);
  }
  if (closing_) return;
  if (tabs_.empty()) PostMessageW(window_,WM_CLOSE,0,0);
  else if (closingActive) Activate(active_);
  else {
    // The active page hasn't changed. Keep its draft, selection and find UI.
    Layout();
    Redraw(Tabs);
  }
}

void Shell::ResizeBrowser() {
  RECT r;
  GetClientRect(page_,&r);
  Tab* t = Current();
  bool overlay = quick_ || (t && (!t->live || t->start || !t->error.empty()));
  for (auto& tab : tabs_) {
    bool show = &tab==t && !overlay;
    if (show) {
      SetWindowPos(tab.host,nullptr,0,0,Width(r),Height(r),SWP_NOZORDER|SWP_NOACTIVATE);
      HWND child = tab.live ? GetWindow(tab.host,GW_CHILD) : nullptr;
      if (child) SetWindowPos(child,nullptr,0,0,Width(r),Height(r),
          SWP_NOACTIVATE|SWP_NOZORDER|SWP_ASYNCWINDOWPOS);
    }
    ShowWindow(tab.host,show?SW_SHOWNA:SW_HIDE);
    if (tab.live && (capabilities_ & ce8::TrackVisibility) && tab.visible!=show) {
      tab.visible = show;
      Send(ce8::SetVisible,tab,show);
    }
  }
  ShowWindow(page_,overlay?SW_HIDE:SW_SHOWNA);
  ShowWindow(Item(Content),overlay?SW_SHOWNA:SW_HIDE);
  if (overlay) Redraw(Content);
  else if (t && t->live) {
    HWND child = GetWindow(t->host,GW_CHILD);
    if (child) RedrawWindow(child,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
  }
}

void Shell::FocusPage() {
  Tab* t = Current();
  if (t && t->live && !quick_ && !t->start && t->error.empty()) {
    // Relinquish edit focus now. If the user returns to an edit before the
    // queued request runs, the engine must leave that newer focus alone.
    if ((capabilities_ & ce8::TrackVisibility) && GetForegroundWindow()==window_ &&
        !ce8::CanFocusPage(t->host)) SetFocus(window_);
    Send(ce8::Focus,*t);
  } else SetFocus(window_);
}

void Shell::SetAddress(const std::wstring& url) {
  updating_ = true;
  SetWindowTextW(Item(Address),url.c_str());
  SendMessageW(Item(Address),EM_SETSEL,0,0);
  updating_ = false;
  typing_ = false;
  Redraw(Refresh);
}

void Shell::Sync(bool address) {
  Tab* t = Current();
  if (!t) return;
  if (address) SetAddress(t->start?L"":t->url);
  std::wstring title = t->title+L" - Windows Chromium Explorer";
  if (TextOf(window_)!=title) {
    SetWindowTextW(window_,title.c_str());
    RECT cap = Box(0,0,m_.w,m_.cap);
    InvalidateRect(window_,&cap,FALSE);
  }
  UpdateStatus();
  Redraw(Back); Redraw(Forward); Redraw(Stop); Redraw(Refresh);
  Redraw(SiteIcon); Redraw(Zone); Redraw(AddBar); Redraw(Tabs);
  if (panel_) Redraw(Panel);
}

void Shell::Navigate(std::wstring url) {
  const auto a = url.find_first_not_of(L" \t\r\n");
  if (a==std::wstring::npos) return;
  url = url.substr(a,url.find_last_not_of(L" \t\r\n")-a+1);
  if (url!=L"about:blank" && url.find(L"://")==std::wstring::npos) {
    bool isHost = url.find(L'.')!=std::wstring::npos || url.compare(0,9,L"localhost")==0;
    url = (isHost && url.find(L' ')==std::wstring::npos)?L"https://"+url:SearchUrl(url);
  }
  Tab* t = Current();
  if (!t) { CreateTab(url); return; }
  quick_ = false;
  t->start = url==L"about:blank";
  t->error.clear();
  t->url = url;
  t->title = t->start?L"新建选项卡":L"正在连接...";
  t->status.clear();
  if (t->live) Send(ce8::Navigate,*t,0,url);
  else if (t->submitted) t->queued = url;
  else if (state_==State::Failed) StartEngine();
  else SubmitTab(*t);
  Sync(true);
  ResizeBrowser();
  FocusPage();
}


LRESULT CALLBACK Shell::WindowProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  Shell* s = reinterpret_cast<Shell*>(GetWindowLongPtrW(w,GWLP_USERDATA));
  if (msg==WM_NCCREATE) {
    s = static_cast<Shell*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
    s->window_ = w;
    SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s));
  }
  return s ? s->Message(msg,wp,lp) : DefWindowProcW(w,msg,wp,lp);
}

LRESULT Shell::Message(UINT msg, WPARAM wp, LPARAM lp) {
  HWND w = window_;
  if (nativeFrame_ && !fullscreen_) {
    if (msg==WM_NCCALCSIZE || msg==WM_NCACTIVATE || msg==WM_NCPAINT)
      return DefWindowProcW(w,msg,wp,lp);
    if (msg==WM_NCHITTEST) {
      LRESULT hit = DefWindowProcW(w,msg,wp,lp);
      if (hit!=HTCLIENT) return hit;
      POINT pt = Mouse(lp);
      ScreenToClient(w,&pt);
      return pt.y<m_.nav && ChildWindowFromPointEx(w,pt,CWP_SKIPINVISIBLE)==w ? HTCAPTION : HTCLIENT;
    }
  }
  switch (msg) {
    case WM_DWMCOMPOSITIONCHANGED: case WM_THEMECHANGED:
      if (page_) UpdateGlass();
      break;
    case WM_NCCALCSIZE:
      // Keep normal system resizing, snapping and the system menu. Paint the
      // caption and navigation strip as one piece of Win7-style glass.
      if (IsZoomed(w) && !fullscreen_) {
        MONITORINFO mi = {sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),&mi);
        *reinterpret_cast<RECT*>(lp) = mi.rcWork;
      }
      return 0;
    case WM_NCACTIVATE: return TRUE;
    case WM_NCPAINT: return 0;
    case WM_NCHITTEST: {
      POINT pt = Mouse(lp);
      ScreenToClient(w,&pt);
      if (fullscreen_) return HTCLIENT;
      if (pt.x<0 || pt.x>=m_.w || pt.y<0 || pt.y>=m_.h) return HTNOWHERE;
      if (!IsZoomed(w)) {
        bool left = pt.x<6, right = pt.x>=m_.w-6;
        if (pt.y<4) return left?HTTOPLEFT:right?HTTOPRIGHT:HTTOP;
        if (pt.y>=m_.h-6) return left?HTBOTTOMLEFT:right?HTBOTTOMRIGHT:HTBOTTOM;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
      }
      if (pt.y<m_.nav && page_) {
        HWND c = ChildWindowFromPointEx(w,pt,CWP_SKIPINVISIBLE);
        if (c==w || !c) return HTCAPTION;
      }
      return HTCLIENT;
    }
    case WM_GETMINMAXINFO: {
      auto info = reinterpret_cast<MINMAXINFO*>(lp);
      info->ptMinTrackSize.x = 520;
      info->ptMinTrackSize.y = 320;
      return 0;
    }
    case WM_CREATE:
      InitControls();
      LoadFavorites();
      Layout();
      return 0;
    case WM_ACTIVATE:
      activeWindow_ = LOWORD(wp)!=WA_INACTIVE;
      if (page_) {
        InvalidateRect(w,nullptr,FALSE);
        for (auto& c : controls_) if (c.second.rc.top<m_.nav) Redraw(c.first);
      }
      break;
    case WM_SIZE:
      if (page_ && wp!=SIZE_MINIMIZED) Layout();
      return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(w,&ps);
      if (!IsRectEmpty(&ps.rcPaint)) {
        HDC surface = nullptr;
        HPAINTBUFFER buffer = glass_ ? BeginBufferedPaint(dc,&ps.rcPaint,BPBF_TOPDOWNDIB,
                                                        nullptr,&surface) : nullptr;
        if (buffer) {
          PaintFrame(surface);
          // Only the navigation band's backdrop is glass. GDI drawing leaves
          // the alpha byte zero even for the white edits and the lower bars.
          RECT solid = {0,m_.nav,m_.w,m_.h};
          for (RECT box : {m_.address,m_.search,solid}) {
            RECT region;
            if (IntersectRect(&region,&ps.rcPaint,&box)) BufferedPaintSetAlpha(buffer,&region,255);
          }
          EndBufferedPaint(buffer,TRUE);
        } else {
          Buffer b(dc,ps.rcPaint);
          PaintFrame(b.dc);
        }
      }
      EndPaint(w,&ps);
      return 0;
    }
    case WM_CTLCOLOREDIT: {
      HDC dc = reinterpret_cast<HDC>(wp);
      SetBkColor(dc,RGB(255,255,255));
      SetTextColor(dc,RGB(14,20,25));
      return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    case WM_COMMAND: {
      int id = LOWORD(wp);
      if (IsEdit(id)) {
        int code = HIWORD(wp);
        if (id==Address && code==EN_CHANGE && !updating_) {
          typing_ = true;
          Redraw(Refresh);
        }
        if (code==EN_SETFOCUS || code==EN_KILLFOCUS) {
          InvalidateRect(w,nullptr,FALSE);
          Redraw(id);
        }
        return 0;
      }
      if (HIWORD(wp)==0) Command(id);
      return 0;
    }
    case WM_APPCOMMAND:
      switch (GET_APPCOMMAND_LPARAM(lp)) {
        case APPCOMMAND_BROWSER_BACKWARD: Command(Back); return TRUE;
        case APPCOMMAND_BROWSER_FORWARD: Command(Forward); return TRUE;
        case APPCOMMAND_BROWSER_REFRESH: Command(Refresh); return TRUE;
        case APPCOMMAND_BROWSER_HOME: Command(Home); return TRUE;
        case APPCOMMAND_BROWSER_STOP: Command(Stop); return TRUE;
        case APPCOMMAND_BROWSER_SEARCH: Command(FocusSearch); return TRUE;
      }
      break;
    case WM_CONTEXTMENU: {
      POINT p = Mouse(lp);
      if (p.x==-1 && p.y==-1) { p.x = m_.edge; p.y = m_.tabs; ClientToScreen(w,&p); }
      Menu(Bars,&p);
      return 0;
    }
    case WM_LBUTTONDOWN:
      if (tempMenu_) { tempMenu_ = false; Layout(); }
      FocusPage();
      return 0;
    case WM_TIMER:
      if (wp==kHover) { Animation(); return 0; }
      if (wp==kSpinner) {
        bool any = false;
        for (auto& t : tabs_) any = any || t.loading;
        spin_ = (spin_+1)%12;
        if (!any) KillTimer(w,kSpinner);
        Redraw(Tabs);
        return 0;
      }
      break;
    case kStart: StartEngine(); return 0;
    case kEvents: DrainEvents(); return 0;
    case WM_CLOSE:
      if (!closing_) {
        closing_ = true;
        ShowWindow(w,SW_HIDE);
        while (!tabs_.empty()) Close((int)tabs_.size()-1);
        FinishClose();
      }
      return 0;
    case WM_DESTROY:
      for (HFONT f : {font_,bold_,large_,heading_}) if (f) DeleteObject(f);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(w,msg,wp,lp);
}

LRESULT CALLBACK Shell::ChildProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR data) {
  return reinterpret_cast<Shell*>(data)->ChildMessage(hwnd,(int)id,msg,wp,lp);
}

int Shell::TabAt(int x) const {
  if (x<0 || !m_.tabWidth || x>=m_.visibleTabs*m_.tabWidth) return -1;
  int idx = first_+x/m_.tabWidth;
  return idx<(int)tabs_.size()?idx:-1;
}
bool Shell::TabCloseAt(POINT p) const {
  return TabAt(p.x)>=0 && p.x%m_.tabWidth>=m_.tabWidth-20 &&
         p.x%m_.tabWidth<m_.tabWidth-3 && p.y>=6 && p.y<=24;
}

int Shell::Hit(int id, POINT p) {
  if (id==Tabs) return TabAt(p.x)+1;
  if (id==Panel || id==Content) {
    for (const auto& link : links_[id]) if (PtInRect(&link.rect,p)) return link.id;
    return 0;
  }
  return id;
}

void Shell::Hot(int id, int part) {
  if (id==over_ && part==part_) return;
  int old = over_;
  over_ = id; part_ = part;
  if (old) Redraw(old);
  if (id) Redraw(id);
  if (id==Tabs && part>0 && part<=(int)tabs_.size())
    SetTip(Tabs,tabs_[part-1].title+L"\n"+tabs_[part-1].url);
  SetTimer(window_,kHover,16,nullptr);
  UpdateStatus();
}

LRESULT Shell::ChildMessage(HWND hw, int id, UINT msg, WPARAM wp, LPARAM lp) {
  if (IsEdit(id)) {
    if (msg==WM_KEYDOWN) {
      if (wp==VK_RETURN) {
        Command(id==FindBox?(GetKeyState(VK_SHIFT)<0?FindPrev:FindNext):(id==Search?SearchNow:Go));
        return 0;
      }
      if (wp==VK_DOWN && id==Address) { Menu(AddressList); return 0; }
      if (wp==VK_TAB) {
        if (id==Address) Command(FocusSearch);
        else if (id==Search && GetKeyState(VK_SHIFT)<0) Command(FocusAddress);
        else FocusPage();
        return 0;
      }
      if (GetKeyState(VK_CONTROL)<0 && wp=='A') {
        SendMessageW(hw,EM_SETSEL,0,-1);
        return 0;
      }
    }
    if (msg==WM_CHAR && (wp==VK_RETURN || wp==VK_TAB || wp==1)) return 0;
    if (msg==WM_LBUTTONDOWN && GetFocus()!=hw) {
      SetFocus(hw);
      SendMessageW(hw,EM_SETSEL,0,-1);
      return 0;
    }
    if (msg==WM_PAINT && GetFocus()!=hw && (id==Address || (id==Search && GetWindowTextLengthW(hw)==0))) {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(hw,&ps);
      RECT r;
      GetClientRect(hw,&r);
      { Buffer b(dc,r); SelectObject(b.dc,font_); PaintAddress(b.dc,r,id); }
      EndPaint(hw,&ps);
      return 0;
    }
    return DefSubclassProc(hw,msg,wp,lp);
  }
  POINT pt = Mouse(lp);
  switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(hw,&ps);
      RECT r;
      GetClientRect(hw,&r);
      if (!IsRectEmpty(&r) && !IsRectEmpty(&ps.rcPaint)) {
        Buffer b(dc,r);
        SelectObject(b.dc,font_);
        PaintControl(b.dc,id,r);
      }
      EndPaint(hw,&ps);
      return 0;
    }
    case WM_MOUSEMOVE: {
      TRACKMOUSEEVENT tme = {sizeof(tme),TME_LEAVE,hw,0};
      TrackMouseEvent(&tme);
      int part = Hit(id,pt);
      Hot(id,part);
      if (id==Tabs) {
        if (pressed_==Tabs && pressedPart_>0 && part>0 && pressedPart_!=part &&
            pressedPart_<=(int)tabs_.size() && abs(pt.x-dragX_)>5) {
          dragging_ = true;
          auto moved = tabs_[pressedPart_-1];
          tabs_.erase(tabs_.begin()+pressedPart_-1);
          tabs_.insert(tabs_.begin()+part-1,moved);
          active_ = part-1;
          pressedPart_ = part;
          dragX_ = pt.x;
        }
        Redraw(Tabs);
      }
      if ((id==Content || id==Panel) && part) SetCursor(LoadCursor(nullptr,IDC_HAND));
      return 0;
    }
    case WM_MOUSELEAVE:
      if (over_==id) Hot(0,0);
      return 0;
    case WM_LBUTTONDOWN: {
      int part = Hit(id,pt);
      if (!part || !Available(id)) return 0;
      Hot(id,part);
      pressed_ = id; pressedPart_ = part;
      dragging_ = false;
      if (id==Tabs) {
        dragX_ = pt.x;
        if (TabCloseAt(pt)) pressedPart_ = -part;
        else Activate(part-1);
      }
      SetCapture(hw);
      Redraw(id);
      return 0;
    }
    case WM_CAPTURECHANGED:
      pressed_ = pressedPart_ = 0;
      Redraw(id);
      return 0;
    case WM_LBUTTONUP: {
      if (pressed_!=id) return 0;
      int down = pressedPart_;
      ReleaseCapture();
      RECT r;
      GetClientRect(hw,&r);
      if (!PtInRect(&r,pt) || !down) return 0;
      int part = Hit(id,pt);
      if (id==Tabs) {
        if (!dragging_ && down==-part && TabCloseAt(pt)) Close(part-1);
      } else if (down==part) {
        if (id==Logo) {
          POINT p = {0,r.bottom};
          ClientToScreen(hw,&p);
          int cmd = TrackPopupMenu(GetSystemMenu(window_,FALSE),TPM_RETURNCMD,p.x,p.y,0,window_,nullptr);
          if (cmd) PostMessageW(window_,WM_SYSCOMMAND,cmd,0);
        } else Command(part);
      }
      return 0;
    }
    case WM_LBUTTONDBLCLK:
      if (id==Logo) Command(ExitShell);
      else if (id==Tabs && TabAt(pt.x)<0) Command(NewTab);
      else SendMessageW(hw,WM_LBUTTONDOWN,wp,lp);
      return 0;
    case WM_MBUTTONDOWN:
      if (id==Tabs) Close(TabAt(pt.x));
      if (id==Home) CreateTab(home_);
      return 0;
    case WM_RBUTTONUP:
      if (id==Tabs && TabAt(pt.x)>=0) TabMenu(pt);
      else if (id==Back || id==Forward) Menu(HistoryList);
      else if (id==Panel) {
        int item = Hit(id,pt);
        if (item>=OpenFavFirst && item<OpenHistoryFirst) {
          ClientToScreen(hw,&pt);
          Menu(RemoveFavFirst+item-OpenFavFirst,&pt);
        }
      } else if (id!=Content) {
        ClientToScreen(hw,&pt);
        Menu(Bars,&pt);
      }
      return 0;
  }
  return DefSubclassProc(hw,msg,wp,lp);
}
