"""The browser's icons, from one drawing. Every logo file the build uses is written by this
script: change the mark or the colours here and run it again, never edit a PNG by hand.

    uv run --no-project --with pillow python browser/tools/brand.py      (or any Python with Pillow)

The mark: a ship seen from the side as three floors. A short slab on top (the bridge), a
wider one under it (the deck), and the hull. Drawn on a 64 grid:

    bridge   x 22..42   y 13..22   corner 2
    deck     x 15..49   y 25..34   corner 2
    hull     x  9..55   y 37..50   sides lean in by 4, bottom corners rounded

  Icon     The mark on a cobalt tile (corner 14 of 64): white deck and hull, a lighter
           bridge. Used at every size the browser and Windows ask for, down to 16 px.
  Glyph    The bare mark in one colour: tabs, toolbar, the browser's own pages.
  Lockup   Glyph and the name in capitals, in Inter Medium, widely spaced.

At small sizes every floor is put on whole pixels (its height, the gaps between floors and
its two ends), so 16 px is as crisp as 256.

What it writes: the files under src/overrides/ that replace Chromium's own logo files at
build time (win/build.ps1 copies them over the tree), the page icon inside
src/mast/browser/mast_pages.cc, and brand/deck/ for use outside the browser. The name comes
from src/mast/common/mast_product.h.

tools/brand.mjs is the tool of the browser this one is built on (Mast, two sails); it writes
the same files and is kept for reference.
"""
import base64
import io
import os
import re
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
BROWSER = os.path.dirname(HERE)
ROOT = os.path.dirname(BROWSER)
OVERRIDES = os.path.join(BROWSER, "src", "overrides")
sys.path.insert(0, os.path.join(BROWSER, "remote"))
import product  # noqa: E402

# ----------------------------------------------------------------------------- the system
TILE = (0x24, 0x47, 0xC8)      # cobalt
BRIDGE = (0xB9, 0xCC, 0xFF)    # the top floor on the tile
PAPER = (0xFF, 0xFF, 0xFF)
INK = (0x10, 0x14, 0x24)
TAB_TEXT = (0xED, 0xED, 0xED)  # the tabs' text colour: the glyph on a new tab
GRID = 64
TILE_CORNER = 14
SS = 8                         # every shape is drawn 8 times larger, then averaged down

# The mark on its grid, measured from its own centre line (x = 32).
SLAB_H, GAP, HULL_H = 9, 3, 13
HALF = {"bridge": 10, "deck": 17, "hull": 23}
SLAB_CORNER = 2
HULL_LEAN, HULL_CORNER_X, HULL_CORNER_Y = 4, 7.8, 2.5
MARK_W, MARK_H = 46, 2 * SLAB_H + 2 * GAP + HULL_H   # 46 x 37


def whole(v, least=1):
    return max(least, int(v + 0.5))


def floors(scale, cx, cy):
    """The three floors in pixels for a mark `scale` px per grid unit, centred on (cx, cy).
    Heights, gaps and half-widths are whole pixels."""
    slab, gap, hull = whole(SLAB_H * scale), whole(GAP * scale), whole(HULL_H * scale, 2)
    top = int(round(cy - (2 * slab + 2 * gap + hull) / 2))
    half = {k: whole(v * scale) for k, v in HALF.items()}
    return {
        "bridge": (cx - half["bridge"], top, cx + half["bridge"], top + slab),
        "deck": (cx - half["deck"], top + slab + gap, cx + half["deck"], top + 2 * slab + gap),
        "hull": (cx - half["hull"], top + 2 * (slab + gap), cx + half["hull"], top + 2 * (slab + gap) + hull),
        "corner": max(0.5, SLAB_CORNER * scale),
        "k": half["hull"] / HALF["hull"],     # the hull's own scale, after snapping
    }


def hull_points(box, k, steps=12):
    x0, y0, x1, y1 = box
    lean, cx_, cy_ = HULL_LEAN * k, HULL_CORNER_X * k, min(HULL_CORNER_Y * k, (y1 - y0) * 0.45)
    pts = [(x0, y0), (x1, y0)]
    # right side down to where the corner starts, then a quadratic round the corner
    a, c, b = (x1 - lean, y1 - cy_), (x1 - lean - (cx_ - lean) * 0.36, y1), (x1 - cx_, y1)
    for i in range(steps + 1):
        t = i / steps
        pts.append(((1 - t) ** 2 * a[0] + 2 * (1 - t) * t * c[0] + t * t * b[0],
                    (1 - t) ** 2 * a[1] + 2 * (1 - t) * t * c[1] + t * t * b[1]))
    a, c, b = (x0 + cx_, y1), (x0 + lean + (cx_ - lean) * 0.36, y1), (x0 + lean, y1 - cy_)
    for i in range(steps + 1):
        t = i / steps
        pts.append(((1 - t) ** 2 * a[0] + 2 * (1 - t) * t * c[0] + t * t * b[0],
                    (1 - t) ** 2 * a[1] + 2 * (1 - t) * t * c[1] + t * t * b[1]))
    return pts


def mask(w, h, draw_fn):
    """An 8-bit coverage mask w x h, drawn large by draw_fn(draw, SS) and averaged down."""
    big = Image.new("L", (w * SS, h * SS), 0)
    draw_fn(ImageDraw.Draw(big), SS)
    return big.reduce(SS)


def mark_masks(w, h, scale, cx, cy):
    f = floors(scale, cx, cy)

    def slab(name):
        def fn(d, s):
            x0, y0, x1, y1 = f[name]
            d.rounded_rectangle((x0 * s, y0 * s, x1 * s - 1, y1 * s - 1), radius=f["corner"] * s, fill=255)
        return fn

    def rest(d, s):
        slab("deck")(d, s)
        d.polygon([(x * s, y * s) for x, y in hull_points(f["hull"], f["k"])], fill=255)

    return mask(w, h, slab("bridge")), mask(w, h, rest)


def layer(size, colour, coverage):
    img = Image.new("RGBA", size, colour + (0,))
    img.putalpha(coverage)
    return img


def icon(size):
    """The tile icon, size x size."""
    tile = mask(size, size, lambda d, s: d.rounded_rectangle(
        (0, 0, size * s - 1, size * s - 1), radius=size * s * TILE_CORNER / GRID, fill=255))
    bridge, rest = mark_masks(size, size, size / GRID, size // 2, size / 2)
    out = layer((size, size), TILE, tile)
    out = Image.alpha_composite(out, layer((size, size), BRIDGE, bridge))
    return Image.alpha_composite(out, layer((size, size), PAPER, rest))


def glyph(size, colour, fill=0.9):
    """The bare mark in one colour, as wide as `fill` of a size x size box."""
    scale = size * fill / MARK_W
    bridge, rest = mark_masks(size, size, scale, size // 2, size / 2)
    both = Image.composite(Image.new("L", (size, size), 255), rest, bridge)
    return layer((size, size), colour, both)


def lockup(w, h, colour, pad):
    """Glyph and name, left-aligned and centred vertically in w x h."""
    inner = h - 2 * pad
    scale = inner * 0.86 / MARK_H
    gw = int(round(MARK_W * scale)) + 2
    bridge, rest = mark_masks(w, h, scale, gw // 2 + (gw % 2), h / 2)
    cover = Image.composite(Image.new("L", (w, h), 255), rest, bridge)

    cap = inner * 0.50                       # the capitals' height
    px = cap / 0.727 * SS                    # Inter's capitals are 0.727 em tall
    font = ImageFont.truetype(os.path.join(BROWSER, "fonts", "InterVariable.ttf"), int(round(px)))
    font.set_variation_by_axes([14, 500])    # optical size, weight: Medium
    big = Image.new("L", (w * SS, h * SS), 0)
    d = ImageDraw.Draw(big)
    x = (gw + inner * 0.34) * SS
    base = (h / 2 + cap / 2) * SS
    for ch in product.NAME.upper():
        d.text((x, base), ch, font=font, fill=255, anchor="ls")
        x += font.getlength(ch) + 0.18 * px
    cover = Image.composite(Image.new("L", (w, h), 255), cover, big.reduce(SS))
    return layer((w, h), colour, cover)


# ----------------------------------------------------------------------------- writing
written = []


def save(img, *path):
    full = os.path.join(*path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    img.save(full, "PNG", optimize=True)
    written.append(full)
    return full


def write(text, *path):
    full = os.path.join(*path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with io.open(full, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    written.append(full)


def ico(images, *path):
    """Windows keeps an app's icon as one .ico holding every size: 32-bit bitmaps up to 128 px
    and the 256 as a PNG, the way Chromium's own icons are packed."""
    entries = []
    for img in images:
        w, h = img.size
        if w >= 256:
            buf = io.BytesIO()
            img.save(buf, "PNG", optimize=True)
            entries.append((w, buf.getvalue()))
            continue
        header = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0, 0, 0, 0, 0, 0)
        rows = []
        px = img.load()
        for y in range(h - 1, -1, -1):                      # bottom row first, BGRA
            rows.append(b"".join(bytes((px[x, y][2], px[x, y][1], px[x, y][0], px[x, y][3])) for x in range(w)))
        maskbytes = bytes(((w + 31) // 32) * 4 * h)         # empty: the alpha says what shows
        entries.append((w, header + b"".join(rows) + maskbytes))
    out = struct.pack("<HHH", 0, 1, len(entries))
    offset = 6 + 16 * len(entries)
    for w, data in entries:
        out += struct.pack("<BBBBHHII", 0 if w >= 256 else w, 0 if w >= 256 else w, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    full = os.path.join(*path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "wb") as f:
        f.write(out + b"".join(data for _, data in entries))
    written.append(full)


def xpm(img, name, *path):
    """XPM has no partial transparency: a pixel is one of the image's colours or nothing."""
    flat = Image.new("RGBA", img.size, TILE + (255,))
    flat = Image.alpha_composite(flat, img).convert("RGB").quantize(colors=15, dither=Image.Dither.NONE)
    pal = flat.getpalette()[:45]
    chars = ".+@#$%&*=-;>,)!"
    w, h = img.size
    alpha = img.getchannel("A").load()
    idx = flat.load()
    rows = ['"' + "".join(" " if alpha[x, y] < 128 else chars[idx[x, y]] for x in range(w)) + '"' for y in range(h)]
    colours = ['"  c None"'] + ['"%s c #%02X%02X%02X"' % (chars[i], pal[3 * i], pal[3 * i + 1], pal[3 * i + 2]) for i in range(15)]
    write("/* XPM */\nstatic char *%s[] = {\n/* columns rows colors chars-per-pixel */\n\"%d %d 16 1 \",\n%s,\n/* pixels */\n%s\n};\n"
          % (name, w, h, ",\n".join(colours), ",\n".join(rows)), *path)


def rect_path(x, y, w, h, r):
    n = lambda v: ("%.2f" % v).rstrip("0").rstrip(".")
    return ("M%s %sH%sA%s %s 0 0 1 %s %sV%sA%s %s 0 0 1 %s %sH%sA%s %s 0 0 1 %s %sV%sA%s %s 0 0 1 %s %sZ" % (
        n(x + r), n(y), n(x + w - r), n(r)[1:] if n(r).startswith("0.") else n(r), n(r)[1:] if n(r).startswith("0.") else n(r),
        n(x + w), n(y + r), n(y + h - r), n(r)[1:] if n(r).startswith("0.") else n(r), n(r)[1:] if n(r).startswith("0.") else n(r),
        n(x + w - r), n(y + h), n(x + r), n(r)[1:] if n(r).startswith("0.") else n(r), n(r)[1:] if n(r).startswith("0.") else n(r),
        n(x), n(y + h - r), n(y + r), n(r)[1:] if n(r).startswith("0.") else n(r), n(r)[1:] if n(r).startswith("0.") else n(r),
        n(x + r), n(y))).replace("A.9 .9", "A.9 .9")


# The glyph on a 24 grid, for the browser's own UI (Chromium's .icon format and SVG).
G24 = {"bridge": (7.5, 4, 9, 4), "deck": (4.5, 9.5, 15, 4), "corner": 0.9,
       "hull": "M2 15H22L20.25 19.4Q19.8 20.5 18.6 20.5H5.4Q4.2 20.5 3.75 19.4Z"}
PATH24 = rect_path(*G24["bridge"], G24["corner"]) + rect_path(*G24["deck"], G24["corner"]) + G24["hull"]
ICON24 = (
    "// Copyright 2026 The Mast Authors\n"
    "// The browser's mark: bridge, deck and hull (monochrome; takes the current icon colour).\n"
    "// Written by browser/tools/brand.py.\n\n"
    "CANVAS_DIMENSIONS, 24,\n"
    "ROUND_RECT, 7.5, 4, 9, 4, 0.9,\n"
    "ROUND_RECT, 4.5, 9.5, 15, 4, 0.9,\n"
    "MOVE_TO, 2, 15,\n"
    "H_LINE_TO, 22,\n"
    "LINE_TO, 20.25, 19.4,\n"
    "QUADRATIC_TO, 19.8, 20.5, 18.6, 20.5,\n"
    "H_LINE_TO, 5.4,\n"
    "QUADRATIC_TO, 4.2, 20.5, 3.75, 19.4,\n"
    "CLOSE\n")

theme = os.path.join(OVERRIDES, "chrome", "app", "theme")
resources = os.path.join(OVERRIDES, "components", "resources")

# The app icon, at every size Chromium and the installer ask for.
for s in (16, 24, 48, 64, 128, 256):
    save(icon(s), theme, "chromium", "product_logo_%d.png" % s)
for s in (24, 48, 64, 128, 256):
    save(icon(s), theme, "chromium", "linux", "product_logo_%d.png" % s)
xpm(icon(32), "product_logo_32", theme, "chromium", "linux", "product_logo_32.xpm")
for folder, k in (("default_100_percent", 1), ("default_200_percent", 2)):
    for s in (16, 32):
        save(icon(s * k), theme, folder, "chromium", "product_logo_%d.png" % s)
        if k == 1:
            save(icon(s), theme, folder, "chromium", "linux", "product_logo_%d.png" % s)
    save(icon(16 * k), resources, folder, "chromium", "favicon_product.png")
    # Glyph and name: dark for light surfaces, white for dark ones.
    save(lockup(97 * k, 22 * k, INK, k), theme, folder, "chromium", "product_logo_name_22.png")
    save(lockup(97 * k, 22 * k, PAPER, k), theme, folder, "chromium", "product_logo_name_white_22.png")
    save(lockup(171 * k, 32 * k, INK, 2 * k), resources, folder, "chromium", "product_logo.png")
    save(lockup(171 * k, 32 * k, PAPER, 2 * k), resources, folder, "chromium", "product_logo_white.png")
    # A new tab and the browser's own pages: the glyph in the tabs' text colour; the one-row
    # window recolours it to each tab's own title colour.
    save(glyph(16 * k, TAB_TEXT), theme, folder, "common", "favicon_ntp.png")
save(glyph(22, (0, 0, 0)), theme, "chromium", "product_logo_22_mono.png")

# Windows: the icon of chrome.exe, its shortcuts and the installer, and the Start tiles.
ico([icon(s) for s in (16, 24, 32, 48, 64, 128, 256)], theme, "chromium", "win", "chromium.ico")
for name, canvas, size in (("Logo.png", 600, 256), ("SmallLogo.png", 176, 128)):
    tile = Image.new("RGBA", (canvas, canvas), (0, 0, 0, 0))
    tile.alpha_composite(icon(size), ((canvas - size) // 2, (canvas - size) // 2))
    save(tile, theme, "chromium", "win", "tiles", name)

# The browser's own pages (blocked, the blocklist, welcome, the library pages) use the same
# icon as a new tab, inlined as kIcon in mast_pages.cc, so a tab never switches between two.
pages = os.path.join(BROWSER, "src", "mast", "browser", "mast_pages.cc")
with io.open(pages, encoding="utf-8", newline="") as f:
    text = f.read()
with open(os.path.join(theme, "default_200_percent", "common", "favicon_ntp.png"), "rb") as f:
    ntp = base64.b64encode(f.read()).decode()
pattern = re.compile(r'(constexpr char kIcon\[\] =\s*R"\(<link rel="icon" href="data:image/png;base64,)[A-Za-z0-9+/=]+')
if not pattern.search(text):
    raise SystemExit("kIcon not found in mast_pages.cc")
with io.open(pages, "w", encoding="utf-8", newline="") as f:
    f.write(pattern.sub(lambda m: m.group(1) + ntp, text))

# The glyph inside the browser's own UI.
for f in ("chrome/app/vector_icons/browser_logo_old.icon",
          "chrome/app/vector_icons/chrome_product.icon",
          "components/omnibox/browser/vector_icons/chrome_product.icon",
          "components/omnibox/browser/vector_icons/product_chrome_refresh_old.icon",
          "components/omnibox/browser/vector_icons/product_old.icon",
          "components/vector_icons/chromium/product.icon",
          "components/vector_icons/chromium/product_refresh.icon"):
    write(ICON24, OVERRIDES, *f.split("/"))
write('<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="%s" fill="#fff"/></svg>\n' % PATH24,
      OVERRIDES, "ui", "webui", "resources", "images", "chrome_logo_dark.svg")

# The same path is in the patch generator, for the glyph Settings and About show.
with io.open(os.path.join(BROWSER, "remote", "make-patches.py"), encoding="utf-8") as f:
    generator = re.sub(r'"\s*\n\s*"', "", f.read())
if PATH24 not in generator:
    raise SystemExit("remote/make-patches.py: SAILS no longer matches the mark.\nIt should be:\n" + PATH24)

# brand/deck/: the logo for use outside the browser.
brand = os.path.join(ROOT, "brand", product.NAME.lower())
hex_ = lambda c: "#%02x%02x%02x" % c
SVG64 = ('<rect x="22" y="13" width="20" height="9" rx="2" fill="%s"/><rect x="15" y="25" width="34" height="9" rx="2" fill="%s"/>'
         '<path d="M9 37H55L51 47.5Q50 50 47.2 50H16.8Q14 50 13 47.5Z" fill="%s"/>')
write('<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 64 64"><rect width="64" height="64" rx="14" fill="%s"/>%s</svg>\n'
      % (hex_(TILE), SVG64 % (hex_(BRIDGE), "#fff", "#fff")), brand, "icon.svg")
write('<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 64 64">%s</svg>\n' % (SVG64 % ("#fff", "#fff", "#fff")), brand, "mark-white.svg")
write('<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 64 64">%s</svg>\n' % (SVG64 % ((hex_(INK),) * 3)), brand, "mark.svg")
for s in (64, 128, 256, 512, 1024):
    save(icon(s), brand, "png", "icon-%d.png" % s)
save(lockup(680, 160, INK, 8), brand, "png", "lockup.png")
save(lockup(680, 160, PAPER, 8), brand, "png", "lockup-white.png")
write("# %s's logo\n\nWritten by `browser/tools/brand.py`; change the mark there, never here.\n\n"
      "- `icon.svg`, `png/icon-*.png`: the app icon (the mark on a cobalt tile, %s).\n"
      "- `mark.svg`, `mark-white.svg`: the bare mark, for dark ink on light and white on dark.\n"
      "- `png/lockup*.png`: mark and name together.\n" % (product.NAME, hex_(TILE)), brand, "README.md")

print("mark   %s" % PATH24)
print("%d files written" % len(written))
