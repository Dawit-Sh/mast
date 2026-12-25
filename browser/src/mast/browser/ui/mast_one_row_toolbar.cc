// Copyright 2026 The Mast Authors

#include "mast/browser/ui/mast_one_row_toolbar.h"

#include <memory>
#include <optional>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"

#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/toolbar_button_provider.h"
#include "chrome/browser/ui/views/frame/top_container_view.h"
#include "chrome/browser/ui/views/location_bar/location_bar_view.h"
#include "chrome/browser/ui/views/toolbar/reload_button.h"
#include "chrome/browser/ui/views/toolbar/toolbar_button.h"
#include "chrome/browser/ui/views/toolbar/toolbar_view.h"
#include "components/bookmarks/common/bookmark_bar_visibility_state.h"
#include "components/bookmarks/common/bookmark_pref_names.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"
#include "mast/browser/containers/mast_containers.h"
#include "mast/browser/mast_prefs.h"
#include "mast/browser/mast_theme.h"
#include "mast/browser/mast_wallpapers.h"
#include "mast/browser/ui/mast_builtin_extensions.h"
#include "mast/browser/ui/mast_container_chip.h"
#include "mast/browser/ui/mast_container_ui.h"
#include "mast/browser/ui/mast_shortcuts.h"
#include "mast/browser/ui/mast_connection_ring.h"
#include "mast/browser/ui/mast_downloads.h"
#include "mast/browser/ui/mast_reading.h"
#include "mast/browser/ui/mast_command_palette.h"
#include "mast/browser/ui/mast_health.h"
#include "mast/browser/ui/mast_sleep.h"
#include "mast/browser/ui/mast_stacks.h"
#include "mast/browser/ui/mast_tiles.h"
#include "mast/browser/ui/mast_tab_bar.h"
#include "mast/browser/ui/mast_update_check.h"
#include "mast/browser/ui/mast_widevine.h"
#include "mast/browser/ui/mast_workspace_button.h"
#include "mast/browser/ui/mast_workspaces.h"
#include "mast/common/mast_features.h"
#include "mast/common/mast_product.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/layout/flex_layout_types.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"

namespace mast {

namespace {

// Mast has no bookmarks bar (saved sites live on the new tab page, and its
// toggle is gone from the menu and Ctrl+Shift+B). Profiles that showed it keep
// it hidden.
void HideBookmarksBar(PrefService* prefs) {
  if (prefs->FindPreference(bookmarks::prefs::kShowBookmarkBar)) {
    prefs->SetBoolean(bookmarks::prefs::kShowBookmarkBar, false);
  }
  if (prefs->FindPreference(bookmarks::prefs::kBookmarkBarVisibilityState)) {
    prefs->SetInteger(
        bookmarks::prefs::kBookmarkBarVisibilityState,
        static_cast<int>(bookmarks::BookmarkBarVisibilityState::kAlwaysHide));
  }
}

// Opens the welcome page: a lone new tab page becomes it; otherwise it opens
// in a new tab.
void OpenWelcome(base::WeakPtr<BrowserWindowInterface> weak) {
  BrowserWindowInterface* browser = weak.get();
  if (!browser) {
    return;
  }
  TabStripModel* tabs = browser->GetTabStripModel();
  content::WebContents* only =
      tabs && tabs->count() == 1 ? tabs->GetActiveWebContents() : nullptr;
  const bool lone_new_tab = only && only->GetVisibleURL().SchemeIs("chrome") &&
                            only->GetVisibleURL().host() == "newtab";
  browser->OpenGURL(GURL(std::string(kPagesUrl) + "welcome"),
                    lone_new_tab ? WindowOpenDisposition::kCurrentTab
                                 : WindowOpenDisposition::kNewForegroundTab);
}

// The welcome page (designs C25, C26), once per profile, in its first normal
// window, after the window's startup tabs are in. A profile that never had a
// picture starts on the default built-in one (mast_wallpapers.h), so the
// welcome page and the new tab page open on it.
void MaybeWelcome(BrowserWindowInterface* browser) {
  Profile* profile = browser->GetProfile();
  PrefService* prefs = profile->GetPrefs();
  if (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      profile->IsOffTheRecord() || prefs->GetBoolean(kWelcomedPref)) {
    return;
  }
  prefs->SetBoolean(kWelcomedPref, true);
  if (prefs->GetInteger(kWallpaperPref) == 0) {
    UseWallpaperPreset(profile, kDefaultWallpaperPreset,
                       base::BindOnce(
                           [](base::WeakPtr<BrowserWindowInterface> weak, bool) {
                             OpenWelcome(weak);
                           },
                           browser->GetWeakPtr()));
    return;
  }
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&OpenWelcome, browser->GetWeakPtr()));
}

}  // namespace

bool IsOneRowFrameSpace(BrowserView* browser_view, const gfx::Point& point) {
  if (!IsOneRowWindow() || !browser_view || !browser_view->GetTabStripVisible()) {
    return false;
  }
  views::View* top = browser_view->top_container();
  ToolbarView* toolbar = browser_view->toolbar();
  if (!top || !toolbar || !toolbar->GetVisible() || toolbar->parent() != top) {
    return false;
  }
  gfx::Point in_top(point);
  views::View::ConvertPointToTarget(browser_view->parent(), top, &in_top);
  // The row runs from the top of the window to the toolbar's lower edge.
  const gfx::Rect bar = toolbar->bounds();
  return in_top.y() >= 0 && in_top.y() < bar.bottom() &&
         (in_top.x() < bar.x() || in_top.x() >= bar.right());
}

void OnBrowserWindowReady(BrowserWindowInterface* browser) {
  // Customize's palette and backdrop, before the window first paints. Later
  // picks apply from the new tab page (mast_ui.cc).
  if (browser && browser->GetProfile()) {
    ApplyTheme(browser->GetProfile()->GetPrefs());
    HideBookmarksBar(browser->GetProfile()->GetPrefs());
    // The night paintings take turns (mast_wallpapers.h); a window opening is
    // one of the two moments the next one can come in.
    RotateWallpaperIfDue(browser->GetProfile(), base::DoNothing());
    // uBlock Origin, the ad blocker that ships inside the browser.
    LoadBuiltInExtensions(browser->GetProfile());
    MaybeWelcome(browser);
  }
  // The user's Alt + letter shortcuts, in every normal window.
  MastShortcuts::Attach(browser);
  // Workspaces (switching keys, one workspace in front), stacks and split
  // view's keys, tiles. Containers: the folders of ones deleted last time go
  // now, before a tab could use them (once per profile is enough; again is
  // free).
  AttachWorkspaces(browser);
  AttachStacks(browser);
  AttachTiles(browser);
  // Tab sleeping: the settings are in place before the window has a tab.
  StartSleep();
  if (browser && browser->GetProfile()) {
    // Downloads: several connections, a queue, and going on after a stop.
    StartDownloads(browser->GetProfile());
    // The reading list: a page added to it gets a copy kept.
    StartReading(browser->GetProfile());
    FinishRemovedContainers(browser->GetProfile());
    // And the temporary ones forget when their last tab has closed.
    WatchContainers(browser->GetProfile());
  }
  // Widevine on request (Spotify, Netflix), and the tarball's update check:
  // once for the whole browser.
  MastWidevine::Start();
  MastUpdateCheck::Start();
  StartHealth();
  AttachConnectionRing(browser);
  AttachCommandPalette(browser);
  if (!IsOneRowWindow() || !browser ||
      browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) {
    return;
  }
  // Customize's "Tab bar on websites" for this window.
  MastTabBar::Attach(browser);
  BrowserView* browser_view = BrowserView::GetBrowserViewForBrowser(browser);
  ToolbarView* toolbar = browser_view ? browser_view->toolbar() : nullptr;
  LocationBarView* location_bar =
      toolbar ? toolbar->location_bar_view() : nullptr;
  if (!location_bar) {
    return;
  }

  // The address bar has a fixed width instead of filling the row: the tabs
  // take the room (the layout puts the toolbar at the end of the tab row).
  location_bar->SetPreferredSize(
      gfx::Size(kOneRowLocationBarWidth,
                location_bar->GetPreferredSize().height()));
  location_bar->SetProperty(
      views::kFlexBehaviorKey,
      views::FlexSpecification(views::MinimumFlexSizeRule::kPreferred,
                               views::MaximumFlexSizeRule::kPreferred));

  // The workspace this window is, before the back button: a dot in its
  // colour, the list on a click. Hidden until there is a workspace
  // (mast_workspace_button.h). Not in a private window.
  if (!browser->GetProfile()->IsOffTheRecord()) {
    ToolbarButtonProvider* buttons = toolbar;
    views::View* back = buttons->GetBackButton();
    const std::optional<size_t> before =
        back ? toolbar->GetIndexOf(back) : std::nullopt;
    if (before) {
      toolbar->AddChildViewAt(std::make_unique<MastWorkspaceButton>(browser),
                              *before);
    }
  }

  // back, address, forward (the design's ← [ address ☆ ] →), then the rest
  // (extensions, downloads, the menu). Forward starts before the address bar,
  // so taking it out moves the bar one place left: its new place is the bar's
  // old index. (Bar + 1 put it after the extensions.)
  if (views::View* forward = toolbar->forward_button()) {
    const std::optional<size_t> at = toolbar->GetIndexOf(location_bar);
    const std::optional<size_t> from = toolbar->GetIndexOf(forward);
    if (at && from) {
      toolbar->ReorderChildView(forward, *from < *at ? *at : *at + 1);
    }
  }
  // The container of the tab in front, by name, after the address group
  // (mast_container_chip.h). Hidden for a plain tab. Not in a private window.
  if (!browser->GetProfile()->IsOffTheRecord()) {
    views::View* last = toolbar->forward_button();
    if (!last) {
      last = location_bar;
    }
    if (const std::optional<size_t> at = toolbar->GetIndexOf(last)) {
      toolbar->AddChildViewAt(std::make_unique<MastContainerChip>(browser),
                              *at + 1);
    }
  }
  // No reload button in the one row; Ctrl+R and F5 still reload.
  if (views::View* reload = toolbar->reload_button()) {
    reload->SetVisible(false);
  }
  toolbar->InvalidateLayout();
  browser_view->InvalidateLayout();
}

}  // namespace mast
