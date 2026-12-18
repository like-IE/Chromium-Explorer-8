// CE 8 - Chromium Explorer 8 (IE8 shell over Chromium/CEF)
// Win32 window with IE8-style chrome: menu, toolbar, address bar, status bar.
// The page area is a CEF browser hosted in a child window.

#include "shell.h"

HINSTANCE g_hInst = nullptr;

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance,
                      LPTSTR lpCmdLine, int nCmdShow) {
  g_hInst = hInstance;
  // CEF sub-process dispatch is done inside Shell::Run (it calls CefExecuteProcess).
  Shell shell(hInstance);
  return shell.Run(nCmdShow, lpCmdLine);
}
