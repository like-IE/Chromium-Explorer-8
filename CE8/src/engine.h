#pragma once
#include <windows.h>

// Keep the boundary free of C++ library types. MSVC and Chromium's clang/libc++
// build use different runtimes. The receiver copies text before returning.
namespace ce8 {
// A reparented page and its frame share a Windows input queue. A queued
// focus request may target the frame or its own page, never another control.
inline bool CanFocusPage(HWND host) {
  HWND focus = ::GetFocus();
  return !focus || focus==GetAncestor(host,GA_ROOT) || focus==host || IsChild(host,focus);
}

enum EventType {
  Ready, Ended, Created, Closed, TitleChanged, UrlChanged, Loading, Progress,
  LinkHover, LoadFailed, Popup, Shortcut, CreateFailed, PageMenu
};
// Ready.value is a capability mask. Zero retains the original V1 behavior
// where destroying the parent HWND tears down the browser (CEF).
enum Capability { ExplicitClose = 1, TrackVisibility = 2 };
enum Action {
  Create, Navigate, Focus, Back, Forward, Refresh, Stop, Zoom, Find, StopFind,
  Print, Source, Undo, Cut, Copy, Paste, SelectAll, Quit,
  // Append only. An engine advertising ExplicitClose must acknowledge each
  // created page with Closed after releasing its child window on its UI thread.
  ClosePage, SetVisible
};
using Notify = void (*)(void*, EventType, HWND, int, const wchar_t*, const wchar_t*);
using Key = int (*)(int, bool, bool, bool);
struct Host {
  void* context;
  Notify notify;
  Key shortcut;
  const wchar_t* directory;
};
struct Engine {
  // run() owns the engine thread. submit() queues work there after Ready.
  int (*run)(HINSTANCE, const Host*);
  void (*submit)(Action, HWND, int, const wchar_t*);
};
using GetEngine = const Engine* (*)();
}  // namespace ce8
