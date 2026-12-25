// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_downloads.h"

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/download/download_prefs.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "components/download/content/public/all_download_item_notifier.h"
#include "components/download/public/common/download_interrupt_reasons.h"
#include "components/download/public/common/download_item.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "content/public/browser/download_manager.h"
#include "content/public/browser/network_service_instance.h"
#include "extensions/browser/extension_util.h"
#include "mast/browser/mast_prefs.h"
#include "mast/common/mast_download_state.h"
#include "net/base/network_change_notifier.h"
#include "services/network/public/cpp/network_connection_tracker.h"

namespace mast {

namespace {

using download::DownloadItem;

constexpr int kMostConnectionsOffered = 8;
constexpr int kMostActive = 50;

// A download that stopped is tried again after these waits. A try that
// brought new bytes starts the list afresh, so a line that keeps dropping
// never runs out of tries; only tries in a row that brought nothing move
// along it. After the last one it is tried every kSlowWait, for a server that
// is away for hours.
constexpr base::TimeDelta kWaits[] = {
    base::Seconds(4),  base::Seconds(8),  base::Seconds(15), base::Seconds(30),
    base::Seconds(60), base::Seconds(60), base::Seconds(60), base::Seconds(60)};
constexpr base::TimeDelta kSlowWait = base::Minutes(10);
// After the network comes back.
constexpr base::TimeDelta kBackOnlineWait = base::Seconds(2);
// How often the waiting downloads are looked at.
constexpr base::TimeDelta kTick = base::Seconds(2);

PrefService* LocalState() {
  return g_browser_process ? g_browser_process->local_state() : nullptr;
}

int LocalInt(const char* pref, int fallback) {
  PrefService* local = LocalState();
  return local && local->FindPreference(pref) ? local->GetInteger(pref)
                                              : fallback;
}

bool LocalBool(const char* pref, bool fallback) {
  PrefService* local = LocalState();
  return local && local->FindPreference(pref) ? local->GetBoolean(pref)
                                              : fallback;
}

// The settings, where Chromium's download code reads them.
void Publish() {
  SetDownloadConnections(DownloadConnectionsSetting());
  SetDownloadSpeedLimit(static_cast<int64_t>(DownloadSpeedLimitKb()) * 1024);
  SetKeepDownloadsAtExit(KeepDownloadsAtExitSetting());
}

// The stops Mast picks up by itself: the connection, the server or the
// browser went away. Not the ones that need the user: no room on the disk, no
// right to write there, a link that has expired or wants a sign-in, a file
// the server no longer has.
bool StopIsPassing(download::DownloadInterruptReason reason) {
  switch (reason) {
    case download::DOWNLOAD_INTERRUPT_REASON_NETWORK_FAILED:
    case download::DOWNLOAD_INTERRUPT_REASON_NETWORK_TIMEOUT:
    case download::DOWNLOAD_INTERRUPT_REASON_NETWORK_DISCONNECTED:
    case download::DOWNLOAD_INTERRUPT_REASON_NETWORK_SERVER_DOWN:
    case download::DOWNLOAD_INTERRUPT_REASON_SERVER_FAILED:
    case download::DOWNLOAD_INTERRUPT_REASON_SERVER_UNREACHABLE:
    case download::DOWNLOAD_INTERRUPT_REASON_SERVER_CONTENT_LENGTH_MISMATCH:
    case download::DOWNLOAD_INTERRUPT_REASON_FILE_TRANSIENT_ERROR:
    case download::DOWNLOAD_INTERRUPT_REASON_CRASH:
      return true;
    default:
      return false;
  }
}

bool IsRunning(DownloadItem* item) {
  return item->GetState() == DownloadItem::IN_PROGRESS && !item->IsPaused() &&
         !item->AllDataSaved();
}

bool Offline() {
  network::NetworkConnectionTracker* tracker =
      content::GetNetworkConnectionTracker();
  return tracker && tracker->IsOffline();
}

const void* const kKeeperKey = &kKeeperKey;

// One for each profile: its queue, and the downloads it is waiting to try
// again.
class Keeper : public base::SupportsUserData::Data,
               public download::AllDownloadItemNotifier::Observer,
               public network::NetworkConnectionTracker::
                   NetworkConnectionObserver {
 public:
  explicit Keeper(Profile* profile)
      : profile_(profile), notifier_(profile->GetDownloadManager(), this) {
    if (network::NetworkConnectionTracker* tracker =
            content::GetNetworkConnectionTracker()) {
      tracker->AddNetworkConnectionObserver(this);
      observing_network_ = true;
    }
    Wake();
  }

  Keeper(const Keeper&) = delete;
  Keeper& operator=(const Keeper&) = delete;

  ~Keeper() override {
    if (observing_network_) {
      if (network::NetworkConnectionTracker* tracker =
              content::GetNetworkConnectionTracker()) {
        tracker->RemoveNetworkConnectionObserver(this);
      }
    }
  }

  static Keeper* For(Profile* profile) {
    return profile ? static_cast<Keeper*>(profile->GetUserData(kKeeperKey))
                   : nullptr;
  }

  DownloadNote NoteFor(DownloadItem* item) const {
    DownloadNote note;
    if (!item) {
      return note;
    }
    if (IsHeld(item->GetGuid()) && item->IsPaused() && !item->IsDone()) {
      note.care = DownloadCare::kQueued;
      return note;
    }
    if (WantsRetry(item)) {
      note.care = DownloadCare::kRetrying;
      const auto found = retries_.find(item->GetGuid());
      if (found != retries_.end()) {
        note.wait = found->second.next - base::TimeTicks::Now();
      }
      note.offline = Offline();
    }
    return note;
  }

  content::DownloadManager* downloads() const {
    return notifier_.GetManager();
  }

  void PauseByUser(DownloadItem* item) {
    const std::string guid = item->GetGuid();
    Release(guid);
    to_hold_.erase(guid);
    if (TooEarlyToPause(item)) {
      to_pause_.insert(guid);
      Wake();
      return;
    }
    item->Pause();
    Wake();
  }

  void ResumeByUser(DownloadItem* item) {
    const std::string guid = item->GetGuid();
    Release(guid);
    to_hold_.erase(guid);
    to_pause_.erase(guid);
    retries_.erase(guid);
    item->Resume(/*user_resume=*/true);
    Wake();
  }

  // A setting changed: the queue may have room now.
  void Wake() {
    if (!timer_.IsRunning()) {
      timer_.Start(FROM_HERE, kTick,
                   base::BindRepeating(&Keeper::Fill, base::Unretained(this)));
    }
    // Not inside the download's own notification.
    if (!fill_posted_) {
      fill_posted_ = true;
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE,
          base::BindOnce(&Keeper::FillSoon, weak_factory_.GetWeakPtr()));
    }
  }

  // download::AllDownloadItemNotifier::Observer:
  void OnManagerInitialized(content::DownloadManager* manager) override {
    // A place in the queue whose download is no longer on the list (taken
    // off while the browser was closed) is nobody's.
    std::vector<std::string> gone;
    for (const base::Value& held :
         profile_->GetPrefs()->GetList(kDownloadsHeldPref)) {
      if (held.is_string() && !manager->GetDownloadByGuid(held.GetString())) {
        gone.push_back(held.GetString());
      }
    }
    for (const std::string& guid : gone) {
      Release(guid);
    }
    Wake();
  }

  void OnDownloadCreated(content::DownloadManager* manager,
                         DownloadItem* item) override {
    // A new download with every place taken waits its turn, and so does one
    // that comes in while others are waiting: it doesn't go ahead of them.
    // (This also runs for each old download as the list loads; none of those
    // is running.) It is held as soon as that is safe, see Settle(), and
    // never from in here: Fill() does it.
    if (IsUserDownload(item) && IsRunning(item) && NoPlaceFor(item)) {
      to_hold_.insert(item->GetGuid());
    }
    Wake();
  }

  void OnDownloadUpdated(content::DownloadManager* manager,
                         DownloadItem* item) override {
    // Nothing in here may change the download: a download that is telling
    // its observers something can't be told to pause or go on (Chromium ends
    // the browser on that). What there is to do is done by Fill(), a moment
    // later.
    const std::string guid = item->GetGuid();
    if (to_hold_.contains(guid) || to_pause_.contains(guid)) {
      Wake();
    }
    if (item->IsDone()) {
      Release(guid);
      retries_.erase(guid);
    } else if (IsHeld(guid) && !item->IsPaused()) {
      // Resumed from somewhere else (the toolbar's list): it is the user's.
      Release(guid);
    }
    if (item->GetState() != DownloadItem::IN_PROGRESS || item->IsPaused() ||
        item->AllDataSaved()) {
      // A place may have come free, or this one may want another try.
      Wake();
    }
  }

  void OnDownloadRemoved(content::DownloadManager* manager,
                         DownloadItem* item) override {
    Release(item->GetGuid());
    retries_.erase(item->GetGuid());
    to_hold_.erase(item->GetGuid());
    to_pause_.erase(item->GetGuid());
  }

  // network::NetworkConnectionTracker::NetworkConnectionObserver:
  void OnConnectionChanged(
      net::NetworkChangeNotifier::ConnectionType type) override {
    if (type == net::NetworkChangeNotifier::CONNECTION_NONE) {
      return;
    }
    // Back on a network: every waiting download gets its tries back, and
    // goes soon.
    const base::TimeTicks soon = base::TimeTicks::Now() + kBackOnlineWait;
    for (auto& [guid, retry] : retries_) {
      retry.tries = 0;
      retry.next = std::min(retry.next, soon);
    }
    Wake();
  }

 private:
  struct Retry {
    // Tries in a row that brought nothing.
    int tries = 0;
    // What the download had at the last try.
    int64_t bytes = 0;
    base::TimeTicks next;
  };

  content::DownloadManager* manager() const { return notifier_.GetManager(); }

  bool IsHeld(const std::string& guid) const {
    for (const base::Value& held :
         profile_->GetPrefs()->GetList(kDownloadsHeldPref)) {
      if (held.is_string() && held.GetString() == guid) {
        return true;
      }
    }
    return false;
  }

  void Hold(const std::string& guid) {
    if (!IsHeld(guid)) {
      ScopedListPrefUpdate update(profile_->GetPrefs(), kDownloadsHeldPref);
      update->Append(guid);
    }
  }

  void Release(const std::string& guid) {
    if (IsHeld(guid)) {
      ScopedListPrefUpdate update(profile_->GetPrefs(), kDownloadsHeldPref);
      update->EraseValue(base::Value(guid));
    }
  }

  // A download that has only just begun can't be paused yet. Chromium sets
  // up a download's file and its extra connections in the first moments, and
  // a pause that lands in the middle of that (and a resume soon after) makes
  // it open the extra connections twice, which ends the browser on a CHECK
  // in DownloadFileImpl::AddInputStream. Once the download has its part file
  // under its own name all of that is behind it. Until then a pause is
  // remembered and done at the first update that finds the file in place.
  static bool TooEarlyToPause(DownloadItem* item) {
    return item->GetState() == DownloadItem::IN_PROGRESS &&
           item->GetFullPath().empty();
  }

  // Whether `item`, which is running, has to wait: more are running than may,
  // or others are waiting already.
  bool NoPlaceFor(DownloadItem* item) const {
    const int most = MaxActiveDownloads();
    if (most <= 0) {
      return false;
    }
    int running = 0;
    if (content::DownloadManager* downloads = manager()) {
      content::DownloadManager::DownloadVector all;
      downloads->GetAllDownloads(&all);
      for (DownloadItem* other : all) {
        if (!IsUserDownload(other)) {
          continue;
        }
        if (IsRunning(other)) {
          ++running;
        } else if (other != item && !other->IsDone() && other->IsPaused() &&
                   IsHeld(other->GetGuid())) {
          return true;
        }
      }
    }
    return running > most;
  }

  // Does what was put off for `item`: the user's pause, or its place in the
  // queue (if it still has to wait by now).
  void Settle(DownloadItem* item) {
    const std::string guid = item->GetGuid();
    if (item->GetState() != DownloadItem::IN_PROGRESS || item->AllDataSaved()) {
      to_hold_.erase(guid);
      to_pause_.erase(guid);
      return;
    }
    if (TooEarlyToPause(item)) {
      return;
    }
    const bool by_user = to_pause_.erase(guid) > 0;
    const bool to_queue = to_hold_.erase(guid) > 0;
    if (item->IsPaused()) {
      return;
    }
    if (by_user) {
      item->Pause();
    } else if (to_queue && NoPlaceFor(item)) {
      Hold(guid);
      item->Pause();
    }
  }

  // Stopped for a passing reason, not paused by anyone, and able to go on.
  bool WantsRetry(DownloadItem* item) const {
    return AutoResumeDownloads() &&
           item->GetState() == DownloadItem::INTERRUPTED && !item->IsPaused() &&
           IsUserDownload(item) && StopIsPassing(item->GetLastReason()) &&
           item->CanResume();
  }

  int RunningCount() const {
    int running = 0;
    if (content::DownloadManager* downloads = manager()) {
      content::DownloadManager::DownloadVector all;
      downloads->GetAllDownloads(&all);
      for (DownloadItem* item : all) {
        if (IsUserDownload(item) && IsRunning(item)) {
          ++running;
        }
      }
    }
    return running;
  }

  void FillSoon() {
    fill_posted_ = false;
    Fill();
  }

  // Starts what may start: first the downloads whose next try is due (they
  // had a place when they stopped), then the ones waiting in the queue, the
  // oldest first, while there is a place.
  void Fill() {
    content::DownloadManager* downloads = manager();
    if (!downloads || !downloads->IsManagerInitialized()) {
      return;
    }
    content::DownloadManager::DownloadVector all;
    downloads->GetAllDownloads(&all);
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) {
      return a->GetStartTime() < b->GetStartTime();
    });

    // First what was put off until it was safe: a place in the queue, or the
    // user's pause, for a download that had only just begun.
    if (!to_hold_.empty() || !to_pause_.empty()) {
      std::set<std::string> put_off = to_hold_;
      put_off.insert(to_pause_.begin(), to_pause_.end());
      for (const std::string& guid : put_off) {
        if (DownloadItem* item = downloads->GetDownloadByGuid(guid)) {
          Settle(item);
        } else {
          to_hold_.erase(guid);
          to_pause_.erase(guid);
        }
      }
    }

    const base::TimeTicks now = base::TimeTicks::Now();
    const int most = MaxActiveDownloads();
    int running = 0;
    bool waiting = false;
    std::vector<DownloadItem*> due;
    std::vector<DownloadItem*> queued;
    for (DownloadItem* item : all) {
      if (!IsUserDownload(item)) {
        continue;
      }
      const std::string& guid = item->GetGuid();
      if (IsRunning(item)) {
        ++running;
      } else if (IsHeld(guid)) {
        if (item->IsDone() || !item->IsPaused()) {
          Release(guid);
        } else {
          queued.push_back(item);
          waiting = true;
        }
      } else if (WantsRetry(item)) {
        waiting = true;
        auto [found, fresh] = retries_.try_emplace(guid);
        if (fresh) {
          found->second.bytes = item->GetReceivedBytes();
          found->second.next = now + kWaits[0];
        }
        if (now >= found->second.next) {
          due.push_back(item);
        }
      }
    }

    for (DownloadItem* item : due) {
      if (most > 0 && running >= most) {
        break;
      }
      Retry& retry = retries_[item->GetGuid()];
      if (item->GetReceivedBytes() > retry.bytes) {
        retry.tries = 0;
      }
      retry.bytes = item->GetReceivedBytes();
      retry.next =
          now + (retry.tries < static_cast<int>(std::size(kWaits))
                     ? kWaits[retry.tries]
                     : kSlowWait);
      ++retry.tries;
      // As if the user had clicked Resume: Chromium only picks these stops
      // up when asked to.
      item->Resume(/*user_resume=*/true);
      ++running;
    }
    for (DownloadItem* item : queued) {
      if (most > 0 && running >= most) {
        break;
      }
      Release(item->GetGuid());
      item->Resume(/*user_resume=*/true);
      ++running;
    }

    if (!waiting && to_hold_.empty() && to_pause_.empty()) {
      timer_.Stop();
    }
  }

  const raw_ptr<Profile> profile_;
  std::map<std::string, Retry> retries_;
  // Downloads to be paused once that is safe (TooEarlyToPause): to wait in
  // the queue, and because the user asked.
  std::set<std::string> to_hold_;
  std::set<std::string> to_pause_;
  base::RepeatingTimer timer_;
  bool fill_posted_ = false;
  bool observing_network_ = false;
  base::WeakPtrFactory<Keeper> weak_factory_{this};
  // Last, after even the factory: when the browser's list of downloads is
  // already loaded, the notifier calls OnManagerInitialized from its own
  // constructor, and that uses everything above. (Built first, it ran on a
  // timer and sets that did not exist yet: a crash at start, seen when a
  // restored window opened after the list had loaded.) Also the first to go.
  download::AllDownloadItemNotifier notifier_;
};

// How many connections download `guid` may use, asked by Chromium when the
// download's first answer is in and it is about to open the others
// (mast/common/mast_download_state.h). The first download from a site gets
// what the setting says, short of the six a site allows, so one stays free
// for the next download; while it runs, another from the same site takes
// one connection. Three downloads from one site then all run.
constexpr int kMostConnectionsToOneSite = 5;

int ConnectionsFor(const std::string& guid, const std::string& host) {
  const int setting = DownloadConnectionsSetting();
  if (setting <= 1 || host.empty() || !g_browser_process ||
      !g_browser_process->profile_manager()) {
    return 0;
  }
  int others = 0;
  bool found = false;
  auto look = [&](Profile* profile) {
    Keeper* keeper = Keeper::For(profile);
    content::DownloadManager* downloads =
        keeper ? keeper->downloads() : nullptr;
    if (found || !downloads || !downloads->GetDownloadByGuid(guid)) {
      return;
    }
    // Connections are counted per profile (each has its own), so only this
    // profile's downloads take from the same six.
    found = true;
    content::DownloadManager::DownloadVector all;
    downloads->GetAllDownloads(&all);
    for (DownloadItem* other : all) {
      if (other->GetGuid() != guid && IsUserDownload(other) &&
          IsRunning(other) && other->GetURL().host() == host) {
        ++others;
      }
    }
  };
  for (Profile* profile :
       g_browser_process->profile_manager()->GetLoadedProfiles()) {
    look(profile);
    for (Profile* off_the_record : profile->GetAllOffTheRecordProfiles()) {
      look(off_the_record);
    }
  }
  if (others > 0) {
    return 1;
  }
  return std::min(setting, kMostConnectionsToOneSite);
}

// A setting changed that decides what may run: every profile looks again.
void WakeEveryKeeper() {
  if (!g_browser_process || !g_browser_process->profile_manager()) {
    return;
  }
  for (Profile* profile :
       g_browser_process->profile_manager()->GetLoadedProfiles()) {
    if (Keeper* keeper = Keeper::For(profile)) {
      keeper->Wake();
    }
    for (Profile* off_the_record : profile->GetAllOffTheRecordProfiles()) {
      if (Keeper* keeper = Keeper::For(off_the_record)) {
        keeper->Wake();
      }
    }
  }
}

}  // namespace

void StartDownloads(Profile* profile) {
  static bool published = false;
  if (!published && LocalState()) {
    published = true;
    Publish();
    SetDownloadConnectionsFor(&ConnectionsFor);
  }
  if (!profile || Keeper::For(profile)) {
    return;
  }
  profile->SetUserData(kKeeperKey, std::make_unique<Keeper>(profile));
}

int DownloadConnectionsSetting() {
  return std::clamp(
      LocalInt(kDownloadConnectionsPref, kDownloadConnectionsDefault), 1,
      kMostConnectionsOffered);
}

void SetDownloadConnectionsSetting(int connections) {
  if (PrefService* local = LocalState()) {
    local->SetInteger(kDownloadConnectionsPref,
                      std::clamp(connections, 1, kMostConnectionsOffered));
    Publish();
  }
}

int MaxActiveDownloads() {
  return std::clamp(LocalInt(kDownloadMaxActivePref, kDownloadMaxActiveDefault),
                    0, kMostActive);
}

void SetMaxActiveDownloads(int downloads) {
  if (PrefService* local = LocalState()) {
    local->SetInteger(kDownloadMaxActivePref,
                      std::clamp(downloads, 0, kMostActive));
    WakeEveryKeeper();
  }
}

int DownloadSpeedLimitKb() {
  return std::max(0, LocalInt(kDownloadSpeedLimitPref, 0));
}

void SetDownloadSpeedLimitKb(int kb_per_second) {
  if (PrefService* local = LocalState()) {
    local->SetInteger(kDownloadSpeedLimitPref, std::max(0, kb_per_second));
    Publish();
  }
}

bool KeepDownloadsAtExitSetting() {
  return LocalBool(kDownloadKeepAtExitPref, true);
}

void SetKeepDownloadsAtExitSetting(bool keep) {
  if (PrefService* local = LocalState()) {
    local->SetBoolean(kDownloadKeepAtExitPref, keep);
    Publish();
  }
}

bool AutoResumeDownloads() {
  return LocalBool(kDownloadAutoResumePref, true);
}

void SetAutoResumeDownloads(bool resume) {
  if (PrefService* local = LocalState()) {
    local->SetBoolean(kDownloadAutoResumePref, resume);
    WakeEveryKeeper();
  }
}

DownloadNote NoteFor(Profile* profile, download::DownloadItem* item) {
  const Keeper* keeper = Keeper::For(profile);
  return keeper ? keeper->NoteFor(item) : DownloadNote();
}

void PauseDownloadByUser(Profile* profile, download::DownloadItem* item) {
  if (Keeper* keeper = Keeper::For(profile)) {
    keeper->PauseByUser(item);
  } else {
    item->Pause();
  }
}

void ResumeDownloadByUser(Profile* profile, download::DownloadItem* item) {
  if (Keeper* keeper = Keeper::For(profile)) {
    keeper->ResumeByUser(item);
  } else {
    item->Resume(/*user_resume=*/true);
  }
}

bool IsUserDownload(download::DownloadItem* item) {
  if (!item || item->IsTemporary() || item->IsTransient() ||
      item->IsSavePackageDownload()) {
    return false;
  }
  return !extensions::util::IsExtensionDownload(*item);
}

base::FilePath DownloadsFolder(Profile* profile) {
  DownloadPrefs* prefs =
      profile ? DownloadPrefs::FromBrowserContext(profile) : nullptr;
  return prefs ? prefs->DownloadPath() : base::FilePath();
}

void OpenDownloadsFolder(Profile* profile) {
  const base::FilePath folder = DownloadsFolder(profile);
  if (!folder.empty()) {
    platform_util::OpenItem(profile, folder, platform_util::OPEN_FOLDER,
                            platform_util::OpenOperationCallback());
  }
}

}  // namespace mast
