// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_CONNECTION_RING_H_
#define MAST_BROWSER_UI_MAST_CONNECTION_RING_H_

class BrowserWindowInterface;

namespace mast {

// Shows the connection (mast/browser/mast_connection.h) on a window: a quiet
// ring around the whole window and "No connection" at the bottom while the
// internet can't be reached, then a green ring and "Back online" for a moment
// when it can again.
//
// It is one view over the window, drawn once for each state: everything that
// moves is the compositor fading a layer, so nothing is repainted while it
// shows and it costs nothing while it doesn't. Clicks go through it. Never
// ember: that colour means blocked.
//
// Once for each window (OnBrowserWindowReady).
void AttachConnectionRing(BrowserWindowInterface* browser);

// How many windows show the ring now.
int ConnectionRingsShowing();

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_CONNECTION_RING_H_
