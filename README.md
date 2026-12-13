<div align="center">

<img src="brand/app-icon/app-icon.svg" width="80" height="80" alt="Mast">

# Mast

A browser for deep work that lets you block distractions for good.

[![License: GPL-3.0](https://img.shields.io/badge/license-GPL--3.0-2b2b2b)](LICENSE)
[![Chromium 159](https://img.shields.io/badge/Chromium-159-2b2b2b)](browser/chromium_version.txt)
[![Linux](https://img.shields.io/badge/platform-Linux-2b2b2b)](#install)

[What it does](#what-it-does) · [Install](#install) · [Build](#build) · [Licence](#licence)

<img src=".github/readme/newtab.jpg" alt="Mast's new tab page over a painting: tabs and the address bar in one row, saved sites on the left, and a running block, &quot;Blocked until 10:21 AM&quot;" width="100%">

<sub>Scaled down to fit. <a href="https://raw.githubusercontent.com/mast-browser/mast/main/.github/readme/newtab-1080p.jpg">See it at true size</a> (a 1920 × 1080 screen).</sub>

</div>

## What it does

<img src=".github/readme/block.webp" width="100%" alt="Mast's block panel over The Ninth Wave: lengths from 1 hour to Forever, the Block button, and a running block, &quot;Blocked until 10:21 AM, 3:59:41 left&quot;">

**Block**: pick a length of time and every distraction category closes until it's over.

<img src=".github/readme/youtube.webp" width="100%" alt="Mast's YouTube choices over Among the Sierra Nevada: Allow all, Block Shorts (picked), Allow music only, Block all; &quot;Shorts blocked until 6:00 PM&quot;">

**YouTube your way**: allow it, block Shorts, allow music only, or block it all.

<img src=".github/readme/categories.webp" width="100%" alt="Mast's categories over Ulysses Deriding Polyphemus: social media, video, news and the rest, ticked or not, two lists of your own, and a new one being named">

**Your own categories**: add sites to Mast's lists, or make lists of your own.

<img src=".github/readme/tab-bar.webp" width="100%" alt="Three Mast windows over Ulysses Deriding Polyphemus, each with its tab row in the colour of the website it shows: deep teal, indigo, and cream with dark text">

**A tab bar that matches the site**: the row of tabs can take each website's own colour, so the browser and the page read as one. Or keep your picture behind it.

<img src=".github/readme/privacy.webp" width="100%" alt="Google services Mast turns off, each struck through with its reason, over The Ninth Wave">

**No Google by default**: Mast turns off Chromium's Google services itself, each one listed with its reason in [`privacy.json`](browser/privacy.json), and checks every release for new ones. Chrome extensions still work.

## Install

```sh
curl -fsSL https://github.com/mast-browser/mast/releases/latest/download/install.sh | sh
```

64-bit Linux. On Debian, Ubuntu, Fedora and openSUSE, updates then come with the system's own.

### NixOS

Add Mast to your flake:

```nix
# flake.nix
inputs.mast = {
  url = "github:mast-browser/mast";
  inputs.nixpkgs.follows = "nixpkgs";
};

# configuration.nix (with inputs passed to your modules)
environment.systemPackages = [ inputs.mast.packages.x86_64-linux.default ];
```

Update it with the rest of your system: `nix flake update mast`, then `nixos-rebuild switch`.
To try it first: `nix run github:mast-browser/mast`.

## Build

The browser is built on a rented server from `browser/` (see [`browser/docs/RELEASING.md`](browser/docs/RELEASING.md)).

## Licence

[GPL-3.0](LICENSE). Mast builds on Chromium, whose code keeps its BSD-style notices. The built-in backgrounds are public-domain paintings ([credits](browser/wallpapers/CREDITS.md)).
