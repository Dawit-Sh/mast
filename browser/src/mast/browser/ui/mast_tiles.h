// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_TILES_H_
#define MAST_BROWSER_UI_MAST_TILES_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "components/tabs/public/tab_interface.h"
#include "ui/menus/simple_menu_model.h"

class BrowserWindowInterface;

namespace sessions {
class SessionCommand;
}  // namespace sessions

// Tiles: up to four tabs on screen at once, the Vivaldi way.
//
// Chromium's split view holds two tabs, and it stays what Mast uses for two
// (mast_stacks.h). Tiles are for more: select two to four tabs, right-click,
// Tile, and they share the window side by side, one above the other, or as a
// grid. The tiled tabs stay ordinary tabs in the tab strip. Going to a tab
// outside the tiles shows that tab alone; coming back to a tiled tab shows the
// tiles again. Clicking in a tile makes its tab the active one, so the address
// bar and the toolbar always speak for the tile you are in (it wears a quiet
// outline, like the pane in use of a split view). The gaps between tiles drag
// to resize.
//
// How: the active tab's page stays where Chromium puts it, in the window's
// MultiContentsView, which gives it one cell instead of the whole area
// (mast_tile_hooks.h). The other tiled tabs are shown by web views of Mast's
// own, children of the same view, one per cell. Chromium's tab strip model
// knows nothing of this, so nothing in it can disagree with it.
//
// A tab is in one set of tiles at most, and never in tiles and a Chromium
// split view at once: tiling a tab takes it out of its split, and splitting a
// tab takes it out of its tiles.
//
// Tiles come back after a restart: a window's tiles are written to the session
// file with the window's other extra data, and put back when session restore
// has brought its tabs back. A window reopened from "recently closed" comes
// back untiled.
namespace mast {

enum class TileLayout { kColumns, kRows, kGrid };

// For a normal window, from OnBrowserWindowReady. Lives until it closes.
void AttachTiles(BrowserWindowInterface* browser);

// Tiles `tabs` (two to four, all in `browser`'s window). False if it can't.
bool TileTabs(BrowserWindowInterface* browser,
              const std::vector<tabs::TabInterface*>& tabs,
              TileLayout layout);
// Every tiled tab of the window is a separate tab again.
void UntileAll(BrowserWindowInterface* browser);

// The keys (mast_stacks.cc). Tiles the selected tabs if three or four are
// selected (two as well for a grid), or lays the active tab's tiles out
// afresh. False if neither applies: the key then means Chromium's split view.
bool TileWithKeys(BrowserWindowInterface* browser, TileLayout layout);
// Back to separate tabs. False if the active tab isn't tiled.
bool UntileActiveTab(BrowserWindowInterface* browser);

// "Tile" on a tab's menu: the three layouts, for the selected tabs or for
// this tab next to what is on screen, and "Untile".
std::unique_ptr<ui::SimpleMenuModel> TileMenuForTab(
    BrowserWindowInterface* browser,
    tabs::TabHandle tab);

// The session file. The key of a window's tiles in its extra data...
inline constexpr char kTilesExtraDataKey[] = "mast_tiles";
// ...read when session restore makes the window again (its tabs come after;
// the tiles go back once they are all there)...
void TilesWindowRestored(
    BrowserWindowInterface* browser,
    const std::map<std::string, std::string>& extra_data);
// ...and written again when the file is rewritten from the open windows. Null
// for a window with no tiles. (Both through mast_workspace_hooks.h.)
std::unique_ptr<sessions::SessionCommand> TilesSessionCommand(
    BrowserWindowInterface* browser);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_TILES_H_
