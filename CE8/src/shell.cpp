#include "shell.h"
#include "include/cef_browser_process_handler.h"

#include <shellapi.h>
#include <objidl.h>
#include <algorithm>
#ifndef min
#define min(a,b) (((a) < (b)) ? (a) : (b))
#endif
#ifndef max
#define max(a,b) (((a) > (b)) ? (a) : (b))
#endif
#include <gdiplus.h>
#undef min
#undef max
#pragma comment(lib, "gdiplus.lib")
#include <commctrl.h>
#include <uxtheme.h>
#pragma comment(lib, "uxtheme.lib")

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

// Software-composited PNG draw: renders the icon into a memory DIB (alpha-blended
// against the button background) and blits it to the target DC with plain GDI.
// (Drawing GDI+ Graphics directly onto the screen DC left a dark 3px border artifact.)
void EnsureGdiplus();  // defined later in this file (starts GDI+ on first use)
struct CachedPng {
  int w = 0, h = 0;
  std::vector<unsigned char> rgba;   // straight alpha, 4 bytes/pixel
  bool ok = false;
};
static std::map<std::wstring, CachedPng> g_pngCache;

static const CachedPng& LoadPngCached(const std::wstring& path) {
  auto it = g_pngCache.find(path);
  if (it != g_pngCache.end()) return it->second;
  CachedPng cp;
  EnsureGdiplus();
  Gdiplus::Bitmap bmp(path.c_str());
  if (bmp.GetLastStatus() == Gdiplus::Ok) {
    int w = (int)bmp.GetWidth(), h = (int)bmp.GetHeight();
    Gdiplus::Rect r(0, 0, w, h);
    Gdiplus::BitmapData bd;
    if (bmp.LockBits(&r, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
      cp.w = w; cp.h = h;
      cp.rgba.resize((size_t)w * h * 4);
      for (int y = 0; y < h; y++) {
        const unsigned char* src = (const unsigned char*)bd.Scan0 + y * bd.Stride;
        memcpy(&cp.rgba[(size_t)y * w * 4], src, (size_t)w * 4);
      }
      bmp.UnlockBits(&bd);
      cp.ok = true;
    }
  }
  return g_pngCache.emplace(path, std::move(cp)).first->second;
}

void DrawPngAlpha(HDC dc, const std::wstring& path, const RECT& rc, float alpha) {
  const CachedPng& cp = LoadPngCached(path);
  if (!cp.ok) return;
  int iw = rc.right - rc.left, ih = rc.bottom - rc.top;
  if (iw <= 0 || ih <= 0) return;
  // 1) read the background pixels from the target DC into a DIB section
  BITMAPINFO bi = {};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = iw;
  bi.bmiHeader.biHeight = -ih;   // top-down
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  HDC mem = CreateCompatibleDC(dc);
  if (!mem) return;
  void* bits = nullptr;
  HBITMAP dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!dib || !bits) { if (dib) DeleteObject(dib); DeleteDC(mem); return; }
  HGDIOBJ old = SelectObject(mem, dib);
  BitBlt(mem, 0, 0, iw, ih, dc, rc.left, rc.top, SRCCOPY);
  // 2) blend source pixels onto the background
  unsigned char* dst = (unsigned char*)bits;
  for (int y = 0; y < ih; y++) {
    int sy = (y * cp.h) / ih;
    for (int x = 0; x < iw; x++) {
      int sx = (x * cp.w) / iw;
      const unsigned char* sp = &cp.rgba[((size_t)sy * cp.w + sx) * 4];
      float sa = (sp[3] / 255.0f) * alpha;
      if (sa <= 0.0f) continue;
      unsigned char* dp = &dst[((size_t)y * iw + x) * 4];
      dp[0] = (unsigned char)(sp[0] * sa + dp[0] * (1.0f - sa)); // B
      dp[1] = (unsigned char)(sp[1] * sa + dp[1] * (1.0f - sa)); // G
      dp[2] = (unsigned char)(sp[2] * sa + dp[2] * (1.0f - sa)); // R
    }
  }
  // 3) blit back
  BitBlt(dc, rc.left, rc.top, iw, ih, mem, 0, 0, SRCCOPY);
  SelectObject(mem, old);
  DeleteObject(dib);
  DeleteDC(mem);
}


namespace {

const wchar_t kClassName[] = L"CELikeIE8Shell";
const UINT_PTR kHoverTimer = 0x5001;

// Control IDs
enum : int {
  ID_ADDR = 1001,
  ID_GO = 1002,
  ID_BACK = 1003,
  ID_FWD = 1004,
  ID_STOP = 1005,
  ID_REFRESH = 1006,
  ID_HOME = 1007,
  ID_STATUS = 1008,
  ID_SEARCH = 1009,
  ID_SEARCH_BTN = 1010,
  ID_Zoom = 1011,
  ID_TABSTRIP = 1012,
  ID_NEWTAB = 1013,
  ID_STATUS2 = 1014,
  ID_STATUSBAR = 1015,
  ID_SECURITY = 1016,
  ID_MENU_FILE = 1020,
  ID_MENU_EDIT = 1021,
  ID_MENU_VIEW = 1022,
  ID_MENU_FAV = 1023,
  ID_MENU_TOOLS = 1024,
  ID_MENU_HELP = 1025,
};

// Command IDs for menu items
enum : int {
  CMD_FILE_NEWTAB = 2001, CMD_FILE_NEWWIN, CMD_FILE_NEWSESS,
  CMD_FILE_OPEN, CMD_FILE_EDIT, CMD_FILE_SAVE, CMD_FILE_SAVEAS,
  CMD_FILE_PAGE_SETUP, CMD_FILE_PRINT, CMD_FILE_PRINTPREVIEW,
  CMD_FILE_SEND, CMD_FILE_IMPORT, CMD_FILE_PROPERTIES,
  CMD_FILE_WORKOFFLINE, CMD_FILE_CLOSE, CMD_FILE_EXIT,
  CMD_EDIT_CUT = 2101, CMD_EDIT_COPY, CMD_EDIT_PASTE, CMD_EDIT_SELALL,
  CMD_EDIT_FIND,
  CMD_VIEW_TOOLBAR = 2201, CMD_VIEW_FAVBAR, CMD_VIEW_CMD_BAR,
  CMD_VIEW_GOBACK, CMD_VIEW_GOFWD, CMD_VIEW_GO, CMD_VIEW_STOP, CMD_VIEW_REFRESH,
  CMD_VIEW_ZOOM_50 = 2210, CMD_VIEW_ZOOM_75, CMD_VIEW_ZOOM_100, CMD_VIEW_ZOOM_125,
  CMD_VIEW_ZOOM_150, CMD_VIEW_ZOOM_200,
  CMD_VIEW_TEXTSIZE, CMD_VIEW_ENCODING, CMD_VIEW_STYLE,
  CMD_VIEW_CARE, CMD_VIEW_SOURCE, CMD_VIEW_SECURITYREPORT, CMD_VIEW_SITEADDR,
  CMD_VIEW_PRIVACY, CMD_VIEW_FULLSCREEN,
  CMD_FAV_ADD = 2301, CMD_FAV_ADDBAR, CMD_FAV_ADDALL,
  CMD_FAV_ORGANIZE, CMD_FAV_FAVBAR, CMD_FAV_MSN, CMD_FAV_LINKS,
  CMD_TOOLS_DELHIST = 2401, CMD_TOOLS_INPRIVATE, CMD_TOOLS_INPRIVATE_FILTER,
  CMD_TOOLS_INPRIVATE_SETTINGS, CMD_TOOLS_REOPEN, CMD_TOOLS_POPUP,
  CMD_TOOLS_SMARTSCREEN, CMD_TOOLS_MANAGEADDONS, CMD_TOOLS_COMPAT,
  CMD_TOOLS_COMPATSETTINGS, CMD_TOOLS_SUBSCRIBE, CMD_TOOLS_FEEDS,
  CMD_TOOLS_WINDOWSUPDATE, CMD_TOOLS_DEVTOOLS, CMD_TOOLS_INTERNETOPTIONS,
  CMD_HELP_HELP = 2501, CMD_HELP_WHATSNEW, CMD_HELP_ONLINE,
  CMD_HELP_FEEDBACK, CMD_HELP_ABOUT,
};

Shell* g_shell = nullptr;

// ---- icon loading ----
std::wstring ModuleDir() {
  wchar_t self[MAX_PATH] = { 0 };
  GetModuleFileNameW(nullptr, self, MAX_PATH);
  std::wstring exe(self);
  return exe.substr(0, exe.find_last_of(L"\\"));
}

HBITMAP LoadPng(const wchar_t* name, int cx, int cy) {
  std::wstring path = ModuleDir() + L"\\icons\\" + name;
  return (HBITMAP)LoadImageW(nullptr, path.c_str(), IMAGE_BITMAP, cx, cy, LR_LOADFROMFILE);
}

void SetButtonIcon(HWND hBtn, const wchar_t* name, bool enabled) {
  if (!hBtn) return;
  // Always keep enabled so the bitmap draws; navigation no-ops when not possible.
  (void)enabled;
  SendMessageW(hBtn, BM_SETIMAGE, IMAGE_BITMAP, (LPARAM)LoadPng(name, 24, 24));
  EnableWindow(hBtn, TRUE);
}



// ---- menus ----
HMENU BuildMenu(int which);

HMENU BuildMainMenu() {
  HMENU bar = CreateMenu();
  HMENU file = BuildMenu(ID_MENU_FILE);
  HMENU edit = BuildMenu(ID_MENU_EDIT);
  HMENU view = BuildMenu(ID_MENU_VIEW);
  HMENU fav = BuildMenu(ID_MENU_FAV);
  HMENU tools = BuildMenu(ID_MENU_TOOLS);
  HMENU help = BuildMenu(ID_MENU_HELP);
  AppendMenuW(bar, MF_POPUP | MF_STRING, (UINT_PTR)file, L"文件(&F)");
  AppendMenuW(bar, MF_POPUP | MF_STRING, (UINT_PTR)edit, L"编辑(&E)");
  AppendMenuW(bar, MF_POPUP | MF_STRING, (UINT_PTR)view, L"查看(&V)");
  AppendMenuW(bar, MF_POPUP | MF_STRING, (UINT_PTR)fav, L"收藏夹(&A)");
  AppendMenuW(bar, MF_POPUP | MF_STRING, (UINT_PTR)tools, L"工具(&T)");
  AppendMenuW(bar, MF_POPUP | MF_STRING, (UINT_PTR)help, L"帮助(&H)");
  return bar;
}

HMENU BuildMenu(int which) {
  HMENU m = CreatePopupMenu();
  switch (which) {
    case ID_MENU_FILE:
      AppendMenuW(m, MF_STRING, CMD_FILE_NEWTAB, L"新建选项卡(&T)");
      AppendMenuW(m, MF_STRING, CMD_FILE_NEWWIN, L"新建窗口(&N)");
      AppendMenuW(m, MF_STRING, CMD_FILE_NEWSESS, L"新建会话(&W)");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_FILE_OPEN, L"打开(&O)...");
      AppendMenuW(m, MF_STRING | MF_GRAYED, CMD_FILE_SAVE, L"保存(&S)");
      AppendMenuW(m, MF_STRING, CMD_FILE_SAVEAS, L"另存为(&A)...");
      AppendMenuW(m, MF_STRING, CMD_FILE_CLOSE, L"关闭(&C)");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_FILE_PAGE_SETUP, L"页面设置(&U)...");
      AppendMenuW(m, MF_STRING, CMD_FILE_PRINT, L"打印(&P)...");
      AppendMenuW(m, MF_STRING, CMD_FILE_PRINTPREVIEW, L"打印预览(&V)...");
      AppendMenuW(m, MF_STRING, CMD_FILE_SEND, L"发送(&D)");
      AppendMenuW(m, MF_STRING, CMD_FILE_IMPORT, L"导入和导出(&I)...");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_FILE_PROPERTIES, L"属性(&R)");
      AppendMenuW(m, MF_STRING, CMD_FILE_WORKOFFLINE, L"脱机工作(&O)");
      AppendMenuW(m, MF_STRING, CMD_FILE_EXIT, L"退出(&X)");
      break;
    case ID_MENU_EDIT:
      AppendMenuW(m, MF_STRING, CMD_EDIT_CUT, L"剪切(&T)\tCtrl+X");
      AppendMenuW(m, MF_STRING, CMD_EDIT_COPY, L"复制(&C)\tCtrl+C");
      AppendMenuW(m, MF_STRING, CMD_EDIT_PASTE, L"粘贴(&P)\tCtrl+V");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_EDIT_SELALL, L"全选(&A)\tCtrl+A");
      AppendMenuW(m, MF_STRING, CMD_EDIT_FIND, L"在此页上查找(&F)...\tCtrl+F");
      break;
    case ID_MENU_VIEW:
      AppendMenuW(m, MF_STRING, CMD_VIEW_TOOLBAR, L"工具栏(&T)");
      AppendMenuW(m, MF_STRING, CMD_VIEW_FAVBAR, L"收藏夹栏(&B)");
      AppendMenuW(m, MF_STRING, CMD_VIEW_CMD_BAR, L"命令栏(&C)");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_VIEW_GOBACK, L"转到(&G)");
      AppendMenuW(m, MF_STRING, CMD_VIEW_STOP, L"停止(&P)\tEsc");
      AppendMenuW(m, MF_STRING, CMD_VIEW_REFRESH, L"刷新(&R)\tF5");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_VIEW_ZOOM_100, L"缩放(&Z)");
      AppendMenuW(m, MF_STRING, CMD_VIEW_TEXTSIZE, L"文字大小(&X)");
      AppendMenuW(m, MF_STRING, CMD_VIEW_ENCODING, L"编码(&N)");
      AppendMenuW(m, MF_STRING, CMD_VIEW_STYLE, L"样式(&Y)");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_VIEW_CARE, L"插入光标浏览(&B)\tF7");
      AppendMenuW(m, MF_STRING, CMD_VIEW_SOURCE, L"源文件(&C)");
      AppendMenuW(m, MF_STRING, CMD_VIEW_SECURITYREPORT, L"安全报告(&S)...");
      AppendMenuW(m, MF_STRING, CMD_VIEW_SITEADDR, L"国际网站地址(&I)");
      AppendMenuW(m, MF_STRING, CMD_VIEW_PRIVACY, L"网页隐私策略(&P)...");
      AppendMenuW(m, MF_STRING, CMD_VIEW_FULLSCREEN, L"全屏(&F)\tF11");
      break;
    case ID_MENU_FAV:
      AppendMenuW(m, MF_STRING, CMD_FAV_ADD, L"添加到收藏夹(&A)...");
      AppendMenuW(m, MF_STRING, CMD_FAV_ADDBAR, L"添加到收藏夹栏(&B)");
      AppendMenuW(m, MF_STRING | MF_GRAYED, CMD_FAV_ADDALL, L"将当前选项卡添加到收藏夹(&T)...");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_FAV_ORGANIZE, L"整理收藏夹(&O)...");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_FAV_FAVBAR, L"收藏夹栏");
      AppendMenuW(m, MF_STRING, CMD_FAV_MSN, L"Microsoft 网站");
      AppendMenuW(m, MF_STRING, CMD_FAV_LINKS, L"网页快讯库");
      break;
    case ID_MENU_TOOLS:
      AppendMenuW(m, MF_STRING, CMD_TOOLS_DELHIST, L"删除浏览的历史记录(&D)...\tCtrl+Shift+Del");
      AppendMenuW(m, MF_STRING, CMD_TOOLS_INPRIVATE, L"InPrivate 浏览(&I)\tCtrl+Shift+P");
      AppendMenuW(m, MF_STRING, CMD_TOOLS_INPRIVATE_FILTER, L"重新打开上次浏览会话(&C)");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_TOOLS_REOPEN, L"InPrivate 筛选");
      AppendMenuW(m, MF_STRING, CMD_TOOLS_POPUP, L"弹出窗口阻止程序(&P)");
      AppendMenuW(m, MF_STRING, CMD_TOOLS_SMARTSCREEN, L"SmartScreen 筛选器(&S)");
      AppendMenuW(m, MF_STRING, CMD_TOOLS_MANAGEADDONS, L"管理加载项(&A)");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_TOOLS_COMPAT, L"兼容性视图(&V)");
      AppendMenuW(m, MF_STRING, CMD_TOOLS_COMPATSETTINGS, L"兼容性视图设置(&B)");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_TOOLS_SUBSCRIBE, L"订阅该源(&F)...");
      AppendMenuW(m, MF_STRING, CMD_TOOLS_FEEDS, L"源发现(&D)");
      AppendMenuW(m, MF_STRING, CMD_TOOLS_WINDOWSUPDATE, L"Windows Update(&U)");
      AppendMenuW(m, MF_STRING, CMD_TOOLS_DEVTOOLS, L"开发人员工具(&L)\tF12");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_TOOLS_INTERNETOPTIONS, L"Internet 选项(&O)");
      break;
    case ID_MENU_HELP:
      AppendMenuW(m, MF_STRING, CMD_HELP_HELP, L"Chromium Explorer 帮助(&H)\tF1");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_HELP_WHATSNEW, L"Chromium Explorer 8 新增功能(&W)");
      AppendMenuW(m, MF_STRING, CMD_HELP_ONLINE, L"联机支持(&S)");
      AppendMenuW(m, MF_STRING, CMD_HELP_FEEDBACK, L"客户反馈选项(&E)...");
      AppendMenuW(m, MF_SEPARATOR, 0, 0);
      AppendMenuW(m, MF_STRING, CMD_HELP_ABOUT, L"关于 Chromium Explorer(&A)");
      break;
  }
  return m;
}

}  // namespace

// ---- hover button (owner-draw) ----
static const wchar_t* kHoverNames[8] = { L"back", L"forward", L"refresh", L"stop", L"go", L"home", nullptr, nullptr };

void DrawPngAlpha(HDC dc, const std::wstring& path, const RECT& rc, float alpha);

void Shell::PaintHoverButton(int idx, HDC dc, const RECT& rc) {
  HoverBtn& hb = hov_[idx];
  const wchar_t* base = kHoverNames[idx];
  if (!base) return;
  int w = rc.right - rc.left, h = rc.bottom - rc.top;
  // background: button face (or highlighted if anim>0)
  HBRUSH bg = (HBRUSH)(COLOR_BTNFACE + 1);
  if (hb.anim > 0) {
    // subtle hover glow
    int a = hb.anim * 40 / 100;
    auto clamp8 = [](int v) { return v > 255 ? 255 : (v < 0 ? 0 : v); };
    COLORREF c = RGB(clamp8(240 + a), clamp8(244 + a), clamp8(250 + a));
    HBRUSH glow = CreateSolidBrush(c);
    FillRect(dc, &rc, glow);
    DeleteObject(glow);
  } else {
    FillRect(dc, &rc, bg);
  }

  std::wstring dir = ModuleDir() + L"\\icons\\";

  std::wstring dimPath = dir + base + L"_dim.png";
  std::wstring colPath = dir + base + L".png";
  float t = hb.anim / 100.0f;
  // icon area (centered, 24px)
  RECT ir = rc;
  int iw = 24, ih = 24;
  ir.left = rc.left + (w - iw) / 2;
  ir.top = rc.top + (h - ih) / 2;
  ir.right = ir.left + iw;
  ir.bottom = ir.top + ih;
  if (t <= 0.0f) {
    DrawPngAlpha(dc, dimPath, ir, 1.0f);
  } else if (t >= 1.0f) {
    DrawPngAlpha(dc, colPath, ir, 1.0f);
  } else {
    // cross-fade: dim fading out, color fading in
    DrawPngAlpha(dc, dimPath, ir, 1.0f - t);
    DrawPngAlpha(dc, colPath, ir, t);
  }

}

int Shell::HitHoverButton(HWND hwnd) {
  for (int i = 0; i < hovCount_; i++) if (hov_[i].hwnd == hwnd) return i;
  return -1;
}

void Shell::UpdateHoverAnimation() {
  // Called on timer: step each button's anim toward target.
  bool any = false;
  for (int i = 0; i < hovCount_; i++) {
    HoverBtn& hb = hov_[i];
    if (hb.anim != hb.target) {
      any = true;
      int step = 12;  // per tick (10 ticks ~ 120ms)
      if (hb.anim < hb.target) { hb.anim += step; if (hb.anim > hb.target) hb.anim = hb.target; }
      else { hb.anim -= step; if (hb.anim < hb.target) hb.anim = hb.target; }
      if (hb.hwnd) InvalidateRect(hb.hwnd, nullptr, FALSE);
    }
  }
  if (!any) KillTimer(hWnd_, kHoverTimer);
}


bool g_gdipReady = false;
ULONG_PTR g_gdipToken = 0;
void EnsureGdiplus() {
  if (!g_gdipReady) {
    Gdiplus::GdiplusStartupInput si;
    Gdiplus::GdiplusStartup(&g_gdipToken, &si, nullptr);
    g_gdipReady = true;
  }
}
// Draws PNG (dim or color) scaled into rc using GDI+, with an overall alpha multiplier 0..1.




#include "include/cef_browser_process_handler.h"

struct App : CefApp, public CefBrowserProcessHandler {
  void OnBeforeCommandLineProcessing(const CefString& process_type, CefRefPtr<CefCommandLine> command_line) override {
    // GPU compositing renders a black page on this machine; force software rendering.
    if (!command_line->HasSwitch("disable-gpu")) command_line->AppendSwitch("disable-gpu");
  }
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
  IMPLEMENT_REFCOUNTING(App);
};

Shell::Shell(HINSTANCE hInstance) : hInst_(hInstance) { g_shell = this; }
Shell::~Shell() { g_shell = nullptr; }

int Shell::Run(int nCmdShow, LPTSTR lpCmdLine) {
  CefMainArgs main_args(hInst_);
  int exit_code = CefExecuteProcess(main_args, nullptr, nullptr);
  if (exit_code >= 0) return exit_code;

  CefSettings settings;
  settings.no_sandbox = true;
  settings.multi_threaded_message_loop = true;
  settings.log_severity = LOGSEVERITY_WARNING;
  std::wstring dir = ModuleDir();
  CefString(&settings.cache_path) = dir + L"\\cache";

  CefRefPtr<App> app = new App();
  CefInitialize(main_args, settings, app.get(), nullptr);

  WNDCLASSEXW wc = { sizeof(wc) };
  wc.lpfnWndProc = Shell::WndProc;
  wc.hInstance = hInst_;
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
  wc.lpszClassName = kClassName;
  wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
  RegisterClassExW(&wc);

  hWnd_ = CreateWindowExW(0, kClassName, L"Windows Chromium Explorer",
                          WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                          1024, 720, nullptr, nullptr, hInst_, nullptr);
  if (!hWnd_) return 1;

  ShowWindow(hWnd_, nCmdShow);
  UpdateWindow(hWnd_);

  MSG msg;
  while (GetMessage(&msg, nullptr, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessage(&msg);
  }
  CefShutdown();
  return (int)msg.wParam;
}

void Shell::CreateBrowser(const std::wstring& url) {
  // Backwards-compatible: create the first tab.
  if (tabs_.empty()) CreateTab(url, true);
  else if (tabs_.back().browser) tabs_.back().browser->GetMainFrame()->LoadURL(CefString(url));
}

// ---- multi-tab ----
void Shell::CreateTab(const std::wstring& url, bool activate) {
  if (!hPage_) return;
  // A per-tab host window so each CEF browser has its own parent.
  HWND host = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE,
                            0, 0, 10, 10, hPage_, nullptr, hInst_, nullptr);
  CefWindowInfo info;
  RECT rc;
  GetClientRect(hPage_, &rc);
  CefRect cr(0, 0, rc.right - rc.left, rc.bottom - rc.top);
  info.SetAsChild(host, cr);
  CefBrowserSettings bs;
  Tab t;
  t.title = L"新建选项卡";
  t.url = url;
  t.host = host;
  tabs_.push_back(t);
  int idx = (int)tabs_.size() - 1;
  CefBrowserHost::CreateBrowser(info, this, CefString(url), bs, nullptr, nullptr);
  // Track which tab this browser belongs to via a pending map (browser arrives in OnAfterCreated).
  pendingTabHost_ = host;
  pendingTabIndex_ = idx;
  if (activate) {
    active_ = idx;
    ActivateTab(idx);
  }
  UpdateTabTitles();
}

void Shell::ActivateTab(int index) {
  if (index < 0 || index >= (int)tabs_.size()) return;
  active_ = index;
  for (int i = 0; i < (int)tabs_.size(); i++) {
    Tab& t = tabs_[i];
    if (t.host) {
      RECT prc;
      GetClientRect(hPage_, &prc);
      SetWindowPos(t.host, nullptr, 0, 0, prc.right - prc.left, prc.bottom - prc.top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      ShowWindow(t.host, i == index ? SW_SHOW : SW_HIDE);
      if (i == index) {
        HWND bh = t.browser ? t.browser->GetHost()->GetWindowHandle() : nullptr;
        if (bh) {
          SetWindowPos(bh, nullptr, 0, 0, prc.right - prc.left, prc.bottom - prc.top,
                       SWP_NOZORDER | SWP_NOACTIVATE);
        }
      }
    }
  }
  browser_ = tabs_[index].browser;
  UpdateTabTitles();
  if (hAddr_ && !tabs_[index].url.empty()) {
    SetDlgItemTextW(hWnd_, ID_ADDR, tabs_[index].url.c_str());
  }
  if (hWnd_) {
    std::wstring t = (!tabs_[index].title.empty() ? tabs_[index].title : L"新建选项卡") +
                     L" - Windows Chromium Explorer";
    SetWindowTextW(hWnd_, t.c_str());
  }
  if (tabs_[index].browser && tabs_[index].browser->GetHost()) {
    tabs_[index].browser->GetHost()->WasResized();
    HWND bhw = tabs_[index].browser->GetHost()->GetWindowHandle();
    if (bhw) {
      // Force CEF's compositor to repaint after a long hide/show cycle.
      browser_->GetHost()->WasHidden(false);
      InvalidateRect(bhw, nullptr, TRUE);
      RedrawWindow(bhw, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
      SetFocus(bhw);
    }
  }
  loading_ = tabs_[index].loading;
  canBack_ = tabs_[index].canBack;
  canForward_ = tabs_[index].canForward;
  if (hWnd_) PostMessageW(hWnd_, WM_APP + 1, 0, 0);
}

void Shell::CloseTab(int index) {
  if (index < 0 || index >= (int)tabs_.size()) return;
  Tab& t = tabs_[index];
  // Detach the browser; destroy its host window (takes the CEF browser window with it).
  // CEF notices the destroyed window and shuts that browser down without touching our top-level.
  HWND host = t.host;
  t.host = nullptr;
  if (t.browser) {
    HWND bh = t.browser->GetHost()->GetWindowHandle();
    (void)bh;
  }
  t.browser = nullptr;
  tabs_.erase(tabs_.begin() + index);
  if (host) DestroyWindow(host);
  if (active_ > index) active_--;
  if (tabs_.empty()) {
    PostMessageW(hWnd_, WM_CLOSE, 0, 0);
    return;
  }
  if (active_ >= (int)tabs_.size()) active_ = (int)tabs_.size() - 1;
  if (active_ < 0) active_ = 0;
  ActivateTab(active_);
  UpdateTabTitles();
}

void Shell::UpdateTabTitles() {
  if (hTabStrip_) InvalidateRect(hTabStrip_, nullptr, TRUE);
}

void Shell::OnTabClick(int x) {
  // Tab widths are computed in the strip painter; replicate the same math.
  int w = 0;
  if (hTabStrip_) {
    RECT rc;
    GetClientRect(hTabStrip_, &rc);
    w = rc.right - rc.left;
  }
  int n = (int)tabs_.size();
  if (n <= 0 || w <= 0) return;
  int tabW = w / n;
  if (tabW < 60) tabW = 60;
  int idx = x / tabW;
  if (idx < 0) idx = 0;
  if (idx >= n) idx = n - 1;
  // Clicking the close area (right 18px of a tab) closes it.
  int within = x - idx * tabW;
  if (within > tabW - 18) {
    CloseTab(idx);
  } else {
    ActivateTab(idx);
  }
}

int Shell::TabWidth() const {
  if (!hTabStrip_) return 0;
  RECT rc;
  GetClientRect(hTabStrip_, &rc);
  int w = rc.right - rc.left;
  int n = (int)tabs_.size();
  if (n <= 0 || w <= 0) return 0;
  int tw = w / n;
  if (tw < 60) tw = 60;
  return tw;
}

int Shell::TabIndexAt(int x) const {
  int n = (int)tabs_.size();
  if (n <= 0) return -1;
  int tw = TabWidth();
  if (tw <= 0) return -1;
  int idx = x / tw;
  if (idx < 0) return 0;
  if (idx >= n) return n - 1;
  return idx;
}

void Shell::OnTabMiddleClick(int x) {
  int idx = TabIndexAt(x);
  if (idx >= 0) CloseTab(idx);
}

void Shell::OnTabRightClick(POINT pt) {
  int idx = TabIndexAt(pt.x);
  if (idx < 0) return;
  HMENU m = CreatePopupMenu();
  AppendMenuW(m, MF_STRING, 9001 + idx, L"关闭选项卡");
  AppendMenuW(m, MF_STRING, 9001 + (int)tabs_.size() + idx, L"关闭其他选项卡");
  AppendMenuW(m, MF_SEPARATOR, 0, 0);
  AppendMenuW(m, MF_STRING, 9101, L"新建选项卡");
  ClientToScreen(hTabStrip_, &pt);
  SetForegroundWindow(hWnd_);
  int cmd = (int)TrackPopupMenuEx(m, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD, pt.x, pt.y, hWnd_, nullptr);
  DestroyMenu(m);
  if (cmd == 9101) {
    CreateTab(L"about:blank", true);
  } else if (cmd >= 9001) {
    // close tab or close-others
    int tabCount = (int)tabs_.size();
    int closeIdx = cmd - 9001;
    if (closeIdx < tabCount) {
      CloseTab(closeIdx);
    } else {
      int otherIdx = closeIdx - tabCount;
      // close everything except otherIdx: iterate from end
      for (int i = tabCount - 1; i >= 0; i--) {
        if (i == otherIdx) continue;
        if (tabs_[i].browser) tabs_[i].browser->GetHost()->CloseBrowser(true);
        tabs_.erase(tabs_.begin() + i);
        if (otherIdx > i) otherIdx--;
      }
      if (tabs_.empty()) { PostMessageW(hWnd_, WM_CLOSE, 0, 0); return; }
      active_ = 0;
      ActivateTab(0);
      UpdateTabTitles();
    }
  }
}

void Shell::OnTabDragStart(int x) {
  dragFrom_ = TabIndexAt(x);
  dragX_ = x;
  dragArmed_ = (dragFrom_ >= 0);
}

void Shell::OnTabDragMove(int x, int y) {
  (void)y;
  int idx = TabIndexAt(x);
  if (idx < 0 || dragFrom_ < 0) return;
  if (idx == dragFrom_) return;
  if (dragFrom_ < (int)tabs_.size() && idx < (int)tabs_.size()) {
    // Remember which tab was active (by identity) so we can restore active_ after reorder.
    CefRefPtr<CefBrowser> activeBrowser =
        (active_ >= 0 && active_ < (int)tabs_.size()) ? tabs_[active_].browser : nullptr;
    Tab moved = tabs_[dragFrom_];
    tabs_.erase(tabs_.begin() + dragFrom_);
    tabs_.insert(tabs_.begin() + idx, moved);
    // Recompute active index by matching the browser pointer.
    active_ = -1;
    if (activeBrowser) {
      for (int k = 0; k < (int)tabs_.size(); k++) {
        if (tabs_[k].browser && tabs_[k].browser->IsSame(activeBrowser)) { active_ = k; break; }
      }
    }
    if (active_ < 0) active_ = 0;
    dragFrom_ = idx;
  }
  UpdateTabTitles();
}

void Shell::OnTabDragEnd(int x, int y) {
  (void)x; (void)y;
  dragFrom_ = -1;
  dragArmed_ = false;
}

void Shell::ResizeBrowser() {
  if (!hPage_) return;
  RECT rc;
  GetClientRect(hPage_, &rc);
  int pw = rc.right - rc.left;
  int ph = rc.bottom - rc.top;
  // Every tab has its own host window; resize them all to the page area.
  for (size_t i = 0; i < tabs_.size(); i++) {
    Tab& t = tabs_[i];
    if (t.host) SetWindowPos(t.host, nullptr, 0, 0, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
    if (t.browser) {
      HWND bh = t.browser->GetHost()->GetWindowHandle();
      if (bh) SetWindowPos(bh, nullptr, 0, 0, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
    }
  }
  if (browser_ && browser_->GetHost()) browser_->GetHost()->WasResized();
}

void Shell::SetStatus(const wchar_t* text) {
  if (hStatus_) SetWindowTextW(hStatus_, text);
}

void Shell::Navigate(const std::wstring& url) {
  if (browser_) browser_->GetMainFrame()->LoadURL(CefString(url));
}

void Shell::ShowMenu(int cmdId, HMENU menu) {
  if (!menu) return;
  HWND btn = GetDlgItem(hWnd_, cmdId);
  if (!btn) { DestroyMenu(menu); return; }
  RECT rc;
  GetWindowRect(btn, &rc);
  // Menus need the owner window in the foreground or Windows closes them at once.
  SetForegroundWindow(hWnd_);
  UINT cmd = TrackPopupMenuEx(menu, TPM_LEFTALIGN | TPM_TOPALIGN,
                              rc.left, rc.bottom, hWnd_, nullptr);
  DestroyMenu(menu);
  (void)cmd;
}

void Shell::UpdateButtons() {
  // called from CEF UI thread: post to our window thread
  if (!g_shell || !g_shell->hWnd_) return;
  PostMessageW(g_shell->hWnd_, WM_APP + 1, 0, 0);
}

void Shell::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  if (g_shell && g_shell->pendingTabIndex_ >= 0 &&
      g_shell->pendingTabIndex_ < (int)g_shell->tabs_.size()) {
    g_shell->tabs_[g_shell->pendingTabIndex_].browser = browser;
    browser_ = browser;
    HWND bh = browser->GetHost()->GetWindowHandle();
    if (g_shell->hPage_) {
      RECT rc;
      GetClientRect(g_shell->hPage_, &rc);
      Tab& t = g_shell->tabs_[g_shell->pendingTabIndex_];
      if (t.host) SetWindowPos(t.host, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                               SWP_NOZORDER | SWP_NOACTIVATE);
      if (bh) SetWindowPos(bh, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                           SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (g_shell->pendingTabIndex_ != g_shell->active_) {
      // not the active tab: hide its host
      Tab& t = g_shell->tabs_[g_shell->pendingTabIndex_];
      if (t.host) ShowWindow(t.host, SW_HIDE);
    }
    g_shell->pendingTabHost_ = nullptr;
    g_shell->pendingTabIndex_ = -1;
  }
}

void Shell::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  for (int i = 0; i < (int)tabs_.size(); i++) {
    if (tabs_[i].browser && tabs_[i].browser->IsSame(browser)) {
      tabs_[i].browser = nullptr;
    }
  }
  if (browser_ && browser_->IsSame(browser)) browser_ = nullptr;
  UpdateTabTitles();
}

void Shell::OnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                        TransitionType transition_type) {
  if (!frame->IsMain()) return;
  if (g_shell && g_shell->hWnd_) {
    for (int i = 0; i < (int)g_shell->tabs_.size(); i++) {
      if (g_shell->tabs_[i].browser && g_shell->tabs_[i].browser->IsSame(browser)) {
        g_shell->tabs_[i].url = frame->GetURL().ToWString();
        break;
      }
    }
    if (g_shell->active_ >= 0 && g_shell->active_ < (int)g_shell->tabs_.size() &&
        g_shell->tabs_[g_shell->active_].browser &&
        g_shell->tabs_[g_shell->active_].browser->IsSame(browser)) {
      SetDlgItemTextW(g_shell->hWnd_, ID_ADDR, frame->GetURL().ToWString().c_str());
      SetWindowTextW(g_shell->hStatus_, L"正在等待 site...");
    }
    g_shell->UpdateTabTitles();
  }
}

void Shell::OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                      int httpStatusCode) {
  if (!frame->IsMain()) return;
  if (g_shell && g_shell->hWnd_ && g_shell->hStatus_) {
    SetWindowTextW(g_shell->hStatus_, L"完成");
  }
}

void Shell::OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool isLoading,
                                 bool canGoBack, bool canGoForward) {
  // Track per-tab back/forward; only the active tab updates the toolbar state.
  for (int i = 0; i < (int)tabs_.size(); i++) {
    if (tabs_[i].browser && tabs_[i].browser->IsSame(browser)) {
      tabs_[i].canBack = canGoBack;
      tabs_[i].canForward = canGoForward;
      tabs_[i].loading = isLoading;
      if (i == active_) {
        loading_ = isLoading;
        canBack_ = canGoBack;
        canForward_ = canGoForward;
        if (g_shell && g_shell->hWnd_) PostMessageW(g_shell->hWnd_, WM_APP + 1, 0, 0);
      }
      break;
    }
  }
}

void Shell::OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                        ErrorCode errorCode, const CefString& errorText,
                        const CefString& failedUrl) {
  if (errorCode == ERR_ABORTED) return;
  if (g_shell && g_shell->hWnd_ && g_shell->hStatus_) {
    std::wstring msg = L"无法显示此网页 - " + failedUrl.ToWString();
    SetWindowTextW(g_shell->hStatus_, msg.c_str());
  }
}

void Shell::OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString& title) {
  if (!g_shell || !g_shell->hWnd_) return;
  std::wstring newTitle = title.ToWString();
  for (int i = 0; i < (int)tabs_.size(); i++) {
    if (tabs_[i].browser && tabs_[i].browser->IsSame(browser)) {
      tabs_[i].title = newTitle;
      break;
    }
  }
  UpdateTabTitles();
  // Only the active tab owns the window title.
  if (active_ >= 0 && active_ < (int)tabs_.size() &&
      tabs_[active_].browser && tabs_[active_].browser->IsSame(browser)) {
    pageTitle_ = newTitle;
    std::wstring t = pageTitle_ + L" - Windows Chromium Explorer";
    SetWindowTextW(g_shell->hWnd_, t.c_str());
  }
}

// ============ WndProc ============
LRESULT CALLBACK Shell::WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  Shell* s = g_shell;
  switch (msg) {
    case WM_CREATE: {
      if (!s) return -1;
      HINSTANCE h = s->hInst_;
      HDC hdc = GetDC(hWnd);
      // Global UI font: Microsoft YaHei UI (falls back to YaHei).
      s->hFont_ = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
                              L"Microsoft YaHei UI");
      if (!s->hFont_) {
        s->hFont_ = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
                                L"Microsoft YaHei");
      }
      // Tool row (Back/Fwd/Addr/Refresh/Stop/Search)
      // Owner-draw toolbar buttons: transparent (dim) icon by default, colored on hover.
      auto MakeHoverBtn = [&](int idx, int id) -> HWND {
        HWND b = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_NOTIFY,
                               0, 0, 10, 10, hWnd, (HMENU)(INT_PTR)id, h, nullptr);
        s->hov_[idx].hwnd = b;
        s->hov_[idx].anim = 0;
        s->hov_[idx].target = 0;
        if (idx + 1 > s->hovCount_) s->hovCount_ = idx + 1;
        SetWindowTheme(b, L"", L"");  // disable visual-style border/hot-tracking on the owner-draw control
        InvalidateRect(b, nullptr, FALSE);
        // Subclass: pump hover enter/leave into the animation.
        SetWindowSubclass(b, [](HWND hBtn, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) -> LRESULT {
          Shell* sh = g_shell;
          if (sh && m == WM_PAINT) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hBtn, &ps);
            RECT rc; GetClientRect(hBtn, &rc);
            int i = sh->HitHoverButton(hBtn);
            if (i >= 0) sh->PaintHoverButton(i, dc, rc);
            EndPaint(hBtn, &ps);
            return 0;
          }
          if (sh) {
            int idx2 = sh->HitHoverButton(hBtn);
            if (idx2 >= 0) {
              if (m == WM_LBUTTONUP) {
                HWND par = GetParent(hBtn);
                if (par) PostMessageW(par, WM_COMMAND, (WPARAM)(UINT)(BN_CLICKED << 16 | GetDlgCtrlID(hBtn)), (LPARAM)hBtn);
                return 0;
              }
              if (m == WM_MOUSEMOVE) {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hBtn, 0 };
                TrackMouseEvent(&tme);
                sh->hov_[idx2].target = 100;
                SetTimer(sh->hWnd_, kHoverTimer, 16, nullptr);
              } else if (m == WM_MOUSELEAVE) {
                sh->hov_[idx2].target = 0;
                SetTimer(sh->hWnd_, kHoverTimer, 16, nullptr);
              }
            }
          }
          return DefSubclassProc(hBtn, m, w, l);
        }, 0, 0);
        return b;
      };
      HWND bBack = MakeHoverBtn(0, ID_BACK);
      HWND bFwd = MakeHoverBtn(1, ID_FWD);
      HWND bRefresh = MakeHoverBtn(2, ID_REFRESH);
      HWND bStop = MakeHoverBtn(3, ID_STOP);
      HWND bGo = MakeHoverBtn(4, ID_GO);

      s->hAddr_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"https://www.example.com",
                                  WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                  0, 0, 10, 10, hWnd, (HMENU)(INT_PTR)ID_ADDR, h, nullptr);
      s->hSearch_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"默认搜索",
                                    WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                    0, 0, 10, 10, hWnd, (HMENU)(INT_PTR)ID_SEARCH, h, nullptr);
      HWND bSearch = CreateWindowW(L"BUTTON", L"🔍", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                    0, 0, 10, 10, hWnd, (HMENU)(INT_PTR)ID_SEARCH_BTN, h, nullptr);

      s->hBtnBack_ = bBack; s->hBtnFwd_ = bFwd;
      s->hBtnRefresh_ = bRefresh; s->hBtnStop_ = bStop; s->hBtnGo_ = bGo;
      s->hBtnSearch_ = bSearch;
      SetButtonIcon(bBack, L"back.bmp", true);
      SetButtonIcon(bFwd, L"forward.bmp", true);
      SetButtonIcon(bRefresh, L"refresh.bmp", true);
      SetButtonIcon(bStop, L"stop.bmp", true);
      SetButtonIcon(bGo, L"go.bmp", true);

      // Menus
      {
        HMENU bar = BuildMainMenu();
        // We draw menu items as buttons; also set window menu for reference
        SetMenu(hWnd, nullptr);
        DestroyMenu(bar);
      }
      const wchar_t* menuLabels[] = { L"文件(F)", L"编辑(E)", L"查看(V)", L"收藏夹(A)", L"工具(T)", L"帮助(H)" };
      for (int i = 0; i < 6; i++) {
        HWND b = CreateWindowW(L"BUTTON", menuLabels[i], WS_CHILD | WS_VISIBLE | BS_FLAT | BS_PUSHBUTTON,
                               0, 0, 10, 10, hWnd, (HMENU)(INT_PTR)(ID_MENU_FILE + i), h, nullptr);
        s->hMenuButtons_.push_back(b);
      }

      // Favorites bar + Command bar (static, owner-drawn simple)
      s->hFavBar_ = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_NOTIFY,
                                  0, 0, 10, 10, hWnd, (HMENU)1016, h, nullptr);
      s->hCmdBar_ = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_NOTIFY,
                                  0, 0, 10, 10, hWnd, (HMENU)1017, h, nullptr);
      // Tab strip
      s->hTabStrip_ = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_NOTIFY,
                                    0, 0, 10, 10, hWnd, (HMENU)(INT_PTR)ID_TABSTRIP, h, nullptr);
      s->hBtnNewTab_ = CreateWindowW(L"BUTTON", L"✚", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                     0, 0, 10, 10, hWnd, (HMENU)(INT_PTR)ID_NEWTAB, h, nullptr);
      {
        auto paintStrip = [](HWND hw, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) -> LRESULT {
          if (m == WM_PAINT) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hw, &ps);
            RECT rc; GetClientRect(hw, &rc);
            FillRect(dc, &rc, (HBRUSH)(COLOR_BTNFACE + 1));
            const wchar_t* text = (const wchar_t*)data;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(0, 0, 0));
            HFONT oldF = (HFONT)SelectObject(dc, g_shell ? g_shell->hFont_ : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            RECT tr = rc; tr.left += 4;
            DrawTextW(dc, text, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
            if (oldF) SelectObject(dc, oldF);
            EndPaint(hw, &ps);
            return 0;
          }
          return DefSubclassProc(hw, m, w, l);
        };
        SetWindowSubclass(s->hFavBar_, paintStrip, 0, (DWORD_PTR)L"收藏夹    网页快讯库    建议网站");
        // Tab strip: custom paint (titles + close X) + click handling
        SetWindowSubclass(s->hTabStrip_, [](HWND hw, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) -> LRESULT {
          Shell* sh = g_shell;
          if (!sh) return DefSubclassProc(hw, m, w, l);
          if (m == WM_PAINT) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hw, &ps);
            RECT rc; GetClientRect(hw, &rc);
            FillRect(dc, &rc, (HBRUSH)(COLOR_BTNFACE + 1));
            HFONT oldF2 = (HFONT)SelectObject(dc, sh->hFont_ ? sh->hFont_ : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            int n = (int)sh->tabs_.size();
            if (n > 0) {
              int tabW = (rc.right - rc.left) / n;
              if (tabW < 60) tabW = 60;
              for (int i = 0; i < n; i++) {
                RECT tr = { i * tabW, 0, i * tabW + tabW - 1, rc.bottom };
                // active tab: lighter (white) background; inactive: face color
                HBRUSH br = (i == sh->active_) ? (HBRUSH)GetStockObject(WHITE_BRUSH)
                                               : (HBRUSH)(COLOR_BTNFACE + 1);
                FillRect(dc, &tr, br);
                // border
                FrameRect(dc, &tr, (HBRUSH)GetStockObject(GRAY_BRUSH));
                // title text
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(0, 0, 0));
                RECT txt = tr;
                txt.left += 6; txt.right -= 16;
                const wchar_t* title = sh->tabs_[i].title.empty() ? L"新建选项卡" : sh->tabs_[i].title.c_str();
                DrawTextW(dc, title, -1, &txt, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
                // close X
                RECT xr = { tr.right - 14, tr.top + 5, tr.right - 4, tr.bottom - 5 };
                DrawTextW(dc, L"\u00D7", -1, &xr, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
              }
            }
            if (oldF2) SelectObject(dc, oldF2);
            EndPaint(hw, &ps);
            return 0;
          }
          if (m == WM_LBUTTONDOWN) {
            int x = (short)LOWORD(l);
            sh->OnTabDragStart(x);
            return 0;
          }
          if (m == WM_MOUSEMOVE && sh->dragArmed_) {
            int x = (short)LOWORD(l), y = (short)HIWORD(l);
            if (abs(x - sh->dragX_) > 12) {
              sh->OnTabDragMove(x, y);
              sh->dragX_ = x;
            }
            return 0;
          }
          if (m == WM_LBUTTONUP) {
            int x = (short)LOWORD(l);
            if (sh->dragArmed_) {
              sh->OnTabDragEnd(x, (short)HIWORD(l));
              // if not moved (no reorder happened) treat as click on current tab
              int idx = sh->TabIndexAt(x);
              if (idx >= 0) {
                int tw = sh->TabWidth();
                int within = x - idx * tw;
                if (tw > 0 && within > tw - 18) sh->CloseTab(idx);
                else sh->ActivateTab(idx);
              }
            }
            return 0;
          }
          if (m == WM_MBUTTONDOWN) {
            int x = (short)LOWORD(l);
            sh->OnTabMiddleClick(x);
            return 0;
          }
          if (m == WM_RBUTTONUP) {
            POINT pt = { (short)LOWORD(l), (short)HIWORD(l) };
            sh->OnTabRightClick(pt);
            return 0;
          }
          return DefSubclassProc(hw, m, w, l);
        }, 0, 0);
        SetWindowSubclass(s->hCmdBar_, paintStrip, 0, (DWORD_PTR)L"主页    RSS    打印    页面(P)    安全(S)    工具(O)    帮助(?)");
      }

      // Status bar
      s->hStatus_ = CreateWindowW(L"STATIC", L"完成", WS_CHILD | WS_VISIBLE | SS_SUNKEN,
                                  0, 0, 10, 10, hWnd, (HMENU)(INT_PTR)ID_STATUS, h, nullptr);
      s->hZoom_ = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | CBS_HASSTRINGS,
                                0, 0, 10, 10, hWnd, (HMENU)(INT_PTR)ID_Zoom, h, nullptr);
      SendMessageW(s->hZoom_, CB_ADDSTRING, 0, (LPARAM)L"50%");
      SendMessageW(s->hZoom_, CB_ADDSTRING, 0, (LPARAM)L"75%");
      SendMessageW(s->hZoom_, CB_ADDSTRING, 0, (LPARAM)L"100%");
      SendMessageW(s->hZoom_, CB_ADDSTRING, 0, (LPARAM)L"125%");
      SendMessageW(s->hZoom_, CB_ADDSTRING, 0, (LPARAM)L"150%");
      SendMessageW(s->hZoom_, CB_ADDSTRING, 0, (LPARAM)L"200%");
      SendMessageW(s->hZoom_, CB_SETCURSEL, 2, 0);

      // Page area (CEF)
      s->hPage_ = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE,
                                0, 0, 10, 10, hWnd, nullptr, h, nullptr);

      // Subclass address edit for Enter
      SetWindowSubclass(s->hAddr_, [](HWND hEdit, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) -> LRESULT {
        if (m == WM_KEYDOWN && w == VK_RETURN) {
          HWND parent = GetParent(hEdit);
          if (parent) PostMessageW(parent, WM_COMMAND, (WPARAM)(UINT)(1 << 16 | ID_GO), (LPARAM)hEdit);
          return 0;
        }
        return DefSubclassProc(hEdit, m, w, l);
      }, 0, 0);

      // Subclass search edit for Enter
      SetWindowSubclass(s->hSearch_, [](HWND hEdit, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) -> LRESULT {
        if (m == WM_KEYDOWN && w == VK_RETURN) {
          HWND parent = GetParent(hEdit);
          if (parent) PostMessageW(parent, WM_COMMAND, (WPARAM)(UINT)(1 << 16 | ID_SEARCH_BTN), (LPARAM)hEdit);
          return 0;
        }
        return DefSubclassProc(hEdit, m, w, l);
      }, 0, 0);

      // Apply the YaHei font to every child control created so far.
      {
        struct FontCtx { HFONT f; };
        FontCtx ctx = { s->hFont_ };
        EnumChildWindows(hWnd, [](HWND hChild, LPARAM lp) -> BOOL {
          HFONT f = ((FontCtx*)lp)->f;
          if (f) SendMessageW(hChild, WM_SETFONT, (WPARAM)f, TRUE);
          return TRUE;
        }, (LPARAM)&ctx);
        SendMessageW(hWnd, WM_SETFONT, (WPARAM)s->hFont_, TRUE);
      }
      s->CreateTab(L"https://www.example.com", true);
      return 0;
    }

    case WM_APP + 1: {  // UI update from CEF thread
      if (s) {
        SetButtonIcon(s->hBtnBack_, L"back.bmp", s->canBack_);
        SetButtonIcon(s->hBtnFwd_, L"forward.bmp", s->canForward_);
        if (s->hStatus_) SetWindowTextW(s->hStatus_, s->loading_ ? L"正在加载..." : L"完成");
      }
      return 0;
    }

    case WM_SIZE: {
      if (s) {
        int w = LOWORD(lParam), h = HIWORD(lParam);
        int y = 0;
        // Row 0: Back(24) Fwd(24) Address(stretch) Go(24) Refresh(24) Stop(24) Search(120) SearchBtn(24)
        const int btnH = 28, pad = 2;
        int y0 = 4;
        MoveWindow(s->hBtnBack_, pad, y0, 30, btnH, TRUE);
        MoveWindow(s->hBtnFwd_, pad + 32, y0, 30, btnH, TRUE);
        int btnCount = 4;
        int right = w - pad;
        MoveWindow(s->hBtnSearch_, right - 26, y0, 26, btnH, TRUE);
        right -= 28;
        MoveWindow(s->hSearch_, right - 120, y0 + 2, 120, 22, TRUE);
        right -= 122;
        MoveWindow(s->hBtnStop_, right - 26, y0, 26, btnH, TRUE);
        right -= 28;
        MoveWindow(s->hBtnRefresh_, right - 26, y0, 26, btnH, TRUE);
        right -= 28;
        MoveWindow(s->hBtnGo_, right - 26, y0, 26, btnH, TRUE);
        right -= 28;
        int addrX = pad + 32 + 30 + 4;
        MoveWindow(s->hAddr_, addrX, y0 + 2, right - addrX - 4, 22, TRUE);
        y += 36;
        // Row 1: Menu bar (implicitly drawn) — 6 menu buttons
        for (size_t i = 0; i < s->hMenuButtons_.size(); i++) {
          MoveWindow(s->hMenuButtons_[i], 2 + (int)i * 64, y, 62, 20, TRUE);
        }
        y += 22;
        // Row 2: Favorites bar
        MoveWindow(s->hFavBar_, 0, y, w, 24, TRUE);
        y += 24;
        // Row 3: Tabs
        MoveWindow(s->hTabStrip_, 0, y, w - 90, 24, TRUE);
        MoveWindow(s->hBtnNewTab_, w - 88, y, 88, 24, TRUE);
        y += 24;
        // Row 4: Command bar
        MoveWindow(s->hCmdBar_, 0, y, w, 22, TRUE);
        y += 22;
        // Status bar at bottom
        MoveWindow(s->hStatus_, 0, h - 22, w - 220, 22, TRUE);
        MoveWindow(s->hZoom_, w - 210, h - 22, 70, 22, TRUE);
        // Page
        int pageH = h - y - 22;
        if (pageH < 50) pageH = 50;
        MoveWindow(s->hPage_, 0, y, w, pageH, TRUE);
        s->ResizeBrowser();
      }
      return 0;
    }

    case WM_TIMER:
      if (s && wParam == kHoverTimer) {
        s->UpdateHoverAnimation();
        return 0;
      }
      break;

    case WM_DRAWITEM: {
      LPDRAWITEMSTRUCT dis = (LPDRAWITEMSTRUCT)lParam;
      if (!dis || (dis->CtlType != ODT_BUTTON && dis->CtlType != ODT_STATIC)) return 0;

      if (s) {
        int idx = -1;
        for (int i = 0; i < s->hovCount_; i++) { if (s->hov_[i].hwnd == dis->hwndItem) { idx = i; break; } }
        if (idx >= 0) {
          s->PaintHoverButton(idx, dis->hDC, dis->rcItem);
          return TRUE;
        }
      }
      return 0;
    }

    case WM_COMMAND: {
      int id = LOWORD(wParam);
      int notify = HIWORD(wParam);
      if (!s) break;
      // Menu buttons
      if (id >= ID_MENU_FILE && id <= ID_MENU_HELP && notify == BN_CLICKED) {
        HMENU m = BuildMenu(id);
        s->ShowMenu(id, m);
        return 0;
      }
      // Menus commands
      switch (id) {
        case ID_GO: {
          wchar_t url[2048] = { 0 };
          GetDlgItemTextW(hWnd, ID_ADDR, url, 2048);
          if (url[0]) s->Navigate(url);
          return 0;
        }
        case ID_SEARCH_BTN: {
          wchar_t q[512] = { 0 };
          GetDlgItemTextW(hWnd, ID_SEARCH, q, 512);
          std::wstring url = std::wstring(L"https://www.bing.com/search?q=") + q;
          s->Navigate(url);
          return 0;
        }
        case ID_BACK: if (s->browser_) s->browser_->GoBack(); return 0;
        case ID_FWD: if (s->browser_) s->browser_->GoForward(); return 0;
        case ID_STOP: if (s->browser_) s->browser_->StopLoad(); return 0;
        case ID_REFRESH: if (s->browser_) s->browser_->Reload(); return 0;
        case ID_HOME: s->Navigate(L"https://www.example.com"); return 0;
        case ID_NEWTAB: s->CreateTab(L"about:blank", true); return 0;
        case CMD_FILE_EXIT: PostMessageW(hWnd, WM_CLOSE, 0, 0); return 0;
        case CMD_FILE_NEWTAB: case CMD_FILE_NEWWIN: case CMD_FILE_NEWSESS: return 0;
        case CMD_VIEW_REFRESH: if (s->browser_) s->browser_->Reload(); return 0;
        case CMD_VIEW_STOP: if (s->browser_) s->browser_->StopLoad(); return 0;
        case CMD_VIEW_GOBACK: if (s->browser_) s->browser_->GoBack(); return 0;
        case CMD_VIEW_GOFWD: if (s->browser_) s->browser_->GoForward(); return 0;
        case CMD_VIEW_FULLSCREEN: {
          static bool full = false;
          full = !full;
          if (full) ShowWindow(hWnd, SW_MAXIMIZE);
          return 0;
        }
        case CMD_VIEW_ZOOM_50: case CMD_VIEW_ZOOM_75: case CMD_VIEW_ZOOM_100:
        case CMD_VIEW_ZOOM_125: case CMD_VIEW_ZOOM_150: case CMD_VIEW_ZOOM_200: {
          int idx = id - CMD_VIEW_ZOOM_50;
          int levels[] = { 50, 75, 100, 125, 150, 200 };
          SendMessageW(s->hZoom_, CB_SETCURSEL, idx, 0);
          if (s->browser_) {
            s->browser_->GetHost()->SetZoomLevel(levels[idx] / 100.0 - 1.0);
          }
          return 0;
        }
        case CMD_HELP_ABOUT: {
          MessageBoxW(hWnd,
            L"关于 Windows Chromium Explorer\n\n"
            L"版本: 8.0.6001.18702\n"
            L"CE 8 - Chromium Explorer 8\n"
            L"Chromium (CEF 119.4.7)",
            L"关于 Chromium Explorer", MB_OK | MB_ICONINFORMATION);
          return 0;
        }
      }
      break;
    }

    case WM_CLOSE:
      if (s && s->closingLock_) return 0;  // CEF browser teardown cascade, not the user
      if (s && s->browser_) s->browser_->GetHost()->CloseBrowser(true);
      DestroyWindow(hWnd);
      return 0;

    case WM_DESTROY:
      if (s && s->hFont_) { DeleteObject(s->hFont_); s->hFont_ = nullptr; }
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hWnd, msg, wParam, lParam);
}
