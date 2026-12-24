#!/usr/bin/env python3
"""Syntax-check the Chromium files that carry Mast's hooks, without waiting for the build.

A full Windows build takes most of a day on a laptop, and the files with hooks in them
(browser_view.cc and friends) come late in it. This runs the build's own compiler command on
just those files with /Zs (parse and check, write nothing), so a mistake in a hook shows in
minutes. It needs a configured out directory whose generated headers exist: run it once the
build has got past Mast's own files (build.ps1's preflight), beside the build or after it.

    python win/check-hooks.py                 every .cc that browser/patches touches
    python win/check-hooks.py chrome/browser/ui/views/frame/browser_view.cc ...

The command is put together from toolchain.ninja's cxx rule and the target's own .ninja
file, because asking ninja for it means loading the whole build graph, which takes many
minutes while a build is running. Nothing in the out directory is written.

Results go to <root>/logs/hookcheck/: summary.txt, and one .txt per file with the
compiler's output. Exit status is the number of files with errors.
"""
import glob
import io
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.environ.get("MAST_SRC", r"C:\src\chromium\src")
OUT = os.path.join(SRC, "out", os.environ.get("MAST_OUT", "Mast"))
LOG = os.path.join(os.path.dirname(os.path.dirname(SRC)), "logs", "hookcheck")
# A header the build has not generated yet, or a module it has not compiled yet: the file
# can't be judged, which is not the same as a mistake in it.
NOT_READY = re.compile(r"file not found|module file .* not found|no such file or directory", re.I)


def say(text):
    with io.open(os.path.join(LOG, "summary.txt"), "a", encoding="utf-8") as f:
        f.write(time.strftime("%H:%M:%S ") + text + "\n")
    print(text, flush=True)


def expand(value, scope):
    """ninja's $-escapes and ${variable} references."""
    out, i = [], 0
    while i < len(value):
        c = value[i]
        if c != "$":
            out.append(c)
            i += 1
            continue
        n = value[i + 1] if i + 1 < len(value) else ""
        if n and n in "$ :":
            out.append(n)
            i += 2
        elif n == "{":
            j = value.index("}", i)
            out.append(scope.get(value[i + 2:j], ""))
            i = j + 1
        else:
            m = re.match(r"[A-Za-z0-9_-]+", value[i + 1:])
            if m:
                out.append(scope.get(m.group(0), ""))
                i += 1 + len(m.group(0))
            else:
                i += 1
    return "".join(out)


def hooked_sources():
    found = set()
    for patch in glob.glob(os.path.join(HERE, "..", "patches", "*.patch")):
        with io.open(patch, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("+++ b/"):
                    name = line[6:].split("\t")[0].strip()
                    if name.endswith(".cc"):
                        found.add(name)
    return sorted(found)


def cxx_rule():
    with io.open(os.path.join(OUT, "toolchain.ninja"), encoding="utf-8") as f:
        lines = f.read().split("\n")
    for k, line in enumerate(lines):
        if line == "rule cxx":
            return lines[k + 1].split("=", 1)[1].strip()
    sys.exit("no cxx rule in " + OUT + r"\toolchain.ninja (run gn gen first)")


def find_edge(src):
    """The .ninja file that compiles src: its target sits in the source's directory or in
    one above it."""
    needle = ": cxx ../../" + src + " "
    d = os.path.dirname(src)
    while d:
        for path in sorted(glob.glob(os.path.join(OUT, "obj", d.replace("/", os.sep), "*.ninja"))):
            with io.open(path, encoding="utf-8") as f:
                text = f.read()
            if needle in text:
                return path, text, needle
        d = os.path.dirname(d)
    return None, None, needle


def command(rule, src, text, needle):
    scope, lines, edge = {}, text.split("\n"), None
    for k, line in enumerate(lines):
        m = re.match(r"^([A-Za-z0-9_]+) = (.*)$", line)
        if m:
            scope[m.group(1)] = expand(m.group(2), scope)
        if needle in line:
            edge = k
            break
    scope["in"] = "../../" + src
    for line in lines[edge + 1:]:
        m = re.match(r"^  ([A-Za-z0-9_]+) = (.*)$", line)
        if not m:
            break
        scope[m.group(1)] = expand(m.group(2), scope)
    cmd = expand(rule, scope).replace(" /showIncludes:user", "") + " /Zs"
    cmd += os.environ.get("MAST_CHECK_EXTRA", "")
    exe, rest = cmd.split(" ", 1)
    return '"' + os.path.normpath(os.path.join(OUT, exe)) + '" ' + rest


def main():
    os.makedirs(LOG, exist_ok=True)
    sources = [a.replace("\\", "/") for a in sys.argv[1:]] or hooked_sources()
    rule = cxx_rule()
    say("checking %d file(s) in %s" % (len(sources), OUT))
    bad = waiting = skipped = 0
    for src in sources:
        name = os.path.splitext(os.path.basename(src))[0]
        path, text, needle = find_edge(src)
        if not path:
            # Not built for this platform (chrome_paths_linux.cc on Windows, say).
            skipped += 1
            say("%-44s not in this build" % name)
            continue
        cmd = command(rule, src, text, needle)
        started = time.time()
        try:
            r = subprocess.run(cmd, cwd=OUT, capture_output=True, text=True, encoding="utf-8",
                               errors="replace", timeout=2400)
            out, code = (r.stdout or "") + (r.stderr or ""), r.returncode
        except subprocess.TimeoutExpired:
            out, code = "timed out", -1
        with io.open(os.path.join(LOG, name + ".txt"), "w", encoding="utf-8") as f:
            f.write(src + "\n" + os.path.relpath(path, OUT) + "\n\n" + out)
        errors = [l for l in out.split("\n") if re.search(r"\berror:", l)]
        if code == 0:
            verdict = "ok"
        elif errors and all(NOT_READY.search(l) for l in errors):
            verdict = "not ready (%d generated file(s) missing)" % len(errors)
            waiting += 1
        else:
            verdict = "%d ERROR(S)" % max(len(errors), 1)
            bad += 1
        say("%-44s %-28s %4d s" % (name, verdict, time.time() - started))
    say("done: %d with errors, %d not ready, %d not in this build, %d ok"
        % (bad, waiting, skipped, len(sources) - bad - waiting - skipped))
    return bad


if __name__ == "__main__":
    sys.exit(main())
