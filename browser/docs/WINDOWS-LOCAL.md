# Building on a Windows PC

The second route to a Windows build, beside the cross-compile from Linux that
[WINDOWS.md](WINDOWS.md) plans: a local build on a Windows PC, free. Nothing here rents a
server. What Windows needs changed in Mast itself (Snap Layouts, caption colours, the font) is
in WINDOWS.md and applies to both routes. The scripts are in
`browser/win/`; they are the Windows twin of `remote/bootstrap.sh` and `remote/build.sh` and
run the same Python helpers, so the Linux and Windows builds can't drift apart.

Status: it builds, runs and installs. The tests in `browser/tests/` run against this build.

Is this PC ready? This checks everything below and says what to install for whatever is
missing (it changes nothing):

```powershell
powershell -ExecutionPolicy Bypass -File browser\win\doctor.ps1
```

## What the PC needs

- Windows 10 or 11, 64-bit. About 100 GB free on the drive that holds the source, 16 GB of
  memory or more (32 is comfortable).
- Git for Windows (its `diff` writes the patches), Python 3 and `uv`.
- The compiler this Chromium asks for. For Chromium 159 that is **Visual Studio 2026 (18.x)**
  with "Desktop development with C++" and the ATL/MFC component, and the **Windows SDK
  10.0.28000** with every feature ticked (Chromium needs its Debugging Tools). An older Visual
  Studio or SDK stops at `gn gen` with "Make sure the necessary SDK is installed". The exact
  versions are in `build/vs_toolchain.py` at the pinned Chromium tag: read them there after
  every Chromium update.
- Microsoft's compiler package may not be passed on: never upload it anywhere, not as a CI
  artifact either. Everyone who builds installs it from Microsoft.

## Building

One command does all of it, from an empty `C:\src` with `depot_tools` cloned into it
(`doctor.ps1` prints the clone command) to an installer:

```powershell
powershell -ExecutionPolicy Bypass -File browser\win\build.ps1 -Target mini_installer -Jobs 8
```

It downloads Chromium if it isn't there, writes and applies the patches, copies the code in
and compiles. It can be stopped and started again at any point. The browser is
`C:\src\chromium\src\out\Mast\chrome.exe`, the installer `mini_installer.exe` beside it.
The steps one at a time, when something needs a closer look:

```powershell
powershell -ExecutionPolicy Bypass -File browser\win\sync.ps1    # the source, once (hours)
powershell -ExecutionPolicy Bypass -File browser\win\build.ps1 -NoBuild   # patches + gn gen
powershell -ExecutionPolicy Bypass -File browser\win\build.ps1 -Jobs 4    # the compile
```

Then test it: `node browser/tests/run.mjs` (see `browser/tests/README.md`).

- Everything lands under `C:\src` (`-Root` changes it): `depot_tools`, `chromium\src`, and the
  build in `chromium\src\out\Mast`.
- `sync.ps1` fetches Chromium at the version in `browser/chromium_version.txt`. It takes the
  file contents from the GitHub mirror in small batches, because one large download can't be
  resumed when the line drops. It can be stopped and started again at any point.
- `build.ps1` regenerates Mast's patches from `remote/make-patches.py`, applies them to a
  clean tree, copies `src/mast` in, and configures. Each stage only reruns when its inputs
  change. Before the full build it compiles Mast's own files first, so a mistake there shows
  early: after about 45 minutes on a first build (the generated headers they need come
  first), in seconds on later ones.
- `python browser\win\check-hooks.py` syntax-checks the Chromium files that carry Mast's
  hooks, using the build's own compiler command. Those files come late in a full build, so
  run it once the step above has passed, beside the build: about an hour for all of them,
  nothing in the build is written. Results in `C:\src\logs\hookcheck\summary.txt`.
- `browser\win\stop-build.ps1` stops a build that runs in the background the way Ctrl+C would,
  so siso saves its record; the next `build.ps1` goes on where it stopped (use it to change
  `-Jobs`). Killing siso instead can cost the record of hours of work.
- `-Jobs N` limits how many compiles run at once. A first build of Chromium takes many hours
  on a laptop; later builds only recompile what changed.
- The patches written on Windows hold the same changes as the Linux ones. Only the order of
  the files inside a patch differs (Windows' `diff` sorts capital letters first).

## What is Windows-only in Mast

- `browser/win/args.gn`: the GN flags for Windows, merged over `remote/args.gn`.
- `mast-windows.patch`: Mast's own name for its data folder (`%LOCALAPPDATA%\Mast`), its
  registry keys and file types, so it never mixes with a Chromium or Chrome on the same PC.
- The icon in `src/overrides/` under `chrome/app/theme/chromium/win/`.

## The optimised build

`out\Mast` is the everyday build: it compiles fastest and is the one to test with. The build
people should get is Chromium's "official" kind (link-time optimisation across the whole
browser, and Chromium's own profile of what real use runs most), which goes in its own
folder so the two never mix:

```powershell
powershell -ExecutionPolicy Bypass -File browser\win\build.ps1 -Official -Target mini_installer -Jobs 10
```

- The build is `C:\src\chromium\src\out\Official`. `-Official` adds `win/official.gn`
  to the settings and fetches the two profiles an official build wants (Chromium's, 480 MB,
  and V8's four files, 19 MB); nothing else differs.
- It compiles everything again, with different settings, so the first one takes as long as
  a first build and then some for the final link. Later ones only redo what changed, but
  the final link is redone whole each time.
- Only one build at a time: a build reads the source tree while it runs, so a second
  `build.ps1` beside it (which copies `src/mast` in and applies the patches) would hand it
  half old, half new files. Stop the first (`stop-build.ps1`), it goes on later where it
  stopped.
- Compare the two with `node browser/tests/measure.mjs` (see `browser/tests/README.md`):
  run each build with nothing else busy, then `--compare` the two `.json` files.

## Known gaps

- Updates: there is no updater on Windows yet. A new version is a new installer.
- The extensions that ship inside the browser (`browser/extensions/`) are built and
  tested on Windows only. The Linux build script has the same step, but it has not been
  run there yet. A build without the folder simply has no built-in ad blocker.
- The installer is not signed, so Windows asks before running it.
- The file icons for documents and PDFs are still Chromium's.

## When something stops

- `gclient` fails at once with "Unable to create ... index.lock": a stopped run left
  `C:\src\depot_tools\.git\index.lock` behind. Check no git is running, delete it, run again.
- A fresh clone of the Mast repo with Windows line endings breaks the bash and Python
  scripts: set `core.autocrlf false` in the clone and check it out again.
