#!/bin/sh
# Runs inside a fresh system (a container; .github/workflows/linux.yml): installs Deck's package
# the way that system does, then opens a page with it as an ordinary user. /w is the repository,
# with the packages in /w/deck-linux.
set -eu
P=/w/deck-linux
if command -v apt-get >/dev/null; then
	apt-get update -qq
	DEBIAN_FRONTEND=noninteractive apt-get install -y -qq "$P/deck-browser_amd64.deb" >/dev/null
elif command -v dnf >/dev/null; then
	dnf install -y -q "$P/deck-browser.x86_64.rpm"
elif command -v zypper >/dev/null; then
	zypper --non-interactive --quiet install --allow-unsigned-rpm "$P/deck-browser.x86_64.rpm"
else
	# Arch and the rest: the libraries by hand, then the folder and its installer.
	pacman -Syu --noconfirm --quiet alsa-lib at-spi2-core cairo cups dbus expat gtk3 libdrm libxcomposite libxdamage \
		libxkbcommon libxrandr mesa nspr nss pango systemd-libs xdg-utils >/dev/null
fi
useradd -m someone 2>/dev/null || adduser -D someone
cat > /tmp/go.sh <<'GO'
set -eu
cd
if ! command -v deck-browser >/dev/null; then
	tar -xJf /w/deck-linux/deck-linux-x86_64.tar.xz
	./deck-browser/install.sh
	PATH=$HOME/.local/bin:$PATH
fi
deck-browser --version
echo '<title>x</title><p id=a>no</p><script>a.textContent = "It " + "works"</script>' > page.html
# A container has no sandbox to offer, so this start goes without; the tests check it for real.
timeout 60 deck-browser --headless --no-sandbox --disable-gpu --dump-dom "file://$HOME/page.html" 2>err.txt | tee out.txt
grep -q 'It works' out.txt || { tail -20 err.txt; exit 1; }
GO
chmod 644 /tmp/go.sh
su someone -c 'sh /tmp/go.sh'
echo "It opens a page here."
