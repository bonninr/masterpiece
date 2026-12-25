# Stand-ins for GrandOrgue's built-in console images.
#
#   python tools/gen-grandorgue.py   -> resources/grandorgue/*.png
#                                       src/mp_core/GrandOrgueStockImages.h
#
# A GrandOrgue organ that does not ship its own artwork is drawn by
# GrandOrgue's automatic layout from stock images it names but does not ship:
# drawstops, pistons, nameplates, swell shoes and keys in a few styles. Those
# images are GrandOrgue's own, so they are not used here. These are drawn from
# nothing but geometry, under the names a definition asks for, at the pixel
# sizes the layout was written for -- the sizes are what make a stop land on
# its row, so they are the one thing kept.
#
# The importer writes them into the organ definition as images from a
# standard component package, which the console draws from these stand-ins
# when the package is not installed -- the same way it covers Hauptwerk's
# own standard components. The wood the layout tiles behind everything is
# Masterpiece's own, from tools/gen-wood.py, reached the same way.
import math
import os

from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'resources', 'grandorgue')
HEADER = os.path.join(ROOT, 'src', 'mp_core', 'GrandOrgueStockImages.h')
SS = 4  # supersampling
# The stand-ins are found by file name among everything embedded, so theirs
# carry a prefix no other set's file names use.
PREFIX = 'GOStock-'

sizes = {}


def canvas(w, h):
    img = Image.new('RGBA', (w * SS, h * SS), (0, 0, 0, 0))
    return img, ImageDraw.Draw(img)


def save(img, w, h, name):
    img = img.resize((w, h), Image.LANCZOS)
    img.save(os.path.join(OUT, PREFIX + name + '.png'))
    sizes[name] = (w, h)


def shade(c, f):
    return tuple(max(0, min(255, int(v * f))) for v in c[:3]) + (c[3] if len(c) > 3 else 255,)


# ---- drawstops: a white plastic cap in a turned ring, lit from behind when on
# The names on them are dark, so every cap is a light one.
WHITE_CAP = ((238, 234, 224), (255, 250, 232), (255, 205, 120), (255, 164, 50))
RED_CAP = ((236, 150, 136), (255, 214, 200), (255, 110, 84), (255, 110, 84))
GREEN_CAP = ((172, 208, 160), (232, 255, 218), (130, 220, 110), (130, 220, 110))
GOLD_CAP = ((230, 196, 96), (255, 240, 176), (255, 180, 40), (255, 180, 40))
KNOB_STYLES = [
    # side, ring, (cap in plain light, lit in the middle, lit at the edge, its light on the wood)
    ((70, 40, 22), (120, 82, 50), WHITE_CAP),     # 1 white on walnut
    ((24, 22, 20), (60, 56, 50), WHITE_CAP),      # 2 white on ebony
    ((70, 40, 22), (120, 82, 50), RED_CAP),       # 3 red
    ((70, 40, 22), (120, 82, 50), GREEN_CAP),     # 4 green (read-only)
    ((150, 118, 60), (196, 164, 96), WHITE_CAP),  # 5 white on brass
    ((58, 50, 42), (158, 146, 128), WHITE_CAP),   # 6 white on pewter
    ((70, 40, 22), (120, 82, 50), GOLD_CAP),      # 7 gold
]


def drawstop(n, on):
    # Seen from a little above and to the left. Off, the knob is in and only
    # the room lights its cap. On, it is out, a lamp behind the cap shines
    # through the plastic, and the light falls on the ring's inner lip and on
    # the wood around it.
    import numpy as np
    w = h = 65
    s = SS
    W = w * s
    side, ring, cap_colours = KNOB_STYLES[n - 1]
    side, ring = np.array(side, np.float32), np.array(ring, np.float32)
    plastic, core, edge, spill = (np.array(c, np.float32) for c in cap_colours)
    yy, xx = np.mgrid[0:W, 0:W].astype(np.float32)
    xx, yy = (xx + 0.5) / s, (yy + 0.5) / s
    out = np.zeros((W, W, 4), np.float32)

    def over(mask, rgb):
        a = np.clip(mask, 0, 1)[..., None]
        below = out[..., 3:].copy()
        both = a + below * (1 - a)
        out[..., :3] = np.where(both > 1e-6, (rgb * a + out[..., :3] * below * (1 - a)) / np.maximum(both, 1e-6), 0)
        out[..., 3:] = both

    def dist(cx, cy):
        return np.hypot(xx - cx, yy - cy)

    def disc(cx, cy, r):
        return np.clip((r - dist(cx, cy)) / 0.3 + 0.5, 0, 1)

    # The room's light comes from the top left.
    lx, ly = -0.62 / math.hypot(0.62, 0.78), -0.78 / math.hypot(0.62, 0.78)
    fx = fy = 32.5                              # the middle of the face, where the name goes
    reach = 5.0 if on else 2.0                  # how far the knob stands out
    bx, by = fx - reach * 0.45, fy - reach * 0.8
    r_ring, r_cap = 25.4, 21.9
    r_base = r_ring * (0.93 if on else 0.98)

    # The shadow on the wood, faded out before the picture's edge.
    soft = 5 if on else 3
    shadow = np.clip((r_base + 3 + soft / 2 - dist(bx + 1.2 + reach * 0.6, by + 1.8 + reach * 0.95)) / soft, 0, 1)
    over(shadow ** 1.5 * (0.22 if on else 0.36) * np.clip((64.6 - np.maximum(xx, yy)) / 4, 0, 1), np.zeros(3))
    d = dist(fx, fy)
    if on:
        fall = np.exp(-np.clip(d - r_ring, 0, None) ** 2 / 30)
        over(fall * 0.88 * np.clip((32.4 - d) / 3.5, 0, 1), spill)

    # The knob's side, from the wood to the ring.
    for i in range(41):
        t = i / 40
        cx, cy = bx + (fx - bx) * t, by + (fy - by) * t
        towards = ((xx - cx) * lx + (yy - cy) * ly) / np.maximum(dist(cx, cy), 1e-3)
        over(disc(cx, cy, r_base + (r_ring - r_base) * t),
             np.clip(side * (0.62 + 0.3 * t) * (1 + 0.45 * towards)[..., None], 0, 255))

    # The ring, rounded: its outer half faces the room, its inner half the cap.
    along = (xx - fx) * lx + (yy - fy) * ly
    towards = along / np.maximum(d, 1e-3)
    u = np.clip((d - r_cap) / (r_ring - r_cap), 0, 1)
    facing = (u - 0.5) * 2                      # -1 towards the cap, +1 outwards
    colour = ring * (0.80 + 0.42 * towards * facing + 0.10 * (1 - facing * facing))[..., None]
    if on:
        lip = (1 - u) ** 1.5 * np.clip(0.35 - 0.75 * facing, 0, 1)
        colour = colour + (ring * 0.55 + 70) / 255 * edge * (1.25 * lip)[..., None]
    over(disc(fx, fy, r_ring), np.clip(colour, 0, 255))
    over(disc(fx, fy, r_cap + 0.9), edge * 0.92 if on else side * 0.3)  # the gap round the cap

    # The cap, with a narrow bevel and the room's faint reflection.
    q = np.clip(d / r_cap, 0, 1)
    bevel = np.clip((q - 0.84) / 0.16, 0, 1)
    gloss = np.exp(-(((xx - fx + 6) / 9) ** 2 + ((yy - fy + 10) / 4.2) ** 2))[..., None]
    if on:
        k = (q ** 2.6)[..., None]
        colour = (core * (1 - k) + edge * k) * (1 + 0.05 * towards * bevel - 0.10 * bevel)[..., None] + gloss * 8
    else:
        colour = plastic * 0.74 * (1 + 0.07 * along / r_cap + 0.30 * towards * bevel)[..., None] + gloss * 22
    over(disc(fx, fy, r_cap), np.clip(colour, 0, 255))

    # Averaged with the colour weighted by its opacity: no dark fringe.
    out[..., :3] *= out[..., 3:]
    small = out.reshape(h, s, w, s, 4).mean((1, 3))
    alpha = small[..., 3:]
    small[..., :3] = np.where(alpha > 1e-6, small[..., :3] / np.maximum(alpha, 1e-6), 0)
    small[..., 3] *= 255
    img = Image.fromarray(np.clip(small + 0.5, 0, 255).astype(np.uint8), 'RGBA')
    save(img, w, h, 'drawstop%02d_%s' % (n, 'on' if on else 'off'))


# ---- pistons: a small round button; pressed, it lights ----------------------
PISTON_STYLES = [
    ((236, 226, 200), (140, 120, 90)),   # 1 ivory
    ((200, 60, 50), (110, 30, 25)),      # 2 red
    ((120, 120, 120), (60, 60, 60)),     # 3 grey (read-only)
    ((60, 110, 60), (30, 60, 30)),       # 4 green
    ((24, 22, 20), (90, 84, 76)),        # 5 black
]


def piston(n, on):
    w = h = 32
    img, d = canvas(w, h)
    face, rim = PISTON_STYLES[n - 1]
    s = SS
    cx, cy, r = 16 * s, 16 * s, 13 * s
    d.ellipse((cx - r + s, cy - r + 2 * s, cx + r + s, cy + r + 2 * s), fill=(0, 0, 0, 100))
    d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=rim + (255,))
    rr = r * (0.70 if on else 0.78)
    f = shade(face + (255,), 1.25 if on else 1.0)
    d.ellipse((cx - rr, cy - rr, cx + rr, cy + rr), fill=f)
    if on:
        glow = Image.new('RGBA', img.size, (0, 0, 0, 0))
        ImageDraw.Draw(glow).ellipse((cx - r, cy - r, cx + r, cy + r), fill=(255, 240, 180, 90))
        img = Image.alpha_composite(img, glow.filter(ImageFilter.GaussianBlur(2 * s)))
    save(img, w, h, 'piston%02d_%s' % (n, 'on' if on else 'off'))


# ---- nameplates -------------------------------------------------------------
LABEL_SIZES = [(80, 25), (80, 50), (80, 25), (160, 25), (200, 50), (80, 50), (80, 25),
               (160, 25), (80, 50), (80, 25), (160, 25), (200, 50), (400, 50), (400, 50),
               (400, 50)]
LABEL_STYLES = [
    ((236, 226, 200), (150, 118, 60)),  # ivory in brass
    ((196, 164, 96), (122, 96, 48)),    # brass
    ((30, 28, 26), (150, 118, 60)),     # black in brass
]


def label(n):
    w, h = LABEL_SIZES[n - 1]
    img, d = canvas(w, h)
    face, frame = LABEL_STYLES[(n - 1) % 3]
    s = SS
    rad = min(w, h) * s * 0.18
    d.rounded_rectangle((0, 0, w * s - 1, h * s - 1), radius=rad, fill=frame + (255,))
    b = 2.5 * s
    d.rounded_rectangle((b, b, w * s - 1 - b, h * s - 1 - b), radius=rad * 0.7, fill=face + (255,))
    save(img, w, h, 'label%02d' % n)


# ---- swell shoes: frame 0 closed (full length), the last open (flat) -------
SHOE_STYLES = {'A': ((58, 36, 22), (30, 20, 14)), 'B': ((24, 22, 20), (60, 56, 50)),
               'C': ((150, 118, 60), (90, 70, 36)), 'D': ((110, 70, 40), (50, 32, 20))}


def shoe(style, frame, frames):
    w, h = 46, 61
    img, d = canvas(w, h)
    top, edge = SHOE_STYLES[style]
    s = SS
    t = frame / max(1, frames - 1)          # 0 closed (toe raised) .. 1 open (toe down)
    # The shoe seen from the player: closed, its toe raised, it stands at its
    # full length; opening, it tips forward and foreshortens to almost flat.
    span = (0.92 - 0.62 * t) * h * s
    cy = h * s * 0.5
    y0, y1 = cy - span / 2, cy + span / 2
    x0, x1 = 5 * s, (w - 5) * s
    d.rounded_rectangle((x0 + 2 * s, y0 + 3 * s, x1 + 2 * s, y1 + 3 * s), radius=5 * s, fill=(0, 0, 0, 90))
    d.rounded_rectangle((x0, y0, x1, y1), radius=5 * s, fill=edge + (255,))
    f = 0.75 + 0.35 * t
    d.rounded_rectangle((x0 + 2 * s, y0 + 2 * s, x1 - 2 * s, y1 - 2 * s), radius=4 * s,
                        fill=shade(top + (255,), f))
    for i in range(1, 6):                   # the ribs of the tread
        yy = y0 + (y1 - y0) * i / 6
        d.line((x0 + 5 * s, yy, x1 - 5 * s, yy), fill=shade(top + (255,), f * 0.7), width=s)
    save(img, w, h, 'enclosure%s%02d' % (style, frame))


# ---- keys -------------------------------------------------------------------
WHITE, BLACK, WOOD = (236, 232, 218), (30, 28, 26), (176, 128, 78)


def key(w, h, colour, down, notch_left=False, notch_right=False, sharp=False):
    img, d = canvas(w, h)
    s = SS
    c = shade(colour + (255,), 0.82 if down else 1.0)
    edge = shade(colour + (255,), 0.55)
    if sharp:
        d.rectangle((0, 0, w * s - 1, h * s - 1), fill=edge)
        d.rectangle((s, 0, w * s - 1 - s, h * s - (3 if down else 4) * s), fill=c)
    else:
        d.rectangle((0, 0, w * s - 1, h * s - 1), fill=edge)
        d.rectangle((s, 0, w * s - 1 - s, h * s - (1 if down else 2) * s), fill=c)
        # where a sharp sits over the natural, nothing is drawn: the sharp
        # itself is drawn on top, and the gap keeps the join clean
        if notch_left:
            d.rectangle((0, 0, 3 * s, 19 * s), fill=(0, 0, 0, 0))
        if notch_right:
            d.rectangle(((w - 3) * s, 0, w * s, 19 * s), fill=(0, 0, 0, 0))
    return img


def keys():
    # (prefix, natural colour, sharp colour) -- GrandOrgue's manual schemes
    schemes = [('', WHITE, BLACK), ('Inverted', BLACK, WHITE), ('Wood', WOOD, BLACK),
               ('InvertedWood', BLACK, WOOD)]
    for prefix, nat, shp in schemes:
        for num in ('01', '02'):
            for down in (False, True):
                state = 'On' if down else 'Off'
                base = 'Manual%s%s%s_' % (prefix, num, state)
                for shape, nl, nr in (('C', False, True), ('D', True, True), ('E', True, False),
                                      ('Natural', False, False)):
                    save(key(12, 32, nat, down, nl, nr), 12, 32, base + shape)
                save(key(6, 19, shp, down, sharp=True), 6, 19, base + 'Sharp')
    for prefix, nat, shp in (('', WOOD, BLACK), ('Inverted', BLACK, WOOD)):
        for num, sharp_h in (('01', 18), ('02', 40)):
            for down in (False, True):
                state = 'On' if down else 'Off'
                base = 'Pedal%s%s%s_' % (prefix, num, state)
                save(key(7, 40, nat, down), 7, 40, base + 'Natural')
                save(key(7, sharp_h, shp, down, sharp=True), 7, sharp_h, base + 'Sharp')


def header():
    lines = [
        '// Generated by tools/gen-grandorgue.py -- do not edit.',
        '//',
        "// The pixel sizes of Masterpiece's stand-ins for GrandOrgue's stock console",
        '// images, by the names a definition uses. The importer lays a console out',
        '// with them; the pictures themselves are embedded in the application as',
        '// resources/grandorgue/<prefix><name>.png.',
        '#define MP_GRANDORGUE_STOCK_PREFIX "GOStock-"',
        '#pragma once',
        '',
        'namespace mp {',
        '',
        'struct GrandOrgueStockImage {',
        '  const char* name;',
        '  int width;',
        '  int height;',
        '};',
        '',
        'inline constexpr GrandOrgueStockImage kGrandOrgueStockImages[] = {',
    ]
    for name in sorted(sizes):
        w, h = sizes[name]
        lines.append('    {"%s", %d, %d},' % (name, w, h))
    lines += ['};', '', '}  // namespace mp', '']
    with open(HEADER, 'w', newline='\n') as f:
        f.write('\n'.join(lines))


def main():
    os.makedirs(OUT, exist_ok=True)
    for n in range(1, 8):
        drawstop(n, False)
        drawstop(n, True)
    for n in range(1, 6):
        piston(n, False)
        piston(n, True)
    for n in range(1, 16):
        label(n)
    for style in 'ABCD':
        for frame in range(18):
            shoe(style, frame, 18 if style == 'C' else 16)
    keys()
    header()
    print('%d images in %s' % (len(sizes), OUT))


if __name__ == '__main__':
    main()
