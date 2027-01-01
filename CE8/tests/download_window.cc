// Exercise the actual modeless dialog, command queue, anonymous pipes and JVM.
// No input is sent to other applications. The real picker is only cancelled.
#include "download_session.h"

#include <cstdio>
#include <iostream>
#include <vector>

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {
using ce8::Transfer;

int CheckExit(ce8::DownloadSession& task, ce8::AbdmProcess::Reply expected) {
  using Reply = ce8::AbdmProcess::Reply;
  const auto start = GetTickCount64();
  auto result = task.Shutdown();
  const char* status = "NONE";
  switch (result.reply) {
    case Reply::Done: status = "DONE"; break;
    case Reply::Cancelled: status = "CANCELLED"; break;
    case Reply::Error: status = "ERROR"; break;
    case Reply::Disconnected: status = "DISCONNECTED"; break;
    case Reply::None: break;
  }
  std::printf("worker %s wait %lu exit %lu ms %llu\n", status, result.wait, result.code,
              GetTickCount64() - start);
  if (result.wait != WAIT_OBJECT_0)
    return result.wait == WAIT_TIMEOUT ? 16 : 17;
  if (result.reply != expected)
    return 18;
  return result.code == (expected == Reply::Error ? 1u : 0u) ? 0 : 19;
}

// Run with the production STA and pump. The first picker deliberately holds
// a nested loop while the second transfer runs all the way to completion.
int TwoWindows(const std::wstring& home, const ce8::DownloadRequest& request,
               const std::wstring& path) {
  std::atomic<bool> inside{false}, release{false};
  ce8::DownloadWindow first, second;
  auto wait = [](auto predicate, int timeout) {
    auto end = GetTickCount64() + timeout;
    while (!predicate()) {
      if (GetTickCount64() > end)
        return false;
      Sleep(20);
    }
    return true;
  };
  auto choose = [&](HWND, const std::wstring&) {
    inside = true;
    const auto limit = GetTickCount64() + 45000;
    while (!release && GetTickCount64() < limit) {
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
      Sleep(10);
    }
    return path + L".unexpected";
  };
  auto click = [](HWND win, const wchar_t* label) {
    HWND btn = FindWindowExW(win, nullptr, L"Button", label);
    return btn && PostMessageW(btn, BM_CLICK, 0, 0);
  };
  if (!first.Start(home, request, choose, false) ||
      !wait([&] { return first.window() != nullptr; }, 15000) ||
      !click(first.window(), L"保存(&S)") ||
      !wait([&] { return inside.load(); }, 5000)) {
    release = true;
    return 21;
  }
  bool ok = second.Start(home, request, [&](HWND, const std::wstring&) { return path; }, false) &&
      wait([&] { return second.window() != nullptr; }, 15000) &&
      GetWindowThreadProcessId(second.window(), nullptr) !=
          GetWindowThreadProcessId(first.window(), nullptr) &&
      click(second.window(), L"下载完成后关闭此对话框(&C)") &&
      click(second.window(), L"保存(&S)") &&
      wait([&] { return second.finished(); }, 35000) && !first.finished() &&
      GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
  first.Stop();
  release = true;
  return ok && wait([&] { return first.finished(); }, 4000) ? 0 : 22;
}

int RealPicker(const std::wstring& home, const ce8::DownloadRequest& request) {
  ce8::DownloadWindow session;
  if (!session.Start(home, request, {}, false))
    return 30;
  const auto limit = GetTickCount64() + 20000;
  while (!session.window() && !session.finished() && GetTickCount64() < limit)
    Sleep(20);
  HWND owner = session.window();
  if (!owner)
    return 31;
  HWND save = FindWindowExW(owner, nullptr, L"Button", L"保存(&S)");
  if (!save || !PostMessageW(save, BM_CLICK, 0, 0))
    return 32;
  const auto thread = GetWindowThreadProcessId(owner, nullptr);
  while (!session.finished() && GetTickCount64() < limit) {
    HWND popup = GetWindow(owner, GW_ENABLEDPOPUP);
    if (popup && popup != owner && IsWindowVisible(popup) && !IsWindowEnabled(owner) &&
        GetWindowThreadProcessId(popup, nullptr) == thread && GetAncestor(popup, GA_ROOTOWNER) == owner) {
      const auto start = GetTickCount64();
      session.Stop();
      while (!session.finished() && GetTickCount64() - start < 5000)
        Sleep(20);
      std::printf("picker visible 1 closed %d ms %llu\n", !IsWindow(popup), GetTickCount64() - start);
      return session.finished() && !IsWindow(popup) && !IsWindow(owner) ? 0 : 33;
    }
    Sleep(20);
  }
  return 34;
}

// Check actual HWND bounds, including Windows' own icon and font metrics.
bool Fits(HWND win, int width, int height) {
  RECT bounds{};
  HDC dc = GetDC(win);
  const int dpi = GetDeviceCaps(dc, LOGPIXELSX);
  ReleaseDC(win, dc);
  if (!GetClientRect(win, &bounds) || bounds.right != MulDiv(width, dpi, 96) ||
      bounds.bottom != MulDiv(height, dpi, 96) ||
      (GetWindowLongPtrW(win, GWL_STYLE) & WS_CAPTION) != WS_CAPTION)
    return false;
  std::vector<RECT> controls;
  for (auto child = GetWindow(win, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
    if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE))
      continue;
    RECT r{};
    GetWindowRect(child, &r);
    MapWindowPoints(nullptr, win, reinterpret_cast<POINT*>(&r), 2);
    if (IsRectEmpty(&r) || r.left < 0 || r.top < 0 || r.right > bounds.right ||
        r.bottom > bounds.bottom)
      return false;
    RECT overlap{};
    for (const auto& other : controls)
      if (IntersectRect(&overlap, &r, &other) && overlap.bottom - overlap.top > 1)
        return false;
    controls.push_back(r);
  }
  return controls.size() >= 8;
}

int LateCancel(const std::wstring& path) {
  ce8::DownloadDialog dialog;
  int saves = 0, cancels = 0, dismissals = 0;
  if (!dialog.Show(L"test.txt", L"text/plain", L"localhost", 100,
                   [&](auto cmd, const std::wstring&) {
                     saves += cmd == ce8::DownloadDialog::Save;
                     cancels += cmd == ce8::DownloadDialog::Cancel;
                     dismissals += cmd == ce8::DownloadDialog::Dismiss;
                   }, [&](HWND, const std::wstring&) { return path + L".txt"; }, false))
    return 23;
  auto click = [&](const wchar_t* label) {
    HWND btn = FindWindowExW(dialog.window(), nullptr, L"Button", label);
    if (!btn || !IsWindowEnabled(btn))
      return false;
    SendMessageW(btn, BM_CLICK, 0, 0);
    return true;
  };
  if (!Fits(dialog.window(), 368, 172) || !click(L"打开(&O)") || !Fits(dialog.window(), 381, 217))
    return 27;
  Transfer progress;
  progress.received = 70;
  progress.total = 100;
  progress.resumable = true;
  dialog.Update(progress);
  if (!click(L"详细信息(&D) >>") || !Fits(dialog.window(), 381, 269) ||
      !click(L"详细信息(&D) <<") || !Fits(dialog.window(), 381, 217))
    return 28;
  if (!click(L"下载完成后关闭此对话框(&C)") || !click(L"取消"))
    return 24;
  progress.received = progress.total = 100;
  progress.state = Transfer::Complete;
  dialog.Update(progress);
  dialog.Update(progress);
  if (!Fits(dialog.window(), 381, 170) || saves != 1 || cancels != 1 || dismissals || !click(L"关闭"))
    return 25;
  return dismissals == 1 ? 0 : 26;
}

int Run(const std::wstring& mode, std::wstring home, std::wstring path) {
  std::string url;
  if (!std::getline(std::cin, url) || url.rfind("http://127.0.0.1:", 0))
    return 2;
  if (mode == L"two")
    return TwoWindows(home, {url, L"测试.bin", L"二进制文件", L"127.0.0.1", 12583169, "\"v1\""}, path);
  if (mode == L"late")
    return LateCancel(path);
  if (mode == L"picker")
    return RealPicker(home, {url, L"CE8-test.bin", L"二进制文件", L"127.0.0.1", 12583169, "\"v1\""});
  ce8::DownloadSession task;
  int picks = 0;
  if (mode == L"missing")
    home += L"\\absent";
  if (!task.Show(home, {url, L"测试.bin", L"二进制文件", L"127.0.0.1", 12583169, "\"v1\""},
                 [&](HWND, const std::wstring&) {
                   ++picks;
                   return path;
                 }, false))
    return 3;
  HWND win = task.window();
  auto click = [win](const wchar_t* name) {
    HWND button = FindWindowExW(win, nullptr, L"Button", name);
    if (!button || !IsWindowEnabled(button))
      return false;
    SendMessageW(button, BM_CLICK, 0, 0);
    return true;
  };
  auto close = [win]() { SendMessageW(win, WM_CLOSE, 0, 0); };
  if (mode == L"dismiss") {
    close();
    return !task.Tick() && !picks ? 0 : 4;
  }
  if (!click(L"保存(&S)") || picks != 1 || click(L"保存(&S)"))
    return 5;
  if (mode == L"immediate") {
    close();
    close();
    return task.Tick() ? 6 : 0;
  }
  if (mode == L"auto" && !click(L"下载完成后关闭此对话框(&C)"))
    return 7;
  bool paused = false, resumed = false, cancelled = false, complete = false;
  const ULONGLONG limit = GetTickCount64() + 90000;
  while (GetTickCount64() < limit) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
      if (!IsDialogMessageW(win, &msg)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    if (!task.Tick()) {
      if ((!complete && !cancelled) || picks != 1)
        return 8;
      return CheckExit(task, cancelled ? ce8::AbdmProcess::Reply::Cancelled :
                                        ce8::AbdmProcess::Reply::Done);
    }
    const auto& t = task.progress();
    if (t.state == Transfer::Blocked || t.state == Transfer::Interrupted) {
      close();
      if (task.Tick())
        return 9;
      if (t.state == Transfer::Blocked)
        return mode == L"missing" ? 0 : 9;
      int result = CheckExit(task, ce8::AbdmProcess::Reply::Error);
      return mode == L"error" ? result : 9;
    }
    if (t.state == Transfer::Complete) {
      if (mode == L"pause" && !resumed)
        return 10;
      if (mode != L"plain" && mode != L"pause" && mode != L"auto")
        return 11;
      if (mode != L"auto" && !click(L"关闭"))
        return 12;
      complete = true;
    } else if (t.state == Transfer::Paused && !resumed) {
      Sleep(300);
      if (!paused || !click(L"继续(&R)") || click(L"继续(&R)"))
        return 13;
      resumed = true;
    } else if (t.received && t.resumable && !paused && !cancelled) {
      if (mode == L"shutdown")
        return CheckExit(task, ce8::AbdmProcess::Reply::Cancelled);
      if (mode == L"cancel") {
        close();
        close();
        cancelled = true;
      }
      if (mode == L"pause") {
        if (!t.parallel || !click(L"详细信息(&D) >>") || !click(L"暂停(&P)") ||
            click(L"暂停(&P)"))
          return 14;
        paused = true;
      }
    }
    Sleep(25);
  }
  return 15;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  SetErrorMode(0x8003);
  SetProcessDPIAware();
  if (argc != 4)
    return 1;
  return Run(argv[1], argv[2], argv[3]);
}
