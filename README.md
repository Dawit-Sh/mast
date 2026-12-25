<div align="center">

<img src="brand/deck/icon.svg" width="80" height="80" alt="Deck">

# Deck

A browser for getting work done: every account in its own container, tabs in workspaces,
downloads that pick up where they stopped, and distractions blocked for good.

[![License: GPL-3.0](https://img.shields.io/badge/license-GPL--3.0-2447c8)](LICENSE)
[![Chromium 159](https://img.shields.io/badge/Chromium-159-2447c8)](browser/chromium_version.txt)
[![Windows](https://img.shields.io/badge/platform-Windows-2447c8)](browser/docs/WINDOWS-LOCAL.md)

Built on [Mast](https://github.com/mast-browser/mast) by 0xmiki.

</div>

## What it does

- **Containers**: the same site signed in as different people in tabs side by side. Each
  container keeps its own cookies, storage and cache, for good, until its tabs close, or
  until the browser closes. One page lists every container's sites and clears any of them.
- **Workspaces**: sets of tabs, one on screen at a time, each in its own window.
- **Tab stacks and split view**: tabs grouped into one, and up to four pages side by side.
- **Downloads that finish**: large files come down over several connections, a dropped
  connection picks up where it was, a queue, a speed limit, and a download that outlives
  the browser closing or crashing.
- **Blocks that hold**: block a site or a whole category for an hour or for good. A block
  holds in every container, workspace and private window.
- **Light on memory**: tabs you haven't looked at go to sleep and wake when you open them.
- **After a crash**: your tabs come back by themselves, and a page says what happened.
- **No Google by default**: Chromium's Google services are switched off, each one listed
  with its reason in [`privacy.json`](browser/privacy.json). Chrome extensions still work.

## Build

On Windows, free and local. First see whether the PC is ready, then build:

```powershell
powershell -ExecutionPolicy Bypass -File browser\win\doctor.ps1
powershell -ExecutionPolicy Bypass -File browser\win\build.ps1 -Target mini_installer -Jobs 8
```

A first build downloads Chromium (about 40 GB) and takes many hours on a laptop. Details:
[`browser/docs/WINDOWS-LOCAL.md`](browser/docs/WINDOWS-LOCAL.md).

## Test

```
node browser/tests/run.mjs
```

Starts the built browser and checks what it does: [`browser/tests/README.md`](browser/tests/README.md).

## Working on it

[`AGENTS.md`](AGENTS.md) has the rules and the map, for people and for AI agents of any
kind. [`browser/docs/ARCHITECTURE.md`](browser/docs/ARCHITECTURE.md) shows how it is put
together and how to add a page, a setting or a hook, with an example of each.

## Licence

[GPL-3.0](LICENSE). Deck is built on [Mast](https://github.com/mast-browser/mast) by 0xmiki,
which builds on Chromium, whose code keeps its BSD-style notices. The built-in backgrounds
are public-domain paintings ([credits](browser/wallpapers/CREDITS.md)).
