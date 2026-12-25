// Copyright 2026 The Mast Authors

#include "mast/browser/mast_prefs.h"

#include <string>
#include <utility>

#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/prefs/session_startup_pref.h"
#include "chrome/common/pref_names.h"
#include "components/pref_registry/pref_registry_syncable.h"
#include "components/prefs/pref_registry_simple.h"
#include "mast/browser/containers/mast_containers.h"
#include "mast/browser/mast_blocks.h"
#include "mast/common/mast_widevine_state.h"

namespace mast {

void RegisterLocalStatePrefs(PrefRegistrySimple* registry) {
  MastBlocks::RegisterLocalStatePrefs(registry);
  registry->RegisterIntegerPref(kWidevinePref, kWidevineAsk);
  registry->RegisterTimePref(kUpdateCheckedPref, base::Time());
  registry->RegisterIntegerPref(kSleepMinutesPref, kSleepMinutesDefault);
  registry->RegisterBooleanPref(kSleepRestoredPref, true);
  registry->RegisterBooleanPref(kSleepSetUpPref, false);
  registry->RegisterIntegerPref(kSleepMaxAwakePref, 0);
  registry->RegisterIntegerPref(kDownloadConnectionsPref,
                                kDownloadConnectionsDefault);
  registry->RegisterIntegerPref(kDownloadMaxActivePref,
                                kDownloadMaxActiveDefault);
  registry->RegisterIntegerPref(kDownloadSpeedLimitPref, 0);
  registry->RegisterBooleanPref(kDownloadKeepAtExitPref, true);
  registry->RegisterBooleanPref(kDownloadAutoResumePref, true);
  registry->RegisterListPref(kHealthEventsPref);
  registry->RegisterIntegerPref(kHealthUnsteadyStartsPref, 0);
  registry->RegisterTimePref(kHealthAlivePref, base::Time());
  registry->RegisterIntegerPref(kHealthAliveFreeMbPref, -1);
  registry->RegisterBooleanPref(kConnectionRingPref, true);
}

void SetLocalStateDefaults(PrefRegistrySimple* registry) {
  // Profiles are hidden for now: Chromium's profile screens aren't Mast's yet.
  // No "Add" or guest mode in the profile picker, so with one profile it never
  // shows (the ⋮ menu's profile row is gone too; mast-hooks.patch). These are
  // the switches companies set by policy, so a policy still wins.
  registry->SetDefaultPrefValue(prefs::kBrowserAddPersonEnabled,
                                base::Value(false));
  registry->SetDefaultPrefValue(prefs::kBrowserGuestModeEnabled,
                                base::Value(false));
}

void RegisterProfilePrefs(user_prefs::PrefRegistrySyncable* registry) {
  // No tab-search button at the start of the tab strip. Ctrl+Shift+A still
  // opens tab search, and anyone who pins it again keeps it.
  registry->SetDefaultPrefValue(prefs::kTabSearchPinnedToTabstrip,
                                base::Value(false));

  // Start where you left off: tabs, windows and tab groups come back. (Chromium
  // opens a lone new tab page, which dropped every group on restart.)
  // Settings > On startup still changes it.
  registry->SetDefaultPrefValue(
      prefs::kRestoreOnStartup,
      base::Value(SessionStartupPref::kPrefValueLast));

  base::ListValue widgets;
  widgets.Append("clock");
  widgets.Append("distractions");
  registry->RegisterListPref(kDesktopWidgetsPref, std::move(widgets));
  registry->RegisterStringPref(kPalettePref, "onyx");
  registry->RegisterIntegerPref(kWallpaperPref, 0);
  registry->RegisterStringPref(kWallpaperTonePref, "dark");
  registry->RegisterStringPref(kTabBarPref, "site");
  registry->RegisterBooleanPref(kWelcomedPref, false);
  registry->RegisterStringPref(kWallpaperPresetPref, std::string());
  registry->RegisterBooleanPref(kAdBlockerPref, true);
  registry->RegisterBooleanPref(kAdBlockerPinnedPref, false);
  registry->RegisterBooleanPref(kWallpaperRotatePref, true);
  registry->RegisterIntegerPref(kWallpaperRotateDaysPref, 2);
  registry->RegisterTimePref(kWallpaperRotatedAtPref, base::Time());
  registry->RegisterListPref(kShortcutsPref);

  RegisterContainerPrefs(registry);
  registry->RegisterListPref(kWorkspacesPref);
  registry->RegisterStringPref(kActiveWorkspacePref, std::string());
  registry->RegisterStringPref(kWorkspaceKeysPref, "ctrl+shift");
  registry->RegisterBooleanPref(kStacksAccordionPref, true);
  registry->RegisterBooleanPref(kSplitKeysPref, true);
  registry->RegisterBooleanPref(kDragToArrangePref, true);
  registry->RegisterListPref(kPutAwayPref);
  registry->RegisterBooleanPref(kPutAwayCopiesPref, false);
  registry->RegisterDictionaryPref(kReadingCopiesPref);
  registry->RegisterBooleanPref(kReadingKeepCopiesPref, true);
  registry->RegisterListPref(kDownloadsHeldPref);
}

}  // namespace mast
