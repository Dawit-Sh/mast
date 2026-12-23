// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_MENU_IDS_H_
#define MAST_BROWSER_UI_MAST_MENU_IDS_H_

namespace mast {

// The rows Mast adds to Chromium's menus (a tab's menu, the new tab button's)
// are submenus with their own delegate, so Chromium's code only ever sees the
// row itself. These are the rows' ids, well clear of Chromium's command ids
// (chrome/app/chrome_command_ids.h ends below 58000) and of the tab menu's
// own (TabStripModel::ContextMenuCommand, small numbers).
inline constexpr int kMastMenuRowFirst = 59000;
inline constexpr int kContainerMenuRow = 59001;
inline constexpr int kWorkspaceMenuRow = 59002;
inline constexpr int kStackMenuRow = 59003;
inline constexpr int kMastMenuRowLast = 59099;

constexpr bool IsMastMenuRow(int command_id) {
  return command_id >= kMastMenuRowFirst && command_id <= kMastMenuRowLast;
}

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_MENU_IDS_H_
