// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_READING_H_
#define MAST_BROWSER_UI_MAST_READING_H_

#include <string>

#include "base/values.h"

class BrowserWindowInterface;
class GURL;
class Profile;

namespace mast {

// The reading list: pages to read later, each with a copy of the page as it
// was, so it can still be read when the site has taken it down.
//
// The list itself is Chromium's (components/reading_list): "Add tab to
// reading list" on a tab's menu, the command palette and the page
// chrome://deck/reading all fill the same one. What is added here:
//
//   - A copy of each page (MHTML, one file, no scripts when it is opened),
//     in the profile folder "Deck Reading/<32 hex>.mhtml". It is taken when
//     the page is added, from the tab that shows it, once that tab has
//     loaded. An entry added as a bare link gets its copy the first time it
//     is asked for ("Keep a copy" loads it in a background tab).
//   - kReadingCopiesPref (mast_prefs.h), a dictionary, says which entry has
//     which copy: {"<url>": {"file": "<32 hex>.mhtml", "when": <ms since
//     1970>, "size": <bytes>}}. The names are made up here and checked every
//     time one is opened.
//   - kReadingKeepCopiesPref: whether copies are taken at all (on).
//
// No copy is ever taken of a blocked site (it shows the block page), of a
// tab in a temporary container (meant to leave nothing on the disk) or of an
// error page. A copy is no way around a block: the copy of a site blocked
// since opens as the site, and so shows the block page.
//
// Not in private windows.
bool ReadingAvailable(Profile* profile);

// Starts watching the list for this profile: a page added gets its copy, an
// entry removed loses it. Once a profile; more calls do nothing.
void StartReading(Profile* profile);

// Adds `url` (http or https) with `title` (empty: the title of an open tab
// showing it, or the address). False if it can't be on the list.
bool AddToReadingList(Profile* profile,
                      const GURL& url,
                      const std::string& title);

// Adds the page of the tab in front. False if it has nothing to add.
bool AddFrontTabToReadingList(BrowserWindowInterface* browser);

// What the page shows:
//   {"loaded": true, "keep": true, "bytes": <all copies>,
//    "entries": [{"url", "title", "site", "added": <ms>, "read": false,
//                 "copy": {"when": <ms>, "size": <bytes>}}]}   newest first
base::DictValue ReadingListForPage(Profile* profile);

// Takes (again) the copy of `url`'s page: from an open tab showing it, or by
// loading it in a background tab of `browser`'s window that closes once the
// copy is made.
void KeepReadingCopy(BrowserWindowInterface* browser, const GURL& url);

// Opens the copy of `url` in a new tab, if it has one.
void OpenReadingCopy(BrowserWindowInterface* browser, const GURL& url);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_READING_H_
