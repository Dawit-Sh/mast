# Working on Deck

Deck is a browser built on Chromium: tab containers, workspaces, tab stacks, split view, a
download manager that resumes, blocks that hold, and Google's services switched off. It is
built on [Mast](https://github.com/mast-browser/mast) by 0xmiki (GPL-3.0), which is why the
code folder and the C++ namespace are called `mast`.

This file is for anyone picking the code up, a person or an AI agent of any kind. Read it,
then `browser/docs/ARCHITECTURE.md`. Those two are enough to start.

## Start here

| To do this | Read or run this |
|---|---|
| Understand how it is put together | `browser/docs/ARCHITECTURE.md` |
| See if a Windows PC can build it | `powershell -ExecutionPolicy Bypass -File browser\win\doctor.ps1` |
| Build it on Windows (free, local) | `powershell -ExecutionPolicy Bypass -File browser\win\build.ps1 -Target mini_installer` (`browser/docs/WINDOWS-LOCAL.md`) |
| Build it for Linux (free, on GitHub's machines or a Linux PC) | Actions, "Linux build"; or `bash browser/linux/build.sh` (`browser/docs/LINUX.md`) |
| Test a build | `node browser/tests/run.mjs` (`browser/tests/README.md`) |
| Check an edit to Chromium applies, without building | `ARCHITECTURE.md`, "A hook into a Chromium file" |
| Change the name or the icons | `ARCHITECTURE.md`, "The name" |
| See what was switched off in Chromium and why | `browser/privacy.json`, `browser/docs/DEGOOGLE.md` |
| See every Chromium file Deck touches | `browser/docs/UPSTREAM.md` |

## Where things are

- `browser/src/mast/`: all of Deck's own code. Start any change here.
- `browser/remote/make-patches.py`: every edit to a Chromium file, as search-and-replace.
  It writes `browser/patches/`. Never edit a patch or a Chromium file by hand.
- `browser/src/mast/browser/resources/`: the browser's own pages, one HTML file each.
- `browser/src/overrides/`: icons and the product name, copied over Chromium's files.
- `browser/win/`: the Windows build. `browser/remote/`: the helpers both builds share.
- `browser/tests/`: tests that drive the built browser.
- `brand/deck/`: the logo files, written by `browser/tools/brand.py`.
- `blocklist/blocklist.json`: the distraction list the browser ships with.

## Rules

1. **Chromium's files get hooks, never logic.** A hook is one to three lines that call
   into `browser/src/mast/`, added through `make-patches.py`.
2. **Ember (orange `#FF8F63`) means blocked.** Never use it for anything else.
3. **A block holds everywhere.** Nothing new may be a way around one: not a container, a
   workspace, a private window, a saved copy of a page or a download.
4. **Nothing phones home.** No request goes to the browser's makers, to Google or to any
   third party. The few things that reach out on their own say what they send on their
   page and can be switched off there (the connection ring asks the last site you opened
   whether it still answers; Widevine is fetched only after a yes).
5. **A feature is done when its test passes** and the tests that were there still do.
6. **Write our own code.** Other browsers (Brave, Vivaldi, Helium) and tools are for ideas.
   Don't clone Chromium or other large repos to read them: fetch single files
   (`node browser/tools/base-file.mjs <path>`).
7. **Microsoft's compiler may not be passed on.** Never upload it, not as a CI artifact.
8. **Built-in pictures are public domain or CC0**, credited in
   `browser/wallpapers/CREDITS.md`.
9. **The credit stays.** "Built on Mast by 0xmiki" is in About and in the README, whatever
   the browser is called.
10. **`./mast build`, `up`, `shots`, `unattended`, `package` and `release` rent a server
    and cost money.** Never run them unless the person you work for says so. The Windows
    build in `browser/win/` is free.
11. **Python through uv** (`uv run --no-project python ...`). On Windows, write a script to
    a file and run the file: piping a script into `python -` can hang in Git Bash.
12. **This is a fork.** Work on a branch. Don't open pull requests against Mast unless its
    maintainer asked for one.

## How to work

- Small steps: change, check the patches apply, compile-check, build, test.
- Say what was built and what was tested, and what was not. A check that passed once is
  not a tested feature.
- Commit messages: one short plain line saying what changed for the user.
- When something takes a decision (a default, a wording, a colour), pick the sensible one,
  write it in the commit message, and go on.
