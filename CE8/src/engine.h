#pragma once
#include <windows.h>
#include <type_traits>

// Only the Supermium build has Chromium's pointer annotations.
#if __has_include("base/memory/raw_ptr_exclusion.h")
#include "base/memory/raw_ptr_exclusion.h"
#endif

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
  // V1 passes the shell's address unchanged to notify(). The shell joins
  // the engine thread before destruction. Keep the DLL ABI a plain void*.
#ifdef RAW_PTR_EXCLUSION
  RAW_PTR_EXCLUSION
#endif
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
// Check the V1 layout in both the MSVC and Chromium builds.
static_assert(std::is_same_v<decltype(Host::context), void*>);
static_assert(std::is_trivially_copyable_v<Host> && sizeof(Host) == 4 * sizeof(void*));
static_assert(std::is_trivially_copyable_v<Engine> && sizeof(Engine) == 2 * sizeof(void*));
using GetEngine = const Engine* (*)();
inline bool IsValidEngine(const Engine* api) {
  return api && api->run && api->submit;
}
}  // namespace ce8
