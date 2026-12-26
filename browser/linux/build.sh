#!/usr/bin/env bash
# Build Deck on a 64-bit Linux PC, start to finish: the twin of win/build.ps1. It runs the same
# Python helpers in the same order, so the two builds can't drift apart.
#
#   bash browser/linux/build.sh [stage ...]
#
# Without a stage it does them all, in this order. Each can be run again at any time and goes on
# where it stopped:
#   deps       the programs the build needs (Ubuntu or Debian; asks for your password)
#   sync       Chromium's source at the version in chromium_version.txt (large: hours at home)
#   configure  Deck's patches and code put into it, and the build configured
#   own        only the files that are Deck's or that Deck changes, so a mistake shows early
#   build      the browser
#   pack       what the browser needs at runtime, in <root>/dist/deck
# linux/package.sh then makes the .deb, the .rpm and the .tar.xz from that folder.
#
# Everything lands in DECK_BUILD_ROOT (default ~/deck-build): about 60 GB. Needs 16 GB of memory.
# DECK_BUILD_SECONDS=18000 stops `own` and `build` after that long with exit code 75, to be
# gone on with later (GitHub's machines are lent for six hours at a time:
# .github/workflows/linux.yml).
set -euo pipefail

M=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd) # browser/
REPO=$(cd "$M/.." && pwd)
ROOT=${DECK_BUILD_ROOT:-$HOME/deck-build}
C=$ROOT/chromium
S=$C/src
OUT=$S/out/Official
VERSION=$(tr -d '[:space:]' < "$M/chromium_version.txt")
TOOLS=$ROOT/depot_tools
export PATH=$TOOLS:$PATH DEPOT_TOOLS_METRICS=0 DEPOT_TOOLS_UPDATE=0
export MAST_SRC=$S MAST_PATCH_WORK=$C/pw
BEGAN=$(date +%s)

say() { printf '\n== %s (%s)\n' "$*" "$(date '+%b %-d, %-I:%M %p')"; }
die() { echo "build.sh: $*" >&2; exit 1; }
retry() { # retry <times> <command...>: a line that drops costs one step, not the build
	local times=$1 try=1
	shift
	until "$@"; do
		((try < times)) || die "failed $times times: $*"
		sleep $((try * 20))
		try=$((try + 1))
		echo "  again: try $try of $times"
	done
}

# Run a compile, for at most what is left of DECK_BUILD_SECONDS. INT is what Ctrl+C sends: the
# build tool finishes writing down what it has done, so the next run goes on from there.
compile() {
	local code=0 left
	if [ -n "${DECK_BUILD_SECONDS:-}" ]; then
		left=$((DECK_BUILD_SECONDS - ($(date +%s) - BEGAN)))
		((left > 60)) || { say "Out of time: go on later"; exit 75; }
		timeout --signal=INT --kill-after=600 "$left" autoninja -C "$OUT" -k 0 "$@" || code=$?
		if ((code == 124 || code == 137)); then
			say "Out of time: go on later"
			exit 75
		fi
	else
		autoninja -C "$OUT" -k 0 "$@" || code=$?
	fi
	((code == 0)) || die "the compile failed ($code)"
}

stage_deps() {
	say "Programs the build needs"
	mkdir -p "$ROOT"
	command -v git >/dev/null || sudo apt-get install -y git
	[ -d "$TOOLS" ] || retry 4 git clone -q --depth 1 https://chromium.googlesource.com/chromium/tools/depot_tools.git "$TOOLS"
	"$TOOLS/ensure_bootstrap"
	# Chromium's own list, from the source itself once it is here (sync calls this again).
	if [ -f "$S/build/install-build-deps.sh" ]; then
		sudo -E "$S/build/install-build-deps.sh" --no-prompt --no-chromeos-fonts
		sudo apt-get install -y zstd patch binutils
	fi
}

stage_sync() {
	if [ "$(cat "$C/.mast-version" 2>/dev/null)" = "$VERSION" ]; then
		say "Chromium $VERSION is here already"
		return
	fi
	say "Chromium $VERSION"
	mkdir -p "$C"
	cd "$C"
	cat > .gclient <<-'GCLIENT'
		solutions = [{
		  "name": "src",
		  "url": "https://chromium.googlesource.com/chromium/src.git",
		  "managed": False,
		  "custom_deps": {},
		  "custom_vars": { "checkout_pgo_profiles": True },
		}]
	GCLIENT
	rm -f .mast-patches
	[ ! -d src/.git ] || git -C src reset --hard -q
	retry 4 gclient sync --nohooks --no-history -D --force --reset --revision "src@refs/tags/$VERSION"
	stage_deps
	cd "$C"
	say "Compilers and tools"
	retry 4 gclient runhooks
	echo "$VERSION" > .mast-version
}

stage_configure() {
	[ "$(cat "$C/.mast-version" 2>/dev/null)" = "$VERSION" ] || die "no Chromium $VERSION in $C: run the sync stage"
	[ "$(tr -d '[:space:]' < "$M/base.txt")" = chromium ] || die "only builds on the pristine-Chromium base (base.txt)"
	cd "$C"
	# Deck's hook patches, written anew by make-patches.py against the base (it reads git's HEAD,
	# not the files on disk), and put on a clean base only when they change.
	say "Patches"
	python3 "$M/remote/make-patches.py"
	local patches=() name sum
	while read -r name; do
		[ -f "$MAST_PATCH_WORK/$name" ] && patches+=("$MAST_PATCH_WORK/$name")
	done < <(sed -e 's/#.*//' -e 's/[[:space:]]*$//' -e '/^[[:space:]]*$/d' "$M/patches/series")
	((${#patches[@]})) || die "make-patches.py wrote no patches"
	sum=$(cat "$M/patches/series" "${patches[@]}" | sha256sum | cut -d' ' -f1)
	grep -qx /mast "$S/.git/info/exclude" 2>/dev/null || { mkdir -p "$S/.git/info"; echo /mast >> "$S/.git/info/exclude"; }
	if [ "$(cat .mast-patches 2>/dev/null)" != "$sum" ]; then
		rm -f .mast-patches
		python3 "$M/remote/keep-mtimes.py" save "$S" "$C/mast-mtimes.json"
		git -C src reset --hard -q
		for name in "${patches[@]}"; do
			echo "  ${name##*/}"
			git -C src apply -p1 "$name"
		done
		echo "$sum" > .mast-patches
	fi

	say "Deck's own code"
	# (Only files whose content changed are written, and those get the time of now: what hasn't
	# changed isn't compiled again, also after a fresh checkout of this repository.)
	mkdir -p "$S/mast"
	rsync -a --no-times --delete --checksum "$M/src/mast/" "$S/mast/"
	rsync -a --no-times --checksum "$M/src/overrides/" "$S/"
	python3 "$M/remote/embed-pages.py" "$S/mast/browser/resources" "$OUT/gen/mast/browser/resources" \
		"$REPO/blocklist/blocklist.json" "$S/mast/browser/resources/youtube_music.js"
	python3 "$M/remote/substitute-names.py" "$S"
	python3 "$M/remote/keep-mtimes.py" restore "$S" "$C/mast-mtimes.json"

	say "Configuring"
	mkdir -p "$OUT"
	python3 "$M/remote/privacy-args.py" "$M/privacy.json" "$C/mast-base-args.gn"
	python3 "$M/remote/merge-args.py" "$OUT/args.gn" "$C/mast-base-args.gn" "$M/remote/args.gn" "$M/linux/official.gn"
	cd "$S"
	gn gen "$OUT"
}

# The object files of Deck's own sources and of every Chromium source Deck changes.
own_objects() {
	{
		echo 'mast_[a-z_]+'
		sed -nE 's#^\+\+\+ b/.*/([A-Za-z0-9_]+)\.cc([[:space:]].*)?$#\1#p' "$MAST_PATCH_WORK"/*.patch
	} | sort -u | paste -sd'|' > "$C/own-names"
	ninja -C "$OUT" -t targets all 2>/dev/null |
		grep -oE "^obj/[^:]*/($(cat "$C/own-names"))\.o:" | tr -d : | grep -vE '(_unittest|_browsertest|/test/|/tests/)' | sort -u
}

stage_own() {
	cd "$S"
	local own
	mapfile -t own < <(own_objects)
	((${#own[@]})) || die "found none of Deck's own files in the build"
	say "Deck's own files and the ones it changes: ${#own[@]}"
	compile "${own[@]}"
}

stage_build() {
	cd "$S"
	say "The browser"
	# chrome_sandbox: the helper the packages install as chrome-sandbox, for systems that don't
	# let programs make their own sandbox (Ubuntu 24.04 and later).
	compile chrome chrome_sandbox
}

stage_pack() {
	say "What the browser reads from beside itself"
	local dist=$ROOT/dist/deck f
	rm -rf "$dist"
	mkdir -p "$dist"
	cd "$OUT"
	for f in chrome chrome_crashpad_handler icudtl.dat vk_swiftshader_icd.json locales MEIPreload \
		*.pak *.bin *.so *.so.*; do
		[ -e "$f" ] && cp -a "$f" "$dist/"
	done
	cp -a chrome_sandbox "$dist/chrome-sandbox"
	rm -f "$dist"/*.TOC "$dist"/locales/*.info "$dist"/*.info
	python3 "$M/remote/build-feeds.py" "$REPO/blocklist" "$dist/mast-feeds" "$C/mast-feeds-cache"
	python3 "$M/remote/build-extensions.py" "$M/extensions" "$dist/mast-extensions"
	mkdir -p "$dist/mast-wallpapers" "$dist/mast-fonts"
	cp "$M"/wallpapers/*.jpg "$dist/mast-wallpapers/"
	cp "$M"/fonts/* "$dist/mast-fonts/"
	cp "$REPO/LICENSE" "$dist/LICENSE"
	# The names of functions, which nobody needs to run it.
	find "$dist" -maxdepth 1 -type f \( -name chrome -o -name chrome-sandbox -o -name chrome_crashpad_handler -o -name '*.so' -o -name '*.so.*' \) \
		-exec strip --strip-unneeded {} +
	chmod 755 "$dist/chrome" "$dist/chrome-sandbox" "$dist/chrome_crashpad_handler"
	du -sh "$dist"
	ls -l "$dist"
}

stages=("$@")
((${#stages[@]})) || stages=(deps sync configure own build pack)
for stage in "${stages[@]}"; do
	declare -F "stage_$stage" >/dev/null || die "no stage called '$stage' (deps sync configure own build pack)"
done
for stage in "${stages[@]}"; do "stage_$stage"; done
say "Done"
