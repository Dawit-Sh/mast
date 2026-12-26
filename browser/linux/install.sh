#!/bin/sh
# Puts Deck from this folder into your home folder and your app menu. No administrator needed,
# except where the system won't let programs make their own sandbox (it says so then).
#
#   ./install.sh              install, or update an earlier one
#   ./install.sh --uninstall  remove it (your tabs, bookmarks and settings stay)
#
# On Debian, Ubuntu, Mint, Fedora or openSUSE, take the .deb or the .rpm instead: they also
# install the libraries Deck needs.
set -eu
FROM=$(cd "$(dirname "$0")" && pwd)
DIR=$HOME/.local/opt/deck-browser
SHARE=${XDG_DATA_HOME:-$HOME/.local/share}
has() { command -v "$1" >/dev/null 2>&1; }
say() { printf '%s\n' "$*"; }

if [ "${1:-}" = --uninstall ]; then
	rm -rf "$DIR"
	rm -f "$SHARE/applications/deck-browser.desktop" "$HOME/.local/bin/deck-browser" "$SHARE"/icons/hicolor/*/apps/deck-browser.png
	say "Deck is removed. Your profile is still in ~/.config/deck-browser: delete that folder to remove everything."
	exit 0
fi
[ "$(uname -m)" = x86_64 ] || { say "Deck is only built for 64-bit Intel and AMD PCs (x86_64) so far."; exit 1; }
[ -x "$FROM/chrome" ] || { say "Run this from the unpacked Deck folder."; exit 1; }
if has ldd; then
	missing=$(ldd "$FROM/chrome" 2>/dev/null | sed -n 's/^[[:space:]]*\(.*\) => not found$/  \1/p')
	[ -z "$missing" ] || { say "These libraries are missing. Install them with your system's packages, then run this again:"; say "$missing"; exit 1; }
fi

rm -rf "$DIR.new"
mkdir -p "$DIR.new" "$SHARE/applications" "$HOME/.local/bin"
cp -a "$FROM/." "$DIR.new/"
rm -rf "$DIR"
mv "$DIR.new" "$DIR"
ln -sf "$DIR/chrome" "$HOME/.local/bin/deck-browser"
sed "s|/opt/deck-browser/|$DIR/|g" "$DIR/deck-browser.desktop" > "$SHARE/applications/deck-browser.desktop"
for size in 24 48 64 128 256; do
	mkdir -p "$SHARE/icons/hicolor/${size}x$size/apps"
	cp "$DIR/product_logo_$size.png" "$SHARE/icons/hicolor/${size}x$size/apps/deck-browser.png"
done
has update-desktop-database && update-desktop-database -q "$SHARE/applications" || true

# Chromium keeps web pages in a sandbox made of user namespaces. Where the system doesn't allow
# those, it needs its helper, which has to belong to root.
if ! { has unshare && unshare -Ur true 2>/dev/null; }; then
	say "Your system doesn't let programs make their own sandbox, so Deck's helper needs an administrator once:"
	say "  sudo chown root:root $DIR/chrome-sandbox && sudo chmod 4755 $DIR/chrome-sandbox"
	if has sudo; then
		sudo chown root:root "$DIR/chrome-sandbox" && sudo chmod 4755 "$DIR/chrome-sandbox"
	fi
fi
say "Deck is installed. Open it from your app menu, or run: $HOME/.local/bin/deck-browser"
