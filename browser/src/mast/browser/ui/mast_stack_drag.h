// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_STACK_DRAG_H_
#define MAST_BROWSER_UI_MAST_STACK_DRAG_H_

class TabDragContext;
struct DragSessionData;

namespace gfx {
class Point;
}  // namespace gfx

// Stacking by dragging: hold a tab over another tab until that one lights up,
// let go, and the two are a stack (mast_stacks.h). Over a tab that is in a
// stack already, or over a stack's name (all there is of a folded stack), the
// tab joins that stack.
//
// Chromium's tab strip makes room for a dragged tab as it goes, so there is
// no "on top of another tab" to let go at: the other tab has moved away by
// then. So the gesture is a rest. When the dragged tab covers part of another
// tab and the pointer stops for a moment, that tab lights up, and while it is
// lit the tabs keep their places. Let go and they are stacked; move on and
// the light goes out and the tabs make room again.
//
// Only with "Drag tabs to tile and to stack" on (mast_prefs.h,
// kDragToArrangePref). Pinned tabs, the tabs of a split view and a stack
// dragged by its name are left alone.
//
// Nothing here but forward declarations: Chromium's drag code includes it.
namespace mast {

// From the tab strip's drag, each time the dragged tabs move along
// `context`'s tab strip. True while a tab is lit: the other tabs then keep
// their places.
bool StackDragHolds(TabDragContext* context,
                    const DragSessionData& data,
                    const gfx::Point& point_in_screen);

// The drag is over. `dropped`: the tabs were let go, not called back (Esc).
void StackDragEnded(bool dropped);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_STACK_DRAG_H_
