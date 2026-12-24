// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_TILE_HOOKS_H_
#define MAST_BROWSER_UI_MAST_TILE_HOOKS_H_

#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"

namespace content {
class WebContents;
}  // namespace content

namespace views {
class View;
}  // namespace views

// The places Chromium calls into tiles (mast_tiles.h). Kept apart, with
// nothing but forward declarations, so the window code that includes it pulls
// in nothing else.
namespace mast {

// Chromium is about to show `contents` in one of its own views (the tab became
// the active one, or a pane of Chromium's split view). A page can sit in one
// view only, so a tile that shows it lets go first.
void ReleaseTile(content::WebContents* contents);

// MultiContentsView, laid out at `size`, is giving the active tab's page
// `rect`. With tiles on screen the page gets its own cell of `rect` (returned)
// and the other tiles take the rest; otherwise `rect` comes back as it is.
gfx::Rect TileCell(const views::View* multi_contents_view,
                   const gfx::Size& size,
                   const gfx::Rect& rect);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_TILE_HOOKS_H_
