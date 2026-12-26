#!/bin/sh
# Runs as root after the .deb or .rpm removes Deck. On an upgrade (deb: "upgrade", rpm: 1) the
# new package has already written its AppArmor profile, so that stays.
case "${1:-}" in
remove | purge | 0)
	if [ -f /etc/apparmor.d/deck-browser ]; then
		if command -v apparmor_parser >/dev/null 2>&1 && [ -d /sys/kernel/security/apparmor ]; then
			apparmor_parser -R /etc/apparmor.d/deck-browser 2>/dev/null || true
		fi
		rm -f /etc/apparmor.d/deck-browser
	fi
	;;
esac
exit 0
