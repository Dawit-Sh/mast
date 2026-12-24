# Building Mast on a Windows PC

The second route to a Windows build, beside the cross-compile from Linux that
[WINDOWS.md](WINDOWS.md) plans: a local build on a Windows PC, free. Nothing here rents a
server. What Windows needs changed in Mast itself (Snap Layouts, caption colours, the font) is
in WINDOWS.md and applies to both routes. The scripts are in
`browser/win/`; they are the Windows twin of `remote/bootstrap.sh` and `remote/build.sh` and
run the same Python helpers, so the Linux and Windows builds can't drift apart.

Status: the scripts download the source, write and apply Mast's patches and configure the
build. The first full compile has not finished yet, so the steps after `gn gen` are untested.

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

```powershell
powershell -ExecutionPolicy Bypass -File browser\win\sync.ps1    # the source, once (hours)
powershell -ExecutionPolicy Bypass -File browser\win\build.ps1 -NoBuild   # patches + gn gen
powershell -ExecutionPolicy Bypass -File browser\win\build.ps1 -Jobs 4    # the compile
```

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

## Known gaps

Of WINDOWS.md's list under "What needs changing":

- Written, not seen on screen yet: Snap Layouts on the one-row window (the row's end under
  minimise, maximise and close goes to the frame, `IsOneRowFrameSpace`), and the caption
  button and accent border colours (Mast's colour mixer, under `IS_WIN`). The row's empty
  space isn't a drag handle yet.
- The importer already reads the Windows profile folders (`mast_import.cc`).
- Open: Inter. The UI and Mast's pages show Segoe UI, because the bundled font reaches
  Linux through fontconfig and Windows has no such door for a private font.
- Open: updates. The update check is off on Windows.
- No installer has been built yet (`-Target mini_installer`).

## When something stops

- `gclient` fails at once with "Unable to create ... index.lock": a stopped run left
  `C:\src\depot_tools\.git\index.lock` behind. Check no git is running, delete it, run again.
- A fresh clone of the Mast repo with Windows line endings breaks the bash and Python
  scripts: set `core.autocrlf false` in the clone and check it out again.
