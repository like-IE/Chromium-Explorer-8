#include "ce8/download_delegate.h"

#include <optional>

#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/download_item_utils.h"
#include "content/public/browser/web_contents.h"
#include "net/base/filename_util.h"
#include "net/http/http_response_headers.h"
#include "url/origin.h"

namespace ce8 {
namespace {
std::optional<DownloadRequest> Snapshot(download::DownloadItem* item) {
  auto* contents = content::DownloadItemUtils::GetWebContents(item);
  if (!contents || contents->GetVisibility() != content::Visibility::VISIBLE ||
      item->GetState() != download::DownloadItem::IN_PROGRESS ||
      !item->HasUserGesture() || item->IsTransient() || item->IsTemporary() ||
      item->IsSavePackageDownload() || item->IsDangerous() || item->IsInsecure() ||
      item->GetLastReason() != download::DOWNLOAD_INTERRUPT_REASON_NONE ||
      !item->GetForcedFilePath().empty() || item->GetUploadedBytes() > 0)
    return std::nullopt;

  const auto& page = contents->GetLastCommittedURL();
  const auto& initiator = item->GetRequestInitiator();
  if (!page.SchemeIsHTTPOrHTTPS() || (initiator && !initiator->IsSameOriginWith(page)) ||
      item->GetUrlChain().empty())
    return std::nullopt;
  bool secure = page.SchemeIsCryptographic();
  for (const GURL& link : item->GetUrlChain()) {
    if (!link.is_valid() || !link.SchemeIsHTTPOrHTTPS() || link.has_username() ||
        link.has_password() || (secure && !link.SchemeIsCryptographic()))
      return std::nullopt;
    secure = link.SchemeIsCryptographic();
  }
  auto headers = item->GetResponseHeaders();
  if (!headers || headers->response_code() != 200 || headers->HasHeader("Content-Encoding"))
    return std::nullopt;

  const auto url = item->GetURL().GetWithoutRef();
  auto name = net::GenerateFileName(url, item->GetContentDisposition(), "",
                                    item->GetSuggestedFilename(), item->GetMimeType(), "download");
  std::string etag = item->GetETag();
  if (etag.size() < 2 || etag.front() != '"' || etag.back() != '"')
    etag.clear();
  return DownloadRequest{url.spec(), name.BaseName().value(), base::UTF8ToWide(item->GetMimeType()),
                         base::UTF8ToWide(url::Origin::Create(url).Serialize()),
                         item->GetTotalBytes(), std::move(etag)};
}
}  // namespace

bool DownloadDelegate::DetermineDownloadTarget(download::DownloadItem* item,
                                               download::DownloadTargetCallback* callback) {
  auto request = Snapshot(item);
  auto weak = weak_.GetWeakPtr();
  // Chromium cancels its own transfer on an empty path. The callback can
  // invalidate both the item and the delegate. Retain only the value snapshot.
  std::move(*callback).Run(download::DownloadTargetInfo());
  if (!weak || !request)
    return true;
  auto session = std::make_unique<DownloadWindow>();
  if (session->Start(home_, std::move(*request))) {
    sessions_.push_back(std::move(session));
    if (!timer_.IsRunning())
      timer_.Start(FROM_HERE, base::Seconds(1), this, &DownloadDelegate::Tick);
  }
  return true;
}

void DownloadDelegate::GetSaveDir(content::BrowserContext* context, base::FilePath*,
                                   base::FilePath* downloads) {
  // Chromium opens a temporary file before DetermineDownloadTarget. Prefer
  // the existing CE8 profile directory. The user destination belongs to ABDM.
  *downloads = context->GetPath();
}

void DownloadDelegate::Tick() {
  sessions_.remove_if([](const auto& session) { return session->finished(); });
  if (sessions_.empty())
    timer_.Stop();
}

void DownloadDelegate::Shutdown() {
  weak_.InvalidateWeakPtrs();
  timer_.Stop();
  for (auto& session : sessions_)
    session->Stop();
  sessions_.clear();
  content::ShellDownloadManagerDelegate::Shutdown();
}
}  // namespace ce8
