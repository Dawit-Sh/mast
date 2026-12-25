// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_UI_MAST_BUILTIN_EXTENSIONS_H_
#define MAST_BROWSER_UI_MAST_BUILTIN_EXTENSIONS_H_

class Profile;

namespace mast {

// The extensions that ship inside the browser (extensions/README.md). For now
// one: uBlock Origin, the ad and tracker blocker. It sits beside the browser
// in mast-extensions/ubo/, as its makers released it, and is loaded from
// there as a built-in ("component") extension: in every profile, private
// windows and containers included, with nothing written into the profile's
// own extensions.
//
// The id comes from the key in extensions/ublock-origin/extension.json, and
// Chromium's list of allowed built-in extensions names it too
// (remote/make-patches.py checks that the three agree).
inline constexpr char kAdBlockerId[] = "hfncgbhoeddjfdjocjbffdmnfkoogjbe";
inline constexpr char kAdBlockerFolder[] = "ubo";

// Loads them into `profile` (its normal profile, for a private window) unless
// they are there already or kAdBlockerPref says no. Asked when a window
// opens; the manifest is read off the UI thread, so the extension is there a
// moment later. A build that was made without the folder loads nothing.
void LoadBuiltInExtensions(Profile* profile);

// Turns the built-in ad blocker on or off for `profile`, now and for later
// starts (kAdBlockerPref).
void SetAdBlocker(Profile* profile, bool on);

}  // namespace mast

#endif  // MAST_BROWSER_UI_MAST_BUILTIN_EXTENSIONS_H_
