// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_PUT_AWAY_H_
#define MAST_BROWSER_UI_MAST_PUT_AWAY_H_

#include <memory>
#include <string>

#include "base/values.h"
#include "components/tabs/public/tab_interface.h"
#include "ui/menus/simple_menu_model.h"

class BrowserWindowInterface;
class Profile;

namespace mast {

// Putting tabs away. A window's tabs become a list on chrome://mast/spaces
// ("Put away"): the tabs close, so their memory is free, and the list keeps
// each one's address, title and container. From the list a tab opens again in
// its container, one at a time or a whole group at once; a group opened at
// once comes back asleep, each tab loading when it is first looked at, so
// thirty tabs coming back cost no more than one.
//
// The list is stored with the profile (kPutAwayPref, mast_prefs.h), newest
// group first:
//   {"id": "<32 hex>", "when": <ms since 1970>, "workspace": "Home",
//    "tabs": [{"n": 0, "url": "...", "title": "...",
//              "container": "<id>",     // if it was in one
//              "copy": "0.mhtml"}]}     // if an offline copy was kept
// "n" numbers a group's tabs once and for good, so a tab keeps its number
// when its neighbours leave the list.
//
// Offline copies (kPutAwayCopiesPref, off unless the user turns it on): the
// page as it was when it was put away, kept in the profile folder
// ("Mast Put Away/<group>/<n>.mhtml") and readable with no connection. Never
// for a tab in a temporary container, which is meant to leave nothing on the
// disk, and not for a sleeping tab, which has no page to copy.
//
// Not in private windows.

bool PutAwayAvailable(Profile* profile);

// How many of the window's tabs PutWindowTabsAway would take.
int PutAwayCount(BrowserWindowInterface* browser);

// Puts away every tab of the window that shows a web page and isn't pinned,
// closes its empty tabs with them, and shows the list (`show_list` false:
// the caller is the list's own page). Pinned tabs and Mast's own pages stay.
// Returns how many went on the list.
int PutWindowTabsAway(BrowserWindowInterface* browser, bool show_list = true);

// Just this tab (pinned or not). False if it shows nothing to keep.
bool PutTabAway(tabs::TabInterface* tab);

// The list as stored, for the page.
base::ListValue PutAwayList(Profile* profile);

// Opens tab `n` of group `group` in `browser`'s window, in its container if
// that still exists, and takes it off the list (its offline copy goes with
// it). `n` < 0: the whole group, asleep, behind the tab in front.
void OpenPutAway(BrowserWindowInterface* browser,
                 const std::string& group,
                 int n,
                 bool foreground);

// Takes tab `n` of `group` (`n` < 0: the whole group) off the list without
// opening it.
void ForgetPutAway(Profile* profile, const std::string& group, int n);

// Opens the offline copy of tab `n` of `group`, if it has one. The tab stays
// on the list.
void OpenPutAwayCopy(BrowserWindowInterface* browser,
                     const std::string& group,
                     int n);

// "Put away" on a tab's menu.
std::unique_ptr<ui::SimpleMenuModel> PutAwayMenuForTab(
    BrowserWindowInterface* browser,
    tabs::TabHandle tab);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_PUT_AWAY_H_
