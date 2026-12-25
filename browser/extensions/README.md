# Extensions that ship inside the browser

Each folder here is one extension the browser comes with: the release file exactly as its
makers published it, and an `extension.json` that says what it is.

| Folder | What | From | Licence |
|---|---|---|---|
| `ublock-origin/` | uBlock Origin 1.78.2, the ad and tracker blocker | [github.com/gorhill/uBlock](https://github.com/gorhill/uBlock), release [1.78.2](https://github.com/gorhill/uBlock/releases/tag/1.78.2), file `uBlock0_1.78.2.chromium.zip` | GPL-3.0 (the same as this browser); its source is that repository at that tag |

## How it gets into the browser

1. `remote/build-extensions.py` checks the zip against the SHA-256 in `extension.json`,
   unpacks it into `<build folder>/mast-extensions/<folder>/`, and adds one thing to its
   `manifest.json`: the `key` from `extension.json`. Nothing else in the extension is
   changed. `win/build.ps1` runs it before the build.
2. The installer packs that folder (`remote/make-patches.py` writes the list from the zip).
3. The browser loads it from beside itself as a built-in ("component") extension
   (`src/mast/browser/ui/mast_builtin_extensions.cc`), in every profile, private windows
   and containers included. It does not show in the list of installed extensions and
   can't be removed there; its button and its own settings are the way to turn it off for
   a site or altogether.
4. Its button is put in the bar once, the first time it loads in a profile (setting
   `mast.adblock.pinned_once`); taken off the bar by hand, it stays off.

The setting `mast.adblock.builtin` (on by default) says whether it is loaded at all. No
page of the browser has a switch for it yet.

The `key` is a public key made for this purpose; it only fixes the extension's id
(`id` in `extension.json`), which Chromium's list of allowed built-in extensions names.
There is no private half to keep: nothing is signed with it.

## A new version

1. Download the new `uBlock0_<version>.chromium.zip` from the releases page and check its
   SHA-256 against the one GitHub shows for the file.
2. Put it in `ublock-origin/` in place of the old one and change `version`, `zip` and
   `sha256` in `extension.json`. Leave `id` and `key` as they are: a new id would start
   every user's settings and lists from nothing.
3. Build, then run `node browser/tests/adblock-test.mjs`.

The extension brings its filter lists and keeps them up to date by itself (it fetches them
from their makers, a few hours after the browser starts). The extension itself only
changes when the browser does.

## Known gap: the first seconds

An extension can't see a request made before its own page is up, and Chromium does not
hold pages back for it. Measured on the test laptop (`tests/adblock-test.mjs` notes it on
every run): the extension blocks from about 1 to 3 seconds after the window is there
(about 5 the very first time, when it reads its lists), while a tab the browser brings
back from the last session starts loading about half a second in. So **that tab's first
load is not filtered**: all four ad hosts of the test page are asked. Loading the tab
again filters it, and the extension marks such a tab on its button.

The extension has a setting that narrows this (Filter lists, "Suspend network activity
until all filter lists are loaded": from the moment it is up it stops requests until it is
ready, then loads the tab again), but it can't close it, because the extension is not up
yet when the tab starts. Closing it is the browser's job: hold the tabs it brings back
until the blocker says it is ready, or filter requests in the browser itself. Neither is
built yet.

## Why it is built in this way

uBlock Origin is written for the older extension format (Manifest V2), which Chromium now
turns off for installed extensions. Built-in extensions are left alone by that rule, and
`remote/make-patches.py` also switches the rule off for the rest, so an extension of that
kind loaded by hand keeps working. The day Chromium removes the code those extensions run
on, this folder stops working and the browser needs a blocker of its own.
