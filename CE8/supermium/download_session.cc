#include "download_session.h"

#include <objbase.h>
#include <process.h>

#include <utility>

namespace ce8 {
bool DownloadSession::Show(std::wstring home, DownloadRequest request,
                           DownloadDialog::ChoosePath picker, bool visible) {
  if (window())
    return false;
  home_ = std::move(home);
  request_ = std::move(request);
  progress_.total = request_.bytes;
  return dialog_.Show(request_.name, request_.type, request_.origin, request_.bytes,
      [this](DownloadDialog::Command cmd, const std::wstring& path) {
        command_ = cmd;
        path_ = path;
      }, std::move(picker), visible);
}

bool DownloadSession::Tick() {
  if (!window())
    return false;
  if (command_) {
    auto cmd = *command_;
    command_.reset();
    if (cmd == DownloadDialog::Dismiss || (cmd == DownloadDialog::Cancel && !started_))
      return false;
    if (cmd == DownloadDialog::Save) {
      started_ = worker_.Start(home_, request_.url, path_, request_.bytes, request_.etag);
      request_ = {};
      path_.clear();
      if (!started_) {
        progress_.state = Transfer::Blocked;
        dialog_.Update(progress_);
      }
    } else if (started_) {
      // A control write may race the final DONE. Read the pipe to decide.
      worker_.Control(cmd);
    }
  }
  if (started_ && worker_.Poll(progress_)) {
    if (progress_.state == Transfer::Cancelled)
      return false;
    dialog_.Update(progress_);
  }
  return true;
}

DownloadWindow::~DownloadWindow() {
  Stop();
  if (thread_) {
    WaitForSingleObject(thread_, INFINITE);
    CloseHandle(thread_);
  }
}

bool DownloadWindow::Start(std::wstring home, DownloadRequest request,
                           DownloadDialog::ChoosePath picker, bool visible) {
  if (thread_ || stopping_)
    return false;
  home_ = std::move(home);
  request_ = std::move(request);
  picker_ = std::move(picker);
  visible_ = visible;
  thread_ = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, Run, this, 0, nullptr));
  return thread_ != nullptr;
}

bool DownloadWindow::finished() const {
  return thread_ && WaitForSingleObject(thread_, 0) == WAIT_OBJECT_0;
}

unsigned __stdcall DownloadWindow::Run(void* context) {
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
    return 1;
  static_cast<DownloadWindow*>(context)->Pump();
  CoUninitialize();
  return 0;
}

void DownloadWindow::Pump() {
  DownloadSession session;
  if (stopping_ || !session.Show(std::move(home_), std::move(request_), std::move(picker_),
                                 visible_) || !session.WatchShutdown(stopping_))
    return;
  window_ = session.window();
  while (!stopping_) {
    MSG msg;
    for (int n = 0; n < 64 && !stopping_ && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++n) {
      if (msg.message == WM_QUIT) {
        Stop();
        break;
      }
      if (!IsDialogMessageW(session.window(), &msg)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    }
    if (stopping_ || !session.Tick())
      break;
    MsgWaitForMultipleObjectsEx(0, nullptr, 75, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
  }
  window_ = nullptr;
}
}  // namespace ce8
