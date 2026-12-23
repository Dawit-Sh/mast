// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_MAST_PAGES_H_
#define MAST_BROWSER_MAST_PAGES_H_

#include <string>
#include <string_view>


namespace mast {

struct BlockMatch;
struct PageBackdrop;

// The block page shown in place of a blocked site.
// `backdrop` is Customize's picture, if there is one (mast_page_backdrop.h).
// `label` leads the status line: "Blocked until midnight", or for YouTube's
// Music only, "Music only until midnight".
std::string BlockPageHtml(std::string_view host,
                          const BlockMatch& match,
                          const PageBackdrop& backdrop,
                          std::string_view label = "Blocked");

// The same page for sites on the always-on lists (mast_feeds.h): just
// "This site is blocked", with no end time and no reason.
std::string QuietBlockPageHtml(std::string_view host,
                               const PageBackdrop& backdrop);

// chrome://mast: the blocklist, every category and site.
// `as_new_tab` titles it "New Tab" so tabs and history read naturally.
std::string StartPageHtml(bool as_new_tab);

// chrome://mast/spaces: workspaces, containers, and the settings of stacks and
// split view (resources/spaces.html; mast/browser/webui/mast_spaces_handler.h).
std::string SpacesPageHtml();

// mast://mast/welcome: the first-run page (designs C25, C26), on the picture:
// a welcome, one-click import from another browser (mast/browser/import),
// done. `wallpaper` is the picture's version (0: none); `credit` its photo
// credit, if it's a built-in one.
std::string WelcomePageHtml(int wallpaper, std::string_view credit);

// The new tab page: saved sites as a desktop of icons, plus widgets (clock,
// and one button that blocks every distraction).
// `wallpaper` is the Customize image's version (kWallpaperPref; 0 is none).
// `wallpaper_top` is how far the image starts above the page (WallpaperTop()).
// `light_image` is the Customize tone (kWallpaperTonePref).
std::string DesktopPageHtml(int wallpaper, int wallpaper_top, bool light_image);

// The palette in use as CSS custom properties (":root{--bg:...}"), for
// pages already open when the palette changes.
std::string PaletteCss();

}  // namespace mast

#endif  // MAST_BROWSER_MAST_PAGES_H_
