#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <thread>
#include "engine.h"
const ce8::Engine* LoadEngine();

enum Command {
  Address = 1001, Go, Back, Forward, Stop, Refresh, Home, Status, Search, SearchNow,
  Zoom, Tabs, NewTab, HistoryList, AddressList, Favorites, AddBar, Suggested, Slices,
  MenuFile = 1020, MenuEdit, MenuView, MenuFav, MenuTools, MenuAssistance,
  HomeList, Feed, Mail, Print, PrintList, Page, Safety, Tools, Help, Overflow,
  QuickTabs, TabList, Providers, Zone, StatusIcon, SiteIcon, Panel, Content,
  FindBox, FindLabel, FindPrev, FindNext, DismissFind,
  Minimize, MaxRestore, ExitShell, Logo,
  BarMenu = 1100, BarFavorites, BarCommands, BarStatus, Bars, TempMenu,
  FocusAddress, FocusSearch, CloseTabCmd, NextTab, PreviousTab, Reopen, Duplicate,
  CloseOthers, History, AddFavorite, Find, CopyUrl, Source, Fullscreen, Properties,
  Undo, Cut, Copy, Paste, SelectAll, About, HelpPage, ZoomIn, ZoomOut, ZoomReset,
  SearchBing, SearchBaidu, SearchGoogle, BackHistory, HomeSet, HomeReset,
  FavCenter, FavFeeds, FavHistory, FavRemove, HomeCurrent, ZoomFirst = 1200,
  SelectTabFirst = 2000, OpenFavFirst = 4000, OpenHistoryFirst = 5000,
  OpenClosedFirst = 6000, RemoveFavFirst = 7000, TabNumber = 8000
};

std::wstring ModuleDir();

class Shell {
 public:
  explicit Shell(HINSTANCE instance) : instance_(instance) {}
  int Run(int show);
 private:
  struct Link { std::wstring title, url; };
  struct Tab {
    HWND host = nullptr;
    bool submitted = false, live = false, visible = false;
    std::wstring title, url, status, error, queued;
    bool back = false, forward = false, loading = false, start = false;
    int percent = 0;
  };
  // Only the Win32 thread may read or mutate tabs_, layout and child windows.
  struct Event {
    ce8::EventType kind;
    HWND host;
    int value;
    std::wstring text, detail;
  };
  enum class State { Waiting, Starting, Running, Stopping, Failed };
  State state_ = State::Waiting;
  std::thread worker_;
  // The DLL stays loaded for the process lifetime. Only submit crosses threads.
  decltype(ce8::Engine::submit) submit_ = nullptr;
  int capabilities_ = 0;
  std::wstring engineName_, engineError_;
  void StartEngine();
  void SubmitTab(Tab&);
  void Send(ce8::Action, const Tab&, int value=0, const std::wstring& text=L"");
  void FinishClose();
  bool nativeFrame_ = false, glass_ = false;
  void UpdateGlass();
  void Post(Event event);
  void DrainEvents();
  void ApplyEvent(const Event& event);
  std::mutex eventLock_;
  std::deque<Event> events_;
  int outstanding_ = 0;
  std::vector<HWND> retired_;
  bool closing_ = false;

  static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
  static LRESULT CALLBACK ChildProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
  LRESULT Message(UINT, WPARAM, LPARAM);
  LRESULT ChildMessage(HWND, int, UINT, WPARAM, LPARAM);
  Tab* Current();
  void CreateTab(const std::wstring& url, bool activate = true);
  void Activate(int index, bool focus = true);
  void Close(int index);
  void ResizeBrowser();
  void Sync(bool address);
  void Navigate(std::wstring);
  void FocusPage();
  void SetZoom(int);
  void ShowFind(bool);
  void ShowPanel(int);
  void SetFullscreen(bool);
  void Command(int id);
  void Menu(int id, const POINT* point = nullptr);
  HMENU BuildMenu(int id);
  void TabMenu(POINT pt);
  void SaveFavorites();
  void LoadFavorites();
  void Remember(const Link& link);
  void SetAddress(const std::wstring&);
  std::wstring SearchUrl(const std::wstring&) const;

  struct Control {
    HWND hwnd = nullptr;
    RECT rc = {};
    std::wstring tip;
    bool visible = false;
    int glow = 0;
  };
  struct HotLink { RECT rect; int id; std::wstring hint; };
  struct Metrics {
    int w = 0, h = 0, edge = 0, cap = 0, nav = 0, menu = 0, fav = 0, tabs = 0;
    int page = 0, bottom = 0, commands = 0, tabStart = 0, tabWidth = 0, visibleTabs = 0;
    RECT address = {}, search = {};
  } m_;
  void InitControls();
  void Layout();
  void Place(int id, int x, int y, int w, int h);
  void PaintFrame(HDC);
  void PaintControl(HDC, int id, RECT r);
  void PaintTabs(HDC, RECT);
  void PaintPanel(HDC, RECT);
  void PaintContent(HDC, RECT);
  void PaintAddress(HDC, RECT, int);
  void PaintLink(HDC, int surface, const RECT&, int cmd, const wchar_t* icon,
                 const std::wstring& label, const std::wstring& hint = L"");
  void Redraw(int);
  void Animation();
  int Hit(int id, POINT);
  int TabAt(int x) const;
  bool TabCloseAt(POINT pt) const;
  void Hot(int id, int part);
  void DrawBackground(HDC, int y, int height);
  bool Available(int id) const;
  void StatusText(const std::wstring&);
  void SetTip(int id, const std::wstring&);
  void UpdateStatus();

  HINSTANCE instance_;
  HWND window_ = nullptr, page_ = nullptr, tips_ = nullptr;
  HFONT font_ = nullptr, bold_ = nullptr, large_ = nullptr, heading_ = nullptr;
  HICON icon_ = nullptr;
  std::map<int,Control> controls_;
  HWND Item(int id) const { return controls_.at(id).hwnd; }
  std::map<int,std::vector<HotLink>> links_;
  int over_ = 0, part_ = 0, pressed_ = 0, pressedPart_ = 0, menuOpen_ = 0;
  bool dragging_ = false;
  int dragX_ = 0, spin_ = 0;
  bool menuBar_ = false, tempMenu_ = false, favBar_ = true, commandBar_ = true;
  bool statusBar_ = true, finding_ = false, quick_ = false, fullscreen_ = false;
  bool typing_ = false, updating_ = false, alt_ = false, activeWindow_ = true;
  WINDOWPLACEMENT saved_ = { sizeof(WINDOWPLACEMENT) };
  int panel_ = 0, zoom_ = 100, provider_ = SearchBing;
  int first_ = 0, active_ = -1;
  std::wstring home_ = L"https://www.example.com/", statusText_, findText_;
  std::vector<Tab> tabs_;
  std::vector<Link> favorites_, history_, closed_;

};
