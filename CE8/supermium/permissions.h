#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/callback.h"
#include "ce8/download_delegate.h"
#include "content/public/browser/permission_controller_delegate.h"
#include "content/public/browser/permission_request_description.h"
#include "content/public/browser/permission_result.h"
#include "content/shell/browser/shell_browser_context.h"

namespace ce8 {
// Avoid content_shell's test grants. Until CE8 has a user permission UI,
// requests and status queries must agree, including those made by workers.
class Permissions final : public content::PermissionControllerDelegate {
  using Result = content::PermissionResult;
  using Request = content::PermissionRequestDescription;
  using Callback = base::OnceCallback<void(const std::vector<Result>&)>;
  using Descriptor = blink::mojom::PermissionDescriptorPtr;
  using Status = blink::mojom::PermissionStatus;

 public:
  void RequestPermissions(content::RenderFrameHost*, const Request& request,
                          Callback callback) override {
    std::move(callback).Run(
        std::vector<Result>(request.permissions.size(), Result(Status::DENIED)));
  }
  void RequestPermissionsFromCurrentDocument(content::RenderFrameHost* frame,
                                            const Request& request,
                                            Callback callback) override {
    RequestPermissions(frame, request, std::move(callback));
  }
  void ResetPermission(blink::PermissionType, const GURL&, const GURL&) override {}
  Status GetPermissionStatus(const Descriptor&, const GURL&, const GURL&) override {
    return Status::DENIED;
  }
  Result GetPermissionResultForOriginWithoutContext(
      const Descriptor&, const url::Origin&, const url::Origin&) override {
    return Result(Status::DENIED);
  }
  Result GetPermissionResultForCurrentDocument(
      const Descriptor&, content::RenderFrameHost*, bool) override {
    return Result(Status::DENIED);
  }
  Result GetPermissionResultForWorker(
      const Descriptor&, content::RenderProcessHost*, const GURL&) override {
    return Result(Status::DENIED);
  }
  Result GetPermissionResultForEmbeddedRequester(
      const Descriptor&, content::RenderFrameHost*, const url::Origin&) override {
    return Result(Status::DENIED);
  }
};

class BrowserContext final : public content::ShellBrowserContext {
 public:
  BrowserContext(bool incognito, std::wstring home)
      : ShellBrowserContext(incognito), home_(std::move(home)) {}
  content::DownloadManagerDelegate* GetDownloadManagerDelegate() override {
    if (!download_manager_delegate_) {
      download_manager_delegate_ = std::make_unique<DownloadDelegate>(home_);
      download_manager_delegate_->SetDownloadManager(GetDownloadManager());
    }
    return download_manager_delegate_.get();
  }
  content::PermissionControllerDelegate* GetPermissionControllerDelegate() override {
    if (!permission_manager_) {
      permission_manager_ = std::make_unique<Permissions>();
    }
    return permission_manager_.get();
  }

 private:
  const std::wstring home_;
};
}  // namespace ce8
