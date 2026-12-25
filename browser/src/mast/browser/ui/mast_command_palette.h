// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_COMMAND_PALETTE_H_
#define MAST_BROWSER_UI_MAST_COMMAND_PALETTE_H_

#include "mast/common/mast_product.h"

class BrowserWindowInterface;

namespace content {
class WebContents;
}  // namespace content

namespace mast {

// The command palette: Ctrl+E (or F2) opens one box over the window that
// finds and does everything by typing. Open tabs in every window and
// workspace (asleep ones marked), workspaces, recently closed tabs, bookmarks,
// history, and every command (new private window, manage profiles, sleep the
// other tabs, split view...).
//
// What is shown is a page (resources/palette.html, chrome://deck/palette) in
// a small window of its own over the browser window; the page's backend is
// mast/browser/webui/mast_palette_handler.h. The page is kept loaded for two
// minutes after the palette closes, so opening it again is instant, and then
// let go, so it costs nothing while it isn't used.
//
// Ctrl+E was "focus the address bar for a search" in Chromium, which Ctrl+K
// still does.

inline constexpr char kPaletteUrl[] = "chrome://" MAST_PAGES_HOST "/palette";

// For a normal window, from OnBrowserWindowReady: the keys.
void AttachCommandPalette(BrowserWindowInterface* browser);

void ShowCommandPalette(BrowserWindowInterface* browser);
void CloseCommandPalette(BrowserWindowInterface* browser);
bool CommandPaletteShowing(BrowserWindowInterface* browser);

// The window whose palette shows `contents`; null if it is some other page.
BrowserWindowInterface* CommandPaletteWindowOf(content::WebContents* contents);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_COMMAND_PALETTE_H_
