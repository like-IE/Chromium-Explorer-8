#include "engine.h"
#include "include/cef_app.h"
#include "include/cef_browser_process_handler.h"
#include "include/cef_client.h"
#include "include/cef_task.h"
#include <cmath>
#include <map>
#include <string>

using namespace ce8;
namespace {
struct App : CefApp, CefBrowserProcessHandler {
  void OnBeforeCommandLineProcessing(const CefString&, CefRefPtr<CefCommandLine> cmd) override {
    if (!cmd->HasSwitch("disable-gpu")) cmd->AppendSwitch("disable-gpu");
  }
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
  IMPLEMENT_REFCOUNTING(App);
};

class Client : public CefClient, public CefLifeSpanHandler, public CefLoadHandler,
               public CefDisplayHandler, public CefKeyboardHandler {
 public:
  explicit Client(const Host& host) : host_(host) {}
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  void OnAfterCreated(CefRefPtr<CefBrowser> b) override {
    HWND parent = GetParent(b->GetHost()->GetWindowHandle());
    pages_[parent] = b;
    parents_[b->GetIdentifier()] = parent;
    Emit(Created,b);
  }
  void OnBeforeClose(CefRefPtr<CefBrowser> b) override {
    auto i = parents_.find(b->GetIdentifier());
    if (i==parents_.end()) return;
    HWND parent = i->second;
    pages_.erase(parent);
    parents_.erase(i);
    host_.notify(host_.context,Closed,parent,0,nullptr,nullptr);
  }
  void OnTitleChange(CefRefPtr<CefBrowser> b, const CefString& s) override {
    Emit(TitleChanged,b,0,s.ToWString());
  }
  void OnAddressChange(CefRefPtr<CefBrowser> b, CefRefPtr<CefFrame> f, const CefString& s) override {
    if (f->IsMain()) Emit(UrlChanged,b,0,s.ToWString());
  }
  void OnLoadingStateChange(CefRefPtr<CefBrowser> b, bool busy, bool back, bool forward) override {
    Emit(Loading,b,(busy?1:0)|(back?2:0)|(forward?4:0));
  }
  void OnLoadingProgressChange(CefRefPtr<CefBrowser> b, double p) override {
    Emit(Progress,b,int(p*100));
  }
  void OnStatusMessage(CefRefPtr<CefBrowser> b, const CefString& s) override {
    Emit(LinkHover,b,0,s.ToWString());
  }
  void OnLoadError(CefRefPtr<CefBrowser> b, CefRefPtr<CefFrame> f, ErrorCode err,
                   const CefString& text, const CefString& failed) override {
    if (f->IsMain() && err!=ERR_ABORTED) Emit(LoadFailed,b,0,failed.ToWString(),text.ToWString());
  }
  bool OnBeforePopup(CefRefPtr<CefBrowser> b, CefRefPtr<CefFrame>, const CefString& target,
                     const CefString&, WindowOpenDisposition where, bool gesture,
                     const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&,
                     CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override {
    auto s = target.ToWString();
    if (gesture && (s.find(L"https://")==0 || s.find(L"http://")==0))
      Emit(Popup,b,where!=CEF_WOD_NEW_BACKGROUND_TAB,s);
    return true;
  }
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> b, const CefKeyEvent& key, CefEventHandle, bool*) override {
    int cmd = 0;
    if (key.type==KEYEVENT_RAWKEYDOWN || key.type==KEYEVENT_KEYDOWN) {
      altOnly_ = key.windows_key_code==VK_MENU;
      if (!altOnly_) cmd = host_.shortcut(key.windows_key_code,!!(key.modifiers&EVENTFLAG_CONTROL_DOWN),
          !!(key.modifiers&EVENTFLAG_SHIFT_DOWN),!!(key.modifiers&EVENTFLAG_ALT_DOWN));
    } else if (key.type==KEYEVENT_KEYUP && key.windows_key_code==VK_MENU && altOnly_) {
      altOnly_ = false;
      cmd = host_.shortcut(VK_F10,false,false,false);
    }
    if (cmd) Emit(Shortcut,b,cmd);
    return cmd!=0;
  }
  void Execute(Action cmd, HWND hwnd, int arg, const std::wstring& text) {
    if (cmd==Quit) { CefQuitMessageLoop(); return; }
    if (cmd==Create) {
      RECT r = {};
      GetClientRect(hwnd,&r);
      CefWindowInfo info;
      info.SetAsChild(hwnd,CefRect(0,0,r.right,r.bottom));
      CefBrowserSettings settings;
      if (!CefBrowserHost::CreateBrowser(info,this,text,settings,nullptr,nullptr))
        host_.notify(host_.context,CreateFailed,hwnd,0,nullptr,nullptr);
      return;
    }
    auto it = pages_.find(hwnd);
    if (it==pages_.end()) return;
    auto b = it->second;
    auto h = b->GetHost();
    switch (cmd) {
      case Navigate: b->GetMainFrame()->LoadURL(text); break;
      case Focus: h->SetFocus(true); break;
      case Back: b->GoBack(); break;
      case Forward: b->GoForward(); break;
      case Refresh: b->Reload(); break;
      case Stop: b->StopLoad(); break;
      case Zoom: h->SetZoomLevel(std::log(arg/100.0)/std::log(1.2)); break;
      case Find: h->Find(text,!!(arg&1),false,!!(arg&2)); break;
      case StopFind: h->StopFinding(true); break;
      case Print: h->Print(); break;
      case Source: b->GetMainFrame()->ViewSource(); break;
      default: {
        auto frame = b->GetFocusedFrame();
        if (!frame) return;
        if (cmd==Undo) frame->Undo();
        if (cmd==Copy) frame->Copy();
        if (cmd==Cut) frame->Cut();
        if (cmd==Paste) frame->Paste();
        if (cmd==SelectAll) frame->SelectAll();
      }
    }
  }
 private:
  void Emit(EventType type, CefRefPtr<CefBrowser> b, int arg=0,
            const std::wstring& text=L"", const std::wstring& extra=L"") {
    auto it = parents_.find(b->GetIdentifier());
    if (it!=parents_.end()) host_.notify(host_.context,type,it->second,arg,text.c_str(),extra.c_str());
  }
  Host host_;
  bool altOnly_ = false;
  std::map<HWND,CefRefPtr<CefBrowser>> pages_;
  std::map<int,HWND> parents_;
  IMPLEMENT_REFCOUNTING(Client);
};

Client* client = nullptr; // accessed only on CEF's UI thread
struct Task : CefTask {
  Action action;
  HWND hwnd;
  int value;
  std::wstring text;
  Task(Action a, HWND h, int v, const wchar_t* s) : action(a), hwnd(h), value(v), text(s) {}
  void Execute() override { client->Execute(action,hwnd,value,text); }
  IMPLEMENT_REFCOUNTING(Task);
};
void Submit(Action action, HWND hwnd, int value, const wchar_t* text) {
  CefPostTask(TID_UI,new Task(action,hwnd,value,text));
}

int Run(HINSTANCE instance, const Host* host) {
  CefMainArgs args(instance);
  int code = CefExecuteProcess(args,nullptr,nullptr);
  if (code>=0 || !host) return code;
  CefSettings settings;
  settings.no_sandbox = true;
  settings.log_severity = LOGSEVERITY_WARNING;
  CefString(&settings.cache_path) = std::wstring(host->directory)+L"\\cache";
  CefRefPtr<App> app = new App();
  if (!CefInitialize(args,settings,app,nullptr)) return 1;
  CefRefPtr<Client> owner = new Client(*host);
  client = owner.get();
  host->notify(host->context,Ready,nullptr,0,L"CEF 119.4.7 / Chromium 119.0.6045.199",nullptr);
  CefRunMessageLoop();
  client = nullptr;
  owner = nullptr;
  CefShutdown();
  return 0;
}
}  // namespace

extern "C" __declspec(dllexport) const Engine* CE8_GetEngineV1() {
  static const Engine api = {Run,Submit};
  return &api;
}
