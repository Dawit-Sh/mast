"""Run one of remote/*.py on Windows the way the builder runs it.

    python -X utf8 win/py.py remote/make-patches.py [args...]

Windows Python reads text in the system's code page, writes "\\n" as "\\r\\n" and joins
paths with "\\". The builder's scripts assume Linux on all three, and a patch written with
"\\r\\n" no longer applies. Here text files are UTF-8, keep their "\\n", and relative paths
come back with "/", so the scripts run unchanged.
"""
import builtins
import os
import runpy
import sys

_open = builtins.open
_relpath = os.path.relpath


def open_as_on_linux(file, mode="r", buffering=-1, encoding=None, errors=None, newline=None,
                     *rest, **more):
    if "b" not in mode:
        encoding = encoding or "utf-8"
        if newline is None and any(c in mode for c in "wax+"):
            newline = "\n"
    return _open(file, mode, buffering, encoding, errors, newline, *rest, **more)


builtins.open = open_as_on_linux
os.path.relpath = lambda *args, **kwargs: _relpath(*args, **kwargs).replace("\\", "/")
sys.argv = sys.argv[1:]
runpy.run_path(sys.argv[0], run_name="__main__")
