#pragma once

#include "download_dialog.h"

namespace ce8 {
// The only pipe peer is the private, pinned worker shipped next to cexplore.
class AbdmProcess {
 public:
  AbdmProcess() = default;
  ~AbdmProcess();
  AbdmProcess(const AbdmProcess&) = delete;
  AbdmProcess& operator=(const AbdmProcess&) = delete;

  bool Start(const std::wstring& home, const std::string& url,
             const std::wstring& path, int64_t expected, const std::string& etag);
  bool Control(DownloadDialog::Command command);
  bool Poll(Transfer& progress);
  // Keep the pipe reply separate from the OS wait result. A worker can
  // publish a final record before the JVM exits, or exit without a reply.
  enum class Reply { None, Done, Cancelled, Error, Disconnected };
  struct Exit {
    Reply reply = Reply::None;
    DWORD wait = WAIT_FAILED;
    DWORD code = STILL_ACTIVE;
  };
  Exit Shutdown();
  bool finished() const { return exit_.reply != Reply::None; }

 private:
  bool Write(const std::string& message);
  bool Parse(const std::string& line, Transfer& progress);
  HANDLE process_ = nullptr;
  HANDLE input_ = nullptr;
  HANDLE output_ = nullptr;
  std::string buffer_;
  Exit exit_;
};
}  // namespace ce8
