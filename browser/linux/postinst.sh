#!/bin/sh
# Runs as root after the .deb or .rpm installs or upgrades Deck.
set -e

# The sandbox helper must belong to root and be setuid (some tools drop the bit on unpacking).
if [ -e /opt/deck-browser/chrome-sandbox ]; then
	chown root:root /opt/deck-browser/chrome-sandbox
	chmod 4755 /opt/deck-browser/chrome-sandbox
fi

# AppArmor 4 (Ubuntu 24.04 and later, Linux Mint 22) keeps programs from making user
# namespaces, which Chromium's sandbox is made of. Allowed for Deck alone, the way Ubuntu does
# it for Chrome. Only on AppArmor 4: older ones don't know the abi line.
if [ -f /etc/apparmor.d/abi/4.0 ]; then
	cat > /etc/apparmor.d/deck-browser <<'PROFILE'
# Installed by the deck-browser package: lets Deck's sandbox use user namespaces.
abi <abi/4.0>,
include <tunables/global>

profile deck-browser /opt/deck-browser/chrome flags=(unconfined) {
  userns,

  include if exists <local/deck-browser>
}
PROFILE
	if command -v apparmor_parser >/dev/null 2>&1 && [ -d /sys/kernel/security/apparmor ]; then
		apparmor_parser -r -T -W /etc/apparmor.d/deck-browser || true
	fi
fi

command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database -q /usr/share/applications || true
command -v gtk-update-icon-cache >/dev/null 2>&1 && gtk-update-icon-cache -q -t /usr/share/icons/hicolor || true
exit 0
