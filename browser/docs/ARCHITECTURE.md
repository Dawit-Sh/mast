# How Deck is put together

Deck is Chromium with one folder of its own code added and a short list of small, generated
edits to Chromium's files. This page is the map: what lives where, how a build is made from
it, and how to add each kind of thing, with a real example of each from the code.

Read this first. Then `AGENTS.md` at the top of the repo for the rules, and
`docs/WINDOWS-LOCAL.md` or `docs/LINUX.md` to build.

## The idea

1. **Chromium is never edited by hand.** The checkout is a clean release tag
   (`chromium_version.txt`).
2. **Deck's own code is one folder**, `browser/src/mast/`, copied into the checkout as
   `chromium/src/mast/`. Everything Deck does is written there, in its own files.
3. **Hooks connect the two.** Where Chromium has to call Deck, one to three lines are added
   to a Chromium file. Those lines are not written by hand either: `remote/make-patches.py`
   holds every edit as a search-and-replace, and writes `patches/*.patch` from them. An edit
   that no longer fits a new Chromium fails loudly by name, so a Chromium update is a list of
   edits to look at, not a merge.
4. **Overrides replace whole files** that are data, not code: the icons and the product's
   name (`src/overrides/`).
5. **The browser's own pages are plain HTML files** (`src/mast/browser/resources/`), each
   one self-contained, compiled into the browser as text.

The folder and the C++ namespace are called `mast` because Deck is built on Mast by 0xmiki
(GPL-3.0). They stay `mast`: renaming them would touch every file and every hook for nothing
a user sees. What the user sees comes from one place, see "The name" below.

## The folders

| Path (under `browser/`) | What it holds |
|---|---|
| `chromium_version.txt`, `ungoogled_version.txt` | The Chromium release and the ungoogled-chromium release Deck is built on |
| `src/mast/common/` | Small headers every layer may include: the product's name, features, state shared with Chromium's own layers |
| `src/mast/browser/` | Blocks, the blocklists, the navigation throttle, settings (prefs), the pages' HTML, the connection state |
| `src/mast/browser/containers/` | Tab containers: the list, and which storage a tab gets |
| `src/mast/browser/desktop/` | The new tab page's saved sites |
| `src/mast/browser/import/` | Import from other browsers |
| `src/mast/browser/ui/` | Everything that needs Chromium's window code: the one-row toolbar, workspaces, tab stacks, split view (tiles), tab sleeping, downloads, health, the connection ring, shortcuts, info bars |
| `src/mast/browser/webui/` | The host of the browser's own pages and one message handler for each page |
| `src/mast/browser/resources/` | The pages themselves (`*.html`) |
| `src/mast/ui/color/` | The palette and the colour mixers |
| `src/overrides/` | Files copied over Chromium's as they are: icons, `BRANDING` |
| `remote/make-patches.py` | Every edit to a Chromium file. Writes `patches/` |
| `patches/` | The generated patches. Never edited by hand |
| `remote/` | The build's helpers, shared by Linux and Windows: embed the pages, substitute the name, merge the GN flags |
| `win/` | The Windows build: `sync.ps1` (get Chromium), `build.ps1` (everything else), `doctor.ps1` (is this PC ready) |
| `linux/` | The Linux build: `build.sh` (everything), `package.sh` (the .deb, .rpm and .tar.xz), run on GitHub by `.github/workflows/linux.yml` |
| `tests/` | The tests: they start the built browser and check what it does |
| `tools/brand.py` | Draws every icon from the mark. Never edit an icon by hand |
| `privacy.json` | Every Google service that is switched off, with the reason |
| `docs/` | This page, the Windows and Linux builds, what Deck touches in Chromium (`UPSTREAM.md`), updating Chromium (`REBASE-LOG.md`) |

## How a build is made

`win/build.ps1` (Windows) and `linux/build.sh` (Linux) do the same steps with the same
Python helpers:

1. `make-patches.py` writes the patches from the clean Chromium tag.
2. If the patches changed: the checkout is reset to the tag and the patches are applied
   (files that come out the same keep their time, so they aren't compiled again).
3. `src/mast/` is copied to `chromium/src/mast/`.
4. `src/overrides/` is copied over the checkout.
5. `embed-pages.py` turns each `resources/*.html` into a C++ string (`<name>_html.inc`).
6. `substitute-names.py` renames Chromium to the product's name in the checkout's strings.
7. `gn gen`, then the compile.

Each step only runs again when what it reads has changed. A second build after a small
change takes minutes; the first takes many hours.

## Adding things

There are five kinds of change. Each has one place.

### 1. A hook into a Chromium file

Open `remote/make-patches.py`, find the section of the patch it belongs to (`H` hooks, `R`
the one-row window, `K` workspaces and containers, `L` downloads, history and the other
"library" features, `N` Windows only), and add an `edit(...)`:

```python
# After a crash the last session is brought back like on any other start, unless it is the
# second crash in a row (mast/browser/ui/mast_health.h). Chromium never does, and asks.
edit(L, "chrome/browser/ui/startup/startup_browser_creator_impl.cc", lambda t: once(once(t,
    '#include "chrome/browser/ui/startup/startup_browser_creator.h"\n',
    '#include "chrome/browser/ui/startup/startup_browser_creator.h"\n#include "mast/browser/ui/mast_health.h"\n'),
    '    if (!(options & IS_POST_CRASH_LAUNCH)) {\n      return BrowserOpenBehavior::SYNCHRONOUS_RESTORE;\n',
    '    if (!(options & IS_POST_CRASH_LAUNCH) || mast::RestoreAfterCrash()) {\n      return BrowserOpenBehavior::SYNCHRONOUS_RESTORE;\n'))
```

`once(text, old, new)` replaces `old`, and fails if it isn't there exactly once. The rules:

- The hook is a call, an `#include` and nothing else. The logic is in `src/mast/`
  (`RestoreAfterCrash()` above is 12 lines in `ui/mast_health.cc`).
- Say why in the comment above the edit: what Chromium does, what Deck does instead.
- One Chromium file may be edited in several places, in the same patch.
- To see a Chromium file without a checkout: `node tools/base-file.mjs <path>`.
- To check the edits apply: generate the patches into a scratch folder (below). It costs
  nothing and needs no build.

```powershell
$env:MAST_SRC = "C:\src\chromium\src"; $env:MAST_PATCH_WORK = "$env:TEMP\deck-patches"
uv run --no-project python -X utf8 win\py.py remote\make-patches.py
```

A new `.cc` file in `src/mast/browser/ui/` also needs its name in the source list that
`make-patches.py` adds to `chrome/browser/ui/browser_window/internal/BUILD.gn` (search for
`mast_downloads.cc` there). Files in the other folders go in that folder's own `BUILD.gn`.

### 2. A setting

Settings are Chromium prefs. Add the name to `src/mast/browser/mast_prefs.h` with a comment
that says what it means, and register it with its default in `mast_prefs.cc`:

```cpp
// mast_prefs.h
inline constexpr char kConnectionRingPref[] = "mast.connection_ring";
// mast_prefs.cc, in RegisterLocalStatePrefs()
registry->RegisterBooleanPref(kConnectionRingPref, true);
```

Two stores: **Local State** is one file for the whole browser (blocks, health, downloads'
settings: things that must hold in every profile, container and private window). **Profile
prefs** belong to one profile (the picture, the workspaces). A block never lives in a
profile, or a second profile would be a way around it.

### 3. A page (`chrome://deck/<name>`)

The Health page is the smallest full example. Five steps:

1. `src/mast/browser/resources/health.html`: one self-contained document. `{{STYLE}}` is
   the shared colours and type, `{{KIT}}` the shared parts (boxes, switches, pills: see
   `resources/kit.html`), `{{ICON}}` the tab icon, `{{NAME}}` the product's name. Never
   write the name into a page.
2. `mast_pages.h` / `.cc`: `HealthPageHtml()` returns the page with those filled in.
3. `webui/mast_ui.cc`: the path `"health"` in the request filter, and the branch that
   answers with `HealthPageHtml()`.
4. `webui/mast_health_handler.h` / `.cc`: the page's messages. The page calls
   `chrome.send('healthGet', [])`; the handler answers with
   `CallJavascriptFunction("mastHealth", state)`, and sends the whole state again after
   every change. Add the handler in `MastUI`'s constructor and its files to
   `webui/BUILD.gn`.
5. In the page, `window.mastHealthState = () => state;` so a test can read what the page
   shows.

The page is reachable as `chrome://deck/health` and `deck://health`.

### 4. Something every window gets

`mast::OnBrowserWindowReady(browser)` in `ui/mast_one_row_toolbar.cc` runs once for each
window, after Chromium has built it. Everything that attaches to a window starts there, in
one line each:

```cpp
StartHealth();                  // once for the browser; calling it again is free
AttachConnectionRing(browser);  // once for each window
```

Things that belong to the whole browser keep one object (`base::NoDestructor`) and make
starting twice free, as `StartHealth()` does.

### 5. A row in a menu, or a shortcut

Menu rows: the ids are in `ui/mast_menu_ids.h`; the hooks that add and run them are in the
`K` section of `make-patches.py`. Shortcuts: `ui/mast_shortcuts.cc`.

## Where each feature is

| Feature | Files (under `src/mast/browser/`) |
|---|---|
| Blocks and the block page | `mast_blocks`, `mast_blocklist`, `mast_feeds`, `mast_navigation_throttle`, `resources/blocklist.html` |
| One row of tabs, address and menu | `ui/mast_one_row_toolbar`, `ui/mast_one_row_layout.h`, `ui/mast_tab_bar` |
| Tab containers | `containers/`, `ui/mast_container_ui`, `ui/mast_container_chip` |
| Workspaces | `ui/mast_workspaces`, `ui/mast_workspace_button` |
| Tab stacks | `ui/mast_stacks`; stacking by holding a dragged tab over another tab, or over a stack's name: `ui/mast_stack_drag` |
| Split view (up to four) | `ui/mast_tiles` (the tiles, the strip on each with "Untile", the places a dragged tab can land, and the sizes the tiles keep when one comes or goes), `ui/mast_tile_hooks.h` |
| A window dragged by its tab: exact size, and back in place on Esc | `ui/mast_window_drag` |
| Tab sleeping and memory | `ui/mast_sleep` |
| Putting tabs away as a list | `ui/mast_put_away` |
| Workspaces and containers page | `webui/mast_spaces_handler`, `resources/spaces.html` |
| Downloads (parts, queue, resume, speed limit) | `ui/mast_downloads`, `webui/mast_downloads_handler`, `resources/downloads.html`, `common/mast_download_state.h` |
| After a crash, and the Health page | `ui/mast_health`, `webui/mast_health_handler`, `resources/health.html` |
| Connection ring | `mast_connection`, `ui/mast_connection_ring` |
| Command palette (Ctrl+E) | `ui/mast_command_palette`, `webui/mast_palette_handler`, `resources/palette.html` |
| History with numbers (Ctrl+H) | `webui/mast_history_handler`, `resources/history.html` |
| Notes in Markdown | `webui/mast_notes_handler`, `resources/notes.html` |
| Reading list with a copy of each page | `ui/mast_reading`, `webui/mast_reading_handler`, `resources/reading.html` |
| Bookmarks with folders, tags and suggestions (Ctrl+Shift+O) | `webui/mast_bookmarks_handler`, `webui/mast_bookmark_suggest` (rules, no model: the person's own folders and tags first, a short built-in list of topics last), `resources/bookmarks.html` |
| Feeds (RSS and Atom) | `webui/mast_rss` (the store in `<profile>/Deck Feeds.json`, the fetch without cookies, the reading of RSS, RDF and Atom; the XML itself is parsed by Chromium's sandboxed helper, never in the browser process), `webui/mast_rss_handler`, `resources/feeds.html` |
| New tab page, picture, welcome | `mast_pages`, `mast_wallpapers`, `desktop/`, `resources/desktop.html`, `resources/welcome.html` |
| Import from other browsers | `import/` |
| Widevine on request | `ui/mast_widevine` |
| Colours | `../ui/color/` |

## The name

The product's name is in three files, and nowhere else:

- `src/mast/common/mast_product.h`: the name the code and the pages use, and the address of
  the browser's own pages (`chrome://deck/`, `deck://`). The old address (`chrome://mast/`,
  `mast://`) keeps working: bookmarks and saved sessions hold it.
- `src/overrides/chrome/app/theme/chromium/BRANDING`: the name Windows and the installer
  show.
- `tools/brand.py`: the mark, its colours and every icon drawn from it
  (`python -X utf8 browser/tools/brand.py` from the top of the repo).

`remote/product.py` reads the first for the build scripts, so `substitute-names.py` (the
strings) and `make-patches.py` (the Windows registry names) follow by themselves. To build
the browser under another name: change those three, run `brand.py`, build.

"Built on Mast by 0xmiki" stays in About and in the README under any name: GPL-3.0 asks for
the credit, and it is true.

## Things that bite

- **Ember (orange `#FF8F63`) means blocked.** No other use, ever: not for containers,
  workspaces, stacks, warnings or the connection ring.
- **A block holds everywhere.** A container, a workspace, a private window, a saved page or
  a download must never be a way around one. Anything new that fetches a URL asks
  `MastBlocks::Get().IsBlocked(url)` first.
- **Never change a download from inside its own update.** `OnDownloadUpdated` may only take
  notes; pausing or resuming there ends the browser on a Chromium check (the observer list
  forbids re-entry). `ui/mast_downloads.cc` posts the work instead.
- **A file of the right size is not a whole file.** Download tests compare SHA-256.
- **Something kept on a profile outlives the profile's services.** The reading list, the
  bookmarks and history go first, what was hung on the profile (`SetUserData`) goes last. An
  observer kept there must let go in `ProfileObserver::OnProfileWillBeDestroyed`, or the
  browser crashes while closing: nothing shows (the window is gone), but the next start says
  it closed without warning. Not every service says it is going (the reading list's does
  not). Every test ends by checking that no crash file was left.
- **A window closed right after the last key must lose nothing.** A page that saves on a
  timer also hands its text to the browser as it is typed (`notesDraft`); the browser writes
  it if the page goes away first.
- **Nothing arrives by itself.** Chromium reads `Software\Google\Chrome\Extensions` in the
  Windows registry in every build, so whatever another program registered there for Chrome
  (a Drive helper, an antivirus toolbar) was fetched from Google's store into a fresh
  profile. The browser reads a key of its own instead (one generated line in
  `external_registry_loader_win.cc`). Every test ends by checking that the profile holds no
  extension the test did not install.
- **What a site sends is text.** A feed's XML is parsed by Chromium's sandboxed helper
  (`data_decoder`), never in the browser process; titles and summaries go through
  `RssPlainText`; pages show them with `textContent`; only `http` and `https` links are
  kept. A feed is asked without cookies, and a blocked site is not asked, also when another
  site sends the request on to it.
- **A window that is off screen gets no box.** Each workspace is a window and only one is
  shown. A popup opened from a hidden one takes the screen from the one that is shown
  (`ui/mast_command_palette.cc` checks first). In a test, switch back to the workspace whose
  page you are driving: a person can only act on the window in front.
- **A changed header needs its users compiled again.** `build.ps1` handles it; a hand-run
  `ninja` after copying files with old times may not.
- **Microsoft's compiler may not be passed on.** Never upload it, not as a CI artifact
  either.
- **Built-in pictures are public domain or CC0**, credited in `wallpapers/CREDITS.md`.

## Tests

`node browser/tests/run.mjs` runs all of them against the built browser
(`C:\src\chromium\src\out\Mast\chrome.exe`, or `--exe`). Each test starts the browser on a
fresh profile, drives it through the debugging port, and writes a report with every check and
what was seen. See `tests/README.md`. A change isn't done until its test is written and
passes, and the existing ones still do.

## Updating Chromium

Change `chromium_version.txt`, run `win\sync.ps1`, generate the patches. Every edit that no
longer fits is listed by its line in `make-patches.py`; fix each against the new file. Then
build and run the tests. `docs/REBASE-LOG.md` has what each past update needed.
