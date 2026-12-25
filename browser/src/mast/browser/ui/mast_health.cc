// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_health.h"

#include <memory>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_multi_source_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/system/sys_info.h"
#include "base/task/sequenced_task_runner.h"
#include "base/timer/timer.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/exit_type_service.h"
#include "chrome/browser/sessions/session_restore.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "components/infobars/content/content_infobar_manager.h"
#include "components/infobars/core/confirm_infobar_delegate.h"
#include "components/infobars/core/infobar.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/browser_child_process_observer.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/child_process_data.h"
#include "content/public/browser/child_process_termination_info.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_process_host.h"
#include "content/public/browser/render_process_host_creation_observer.h"
#include "content/public/browser/render_process_host_observer.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/process_type.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/ui/mast_infobar.h"
#include "mast/common/mast_product.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"

namespace mast {

namespace {

// A start that follows a crash counts as one of a row until the browser has
// run this long.
constexpr base::TimeDelta kSteadyAfter = base::Seconds(90);
// By this long after the first window it is known whether the start followed
// a crash.
constexpr base::TimeDelta kKnownAfter = base::Seconds(8);
// How often the time and the free memory are noted.
constexpr base::TimeDelta kBeat = base::Seconds(60);
// The list's length.
constexpr size_t kMostEvents = 80;
// How long after the first window the "your tabs are back" bar shows.
constexpr base::TimeDelta kBarAfter = base::Milliseconds(1500);

PrefService* LocalState() {
  return g_browser_process ? g_browser_process->local_state() : nullptr;
}

int FreeMemoryMb() {
  return static_cast<int>(
      base::SysInfo::AmountOfAvailablePhysicalMemory().InBytes() /
      (1024 * 1024));
}

struct ThisStart {
  bool noted = false;
  bool decided = false;
  HealthStart start;
};

ThisStart& State() {
  static ThisStart state;
  return state;
}

// The first time it is called on a start that follows a crash: counts the
// start, and writes the crash down with the last time the browser was known
// to be running and the memory that was free then.
void NoteCrash() {
  ThisStart& state = State();
  if (state.noted) {
    return;
  }
  state.noted = true;
  state.start.after_crash = true;
  PrefService* local = LocalState();
  if (!local || !local->FindPreference(kHealthUnsteadyStartsPref)) {
    state.start.in_a_row = 1;
    return;
  }
  state.start.in_a_row = local->GetInteger(kHealthUnsteadyStartsPref) + 1;
  local->SetInteger(kHealthUnsteadyStartsPref, state.start.in_a_row);
  const base::Time last = local->GetTime(kHealthAlivePref);
  AddHealthEvent("browser", "crashed", "", "",
                 last.is_null() ? base::Time::Now() : last,
                 last.is_null() ? -1 : local->GetInteger(kHealthAliveFreeMbPref));
  // Written now: if this start ends badly too, the count must be on the disk.
  local->CommitPendingWrite();
}

// The row of crashes, if there was one, is over.
void Steady() {
  PrefService* local = LocalState();
  if (local && local->FindPreference(kHealthUnsteadyStartsPref) &&
      local->GetInteger(kHealthUnsteadyStartsPref) != 0) {
    local->SetInteger(kHealthUnsteadyStartsPref, 0);
  }
}

const char* WhyOf(base::TerminationStatus status) {
  switch (status) {
    case base::TERMINATION_STATUS_PROCESS_CRASHED:
    case base::TERMINATION_STATUS_ABNORMAL_TERMINATION:
      return "crashed";
    case base::TERMINATION_STATUS_OOM:
      return "memory";
    case base::TERMINATION_STATUS_LAUNCH_FAILED:
      return "start";
#if BUILDFLAG(IS_WIN)
    case base::TERMINATION_STATUS_INTEGRITY_FAILURE:
      return "integrity";
#endif
    default:
      // Ended normally, closed by the browser or by the user: not a fault.
      return nullptr;
  }
}

// The bar on a start that follows a crash.
class CrashBar : public ConfirmInfoBarDelegate {
 public:
  enum class Kind {
    kRestored,  // the tabs came back by themselves
    kHeldBack,  // a crash right after a crash: the tabs wait for a click
    kAsk,       // the browser is set not to open with the last tabs
  };

  CrashBar(base::WeakPtr<BrowserWindowInterface> browser,
           Kind kind,
           std::unique_ptr<ExitTypeService::CrashedLock> lock)
      : browser_(std::move(browser)), kind_(kind), lock_(std::move(lock)) {}

  // ConfirmInfoBarDelegate:
  infobars::InfoBarDelegate::InfoBarIdentifier GetIdentifier() const override {
    return MAST_CRASH_INFOBAR_DELEGATE;
  }
  std::u16string GetMessageText() const override {
    const std::u16string name(kProductName16);
    switch (kind_) {
      case Kind::kRestored:
        return name + u" closed without warning last time. Your tabs are "
                      u"back where they were.";
      case Kind::kHeldBack:
        return name + u" closed without warning twice in a row, so it opened "
                      u"without your tabs this time.";
      case Kind::kAsk:
        return name + u" closed without warning last time.";
    }
  }
  int GetButtons() const override { return BUTTON_OK; }
  std::u16string GetButtonLabel(InfoBarButton button) const override {
    return kind_ == Kind::kRestored ? u"What happened" : u"Bring my tabs back";
  }
  bool Accept() override {
    if (!browser_) {
      return true;
    }
    if (kind_ == Kind::kRestored) {
      browser_->OpenGURL(GURL(std::string(kPagesUrl) + "health"),
                         WindowOpenDisposition::kNewForegroundTab);
    } else {
      SessionRestore::RestoreSessionAfterCrash(browser_.get());
    }
    return true;
  }
  bool EqualsDelegate(infobars::InfoBarDelegate* delegate) const override {
    return delegate->GetIdentifier() == GetIdentifier();
  }
  // It stays until it is answered or closed.
  bool ShouldExpire(const NavigationDetails& details) const override {
    return false;
  }

 private:
  const base::WeakPtr<BrowserWindowInterface> browser_;
  const Kind kind_;
  // While this is held Chromium keeps the crashed session ready to bring
  // back; when the bar goes, the crash counts as seen (ExitTypeService).
  std::unique_ptr<ExitTypeService::CrashedLock> lock_;
};

// Puts the bar on the tab in front of `browser`.
void ShowBar(base::WeakPtr<BrowserWindowInterface> browser,
             CrashBar::Kind kind,
             std::unique_ptr<ExitTypeService::CrashedLock> lock) {
  if (!browser) {
    return;
  }
  tabs::TabInterface* tab = browser->GetActiveTabInterface();
  content::WebContents* contents = tab ? tab->GetContents() : nullptr;
  auto* manager =
      contents ? infobars::ContentInfoBarManager::FromWebContents(contents)
               : nullptr;
  if (!manager) {
    return;
  }
  manager->AddInfoBar(
      MastInfoBar::Create(
          std::make_unique<CrashBar>(browser, kind, std::move(lock))),
      /*replace_existing=*/true);
}

// After the tabs came back: the bar goes on the window in front, once the
// windows are all there.
void ShowRestoredBar(base::WeakPtr<BrowserWindowInterface> first) {
  BrowserWindowInterface* front =
      GetLastActiveBrowserWindowInterfaceWithAnyProfile();
  if (front && first && front->GetProfile() == first->GetProfile()) {
    ShowBar(front->GetWeakPtr(), CrashBar::Kind::kRestored, nullptr);
  } else {
    ShowBar(std::move(first), CrashBar::Kind::kRestored, nullptr);
  }
}

// Writes on the newest event (the crash noted at this start) whether the tabs
// came back by themselves.
void MarkRestored(bool restored) {
  PrefService* local = LocalState();
  if (!local || !local->FindPreference(kHealthEventsPref)) {
    return;
  }
  ScopedListPrefUpdate update(local, kHealthEventsPref);
  if (!update->empty() && update->front().is_dict()) {
    update->front().GetDict().Set("restored", restored);
  }
}

// Watches the browser's other processes, and notes the time once a minute.
class Watcher : public content::RenderProcessHostCreationObserver,
                public content::RenderProcessHostObserver,
                public content::BrowserChildProcessObserver {
 public:
  Watcher() {
    content::BrowserChildProcessObserver::Add(this);
    for (auto it = content::RenderProcessHost::AllHostsIterator();
         !it.IsAtEnd(); it.Advance()) {
      Watch(it.GetCurrentValue());
    }
    Beat();
    beat_.Start(FROM_HERE, kBeat,
                base::BindRepeating(&Watcher::Beat, base::Unretained(this)));
    // A start that lasts isn't one of a row of crashes any more, and neither
    // is one that didn't follow a crash (known a moment after the first
    // window).
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&Steady), kSteadyAfter);
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce([] {
          if (!State().noted) {
            Steady();
          }
        }),
        kKnownAfter);
  }
  Watcher(const Watcher&) = delete;
  Watcher& operator=(const Watcher&) = delete;

  // content::RenderProcessHostCreationObserver:
  void OnRenderProcessHostCreated(content::RenderProcessHost* host) override {
    Watch(host);
  }

  // content::RenderProcessHostObserver:
  void RenderProcessExited(
      content::RenderProcessHost* host,
      const content::ChildProcessTerminationInfo& info) override {
    const char* why = WhyOf(info.status);
    if (!why) {
      return;
    }
    // The site of a page this process was showing; never for a private
    // window.
    std::string site;
    content::BrowserContext* context = host->GetBrowserContext();
    if (context && !context->IsOffTheRecord()) {
      host->ForEachRenderFrameHost([&site](content::RenderFrameHost* frame) {
        if (!site.empty() || !frame->IsInPrimaryMainFrame()) {
          return;
        }
        const GURL& url = frame->GetLastCommittedURL();
        if (url.SchemeIsHTTPOrHTTPS()) {
          site = url.host();
        }
      });
    }
    AddHealthEvent("page", why, site, "");
  }
  void RenderProcessHostDestroyed(content::RenderProcessHost* host) override {
    if (hosts_.IsObservingSource(host)) {
      hosts_.RemoveObservation(host);
    }
  }

  // content::BrowserChildProcessObserver:
  void BrowserChildProcessCrashed(
      const content::ChildProcessData& data,
      const content::ChildProcessTerminationInfo& info) override {
    Helper(data, info);
  }
  void BrowserChildProcessLaunchFailed(
      const content::ChildProcessData& data,
      const content::ChildProcessTerminationInfo& info) override {
    Helper(data, info);
  }

 private:
  void Watch(content::RenderProcessHost* host) {
    if (host && !hosts_.IsObservingSource(host)) {
      hosts_.AddObservation(host);
    }
  }

  void Helper(const content::ChildProcessData& data,
              const content::ChildProcessTerminationInfo& info) {
    const char* why = WhyOf(info.status);
    AddHealthEvent(
        data.process_type == content::PROCESS_TYPE_GPU ? "graphics" : "helper",
        why ? why : "crashed", "", base::UTF16ToUTF8(data.name));
  }

  void Beat() {
    PrefService* local = LocalState();
    if (!local || !local->FindPreference(kHealthAlivePref)) {
      return;
    }
    local->SetTime(kHealthAlivePref, base::Time::Now());
    local->SetInteger(kHealthAliveFreeMbPref, FreeMemoryMb());
  }

  base::ScopedMultiSourceObservation<content::RenderProcessHost,
                                     content::RenderProcessHostObserver>
      hosts_{this};
  base::RepeatingTimer beat_;
};

}  // namespace

bool RestoreAfterCrash() {
  ThisStart& state = State();
  if (!state.decided) {
    state.decided = true;
    NoteCrash();
    // The first crash: the tabs come back. Again, soon after that start: they
    // may be why, so they wait for a click.
    state.start.restored = state.start.in_a_row <= 1;
    MarkRestored(state.start.restored);
  }
  return state.start.restored;
}

bool ShowCrashNote(BrowserWindowInterface* browser) {
  if (!browser || !browser->GetProfile() ||
      browser->GetProfile()->IsOffTheRecord()) {
    return true;
  }
  NoteCrash();
  const ThisStart& state = State();
  ExitTypeService* exits =
      ExitTypeService::GetInstanceForProfile(browser->GetProfile());
  std::unique_ptr<ExitTypeService::CrashedLock> lock =
      exits ? exits->CreateCrashedLock() : nullptr;
  if (state.decided && state.start.restored) {
    // The tabs are coming back. Letting the lock go tells Chromium the crash
    // has been dealt with (it waits for the tabs by itself); the bar follows
    // when the windows are there, on the one in front.
    lock.reset();
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&ShowRestoredBar, browser->GetWeakPtr()),
        kBarAfter);
    return true;
  }
  ShowBar(browser->GetWeakPtr(),
          state.decided ? CrashBar::Kind::kHeldBack : CrashBar::Kind::kAsk,
          std::move(lock));
  return true;
}

void StartHealth() {
  static base::NoDestructor<Watcher> watcher;
}

HealthStart HealthOfThisStart() {
  return State().start;
}

base::ListValue HealthEvents() {
  PrefService* local = LocalState();
  if (!local || !local->FindPreference(kHealthEventsPref)) {
    return base::ListValue();
  }
  return local->GetList(kHealthEventsPref).Clone();
}

void ClearHealthEvents() {
  PrefService* local = LocalState();
  if (local && local->FindPreference(kHealthEventsPref)) {
    local->SetList(kHealthEventsPref, base::ListValue());
  }
}

void AddHealthEvent(std::string_view kind,
                    std::string_view why,
                    std::string_view site,
                    std::string_view what,
                    base::Time at,
                    int free_mb) {
  PrefService* local = LocalState();
  if (!local || !local->FindPreference(kHealthEventsPref)) {
    return;
  }
  if (at.is_null()) {
    at = base::Time::Now();
  }
  base::DictValue event;
  event.Set("at", at.InMillisecondsFSinceUnixEpoch());
  event.Set("kind", std::string(kind));
  event.Set("why", std::string(why));
  if (!site.empty()) {
    event.Set("site", std::string(site));
  }
  if (!what.empty()) {
    event.Set("what", std::string(what));
  }
  if (free_mb >= 0) {
    event.Set("free", free_mb);
  }
  ScopedListPrefUpdate update(local, kHealthEventsPref);
  // One fault can end several processes of the same site at once: one line.
  if (!update->empty() && update->front().is_dict()) {
    const base::DictValue& last = update->front().GetDict();
    const std::string* last_kind = last.FindString("kind");
    const std::string* last_site = last.FindString("site");
    const std::string* last_what = last.FindString("what");
    if (last_kind && *last_kind == kind &&
        (last_site ? *last_site : std::string()) == site &&
        (last_what ? *last_what : std::string()) == what &&
        at.InMillisecondsFSinceUnixEpoch() -
                last.FindDouble("at").value_or(0) <
            2000) {
      return;
    }
  }
  update->Insert(update->begin(), base::Value(std::move(event)));
  while (update->size() > kMostEvents) {
    update->erase(update->end() - 1);
  }
}

}  // namespace mast
