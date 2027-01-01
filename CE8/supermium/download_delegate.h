#pragma once

#include <list>
#include <memory>
#include <string>
#include <utility>

#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "ce8/download_session.h"
#include "content/shell/browser/shell_download_manager_delegate.h"

namespace ce8 {
class DownloadDelegate final : public content::ShellDownloadManagerDelegate {
 public:
  explicit DownloadDelegate(std::wstring home) : home_(std::move(home)) {}
  bool DetermineDownloadTarget(download::DownloadItem* item,
                               download::DownloadTargetCallback* callback) override;
  void GetSaveDir(content::BrowserContext* context, base::FilePath* website,
                  base::FilePath* downloads) override;
  void Shutdown() override;

 private:
  void Tick();
  const std::wstring home_;
  std::list<std::unique_ptr<DownloadWindow>> sessions_;
  base::RepeatingTimer timer_;
  base::WeakPtrFactory<DownloadDelegate> weak_{this};
};
}  // namespace ce8
