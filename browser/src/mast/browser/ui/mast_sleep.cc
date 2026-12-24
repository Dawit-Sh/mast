// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_sleep.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/system/sys_info.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/resource_coordinator/lifecycle_unit_state.mojom.h"
#include "chrome/browser/resource_coordinator/tab_lifecycle_unit_external.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/performance_manager/public/graph/page_node.h"
#include "components/performance_manager/public/performance_manager.h"
#include "components/performance_manager/public/user_tuning/prefs.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/ui/mast_container_ui.h"
#include "mast/common/mast_sleep_state.h"

namespace mast {

namespace {

namespace tuning = performance_manager::user_tuning::prefs;

// The times Mast offers. Nothing shorter: Chromium never puts a tab to sleep
// in its first ten minutes in the background
// (kNonVisiblePagesUrgentProtectionTime), so a shorter wait would run out
// with nothing happening.
constexpr std::array<int, 5> kTimes = {15, 30, 60, 120, 240};

// Under this much memory (a computer sold as "8 GB" reports a little less,
// one sold as "16 GB" a lot more), tabs sleep after kTimes[0] by default
// instead of kSleepMinutesDefault, and only so many stay awake at once:
// 25 everyday sites loaded took 2.7 GB when measured (2026-12-24), about
// 100 MB a tab, and 0.7 GB with all but one asleep.
constexpr double kSmallMemoryGiB = 9.0;
constexpr int kSmallMemoryAwake = 10;
// A computer sold as "4 GB".
constexpr double kTinyMemoryGiB = 5.0;
constexpr int kTinyMemoryAwake = 5;

constexpr int kMostAwake = 500;
// How often the limit is looked at.
constexpr base::TimeDelta kLimitCheck = base::Seconds(10);

int Offered(int minutes) {
  int best = kTimes[0];
  for (int time : kTimes) {
    if (std::abs(time - minutes) < std::abs(best - minutes)) {
      best = time;
    }
  }
  return best;
}

PrefService* LocalState() {
  return g_browser_process ? g_browser_process->local_state() : nullptr;
}

bool MemorySaverOn(PrefService* local) {
  return local->GetInteger(tuning::kMemorySaverModeState) ==
         static_cast<int>(tuning::MemorySaverModeState::kEnabled);
}

void SetMemorySaver(PrefService* local, bool on) {
  local->SetInteger(
      tuning::kMemorySaverModeState,
      static_cast<int>(on ? tuning::MemorySaverModeState::kEnabled
                          : tuning::MemorySaverModeState::kDisabled));
}

// A form the user has started typing in: sleeping the tab would lose it.
bool HasStartedForm(content::WebContents* contents) {
  const base::WeakPtr<performance_manager::PageNode> page =
      performance_manager::PerformanceManager::
          GetPrimaryPageNodeForWebContents(contents);
  return page && page->HadFormInteraction();
}

// Puts the tabs not looked at for the longest to sleep until no more than
// the limit are awake. Tabs that must stay awake count, so with a limit of 5
// and 7 pinned tabs, 7 stay awake and every other background tab sleeps.
void KeepToLimit() {
  const int limit = MaxAwakeTabs();
  // "Never" means never: with Memory Saver off no tab sleeps by itself.
  if (limit <= 0 || SleepMinutes() == 0) {
    return;
  }
  int awake = 0;
  std::vector<std::pair<base::TimeTicks, content::WebContents*>> idle;
  GlobalBrowserCollection::GetInstance()->ForEach(
      [&](BrowserWindowInterface* browser) {
        TabStripModel* tabs = browser->GetTabStripModel();
        for (int i = 0; tabs && i < tabs->count(); ++i) {
          content::WebContents* contents = tabs->GetWebContentsAt(i);
          if (!contents || IsAsleep(contents)) {
            continue;
          }
          ++awake;
          if (i == tabs->active_index() || tabs->IsTabPinned(i) ||
              contents->GetVisibility() == content::Visibility::VISIBLE ||
              HasStartedForm(contents)) {
            continue;
          }
          idle.emplace_back(contents->GetLastActiveTimeTicks(), contents);
        }
        return true;
      });
  if (awake <= limit) {
    return;
  }
  std::sort(idle.begin(), idle.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
  for (const auto& [last_looked_at, contents] : idle) {
    if (awake <= limit) {
      break;
    }
    // Sound, recording and sharing keep a tab awake in SleepTab itself.
    if (SleepTab(contents)) {
      --awake;
    }
  }
}

base::RepeatingTimer& LimitTimer() {
  static base::NoDestructor<base::RepeatingTimer> timer;
  return *timer;
}

void Publish(PrefService* local) {
  SetSleepAfterMinutes(Offered(local->GetInteger(kSleepMinutesPref)));
  SetRestoredTabsWait(local->GetBoolean(kSleepRestoredPref));
}

// "Sleep" on a tab's menu.
class SleepMenu : public ui::SimpleMenuModel,
                  public ui::SimpleMenuModel::Delegate {
 public:
  enum Command { kThisTab = 1, kOtherTabs = 2, kSettings = 3 };

  SleepMenu(BrowserWindowInterface* browser, tabs::TabInterface* tab)
      : ui::SimpleMenuModel(this),
        browser_(browser),
        tab_(tab ? tab->GetWeakPtr() : nullptr) {
    AddItem(kThisTab, u"This tab");
    AddItem(kOtherTabs, u"The other tabs in this window");
    AddSeparator(ui::NORMAL_SEPARATOR);
    AddItem(kSettings, u"When tabs sleep…");
  }

  // ui::SimpleMenuModel::Delegate:
  bool IsCommandIdEnabled(int command_id) const override {
    if (command_id == kThisTab) {
      // Not the tab you are looking at, and not one that is asleep already.
      content::WebContents* contents = tab_ ? tab_->GetContents() : nullptr;
      return contents && !IsAsleep(contents) &&
             contents->GetVisibility() != content::Visibility::VISIBLE;
    }
    if (command_id == kOtherTabs) {
      return browser_->GetTabStripModel()->count() > 1;
    }
    return true;
  }

  void ExecuteCommand(int command_id, int event_flags) override {
    switch (command_id) {
      case kThisTab:
        if (tab_) {
          SleepTab(tab_->GetContents());
        }
        break;
      case kOtherTabs:
        SleepOtherTabs(browser_);
        break;
      case kSettings:
        ShowSpacesPage(browser_, "memory");
        break;
    }
  }

 private:
  const raw_ptr<BrowserWindowInterface> browser_;
  base::WeakPtr<tabs::TabInterface> tab_;
};

}  // namespace

void StartSleep() {
  static bool started = false;
  PrefService* local = LocalState();
  if (started || !local) {
    return;
  }
  started = true;
  if (!local->GetBoolean(kSleepSetUpPref)) {
    local->SetBoolean(kSleepSetUpPref, true);
    SetMemorySaver(local, true);
    // A computer with little memory starts on the shortest wait. The user
    // can still pick any other.
    const double memory =
        base::SysInfo::AmountOfTotalPhysicalMemory().InGiBF();
    if (memory < kSmallMemoryGiB) {
      local->SetInteger(kSleepMinutesPref, kTimes[0]);
      local->SetInteger(kSleepMaxAwakePref, memory < kTinyMemoryGiB
                                                ? kTinyMemoryAwake
                                                : kSmallMemoryAwake);
    }
  }
  LimitTimer().Start(FROM_HERE, kLimitCheck, base::BindRepeating(&KeepToLimit));
  Publish(local);
}

int SleepMinutes() {
  PrefService* local = LocalState();
  if (!local || !MemorySaverOn(local)) {
    return 0;
  }
  return Offered(local->GetInteger(kSleepMinutesPref));
}

void SetSleepMinutes(int minutes) {
  PrefService* local = LocalState();
  if (!local) {
    return;
  }
  if (minutes <= 0) {
    SetMemorySaver(local, false);
    return;
  }
  local->SetInteger(kSleepMinutesPref, Offered(minutes));
  Publish(local);
  // Off and on again: Chromium drops every background tab's wait and starts
  // it afresh, now with the new time
  // (MemorySaverModePolicy::OnMemorySaverModeChanged).
  SetMemorySaver(local, false);
  SetMemorySaver(local, true);
}

int MaxAwakeTabs() {
  PrefService* local = LocalState();
  return local ? std::clamp(local->GetInteger(kSleepMaxAwakePref), 0,
                            kMostAwake)
               : 0;
}

void SetMaxAwakeTabs(int tabs) {
  if (PrefService* local = LocalState()) {
    local->SetInteger(kSleepMaxAwakePref, std::clamp(tabs, 0, kMostAwake));
    KeepToLimit();
  }
}

bool RestoredTabsWaitSetting() {
  PrefService* local = LocalState();
  return local && local->GetBoolean(kSleepRestoredPref);
}

void SetRestoredTabsWaitSetting(bool wait) {
  if (PrefService* local = LocalState()) {
    local->SetBoolean(kSleepRestoredPref, wait);
    Publish(local);
  }
}

bool IsAsleep(content::WebContents* contents) {
  if (!contents) {
    return false;
  }
  // A tab a restart brought back and nobody has opened yet.
  if (contents->GetController().NeedsReload()) {
    return true;
  }
  resource_coordinator::TabLifecycleUnitExternal* unit =
      resource_coordinator::TabLifecycleUnitExternal::FromWebContents(contents);
  return unit && unit->GetTabState() == ::mojom::LifecycleUnitState::DISCARDED;
}

bool SleepTab(content::WebContents* contents) {
  if (!contents || IsAsleep(contents) ||
      contents->GetVisibility() == content::Visibility::VISIBLE ||
      contents->IsCurrentlyAudible() || contents->IsBeingCaptured() ||
      contents->HasPictureInPictureVideo()) {
    return false;
  }
  resource_coordinator::TabLifecycleUnitExternal* unit =
      resource_coordinator::TabLifecycleUnitExternal::FromWebContents(contents);
  return unit &&
         unit->DiscardTab(::mojom::LifecycleUnitDiscardReason::EXTERNAL);
}

int SleepOtherTabs(BrowserWindowInterface* browser) {
  TabStripModel* tabs = browser ? browser->GetTabStripModel() : nullptr;
  if (!tabs) {
    return 0;
  }
  int slept = 0;
  // By position: putting a tab to sleep can swap its WebContents for a new,
  // empty one.
  for (int i = 0; i < tabs->count(); ++i) {
    if (i != tabs->active_index() && SleepTab(tabs->GetWebContentsAt(i))) {
      ++slept;
    }
  }
  return slept;
}

SleepCount CountSleeping(Profile* profile) {
  SleepCount count;
  if (!profile) {
    return count;
  }
  ProfileBrowserCollection::GetForProfile(profile)->ForEach(
      [&](BrowserWindowInterface* browser) {
        TabStripModel* tabs = browser->GetTabStripModel();
        for (int i = 0; tabs && i < tabs->count(); ++i) {
          ++count.tabs;
          if (IsAsleep(tabs->GetWebContentsAt(i))) {
            ++count.asleep;
          }
        }
        return true;
      });
  return count;
}

std::unique_ptr<ui::SimpleMenuModel> SleepMenuForTab(
    BrowserWindowInterface* browser,
    tabs::TabHandle tab) {
  return std::make_unique<SleepMenu>(browser, tab.Get());
}

}  // namespace mast
