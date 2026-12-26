# Changelog

## Deck 0.1.0 (Chromium 159.0.8154.58)

The first release of Deck, for 64-bit Windows. Everything Mast does, and:

- Containers, kept for good or until their tabs or Deck close, with a page that lists what each one holds.
- Workspaces, tab stacks, and up to four pages tiled in one window: drag a tab onto the page to tile it, drag the line between two pages to resize them.
- A command palette on Ctrl+E: tabs, commands, closed tabs, bookmarks and history.
- Downloads in several parts, with a queue, a speed limit, and picking up after a lost connection or a restart.
- Notes in Markdown, a reading list that keeps copies, RSS feeds, bookmarks with tags, and history by day, week and month.
- Tabs that go to sleep, and tabs that come back after a crash, with a page that says what happened.
- uBlock Origin, built in.
- Twelve paintings of cities at night that take turns on the new tab page.

# Mast's releases

What Deck is built on, up to the point where it left. What's new in each Mast release. Add a line under **Unreleased** as things land;
`./mast publish` puts that list in the GitHub release's notes, then files it under the
release's version (docs/RELEASING.md).

## Unreleased

- The blocklist panel on the new tab is glass now, like the saved-site circles: your picture shows through it, blurred, and the boxes inside are lighter washes instead of darker greys. It is as tall as what's in it, with no empty strip under the Block row.

## 0.1.2 (Chromium 159.0.8154.58)

- Mast is now built on Chromium 159.0.8154.58, with its security fixes.
- With "Tab bar on websites" set to match the site, the tab bar also matches files opened from your computer (`file://` pages), not only websites.
- Google's "Continue as …" sign-in box opens just left of the address bar instead of under it. A site's request to show notifications opened on top of it there, and its Block and Allow buttons ignored clicks.
- Downloading a program or script from a site you haven't visited before no longer shows "Unverified download blocked". That warning only meant Safe Browsing is off, which it still is in Mast for now.
- A site opened from the new tab page that sets no background of its own (Hacker News' login, plain text pages) shows white again, as in other browsers. It was black, with its black text unreadable.

## 0.1.1 (Chromium 158.0.8127.88)

- Built on Chromium 158 (158.0.8127.88).
- Mast now turns off Google's services in Chromium itself, the way Brave does, instead of building on ungoogled-chromium. Everything it turns off is listed, with the reason, in `browser/privacy.json`. Google search, the Web Store and Widevine work as before; Safe Browsing stays off for now.
- The new tab page's saved sites are a slim column of round glass icons on the left edge. A site's name shows beside it when you point at it.
- Mast's font, Inter, now comes with the browser, so its pages and menus look the same on every system. Where Inter wasn't installed (Ubuntu, for one), they fell back to the system's font.
- NixOS: install Mast from its flake (`github:mast-browser/mast`) and update it with the rest of the system. See the README.

## 0.1.0 (Chromium 157.0.8103.78)

- New version numbers: this is Mast 0.1.0, built on Chromium 157.0.8103.78. Releases count up from here (0.1.1, 0.1.2 …) instead of carrying Chromium's version and a timestamp.
- Settings → About shows Mast's version beside Chromium's: "Version 0.1.0 (Chromium 157.0.8103.78)".
- Truer-colour scans of *Among the Sierra Nevada* and *Ulysses Deriding Polyphemus* for the built-in backgrounds.
- While a website loads, the page area takes the tab bar's colour (the site's own with Match site) instead of Chromium's grey.
- Customize no longer credits NASA when no built-in background is picked; a built-in painting still shows its credit.
- The new tab page stays Mast's with any search engine. Brave Search and Bing used to replace it with their own.
- Profiles are hidden for now: no profile row in the menu, and no adding profiles or guest mode.
- The welcome screen shows its picture as it is, with no dark wash that set the page apart from the tab bar.

## 157.0.8103.78-202611191046

- New built-in backgrounds, all public-domain paintings: *Among the Sierra Nevada* by Albert Bierstadt (the new default), *Ulysses Deriding Polyphemus* by J. M. W. Turner and *The Ninth Wave* by Ivan Aivazovsky. They replace the NASA photos.
- Icons on the new tab page lie flat, like on a desktop, with a lighter shadow under their names.
- Importing from Firefox puts its toolbar's sites on the new tab page and everything else in a "From Mozilla Firefox" folder, like the other browsers. Firefox bookmarks used to go into a bookmarks bar Mast doesn't show.
- Importing from Firefox while it's open now asks you to close it first, instead of reporting an import that didn't happen.
- Import finds Chrome, Brave, Edge, Vivaldi, Opera and Chromium installed as a Snap or Flatpak (Ubuntu's Chromium is a Snap).
- openSUSE: Mast tells you when a new version is out, with the command that updates it.

## 157.0.8103.78-202611190537

The first public release, for Linux.

- **Block**: pick a length of time and every distraction category closes until it's over.
- **YouTube your way**: allow it, block Shorts, allow music only, or block it all.
- **Your own categories**: add sites to Mast's lists, or make lists of your own.
- **Your sites on the new tab**: the star saves a site there, on a background you pick.
- **Bring everything over**: bookmarks, history and extensions from Chrome, Brave, Edge, Vivaldi or Opera, in one click.
- **No Google by default**: built on ungoogled-chromium; Chrome extensions still work, and Widevine (Spotify, Netflix) downloads only if you say yes.
- **Updates with your system**: the .deb and .rpm add Mast's signed package source for apt and dnf.
