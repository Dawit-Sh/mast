# Tests

These start the built browser on a fresh test profile, drive it through its debugging port,
and check what it does. Nothing is mocked: the browser under test is the one you would
install. Each test writes a report (a `.md` file) with every check and what was seen.

```
node browser/tests/run.mjs                      # all of them, about 15 minutes
node browser/tests/run.mjs --only health        # one of: first-run, downloads, health,
                                                # palette, history, notes, reading,
                                                # bookmarks, feeds, pictures, adblock
node browser/tests/downloads-test.mjs --only queue,controls    # parts of one test
```

Options every test takes: `--exe <chrome.exe>` (default
`C:\src\chromium\src\out\Mast\chrome.exe`), `--out <folder>` for the reports (default
`C:\src\test-reports`, or the `DECK_TEST_OUT` environment variable), `--profile <folder>`,
`--port <number>`, `--keep-open` to leave the browser up afterwards.

## The installer

The build folder is not what people get. Before an installer goes out, run it and test the
installed copy with the same scripts:

```
out\Mast\mini_installer.exe --do-not-launch-chrome --verbose-logging --log-file=C:\src\logs\install.log
node browser/tests/health-test.mjs --exe "%LOCALAPPDATA%\Deck\Application\chrome.exe"     # then the others
"%LOCALAPPDATA%\Deck\Application\<version>\Installer\setup.exe" --uninstall --force-uninstall
```

It installs for the current user only, does not start the browser and does not make itself
the default. Check afterwards that the default browser is still what it was. The installer
leaves out files that sit in the build folder but are not needed (`libEGL.dll`,
`libGLESv2.dll`, `mast-fonts` on Windows); its list is
`chrome/installer/mini_installer/chrome.release`.

Needs Node 22 or newer and Python 3. Windows only for now (the pictures and the button press
use PowerShell). Nothing leaves the PC: the sites the tests visit are small servers they
start themselves on `localhost`.

| File | What it checks |
|---|---|
| `first-run-test.mjs` | The whole browser from first start to a restart: pages open, blocks hold in every container, containers keep sign-ins apart, workspaces, tab stacks, split view, tab sleeping, putting tabs away, everything back after a restart |
| `downloads-test.mjs` | The download manager against a server that misbehaves on purpose: several connections, every connection cut, a server that is down for a while, a file that changes mid-download, a server that can't resume, the queue, pause and resume hammered, the speed limit, a file over 4 GB, the browser closed and killed mid-download. Every finished file is compared by SHA-256 |
| `health-test.mjs` | What happens when something ends badly: a page crash is written down, the browser killed while in use brings every tab back (a container tab still in its container), killed twice in a row opens empty and offers the tabs, the connection ring shows and leaves |
| `palette-test.mjs` | The command palette (Ctrl+E): it opens over the window, lists tabs, sleeping tabs, workspaces, commands, closed tabs, bookmarks and history, finds by parts of words, goes to a tab in another workspace, closes and reopens tabs, runs commands, and refuses addresses and commands it was not given |
| `history-test.mjs` | The History page (Ctrl+H): visits are counted right by day, hour and site, a typed address, a link, a link from another site and a form are told apart, filters, day, week and month, forgetting one page or a whole day |
| `notes-test.mjs` | Notes: a note is saved by itself as a `.md` file with exactly what was typed, Markdown reads as headings, lists and links, nothing in a note can run, typed-and-closed keeps the last words, delete moves to "Deleted" and can be put back, ids that are paths are refused |
| `reading-test.mjs` | The reading list: a page is added with a copy on the disk, the copy still shows the page after the site has changed, a bare link gets its copy on request, read and unread, no copy of a blocked site and no way round a block through a copy, the list and copies survive a restart, removing a page removes its copy |
| `bookmarks-test.mjs` | The bookmarks page: adding, folders inside folders, tags (kept in the bookmark itself), finding by words, site and `#tag`, suggestions from the person's own folders and tags with the reason shown, moving as suggested and back, removing and putting back, a blocked site's bookmark stays blocked, all of it still there after a restart, and what the page refuses (addresses that are not web pages, permanent folders) |
| `feeds-test.mjs` | The Feeds page (RSS and Atom) against a small site of its own: a feed by its address, a feed found from a site's address, dates and order, markup shown as plain text, read and unread, "nothing new" answers, a site in trouble, no cookie ever sent, a hostile feed (tags, scripts, `javascript:` links, a file pulled in from outside), what is refused (not a feed, over 2 MB, not a web address, a blocked site, also when sent on to one), lists from another reader in and out (OPML), renaming, removing, "Read later", and all of it still there after a restart |
| `pictures-test.mjs` | The built-in pictures: each is beside the browser with a small copy for Customize, a title, a painter, a year and a line in `wallpapers/CREDITS.md`; a new profile opens on the first night painting; its title and painter are written on the new tab page in the page's own font, clear of the dock and the buttons; after its days the next painting comes in (one step, however long the browser was away; the clock is moved in the saved settings, not waited on); "Never", a picture of the other kind, an uploaded one or none stay; a new tab page that was already open follows a change made on another; Customize shows them all and fits the window |
| `adblock-test.mjs` | The built-in ad blocker (uBlock Origin, `browser/extensions/`), with every host name pointed at a small server on this PC: it runs by itself in a new profile with nothing put into the profile's extensions; a page's requests to real ad and tracker hosts never reach the server while its own and an ordinary third party's do; the page's ad boxes are hidden; its dashboard and pop-up pages open; the same in a container's tab and in a private window; with the setting off it is not loaded and the same requests arrive |
| `measure.mjs` | Numbers, not checks: start time, a new tab, a page load, script speed (and Speedometer with `--speedometer`), memory with one tab and with thirty (awake, then asleep), the processor at rest, the command palette, how evenly a page scrolls, the size on the disk. One `.json` and one `.md` per run; `--compare a.json b.json` puts two builds side by side. Run it with nothing else busy |
| `mast-test-lib.mjs` | Shared: start, quit and kill the browser, talk to it, wait for something, write the report |
| `container-test-server.py` | A small site that shows who is signed in, for telling containers apart |
| `capture-window.ps1` | A picture of each of the browser's windows, without bringing them to the front (the README's pictures, `tools/readme-images.mjs`, use it too) |
| `press-button.ps1` | Presses a button of the browser's own window by its words (a bar's button, "Untile" on a tile), the way a screen reader does, or counts them. No mouse, nothing brought to the front |
| `linux-windows.py` | The two above, for Linux |

## Writing a test for something new

1. Give the page a `window.mast<Page>State = () => state;` so a script can read what it
   shows (see `resources/health.html`).
2. In a test, open the page, send its messages with `chrome.send(...)`, and check the state
   that comes back. `r.part('Name', async () => { ... })` keeps one part's failure from
   stopping the rest; `check(name, ok, detail)` records a check with what was seen.
3. Check the real result, not the report of it: a download is whole when its SHA-256
   matches, a tab is in its container when the site says who is signed in.
4. Things a script can't see (a view's look, an animation) get a picture with
   `b.shot(...)` and a note under "Not covered by this script".
