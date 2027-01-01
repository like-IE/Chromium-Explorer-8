#pragma once
#include "shell.h"
#include <algorithm>
#include <windowsx.h>

namespace chrome {
const UINT kEvents = WM_APP + 8;
const UINT_PTR kHover = 0x5001, kSpinner = 0x5002;
const int levels[] = { 50, 75, 100, 125, 150, 200, 250, 300, 400 };
const int levelCount = sizeof(levels) / sizeof(levels[0]);
inline RECT Box(int x, int y, int w, int h) { RECT r = {x,y,x+w,y+h}; return r; }
inline int Width(const RECT& r) { return r.right-r.left; }
inline int Height(const RECT& r) { return r.bottom-r.top; }
inline POINT Mouse(LPARAM l) { POINT p = {GET_X_LPARAM(l),GET_Y_LPARAM(l)}; return p; }
inline std::wstring TextOf(HWND hwnd) {
  std::vector<wchar_t> text(GetWindowTextLengthW(hwnd)+1);
  GetWindowTextW(hwnd,text.data(),(int)text.size());
  return text.data();
}
inline bool IsWeb(const std::wstring& s) {
  return s.compare(0,8,L"https://")==0 || s.compare(0,7,L"http://")==0;
}
inline bool IsEdit(int id) { return id==Address || id==Search || id==FindBox; }
inline std::wstring Percent(int n) { return std::to_wstring(n)+L"%"; }

// Paint just the invalid region. Coordinates remain local to the window.
class Buffer {
 public:
  Buffer(HDC target, RECT r) : target_(target), r_(r) {
    dc = CreateCompatibleDC(target);
    bitmap_ = CreateCompatibleBitmap(target,Width(r),Height(r));
    old_ = SelectObject(dc,bitmap_);
    SetWindowOrgEx(dc,r.left,r.top,nullptr);
    SetBkMode(dc,TRANSPARENT);
  }
  ~Buffer() {
    BitBlt(target_,r_.left,r_.top,Width(r_),Height(r_),dc,r_.left,r_.top,SRCCOPY);
    SelectObject(dc,old_);
    DeleteObject(bitmap_);
    DeleteDC(dc);
  }
  HDC dc;
 private:
  HDC target_;
  RECT r_;
  HBITMAP bitmap_;
  HGDIOBJ old_;
};
HICON StartArt();
void StopArt();
}
