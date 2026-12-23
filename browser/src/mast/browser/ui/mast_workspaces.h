// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_WORKSPACES_H_
#define MAST_BROWSER_UI_MAST_WORKSPACES_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "components/tabs/public/tab_interface.h"
#include "mast/browser/ui/mast_workspace_hooks.h"
#include "ui/menus/simple_menu_model.h"

class BrowserWindowInterface;
class Profile;
class TabStripModel;

// Workspaces: named sets of tabs, one on screen at a time, switched without
// closing anything.
//
// How: each workspace is a normal browser window of the profile, and only the
// active workspace's window is shown; switching shows the other window in the
// same place and hides this one. So everything a window already does keeps
// working inside a workspace, with no code of Mast's: pinned tabs, stacks,
// split view, "Reopen closed tab", session restore. (The other ways were to
// hide tabs inside one tab strip, which means changing the tab strip itself,
// or to use one tab group per workspace, which leaves no groups for stacks.)
//
// A window that isn't a workspace's (the first window before any workspace is
// made, or one opened with "New window") is an ordinary window: always
// visible, never switched away.
//
// The list is a profile pref (mast_prefs.h, kWorkspacesPref); which window is
// which workspace's is kept with the window in the session
// (kWorkspaceExtraDataKey), so both come back after a restart.
namespace mast {

struct Workspace {
  std::string id;    // 8 letters a to z; never shown
  std::string name;  // UTF-8
  std::string icon;  // one emoji or a letter, shown beside the name; may be empty
  int color = 0;     // index into kContainerColors (the same soft set)
};

std::vector<Workspace> GetWorkspaces(Profile* profile);
std::optional<Workspace> FindWorkspace(Profile* profile, std::string_view id);
// The workspace in front; empty if there are none.
std::string ActiveWorkspace(Profile* profile);
// The workspace `browser` is the window of; empty for an ordinary window.
std::string WorkspaceOf(BrowserWindowInterface* browser);
// A workspace's window, if it has one open (shown or parked).
BrowserWindowInterface* WorkspaceWindow(Profile* profile, std::string_view id);
// How many tabs it holds (0 if its window isn't open).
int WorkspaceTabCount(Profile* profile, std::string_view id);

// Makes a workspace and switches to it. The first one ever made takes
// `from` as its window, tabs and all, if `from` is an ordinary window: the
// tabs you had become your first workspace. Later ones start with a new tab
// page. `name` empty: "Workspace N".
Workspace NewWorkspace(BrowserWindowInterface* from,
                       std::string_view name = std::string_view());
bool EditWorkspace(Profile* profile,
                   std::string_view id,
                   std::string_view name,
                   std::string_view icon,
                   int color);
bool MoveWorkspace(Profile* profile, std::string_view id, size_t to);

// Shows workspace `id` where `from` is (or where the active workspace is, if
// `from` is an ordinary window) and parks the workspace that was in front.
void SwitchToWorkspace(BrowserWindowInterface* from, const std::string& id);
// The next (+1) or previous (-1) workspace in the list, wrapping around.
void SwitchWorkspaceBy(BrowserWindowInterface* from, int step);
// The `index`th workspace (0 based); nothing if there are fewer.
void SwitchToWorkspaceAt(BrowserWindowInterface* from, size_t index);

// Moves tabs to workspace `id` without switching to it. A tab in a stack or a
// split view takes the whole stack or split along when all of it is in
// `tab_indices` (as "Move tab to another window" does).
void MoveTabsToWorkspace(BrowserWindowInterface* source,
                         const std::vector<int>& tab_indices,
                         const std::string& id);

// Takes the workspace off the list and puts its window away. For half a
// minute UndoDeleteWorkspace brings it back exactly as it was (the window
// never closed); then, or when another workspace is deleted, the window
// closes and its tabs are in "recently closed" like any closed window's.
// Deleting the last workspace keeps its window, as an ordinary one.
void DeleteWorkspace(Profile* profile, const std::string& id);
// The workspace UndoDeleteWorkspace would bring back, if there is one.
std::optional<Workspace> DeletedWorkspace(Profile* profile);
bool UndoDeleteWorkspace(Profile* profile);

// Runs `callback` whenever the list, the workspace in front, or which window
// is which workspace's changes (the toolbar's button listens).
base::CallbackListSubscription AddWorkspacesChangedCallback(
    base::RepeatingClosure callback);

// Starts workspaces for a normal window (from OnBrowserWindowReady): the
// keyboard shortcuts, and what keeps one workspace in front.
void AttachWorkspaces(BrowserWindowInterface* browser);

// "Workspaces" on the new tab button's menu: the list (switch), "New
// workspace" and "Manage workspaces". Null in a private window.
std::unique_ptr<ui::SimpleMenuModel> WorkspaceSwitcherMenu(
    BrowserWindowInterface* browser);
// "Move to workspace" on a tab's menu: the list, and "New workspace". It
// moves the tabs the menu is for (the selection, if the tab is in it).
std::unique_ptr<ui::SimpleMenuModel> WorkspaceMenuForTab(
    BrowserWindowInterface* browser,
    TabStripModel* tab_strip,
    tabs::TabHandle tab);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_WORKSPACES_H_
