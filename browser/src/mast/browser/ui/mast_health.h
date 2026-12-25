// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_HEALTH_H_
#define MAST_BROWSER_UI_MAST_HEALTH_H_

#include <string>
#include <string_view>

#include "base/time/time.h"
#include "base/values.h"

class BrowserWindowInterface;

namespace mast {

// What the browser does when something ends badly, and what it remembers of it.
//
// The browser itself closing without warning (a crash, a power cut, the
// computer freezing, Windows ending it for lack of memory):
//   - Chromium opens an empty window after that and shows a bubble offering to
//     bring the tabs back. Here the tabs come back by themselves, in their
//     windows, workspaces and containers, as after any other start, and a bar
//     says what happened (RestoreAfterCrash, ShowCrashNote).
//   - Unless it happened twice in a row, with the second time soon after the
//     start: then the tabs themselves may be the cause, so the browser opens
//     without them and the bar offers to bring them back.
//
// A page, the graphics process or a helper process ending badly: the browser
// goes on, and the event is written down (what, when, why, and for a page its
// site unless the window was private).
//
// The list is kept in Local State (kHealthEventsPref), newest first, and shown
// on chrome://deck/health (webui/mast_health_handler.h). Nothing in it leaves
// the computer.

// For StartupBrowserCreatorImpl::DetermineBrowserOpenBehavior, on a start that
// follows a crash: whether to bring the last session back as on any other
// start. Notes the crash the first time it is asked.
bool RestoreAfterCrash();

// For AddInfoBarsIfNecessary, in place of Chromium's "restore pages?" bubble:
// shows the bar described above on `browser`'s tab. Always true (the bubble
// is never wanted).
bool ShowCrashNote(BrowserWindowInterface* browser);

// Starts watching for processes that end badly, and the once-a-minute note of
// the time and free memory that tells, after a crash, when it happened and
// whether memory was short. Once for the whole browser; again is free.
void StartHealth();

// How this start began.
struct HealthStart {
  bool after_crash = false;  // the last time ended without warning
  bool restored = false;     // and the tabs were brought back by themselves
  int in_a_row = 0;          // how many starts in a row followed a crash
};
HealthStart HealthOfThisStart();

// The list, newest first: {at (ms since 1970), kind ("browser", "page",
// "graphics", "helper"), why ("crashed", "memory", "start", "integrity"),
// site, what, free (MB of memory free shortly before, browser only)}.
base::ListValue HealthEvents();
void ClearHealthEvents();

// Adds an event. `site` and `what` may be empty.
void AddHealthEvent(std::string_view kind,
                    std::string_view why,
                    std::string_view site,
                    std::string_view what,
                    base::Time at = base::Time(),
                    int free_mb = -1);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_HEALTH_H_
