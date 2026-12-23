// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_ONE_ROW_TOOLBAR_H_
#define MAST_BROWSER_UI_MAST_ONE_ROW_TOOLBAR_H_

class BrowserView;
class BrowserWindowInterface;

namespace gfx {
class Point;
}  // namespace gfx

namespace mast {

// Called once a browser window and its toolbar exist (from
// EmbedderBrowserWindowFeatures::InitPostWindowConstruction). In the one-row
// window the toolbar reads: back, address (fixed width), forward, menu.
void OnBrowserWindowReady(BrowserWindowInterface* browser);

// Whether `point` (in the coordinates of `browser_view`'s parent, as
// BrowserView::NonClientHitTest gets it) is in the one-row window's row but
// beside the toolbar, and so, the tabs having been asked first, on the row's
// free end. On Windows that is where minimise, maximise and close sit.
// BrowserView hands such a point to the frame instead of calling it the
// page's, so the buttons hit-test as themselves and Windows 11 shows Snap
// Layouts on maximise. (In two rows the buttons are above the toolbar, which
// Chromium already leaves to the frame.)
bool IsOneRowFrameSpace(BrowserView* browser_view, const gfx::Point& point);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_ONE_ROW_TOOLBAR_H_
