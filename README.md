# Chromium Explorer 8

> Style like IE 8, and base is a CEF precompiled package. / 样子像是 IE8，但是浏览器内核是 CEF（Chromium）预编译包。

Chromium Explorer 8 (**CE8**) is an IE8-style browser shell running on a **precompiled CEF (Chromium Embedded Framework) package**. It recreates the classic IE8 chrome — menu bar, toolbar, address bar, favourites bar, tab strip, command bar and status bar — in native Win32, with a CEF browser for the page area.

> **项目状态公告**
>
> 此项目因某些原因，已无限期停止更新，目前我们还不知道什么时候能够继续更新。


## Features

- IE8-style native Win32 window: menu bar, toolbar, address bar, favourites bar, tab strip, command bar, status bar
- Embedded CEF (119.4.7 / Chromium 119.0.6045.199) for rendering — precompiled, no Chromium build required
- Multiple tabs: new tab, close, drag to reorder, middle-click close, right-click menu
- Address bar Enter to navigate; Back/Forward/Refresh/Stop/Home; Bing search box
- Hover-animated toolbar icons: transparent by default, coloured on hover
- Microsoft YaHei UI font
- 100% / 125% / 150% / 200% zoom

## Layout

```
CE8/
  src/            C++ sources (Win32 shell + CEF integration)
  icons/          authored Aero-style icon set (SVG source + rendered PNG)
  build.bat       compile cexplore.exe (needs VS2015 + Win8.1 SDK + UCRT)
  build_wrapper.bat  compile the CEF C++ wrapper objects (run once)
```

## Requirements

- Visual Studio 2015 (x64 tools) — or compatible MSVC
- Windows 8.1 SDK + Universal CRT headers
- CEF precompiled package: `cef_binary_119.4.7+g55e15c8+chromium-119.0.6045.199_windows64`
  (download from https://cef-builds.spotifycdn.com/ , not stored in this repo)

## Build

```bat
set CEF_DIR=C:\path\to\cef_binary_119.4.7+g55e15c8+chromium-119.0.6045.199_windows64
cd CE8
build_wrapper.bat
build.bat
```

Output: `CE8\build\cexplore.exe` (run from that folder — CEF runtime files are copied next to it).

## License

MIT — see [LICENSE](LICENSE).

The icons in `CE8/icons` are original artwork by this project.
