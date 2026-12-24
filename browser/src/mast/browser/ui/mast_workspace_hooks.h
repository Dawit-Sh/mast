// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_WORKSPACE_HOOKS_H_
#define MAST_BROWSER_UI_MAST_WORKSPACE_HOOKS_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

class BrowserWindowInterface;
class Profile;

namespace sessions {
class SessionCommand;
}  // namespace sessions

// The places Chromium calls into workspaces (mast_workspaces.h). Kept apart,
// with nothing but forward declarations, so the session and window code that
// includes it pulls in nothing else.
namespace mast {

// The key of a window's workspace in the session's and a closed window's
// extra data.
inline constexpr char kWorkspaceExtraDataKey[] = "mast_workspace";

// A window made from saved data (session restore's CreateRestoredBrowser, and
// BrowserLiveTabContext::Create for "Reopen closed window"): if the data
// names a workspace that still exists and has no window, the window is that
// workspace's again.
void WorkspaceWindowRestored(
    BrowserWindowInterface* browser,
    const std::map<std::string, std::string>& extra_data);

// Session restore is about to show a window it restored (ShowBrowser). False
// for the window of a workspace that isn't the one in front: it stays hidden
// until it is switched to.
bool ShowsRestoredWindow(BrowserWindowInterface* browser);

// Session restore has made every window and is about to activate `browser`.
// Makes sure a window is on screen (the active workspace's, or failing that
// another workspace's) and returns the window to activate instead, which is
// never a hidden one.
BrowserWindowInterface* WorkspacesRestored(Profile* profile,
                                           BrowserWindowInterface* browser);

// A window's workspace, for a closed window's entry
// (BrowserLiveTabContext::GetExtraDataForWindow)...
void AddWorkspaceExtraData(BrowserWindowInterface* browser,
                           std::map<std::string, std::string>* extra_data);
// ...and for the session file when it is rewritten from the open windows
// (SessionServiceBase::BuildCommandsForBrowser). Null for a window outside
// workspaces.
std::unique_ptr<sessions::SessionCommand> WorkspaceSessionCommand(
    BrowserWindowInterface* browser);
// That, and the window's tiles (mast_tiles.h): what Mast adds to a window in
// the rewritten session file.
std::vector<std::unique_ptr<sessions::SessionCommand>> WindowSessionCommands(
    BrowserWindowInterface* browser);

// The user is closing a window that still has tabs (the close button, Alt+F4,
// "Close window"; BrowserView::OnWindowCloseRequested). True if Mast dealt
// with it and the window must not close:
//   - other workspaces are parked behind this window and it is the last one
//     on screen: Mast quits instead, the way closing the only window does,
//     so every workspace is saved and comes back;
//   - it is a workspace's window and other windows are on screen: it is
//     parked (hidden) with its tabs, not closed.
bool WorkspaceCloseRequested(BrowserWindowInterface* browser);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_WORKSPACE_HOOKS_H_
