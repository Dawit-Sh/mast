<div align="center">

<img src="brand/deck/icon.svg" width="80" height="80" alt="Deck">

# Deck

A browser for deep work: distractions stay blocked, every account has its own container, and every project has its own tabs.

[![License: GPL-3.0](https://img.shields.io/badge/license-GPL--3.0-2447c8)](LICENSE)
[![Chromium 159](https://img.shields.io/badge/Chromium-159-2447c8)](browser/chromium_version.txt)
[![Windows](https://img.shields.io/badge/platform-Windows-2447c8)](#install)

[What it does](#what-it-does) · [Install](#install) · [Linux](#linux) · [Build](#build) · [Licence](#licence)

<img src=".github/readme/newtab.jpg" alt="Deck's new tab page over Shipping on the Clyde, a street by the harbour at night: tabs and the address bar in one row, saved sites on the left, and a running block with the time left" width="100%">

<sub>Scaled down to fit. <a href="https://raw.githubusercontent.com/Dawit-Sh/deck/main/.github/readme/newtab-1080p.jpg">See it at true size</a> (a 1920 × 1080 screen).</sub>

</div>

## What it does

<img src=".github/readme/block.webp" width="100%" alt="Deck's blocks over Reflections on the Thames, Westminster: lengths from 1 hour to Forever, the Block button, and a running block with the time left">

**Block**: pick a length of time and every distraction category closes until it's over. A block holds everywhere: in every container, every workspace and every private window.

<img src=".github/readme/youtube.webp" width="100%" alt="Deck's YouTube choices over At the Moulin Rouge: Allow all, Block Shorts (picked), Allow music only, Block all, and &quot;Shorts blocked until&quot; with the time">

**YouTube your way**: allow it, block Shorts, allow music only, or block it all.

<img src=".github/readme/categories.webp" width="100%" alt="Deck's categories over The City from Greenwich Village: social media, video, news and the rest, ticked or not, two lists of your own, and a new one being named">

**Your own categories**: add sites to Deck's lists, or make lists of your own.

<img src=".github/readme/containers.webp" width="100%" alt="Two Deck windows over The Boulevard Montmartre at Night, both on the same mail site: one signed in as June in the Personal container, one as the studio in the Work container, each container named beside the address">

**Containers**: one site signed in as two people, in two tabs of the same window. Each container has its own cookies and sign-ins, and you choose how long it keeps them: for good, until its tabs close, or until Deck does.

<img src=".github/readme/workspaces.webp" width="100%" alt="Deck's workspaces over The Lone Tenement: Research, Writing, Home and Errands with how many tabs each holds, and the keys that switch between them">

**Workspaces**: a set of tabs for each thing you do, one set on screen at a time. The others wait where you left them, and come back after a restart.

<img src=".github/readme/tiles.webp" width="100%" alt="One Deck window over Starry Night Over the Rhône with four pages side by side in a grid, each with its name and an Untile button">

**Tiles**: up to four pages side by side in columns, rows or a grid. Drag a tab onto the page to tile it, and drag the line between two pages to resize them. Tabs also fold into stacks.

<img src=".github/readme/palette.webp" width="100%" alt="Deck's command palette over The Night Café: a search box with lists of open tabs, commands, closed tabs, bookmarks and history under it">

**Ctrl+E for everything**: open tabs, commands, closed tabs, bookmarks and history, in one box.

<img src=".github/readme/downloads.webp" width="100%" alt="Deck's downloads over Port of London, Night: two files on their way, with their speed and the time left, and two finished">

**Downloads that finish**: large files come down in several parts at once, a dropped connection picks up where it was, and so does a download that was cut off when Deck closed. With a queue and a speed limit.

<img src=".github/readme/notes.webp" width="100%" alt="A note in Deck over McSorley's Bar: written in Markdown on the left, shown as it reads on the right">

**Notes, and what you want to read**: notes in Markdown, each a plain `.md` file on your computer. Beside them a reading list that keeps a copy of each page, RSS feeds, bookmarks with folders and tags, and a history you can look at by day, week or month.

<img src=".github/readme/memory.webp" width="100%" alt="Deck's memory settings over A Bar at the Folies-Bergère: put a tab to sleep after 30 minutes, keep at most so many tabs awake, load a tab only when it is opened">

**Light on memory**: a tab you leave alone goes to sleep and loads again when you open it. You choose how soon, and how many may stay awake.

<img src=".github/readme/tab-bar.webp" width="100%" alt="Three Deck windows over Nocturne: Blue and Silver, Chelsea, each with its tab row in the colour of the website it shows: deep teal, indigo, and cream with dark text">

**A tab bar that matches the site**: the row of tabs can take each website's own colour, so the browser and the page read as one. Or keep your picture behind it.

<img src=".github/readme/paintings.webp" width="100%" alt="Deck's Customize over Shipping on the Clyde: the fifteen built-in paintings, and how often they take turns: never, daily, every 2 days or weekly">

**A painting behind it all**: twelve paintings of cities at night take turns on the new tab page, each with its name and its painter. Or pick one, or use a picture of your own.

<img src=".github/readme/privacy.webp" width="100%" alt="Google services Deck turns off, each struck through with its reason, over The Ninth Wave">

**No Google by default, and no ads**: Deck turns off Chromium's Google services itself, each one listed with its reason in [`privacy.json`](browser/privacy.json). [uBlock Origin](https://github.com/gorhill/uBlock) comes built in, and Chrome extensions still work.

## Install

**[Download Deck for Windows](https://github.com/Dawit-Sh/deck/releases/latest/download/deck-installer.exe)** (148 MB), then open it. It needs 64-bit Windows 10 or 11, installs for you alone, and doesn't ask for an administrator.

- **Windows will warn you.** The installer isn't signed with a paid certificate, so you may see "Windows protected your PC". Click **More info**, then **Run anyway**. To check the file first, compare it with `SHA256SUMS` on the [release page](https://github.com/Dawit-Sh/deck/releases/latest):

  ```powershell
  Get-FileHash deck-installer.exe
  ```

- **It doesn't update itself yet.** A new version, Chromium's security fixes included, is a new installer: run it over the old one and your tabs, bookmarks and settings stay. To hear about new ones, pick **Watch**, **Custom**, **Releases** at the top of this page.
- **Google's Safe Browsing is off**, like the rest of Google's services. uBlock Origin blocks many dangerous sites, but Deck won't warn you about a bad download the way Chrome does.
- To remove it: Windows Settings, Apps, Deck, Uninstall.

## Linux

There is no Deck for Linux yet. What to know if that's what you run:

- **Want something today?** Use [Mast](https://github.com/mast-browser/mast), the browser Deck is built on. It's made for Linux, it installs and updates with your system, and the blocking, the categories, the YouTube choices and the tab bar are the same. What it doesn't have is what Deck adds: containers, workspaces, tiles, the downloads, the palette, notes and the rest.
- **The Nix files here are Mast's.** `flake.nix` and `nix/` came with the code and install Mast, not Deck.
- **Building Deck on Linux hasn't been tried.** Mast's Linux build script, [`browser/remote/build.sh`](browser/remote/build.sh), is still here and takes the same steps as the Windows one, and the code is written for both. But everything Deck adds has only been compiled and tested on Windows, so expect to fix a few things. [`browser/docs/ARCHITECTURE.md`](browser/docs/ARCHITECTURE.md) shows where they are.

## Build

On Windows, free, on your own computer. You need about 100 GB of free space, 16 GB of memory or more, and Visual Studio 2026. The first script checks all of it and says what's missing; the second builds the installer:

```powershell
git clone -c core.autocrlf=false https://github.com/Dawit-Sh/deck.git
cd deck
powershell -ExecutionPolicy Bypass -File browser\win\doctor.ps1
powershell -ExecutionPolicy Bypass -File browser\win\build.ps1 -Target mini_installer -Jobs 8
```

The first time, it downloads Chromium (about 40 GB) and compiles for many hours on a laptop. You can stop it and start it again at any point, and later builds only take what changed. The details are in [`browser/docs/WINDOWS-LOCAL.md`](browser/docs/WINDOWS-LOCAL.md).

To check what you built, [`browser/tests/`](browser/tests/README.md) starts it and tries what it does: `node browser/tests/run.mjs`.

**To change something**, start with [`AGENTS.md`](AGENTS.md), the rules and the map, for people and for AI agents of any kind. [`browser/docs/ARCHITECTURE.md`](browser/docs/ARCHITECTURE.md) shows how it's put together and how to add a page, a setting or a hook, with an example of each.

## Licence

[GPL-3.0](LICENSE). Deck is built on [Mast](https://github.com/mast-browser/mast) by 0xmiki: the blocking, the look and this page's layout began there. Mast builds on Chromium, whose code keeps its BSD-style notices. [uBlock Origin](https://github.com/gorhill/uBlock) and the lists of adult and gambling sites from [HaGeZi](https://github.com/hagezi/dns-blocklists) are GPL-3.0 too. The built-in backgrounds are public-domain paintings ([credits](browser/wallpapers/CREDITS.md)).
