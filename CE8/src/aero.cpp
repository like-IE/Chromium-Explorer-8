#include "chrome.h"
#include <objidl.h>
#include <uxtheme.h>
#include <cmath>
#define min(a,b) (((a)<(b))?(a):(b))
#define max(a,b) (((a)>(b))?(a):(b))
#include <gdiplus.h>
#undef min
#undef max
#pragma comment(lib,"gdiplus.lib")
#pragma comment(lib,"msimg32.lib")

using namespace chrome;
namespace {
ULONG_PTR token;
struct IconData {
  HBITMAP image = nullptr;
  int size = 0;
};
std::map<std::wstring,IconData> icons;

// Decode each authored PNG once. Keep premultiplied BGRA pixels in a memory
// DIB. GDI+ never draws on a screen DC or fills the transparent corners.
IconData Load(const std::wstring& name) {
  std::wstring path = ModuleDir()+L"\\icons\\"+name+L".png";
  Gdiplus::Bitmap png(path.c_str());
  int n = (int)png.GetWidth();
  IconData out;
  if (n<=0 || n>256 || png.GetHeight()!=(UINT)n) return out;
  Gdiplus::Rect rc(0,0,n,n);
  Gdiplus::BitmapData data;
  if (png.LockBits(&rc,Gdiplus::ImageLockModeRead,PixelFormat32bppPARGB,&data)!=Gdiplus::Ok) return out;
  BITMAPINFO bi = {};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = n;
  bi.bmiHeader.biHeight = -n;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* pixels = nullptr;
  out.image = CreateDIBSection(nullptr,&bi,DIB_RGB_COLORS,&pixels,nullptr,0);
  if (pixels) {
    out.size = n;
    for (int i=0; i<n; i++) memcpy((BYTE*)pixels+i*n*4,(BYTE*)data.Scan0+i*data.Stride,n*4);
  }
  png.UnlockBits(&data);
  return out;
}

void Icon(HDC dc, const wchar_t* file, int x, int y, int size=16, int opacity=255) {
  if (!file || opacity<=0) return;
  auto it = icons.find(file);
  if (it==icons.end()) it = icons.emplace(file,Load(file)).first;
  const auto& pic = it->second;
  if (!pic.image) return;
  HDC src = CreateCompatibleDC(dc);
  HGDIOBJ old = SelectObject(src,pic.image);
  BLENDFUNCTION blend = {AC_SRC_OVER,0,(BYTE)opacity,AC_SRC_ALPHA};
  AlphaBlend(dc,x,y,size,size,src,0,0,pic.size,pic.size,blend);
  SelectObject(src,old);
  DeleteDC(src);
}

COLORREF Mix(COLORREF a, COLORREF b, int pct) {
  pct = std::max(0,std::min(100,pct));
  return RGB((GetRValue(a)*(100-pct)+GetRValue(b)*pct)/100,
             (GetGValue(a)*(100-pct)+GetGValue(b)*pct)/100,
             (GetBValue(a)*(100-pct)+GetBValue(b)*pct)/100);
}
const COLORREF white = RGB(255,255,255), ink = RGB(16,22,29), ice = RGB(227,238,251);
const COLORREF blue = RGB(0,51,153), line = RGB(158,180,202), gray = RGB(87,101,116);
void Fill(HDC dc, RECT rect, COLORREF c) {
  SetDCBrushColor(dc,c);
  FillRect(dc,&rect,(HBRUSH)GetStockObject(DC_BRUSH));
}
void Frame(HDC dc, RECT rect, COLORREF c) {
  SetDCBrushColor(dc,c);
  FrameRect(dc,&rect,(HBRUSH)GetStockObject(DC_BRUSH));
}
void Rule(HDC dc, int x, int y, int w, COLORREF c) { Fill(dc,Box(x,y,w,1),c); }
void Split(HDC dc, int x, int y, int h) {
  Fill(dc,Box(x,y,1,h),RGB(174,192,211)); Fill(dc,Box(x+1,y,1,h),white);
}
void Fade(HDC dc, RECT r, COLORREF a, COLORREF b, bool horizontal=false) {
  if (IsRectEmpty(&r)) return;
  TRIVERTEX v[2] = {
    {r.left,r.top,(COLOR16)(GetRValue(a)*257),(COLOR16)(GetGValue(a)*257),(COLOR16)(GetBValue(a)*257),0},
    {r.right,r.bottom,(COLOR16)(GetRValue(b)*257),(COLOR16)(GetGValue(b)*257),(COLOR16)(GetBValue(b)*257),0}
  };
  GRADIENT_RECT g = {0,1};
  GradientFill(dc,v,2,&g,1,horizontal?GRADIENT_FILL_RECT_H:GRADIENT_FILL_RECT_V);
}
void Text(HDC dc, RECT r, const std::wstring& s, COLORREF c=ink, UINT align=DT_LEFT) {
  if (IsRectEmpty(&r)) return;
  SetTextColor(dc,c);
  DrawTextW(dc,s.c_str(),(int)s.size(),&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS|align);
}
int Measure(HDC dc, const std::wstring& s) {
  SIZE size = {};
  GetTextExtentPoint32W(dc,s.c_str(),(int)s.size(),&size);
  return size.cx;
}
void Down(HDC dc, int x, int y, COLORREF c=ink) {
  for (int i=0; i<4; ++i) Rule(dc,x-3+i,y-1+i,7-2*i,c);
}
void Cross(HDC dc, int x, int y, COLORREF c, int size=4) {
  for (int i=-size; i<=size; ++i) {
    Rule(dc,x+i-1,y+i,3,c);
    Rule(dc,x-i-1,y+i,3,c);
  }
}
void GlassButton(HDC dc, RECT r, int hot, bool pressed=false) {
  if (!hot && !pressed) return;
  int half = Height(r)/2;
  COLORREF base = pressed ? RGB(123,188,235):Mix(ice,RGB(188,226,251),hot);
  Fade(dc,Box(r.left,r.top,Width(r),half),pressed?base:white,Mix(base,white,35));
  Fade(dc,Box(r.left,r.top+half,Width(r),Height(r)-half),base,Mix(base,white,38));
  Frame(dc,r,pressed?RGB(55,119,175):Mix(ice,RGB(92,153,200),hot));
  InflateRect(&r,-1,-1);
  Frame(dc,r,pressed?RGB(155,200,232):white);
}

HFONT Font(int size, int weight) {
  return CreateFontW(-size,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
      CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_SWISS,L"Microsoft YaHei UI");
}
}

HICON chrome::StartArt() {
  Gdiplus::GdiplusStartupInput input;
  if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) return nullptr;
  Gdiplus::Bitmap pic((ModuleDir()+L"\\icons\\ce.png").c_str());
  HICON result = nullptr;
  pic.GetHICON(&result);
  return result;
}
void chrome::StopArt() {
  for (auto& kv : icons) if (kv.second.image) DeleteObject(kv.second.image);
  icons.clear();
  if (token) Gdiplus::GdiplusShutdown(token);
}

void Shell::InitControls() {
  font_ = Font(12,FW_NORMAL); bold_ = Font(12,FW_BOLD);
  large_ = Font(22,FW_NORMAL); heading_ = Font(15,FW_NORMAL);
  tips_ = CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
                           CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,window_,nullptr,instance_,nullptr);
  SendMessageW(tips_,TTM_SETMAXTIPWIDTH,0,420);
  auto add = [&](int id, const wchar_t* tip) {
    Control& c = controls_[id];
    bool edit = IsEdit(id);
    c.hwnd = CreateWindowExW(0,edit?L"EDIT":L"STATIC",edit?L"":tip,
        WS_CHILD|WS_CLIPSIBLINGS|(edit?ES_AUTOHSCROLL|WS_TABSTOP:SS_NOTIFY),
        0,0,1,1,window_,(HMENU)(INT_PTR)id,instance_,nullptr);
    if (!edit) SetWindowTheme(c.hwnd,L"",L"");
    SendMessageW(c.hwnd,WM_SETFONT,(WPARAM)font_,FALSE);
    SetWindowSubclass(c.hwnd,ChildProc,id,(DWORD_PTR)this);
    if (!edit && id!=Panel && id!=Content && id!=Status && id!=FindLabel) {
      c.tip = tip;
      TOOLINFOW t = {sizeof(t)};
      t.uFlags = TTF_IDISHWND|TTF_SUBCLASS;
      t.hwnd = window_;
      t.uId = (UINT_PTR)c.hwnd;
      t.lpszText = const_cast<wchar_t*>(c.tip.c_str());
      SendMessageW(tips_,TTM_ADDTOOLW,0,(LPARAM)&t);
    }
  };
  add(Logo,L"Chromium Explorer 8"); add(Minimize,L"最小化");
  add(MaxRestore,L"最大化 / 还原"); add(ExitShell,L"关闭");
  add(Back,L"后退 (Alt+←)"); add(Forward,L"前进 (Alt+→)"); add(HistoryList,L"最近访问的页面");
  add(SiteIcon,L"页面属性"); add(Address,L""); add(AddressList,L"显示地址栏历史记录 (F4)");
  add(Refresh,L"刷新 (F5)"); add(Stop,L"停止 (Esc)");
  add(Search,L""); add(SearchNow,L"搜索"); add(Providers,L"选择搜索提供程序");
  add(MenuFile,L"文件(F)"); add(MenuEdit,L"编辑(E)"); add(MenuView,L"查看(V)");
  add(MenuFav,L"收藏夹(A)"); add(MenuTools,L"工具(T)"); add(MenuAssistance,L"帮助(H)");
  add(Favorites,L"收藏夹中心 (Alt+C)"); add(AddBar,L"添加到收藏夹栏");
  add(Suggested,L"建议网站"); add(Slices,L"网页快讯库");
  add(QuickTabs,L"快速导航选项卡 (Ctrl+Q)"); add(TabList,L"选项卡列表");
  add(Tabs,L"选项卡"); add(NewTab,L"新建选项卡 (Ctrl+T)");
  add(Home,L"主页 (Alt+Home)"); add(HomeList,L"主页选项"); add(Feed,L"源");
  add(Mail,L"通过电子邮件发送链接"); add(Print,L"打印 (Ctrl+P)"); add(PrintList,L"打印选项");
  add(Page,L"页面(P)"); add(Safety,L"安全(S)"); add(Tools,L"工具(O)"); add(Help,L"帮助 (F1)");
  add(Overflow,L"更多命令"); add(Status,L"完成"); add(Zone,L"页面属性"); add(Zoom,L"更改缩放级别");
  for (int i=0; i<24; ++i) add(OpenFavFirst+i,L"收藏的网站");
  add(Panel,L"收藏夹中心"); add(Content,L"新建选项卡");
  add(FindLabel,L"查找"); add(FindBox,L""); add(FindPrev,L"上一个"); add(FindNext,L"下一个");
  add(DismissFind,L"关闭查找栏");
  page_ = CreateWindowW(L"STATIC",L"",WS_CHILD|WS_CLIPSIBLINGS|WS_CLIPCHILDREN,0,0,1,1,
                        window_,nullptr,instance_,nullptr);
}

void Shell::SetTip(int id, const std::wstring& value) {
  Control& c = controls_[id];
  if (value==c.tip) return;
  c.tip = value;
  TOOLINFOW t = {sizeof(t)};
  t.hwnd = window_;
  t.uId = (UINT_PTR)c.hwnd;
  t.uFlags = TTF_IDISHWND|TTF_SUBCLASS;
  t.lpszText = const_cast<wchar_t*>(c.tip.c_str());
  SendMessageW(tips_,TTM_UPDATETIPTEXTW,0,(LPARAM)&t);
}

void Shell::Place(int id, int x, int y, int w, int h) {
  auto& c = controls_.at(id);
  c.rc = Box(x,y,w,h);
  c.visible = w>0 && h>0;
}

void Shell::Layout() {
  RECT rc;
  GetClientRect(window_,&rc);
  int w = m_.w = Width(rc), h = m_.h = Height(rc);
  if (!w || !h) return;
  for (auto& kv : controls_) kv.second.visible = false;
  int e = m_.edge = nativeFrame_||IsZoomed(window_)||fullscreen_?0:7;
  const int right = w-e;
  m_.cap = nativeFrame_||fullscreen_?0:(e?27:24);
  m_.nav = fullscreen_?0:m_.cap+35;
  m_.menu = m_.nav+1;
  m_.fav = m_.menu+((menuBar_||tempMenu_)&&!fullscreen_?22:0);
  m_.tabs = m_.fav+(favBar_&&!fullscreen_?28:0);
  m_.page = fullscreen_?0:m_.tabs+31;
  m_.bottom = h-e-((statusBar_&&!fullscreen_)?22:0);
  if (!fullscreen_) {
    if (!nativeFrame_) {
      Place(Logo,e+1,e?6:4,18,18);
      Place(Minimize,right-103,0,28,20);
      Place(MaxRestore,right-75,0,28,20);
      Place(ExitShell,right-47,0,47,20);
    }
    int y = m_.cap+3;
    Place(Back,e+1,y,28,28); Place(Forward,e+30,y,28,28);
    Place(HistoryList,e+59,y+1,17,26);
    int sw = std::max(132,std::min(272,(w-e*2)/4));
    int sx = right-sw-2, ax = e+78, end = sx-6;
    y += 2;
    m_.address = Box(ax,y,end-ax,24); m_.search = Box(sx,y,sw,24);
    Place(SiteIcon,ax+2,y+2,20,20);
    Place(Address,ax+23,y+4,end-ax-23-65,16);
    Place(AddressList,end-64,y+1,17,22);
    Place(Refresh,end-47,y+1,23,22); Place(Stop,end-24,y+1,23,22);
    Place(Search,sx+5,y+4,sw-42,16);
    Place(SearchNow,right-38,y+1,21,22); Place(Providers,right-17,y+1,14,22);
    if (menuBar_ || tempMenu_) {
      int x = e+2;
      for (int id=MenuFile; id<=MenuAssistance; id++) {
        int width = id==MenuFav?70:56;
        Place(id,x,m_.menu+1,width,21);
        x += width;
      }
    }
    if (favBar_) {
      y = m_.fav+2;
      Place(Favorites,e+2,y,70,24); Place(AddBar,e+78,y,25,24);
      Place(Suggested,e+109,y,80,24); Place(Slices,e+191,y,92,24);
      int x = e+285;
      for (int i=0; i<(int)favorites_.size() && x+72<right; ++i) {
        int id = OpenFavFirst+i;
        if (!controls_.count(id)) break;
        SetTip(id,favorites_[i].title+L"\n"+favorites_[i].url);
        int width = std::min(144,30+(int)favorites_[i].title.size()*10);
        width = std::min(width,right-x-2);
        Place(id,x,y,width,24);
        x += width+2;
      }
    }
    // Tabs and commands live in one band. Collapse commands into a chevron
    // before reducing the tab viewport below a usable width.
    int x = right-3;
    y = m_.tabs+3;
    bool compact = w<820;
    if (commandBar_) {
      if (compact) {
        Place(Overflow,x-23,y,23,24); x-=23;
        if (w>=630) { Place(Tools,x-65,y,65,24); x-=65; }
        Place(Home,x-26,y,26,24); x-=30;
      } else {
        const int ids[] = { Help,Tools,Safety,Page,PrintList,Print,Mail,Feed,HomeList,Home };
        const int widths[] = {36,65,65,65,13,23,25,26,13,23};
        for (int i=0; i<10; i++) {
          x -= widths[i];
          Place(ids[i],x,y,widths[i],24);
          if (i==3 || i==7) x-=6;
        }
        x-=6;
      }
    }
    m_.commands = x;
    int left = e+3;
    if (tabs_.size()>1) {
      Place(QuickTabs,left,y+1,22,22); Place(TabList,left+22,y+1,13,22);
      left += 39;
    }
    m_.tabStart = left;
    int room = std::max(88,x-left-34);
    int n = (int)tabs_.size();
    m_.visibleTabs = std::min(n,std::max(1,room/88));
    m_.tabWidth = std::min(222,room/std::max(1,m_.visibleTabs));
    first_ = std::max(0,std::min(first_,n-m_.visibleTabs));
    if (active_>=0 && active_<first_) first_ = active_;
    if (active_>=first_+m_.visibleTabs) first_ = active_-m_.visibleTabs+1;
    int used = m_.visibleTabs*m_.tabWidth;
    Place(Tabs,left,m_.tabs,used,31);
    Place(NewTab,left+used,m_.tabs+6,30,23);
    if (statusBar_) {
      Place(Status,e+2,m_.bottom+1,right-e-310,20);
      Place(Zone,right-271,m_.bottom+1,154,20);
      Place(Zoom,right-102,m_.bottom+1,84,20);
    }
  }
  if (finding_) {
    int y = m_.page+3;
    Place(DismissFind,e+3,y,19,21); Place(FindLabel,e+25,y,39,21);
    Place(FindBox,e+68,y+3,174,16);
    Place(FindPrev,e+251,y,56,21); Place(FindNext,e+307,y,56,21);
    m_.page += 28;
  }
  int left = e;
  if (panel_ && !fullscreen_) {
    int pw = std::min(256,w/3);
    Place(Panel,e,m_.page,pw,m_.bottom-m_.page);
    left += pw;
  }
  Place(Content,left,m_.page,right-left,m_.bottom-m_.page);
  for (auto& kv : controls_) {
    auto& c = kv.second;
    if (!c.visible) { ShowWindow(c.hwnd,SW_HIDE); continue; }
    UINT flags = SWP_NOZORDER|SWP_NOACTIVATE|(kv.first==Content?0:SWP_SHOWWINDOW);
    SetWindowPos(c.hwnd,nullptr,c.rc.left,c.rc.top,Width(c.rc),Height(c.rc),flags);
    InvalidateRect(c.hwnd,nullptr,FALSE);
  }
  SetWindowPos(page_,nullptr,left,m_.page,right-left,m_.bottom-m_.page,SWP_NOZORDER|SWP_NOACTIVATE);
  ResizeBrowser();
  InvalidateRect(window_,nullptr,FALSE);
}


void Shell::Redraw(int id) {
  auto c = controls_.find(id);
  if (c!=controls_.end() && c->second.visible) InvalidateRect(c->second.hwnd,nullptr,FALSE);
}

bool Shell::Available(int id) const {
  const Tab* t = active_>=0 && active_<(int)tabs_.size()?&tabs_[active_]:nullptr;
  switch (id) {
    case Back: return t && t->back;
    case Forward: return t && t->forward;
    case AddBar: case AddFavorite: case HomeSet: case Mail: return t && IsWeb(t->url);
    case Print: case Source: return t && t->live && !t->start && t->error.empty();
    case Feed: return false;
    case Reopen: return !closed_.empty();
    default: return true;
  }
}

void Shell::Animation() {
  bool still = false;
  for (auto& kv : controls_) {
    int id = kv.first, target = id==over_ && Available(id) ? 100 : 0;
    auto& c = kv.second;
    if (id==Panel || id==Content || id==Tabs || id==Status || c.glow==target) continue;
    c.glow += std::max(-16,std::min(16,target-c.glow));
    still = still || c.glow!=target;
    Redraw(id);
  }
  if (!still) KillTimer(window_,kHover);
}
void Shell::StatusText(const std::wstring& text) {
  if (statusText_==text) return;
  statusText_ = text;
  SetWindowTextW(Item(Status),text.c_str());
  Redraw(Status);
}
void Shell::UpdateStatus() {
  Tab* t = Current();
  if (!t) return;
  if (over_==Panel || over_==Content) {
    for (auto& link : links_[over_]) if (link.id==part_ && !link.hint.empty()) {
      StatusText(link.hint); return;
    }
  }
  if (over_>=OpenFavFirst && over_<OpenFavFirst+(int)favorites_.size()) {
    StatusText(favorites_[over_-OpenFavFirst].url); return;
  }
  if (!t->status.empty() && !t->start && !quick_) StatusText(t->status);
  else if (!t->error.empty()) StatusText(L"无法显示此网页");
  else if (!t->live && !t->start) StatusText(L"正在启动浏览器内核...");
  else if (t->loading) StatusText(L"正在等待 "+t->url);
  else StatusText(L"完成");
}

void Shell::DrawBackground(HDC dc, int y, int height) {
  // y is the origin of a child relative to the glass/frame.
  RECT rc = Box(0,0,m_.w,m_.h);
  OffsetRect(&rc,0,-y);
  if (y<m_.nav && glass_) {
    // Zero-alpha black exposes the real DWM backdrop in the extended frame.
    PatBlt(dc,0,-y,m_.w,m_.nav,BLACKNESS);
  } else if (y<m_.nav && nativeFrame_) {
    Fill(dc,Box(0,-y,m_.w,m_.nav),GetSysColor(COLOR_3DFACE));
  } else if (y<m_.nav) {
    COLORREF a = activeWindow_?RGB(194,220,243):RGB(225,232,240);
    COLORREF b = activeWindow_?RGB(155,192,225):RGB(199,212,226);
    Fade(dc,Box(0,-y,m_.w,m_.nav),a,b);
    // Soft diagonal highlights in the Aero frame.
    for (int row=std::max(0,y); row<std::min(m_.nav,y+height); ++row) {
      COLORREF base = Mix(a,b,row*100/m_.nav);
      for (int shift : {m_.w/5,m_.w*2/3}) {
        int x = shift-row*2/3;
        Fade(dc,Box(x,row-y,66,1),Mix(base,white,27),base,true);
        Fade(dc,Box(x+74,row-y,21,1),Mix(base,white,14),base,true);
      }
      Fade(dc,Box(0,row-y,170,1),Mix(base,white,22),base,true);
    }
  }
  if (y+height>m_.nav) {
    Rule(dc,0,m_.nav-y,m_.w,RGB(125,150,176));
    Fill(dc,Box(0,m_.menu-y,m_.w,m_.tabs+31-m_.menu),ice);
    Fade(dc,Box(0,m_.menu-y,m_.w,12),RGB(250,253,255),RGB(234,243,253));
    Rule(dc,0,m_.menu+12-y,m_.w,RGB(218,232,249));
    Rule(dc,0,m_.tabs+28-y,m_.w,RGB(147,165,187));
    Rule(dc,0,m_.tabs+29-y,m_.w,white);
    Rule(dc,0,m_.tabs+30-y,m_.w,RGB(218,224,231));
  }
  if (finding_) {
    Fade(dc,Box(0,m_.page-28-y,m_.w,28),RGB(246,250,255),ice);
    Rule(dc,0,m_.page-1-y,m_.w,line);
  }
  if (statusBar_ && !fullscreen_) {
    Fill(dc,Box(0,m_.bottom-y,m_.w,22),RGB(240,240,240));
    Fade(dc,Box(0,m_.bottom+1-y,m_.w,9),white,RGB(244,245,246));
    Rule(dc,0,m_.bottom-y,m_.w,RGB(159,168,178));
    Rule(dc,0,m_.bottom+10-y,m_.w,RGB(231,232,233));
  }
}

void Shell::PaintFrame(HDC dc) {
  SelectObject(dc,font_);
  Fill(dc,Box(0,0,m_.w,m_.h),white);
  int e = m_.edge, w = m_.w, h = m_.h;
  DrawBackground(dc,0,h);
  if (e) {
    COLORREF frame = activeWindow_?RGB(156,190,223):RGB(204,216,228);
    Fill(dc,Box(0,m_.nav,e,h-m_.nav),frame);
    Fill(dc,Box(w-e,m_.nav,e,h-m_.nav),frame);
    Fill(dc,Box(0,h-e,w,e),frame);
    Frame(dc,Box(0,0,w,h),RGB(74,99,126));
    Frame(dc,Box(1,1,w-2,h-2),RGB(219,240,255));
    Frame(dc,Box(e-1,m_.nav,w-2*e+2,h-m_.nav-e+1),RGB(103,130,159));
    Frame(dc,Box(e-2,m_.nav-1,w-2*e+4,h-m_.nav-e+3),RGB(205,225,242));
  }
  if (!fullscreen_ && !nativeFrame_) {
    RECT cr = Box(e+24,1,w-2*e-136,m_.cap-1);
    std::wstring caption = TextOf(window_);
    RECT glow = cr;
    OffsetRect(&glow,0,1);
    Text(dc,glow,caption,RGB(243,251,255));
    Text(dc,cr,caption,activeWindow_?RGB(6,21,36):gray);
  }
  if (!fullscreen_) {
    auto edit = [&](RECT r, int id) {
      bool focus = GetFocus()==Item(id);
      Fill(dc,r,white);
      Frame(dc,r,focus?RGB(33,111,184):RGB(94,123,151));
      Rule(dc,r.left+1,r.top+1,Width(r)-2,focus?RGB(192,219,241):RGB(222,228,235));
      Rule(dc,r.left+1,r.bottom,Width(r)-2,RGB(211,231,248));
    };
    edit(m_.address,Address); edit(m_.search,Search);
    if (favBar_) {
      Split(dc,e+74,m_.fav+5,18);
      Split(dc,e+105,m_.fav+5,18);
    }
    if (commandBar_) {
      Split(dc,m_.commands+1,m_.tabs+7,17);
      if (w>=820) {
        Split(dc,controls_[Page].rc.left-4,m_.tabs+7,16);
        Split(dc,controls_[Feed].rc.left-4,m_.tabs+7,16);
      }
    }
    if (statusBar_) {
      for (int dx : {300,276,117,107}) Split(dc,w-e-dx,m_.bottom+3,16);
      if (e) for (int i=0; i<3; ++i) for (int j=0; j<=i; ++j) {
        int x = w-e-5-j*4, y = m_.bottom+17-(i-j)*4;
        Fill(dc,Box(x+1,y+1,2,2),white); Fill(dc,Box(x,y,2,2),RGB(122,147,169));
      }
    }
  }
  if (finding_) {
    RECT r = controls_[FindBox].rc;
    InflateRect(&r,3,3);
    Fill(dc,r,white); Frame(dc,r,line);
  }
}

void Shell::PaintAddress(HDC dc, RECT r, int id) {
  Fill(dc,r,white);
  if (id==Search) {
    Text(dc,r,provider_==SearchBaidu?L"百度":provider_==SearchGoogle?L"Google":L"Bing",RGB(119,130,143));
    return;
  }
  const std::wstring url = TextOf(Item(Address));
  auto scheme = url.find(L"://");
  if (scheme==std::wstring::npos || typing_) { Text(dc,r,url); return; }
  size_t start = scheme+3, end = url.find_first_of(L"/?#",start);
  if (end==std::wstring::npos) end = url.size();
  size_t at = url.rfind(L'@',end);
  if (at!=std::wstring::npos && at>=start) start = at+1;
  auto piece = [&](size_t from, size_t count, COLORREF c) {
    if (r.left>=r.right) return;
    auto s = url.substr(from,count);
    Text(dc,r,s,c);
    r.left += Measure(dc,s);
  };
  piece(0,start,RGB(110,115,121));
  piece(start,end-start,RGB(5,10,15));
  piece(end,std::wstring::npos,RGB(110,115,121));
}


void Shell::PaintControl(HDC dc, int id, RECT r) {
  if (id==Content) { PaintContent(dc,r); return; }
  if (id==Panel) { PaintPanel(dc,r); return; }
  const Control& c = controls_.at(id);
  int w = Width(r), h = Height(r);
  int dx = w/2, dy = h/2;
  bool enabled = Available(id);
  bool pushed = (pressed_==id && over_==id) || menuOpen_==id;
  int hot = enabled?c.glow:0;
  int shift = pushed?1:0;
  Tab* tab = Current();
  bool field = id==SiteIcon || id==Refresh || id==Stop || id==AddressList || id==SearchNow || id==Providers;
  if (field) Fill(dc,r,white);
  else {
    // Keep the diagonal glass reflections aligned across child boundaries.
    SetViewportOrgEx(dc,-c.rc.left,0,nullptr);
    DrawBackground(dc,c.rc.top,h);
    SetViewportOrgEx(dc,0,0,nullptr);
  }
  if (id==Tabs) { PaintTabs(dc,r); return; }
  if (id==Logo) { Icon(dc,L"ce",1,1); return; }
  if (id==Minimize || id==MaxRestore || id==ExitShell) {
    bool close = id==ExitShell;
    COLORREF base = close ? Mix(RGB(191,56,34),RGB(250,51,8),hot)
                          : Mix(RGB(107,150,192),RGB(8,161,238),hot);
    if (!activeWindow_ && !hot) base = Mix(base,RGB(189,201,213),60);
    if (pushed) base = Mix(base,RGB(15,36,64),28);
    Fade(dc,Box(0,0,w,10),Mix(base,white,69),Mix(base,white,31));
    Fade(dc,Box(0,10,w,h-10),base,Mix(base,white,14));
    Frame(dc,r,close?RGB(144,71,55):RGB(72,106,138));
    InflateRect(&r,-1,-1); Frame(dc,r,Mix(base,white,48));
    dx += shift; dy += shift;
    if (close) { Cross(dc,dx,dy+1,RGB(119,43,27)); Cross(dc,dx,dy,white); }
    else if (id==Minimize) {
      Fill(dc,Box(dx-5,dy+2,10,4),RGB(63,88,115)); Fill(dc,Box(dx-4,dy+2,8,3),white);
    } else {
      auto box = [&](int x, int y, int side) {
        Fill(dc,Box(x-1,y-1,side+2,side+1),RGB(69,96,121));
        Fill(dc,Box(x,y,side,side-1),white);
        Fill(dc,Box(x+1,y+2,side-2,side-4),base);
      };
      if (IsZoomed(window_)) { box(dx-2,dy-5,7); box(dx-5,dy-2,7); }
      else box(dx-5,dy-4,10);
    }
    return;
  }
  if (id==Back || id==Forward) {
    const wchar_t* path = id==Back?L"back":L"forward";
    Icon(dc,id==Back?L"back_dim":L"forward_dim",0,0,28);
    if (enabled) {
      int inset = pushed?1:0;
      Icon(dc,path,inset,inset,28-2*inset,224+hot*31/100);
    }
    return;
  }
  if (id==Status) {
    bool progress = tab && tab->loading && w>205;
    int textW = w-(progress?111:0);
    Text(dc,Box(4,0,textW-8,h),statusText_,RGB(39,43,49));
    if (progress) {
      Fill(dc,Box(textW,4,106,12),white);
      Frame(dc,Box(textW,4,106,12),line);
      for (int x=0; x<tab->percent; x+=8)
        Fade(dc,Box(textW+x+3,6,6,8),RGB(149,234,110),RGB(38,168,34));
    }
    return;
  }
  if (id==NewTab) {
    RECT tabRect = Box(0,1,w-1,h-1);
    Fade(dc,tabRect,Mix(RGB(238,245,253),white,hot),Mix(RGB(192,215,239),RGB(166,213,252),hot));
    Frame(dc,tabRect,line);
    Rule(dc,1,2,w-3,white);
    if (hot || pushed) Icon(dc,L"page",dx-8+shift,dy-7+shift,16,hot*255/100);
    return;
  }
  if (id==Refresh || id==Stop) {
    Fade(dc,r,white,RGB(236,244,252));
    Fill(dc,Box(0,0,1,h),RGB(189,207,225));
  }
  if (id==QuickTabs || id==TabList) {
    Fade(dc,r,white,RGB(193,213,236)); Frame(dc,r,line);
  }
  if (id!=FindLabel) GlassButton(dc,r,hot,pushed || (id==Favorites && panel_) || (id==QuickTabs && quick_));
  dx += shift; dy += shift;
  auto centered = [&](const wchar_t* name) { Icon(dc,name,dx-8,dy-8,16,enabled?255:132); };
  auto label = [&](const wchar_t* name, const std::wstring& text, bool arrow=false) {
    int x = 4+shift;
    if (name) { Icon(dc,name,x,dy-8); x+=20; }
    Text(dc,Box(x,shift,w-x-(arrow?14:3),h),text,enabled?ink:gray);
    if (arrow) Down(dc,w-9,dy);
  };
  switch (id) {
    case HistoryList: case AddressList: case Providers: case HomeList: case PrintList:
    case TabList: Down(dc,dx,dy); break;
    case SiteIcon: centered(tab && !tab->error.empty()?L"warning":L"ce"); break;
    case Stop: centered(L"stop"); break;
    case Refresh: centered(typing_?L"go":L"refresh"); break;
    case SearchNow: centered(L"search"); break;
    case QuickTabs: centered(L"tabs"); break;
    case Home: centered(L"home"); break;
    case Feed: centered(L"feeds"); break;
    case Print: centered(L"print"); break;
    case Mail: centered(L"mail"); break;
    case AddBar: centered(L"add"); break;
    case Suggested: label(L"globe",L"建议网站"); break;
    case Slices: label(L"page",L"网页快讯库"); break;
    case Favorites: label(L"star",L"收藏夹"); break;
    case Page: case Safety: case Tools: label(nullptr,c.tip,true); break;
    case Help: label(L"help",L"",true); break;
    case Overflow: Text(dc,r,L"»",RGB(37,71,113),DT_CENTER); break;
    case DismissFind: Cross(dc,dx,dy,gray,3); break;
    case Zoom: label(L"zoom",Percent(zoom_),true); break;
    case Zone:
      if (tab && !tab->start && !quick_) {
        bool web = IsWeb(tab->url);
        label(web?L"globe":L"page",web?L"Internet":L"本地页面");
      }
      break;
    default:
      if (id>=OpenFavFirst && id<OpenFavFirst+(int)favorites_.size())
        label(L"ce",favorites_[id-OpenFavFirst].title);
      else Text(dc,r,c.tip,ink,DT_CENTER);
      break;
  }
}

void Shell::PaintTabs(HDC dc, RECT r) {
  POINT p;
  GetCursorPos(&p); ScreenToClient(Item(Tabs),&p);
  for (int i=first_; i<first_+m_.visibleTabs && i<(int)tabs_.size(); ++i) {
    const Tab& t = tabs_[i];
    bool active = i==active_, hover = over_==Tabs && part_==i+1;
    int x = (i-first_)*m_.tabWidth, y = active?2:5, w = m_.tabWidth-1;
    COLORREF border = active?RGB(107,142,178):hover?RGB(80,148,197):RGB(152,175,199);
    RECT tr = Box(x,y,w,29-y);
    Fill(dc,tr,border);
    Fill(dc,Box(x,y,1,2),ice); Fill(dc,Box(x+w-1,y,1,2),ice);
    Rule(dc,x+1,y+1,w-2,white);
    COLORREF top = active?RGB(195,222,251):hover?RGB(237,249,255):RGB(233,241,251);
    COLORREF bottom = active?white:hover?RGB(201,232,255):RGB(192,213,236);
    Fade(dc,Box(x+1,y+2,w-2,26-y),top,bottom);
    if (active) {
      Rule(dc,x+1,28,w-2,white);
      Rule(dc,x,29,w,white);
    }
    int center = active?16:17;
    if (t.loading) {
      for (int j=0; j<12; ++j) {
        double angle = (j+spin_)*3.14159265/6;
        int u = (int)std::lround(std::cos(angle)*6), v = (int)std::lround(std::sin(angle)*6);
        Fill(dc,Box(x+13+u,center-1+v,2,2),Mix(RGB(193,220,249),RGB(12,85,164),j*9));
      }
    } else Icon(dc,t.error.empty()?L"ce":L"warning",x+6,center-8);
    bool showClose = active || hover;
    Text(dc,Box(x+26,center-9,w-(showClose?48:30),18),t.title,ink);
    if (showClose) {
      bool close = hover && TabCloseAt(p);
      if (close) {
        RECT cr = Box(x+w-18,center-7,15,15);
        Fade(dc,cr,RGB(255,165,132),RGB(198,45,27)); Frame(dc,cr,RGB(156,37,16));
      }
      Cross(dc,x+w-11,center,close?white:RGB(65,76,89),3);
    }
  }
}


void Shell::PaintLink(HDC dc, int surface, const RECT& r, int cmd, const wchar_t* icon,
                      const std::wstring& label, const std::wstring& hint) {
  links_[surface].push_back({r,cmd,hint});
  bool hover = over_==surface && part_==cmd;
  if (hover) GlassButton(dc,r,100,pressed_==surface && pressedPart_==cmd);
  int x = r.left+5;
  if (icon) { Icon(dc,icon,x,r.top+(Height(r)-16)/2); x+=22; }
  Text(dc,Box(x,r.top,r.right-x-4,Height(r)),label,surface==Panel?ink:blue);
}

void Shell::PaintPanel(HDC dc, RECT r) {
  links_[Panel].clear();
  int w = Width(r);
  Fill(dc,r,white); Frame(dc,r,line);
  Fade(dc,Box(1,1,w-2,62),white,ice);
  PaintLink(dc,Panel,Box(4,3,w-32,26),AddFavorite,L"star",L"添加到收藏夹");
  RECT close = Box(w-24,5,18,18);
  GlassButton(dc,close,over_==Panel && part_==Favorites?100:0);
  Cross(dc,w-15,14,gray,3); links_[Panel].push_back({close,Favorites,L"关闭收藏夹中心"});
  const wchar_t* names[] = {L"收藏夹",L"源",L"历史记录"};
  int bw = (w-10)/3;
  for (int i=0; i<3; ++i) {
    RECT tr = Box(4+i*bw,34,bw,26);
    bool selected = panel_==FavCenter+i;
    if (selected) Fill(dc,tr,white);
    else Fade(dc,tr,RGB(245,249,254),RGB(197,219,244));
    Frame(dc,tr,line);
    if (selected) Rule(dc,tr.left+1,59,bw-2,white);
    Text(dc,tr,names[i],ink,DT_CENTER);
    links_[Panel].push_back({tr,FavCenter+i,L""});
  }
  if (panel_==FavFeeds) {
    Text(dc,Box(12,68,w-22,22),L"尚未订阅任何源",gray); return;
  }
  bool fav = panel_==FavCenter;
  auto& list = fav?favorites_:history_;
  if (list.empty()) Text(dc,Box(12,68,w-22,22),fav?L"收藏夹为空":L"没有浏览记录",gray);
  for (int i=0; i<(int)list.size() && 89+i*23<r.bottom; ++i) {
    PaintLink(dc,Panel,Box(4,66+i*23,w-9,23),(fav?OpenFavFirst:OpenHistoryFirst)+i,
              fav?L"star":L"history",list[i].title,list[i].url);
  }
}

void Shell::PaintContent(HDC dc, RECT r) {
  links_[Content].clear();
  Fill(dc,r,white);
  Tab* t = Current();
  if (!t) return;
  int w = Width(r), h = Height(r);
  int left = std::max(18,(w-770)/2), width = w-2*left, y = std::max(15,std::min(58,h/10));
  if (quick_) {
    Fade(dc,Box(0,0,w,65),RGB(227,238,250),white);
    SelectObject(dc,large_);
    Text(dc,Box(24,12,w-160,34),L"快速导航选项卡",blue);
    SelectObject(dc,font_);
    PaintLink(dc,Content,Box(w-133,14,113,28),QuickTabs,nullptr,L"返回浏览页 (Esc)");
    int cols = std::max(1,w/230), rows = std::max(1,(h-66)/114);
    int n = std::min(cols*rows,(int)tabs_.size());
    int start = active_/std::max(1,n)*n;
    int cw = (w-36)/cols;
    for (int j=0; j<n && start+j<(int)tabs_.size(); ++j) {
      int i = start+j, x = 18+(j%cols)*cw, top = 62+(j/cols)*114;
      RECT card = Box(x,top,cw-10,104);
      int cmd = SelectTabFirst+i;
      bool hot = over_==Content && part_==cmd;
      Fade(dc,card,white,hot?RGB(209,237,255):ice);
      Frame(dc,card,hot || active_==i?blue:line);
      Icon(dc,tabs_[i].error.empty()?L"ce":L"warning",x+12,top+14);
      Text(dc,Box(x+34,top+10,cw-53,24),tabs_[i].title,blue);
      Rule(dc,x+10,top+41,cw-30,line);
      Text(dc,Box(x+12,top+50,cw-34,30),tabs_[i].url,gray);
      links_[Content].push_back({card,cmd,tabs_[i].url});
    }
    return;
  }
  if (!t->error.empty()) {
    Icon(dc,L"warning",left,y,32);
    SelectObject(dc,large_);
    Text(dc,Box(left+45,y,width-46,34),L"Chromium Explorer 无法显示该网页",blue);
    y += 52;
    Rule(dc,left,y,width,RGB(174,197,221));
    SelectObject(dc,heading_);
    Text(dc,Box(left+45,y+17,width-48,26),L"您可以尝试以下操作",ink);
    SelectObject(dc,font_);
    PaintLink(dc,Content,Box(left+45,y+52,width-48,26),Refresh,L"refresh",L"刷新此页",t->url);
    PaintLink(dc,Content,Box(left+45,y+82,width-48,26),FocusAddress,L"search",L"检查地址是否正确");
    Text(dc,Box(left+45,y+120,width-48,22),t->url,gray);
    Text(dc,Box(left+45,y+144,width-48,22),t->error,gray);
    return;
  }
  if (!t->live && !t->start) {
    Icon(dc,L"ce",left,y,32);
    SelectObject(dc,large_);
    Text(dc,Box(left+44,y,width-44,34),L"正在启动浏览器内核...",blue);
    SelectObject(dc,font_);
    Text(dc,Box(left+44,y+42,width-44,24),L"可以输入网址或新建选项卡。",gray);
    return;
  }
  SelectObject(dc,large_);
  Text(dc,Box(left,y,width,34),L"希望下一步执行什么操作？",blue);
  y+=47;
  Fade(dc,Box(left,y,width,1),RGB(122,160,204),RGB(237,243,250),true);
  y+=20;
  bool two = width>=580;
  int col = two?width/2-18:width;
  SelectObject(dc,heading_);
  Icon(dc,L"history",left,y+4);
  Text(dc,Box(left+24,y,col-24,24),L"重新打开已关闭的选项卡",blue);
  SelectObject(dc,font_);
  int count = std::min(two?8:3,(int)closed_.size());
  if (!count) Text(dc,Box(left+24,y+32,col-24,24),L"尚未关闭任何选项卡。",gray);
  for (int i=0; i<count; ++i)
    PaintLink(dc,Content,Box(left+18,y+32+i*25,col-18,24),OpenClosedFirst+i,
              L"ce",closed_[i].title,closed_[i].url);
  int x = two?left+width-col:left;
  if (!two) y += 51+std::max(1,count)*25;
  SelectObject(dc,heading_);
  Icon(dc,L"star",x,y+4);
  Text(dc,Box(x+24,y,col-24,24),L"浏览收藏的网站",blue);
  SelectObject(dc,font_);
  PaintLink(dc,Content,Box(x+18,y+32,col-18,25),Home,L"home",L"转到主页",home_);
  PaintLink(dc,Content,Box(x+18,y+59,col-18,25),Favorites,L"star",L"打开收藏夹中心");
  PaintLink(dc,Content,Box(x+18,y+86,col-18,25),History,L"history",L"查看浏览历史记录");
  PaintLink(dc,Content,Box(x+18,y+113,col-18,25),FocusSearch,L"search",L"使用搜索提供程序搜索");
}
