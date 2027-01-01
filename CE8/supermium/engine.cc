#include "ce8/page.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <utility>

#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/no_destructor.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_runner.h"
#include "base/win/win_util.h"
#include "ce8/permissions.h"
#include "ce8/sandbox_startup.h"
#include "content/public/app/content_main.h"
#include "content/public/common/content_switches.h"
#include "content/shell/app/shell_main_delegate.h"
#include "content/shell/browser/shell.h"
#include "content/shell/browser/shell_browser_main_parts.h"
#include "content/shell/browser/shell_content_browser_client.h"
#include "content/shell/browser/shell_platform_delegate.h"
#include "content/shell/common/shell_switches.h"
#include "net/base/net_module.h"
#include "net/grit/net_resources.h"
#include "sandbox/policy/sandbox_type.h"
#include "sandbox/win/src/sandbox_types.h"
#include "ui/base/resource/resource_bundle.h"

namespace ce8 {
namespace {
class MainParts;
MainParts* active = nullptr;  // Chromium UI thread only.

// The window thread must never touch a WebContents or retain the pointer to
// text passed across the DLL boundary. Unpublish before browser teardown.
struct Queue {
  std::mutex lock;
  scoped_refptr<base::SingleThreadTaskRunner> runner;
};
Queue& Commands() {
  static base::NoDestructor<Queue> queue;
  return *queue;
}

// Only the Win32 frame owns the CE8 lifetime. Auxiliary content_shell
// windows are not CE8 tabs and closing one must not tear down ContentMain.
class PlatformDelegate final : public content::ShellPlatformDelegate {
 public:
  void DidCloseLastWindow() override {}
};

class MainParts final : public content::ShellBrowserMainParts {
 public:
  explicit MainParts(Host host) : host_(host) {}

  int PreMainMessageLoopRun() override {
    // Use the standard Views/Aura platform, without the example window,
    // implicit startup URL, or content_shell's ephemeral debugging server.
    const auto home = base::FilePath(host_.directory).Append(L"abdm");
    set_browser_context(new BrowserContext(false, home.value()));
    set_off_the_record_browser_context(new BrowserContext(true, home.value()));
    browser_context()->GetOriginTrialsControllerDelegate();
    off_the_record_browser_context()->GetOriginTrialsControllerDelegate();
    content::Shell::Initialize(std::make_unique<PlatformDelegate>());
    net::NetModule::SetResourceProvider([](int key) -> scoped_refptr<base::RefCountedMemory> {
      if (key != IDR_DIR_HEADER_HTML) {
        return nullptr;
      }
      return ui::ResourceBundle::GetSharedInstance().LoadDataResourceBytes(key);
    });
    return 0;
  }

  void WillRunMainMessageLoop(std::unique_ptr<base::RunLoop>& loop) override {
    ShellBrowserMainParts::WillRunMainMessageLoop(loop);
    active = this;
    {
      std::lock_guard guard(Commands().lock);
      Commands().runner = base::SingleThreadTaskRunner::GetCurrentDefault();
    }
    host_.notify(host_.context, Ready, nullptr, ExplicitClose | TrackVisibility,
                 L"Supermium 144.0.7559.256 / Chromium Explorer", nullptr);
  }

  void PostMainMessageLoopRun() override {
    Disconnect();
    pages_.clear();
    content::Shell::Shutdown();
    ShellBrowserMainParts::PostMainMessageLoopRun();
  }

  void Execute(Action action, HWND parent, int value, const std::wstring& text) {
    if (action == Quit) {
      Disconnect();
      pages_.clear();
      content::Shell::Shutdown();
      return;
    }
    auto it = pages_.find(parent);
    if (action == Create) {
      if (it != pages_.end()) {
        return;
      }
      auto page = std::make_unique<Page>(host_, parent);
      if (!page->Attach(browser_context())) {
        page.reset();
        host_.notify(host_.context, CreateFailed, parent, 0, nullptr, nullptr);
        return;
      }
      auto& entry = pages_[parent];
      entry = std::move(page);
      host_.notify(host_.context, Created, parent, 0, nullptr, nullptr);
      entry->Execute(Navigate, 0, text);
    } else if (it != pages_.end()) {
      if (action == ClosePage) {
        pages_.erase(it);
        host_.notify(host_.context, Closed, parent, 0, nullptr, nullptr);
      } else {
        it->second->Execute(action, value, text);
      }
    }
  }

 private:
  void Disconnect() {
    std::lock_guard guard(Commands().lock);
    Commands().runner.reset();
    active = nullptr;
  }

  Host host_;
  std::map<HWND, std::unique_ptr<Page>> pages_;
};

class BrowserClient final : public content::ShellContentBrowserClient {
 public:
  explicit BrowserClient(Host host) : host_(host) {}

  // Requests without an owning CE8 tab (e.g. clients.openWindow) must not
  // create standalone content_shell windows outside the Win32 tab strip.
  void OpenURL(content::SiteInstance* site, const content::OpenURLParams& params,
               base::OnceCallback<void(content::WebContents*)> callback) override {
    content::ContentBrowserClient::OpenURL(site, params, std::move(callback));
  }

  std::unique_ptr<content::BrowserMainParts> CreateBrowserMainParts(bool) override {
    auto parts = std::make_unique<MainParts>(host_);
    set_browser_main_parts(parts.get());
    return parts;
  }

 private:
  Host host_;
};

class Delegate final : public content::ShellMainDelegate {
 public:
  using Init = void (*)(sandbox::SandboxInterfaceInfo*);
  Delegate(const Host* host, Init init) : host_(host ? *host : Host{}), init_(init) {}

  sandbox::SandboxInterfaceInfo* sandbox_info() { return &sandbox_info_; }

  std::optional<int> BasicStartupComplete() override {
    auto* command = base::CommandLine::ForCurrentProcess();
    if (command->HasSwitch(switches::kRunWebTests) ||
        command->HasSwitch("run-layout-test")) {
      return ERROR_INVALID_PARAMETER;
    }
    // ContentMain has parsed the process command line but has not yet called
    // Sandbox::Initialize. Use the same Windows policy as that call.
    auto needs_target = [](const base::CommandLine& line) {
      return !sandbox::policy::IsUnsandboxedSandboxType(
          sandbox::policy::SandboxTypeFromCommandLine(line));
    };
    if (!PrepareSandbox(*command, host_.notify != nullptr, sandbox_info_, needs_target, init_))
      return ERROR_INVALID_PARAMETER;
    if (host_.notify) {
      const auto profile = base::FilePath(host_.directory).Append(L"SupermiumData");
      if (!profile.IsAbsolute() || !base::CreateDirectory(profile)) {
        return ERROR_CANNOT_MAKE;
      }
      command->RemoveSwitch(switches::kContentShellUserDataDir);
      command->AppendSwitchPath(switches::kContentShellUserDataDir, profile);
    }
    return ShellMainDelegate::BasicStartupComplete();
  }

  content::ContentBrowserClient* CreateContentBrowserClient() override {
    browser_client_ = std::make_unique<BrowserClient>(host_);
    return browser_client_.get();
  }

 private:
  Host host_;
  const Init init_;
  sandbox::SandboxInterfaceInfo sandbox_info_{};
};

int Run(HINSTANCE instance, const Host* host) {
  if (host && (!host->notify || !host->shortcut || !host->directory)) {
    return ERROR_INVALID_PARAMETER;
  }
  auto init = reinterpret_cast<Delegate::Init>(GetProcAddress(instance, "CE8_InitSandboxV1"));
  if (!init) {
    // A stock CEF launcher cannot provide the statically linked sandbox.
    return ERROR_PROC_NOT_FOUND;
  }
  // ContentMain on Windows is single-use even on early startup failure.
  // Retrying a missing DLL is safe, re-entering a torn-down runner is not.
  static std::atomic_flag started = ATOMIC_FLAG_INIT;
  if (started.test_and_set()) {
    return ERROR_ALREADY_INITIALIZED;
  }
  base::win::PinUser32();
  Delegate delegate(host, init);
  content::ContentMainParams params(&delegate);
  params.instance = instance;
  params.sandbox_info = delegate.sandbox_info();
  return content::ContentMain(std::move(params));
}

void Dispatch(Action action, uintptr_t parent, int value, std::wstring text) {
  if (active) {
    active->Execute(action, reinterpret_cast<HWND>(parent), value, text);
  }
}
}  // namespace

void Submit(Action action, HWND parent, int value, const wchar_t* text) {
  std::lock_guard guard(Commands().lock);
  if (Commands().runner) {
    Commands().runner->PostTask(
        FROM_HERE, base::BindOnce(&Dispatch, action,
                                  reinterpret_cast<uintptr_t>(parent), value,
                                  std::wstring(text ? text : L"")));
  }
}
}  // namespace ce8

extern "C" __declspec(dllexport) const ce8::Engine* CE8_GetEngineV1() {
  static const ce8::Engine api = {ce8::Run, ce8::Submit};
  return &api;
}
