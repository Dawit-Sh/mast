// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_MAST_PREFS_H_
#define MAST_BROWSER_MAST_PREFS_H_

#include <string_view>

class PrefRegistrySimple;

namespace user_prefs {
class PrefRegistrySyncable;
}  // namespace user_prefs

namespace mast {

// Which widgets the desktop new tab page shows, in order ("clock", "distractions").
inline constexpr char kDesktopWidgetsPref[] = "mast.desktop.widgets";

// Customize (the new tab page): the palette id (mast_palette.h), and the
// wallpaper's version: 0 is none, otherwise "Mast Wallpaper.jpg" in the
// profile folder, served as chrome://new-tab-page/wallpaper-<version>.jpg (a
// new version for each upload, so the page never shows a cached old one).
inline constexpr char kPalettePref[] = "mast.theme.palette";
inline constexpr char kWallpaperPref[] = "mast.ntp.wallpaper";
inline constexpr char kWallpaperFile[] = "Mast Wallpaper.jpg";
// Whether the image is "dark" or "light": the tab row's text and icons, and the
// new tab page's tiles and widgets, follow it.
inline constexpr char kWallpaperTonePref[] = "mast.ntp.wallpaper_tone";
// What the one-row tab row shows on websites (Customize: Tab bar on websites):
// "site" (the default: each website's own colour), "picture" (Customize's
// picture, as on the new tab page) or "theme" (the palette). See
// mast/browser/ui/mast_tab_bar.h.
inline constexpr char kTabBarPref[] = "mast.tab_bar";
// Whether this profile has been shown the welcome page (mast://mast/welcome,
// design C25). It opens once, in the first window.
inline constexpr char kWelcomedPref[] = "mast.welcomed";
// Which built-in picture is the wallpaper (mast_wallpapers.h); empty for an
// uploaded one or none.
inline constexpr char kWallpaperPresetPref[] = "mast.ntp.wallpaper_preset";
// Whether the built-in ad blocker, uBlock Origin, is loaded
// (mast/browser/ui/mast_builtin_extensions.h).
inline constexpr char kAdBlockerPref[] = "mast.adblock.builtin";
// Its button was put in the bar once (it starts there; taken off by hand it
// stays off).
inline constexpr char kAdBlockerPinnedPref[] = "mast.adblock.pinned_once";
// The night paintings take turns (mast_wallpapers.h): whether they do, every
// how many days, and when the picture last changed.
inline constexpr char kWallpaperRotatePref[] = "mast.ntp.wallpaper_rotate";
inline constexpr char kWallpaperRotateDaysPref[] =
    "mast.ntp.wallpaper_rotate_days";
inline constexpr char kWallpaperRotatedAtPref[] =
    "mast.ntp.wallpaper_rotated_at";
// Alt + letter shortcuts (the blocklist panel's Shortcuts tab, design C32): a
// list of {"key": "N", "name": "NVIDIA stock", "url": "https://..."}. Each opens
// its page in a new tab, in any window (mast/browser/ui/mast_shortcuts.h).
inline constexpr char kShortcutsPref[] = "mast.shortcuts";

// A letter a shortcut may use: A to Z, except the ones Chromium has (Alt+D the
// address bar, Alt+E and Alt+F the menu; Alt+digits switch tabs). Upper case.
inline bool IsShortcutKey(std::string_view key) {
  return key.size() == 1 && key[0] >= 'A' && key[0] <= 'Z' &&
         std::string_view("DEF").find(key[0]) == std::string_view::npos;
}

// Workspaces (mast/browser/ui/mast_workspaces.h): the list, in the user's
// order, [{"id": "kqzmwrtb", "name": "Work", "icon": "", "color": 1}, ...];
// the id of the one in front; and which keys switch between them:
// "ctrl+shift" (the default), "ctrl+alt", "alt+shift" or "off". With those
// held, 1 to 9 go to a workspace, "." to the next and "," to the previous.
inline constexpr char kWorkspacesPref[] = "mast.workspaces";
// (Not under "mast.workspaces.": a name under a list's name can't be stored, the
// value is dropped without a word.)
inline constexpr char kActiveWorkspacePref[] = "mast.workspaces_active";
inline constexpr char kWorkspaceKeysPref[] = "mast.workspaces_keys";
// Stacks and split view (mast/browser/ui/mast_stacks.h): whether only the
// stack you are in stays open, and whether split view's Ctrl+F8 / Ctrl+F9
// keys are on.
inline constexpr char kStacksAccordionPref[] = "mast.stacks.accordion";
inline constexpr char kSplitKeysPref[] = "mast.split.keys";
// Dragging a tab arranges tabs: let go at an edge of the page and it is tiled
// there (mast_tiles.h); held over another tab until that one lights up, the
// two become a stack (mast_stack_drag.h). On by default.
inline constexpr char kDragToArrangePref[] = "mast.tabs.drag_to_arrange";

// Tabs put away (mast/browser/ui/mast_put_away.h): the list, and whether an
// offline copy of each page is kept with it. Two names side by side: a pref
// named under another pref's name is never stored.
inline constexpr char kPutAwayPref[] = "mast.put_away";
inline constexpr char kPutAwayCopiesPref[] = "mast.put_away_copies";

// The reading list (mast/browser/ui/mast_reading.h): which entry has which
// copy of its page, and whether copies are taken. Side by side, as above.
inline constexpr char kReadingCopiesPref[] = "mast.reading_copies";
inline constexpr char kReadingKeepCopiesPref[] = "mast.reading_keep_copies";

// Profile prefs: Mast's own, and Mast's defaults for some of Chromium's. Called
// last in RegisterProfilePrefs(), so every upstream pref is already registered.
// (Blocks live in Local State instead; see MastBlocks.)
void RegisterProfilePrefs(user_prefs::PrefRegistrySyncable* registry);

// Local State, a time: when a tarball install last asked whether a newer Mast
// is out (mast/browser/ui/mast_update_check.h).
inline constexpr char kUpdateCheckedPref[] = "mast.update_checked";

// Local State. Tab sleeping (mast/browser/ui/mast_sleep.h): how many minutes a
// tab stays in the background before it goes to sleep (15, 30, 60, 120 or
// 240), and whether a tab brought back by a restart waits until it is opened
// instead of loading in the background. Whether tabs sleep at all is
// Chromium's own Memory Saver switch; Mast turns it on once, the first time
// it runs (kSleepSetUpPref), and leaves it to the user after that.
inline constexpr char kSleepMinutesPref[] = "mast.sleep.minutes";
inline constexpr char kSleepRestoredPref[] = "mast.sleep.restored_wait";
inline constexpr char kSleepSetUpPref[] = "mast.sleep.set_up";
// The most tabs left awake at once, 0 for no limit (mast_sleep.h).
inline constexpr char kSleepMaxAwakePref[] = "mast.sleep.max_awake";
inline constexpr int kSleepMinutesDefault = 30;

// Downloads (mast/browser/ui/mast_downloads.h), in Local State: how many
// connections one download may use, how many downloads run at once (0: no
// limit), the speed limit for all of them together in KB a second (0: none),
// whether a running download keeps its part file when the browser closes, and
// whether a download that stopped goes on by itself.
inline constexpr char kDownloadConnectionsPref[] = "mast.downloads.connections";
inline constexpr char kDownloadMaxActivePref[] = "mast.downloads.max_active";
inline constexpr char kDownloadSpeedLimitPref[] = "mast.downloads.speed_limit_kb";
inline constexpr char kDownloadKeepAtExitPref[] = "mast.downloads.keep_at_exit";
inline constexpr char kDownloadAutoResumePref[] = "mast.downloads.auto_resume";
inline constexpr int kDownloadConnectionsDefault = 4;
inline constexpr int kDownloadMaxActiveDefault = 3;
// In the profile: the downloads waiting for a place in the queue, by their
// ids. (Paused like the user's own, so the list is what tells them apart.)
inline constexpr char kDownloadsHeldPref[] = "mast.downloads_held";

// Health (mast/browser/ui/mast_health.h), in Local State: what ended badly
// (the newest first), how many starts in a row followed a crash, and the last
// minute the browser was known to be running with the memory free then.
inline constexpr char kHealthEventsPref[] = "mast.health.events";
inline constexpr char kHealthUnsteadyStartsPref[] =
    "mast.health.crashes_in_a_row";
inline constexpr char kHealthAlivePref[] = "mast.health.alive";
inline constexpr char kHealthAliveFreeMbPref[] = "mast.health.alive_free_mb";
// Whether the window shows a ring when the connection goes and comes back
// (mast/browser/ui/mast_connection.h).
inline constexpr char kConnectionRingPref[] = "mast.connection_ring";

// Mast's Local State prefs: blocks (MastBlocks, shared by every profile), the
// Widevine answer (mast/common/mast_widevine_state.h), the update check and
// tab sleeping.
void RegisterLocalStatePrefs(PrefRegistrySimple* registry);

// New defaults for upstream Local State prefs (profiles hidden), called at the
// end of RegisterLocalState() once upstream has registered them.
void SetLocalStateDefaults(PrefRegistrySimple* registry);

}  // namespace mast

#endif  // MAST_BROWSER_MAST_PREFS_H_
