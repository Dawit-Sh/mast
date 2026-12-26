"""The browser's name, read from the one file that holds it
(src/mast/common/mast_product.h), for the build scripts: make-patches.py (the
Windows identity, the address scheme) and substitute-names.py (Chromium's own
strings).

  product.py            prints the values
"""
import os
import re

HEADER = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                      "..", "src", "mast", "common", "mast_product.h")


def _read():
    with open(HEADER, encoding="utf-8") as f:
        text = f.read()
    found = dict(re.findall(r'^#define (MAST_[A-Z_]+) "([^"]*)"$', text, re.M))
    for key in ("MAST_PRODUCT_NAME", "MAST_PAGES_HOST", "MAST_PAGES_SCHEME",
                "MAST_LINUX_ID", "MAST_OLD_PAGES_HOST", "MAST_OLD_PAGES_SCHEME"):
        if not found.get(key):
            raise SystemExit(f"product.py: {key} is missing from {HEADER}")
    return found


_values = _read()
NAME = _values["MAST_PRODUCT_NAME"]            # Deck
HOST = _values["MAST_PAGES_HOST"]              # chrome://deck/...
SCHEME = _values["MAST_PAGES_SCHEME"]          # deck://
LINUX_ID = _values["MAST_LINUX_ID"]            # deck-browser.desktop, ~/.config/deck-browser
OLD_HOST = _values["MAST_OLD_PAGES_HOST"]
OLD_SCHEME = _values["MAST_OLD_PAGES_SCHEME"]

if __name__ == "__main__":
    for key, value in sorted(_values.items()):
        print(f"{key} = {value}")
