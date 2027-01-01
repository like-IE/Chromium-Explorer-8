#define CE8_SETUP_TEST
#include "../setup/wizard.cc"
#include <cstdio>

namespace {
using namespace setup;

bool Snapshot(Wizard& w, const fs::path& path) {
  const int width = w.Px(kWidth), height = w.Px(kHeight);
  HDC dc = CreateCompatibleDC(nullptr);
  Gdiplus::Bitmap bitmap(width, height, PixelFormat32bppRGB);
  HBITMAP surface = nullptr;
  bitmap.GetHBITMAP(Gdiplus::Color(255, 255, 255), &surface);
  auto previous = SelectObject(dc, surface);
  // A dialog's WM_PRINT offsets children by the caption even for a
  // client-only image. Render each visible child at its actual client origin.
  SendMessageW(w.window, WM_PRINTCLIENT, WPARAM(dc), PRF_CLIENT);
  for (int i = DefaultFolder; i <= Cancel; ++i) {
    HWND child = w.Item(i);
    if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE))
      continue;
    RECT r{};
    GetWindowRect(child, &r);
    MapWindowPoints(nullptr, w.window, reinterpret_cast<POINT*>(&r), 2);
    int saved = SaveDC(dc);
    IntersectClipRect(dc, r.left, r.top, r.right, r.bottom);
    SetViewportOrgEx(dc, r.left, r.top, nullptr);
    SendMessageW(child, WM_PRINT, WPARAM(dc), PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND);
    RestoreDC(dc, saved);
  }
  SelectObject(dc, previous);
  DeleteDC(dc);
  CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
  Gdiplus::Bitmap actual(surface, nullptr);
  const bool ok = actual.Save(path.c_str(), &png) == Gdiplus::Ok;
  DeleteObject(surface);
  return ok;
}

int TestWizard(const fs::path& dir) {
  Wizard w;
  if (!w.Create(dir / L"CE8SetupPreview.exe", true))
    return 20;
  auto click = [&](int id) {
    SendMessageW(w.Item(id), BM_CLICK, 0, 0);
  };
  RECT client{};
  GetClientRect(w.window, &client);
  if (client.right != w.Px(kWidth) || client.bottom != w.Px(kHeight) ||
      (GetWindowLongPtrW(w.window, GWL_STYLE) & WS_CAPTION) != WS_CAPTION ||
      GetWindowTextLengthW(w.Item(Terms)) < 800)
    return 21;
  click(Next);
  click(Back);
  if (w.page != Welcome)
    return 22;
  for (int p = 0; p < 5; ++p) {
    if (w.page != p || !Snapshot(w, dir / (std::to_wstring(p) + L".png")))
      return 23 + p;
    for (int i = DefaultFolder; i <= Cancel; ++i) {
      HWND item = w.Item(i);
      if (!item || !(GetWindowLongPtrW(item, GWL_STYLE) & WS_VISIBLE))
        continue;
      RECT r{};
      GetWindowRect(item, &r);
      MapWindowPoints(nullptr, w.window, reinterpret_cast<POINT*>(&r), 2);
      if (r.left < 0 || r.top < 0 || r.right > client.right || r.bottom > client.bottom)
        return 28;
    }
    if (p == Options) {
      click(Verify);
      click(Back);
      click(Next);
      if (IsDlgButtonChecked(w.window, Verify) == BST_CHECKED)
        return 29;
    }
    click(Next);
  }
  if (w.page != Welcome || fs::exists(w.target))
    return 30;
  click(Cancel);
  return w.window ? 31 : 0;
}

int InstallWizard(const fs::path& package, const fs::path& to) {
  Wizard w;
  if (!w.Create(package, false))
    return 32;
  w.Command(Next);
  w.target = to;
  w.Command(Next);
  w.Command(Next);
  // A full offline package can need several minutes on a slow disk with readback.
  auto end = GetTickCount64() + (kRegression ? 180000 : 300000);
  while (w.page == Installing && GetTickCount64() < end) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    Sleep(10);
  }
  if (w.page != Finished || w.percent != 100 || !fs::is_regular_file(to / L"cexplore.exe"))
    return 33;
  if constexpr (kRegression) {
    if (GetWindowLongPtrW(w.Item(Next), GWL_STYLE) & WS_VISIBLE)
      return 35;
  }
  w.Command(Cancel);
  return w.window ? 34 : 0;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  using namespace setup;
  SetErrorMode(0x8003);
  SetProcessDPIAware();
  Services services;
  if (argc == 2)
    return TestWizard(argv[1]);
  if (argc != 4)
    return 99;
  const std::wstring mode = argv[1];
  if (mode == L"wizard")
    return InstallWizard(argv[2], argv[3]);
  std::atomic<bool> cancel{false};
  int previous = 0;
  Result result = Install(argv[2], argv[3], mode != L"fast", cancel, [&](int stage, int n) {
    if (n < previous || n > 100)
      std::abort();
    if (stage == 2 && mode == L"cancel")
      cancel = true;
    previous = n;
  });
  return int(result);
}
