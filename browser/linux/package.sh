#!/usr/bin/env bash
# Make Deck's Linux downloads from the folder linux/build.sh packs (<root>/dist/deck), in
# <root>/dist/release:
#   deck-browser_amd64.deb     Debian, Ubuntu, Linux Mint, Pop!_OS and the like
#   deck-browser.x86_64.rpm    Fedora, openSUSE and the like
#   deck-linux-x86_64.tar.xz   everything else: unpack it and run its install.sh
# The names stay the same from one release to the next, so a link to "the latest" always works.
# The version is the newest "## Deck x.y.z" in CHANGELOG.md. Not signed. Takes a few minutes.
set -euo pipefail
export LC_ALL=C
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
M=$(cd "$HERE/.." && pwd)
REPO=$(cd "$M/.." && pwd)
ROOT=${DECK_BUILD_ROOT:-$HOME/deck-build}
SRC=$ROOT/dist/deck
OUT=$ROOT/dist/release
STAGE=$ROOT/dist/stage
ICONS=$M/src/overrides/chrome/app/theme/chromium
NFPM_VERSION=2.49.0

die() { echo "package.sh: $*" >&2; exit 1; }
say() { printf '\n== %s\n' "$*"; }

[ -x "$SRC/chrome" ] || die "no build in $SRC: run linux/build.sh first"
VERSION=$(sed -n 's/^## Deck \([0-9][0-9.]*\) .*/\1/p' "$REPO/CHANGELOG.md" | head -1)
[[ $VERSION =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die "no '## Deck x.y.z (...)' heading in CHANGELOG.md"
say "Deck $VERSION"

# nfpm (https://github.com/goreleaser/nfpm) writes both packages. One program from its release,
# checked against that release's checksums.
NFPM=$(command -v nfpm || true)
if [ -z "$NFPM" ]; then
	NFPM=$ROOT/tools/nfpm-$NFPM_VERSION
	if [ ! -x "$NFPM" ]; then
		tmp=$(mktemp -d)
		base=https://github.com/goreleaser/nfpm/releases/download/v$NFPM_VERSION
		name=nfpm_${NFPM_VERSION}_Linux_x86_64.tar.gz
		curl -fsSL --retry 3 -o "$tmp/$name" "$base/$name"
		curl -fsSL --retry 3 -o "$tmp/checksums.txt" "$base/checksums.txt"
		(cd "$tmp" && grep "  $name\$" checksums.txt | sha256sum -c --quiet -) || die "the nfpm download is damaged"
		tar -xzf "$tmp/$name" -C "$tmp" nfpm
		mkdir -p "$ROOT/tools"
		mv "$tmp/nfpm" "$NFPM"
		rm -rf "$tmp"
	fi
fi

rm -rf "$STAGE" "$OUT"
mkdir -p "$STAGE" "$OUT"
cp -a "$SRC" "$STAGE/deck-browser"
D=$STAGE/deck-browser
cp "$HERE/deck-browser.desktop" "$D/"
for s in 24 48 64 128 256; do cp "$ICONS/product_logo_$s.png" "$D/"; done
[ ! -e "$D/mast-version" ] || die "the build has a mast-version file: Deck has no update check to go with it yet"

say "The .tar.xz"
install -m 755 "$HERE/install.sh" "$D/install.sh"
XZ_OPT='-T0 -6' tar -C "$STAGE" --owner=0 --group=0 -cJf "$OUT/deck-linux-x86_64.tar.xz" deck-browser
rm "$D/install.sh"
# Listed by itself below, with the setuid bit.
mv "$D/chrome-sandbox" "$STAGE/chrome-sandbox"

# What it needs from the system. rpm: the very libraries the browser links, which Fedora and
# openSUSE both understand. GTK is loaded while running, so it is added by hand.
mapfile -t RPM_DEPS < <(
	readelf -d "$SRC/chrome" | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p' |
		grep -vE '^(libc|libm|libdl|libpthread|librt|libgcc_s|ld-linux-x86-64)\.so' | sed 's/$/()(64bit)/'
	echo 'libgtk-3.so.0()(64bit)'
	echo xdg-utils
)
# deb: the packages those are in. Debian 13 and Ubuntu 24.04 renamed some ("t64"), so either
# name will do.
DEB_DEPS=("libasound2t64 | libasound2" "libatk-bridge2.0-0t64 | libatk-bridge2.0-0"
	"libatk1.0-0t64 | libatk1.0-0" "libatspi2.0-0t64 | libatspi2.0-0" libcairo2
	"libcups2t64 | libcups2" libdbus-1-3 libexpat1 libgbm1 "libglib2.0-0t64 | libglib2.0-0"
	"libgtk-3-0t64 | libgtk-3-0" libnspr4 libnss3 libpango-1.0-0 libudev1 libx11-6 libxcb1
	libxcomposite1 libxdamage1 libxext6 libxfixes3 libxkbcommon0 libxrandr2 xdg-utils)
list() { for d in "$@"; do printf '      - "%s"\n' "$d"; done; }

{
	cat <<YAML
name: deck-browser
arch: amd64
platform: linux
version: "$VERSION"
release: "1"
maintainer: "Deck <https://github.com/Dawit-Sh/deck>"
homepage: https://github.com/Dawit-Sh/deck
license: GPL-3.0
description: |
  A browser for deep work: distractions stay blocked, every account has its own
  container, and every project has its own tabs. Built on Mast and Chromium.
section: web
priority: optional
contents:
  - src: $D
    dst: /opt/deck-browser
    type: tree
  - src: $STAGE/chrome-sandbox
    dst: /opt/deck-browser/chrome-sandbox
    file_info:
      mode: 04755
  - src: /opt/deck-browser/chrome
    dst: /usr/bin/deck-browser
    type: symlink
  - src: $HERE/deck-browser.desktop
    dst: /usr/share/applications/deck-browser.desktop
YAML
	for s in 24 48 64 128 256; do
		printf '  - src: %s\n    dst: %s\n' "$ICONS/product_logo_$s.png" "/usr/share/icons/hicolor/${s}x$s/apps/deck-browser.png"
	done
	cat <<YAML
scripts:
  postinstall: $HERE/postinst.sh
  postremove: $HERE/postrm.sh
deb:
  compression: xz
rpm:
  compression: xz
overrides:
  deb:
    depends:
$(list "${DEB_DEPS[@]}")
  rpm:
    depends:
$(list "${RPM_DEPS[@]}")
YAML
} > "$STAGE/nfpm.yaml"
say "The .deb"
"$NFPM" package -f "$STAGE/nfpm.yaml" -p deb -t "$OUT/deck-browser_amd64.deb"
say "The .rpm"
"$NFPM" package -f "$STAGE/nfpm.yaml" -p rpm -t "$OUT/deck-browser.x86_64.rpm"

rm -rf "$STAGE"
(cd "$OUT" && sha256sum deck-browser_amd64.deb deck-browser.x86_64.rpm deck-linux-x86_64.tar.xz > SHA256SUMS-linux && cat SHA256SUMS-linux)
ls -lh "$OUT"
