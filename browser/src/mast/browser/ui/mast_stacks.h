// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_STACKS_H_
#define MAST_BROWSER_UI_MAST_STACKS_H_

class BrowserWindowInterface;

// Tab stacks and split view, the Vivaldi way, on what Chromium already has.
//
// A stack is a Chromium tab group. What makes it a stack is how it behaves:
// with "accordion" on (mast_prefs.h, kStacksAccordionPref; the default), only
// the stack you are in stays open. Going to a tab outside it folds it back to
// its name, and going into a folded stack opens it (Chromium does that part).
// Off, stacks are Chromium's groups, opened and folded by hand.
//
// Split view is Chromium's own (two tabs in one window, side by side or one
// above the other; drag a tab to the page's edge, or Alt+Shift+N). Mast adds
// the keys Vivaldi users know, for the active tab (kSplitKeysPref):
//   Ctrl+F9        side by side (splits with a new tab, or turns a split)
//   Ctrl+F8        one above the other
//   Ctrl+Shift+F9  swap the two sides
//   Ctrl+Shift+F8  back to two separate tabs
// With three or four tabs selected, or in a tab that is tiled, the same keys
// arrange tiles instead, and Ctrl+F7 makes a grid (mast_tiles.h).
namespace mast {

// For a normal window, from OnBrowserWindowReady. Lives until it closes.
void AttachStacks(BrowserWindowInterface* browser);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_STACKS_H_
