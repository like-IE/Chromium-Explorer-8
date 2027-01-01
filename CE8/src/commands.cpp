#include "chrome.h"
#include <cmath>
#include <fstream>
#include <shellapi.h>

using namespace chrome;
namespace {
std::string Utf8(const std::wstring& s) {
  if (s.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8,0,s.c_str(),(int)s.size(),nullptr,0,nullptr,nullptr);
  std::string out(n,'\0');
  if (n) WideCharToMultiByte(CP_UTF8,0,s.c_str(),(int)s.size(),&out[0],n,nullptr,nullptr);
  return out;
}
std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),(int)s.size(),nullptr,0);
  std::wstring out(n,L'\0');
  if (n) MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),&out[0],n);
  return out;
}
std::wstring Encode(const std::wstring& s, bool plus) {
  static const wchar_t hex[] = L"0123456789ABCDEF";
  std::wstring out;
  for (unsigned char ch : Utf8(s)) {
    if ((ch>='A' && ch<='Z') || (ch>='a' && ch<='z') || (ch>='0' && ch<='9') ||
        ch=='-' || ch=='_' || ch=='.' || ch=='~') out+=ch;
    else if (ch==' ' && plus) out+=L'+';
    else { out+=L'%'; out+=hex[ch>>4]; out+=hex[ch&15]; }
  }
  return out;
}
std::wstring MenuTitle(std::wstring title) {
  if (title.size()>80) title = title.substr(0,79)+L"…";
  std::wstring result;
  for (wchar_t ch : title) {
    if (ch==L'&') result+=L'&';
    result += ch<32 ? L' ' : ch;
  }
  return result;
}
bool CopyText(HWND owner, const std::wstring& text) {
  if (text.empty() || !OpenClipboard(owner)) return false;
  size_t bytes = (text.size()+1)*sizeof(wchar_t);
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE,bytes);
  void* dest = mem?GlobalLock(mem):nullptr;
  bool success = false;
  if (dest) {
    memcpy(dest,text.c_str(),bytes);
    GlobalUnlock(mem);
    success = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,mem);
  }
  if (!success && mem) GlobalFree(mem);
  CloseClipboard();
  return success;
}
}

std::wstring Shell::SearchUrl(const std::wstring& words) const {
  std::wstring provider = provider_==SearchBaidu ? L"https://www.baidu.com/s?wd=" :
      provider_==SearchGoogle ? L"https://www.google.com/search?q=" : L"https://www.bing.com/search?q=";
  return provider + Encode(words,true);
}

void Shell::SetZoom(int value) {
  zoom_ = std::max(50,std::min(400,value));
  for (auto& tab : tabs_) Send(ce8::Zoom,tab,zoom_);
  SetWindowTextW(Item(Zoom),Percent(zoom_).c_str());
  Redraw(Zoom);
}

void Shell::ShowFind(bool show) {
  finding_ = show;
  if (!show) {
    Tab* t = Current();
    if (t) Send(ce8::StopFind,*t);
    findText_.clear();
  }
  Layout();
  if (show) {
    SetFocus(Item(FindBox));
    SendMessageW(Item(FindBox),EM_SETSEL,0,-1);
  } else FocusPage();
}

void Shell::ShowPanel(int which) {
  panel_ = which;
  Layout();
  Redraw(Favorites);
}

void Shell::SetFullscreen(bool value) {
  if (fullscreen_==value) return;
  if (value) {
    GetWindowPlacement(window_,&saved_);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(window_,MONITOR_DEFAULTTONEAREST),&mi);
    fullscreen_ = true;
    if (IsZoomed(window_)) ShowWindow(window_,SW_RESTORE);
    SetWindowLongPtrW(window_,GWL_STYLE,GetWindowLongPtrW(window_,GWL_STYLE)&~WS_OVERLAPPEDWINDOW);
    const RECT& r = mi.rcMonitor;
    SetWindowPos(window_,HWND_TOP,r.left,r.top,Width(r),Height(r),SWP_FRAMECHANGED);
  } else {
    fullscreen_ = false;
    SetWindowLongPtrW(window_,GWL_STYLE,GetWindowLongPtrW(window_,GWL_STYLE)|WS_OVERLAPPEDWINDOW);
    SetWindowPlacement(window_,&saved_);
    SetWindowPos(window_,nullptr,0,0,0,0,SWP_FRAMECHANGED|SWP_NOSIZE|SWP_NOMOVE|SWP_NOZORDER);
  }
  Layout();
  UpdateGlass();
}

void Shell::Remember(const Link& link) {
  if (!IsWeb(link.url)) return;
  auto it = std::find_if(history_.begin(),history_.end(),[&](const Link& entry){ return entry.url==link.url; });
  if (it!=history_.end()) history_.erase(it);
  history_.insert(history_.begin(),link);
  if (history_.size()>100) history_.pop_back();
  if (panel_==FavHistory) Redraw(Panel);
}

void Shell::SaveFavorites() {
  std::wstring file = ModuleDir()+L"\\ce8-favorites.tsv";
  std::wstring temp = file+L".tmp";
  std::ofstream out(temp.c_str(),std::ios::binary|std::ios::trunc);
  if (out) {
    for (const auto& item : favorites_) {
      auto title = item.title;
      for (auto& c : title) if (c<32) c = L' ';
      out<<Utf8(item.url)<<'\t'<<Utf8(title)<<'\n';
    }
    out.close();
  }
  if (!out || !MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
    MessageBoxW(window_,L"无法将收藏夹保存到浏览器目录。",L"收藏夹",MB_ICONWARNING|MB_OK);
  Layout();
}

void Shell::LoadFavorites() {
  std::ifstream in((ModuleDir()+L"\\ce8-favorites.tsv").c_str(),std::ios::binary);
  std::string row;
  while (favorites_.size()<256 && std::getline(in,row)) {
    auto pos = row.find('\t');
    if (pos==std::string::npos || row.size()>65536) continue;
    Link link = {Wide(row.substr(pos+1)),Wide(row.substr(0,pos))};
    if (IsWeb(link.url)) favorites_.push_back(link);
  }
}

HMENU Shell::BuildMenu(int id) {
  HMENU m = CreatePopupMenu();
  auto item = [&](int cmd, const std::wstring& label, bool checked=false) {
    UINT flags = MF_STRING|((!cmd || !Available(cmd))?MF_GRAYED:0)|(checked?MF_CHECKED:0);
    AppendMenuW(m,flags,cmd,label.c_str());
  };
  auto sep = [&](){ AppendMenuW(m,MF_SEPARATOR,0,nullptr); };
  auto sub = [&](int which, const wchar_t* name) {
    AppendMenuW(m,MF_POPUP,(UINT_PTR)BuildMenu(which),name);
  };
  switch (id) {
    case MenuFile:
      item(NewTab,L"新建选项卡(&T)\tCtrl+T");
      item(Duplicate,L"复制选项卡(&K)\tCtrl+K");
      item(Reopen,L"重新打开关闭的选项卡(&R)\tCtrl+Shift+T");
      sep();
      item(FocusAddress,L"打开(&O)...\tCtrl+O");
      item(0,L"另存为(&A)...");
      item(CloseTabCmd,L"关闭选项卡(&C)\tCtrl+W");
      sep();
      item(0,L"页面设置(&U)...");
      item(Print,L"打印(&P)...\tCtrl+P");
      item(0,L"打印预览(&V)...");
      item(Mail,L"通过电子邮件发送链接(&D)...");
      sep();
      item(Properties,L"属性(&R)");
      item(ExitShell,L"退出(&X)\tAlt+F4");
      break;
    case MenuEdit:
      item(Undo,L"撤消(&U)\tCtrl+Z"); sep();
      item(Cut,L"剪切(&T)\tCtrl+X");
      item(Copy,L"复制(&C)\tCtrl+C");
      item(Paste,L"粘贴(&P)\tCtrl+V");
      sep(); item(SelectAll,L"全选(&A)\tCtrl+A");
      item(Find,L"在此页上查找(&F)...\tCtrl+F");
      break;
    case Bars:
      item(BarMenu,L"菜单栏(&M)",menuBar_);
      item(BarFavorites,L"收藏夹栏(&F)",favBar_);
      item(BarCommands,L"命令栏(&C)",commandBar_);
      item(BarStatus,L"状态栏(&S)",statusBar_);
      break;
    case MenuView:
      sub(Bars,L"工具栏(&T)");
      sub(HistoryList,L"转到(&G)");
      item(Stop,L"停止(&P)\tEsc"); item(Refresh,L"刷新(&R)\tF5");
      sep();
      sub(Zoom,L"缩放(&Z)");
      item(0,L"文字大小(&X)");
      item(0,L"编码(&N)");
      sep();
      item(Source,L"源文件(&C)\tCtrl+U");
      item(QuickTabs,L"快速导航选项卡(&Q)\tCtrl+Q",quick_);
      item(Fullscreen,L"全屏(&F)\tF11",fullscreen_);
      break;
    case MenuFav:
      item(AddFavorite,L"添加到收藏夹(&A)...\tCtrl+D");
      item(AddBar,L"添加到收藏夹栏(&B)");
      item(Favorites,L"收藏夹中心(&C)\tAlt+C");
      item(History,L"历史记录(&H)\tCtrl+H");
      sep();
      if (favorites_.empty()) item(0,L"(空)");
      for (int i=0; i<(int)favorites_.size(); ++i) item(OpenFavFirst+i,MenuTitle(favorites_[i].title));
      break;
    case MenuTools: case Tools:
      item(Reopen,L"重新打开关闭的选项卡(&R)\tCtrl+Shift+T");
      item(History,L"浏览历史记录(&H)\tCtrl+H");
      sep();
      item(0,L"管理加载项(&A)");
      item(0,L"兼容性视图(&V)");
      item(0,L"兼容性视图设置(&B)");
      sep();
      sub(Bars,L"工具栏(&T)");
      sub(HomeList,L"主页(&M)");
      item(Fullscreen,L"全屏(&F)\tF11",fullscreen_);
      item(0,L"Internet 选项(&O)");
      break;
    case MenuAssistance: case Help:
      item(HelpPage,L"Chromium Explorer 帮助(&H)\tF1");
      sep(); item(About,L"关于 Chromium Explorer(&A)");
      break;
    case Page:
      item(NewTab,L"新建选项卡(&T)\tCtrl+T");
      item(Find,L"在此页上查找(&F)...\tCtrl+F"); sep();
      item(Copy,L"复制(&C)\tCtrl+C"); item(CopyUrl,L"复制链接(&L)");
      item(Mail,L"通过电子邮件发送链接(&E)..."); sep();
      sub(Zoom,L"缩放(&Z)");
      item(Source,L"查看源文件(&V)");
      item(Properties,L"属性(&R)");
      break;
    case Safety:
      item(0,L"删除浏览的历史记录(&D)...");
      item(0,L"InPrivate 浏览(&I)");
      item(0,L"InPrivate 筛选(&F)");
      sep(); item(0,L"SmartScreen 筛选器(&S)");
      item(Properties,L"查看页面属性(&P)");
      break;
    case Overflow:
      sub(Page,L"页面(&P)"); sub(Safety,L"安全(&S)"); sub(Tools,L"工具(&O)");
      sep(); item(Print,L"打印(&P)"); item(Mail,L"通过电子邮件发送链接(&E)");
      sub(Help,L"帮助(&H)");
      break;
    case Zoom:
      item(ZoomIn,L"放大(&I)\tCtrl++"); item(ZoomOut,L"缩小(&O)\tCtrl+-"); sep();
      for (int i=levelCount-1; i>=0; --i) item(ZoomFirst+i,Percent(levels[i]),zoom_==levels[i]);
      break;
    case Providers:
      item(SearchBing,L"Bing",provider_==SearchBing);
      item(SearchBaidu,L"百度",provider_==SearchBaidu);
      item(SearchGoogle,L"Google",provider_==SearchGoogle);
      sep(); item(Find,L"在此页上查找(&F)...\tCtrl+F");
      break;
    case PrintList:
      item(Print,L"打印(&P)...\tCtrl+P"); item(0,L"打印预览(&V)..."); item(0,L"页面设置(&U)...");
      break;
    case HomeList:
      item(Home,MenuTitle(home_));
      sep(); item(HomeSet,L"将当前页设置为主页(&S)"); item(HomeReset,L"恢复默认主页(&R)");
      break;
    case TabList:
      for (int i=0; i<(int)tabs_.size(); ++i)
        item(SelectTabFirst+i,MenuTitle(tabs_[i].title),i==active_);
      sep(); item(QuickTabs,L"快速导航选项卡(&Q)\tCtrl+Q");
      break;
    case Suggested: case AddressList: case HistoryList:
      if (id==HistoryList) {
        item(Back,L"后退(&B)\tAlt+←"); item(Forward,L"前进(&F)\tAlt+→"); sep();
      }
      if (history_.empty()) item(0,L"(无浏览记录)");
      for (int i=0; i<std::min(15,(int)history_.size()); ++i)
        item(OpenHistoryFirst+i,MenuTitle(id==AddressList?history_[i].url:history_[i].title),
             Current() && Current()->url==history_[i].url);
      sep(); item(History,L"查看全部历史记录(&H)\tCtrl+H");
      break;
    default:
      if (id>=RemoveFavFirst && id<RemoveFavFirst+(int)favorites_.size()) {
        item(id-RemoveFavFirst+OpenFavFirst,L"打开(&O)");
        item(id,L"从收藏夹中删除(&D)");
      }
      break;
  }
  return m;
}

void Shell::Menu(int id, const POINT* pt) {
  if ((id>=MenuFile && id<=MenuAssistance) && !menuBar_ && !tempMenu_) {
    tempMenu_ = true; Layout();
  }
  RECT r = controls_.count(id) ? controls_.at(id).rc : Box(m_.edge,m_.menu,0,0);
  if (id==Zoom) r.bottom = r.top;
  POINT pos = {r.left,r.bottom};
  if (pt) pos = *pt; else ClientToScreen(window_,&pos);
  HMENU menu = BuildMenu(id);
  menuOpen_ = id;
  Redraw(id);
  SetForegroundWindow(window_);
  UINT flags = TPM_LEFTALIGN|TPM_RETURNCMD|TPM_RIGHTBUTTON|(id==Zoom?TPM_BOTTOMALIGN:TPM_TOPALIGN);
  int cmd = TrackPopupMenuEx(menu,flags,pos.x,pos.y,window_,nullptr);
  DestroyMenu(menu);
  menuOpen_ = 0;
  Redraw(id);
  Hot(0,0);
  if (tempMenu_) { tempMenu_ = false; Layout(); }
  if (cmd) Command(cmd);
}

void Shell::TabMenu(POINT pt) {
  int index = TabAt(pt.x);
  if (index<0) return;
  HWND host = tabs_[index].host;
  ClientToScreen(Item(Tabs),&pt);
  HMENU m = CreatePopupMenu();
  AppendMenuW(m,MF_STRING,NewTab,L"新建选项卡(&T)\tCtrl+T");
  AppendMenuW(m,MF_STRING,Duplicate,L"复制选项卡(&K)\tCtrl+K");
  AppendMenuW(m,MF_STRING,Refresh,L"刷新(&R)\tF5");
  AppendMenuW(m,MF_SEPARATOR,0,nullptr);
  AppendMenuW(m,MF_STRING,CloseTabCmd,L"关闭选项卡(&C)\tCtrl+W");
  AppendMenuW(m,tabs_.size()==1?MF_GRAYED:MF_STRING,CloseOthers,L"关闭其他选项卡(&O)");
  AppendMenuW(m,closed_.empty()?MF_GRAYED:MF_STRING,Reopen,L"重新打开关闭的选项卡(&E)\tCtrl+Shift+T");
  int cmd = TrackPopupMenuEx(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,window_,nullptr);
  DestroyMenu(m);
  for (int i=0; i<(int)tabs_.size(); ++i) if (tabs_[i].host==host) {
    if (cmd==CloseTabCmd) Close(i);
    else if (cmd==CloseOthers) {
      for (int j=(int)tabs_.size()-1; j>=0; --j) if (tabs_[j].host!=host) Close(j);
    } else if (cmd==Duplicate) CreateTab(tabs_[i].url);
    else if (cmd==Refresh) Send(ce8::Refresh,tabs_[i]);
    else if (cmd) Command(cmd);
    return;
  }
}


void Shell::Command(int id) {
  if (closing_ || !Available(id)) return;
  Tab* t = Current();
  bool b = t && t->live;
  if (id>=TabNumber && id<TabNumber+9) {
    Activate(id==TabNumber+8?(int)tabs_.size()-1:id-TabNumber);
    return;
  }
  if (id>=SelectTabFirst && id<SelectTabFirst+(int)tabs_.size()) {
    Activate(id-SelectTabFirst); return;
  }
  if (id>=ZoomFirst && id<ZoomFirst+levelCount) {
    SetZoom(levels[id-ZoomFirst]); return;
  }
  if (id>=OpenFavFirst && id<OpenFavFirst+(int)favorites_.size()) {
    Navigate(favorites_[id-OpenFavFirst].url); return;
  }
  if (id>=RemoveFavFirst && id<RemoveFavFirst+(int)favorites_.size()) {
    int n = id-RemoveFavFirst;
    if (MessageBoxW(window_,(L"要从收藏夹删除“"+favorites_[n].title+L"”吗？").c_str(),
        L"收藏夹",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES && n<(int)favorites_.size()) {
      favorites_.erase(favorites_.begin()+n);
      SaveFavorites();
    }
    return;
  }
  if (id>=OpenHistoryFirst && id<OpenHistoryFirst+(int)history_.size()) {
    Navigate(history_[id-OpenHistoryFirst].url); return;
  }
  if (id>=OpenClosedFirst && id<OpenClosedFirst+(int)closed_.size()) {
    int n = id-OpenClosedFirst;
    auto url = closed_[n].url;
    closed_.erase(closed_.begin()+n);
    if (t && t->start) Navigate(url); else CreateTab(url);
    return;
  }
  switch (id) {
    case Minimize: ShowWindow(window_,SW_MINIMIZE); break;
    case MaxRestore: ShowWindow(window_,IsZoomed(window_)?SW_RESTORE:SW_MAXIMIZE); break;
    case ExitShell: PostMessageW(window_,WM_CLOSE,0,0); break;
    case FocusAddress: case FocusSearch: {
      if (fullscreen_) SetFullscreen(false);
      HWND edit = Item(id==FocusAddress?Address:Search);
      SetFocus(edit); SendMessageW(edit,EM_SETSEL,0,-1);
      break;
    }
    case Go: Navigate(TextOf(Item(Address))); break;
    case SearchNow: {
      auto q = TextOf(Item(Search));
      if (q.empty()) Command(FocusSearch); else Navigate(SearchUrl(q));
      break;
    }
    case SearchBing: case SearchBaidu: case SearchGoogle:
      provider_ = id; Redraw(Search); break;
    case Back: case Forward:
      if (b) {
        quick_ = false; typing_ = false;
        Send(id==Back?ce8::Back:ce8::Forward,*t);
        FocusPage();
      }
      break;
    case Refresh:
      if (typing_) Command(Go);
      else if (t && !t->error.empty()) Navigate(t->url);
      else if (b) Send(ce8::Refresh,*t);
      break;
    case Stop:
      if (quick_) Command(QuickTabs);
      else if (finding_) ShowFind(false);
      else if (tempMenu_) { tempMenu_ = false; Layout(); }
      else if (typing_ && t) { SetAddress(t->start?L"":t->url); FocusPage(); }
      else if (fullscreen_) SetFullscreen(false);
      else if (b) Send(ce8::Stop,*t);
      break;
    case Home: Navigate(home_); break;
    case HomeSet:
      if (t && IsWeb(t->url)) home_ = t->url;
      break;
    case HomeReset: home_ = L"https://www.example.com/"; break;
    case NewTab: CreateTab(L"about:blank"); break;
    case Duplicate: if (t) CreateTab(t->url); break;
    case CloseTabCmd: Close(active_); break;
    case Reopen: if (!closed_.empty()) Command(OpenClosedFirst); break;
    case NextTab: case PreviousTab: {
      int n = (int)tabs_.size();
      if (n) Activate((active_+n+(id==NextTab?1:-1))%n);
      break;
    }
    case QuickTabs:
      quick_ = !quick_;
      ResizeBrowser(); Redraw(QuickTabs); Redraw(Zone); UpdateStatus(); FocusPage();
      break;
    case HomeList: case HistoryList: case TabList: case AddressList: case Providers:
    case MenuFile: case MenuEdit: case MenuView: case MenuFav: case MenuTools: case MenuAssistance:
    case Suggested: case PrintList: case Page: case Safety: case Tools: case Help: case Overflow: case Zoom:
      Menu(id); break;
    case TempMenu:
      if (fullscreen_) SetFullscreen(false);
      if (!menuBar_) { tempMenu_ = !tempMenu_; Layout(); }
      else Menu(MenuFile);
      break;
    case BarMenu: menuBar_ = !menuBar_; tempMenu_ = false; Layout(); break;
    case BarCommands: commandBar_ = !commandBar_; Layout(); break;
    case BarFavorites: favBar_ = !favBar_; Layout(); break;
    case BarStatus: statusBar_ = !statusBar_; Layout(); break;
    case Fullscreen: SetFullscreen(!fullscreen_); break;
    case Favorites: ShowPanel(panel_?0:FavCenter); break;
    case History: ShowPanel(panel_==FavHistory?0:FavHistory); break;
    case Slices: ShowPanel(panel_==FavFeeds?0:FavFeeds); break;
    case FavCenter: case FavFeeds: case FavHistory: ShowPanel(id); break;
    case AddFavorite: case AddBar:
      if (t && IsWeb(t->url)) {
        Link saved = {t->title,t->url};
        auto it = std::find_if(favorites_.begin(),favorites_.end(),[&](const Link& link){return link.url==saved.url;});
        if (it!=favorites_.end()) favorites_.erase(it);
        favorites_.insert(favorites_.begin(),saved);
        if (favorites_.size()>256) favorites_.pop_back();
        SaveFavorites();
        if (id==AddFavorite) ShowPanel(FavCenter);
        StatusText(L"已添加到收藏夹");
      }
      break;
    case Find: ShowFind(true); break;
    case DismissFind: ShowFind(false); break;
    case FindPrev: case FindNext: {
      if (!b) break;
      auto s = TextOf(Item(FindBox));
      if (s.empty()) Send(ce8::StopFind,*t);
      else Send(ce8::Find,*t,(id==FindNext?1:0)|(findText_==s?2:0),s);
      findText_ = s;
      break;
    }
    case ZoomIn: case ZoomOut: {
      int i = 0;
      while (i<levelCount-1 && levels[i]<zoom_) ++i;
      SetZoom(levels[std::min(levelCount-1,std::max(0,i+(id==ZoomIn?1:-1)))]);
      break;
    }
    case ZoomReset: SetZoom(100); break;
    case Undo: case Copy: case Cut: case Paste: case SelectAll: {
      HWND edit = GetFocus();
      if (edit==Item(Address) || edit==Item(Search) || edit==Item(FindBox)) {
        if (id==SelectAll) SendMessageW(edit,EM_SETSEL,0,-1);
        else SendMessageW(edit,id==Copy?WM_COPY:id==Cut?WM_CUT:id==Paste?WM_PASTE:WM_UNDO,0,0);
      } else if (b) {
        Send(id==Copy?ce8::Copy:id==Cut?ce8::Cut:id==Paste?ce8::Paste:
             id==SelectAll?ce8::SelectAll:ce8::Undo,*t);
      }
      break;
    }
    case Source: if (b) Send(ce8::Source,*t); break;
    case CopyUrl: if (t) CopyText(window_,t->url); break;
    case Mail:
      if (t && IsWeb(t->url)) {
        auto uri = L"mailto:?body="+Encode(t->url,false);
        ShellExecuteW(window_,L"open",uri.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
      }
      break;
    case Print: if (b) Send(ce8::Print,*t); break;
    case Properties: case SiteIcon: case Zone:
      if (t) MessageBoxW(window_,(t->title+L"\n\n"+t->url+L"\n\nChromium Explorer 8").c_str(),
                         L"页面属性",MB_OK|MB_ICONINFORMATION);
      break;
    case About:
      MessageBoxW(window_,(L"Windows Chromium Explorer 8\n\n浏览器内核   "+
        (engineName_.empty()?std::wstring(L"尚未加载"):engineName_)+L"  (64 位)\n\n© 2026 like-IE").c_str(),
        L"关于 Chromium Explorer",MB_OK|MB_ICONINFORMATION);
      break;
    case HelpPage:
      MessageBoxW(window_,L"Alt\t显示菜单栏\nCtrl+L\t转到地址栏\nCtrl+E\t搜索\n"
        L"Ctrl+T\t新建选项卡\nCtrl+W\t关闭选项卡\nCtrl+Q\t快速导航选项卡\n"
        L"Ctrl+Shift+T\t恢复选项卡\nCtrl+D\t添加到收藏夹\nCtrl+H\t历史记录\n"
        L"Ctrl+F\t在此页上查找\nF11\t全屏\n\n右键单击工具栏可显示或隐藏各栏。",
        L"Chromium Explorer 帮助",MB_OK|MB_ICONINFORMATION);
      break;
  }
}
