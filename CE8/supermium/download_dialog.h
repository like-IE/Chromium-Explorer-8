#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ce8 {

// Values are snapshots. The dialog never retains a DownloadItem or the URL.
struct Transfer {
  struct Range {
    int64_t offset;
    int64_t bytes;
  };
  enum State { Running, Paused, Interrupted, Complete, Blocked, Cancelled };
  State state = Running;
  int64_t received = 0;
  int64_t total = 0;
  int64_t speed = 0;
  int64_t seconds = -1;
  bool resumable = false;
  bool parallel = false;
  std::vector<Range> ranges;
};

class DownloadDialog {
 public:
  enum Command { Save, Pause, Resume, Cancel, Dismiss };
  using Dispatch = std::function<void(Command, const std::wstring&)>;
  using ChoosePath = std::function<std::wstring(HWND, const std::wstring&)>;

  DownloadDialog() = default;
  DownloadDialog(const DownloadDialog&) = delete;
  DownloadDialog& operator=(const DownloadDialog&) = delete;
  ~DownloadDialog();

  // Dispatch queues the action on the engine thread after the current
  // window procedure returns. Only a user-approved path may start a save.
  bool Show(std::wstring name, std::wstring type, std::wstring origin,
            int64_t bytes, Dispatch dispatch, ChoosePath picker, bool visible);
  // The owning STA keeps the flag alive until the window has been destroyed.
  bool WatchShutdown(const std::atomic<bool>& stopping);
  void Update(Transfer transfer);
  HWND window() const { return window_; }

 private:
  static INT_PTR CALLBACK Procedure(HWND, UINT, WPARAM, LPARAM);
  void Initialize();
  void Layout();
  void Click(int id);
  void DrawRanges(const DRAWITEMSTRUCT& item) const;
  void Send(Command command, const std::wstring& path = L"");
  int Px(int logical) const { return MulDiv(logical, dpi_, 96); }

  // The standalone Win32 dialog test also builds this class without Chromium.
  // Keep the borrowed flag optional for sessions with no STA shutdown watcher.
  bool Stopping() const { return stopping_ && stopping_->get().load(); }
  std::optional<std::reference_wrapper<const std::atomic<bool>>> stopping_;
  HWND window_ = nullptr;
  HFONT font_ = nullptr;
  int dpi_ = 96;
  int height_ = 0;
  bool choosing_ = true;
  bool expanded_ = false;
  bool busy_ = false;
  std::optional<Command> pending_;
  bool open_after_ = false;
  bool marquee_ = false;
  std::wstring name_, type_, origin_, path_;
  Dispatch dispatch_;
  ChoosePath picker_;
  Transfer transfer_;
};

}  // namespace ce8
