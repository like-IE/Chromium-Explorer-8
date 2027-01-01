#include "download_dialog.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cwchar>
#include <utility>

namespace ce8 {
namespace {
enum Control {
  Icon = 101, Heading, Source, Size, Destination, Speed, Bar, AutoClose,
  Primary, Secondary, Details, Method, Map, Notice, Warning, Separator
};

std::wstring Amount(int64_t n) {
  if (n < 1024)
    return std::to_wstring((std::max)(int64_t{0}, n)) + L" 字节";
  double scaled = static_cast<double>(n);
  const wchar_t* unit = L"";
  for (auto* suffix : {L"KB", L"MB", L"GB", L"TB", L"PB", L"EB"}) {
    scaled /= 1024.0;
    unit = suffix;
    if (scaled < 1024)
      break;
  }
  wchar_t text[64] = {};
  swprintf_s(text, L"%.2f %ls", scaled, unit);
  return text;
}

std::wstring Duration(int64_t seconds) {
  if (seconds < 0)
    return L"正在估算…";
  const auto hours = seconds / 3600;
  const auto minutes = (seconds / 60) % 60;
  return (hours ? std::to_wstring(hours) + L" 小时 " : L"") +
         (hours || minutes ? std::to_wstring(minutes) + L" 分 " : L"") +
         std::to_wstring(seconds % 60) + L" 秒";
}

// Remove display controls and Windows filename syntax from remote labels.
// Never interpret the suggested name as a directory, stream, or shortcut.
std::wstring Label(std::wstring value, bool filename = false) {
  for (auto& c : value) {
    if (c < 32 || (c >= 0x202a && c <= 0x202e) ||
        (c >= 0x2066 && c <= 0x2069) || c == 0x200e || c == 0x200f ||
        (filename && wcschr(L"\\/:*?\"<>|", c))) {
      c = L'_';
    }
  }
  if (filename) {
    while (!value.empty() && (value.back() == L'.' || value.back() == L' '))
      value.pop_back();
    if (value.empty() || value.size() > 240)
      return L"download";
  }
  return value;
}

// Programs, scripts, shortcuts and unknown file types require a separate
// decision in Explorer. A web server cannot opt into launching an application.
bool CanOpen(const std::wstring& name) {
  const auto dot = name.rfind(L'.');
  if (dot == std::wstring::npos)
    return false;
  for (auto* suffix : {L".txt", L".jpg", L".jpeg", L".png", L".gif", L".bmp"})
    if (_wcsicmp(name.c_str() + dot, suffix) == 0)
      return true;
  return false;
}

std::wstring PickPath(HWND owner, const std::wstring& name) {
  std::vector<wchar_t> path(32768);
  std::copy(name.begin(), name.end(), path.begin());
  OPENFILENAMEW save = {};
  save.lStructSize = sizeof(save);
  save.hwndOwner = owner;
  save.lpstrFile = path.data();
  save.nMaxFile = static_cast<DWORD>(path.size());
  save.lpstrFilter = L"所有文件 (*.*)\0*.*\0";
  save.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR |
               OFN_PATHMUSTEXIST | OFN_ENABLESIZING | OFN_NODEREFERENCELINKS |
               OFN_DONTADDTORECENT;
  PWSTR folder = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DONT_VERIFY,
                                     nullptr, &folder)))
    save.lpstrInitialDir = folder;
  const BOOL selected = GetSaveFileNameW(&save);
  CoTaskMemFree(folder);
  return selected ? std::wstring(path.data()) : std::wstring();
}

bool Reveal(const std::wstring& path) {
  PIDLIST_ABSOLUTE item = nullptr;
  if (FAILED(SHParseDisplayName(path.c_str(), nullptr, &item, 0, nullptr)))
    return false;
  const auto hr = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
  CoTaskMemFree(item);
  return SUCCEEDED(hr);
}

bool OpenDocument(HWND owner, const std::wstring& path) {
  if (!CanOpen(path))
    return false;
  SHELLEXECUTEINFOW open = {};
  open.cbSize = sizeof(open);
  open.hwnd = owner;
  open.lpVerb = L"open";
  open.lpFile = path.c_str();
  open.nShow = SW_SHOWNORMAL;
  return ShellExecuteExW(&open) != FALSE;
}

void SetLabel(HWND dialog, int id, const std::wstring& text) {
  SetDlgItemTextW(dialog, id, text.c_str());
}

int Fraction(int64_t bytes, int64_t total, int width) {
  if (total <= 0 || bytes <= 0)
    return 0;
  if (bytes >= total)
    return width;
  return (std::min)(width - 1, static_cast<int>(static_cast<double>(bytes) /
                                                static_cast<double>(total) * width));
}
}  // namespace

DownloadDialog::~DownloadDialog() {
  if (window_)
    DestroyWindow(window_);
  if (font_)
    DeleteObject(font_);
}

bool DownloadDialog::Show(std::wstring name, std::wstring type,
                          std::wstring origin, int64_t bytes, Dispatch dispatch,
                          ChoosePath picker, bool visible) {
  if (window_ || dispatch_ || !dispatch)
    return false;
  name_ = Label(std::move(name), true);
  type_ = Label(std::move(type));
  origin_ = Label(std::move(origin));
  transfer_.total = bytes;
  dispatch_ = std::move(dispatch);
  picker_ = picker ? std::move(picker) : ChoosePath(PickPath);
  INITCOMMONCONTROLSEX init{sizeof(init), ICC_PROGRESS_CLASS};
  InitCommonControlsEx(&init);
  struct alignas(DWORD) Template {
    DLGTEMPLATE dialog;
    WORD menu, klass, title;
  } tmpl = {};
  tmpl.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX |
                      DS_MODALFRAME | WS_CLIPCHILDREN;
  tmpl.dialog.dwExtendedStyle = WS_EX_APPWINDOW;
  const auto hwnd = CreateDialogIndirectParamW(
      GetModuleHandleW(nullptr), &tmpl.dialog, nullptr, Procedure,
      reinterpret_cast<LPARAM>(this));
  if (!hwnd || !window_)
    return false;
  if (visible)
    ShowWindow(window_, SW_SHOWNORMAL);
  return true;
}

bool DownloadDialog::WatchShutdown(const std::atomic<bool>& stopping) {
  stopping_ = std::cref(stopping);
  return window_ && SetTimer(window_, 1, 100, nullptr) != 0;
}

INT_PTR CALLBACK DownloadDialog::Procedure(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  auto* self = reinterpret_cast<DownloadDialog*>(GetWindowLongPtrW(hwnd, DWLP_USER));
  if (msg == WM_INITDIALOG) {
    self = reinterpret_cast<DownloadDialog*>(lp);
    SetWindowLongPtrW(hwnd, DWLP_USER, lp);
    self->window_ = hwnd;
    self->Initialize();
    SetFocus(GetDlgItem(hwnd, Secondary));
    return FALSE;
  }
  if (!self)
    return FALSE;
  switch (msg) {
    case WM_TIMER:
      if (wp != 1 || !self->Stopping())
        return FALSE;
      // A native file picker or confirmation runs a nested message loop.
      // Close only our own modal popup. Unwind Click before destroying its owner.
      // The picker need not be the active window when the browser quits.
      if (HWND popup = GetWindow(hwnd, GW_ENABLEDPOPUP);
          popup && popup != hwnd && GetWindowThreadProcessId(popup, nullptr) == GetCurrentThreadId() &&
          GetAncestor(popup, GA_ROOTOWNER) == hwnd)
        PostMessageW(popup, WM_CLOSE, 0, 0);
      return TRUE;
    case WM_CLOSE:
      self->Click(IDCANCEL);
      return TRUE;
    case WM_COMMAND:
      if (HIWORD(wp) == BN_CLICKED) {
        self->Click(LOWORD(wp));
        return TRUE;
      }
      break;
    case WM_DRAWITEM:
      if (wp == Map) {
        self->DrawRanges(*reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
        return TRUE;
      }
      break;
    case WM_NCDESTROY:
      SetWindowLongPtrW(hwnd, DWLP_USER, 0);
      self->window_ = nullptr;
      break;
  }
  return FALSE;
}

void DownloadDialog::Initialize() {
  NONCLIENTMETRICSW metrics = {};
  metrics.cbSize = sizeof(metrics);
  if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0))
    font_ = CreateFontIndirectW(&metrics.lfMessageFont);
  HDC dc = GetDC(window_);
  dpi_ = GetDeviceCaps(dc, LOGPIXELSX);
  ReleaseDC(window_, dc);
  auto add = [&](int id, const wchar_t* cls, DWORD style, const wchar_t* text) {
    HWND child = CreateWindowExW(0, cls, text, WS_CHILD | style, 0, 0, 0, 0,
                                 window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 GetModuleHandleW(nullptr), nullptr);
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
  };
  add(Icon, L"STATIC", SS_ICON, L"");
  add(Warning, L"STATIC", SS_ICON, L"");
  add(Separator, L"STATIC", SS_ETCHEDHORZ, L"");
  for (int id : {Heading, Source, Size, Destination, Speed, Method})
    add(id, L"STATIC", SS_NOPREFIX | SS_CENTERIMAGE |
        (id == Destination || id == Source ? SS_PATHELLIPSIS : SS_ENDELLIPSIS), L"");
  add(Notice, L"STATIC", SS_NOPREFIX, L"来自 Internet 的文件可能会危害您的计算机。\r\n"
      L"请只打开来自可信来源的文件。");
  add(Bar, PROGRESS_CLASSW, PBS_SMOOTH, L"");
  SendDlgItemMessageW(window_, Bar, PBM_SETRANGE32, 0, 1000);
  add(Map, L"STATIC", SS_OWNERDRAW, L"");
  add(AutoClose, L"BUTTON", WS_TABSTOP | BS_AUTOCHECKBOX, L"下载完成后关闭此对话框(&C)");
  add(Details, L"BUTTON", WS_TABSTOP, L"详细信息(&D) >>");
  add(Primary, L"BUTTON", WS_TABSTOP, L"打开(&O)");
  add(Secondary, L"BUTTON", WS_TABSTOP | BS_DEFPUSHBUTTON, L"保存(&S)");
  add(IDCANCEL, L"BUTTON", WS_TABSTOP, L"取消");
  SetWindowTextW(window_, L"文件下载 - 安全警告");
  SetLabel(window_, Heading, CanOpen(name_) ? L"您想打开或保存此文件吗？" : L"您想保存此文件吗？");
  SetLabel(window_, Source, L"名称:    " + name_);
  SetLabel(window_, Size, L"类型:    " + (type_.empty() ? L"未知文件" : type_) +
            (transfer_.total > 0 ? L"，" + Amount(transfer_.total) : L""));
  SetLabel(window_, Destination, L"来源:    " + origin_);
  SendDlgItemMessageW(window_, Icon, STM_SETICON,
                      reinterpret_cast<WPARAM>(LoadIconW(nullptr, IDI_INFORMATION)), 0);
  SendDlgItemMessageW(window_, Warning, STM_SETICON,
                      reinterpret_cast<WPARAM>(LoadIconW(nullptr, IDI_WARNING)), 0);
  Layout();
}

void DownloadDialog::Layout() {
  auto place = [&](int id, int x, int y, int w, int h, bool show = true) {
    SetWindowPos(GetDlgItem(window_, id), nullptr, Px(x), Px(y), Px(w), Px(h),
                 SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
  };
  const bool done = transfer_.state == Transfer::Complete;
  const bool stopped = transfer_.state == Transfer::Blocked ||
       (transfer_.state == Transfer::Interrupted && !transfer_.resumable);
  const bool inProgress = !choosing_ && !done && !stopped;
  // Approximate the IE8 prompt and compact completion view in client units.
  // Leave the caption, border and non-client sizing entirely to Windows.
  const int extra = expanded_ && inProgress ? 52 : 0;
  const int width = choosing_ ? 368 : 381;
  const int height = choosing_ ? 172 : inProgress ? 217 + extra : 170;
  const int right = width - 12;
  const int y = choosing_ ? 88 : height - 34;
  place(Icon, 12, choosing_ ? 38 : 10, 32, 32);
  place(Heading, choosing_ ? 12 : 54, 6, choosing_ ? 344 : 315, 19);
  place(Source, 54, 27, right - 54, 18);
  place(Size, choosing_ ? 54 : 12, choosing_ ? 45 : 75, choosing_ ? 302 : 357, 18);
  place(Destination, choosing_ ? 54 : 12, choosing_ ? 63 : 94, choosing_ ? 302 : 357, 18);
  place(Speed, 12, 113, 357, 18, !choosing_);
  place(Separator, 12, 120, 344, 2, choosing_);
  place(Warning, 12, 130, 32, 32, choosing_);
  place(Notice, 54, 128, 302, 39, choosing_);
  place(Bar, 12, 53, 357, 16, !choosing_);
  place(AutoClose, 12, 144, 242, 22, inProgress);
  place(Details, 261, 143, 108, 24, inProgress);
  place(Method, 12, 175, 357, 20, extra != 0);
  place(Map, 12, 201, 357, 16, extra != 0);
  const int secondWidth = done ? 108 : 75;
  const int secondLeft = right - 82 - secondWidth;
  place(Primary, secondLeft - 82, y, 75, 23, (choosing_ && CanOpen(name_)) || (done && CanOpen(path_)));
  place(Secondary, secondLeft, y, secondWidth, 23, !stopped);
  place(IDCANCEL, right - 75, y, 75, 23);
  if (height_ != height) {
    RECT r{0, 0, Px(width), Px(height)};
    AdjustWindowRectEx(&r, static_cast<DWORD>(GetWindowLongPtrW(window_, GWL_STYLE)),
                       FALSE, static_cast<DWORD>(GetWindowLongPtrW(window_, GWL_EXSTYLE)));
    POINT point = {};
    GetCursorPos(&point);
    MONITORINFO monitor = {sizeof(monitor)};
    GetMonitorInfoW(height_ ? MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST) :
                              MonitorFromPoint(point, MONITOR_DEFAULTTOPRIMARY), &monitor);
    const RECT work = monitor.rcWork;
    const int w = r.right - r.left, h = r.bottom - r.top;
    RECT old = {};
    GetWindowRect(window_, &old);
    const int x = height_ ? old.left : (work.left + work.right - w) / 2;
    const int top = height_ ? old.top : (work.top + work.bottom - h) / 2;
    const int left = (std::max)(int(work.left), (std::min)(x, int(work.right - w)));
    const int upper = (std::max)(int(work.top), (std::min)(top, int(work.bottom - h)));
    SetWindowPos(window_, nullptr, left, upper, w, h,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    height_ = height;
  }
}

void DownloadDialog::Send(Command command, const std::wstring& path) {
  if (pending_ && (command != Cancel || *pending_ == Cancel || *pending_ == Dismiss))
    return;
  pending_ = command;
  EnableWindow(GetDlgItem(window_, Secondary), FALSE);
  EnableWindow(GetDlgItem(window_, Primary), FALSE);
  if (command == Cancel || command == Dismiss) {
    EnableWindow(GetDlgItem(window_, IDCANCEL), FALSE);
    if (command == Cancel)
      SetLabel(window_, Heading, L"正在取消下载…");
  }
  dispatch_(command, path);
}

void DownloadDialog::Click(int id) {
  if (busy_ || Stopping() || (pending_ && id != IDCANCEL))
    return;
  const bool done = transfer_.state == Transfer::Complete;
  const bool stopped = transfer_.state == Transfer::Blocked ||
      (transfer_.state == Transfer::Interrupted && !transfer_.resumable);
  if (id == IDCANCEL) {
    Send(choosing_ || done || stopped ? Dismiss : Cancel);
    return;
  }
  if (id == Details && !choosing_ && !done && !stopped) {
    expanded_ = !expanded_;
    SetLabel(window_, Details, expanded_ ? L"详细信息(&D) <<" : L"详细信息(&D) >>");
    Layout();
    return;
  }
  if ((id != Primary && id != Secondary) || stopped)
    return;
  if (choosing_) {
    busy_ = true;
    auto path = picker_(window_, name_);
    busy_ = false;
    if (path.empty() || !window_ || Stopping())
      return;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
      MessageBoxW(window_, L"文件已存在，请使用其他文件名。", L"另存为", MB_OK | MB_ICONINFORMATION);
      return;
    }
    open_after_ = id == Primary && CanOpen(name_) && CanOpen(path);
    path_ = path;
    name_ = path.substr(path.find_last_of(L"\\/") + 1);
    choosing_ = false;
    Update(transfer_);
    Send(Save, path_);
    SetFocus(GetDlgItem(window_, IDCANCEL));
    return;
  }
  if (done) {
    busy_ = true;
    const bool ok = id == Primary ? OpenDocument(window_, path_) : Reveal(path_);
    if (!ok)
      MessageBoxW(window_, L"无法打开下载的文件或文件夹。", L"下载完毕", MB_OK | MB_ICONWARNING);
    busy_ = false;
    if (ok)
      Send(Dismiss);
    return;
  }
  if (id == Secondary && transfer_.resumable)
    Send(transfer_.state == Transfer::Running ? Pause : Resume);
}

void DownloadDialog::Update(Transfer next) {
  if (!window_ || choosing_ || busy_)
    return;
  // In-flight pipe snapshots can predate a user command. Only release the
  // buttons after the worker has acknowledged the requested state.
  if (pending_ == Dismiss || transfer_.state == Transfer::Complete)
    return;
  if (next.state == Transfer::Running || next.state == Transfer::Paused) {
    if (pending_ == Cancel || (pending_ == Pause && next.state != Transfer::Paused) ||
        (pending_ == Resume && next.state != Transfer::Running))
      return;
  }
  // The file may already have been published when Cancel reaches the worker.
  // Show the true result, but never open or auto-dismiss after a late cancel.
  const bool cancelling = pending_ == Cancel;
  pending_.reset();
  transfer_ = std::move(next);
  const auto& t = transfer_;
  const bool done = t.state == Transfer::Complete;
  const bool running = t.state == Transfer::Running;
  const bool paused = t.state == Transfer::Paused;
  const bool failed = t.state == Transfer::Interrupted || t.state == Transfer::Blocked;
  const bool unknown = running && t.total <= 0;
  if (marquee_ != unknown) {
    auto bar = GetDlgItem(window_, Bar);
    const LONG_PTR style = GetWindowLongPtrW(bar, GWL_STYLE);
    SetWindowLongPtrW(bar, GWL_STYLE, unknown ? style | PBS_MARQUEE : style & ~PBS_MARQUEE);
    SendMessageW(bar, PBM_SETMARQUEE, unknown, 45);
    marquee_ = unknown;
  }
  if (!unknown) {
    SendDlgItemMessageW(window_, Bar, PBM_SETSTATE,
                        failed ? PBST_ERROR : paused ? PBST_PAUSED : PBST_NORMAL, 0);
    SendDlgItemMessageW(window_, Bar, PBM_SETPOS, done ? 1000 : Fraction(t.received, t.total, 1000), 0);
  }
  const std::wstring title = done ? L"下载完毕" : failed ? L"下载失败" : paused ? L"已暂停" :
      unknown ? L"正在下载" : L"已完成 " + std::to_wstring(Fraction(t.received, t.total, 100)) + L"%";
  SetWindowTextW(window_, (done ? title : title + L" - " + name_).c_str());
  SetLabel(window_, Heading, done ? L"下载完毕" : failed ? L"下载未完成" :
           paused ? L"已暂停下载" : L"正在下载文件");
  SetLabel(window_, Source, name_ + L"  来自 " + origin_);
  const auto amount = Amount(t.received) + (t.total > 0 ? L" / " + Amount(t.total) : L"");
  SetLabel(window_, Size, done ? L"已下载:    " + Amount(t.received) :
           L"剩余时间:    " + (running ? Duration(t.seconds) : title) + L"  (" + amount + L")");
  SetLabel(window_, Destination, L"下载到:    " + path_);
  SetLabel(window_, Speed, failed ? (t.state == Transfer::Blocked ?
           L"无法启动 AB Download Manager，请检查运行库。" : L"下载中断，请检查链接、可用空间和保存位置。") :
           L"传输速度:    " + Amount(t.speed) + L"/秒");
  SetLabel(window_, Method, L"AB Download Manager    " +
           (t.parallel ? std::to_wstring(t.ranges.size()) + L" 个分段" :
            t.ranges.empty() ? std::wstring(L"正在连接…") : std::wstring(L"单个分段")));
  SetLabel(window_, Secondary, done ? L"打开文件夹(&F)" : running ? L"暂停(&P)" : L"继续(&R)");
  SetLabel(window_, IDCANCEL, done || (failed && !t.resumable) ? L"关闭" : L"取消");
  EnableWindow(GetDlgItem(window_, IDCANCEL), TRUE);
  EnableWindow(GetDlgItem(window_, Primary), done && CanOpen(path_));
  EnableWindow(GetDlgItem(window_, Secondary), done || t.resumable);
  Layout();
  InvalidateRect(GetDlgItem(window_, Map), nullptr, FALSE);
  if (done && !cancelling && !Stopping()) {
    if (GetForegroundWindow() == window_)
      SetFocus(GetDlgItem(window_, IDCANCEL));
    if (open_after_ && MessageBoxW(window_, L"下载已完成。是否打开已保存的文件？",
                                   L"下载完毕", MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) == IDYES) {
      Click(Primary);
    } else if (IsDlgButtonChecked(window_, AutoClose) == BST_CHECKED) {
      Send(Dismiss);
    }
  }
}

void DownloadDialog::DrawRanges(const DRAWITEMSTRUCT& item) const {
  RECT box = item.rcItem;
  DrawEdge(item.hDC, &box, EDGE_SUNKEN, BF_RECT | BF_ADJUST);
  FillRect(item.hDC, &box, GetSysColorBrush(COLOR_WINDOW));
  if (transfer_.total <= 0)
    return;
  const int w = box.right - box.left;
  HBRUSH brush = CreateSolidBrush(RGB(28, 146, 54));
  for (const auto& r : transfer_.ranges) {
    if (r.bytes <= 0 || r.offset < 0 || r.offset >= transfer_.total)
      continue;
    RECT part = box;
    part.left += Fraction(r.offset, transfer_.total, w);
    const auto end = r.offset + (std::min)(r.bytes, transfer_.total - r.offset);
    part.right = box.left + Fraction(end, transfer_.total, w);
    FillRect(item.hDC, &part, brush);
  }
  DeleteObject(brush);
}
}  // namespace ce8
