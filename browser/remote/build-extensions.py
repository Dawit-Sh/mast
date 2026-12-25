#!/usr/bin/env python3
"""Unpacks the extensions that ship inside the browser (browser/extensions/README.md).

    python remote/build-extensions.py <browser/extensions> <build folder>/mast-extensions

For each folder with an extension.json: checks the zip against its SHA-256, unpacks it into
<out>/<folder>/, and adds the "key" from extension.json to manifest.json (that fixes the
extension's id; nothing else is changed). A folder that is already there from the same zip
and the same key is left as it is.

`listing(<browser/extensions>)` is also what remote/make-patches.py uses to write the
installer's list, so the two can't disagree about which files there are.
"""
import hashlib
import io
import json
import os
import re
import shutil
import sys
import zipfile

# Folder and file names the installer's list (an .ini file read with glob) takes as they
# are. A name outside this stops the build: better than a file silently left out.
SAFE = re.compile(r"^[A-Za-z0-9._@+-]+$")


def extensions(src):
    """[(folder of the repo, extension.json as a dict)], sorted."""
    found = []
    for name in sorted(os.listdir(src)):
        spec = os.path.join(src, name, "extension.json")
        if os.path.isfile(spec):
            with io.open(spec, encoding="utf-8") as f:
                found.append((os.path.join(src, name), json.load(f)))
    return found


def members(here, spec):
    """The files of the extension's zip as paths inside the extension, checked."""
    root = spec["root"].strip("/") + "/"
    out = []
    with zipfile.ZipFile(os.path.join(here, spec["zip"])) as z:
        for info in z.infolist():
            name = info.filename
            if name.endswith("/"):
                continue
            if not name.startswith(root):
                sys.exit(f"{spec['zip']}: {name} is outside {root}")
            inner = name[len(root):]
            parts = inner.split("/")
            if not inner or any(p in ("", ".", "..") or not SAFE.match(p) for p in parts):
                sys.exit(f"{spec['zip']}: a file name the installer can't take: {name}")
            out.append(inner)
    lowered = {}
    for inner in out:
        if lowered.setdefault(inner.lower(), inner) != inner:
            sys.exit(f"{spec['zip']}: two names that differ only in case: {inner}")
    return sorted(out)


def listing(src):
    """For the installer: [(folder under mast-extensions, sub-folder or '', file names
    without a dot in that sub-folder)], one entry per sub-folder that holds files."""
    out = []
    for here, spec in extensions(src):
        folders = {}
        for inner in members(here, spec):
            sub, _, name = inner.rpartition("/")
            folders.setdefault(sub, []).append(name)
        for sub in sorted(folders):
            out.append((spec["folder"], sub, sorted(n for n in folders[sub] if "." not in n)))
    return out


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def build(src, out):
    os.makedirs(out, exist_ok=True)
    wanted = set()
    for here, spec in extensions(src):
        for field in ("name", "version", "zip", "sha256", "root", "folder", "id", "key"):
            if not spec.get(field):
                sys.exit(f"{here}/extension.json: no \"{field}\"")
        if not SAFE.match(spec["folder"]):
            sys.exit(f"{here}/extension.json: \"folder\" must be a plain name")
        archive = os.path.join(here, spec["zip"])
        got = sha256(archive)
        if got != spec["sha256"].lower():
            sys.exit(f"{archive}: SHA-256 is {got}, extension.json says {spec['sha256']}")
        wanted.add(spec["folder"])
        to = os.path.join(out, spec["folder"])
        stamp = os.path.join(out, spec["folder"] + ".stamp")
        mark = got + " " + spec["key"]
        if os.path.isdir(to) and os.path.isfile(stamp) and open(stamp).read() == mark:
            print(f"{spec['name']} {spec['version']}: already unpacked")
            continue
        shutil.rmtree(to, ignore_errors=True)
        if os.path.exists(stamp):
            os.remove(stamp)
        names = members(here, spec)
        root = spec["root"].strip("/") + "/"
        with zipfile.ZipFile(archive) as z:
            for inner in names:
                target = os.path.join(to, *inner.split("/"))
                os.makedirs(os.path.dirname(target), exist_ok=True)
                with z.open(root + inner) as a, open(target, "wb") as b:
                    shutil.copyfileobj(a, b)
        manifest = os.path.join(to, "manifest.json")
        with io.open(manifest, encoding="utf-8") as f:
            data = json.load(f)
        if data.get("version") != spec["version"]:
            sys.exit(f"{archive}: its manifest says version {data.get('version')}, extension.json says {spec['version']}")
        data["key"] = spec["key"]
        with io.open(manifest, "w", encoding="utf-8", newline="\n") as f:
            json.dump(data, f, indent=2, ensure_ascii=False)
            f.write("\n")
        with open(stamp, "w") as f:
            f.write(mark)
        print(f"{spec['name']} {spec['version']}: {len(names)} files in {to}")
    # An extension that is no longer in the repo leaves the build folder too, or the
    # installer would go on packing it.
    for name in os.listdir(out):
        base = name[:-6] if name.endswith(".stamp") else name
        if base not in wanted:
            path = os.path.join(out, name)
            shutil.rmtree(path, ignore_errors=True) if os.path.isdir(path) else os.remove(path)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    build(sys.argv[1], sys.argv[2])
