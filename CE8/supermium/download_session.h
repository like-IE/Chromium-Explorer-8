#pragma once

#include "abdm_process.h"

namespace ce8 {
// A value snapshot taken before the Chromium download is cancelled.
struct DownloadRequest {
  std::string url;
  std::wstring name;
  std::wstring type;
  std::wstring origin;
  int64_t bytes = 0;
  std::string etag;
};

// Owned on the download UI thread. Run Tick outside the dialog procedure
// so a Close or an auto-dismiss cannot destroy the handling window mid-call.
class DownloadSession {
 public:
  bool Show(std::wstring home, DownloadRequest request,
            DownloadDialog::ChoosePath picker = {}, bool visible = true);
  bool Tick();  // False when the owner should release the session.
  AbdmProcess::Exit Shutdown() { return worker_.Shutdown(); }
  bool WatchShutdown(const std::atomic<bool>& stop) { return dialog_.WatchShutdown(stop); }
  HWND window() const { return dialog_.window(); }
  const Transfer& progress() const { return progress_; }

 private:
  DownloadDialog dialog_;
  AbdmProcess worker_;
  std::wstring home_, path_;
  DownloadRequest request_;
  Transfer progress_;
  std::optional<DownloadDialog::Command> command_;
  bool started_ = false;
};

// One STA per download. Neither a modal dialog nor waiting for a worker
// should stall Chromium's UI thread or another download's progress.
class DownloadWindow {
 public:
  DownloadWindow() = default;
  ~DownloadWindow();
  DownloadWindow(const DownloadWindow&) = delete;
  DownloadWindow& operator=(const DownloadWindow&) = delete;

  bool Start(std::wstring home, DownloadRequest request,
             DownloadDialog::ChoosePath picker = {}, bool visible = true);
  void Stop() { stopping_ = true; }
  bool finished() const;
  HWND window() const { return window_.load(); }

 private:
  static unsigned __stdcall Run(void* context);
  void Pump();
  HANDLE thread_ = nullptr;
  std::atomic<bool> stopping_{false};
  std::atomic<HWND> window_{nullptr};
  std::wstring home_;
  DownloadRequest request_;
  DownloadDialog::ChoosePath picker_;
  bool visible_ = true;
};
}  // namespace ce8
