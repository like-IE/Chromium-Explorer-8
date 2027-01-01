#include "package.h"
#include "artwork.h"

#include <commctrl.h>
#include <shobjidl.h>
#include <thread>

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace setup {
enum Page { Welcome, License, Options, Installing, Finished };
enum Control { DefaultFolder = 110, OtherFolder, Terms, Verify, Bar, Back, Next, Cancel };
constexpr UINT kProgress = WM_APP + 1, kComplete = WM_APP + 2;
constexpr const wchar_t* kProduct = kRegression ? L"Chromium Explorer 8 (CEF119 Test)" :
                                                 L"Chromium Explorer 8";

std::wstring TermsText() {
  HMODULE module = GetModuleHandleW(nullptr);
  auto resource = FindResourceW(module, MAKEINTRESOURCEW(101), RT_RCDATA);
  if (!resource)
    return {};
  auto data = static_cast<const char*>(LockResource(LoadResource(module, resource)));
  int len = static_cast<int>(SizeofResource(module, resource));
  if (!data || len <= 0)
    return {};
  std::wstring text(len, 0);
  text.resize(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, len, text.data(), len));
  std::wstring terms = L"Chromium Explorer 8\r\n\r\n";
  for (wchar_t ch : text) {
    if (ch == L'\n')
      terms += L'\r';
    if (ch != L'\r')
      terms += ch;
  }
  return terms + (kRegression ? L"\r\n\r\n本包仅供本地安装测试，使用 CEF 119。"
                              : L"\r\n\r\n本包使用 Supermium 144。") +
         L"浏览器内核、AB Download Manager 和 Java 运行库由各自的许可条款授权。"
         L"请参阅安装目录中的许可证和第三方声明。";
}

struct Wizard {
  HWND window = nullptr;
  HBITMAP background = nullptr;
  HBRUSH pattern = nullptr;
  HFONT body = nullptr, heading = nullptr, bold = nullptr;
  bool contrast = false, preview = false, verify = true;
  bool custom = false;
  int dpi = 96, step = 0, percent = 0;
  Page page = Welcome;
  fs::path source, target;
  std::thread worker;
  std::atomic<bool> cancelled{false};

  ~Wizard() {
    cancelled = true;
    if (worker.joinable())
      worker.join();
    if (window)
      DestroyWindow(window);
    for (HGDIOBJ o : {HGDIOBJ(pattern), HGDIOBJ(background), HGDIOBJ(heading),
                      HGDIOBJ(bold), HGDIOBJ(body)})
      if (o)
        DeleteObject(o);
  }

  int Px(int value) const { return MulDiv(value, dpi, 96); }
  HWND Item(int id) const { return GetDlgItem(window, id); }

  void Appearance() {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    contrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
               (hc.dwFlags & HCF_HIGHCONTRASTON);
    if (pattern)
      DeleteObject(pattern);
    if (background)
      DeleteObject(background);
    HDC dc = GetDC(window);
    background = Backdrop(dc, Px(kWidth), Px(kHeight), contrast);
    ReleaseDC(window, dc);
    pattern = background ? CreatePatternBrush(background) : nullptr;
    InvalidateRect(window, nullptr, TRUE);
  }

  void Place(int id, int x, int y, int w, int h, const wchar_t* caption = nullptr) {
    HWND item = Item(id);
    if (caption)
      SetWindowTextW(item, caption);
    SetWindowPos(item, nullptr, Px(x), Px(y), Px(w), Px(h),
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  }

  void Navigate(Page next) {
    page = next;
    for (int i = DefaultFolder; i <= Cancel; ++i)
      ShowWindow(Item(i), SW_HIDE);
    int focus = Next;
    switch (page) {
      case Welcome:
        Place(DefaultFolder, 46, 205, 450, 18);
        Place(OtherFolder, 46, 224, 450, 18);
        CheckRadioButton(window, DefaultFolder, OtherFolder, custom ? OtherFolder : DefaultFolder);
        Place(Next, 331, 254, 81, 24, L"下一步(&N) >");
        Place(Cancel, 419, 254, 81, 24, L"取消");
        focus = custom ? OtherFolder : DefaultFolder;
        break;
      case License:
        Place(Terms, 35, 91, 466, 151);
        SendMessageW(Item(Terms), EM_SETSEL, 0, 0);
        SendMessageW(Item(Terms), EM_SCROLLCARET, 0, 0);
        Place(Back, 243, 254, 81, 24, L"< 上一步(&B)");
        Place(Next, 331, 254, 81, 24, L"我同意(&A)");
        Place(Cancel, 419, 254, 81, 24, L"我不同意(&D)");
        break;
      case Options:
        Place(Verify, 35, 91, 450, 21);
        CheckDlgButton(window, Verify, verify ? BST_CHECKED : BST_UNCHECKED);
        Place(Back, 243, 254, 81, 24, L"< 上一步(&B)");
        Place(Next, 331, 254, 81, 24, preview ? L"预览安装(&I)" : L"安装(&I)");
        Place(Cancel, 419, 254, 81, 24, L"取消");
        break;
      case Installing:
        Place(Bar, 65, 164, 409, 17);
        SendMessageW(Item(Bar), PBM_SETPOS, percent, 0);
        if (preview)
          Place(Next, 331, 254, 81, 24, L"下一步(&N) >");
        else
          focus = Cancel;
        Place(Cancel, 419, 254, 81, 24, L"取消");
        EnableWindow(Item(Cancel), TRUE);
        break;
      case Finished:
        if (!kRegression)
          Place(Next, 321, 254, 91, 24, preview ? L"重新预览(&R)" : L"立即启动(&L)");
        Place(Cancel, 419, 254, 81, 24, L"完成(&F)");
        focus = Cancel;
        break;
    }
    SendMessageW(window, DM_SETDEFID, focus == Cancel ? Cancel : Next, 0);
    SetFocus(Item(focus));
    InvalidateRect(window, nullptr, TRUE);
  }

  void Initialize() {
    HDC dc = GetDC(window);
    dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(window, dc);
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    LOGFONTW lf = metrics.lfMessageFont;
    lf.lfHeight = -Px(13);
    body = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_BOLD;
    bold = CreateFontIndirectW(&lf);
    lf.lfHeight = -Px(16);
    lf.lfWeight = FW_NORMAL;
    heading = CreateFontIndirectW(&lf);
    Appearance();
    SetWindowTextW(window, preview ? L"安装 Chromium Explorer 8（界面预览）" :
                   kRegression ? L"Chromium Explorer 8 离线安装测试（CEF 119）" :
                                 L"离线安装 Chromium Explorer 8");
    auto add = [&](int id, const wchar_t* cls, const wchar_t* caption, DWORD flags) {
      HWND child = CreateWindowExW(id == Terms ? WS_EX_CLIENTEDGE : 0, cls, caption,
          WS_CHILD | flags, 0, 0, 0, 0, window, reinterpret_cast<HMENU>(INT_PTR(id)),
          GetModuleHandleW(nullptr), nullptr);
      SendMessageW(child, WM_SETFONT, WPARAM(body), FALSE);
    };
    add(DefaultFolder, L"BUTTON", L"使用推荐的安装位置(&R)", WS_GROUP | WS_TABSTOP | BS_AUTORADIOBUTTON);
    add(OtherFolder, L"BUTTON", L"选择其他安装位置(&C)", BS_AUTORADIOBUTTON);
    add(Terms, L"EDIT", TermsText().c_str(), WS_GROUP | WS_TABSTOP | WS_VSCROLL |
        ES_READONLY | ES_MULTILINE | ES_AUTOVSCROLL);
    SendMessageW(Item(Terms), EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(Px(6), Px(4)));
    add(Verify, L"BUTTON", L"安装后再次检查文件完整性（推荐）(&V)", WS_TABSTOP | BS_AUTOCHECKBOX);
    add(Bar, PROGRESS_CLASSW, L"", PBS_SMOOTH);
    add(Back, L"BUTTON", L"", WS_GROUP | WS_TABSTOP);
    add(Next, L"BUTTON", L"", WS_TABSTOP | BS_DEFPUSHBUTTON);
    add(Cancel, L"BUTTON", L"", WS_TABSTOP);
    RECT rect{0, 0, Px(kWidth), Px(kHeight)};
    AdjustWindowRectEx(&rect, DWORD(GetWindowLongPtrW(window, GWL_STYLE)), FALSE,
                       DWORD(GetWindowLongPtrW(window, GWL_EXSTYLE)));
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int w = rect.right - rect.left, h = rect.bottom - rect.top;
    SetWindowPos(window, nullptr, (work.left + work.right - w) / 2, (work.top + work.bottom - h) / 2,
                 w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    Navigate(Welcome);
  }

  void Paint(HDC dc) {
    RECT bounds{};
    GetClientRect(window, &bounds);
    FillRect(dc, &bounds, pattern ? pattern : GetSysColorBrush(COLOR_WINDOW));
    {
      Gdiplus::Graphics g(dc);
      Emblem(g, float(Px(27)), float(Px(4)), float(Px(70)));
    }
    static const wchar_t* const titles[] = {
      L"欢迎使用 Chromium Explorer 8", L"请阅读许可条款", L"确认安装选项",
      L"正在安装 Chromium Explorer 8…", L"安装完成"};
    HGDIOBJ old = SelectObject(dc, body);
    SetBkMode(dc, TRANSPARENT);
    const COLORREF normal = GetSysColor(COLOR_WINDOWTEXT);
    const COLORREF blue = contrast ? normal : RGB(36, 82, 126);
    const COLORREF muted = contrast ? normal : RGB(91, 107, 119);
    auto label = [&](HFONT font, COLORREF color, int x, int y, int w, int h,
                     const std::wstring& value, UINT flags = DT_WORDBREAK) {
      RECT r{Px(x), Px(y), Px(x+w), Px(y+h)};
      SelectObject(dc, font);
      SetTextColor(dc, color);
      DrawTextW(dc, value.c_str(), -1, &r, flags | DT_NOPREFIX);
    };
    label(heading, blue, 108, 24, 412, 31, titles[page], DT_SINGLELINE | DT_VCENTER);
    auto path = [&](int y) {
      label(body, blue, 47, y, 452, 22, target.native(), DT_SINGLELINE | DT_PATH_ELLIPSIS);
    };
    switch (page) {
      case Welcome:
        label(bold, normal, 35, 82, 470, 21, L"此向导将帮助您安装 Chromium Explorer 8。");
        label(body, normal, 46, 106, 445, 43, kRegression ?
              L"仅供离线安装测试。CEF 119 未启用沙箱，请勿用于上网。下载组件仅用于核对安装文件。" :
              L"安装包已包含 Supermium 144、AB Download Manager 和 Java 运行库。安装过程无需联网。");
        label(body, normal, 46, 151, 442, 20, L"安装位置");
        path(172);
        break;
      case License:
        label(body, blue, 35, 258, 195, 21, L"请仔细阅读以上许可条款。");
        break;
      case Options:
        label(body, normal, 64, 123, 430, 42, L"安装程序会在复制时校验文件。选择此选项，还会重新读取磁盘上的文件，确认内容完整。");
        label(bold, normal, 35, 178, 462, 20, L"安装位置");
        path(201);
        break;
      case Installing: {
        const wchar_t* lines[] = {L"检查安装程序", L"准备安装文件夹", L"复制浏览器和下载组件",
                                 verify ? L"检查已安装的文件" : L"跳过磁盘复核", L"完成安装"};
        for (int i = 0; i < 5; ++i) {
          label(i == step ? bold : body, i <= step ? normal : muted, 131, 77+i*16, 362, 16,
                lines[i], DT_SINGLELINE | DT_VCENTER);
          if (i <= step)
            label(bold, blue, 108, 77+i*16, 21, 16, i == step ? L"›" : L"√", DT_SINGLELINE | DT_VCENTER);
        }
        label(body, normal, 65, 187, 410, 28, cancelled ? L"正在取消安装，请稍候…" :
              (preview ? L"安装进度示例" : L"已完成 " + std::to_wstring(percent) + L"%"));
        break;
      }
      case Finished:
        label(bold, normal, 35, 92, 464, 24, preview ? L"安装向导预览结束。" : L"Chromium Explorer 8 已成功安装。");
        label(body, normal, 46, 125, 446, 44, kRegression ?
              L"离线安装测试完成。此包使用未启用沙箱的 CEF 119，仅供检查安装内容，请勿用于上网。" :
              preview ? L"本次仅预览界面，没有安装或启动浏览器。" :
              L"您可以立即启动浏览器，也可以稍后在安装文件夹中运行 cexplore.exe。");
        if (!preview)
          path(180);
        break;
    }
    if (preview && page != License)
      label(body, blue, 35, 258, 234, 21, L"仅预览，不会安装文件");
    SelectObject(dc, old);
  }

  bool ChooseFolder() {
    IFileDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dialog))))
      return false;
    bool picked = false;
    dialog->SetTitle(L"选择要在其中安装 Chromium Explorer 8 的文件夹");
    IShellItem* item = nullptr;
    if (SUCCEEDED(dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                                     FOS_DONTADDTORECENT | FOS_NOCHANGEDIR)) &&
        SUCCEEDED(dialog->Show(window)) && SUCCEEDED(dialog->GetResult(&item))) {
      PWSTR dir = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &dir))) {
        target = fs::path(dir) / kProduct;
        picked = true;
        CoTaskMemFree(dir);
      }
      item->Release();
    }
    dialog->Release();
    return picked;
  }

  void Close() {
    if (worker.joinable()) {
      cancelled = true;
      EnableWindow(Item(Cancel), FALSE);
      InvalidateRect(window, nullptr, FALSE);
    } else {
      DestroyWindow(window);
    }
  }

  void Complete(Result result) {
    if (worker.joinable())
      worker.join();
    EnableWindow(Item(Cancel), TRUE);
    if (result == Result::Ok) {
      Navigate(Finished);
      return;
    }
    if (result == Result::Cancelled) {
      Close();
      return;
    }
    Navigate(Welcome);
    const wchar_t* message = result == Result::Exists ? L"安装文件夹已存在，请选择其他位置。已有文件未被替换。" :
        result == Result::Invalid || result == Result::Hash ? L"安装包不完整，或文件校验失败。请重新获取安装包。" :
        result == Result::Cleanup ? L"安装未完成，临时文件夹中的部分文件未能清理。" :
        L"无法写入安装位置，请检查剩余空间、路径长度和写入权限。";
    MessageBoxW(window, message, L"未能完成安装", MB_OK | MB_ICONWARNING);
  }

  void Command(int id) {
    if (id == Cancel || id == IDCANCEL) {
      Close();
    } else if (id == Back && (page == Options || page == License)) {
      if (page == Options)
        verify = IsDlgButtonChecked(window, Verify) == BST_CHECKED;
      Navigate(page == Options ? License : Welcome);
    } else if (id == Next || id == IDOK) {
      switch (page) {
        case Welcome:
          custom = IsDlgButtonChecked(window, OtherFolder) == BST_CHECKED;
          if (custom && !ChooseFolder())
            return;
          if (!custom)
            target = source.parent_path() / kProduct;
          Navigate(License);
          break;
        case License:
          Navigate(Options);
          break;
        case Options:
          verify = IsDlgButtonChecked(window, Verify) == BST_CHECKED;
          step = preview ? 2 : 0;
          percent = preview ? 38 : 0;
          cancelled = false;
          Navigate(Installing);
          if (!preview) {
            try {
              worker = std::thread([this] {
                Result result = Install(source, target, verify, cancelled, [this](int i, int n) {
                  PostMessageW(window, kProgress, i, n);
                });
                PostMessageW(window, kComplete, WPARAM(result), 0);
              });
            } catch (...) {
              Complete(Result::Disk);
            }
          }
          break;
        case Installing:
          if (preview)
            Navigate(Finished);
          break;
        case Finished:
          if (kRegression) {
            Close();
          } else if (preview) {
            target = source.parent_path() / kProduct;
            Navigate(Welcome);
          } else {
            const auto exe = target / L"cexplore.exe";
            std::wstring cmd = L"\"" + exe.native() + L"\"";
            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION process{};
            if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0,
                               nullptr, target.c_str(), &startup, &process)) {
              CloseHandle(process.hThread);
              CloseHandle(process.hProcess);
              Close();
            } else {
              MessageBoxW(window, L"无法启动浏览器，请检查安装文件。", kProduct, MB_OK | MB_ICONWARNING);
            }
          }
          break;
      }
    }
  }

  static INT_PTR CALLBACK Proc(HWND win, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<Wizard*>(GetWindowLongPtrW(win, DWLP_USER));
    if (msg == WM_INITDIALOG) {
      self = reinterpret_cast<Wizard*>(lp);
      SetWindowLongPtrW(win, DWLP_USER, lp);
      self->window = win;
      self->Initialize();
      return FALSE;
    }
    if (!self)
      return FALSE;
    switch (msg) {
      case WM_CLOSE:
        self->Close();
        return TRUE;
      case WM_COMMAND:
        if (HIWORD(wp) == BN_CLICKED)
          self->Command(LOWORD(wp));
        return TRUE;
      case WM_ERASEBKGND:
        return TRUE;
      case WM_PRINTCLIENT:
        self->Paint(reinterpret_cast<HDC>(wp));
        return TRUE;
      case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(win, &ps);
        self->Paint(dc);
        EndPaint(win, &ps);
        return TRUE;
      }
      case WM_THEMECHANGED:
      case WM_SYSCOLORCHANGE:
      case WM_SETTINGCHANGE:
        self->Appearance();
        break;
      case WM_CTLCOLORBTN:
      case WM_CTLCOLORSTATIC: {
        auto dc = reinterpret_cast<HDC>(wp);
        auto child = reinterpret_cast<HWND>(lp);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        if (child == self->Item(Terms)) {
          SetBkColor(dc, GetSysColor(COLOR_WINDOW));
          return INT_PTR(GetSysColorBrush(COLOR_WINDOW));
        }
        SetBkMode(dc, TRANSPARENT);
        POINT pt{};
        MapWindowPoints(child, win, &pt, 1);
        SetBrushOrgEx(dc, -pt.x, -pt.y, nullptr);
        return INT_PTR(self->pattern ? self->pattern : GetSysColorBrush(COLOR_WINDOW));
      }
      case kProgress:
        self->step = int(wp);
        self->percent = int(lp);
        SendMessageW(self->Item(Bar), PBM_SETPOS, WPARAM(lp), 0);
        InvalidateRect(win, nullptr, FALSE);
        return TRUE;
      case kComplete:
        self->Complete(static_cast<Result>(wp));
        return TRUE;
      case WM_NCDESTROY:
        self->window = nullptr;
        SetWindowLongPtrW(win, DWLP_USER, 0);
        break;
    }
    return FALSE;
  }

  bool Create(const fs::path& exe, bool demo) {
    source = exe;
    target = source.parent_path() / kProduct;
    preview = demo;
    struct alignas(DWORD) Template {
      DLGTEMPLATE dlg;
      WORD menu, klass, title;
    } t{};
    t.dlg.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | WS_CLIPCHILDREN;
    return CreateDialogIndirectParamW(GetModuleHandleW(nullptr), &t.dlg, nullptr, Proc,
                                      reinterpret_cast<LPARAM>(this)) && window;
  }
};

struct Services {
  ULONG_PTR token = 0;
  HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  Services() {
    Gdiplus::GdiplusStartupInput init;
    Gdiplus::GdiplusStartup(&token, &init, nullptr);
    INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&cc);
  }
  ~Services() {
    if (token)
      Gdiplus::GdiplusShutdown(token);
    if (SUCCEEDED(com))
      CoUninitialize();
  }
};
}  // namespace setup

#ifndef CE8_SETUP_TEST
int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int show) {
  using namespace setup;
  SetProcessDPIAware();
  Services services;
  wchar_t path[32768]{};
  if (!GetModuleFileNameW(nullptr, path, 32768) || !services.token || TermsText().empty())
    return 1;
  fs::path source(path);
  std::ifstream input(source, std::ios::binary);
  Payload contents(input);
  bool preview = !contents.count && source.filename() == L"CE8SetupPreview.exe";
  if (!preview && !contents.count) {
    MessageBoxW(nullptr, L"无法读取浏览器安装包。", kProduct, MB_OK | MB_ICONERROR);
    return 1;
  }
  Wizard wizard;
  if (!wizard.Create(source, preview))
    return 1;
  ShowWindow(wizard.window, show);
  MSG msg;
  while (wizard.window && GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (!IsDialogMessageW(wizard.window, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  return 0;
}
#endif
