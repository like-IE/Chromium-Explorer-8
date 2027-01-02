// Compile with the normal shell sources, replacing main.cpp. No browser DLL
// or network is used. This fake engine observes the real message loop.
#include "shell.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace {
HANDLE releaseEngine, created;
std::atomic<int> testCase{0};
int count = 0;
void check(bool ok, const char* what) {
  if (!ok) { fprintf(stderr,"FAIL: %s\n",what); std::exit(1); }
}
HWND window, pending, second;
DWORD frameThread;
BOOL CALLBACK FindTestFrame(HWND hwnd, LPARAM data) {
  wchar_t name[64] = {};
  if (GetClassNameW(hwnd,name,64) && wcscmp(name,L"CELikeIE8Shell")==0) {
    *reinterpret_cast<HWND*>(data) = hwnd;
    return FALSE;
  }
  return TRUE;
}
int closeCount = 0, phase = 0;
bool shown = false;
const ce8::Host* callbacks;
RECT original = {};
void dispatchKey(int key, bool ctrl = false) {
  int command = callbacks->shortcut(key,ctrl,false,false);
  check(command!=0,"recognized browser shortcut");
  callbacks->notify(callbacks->context,ce8::Shortcut,pending,command,nullptr,nullptr);
}
void SubmitFullscreen(ce8::Action action, HWND host, int value) {
  // Drive the controller through the same callbacks a focused WebContents
  // uses. Ctrl+0 is a queue barrier: the host sends Zoom after layout.
  if (action==ce8::Create) {
    pending = host;
    callbacks->notify(callbacks->context,ce8::Created,host,0,nullptr,nullptr);
  } else if (action==ce8::SetVisible) {
    check(host==pending && value && !shown,"F11 retains a single live page");
    shown = true;
    check(GetWindowRect(window,&original)!=0,"original frame");
    dispatchKey('I',true);
    dispatchKey('0',true);
  } else if (action==ce8::Zoom) {
    check(host==pending && value==100 && IsWindowVisible(host),"visible page at each step");
    HWND panel = GetDlgItem(window,Panel);
    HWND address = GetDlgItem(window,Address);
    check(panel && address,"shell controls");
    RECT frame = {}, page = {};
    GetWindowRect(window,&frame);
    GetWindowRect(host,&page);
    if (phase==0) {
      check(IsWindowVisible(panel) && IsWindowVisible(address),"panel before F11");
      check(page.left>frame.left,"panel reserves page space");
    } else if (phase==1) {
      MONITORINFO monitor = {sizeof(monitor)};
      check(GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor)!=0,
            "monitor bounds");
      check(!IsWindowVisible(panel) && !IsWindowVisible(address),"F11 hides controls");
      check(EqualRect(&page,&monitor.rcMonitor)!=0,"page fills the monitor");
    } else {
      check(phase==2 && IsWindowVisible(panel) && IsWindowVisible(address),"restore panel");
      check(EqualRect(&original,&frame)!=0 && page.left>frame.left,"restore frame and page");
      PostMessageW(window,WM_CLOSE,0,0);
      return;
    }
    ++phase;
    dispatchKey(VK_F11);
    dispatchKey('0',true);
  } else if (action==ce8::ClosePage) {
    check(++closeCount==1 && host==pending && IsWindow(host),"close restored page");
    callbacks->notify(callbacks->context,ce8::Closed,host,0,nullptr,nullptr);
  } else if (action==ce8::Quit) {
    check(phase==2 && closeCount==1 && !IsWindow(pending),"F11 test clean exit");
    SetEvent(created);
  }
}
void SubmitRetry(ce8::Action action, HWND host, int value, const wchar_t* text) {
  if (action==ce8::Create) {
    check(IsWindow(host) && phase<2,"valid retry host");
    if (phase++==0) {
      pending = host;
      callbacks->notify(callbacks->context,ce8::CreateFailed,host,0,nullptr,nullptr);
      PostMessageW(window,WM_COMMAND,Refresh,0);
    } else {
      check(pending==host,"retry uses original tab");
      HWND edit = GetDlgItem(window,Address);
      check(std::wstring(text)==L"https://www.example.com/","retry preserves address");
      for (auto url : {L"https://first.example/",L"https://final.example/"}) {
        SetWindowTextW(edit,url);
        SendMessageW(window,WM_COMMAND,Go,0);
      }
      callbacks->notify(callbacks->context,ce8::Created,host,0,nullptr,nullptr);
    }
  } else if (action==ce8::SetVisible) {
    check(host==pending && value && !shown,"retry made visible once");
    shown = true;
  } else if (action==ce8::Navigate) {
    check(host==pending && phase++==2 && std::wstring(text)==L"https://final.example/",
          "only latest pending navigation replayed");
    callbacks->notify(callbacks->context,ce8::Closed,host,0,nullptr,nullptr);
  } else if (action==ce8::ClosePage) {
    check(false,"no explicit close after engine closes page");
  } else if (action==ce8::Quit) {
    check(phase==3 && shown && !IsWindow(pending),"retry and self-close release host");
    SetEvent(created);
  }
}
void SubmitBackgroundClose(ce8::Action action, HWND host, int value) {
  // Exercise both index changes: close a tab before and after the active one.
  bool foreground = testCase==10;
  HWND active = foreground ? second : pending;
  HWND background = foreground ? pending : second;
  if (action==ce8::Create) {
    check(!second && IsWindow(host),"two page hosts");
    if (!pending) pending = host;
    else second = host;
    callbacks->notify(callbacks->context,ce8::Created,host,0,nullptr,nullptr);
    if (!second) {
      callbacks->notify(callbacks->context,ce8::Popup,host,foreground,
                        L"https://second.example/",nullptr);
    } else {
      PostMessageW(window,WM_COMMAND,FocusAddress,0);
      PostMessageW(window,WM_COMMAND,ZoomReset,0);
    }
  } else if (action==ce8::Zoom) {
    if (host==background) return;  // SetZoom broadcasts to every live tab.
    check(host==active && value==100 && IsWindowVisible(host),"same active page");
    HWND edit = GetDlgItem(window,Address);
    const wchar_t* draft = L"https://draft.example/unfinished";
    if (phase++==0) {
      check(GetFocus()==edit && !IsWindowVisible(background),"editing in the active tab");
      SetWindowTextW(edit,draft);
      SendMessageW(edit,EM_SETSEL,8,13);
      callbacks->notify(callbacks->context,ce8::Closed,background,0,nullptr,nullptr);
      PostMessageW(window,WM_COMMAND,ZoomReset,0);
    } else {
      wchar_t text[64] = {};
      GetWindowTextW(edit,text,64);
      check(!IsWindow(background) && std::wstring(text)==draft,"background close preserves draft");
      check(GetFocus()==edit && SendMessageW(edit,EM_GETSEL,0,0)==MAKELONG(8,13),
            "background close preserves edit focus and selection");
      check(!ce8::CanFocusPage(host),"late focus cannot interrupt typing");
      SetFocus(window);
      check(ce8::CanFocusPage(host),"frame can hand focus back to its page");
      PostMessageW(window,WM_CLOSE,0,0);
    }
  } else if (action==ce8::ClosePage) {
    check(++closeCount==1 && host==active,"only the remaining page needs closing");
    callbacks->notify(callbacks->context,ce8::Closed,host,0,nullptr,nullptr);
  } else if (action==ce8::Quit) {
    check(phase==2 && closeCount==1 && !IsWindow(active),"background close clean exit");
    SetEvent(created);
  }
}
int Run(HINSTANCE, const ce8::Host* host) {
  callbacks = host;
  check(WaitForSingleObject(releaseEngine,5000)==WAIT_OBJECT_0,"responsive while starting");
  int flags = testCase>=4 ? ce8::ExplicitClose | ce8::TrackVisibility : 0;
  host->notify(host->context,ce8::Ready,nullptr,flags,L"test",nullptr);
  check(WaitForSingleObject(created,5000)==WAIT_OBJECT_0,"quit delivered");
  return 0;
}
void Submit(ce8::Action action, HWND host, int value, const wchar_t* text) {
  if (testCase==10 || testCase==11) return SubmitBackgroundClose(action,host,value);
  if (testCase==8) return SubmitFullscreen(action,host,value);
  if (testCase==9) return SubmitRetry(action,host,value,text);
  if (testCase==7) {
    if (action==ce8::Create) {
      check(!second && IsWindow(host),"distinct tab hosts");
      if (!pending) pending = host;
      else {
        second = host;
        check(second!=pending && std::wstring(text)==L"about:blank","blank second tab");
      }
      callbacks->notify(callbacks->context,ce8::Created,host,0,nullptr,nullptr);
      if (second) PostMessageW(window,WM_COMMAND,CloseTabCmd,0);
    } else if (action==ce8::SetVisible) {
      check(host==pending && shown!=!!value,"background tab hidden, blank page uses overlay");
      shown = !!value;
      if (shown && !second) PostMessageW(window,WM_COMMAND,NewTab,0);
      else if (shown) PostMessageW(window,WM_CLOSE,0,0);
    } else if (action==ce8::ClosePage) {
      check(IsWindow(host) && host==(closeCount==0?second:pending),"close in tab order");
      if (++closeCount==1) check(IsWindow(pending),"other tab still alive");
      callbacks->notify(callbacks->context,ce8::Closed,host,0,nullptr,nullptr);
    } else if (action==ce8::Quit) {
      check(closeCount==2 && !IsWindow(second) && !IsWindow(pending),"both tabs released");
      SetEvent(created);
    }
    return;
  }
  if (testCase>=4) {
    if (action==ce8::Create) {
      check(!pending && IsWindow(host),"create with a valid host");
      pending = host;
      // Queue WM_CLOSE either before or after the asynchronous create result.
      if (testCase!=4) PostMessageW(window,WM_CLOSE,0,0);
      callbacks->notify(callbacks->context,testCase==6 ? ce8::CreateFailed : ce8::Created,
                        host,0,nullptr,nullptr);
      if (testCase==4) PostMessageW(window,WM_CLOSE,0,0);
    } else if (action==ce8::SetVisible) {
      check(testCase==4 && host==pending && value && !shown,"show only a live page");
      shown = true;
    } else if (action==ce8::ClosePage) {
      check(++closeCount==1 && host==pending && IsWindow(host),"retain host until Closed");
      check(!IsWindowVisible(host),"retiring host hidden");
      callbacks->notify(callbacks->context,ce8::Closed,host,0,nullptr,nullptr);
    } else if (action==ce8::Quit) {
      check(pending && !IsWindow(pending),"release host before quit");
      check(closeCount==(testCase==6 ? 0 : 1),"close exactly once on successful create");
      check(shown==(testCase==4),"visibility while creating");
      SetEvent(created);
    }
    return;
  }
  if (action==ce8::Create) {
    check(testCase==1 && ++count==1,"closed tabs are never submitted");
    check(std::wstring(text)==L"https://last.example/","only final navigation submitted");
    callbacks->notify(callbacks->context,ce8::Created,host,0,nullptr,nullptr);
    callbacks->notify(callbacks->context,ce8::Closed,host,0,nullptr,nullptr);
  } else if (action==ce8::Quit) SetEvent(created);
}
}
const ce8::Engine* LoadEngine() {
  // The developer can have CE8 open on the same desktop as this test.
  HWND h = nullptr;
  EnumThreadWindows(frameThread,FindTestFrame,reinterpret_cast<LPARAM>(&h));
  window = h;
  DWORD pid=0;
  GetWindowThreadProcessId(h,&pid);
  check(h && pid==GetCurrentProcessId() && IsWindowVisible(h),"own visible shell before load");
  HWND edit = GetDlgItem(h,Address);
  check(edit && IsWindowVisible(edit) && !GetUpdateRect(edit,nullptr,FALSE),"painted address bar");
  if (testCase==3) {
    PostMessageW(h,WM_COMMAND,NewTab,0);
    PostMessageW(h,WM_CLOSE,0,0);
    SetLastError(ERROR_MOD_NOT_FOUND);
    return nullptr;
  }
  if (testCase==1) {
    SendMessageW(h,WM_COMMAND,NewTab,0);
    SendMessageW(h,WM_COMMAND,CloseTabCmd,0);
    for (auto url : {L"https://first.example/",L"https://last.example/"}) {
      SetWindowTextW(edit,url);
      SendMessageW(h,WM_COMMAND,Go,0);
    }
  } else if (testCase==2) SendMessageW(h,WM_CLOSE,0,0);
  SetEvent(releaseEngine);
  static const ce8::Engine engine = {Run,Submit};
  return &engine;
}
int main() {
  const ce8::Engine no_run = {nullptr, Submit};
  const ce8::Engine no_submit = {Run, nullptr};
  const ce8::Engine valid = {Run, Submit};
  check(!ce8::IsValidEngine(nullptr) && !ce8::IsValidEngine(&no_run) &&
        !ce8::IsValidEngine(&no_submit) && ce8::IsValidEngine(&valid),
        "require both V1 entry points before starting the engine");
  frameThread = GetCurrentThreadId();
  releaseEngine=CreateEventW(nullptr,FALSE,FALSE,nullptr);
  created=CreateEventW(nullptr,FALSE,FALSE,nullptr);
  for (int i=1;i<=11;++i) {
    pending = second = nullptr;
    closeCount = phase = 0;
    shown = false;
    testCase=i;
    Shell shell(GetModuleHandleW(nullptr));
    check(shell.Run(SW_SHOWNOACTIVATE)==0,"shell run");
    if (i==1) check(count==1,"exactly one engine tab");
    printf("PASS startup %d\n",i);
    // A WM_QUIT posted during a synchronous message is consumed by Run.
  }
  CloseHandle(created);
  CloseHandle(releaseEngine);
}
