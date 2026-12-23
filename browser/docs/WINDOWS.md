# Mast on Windows

Plan and findings for the Windows build (written 2026-11-29, Chromium 158). Nothing here is
built yet.

**Status: paused until the Linux build has about 100 users.** The toolchain is packaged and
stored, the research below is done, and nothing is running or billed (R2's free tier holds
the zip). To pick it up, start at "Resuming".

## Where everything is

| What | Where |
|---|---|
| Toolchain zip `b7a49ced21.zip` (2.2 GB, 2,321,542,580 bytes) | R2 bucket `mast-toolchain`, key `win-toolchain/b7a49ced21.zip` (Cloudflare account) |
| Access to that bucket | Worker `mast-toolchain` ([`tools/toolchain-drop/`](../tools/toolchain-drop/)); its token is on the maintainer's laptop at `~/.config/mast/toolchain-token` |
| Windows VM | None kept (the image was deleted 2026-11-29 to stop its cost). AWS us-east-1 still has the free pieces for a new one: key pair `mast-windows` (`~/.ssh/mast-windows.pem` decrypts the Administrator password), security group `mast-windows` (closed; open RDP to your own IP per session), IAM role `mast-windows` (Systems Manager, so commands run without RDP) |

## Resuming

1. Builder: download the zip from the Worker (`curl -H "Authorization: Bearer $(cat token)"
   https://<worker>/win-toolchain/b7a49ced21.zip`), point depot_tools at it (below), and add
   the `--win` target to `./mast build` (`target_os`, `out/win`, `mini_installer`).
2. `./mast check-patches` against Chromium's Windows files; fix the items under "What needs
   changing".
3. Build, then start a Windows Server 2025 VM (m7i.xlarge, about $0.38/h) to look at it, and
   delete it afterwards.
4. If Chromium has moved to a new `TOOLCHAIN_HASH`/`SDK_VERSION` by then, repackage: a fresh
   VM, the steps under "The toolchain" (about an hour), then upload the new zip through the
   Worker (`?create` / `?uploadId&part` / `?complete`).

## How it's built

(A second route, a native build on a Windows PC with `browser/win/`, is in
[WINDOWS-LOCAL.md](WINDOWS-LOCAL.md).)

Cross-compiled on the Linux builder, the way Chromium documents (`docs/win_cross.md`) and
Firefox ships its own Windows releases. Same pipeline, a second target: `target_os = ["win"]`
in `.gclient`, an `out/win` folder with `target_os = "win"`, and `mini_installer` for the
installer.

### The toolchain

Microsoft's compiler and SDK can't be downloaded on Linux, so they are packaged once on a
Windows machine with depot_tools' `win_toolchain/package_from_installed.py` and copied to the
builder. The zip may not be redistributed: it lives in a private S3 bucket and on the builder
only.

Chromium 158 wants (`build/vs_toolchain.py`): Visual Studio 2026 (18, toolset VC145) and
Windows SDK `10.0.28000` (Chromium's own package is 10.0.28000.2270), with the SDK's
debugging tools. Steps on a clean Windows Server VM:

1. Visual Studio 2026 Community with `NativeDesktop`, `VC.ATLMFC`, `VC.Tools.ARM64`,
   `VC.MFC.ARM64`, `--includeRecommended`.
2. Windows SDK 10.0.28000.2270 from Microsoft's SDK downloads page, all features (the
   debuggers are required).
3. `python package_from_installed.py 2026 -w 10.0.28000.0` gives `<hash>.zip`.
4. On the builder: `DEPOT_TOOLS_WIN_TOOLCHAIN_BASE_URL=<dir with the zip>` and
   `GYP_MSVS_HASH_<Chromium's TOOLCHAIN_HASH>=<hash>`; the SDK files need a case-insensitive
   folder (`ciopfs`, as `win_cross.md` describes).

A new Chromium that changes `TOOLCHAIN_HASH` or `SDK_VERSION` means packaging again.

**Packaged 2026-11-29:** `b7a49ced21.zip` (2.2 GB; VS 2026 Community 18.12.1, SDK
10.0.28000.2270 with debuggers, x64/x86/ARM64), packaged on an AWS Windows Server 2025 VM and
kept in R2 (see "Where everything is"). The zip may not be redistributed, so the bucket is
private.

## The one-row tab bar

Read in Chromium 158's code (`chrome/browser/ui/views/frame/`):

- Windows always uses `BrowserFrameViewWin` (`ThemeHelperWin::ShouldUseNativeFrame()`), with a
  custom-drawn titlebar (`titlebar_config.cc`: `ShouldBrowserCustomDrawTitlebar()` is `true`).
- The minimise, maximise and close buttons are Chromium views (`WindowsCaptionButton` in a
  `BrowserCaptionButtonContainer`, 45 px each), not DWM's. Their space is reserved as
  `trailing_exclusion` in `GetBrowserLayoutParams()`, which the shared layout already
  subtracts from the tab strip's row.
- Every `mast-onerow.patch` edit is in shared code, so Mast's row ends where minimise begins
  without frame changes, and the Windows titlebar paints `GetFrameImage()`, so the wallpaper
  hook applies.

What needs changing:

1. **Snap Layouts** (Windows 11's menu on hovering maximise) needs the maximise button to hit-test as
   `HTMAXBUTTON`. `BrowserView::NonClientHitTest` treats everything below the toolbar's top as
   `HTCLIENT`, and in one row that is the whole row, so the frame never tests its buttons. The
   buttons still click; the menu doesn't show. Fix: in one-row mode, return `HTNOWHERE` for
   points outside the tab strip and toolbar controls, and `HTCAPTION` for the toolbar's empty
   space (`TopContainerView::IsPositionInWindowCaption`, as vertical tabs do). This also makes
   empty toolbar space draggable on Linux.
2. **Colours:** `native_chrome_color_mixer_win.cc` runs after Mast's mixer and sets the caption
   button and accent-border colours (`kColorCaptionButtonForeground*`,
   `kColorAccentBorderActive/Inactive`, `kColorSysHeader*` when Windows colours title bars).
   Mast has to set these for Windows.
3. **Fonts, paths, icons:** bundled Inter goes through fontconfig on Linux (`fontconfig_util.cc`);
   Windows needs its own way to load it. The profile folder name is set in
   `chrome_paths_linux.cc`; Windows' is `chrome_paths_win.cc`. Windows icons are `.ico`
   (`chrome/app/theme/chromium/win/`), which `brand.mjs` can write. The importer needs Windows'
   profile locations (`%LOCALAPPDATA%`).
4. **Updates:** no apt or dnf. First the update check links to the new installer; a silent
   updater (Omaha, as Chrome and Brave use) later.

To check on screen: the row's height against the painted frame (the frame paints the
TabStrip's height, Mast sizes the row from the tab strip region), the wallpaper's alignment
in the titlebar (`PaintTitlebar` offsets it differently from Linux), and the 1 px accent
border on restored windows.

Prior art: Helium's compact layout (`patches/helium/ui/layout/compact.patch`) moves the tab
strip into the toolbar instead, and ships on Windows with no frame patches. Chromium 158's
vertical tabs also put the toolbar beside the caption buttons.

## Later

- Code signing: unsigned installers get SmartScreen's warning. Azure Trusted Signing or an
  OV certificate.
- Widevine: some streaming sites on Windows need Google's VMP signature for the browser.
