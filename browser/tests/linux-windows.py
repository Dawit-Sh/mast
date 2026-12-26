#!/usr/bin/env python3
"""What capture-window.ps1 and press-button.ps1 do on Windows, for a Linux desktop under X11.

  linux-windows.py shot  --pid 1234 --prefix /path/name     a picture of each window on screen
  linux-windows.py press --pid 1234 --name "Untile" [--index 3] [--count] [--tries 8]

`press` finds a button of the browser's own bars, strips and bubbles by the words on it, the way
a screen reader does (AT-SPI): no mouse. Prints "pressed" or "not found"; with --count, how many
buttons carry the words.

Needs: wmctrl, imagemagick (import), python3-gi, gir1.2-atspi-2.0, at-spi2-core, a window manager
and a session bus (dbus-run-session). The browser must run with ACCESSIBILITY_ENABLED=1, which
mast-test-lib.mjs sees to.
"""
import argparse
import subprocess
import sys
import time


def shot(pid, prefix):
    listed = subprocess.run(["wmctrl", "-lpG"], capture_output=True, text=True).stdout
    n = 0
    for line in listed.splitlines():
        # id, desktop, pid, x, y, width, height, machine, title
        part = line.split(None, 8)
        if len(part) < 8 or int(part[2]) != pid or int(part[5]) < 200 or int(part[6]) < 120:
            continue
        # A window that is hidden or put away is not on screen.
        state = subprocess.run(["xwininfo", "-id", part[0]], capture_output=True, text=True).stdout
        if "Map State: IsViewable" not in state:
            continue
        n += 1
        out = f"{prefix}-{n}.png"
        subprocess.run(["import", "-window", part[0], out], check=False)
        print(out)


def buttons(pid, name):
    import gi
    gi.require_version("Atspi", "2.0")
    from gi.repository import Atspi

    found = []
    desktop = Atspi.get_desktop(0)
    queue = []
    for i in range(desktop.get_child_count()):
        try:
            app = desktop.get_child_at_index(i)
            if app and app.get_process_id() == pid:
                queue.append(app)
        except Exception:  # noqa: BLE001 - an app that closed meanwhile
            pass
    looked = 0
    while queue and looked < 8000:
        one = queue.pop(0)
        looked += 1
        try:
            role = one.get_role()
            if one.get_name() == name and one.get_n_actions() > 0 and \
                    one.get_state_set().contains(Atspi.StateType.SHOWING):
                found.append(one)
            # Not into the pages themselves: see press-button.ps1.
            if role in (Atspi.Role.DOCUMENT_WEB, Atspi.Role.DOCUMENT_FRAME):
                continue
            for i in range(one.get_child_count()):
                child = one.get_child_at_index(i)
                if child:
                    queue.append(child)
        except Exception:  # noqa: BLE001 - it went away while being looked at
            pass
    return found


def main():
    p = argparse.ArgumentParser()
    p.add_argument("what", choices=["shot", "press"])
    p.add_argument("--pid", type=int, required=True)
    p.add_argument("--prefix")
    p.add_argument("--name")
    p.add_argument("--index", type=int, default=0)
    p.add_argument("--count", action="store_true")
    p.add_argument("--tries", type=int, default=8)
    a = p.parse_args()
    if a.what == "shot":
        shot(a.pid, a.prefix)
        return 0
    for attempt in range(a.tries):
        found = buttons(a.pid, a.name)
        if a.count and (found or attempt == a.tries - 1):
            print(len(found))
            return 0
        if not a.count and a.index < len(found):
            found[a.index].do_action(0)
            print("pressed")
            return 0
        time.sleep(1.2)
    print("not found")
    return 1


if __name__ == "__main__":
    sys.exit(main())
