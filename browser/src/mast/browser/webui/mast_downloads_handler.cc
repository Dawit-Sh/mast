// Copyright 2026 The Mast Authors

#include "mast/browser/webui/mast_downloads_handler.h"

#include <algorithm>
#include <array>
#include <optional>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "components/download/public/common/download_interrupt_reasons.h"
#include "components/download/public/common/download_item.h"
#include "components/download/public/common/download_url_parameters.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/download_manager.h"
#include "content/public/browser/download_request_utils.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "crypto/hash.h"
#include "mast/browser/mast_blocks.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/ui/mast_downloads.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "url/gurl.h"

namespace mast {

namespace {

using download::DownloadItem;

// The page lists this many, the newest.
constexpr size_t kMostListed = 500;
// How often the page hears about downloads that changed.
constexpr base::TimeDelta kSendEvery = base::Milliseconds(300);
constexpr base::TimeDelta kWaitingEvery = base::Seconds(2);
// Longer addresses (a data: link) are cut for the page.
constexpr size_t kMostUrlBytes = 2000;

const std::string* String(const base::ListValue& args, size_t index) {
  return index < args.size() ? args[index].GetIfString() : nullptr;
}

std::string Shown(const GURL& url) {
  return url.spec().substr(0, kMostUrlBytes);
}

// The page a download came from, if it is one that can be opened again.
std::string PageOf(DownloadItem* item) {
  for (const GURL& url : {item->GetTabUrl(), item->GetReferrerUrl()}) {
    if (url.is_valid() && url.SchemeIsHTTPOrHTTPS()) {
      return Shown(url);
    }
  }
  return std::string();
}

const char* StateOf(DownloadItem* item, const DownloadNote& note) {
  if (note.care == DownloadCare::kQueued) {
    return "queued";
  }
  switch (item->GetState()) {
    case DownloadItem::IN_PROGRESS:
      if (item->IsDangerous() || item->IsInsecure()) {
        return "asks";
      }
      return item->IsPaused() ? "paused" : "running";
    case DownloadItem::INTERRUPTED:
      if (note.care == DownloadCare::kRetrying) {
        return "retrying";
      }
      return item->IsPaused() ? "paused" : "stopped";
    case DownloadItem::COMPLETE:
      return "done";
    case DownloadItem::CANCELLED:
      return "cancelled";
    default:
      return "stopped";
  }
}

// SHA-256 of a file, as lower-case hex; empty if it can't be read.
std::string HashFile(const base::FilePath& path) {
  base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ |
                            base::File::FLAG_WIN_SEQUENTIAL_SCAN);
  if (!file.IsValid()) {
    return std::string();
  }
  crypto::hash::Hasher hasher(crypto::hash::kSha256);
  std::vector<uint8_t> buffer(1 << 20);
  while (true) {
    const std::optional<size_t> read = file.ReadAtCurrentPos(buffer);
    if (!read) {
      return std::string();
    }
    if (*read == 0) {
      break;
    }
    hasher.Update(base::span(buffer).first(*read));
  }
  std::array<uint8_t, crypto::hash::kSha256Size> digest;
  hasher.Finish(digest);
  return base::HexEncodeLower(digest);
}

}  // namespace

MastDownloadsHandler::MastDownloadsHandler() = default;
MastDownloadsHandler::~MastDownloadsHandler() = default;

void MastDownloadsHandler::On(const char* message, Handler handler) {
  web_ui()->RegisterMessageCallback(
      message, base::BindRepeating(handler, base::Unretained(this)));
}

void MastDownloadsHandler::RegisterMessages() {
  On("downloadsGet", &MastDownloadsHandler::HandleGet);
  On("downloadPause", &MastDownloadsHandler::HandlePause);
  On("downloadResume", &MastDownloadsHandler::HandleResume);
  On("downloadCancel", &MastDownloadsHandler::HandleCancel);
  On("downloadKeep", &MastDownloadsHandler::HandleKeep);
  On("downloadRemove", &MastDownloadsHandler::HandleRemove);
  On("downloadOpen", &MastDownloadsHandler::HandleOpen);
  On("downloadShow", &MastDownloadsHandler::HandleShow);
  On("downloadAgain", &MastDownloadsHandler::HandleAgain);
  On("downloadNew", &MastDownloadsHandler::HandleNew);
  On("downloadsClear", &MastDownloadsHandler::HandleClear);
  On("downloadSet", &MastDownloadsHandler::HandleSet);
  On("downloadHash", &MastDownloadsHandler::HandleHash);
  On("downloadsFolder", &MastDownloadsHandler::HandleFolder);
}

void MastDownloadsHandler::OnJavascriptAllowed() {
  StartDownloads(profile());
  notifier_ = std::make_unique<download::AllDownloadItemNotifier>(
      profile()->GetDownloadManager(), this);
  if (PrefService* local =
          g_browser_process ? g_browser_process->local_state() : nullptr) {
    local_prefs_.Init(local);
    for (const char* pref :
         {kDownloadConnectionsPref, kDownloadMaxActivePref,
          kDownloadSpeedLimitPref, kDownloadKeepAtExitPref,
          kDownloadAutoResumePref}) {
      if (local->FindPreference(pref)) {
        local_prefs_.Add(pref,
                         base::BindRepeating(&MastDownloadsHandler::SendSettings,
                                             base::Unretained(this)));
      }
    }
  }
  waiting_timer_.Start(FROM_HERE, kWaitingEvery,
                       base::BindRepeating(&MastDownloadsHandler::SendWaiting,
                                           base::Unretained(this)));
}

void MastDownloadsHandler::OnJavascriptDisallowed() {
  notifier_.reset();
  local_prefs_.Reset();
  send_timer_.Stop();
  waiting_timer_.Stop();
  changed_.clear();
  weak_factory_.InvalidateWeakPtrs();
}

Profile* MastDownloadsHandler::profile() {
  return Profile::FromWebUI(web_ui());
}

content::DownloadManager* MastDownloadsHandler::manager() {
  return notifier_ ? notifier_->GetManager() : nullptr;
}

DownloadItem* MastDownloadsHandler::Find(const base::ListValue& args) {
  AllowJavascript();
  const std::string* id = String(args, 0);
  content::DownloadManager* downloads = manager();
  DownloadItem* item =
      id && downloads ? downloads->GetDownloadByGuid(*id) : nullptr;
  return item && IsUserDownload(item) ? item : nullptr;
}

base::DictValue MastDownloadsHandler::Settings() {
  return base::DictValue()
      .Set("connections", DownloadConnectionsSetting())
      .Set("atOnce", MaxActiveDownloads())
      .Set("limit", DownloadSpeedLimitKb())
      .Set("keep", KeepDownloadsAtExitSetting())
      .Set("resume", AutoResumeDownloads())
      .Set("folder", DownloadsFolder(profile()).AsUTF8Unsafe());
}

base::DictValue MastDownloadsHandler::Item(DownloadItem* item) {
  const DownloadNote note = NoteFor(profile(), item);
  const bool running = item->GetState() == DownloadItem::IN_PROGRESS &&
                       !item->IsPaused() && !item->AllDataSaved();

  std::string name = item->GetFileNameToReportUser().AsUTF8Unsafe();
  if (name.empty()) {
    name = item->GetURL().ExtractFileName();
  }
  base::ListValue parts;
  for (const DownloadItem::ReceivedSlice& slice : item->GetReceivedSlices()) {
    parts.Append(base::ListValue()
                     .Append(static_cast<double>(slice.offset))
                     .Append(static_cast<double>(slice.received_bytes)));
  }
  base::TimeDelta left;
  const bool has_left = running && item->TimeRemaining(&left);

  base::DictValue value;
  value.Set("id", item->GetGuid());
  value.Set("name", name);
  value.Set("path", item->GetTargetFilePath().AsUTF8Unsafe());
  value.Set("url", Shown(item->GetURL()));
  value.Set("page", PageOf(item));
  value.Set("mime", item->GetMimeType());
  value.Set("state", StateOf(item, note));
  value.Set("why", item->GetState() == DownloadItem::INTERRUPTED
                       ? download::DownloadInterruptReasonToString(
                             item->GetLastReason())
                       : std::string());
  value.Set("received", static_cast<double>(item->GetReceivedBytes()));
  value.Set("total", static_cast<double>(std::max<int64_t>(
                         0, item->GetTotalBytes())));
  value.Set("speed", running ? static_cast<double>(item->CurrentSpeed()) : 0.0);
  value.Set("left", has_left ? left.InSecondsF() : -1.0);
  value.Set("parts", std::move(parts));
  value.Set("started", item->GetStartTime().InMillisecondsFSinceUnixEpoch());
  value.Set("ended", item->GetEndTime().is_null()
                         ? 0.0
                         : item->GetEndTime().InMillisecondsFSinceUnixEpoch());
  value.Set("canResume", item->CanResume());
  value.Set("gone", item->GetFileExternallyRemoved());
  value.Set("wait", std::max(0.0, note.wait.InSecondsF()));
  value.Set("offline", note.offline);
  // What it waits to be asked about: a kind of file that can harm a computer,
  // or one that came over a connection that isn't encrypted.
  value.Set("ask", item->IsDone()        ? ""
                   : item->IsDangerous() ? "dangerous"
                   : item->IsInsecure()  ? "insecure"
                                         : "");
  return value;
}

void MastDownloadsHandler::SendAll() {
  if (!IsJavascriptAllowed()) {
    return;
  }
  changed_.clear();
  content::DownloadManager* downloads = manager();
  base::ListValue items;
  if (downloads) {
    content::DownloadManager::DownloadVector all;
    downloads->GetAllDownloads(&all);
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) {
      return a->GetStartTime() > b->GetStartTime();
    });
    for (DownloadItem* item : all) {
      if (items.size() >= kMostListed) {
        break;
      }
      if (IsUserDownload(item)) {
        items.Append(Item(item));
      }
    }
  }
  CallJavascriptFunction(
      "mastDownloads",
      base::DictValue()
          .Set("ready", downloads && downloads->IsManagerInitialized())
          .Set("settings", Settings())
          .Set("items", std::move(items)));
}

void MastDownloadsHandler::SendSettings() {
  if (IsJavascriptAllowed()) {
    CallJavascriptFunction("mastDownloadSettings", Settings());
  }
}

void MastDownloadsHandler::Changed(const std::string& id) {
  if (!IsJavascriptAllowed()) {
    return;
  }
  changed_.insert(id);
  if (!send_timer_.IsRunning()) {
    send_timer_.Start(FROM_HERE, kSendEvery,
                      base::BindOnce(&MastDownloadsHandler::SendChanged,
                                     base::Unretained(this)));
  }
}

void MastDownloadsHandler::SendChanged() {
  if (!IsJavascriptAllowed() || changed_.empty()) {
    return;
  }
  content::DownloadManager* downloads = manager();
  base::ListValue items;
  base::ListValue gone;
  for (const std::string& id : changed_) {
    DownloadItem* item = downloads ? downloads->GetDownloadByGuid(id) : nullptr;
    if (item && IsUserDownload(item)) {
      items.Append(Item(item));
    } else {
      gone.Append(id);
    }
  }
  changed_.clear();
  CallJavascriptFunction("mastDownloadsChanged", items, gone);
}

void MastDownloadsHandler::SendWaiting() {
  content::DownloadManager* downloads = manager();
  if (!IsJavascriptAllowed() || !downloads) {
    return;
  }
  content::DownloadManager::DownloadVector all;
  downloads->GetAllDownloads(&all);
  for (DownloadItem* item : all) {
    if (item->GetState() == DownloadItem::INTERRUPTED && IsUserDownload(item) &&
        NoteFor(profile(), item).care == DownloadCare::kRetrying) {
      Changed(item->GetGuid());
    }
  }
}

void MastDownloadsHandler::OnManagerInitialized(
    content::DownloadManager* manager) {
  // Called from the notifier's own constructor when the list is already
  // loaded: `notifier_` is not set yet then, and the page asks for the list
  // itself right after.
  if (!notifier_) {
    return;
  }
  SendAll();
}

void MastDownloadsHandler::OnDownloadCreated(content::DownloadManager* manager,
                                             DownloadItem* item) {
  Changed(item->GetGuid());
}

void MastDownloadsHandler::OnDownloadUpdated(content::DownloadManager* manager,
                                             DownloadItem* item) {
  Changed(item->GetGuid());
}

void MastDownloadsHandler::OnDownloadRemoved(content::DownloadManager* manager,
                                             DownloadItem* item) {
  Changed(item->GetGuid());
}

void MastDownloadsHandler::HandleGet(const base::ListValue& args) {
  AllowJavascript();
  SendAll();
}

void MastDownloadsHandler::HandlePause(const base::ListValue& args) {
  if (DownloadItem* item = Find(args)) {
    PauseDownloadByUser(profile(), item);
    Changed(item->GetGuid());
  }
}

void MastDownloadsHandler::HandleResume(const base::ListValue& args) {
  if (DownloadItem* item = Find(args)) {
    ResumeDownloadByUser(profile(), item);
    Changed(item->GetGuid());
  }
}

void MastDownloadsHandler::HandleCancel(const base::ListValue& args) {
  if (DownloadItem* item = Find(args)) {
    item->Cancel(/*user_cancel=*/true);
  }
}

// A file of a kind that can harm a computer, or one that came over a
// connection that isn't encrypted, waits for the user's word; the page has
// asked "Keep it?" first. One answer settles one question: a file that is
// both asks twice.
void MastDownloadsHandler::HandleKeep(const base::ListValue& args) {
  DownloadItem* item = Find(args);
  if (!item || item->IsDone()) {
    return;
  }
  if (item->IsDangerous()) {
    item->ValidateDangerousDownload();
  } else if (item->IsInsecure()) {
    item->ValidateInsecureDownload();
  }
}

// Takes it off the list. The file, if there is one, stays where it is.
void MastDownloadsHandler::HandleRemove(const base::ListValue& args) {
  if (DownloadItem* item = Find(args)) {
    if (!item->IsDone()) {
      item->Cancel(/*user_cancel=*/true);
    }
    item->Remove();
  }
}

void MastDownloadsHandler::HandleOpen(const base::ListValue& args) {
  DownloadItem* item = Find(args);
  if (item && item->CanOpenDownload()) {
    item->OpenDownload();
  }
}

void MastDownloadsHandler::HandleShow(const base::ListValue& args) {
  DownloadItem* item = Find(args);
  if (item && item->CanShowInFolder()) {
    item->ShowDownloadInShell();
  }
}

// Fetches the same link again as a new download (after a cancel, or when the
// file is gone).
void MastDownloadsHandler::HandleAgain(const base::ListValue& args) {
  if (DownloadItem* item = Find(args)) {
    Start(item->GetURL().spec(), item->GetReferrerUrl().spec());
  }
}

// ["https://..."]: answers "mastDownloadNew" with nothing, or with why it
// didn't start.
void MastDownloadsHandler::HandleNew(const base::ListValue& args) {
  AllowJavascript();
  const std::string* url = String(args, 0);
  CallJavascriptFunction(
      "mastDownloadNew",
      base::Value(url ? Start(*url, std::string())
                      : std::string("That isn't a web link.")));
}

void MastDownloadsHandler::HandleClear(const base::ListValue& args) {
  AllowJavascript();
  content::DownloadManager* downloads = manager();
  if (!downloads) {
    return;
  }
  content::DownloadManager::DownloadVector all;
  downloads->GetAllDownloads(&all);
  for (DownloadItem* item : all) {
    if (IsUserDownload(item) &&
        (item->GetState() == DownloadItem::COMPLETE ||
         item->GetState() == DownloadItem::CANCELLED)) {
      item->Remove();
    }
  }
}

// ["connections" | "atOnce" | "limit", number] or ["keep" | "resume", bool].
void MastDownloadsHandler::HandleSet(const base::ListValue& args) {
  AllowJavascript();
  const std::string* name = String(args, 0);
  if (!name || args.size() < 2) {
    return;
  }
  const std::optional<double> number = args[1].GetIfDouble();
  const std::optional<bool> flag = args[1].GetIfBool();
  const int whole =
      number ? static_cast<int>(std::clamp(*number, 0.0, 1000000.0)) : 0;
  if (*name == "connections" && number) {
    SetDownloadConnectionsSetting(whole);
  } else if (*name == "atOnce" && number) {
    SetMaxActiveDownloads(whole);
  } else if (*name == "limit" && number) {
    SetDownloadSpeedLimitKb(whole);
  } else if (*name == "keep" && flag) {
    SetKeepDownloadsAtExitSetting(*flag);
  } else if (*name == "resume" && flag) {
    SetAutoResumeDownloads(*flag);
  }
  SendSettings();
}

// [id]: answers "mastDownloadHash" with the id and the finished file's
// SHA-256 (empty if the file can't be read).
void MastDownloadsHandler::HandleHash(const base::ListValue& args) {
  DownloadItem* item = Find(args);
  if (!item || item->GetState() != DownloadItem::COMPLETE) {
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&HashFile, item->GetTargetFilePath()),
      base::BindOnce(&MastDownloadsHandler::GotHash,
                     weak_factory_.GetWeakPtr(), item->GetGuid()));
}

void MastDownloadsHandler::GotHash(const std::string& id,
                                   const std::string& hash) {
  if (IsJavascriptAllowed()) {
    CallJavascriptFunction("mastDownloadHash", base::Value(id),
                           base::Value(hash));
  }
}

void MastDownloadsHandler::HandleFolder(const base::ListValue& args) {
  AllowJavascript();
  OpenDownloadsFolder(profile());
}

std::string MastDownloadsHandler::Start(const std::string& url,
                                        const std::string& referrer) {
  const GURL link(url);
  if (!link.is_valid() || !link.SchemeIsHTTPOrHTTPS()) {
    return "That isn't a web link.";
  }
  // A block holds here too: a blocked site's files stay out of reach.
  if (MastBlocks::Get().IsBlocked(link)) {
    return "That site is blocked now.";
  }
  content::DownloadManager* downloads = manager();
  if (!downloads) {
    return "Downloads aren't ready yet.";
  }
  const net::NetworkTrafficAnnotationTag annotation =
      net::DefineNetworkTrafficAnnotation("mast_download_link", R"(
        semantics {
          sender: "Mast downloads page"
          description:
            "Downloads the file at a link the user pasted into the downloads "
            "page, or fetches a cancelled download's link again."
          trigger: "The user asks for it on chrome://mast/downloads."
          data: "The link, and the cookies of its site."
          destination: WEBSITE
        }
        policy {
          cookies_allowed: YES
          cookies_store: "user"
          setting: "Only happens when the user asks for the download."
          policy_exception_justification: "A direct action of the user."
        })");
  std::unique_ptr<download::DownloadUrlParameters> params =
      content::DownloadRequestUtils::CreateDownloadForWebContentsMainFrame(
          web_ui()->GetWebContents(), link, annotation);
  params->set_content_initiated(false);
  const GURL from(referrer);
  if (from.is_valid() && from.SchemeIsHTTPOrHTTPS()) {
    params->set_referrer(from);
  }
  downloads->DownloadUrl(std::move(params));
  return std::string();
}

}  // namespace mast
