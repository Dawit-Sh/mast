// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_WINDOW_DRAG_H_
#define MAST_BROWSER_UI_MAST_WINDOW_DRAG_H_

namespace views {
class Widget;
}  // namespace views

// A window dragged by its tab keeps its size, is back exactly where it was if
// the drag is called off (Esc), and is never left hidden.
//
// Chromium starts such a drag by placing the window under the pointer again,
// with its size taken in device-independent pixels. On a screen scaled to
// 125% or 150% three things follow.
//  - The size is rounded up on the way there and back, so the window grows a
//    pixel or two with every drag, and a window made for a tab pulled out of
//    another is a pixel or two bigger than the one the tab came from.
//  - Esc returns the window to where that placing put it, which is off by
//    however far the pointer had moved before the drag began, not to where
//    it was.
//  - Esc hides a window that was made during the drag, because the tab goes
//    back to the window it came from and the new one closes. But if that
//    window has closed meanwhile (its only tab was dragged into another
//    window's tab strip and out again), the tab has nowhere to go back to,
//    stays in the new window, and the new window stays hidden: a tab that is
//    open and cannot be reached.
//
// So the window's real pixels are written down when the drag begins, its size
// is put right after Chromium places it, a drag that is called off puts the
// window back on those pixels, and a window left hidden with the tabs in it
// is shown, where the one it stands in for was. Windows only; elsewhere these
// do nothing.
//
// Nothing here but forward declarations: Chromium's drag code includes it.
namespace mast {

// A tab drag begins, from a tab of `source`.
void WindowDragBegins(views::Widget* source);

// Chromium is about to place `window` for the drag. `fresh`: the window was
// made for this drag (a tab pulled out of its window).
void WindowDragPlaces(views::Widget* window, bool fresh);

// It has placed it: `window` has the size it is meant to have again.
void WindowDragPlaced(views::Widget* window);

// The drag is over. `called_off`: the tabs went back where they came from
// (Esc). `holder`: the window the dragged tabs ended in, if the drag ended
// with them in one and was not called off.
void WindowDragEnded(bool called_off, views::Widget* holder);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_WINDOW_DRAG_H_
