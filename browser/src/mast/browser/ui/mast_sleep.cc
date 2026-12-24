// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_sleep.h"

#include <array>
#include <cstdlib>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/resource_coordinator/lifecycle_unit_state.mojom.h"
#include "chrome/browser/resource_coordinator/tab_lifecycle_unit_external.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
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
  }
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
