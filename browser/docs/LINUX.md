# Building Deck for Linux

Two ways, both free: let GitHub's machines do it, or build on your own PC. Both run
[`browser/linux/build.sh`](../linux/build.sh), the twin of `win/build.ps1`, with the same Python
helpers, so the Windows and Linux builds can't drift apart. Mast's own Linux scripts
(`browser/remote/`, `browser/packaging/`) are still here as they came; Deck doesn't use them,
apart from the helpers.

For 64-bit Intel and AMD PCs (x86_64). Nobody has tried ARM.

## On GitHub

[`.github/workflows/linux.yml`](../../.github/workflows/linux.yml), "Linux build": on the
repository's page, Actions, Linux build, Run workflow. In a fork, turn Actions on first.

- A job there may run six hours and Chromium takes longer on their machines, so the build goes in
  turns. Each builds for about five hours and hands its folder to the next.
- **A compile failed?** Put the mistake right, push, and run it again with `resume` set to the
  failed run's number (it is in the address of its page). What was built is kept for two days.
- Deck's own files, and the Chromium files it changes, are compiled first, so a mistake in them
  shows within the first turn.
- After the build it makes the packages, installs the `.deb` and runs every test in
  `browser/tests/` on a virtual screen, and opens a page on seven different systems.
- To package and test again without building: run it with `browser` set to the run that built it.
- The packages are in the run's `deck-linux` file. "Linux release" puts them on a release.

## On your own PC

Ubuntu 24.04 is what it is tried on. About 60 GB of free space and 16 GB of memory.

```sh
bash browser/linux/build.sh      # everything, start to finish: many hours the first time
bash browser/linux/package.sh    # the .deb, the .rpm and the .tar.xz
```

It can be stopped with Ctrl+C and started again at any point. The steps can be run one at a time;
the top of the script lists them. Everything lands in `~/deck-build` (`DECK_BUILD_ROOT` changes it).

## Tests

```sh
sudo apt install wmctrl imagemagick x11-utils python3-gi gir1.2-atspi-2.0 at-spi2-core
node browser/tests/run.mjs --exe ~/deck-build/dist/deck/chrome --out ~/deck-reports
```

They need an X11 desktop (or a virtual one: the workflow shows how).

## What is different on Linux

- The names: the package, the menu entry and the profile's folder (`~/.config/deck-browser`) are
  `deck-browser`, from `MAST_LINUX_ID` in `src/mast/common/mast_product.h`. Other programs are
  called `deck`, and Mast keeps its own folder.
- While a tab is dragged over the page to tile it, the window that carries it doesn't turn
  see-through, and Windows' rounding of a dragged window's size has no counterpart
  (`mast_tiles.cc`, `mast_window_drag.cc`).
- Crash files are in `~/.config/deck-browser/Crash Reports`.
- Updates: none yet, as on Windows. A new version is a new package.
