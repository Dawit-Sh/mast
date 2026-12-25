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

// chrome://mast/downloads: every download with its parts and speed, and the
// download settings (resources/downloads.html; mast/browser/webui/
// mast_downloads_handler.h).
std::string DownloadsPageHtml();

// chrome://deck/health: how the last time ended, what has ended badly, the
// crash files and the connection ring (resources/health.html; mast/browser/
// webui/mast_health_handler.h).
std::string HealthPageHtml();

// chrome://deck/palette: the box of the command palette, Ctrl+E (resources/
// palette.html; shown over the window by mast/browser/ui/
// mast_command_palette.h, fed by mast/browser/webui/mast_palette_handler.h).
std::string PalettePageHtml();

// chrome://deck/history: a day, a week or a month of visits with the numbers
// behind them (resources/history.html; mast/browser/webui/
// mast_history_handler.h). Ctrl+H opens it.
std::string HistoryPageHtml();

// chrome://deck/notes: notes in Markdown, each a .md file in the profile
// (resources/notes.html; mast/browser/webui/mast_notes_handler.h).
std::string NotesPageHtml();

// chrome://deck/reading: the reading list, each page with the copy kept of
// it (resources/reading.html; mast/browser/ui/mast_reading.h).
std::string ReadingPageHtml();

// chrome://deck/bookmarks: the bookmarks with folders, tags and suggestions
// (resources/bookmarks.html; mast/browser/webui/mast_bookmarks_handler.h).
std::string BookmarksPageHtml();

// chrome://deck/feeds: the sites followed by RSS or Atom and what they
// published (resources/feeds.html; mast/browser/webui/mast_rss_handler.h).
std::string FeedsPageHtml();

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
