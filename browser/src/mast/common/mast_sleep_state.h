// Copyright 2026 The Mast Authors

#ifndef MAST_COMMON_MAST_SLEEP_STATE_H_
#define MAST_COMMON_MAST_SLEEP_STATE_H_

namespace mast {

// Tab sleeping, as Chromium's own policies see it. Mast's settings live in the
// browser (mast/browser/ui/mast_sleep.h), which publishes them here for:
//   - MemorySaverModePolicy, which puts a background tab to sleep after a time
//     (Chromium's own times are 2 to 6 hours);
//   - BackgroundTabLoadingPolicy, which loads the tabs a restart brings back
//     (Chromium loads up to 20 of them in the background).
// Base-only, so any upstream target can depend on it.

// Minutes a tab stays in the background before it goes to sleep. 0 until Mast
// has published its setting; Chromium's own time applies until then.
int SleepAfterMinutes();
void SetSleepAfterMinutes(int minutes);

// True if a tab brought back by a restart waits until it is opened, instead of
// loading in the background.
bool RestoredTabsWait();
void SetRestoredTabsWait(bool wait);

}  // namespace mast

#endif  // MAST_COMMON_MAST_SLEEP_STATE_H_
