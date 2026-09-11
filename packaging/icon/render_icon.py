#!/usr/bin/env python3
"""Application icon candidates for the NCAA Football 14 recompilation.

Every mark is real playbook notation: hollow circles for the offense, X's for
the defense, a circled X for the center, a horizontal line of scrimmage with the
offense below and the defense above, routes as lines with arrowheads, blocking
as lines ending in a perpendicular bar, and one red accent that is always the
ball or the man carrying it.

Art is drawn into a supersampled square and reduced with LANCZOS. Coordinates
are normalised 0..1 with y increasing downwards, so the defense is at small y.
"""

import math
import os

from PIL import Image, ImageDraw, ImageFont

OUT = os.path.dirname(os.path.abspath(__file__))

PAPER = (242, 241, 238, 255)
PAPER_EDGE = (205, 204, 199, 255)
INK = (22, 22, 22, 255)
RED = (203, 58, 41, 255)

BOARD = (25, 47, 39, 255)
BOARD_EDGE = (49, 79, 68, 255)
CHALK = (236, 235, 228, 255)
CHALK_RED = (226, 96, 74, 255)


FULL, MID, TINY = 0, 1, 2


class Style:
    def __init__(self, ground, edge, ink, accent, level):
        self.ground = ground
        self.edge = edge
        self.ink = ink
        self.accent = accent
        self.level = level

    @property
    def reduced(self):
        return self.level >= MID

    @property
    def tiny(self):
        return self.level == TINY


def paper(level=FULL):
    return Style(PAPER, PAPER_EDGE, INK, RED, level)


def board(level=FULL):
    return Style(BOARD, BOARD_EDGE, CHALK, CHALK_RED, level)


# Drawing primitives. All sizes are fractions of the icon's side.


class Pad:
    def __init__(self, side, style):
        self.S = side
        self.st = style
        self.img = Image.new("RGBA", (side, side), (0, 0, 0, 0))
        self.d = ImageDraw.Draw(self.img)
        self.badge()

    def px(self, p):
        return (p[0] * self.S, p[1] * self.S)

    def u(self, v):
        return v * self.S

    def badge(self):
        inset = self.u(0.016)
        radius = self.u(0.185)
        self.d.rounded_rectangle(
            [inset, inset, self.S - inset, self.S - inset],
            radius=radius,
            fill=self.st.ground,
            outline=self.st.edge,
            width=max(1, int(self.u(0.009))),
        )

    # -- strokes -----------------------------------------------------------

    def stroke(self, pts, w, col=None, caps=True):
        col = col or self.st.ink
        pix = [self.px(p) for p in pts]
        width = max(1, int(round(self.u(w))))
        self.d.line(pix, fill=col, width=width, joint="curve")
        if caps:
            r = width / 2.0
            for p in (pix[0], pix[-1]):
                self.d.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r], fill=col)

    def dashed(self, a, b, w, dash=0.026, gap=0.018, col=None):
        ax, ay = a
        bx, by = b
        length = math.hypot(bx - ax, by - ay)
        ux, uy = (bx - ax) / length, (by - ay) / length
        t = 0.0
        while t < length:
            e = min(t + dash, length)
            self.stroke([(ax + ux * t, ay + uy * t), (ax + ux * e, ay + uy * e)], w, col)
            t = e + gap

    # -- terminators -------------------------------------------------------

    def arrow(self, pts, w, col=None, head=2.9):
        """Polyline ending in a filled arrowhead, the route/ball-path symbol."""
        col = col or self.st.ink
        hl = w * head
        hw = w * head * 0.56
        (x1, y1), (x2, y2) = pts[-2], pts[-1]
        ang = math.atan2(y2 - y1, x2 - x1)
        back = (x2 - hl * 0.82 * math.cos(ang), y2 - hl * 0.82 * math.sin(ang))
        self.stroke(list(pts[:-1]) + [back], w, col)
        tip = self.px((x2, y2))
        base = (x2 - hl * math.cos(ang), y2 - hl * math.sin(ang))
        nx, ny = -math.sin(ang), math.cos(ang)
        l = self.px((base[0] + nx * hw, base[1] + ny * hw))
        r = self.px((base[0] - nx * hw, base[1] - ny * hw))
        self.d.polygon([tip, l, r], fill=col)

    def block(self, pts, w, col=None, bar=1.9):
        """Polyline ending in a perpendicular bar: the block/engage symbol."""
        col = col or self.st.ink
        self.stroke(pts, w, col)
        (x1, y1), (x2, y2) = pts[-2], pts[-1]
        ang = math.atan2(y2 - y1, x2 - x1)
        nx, ny = -math.sin(ang), math.cos(ang)
        h = w * bar
        self.stroke([(x2 + nx * h, y2 + ny * h), (x2 - nx * h, y2 - ny * h)], w, col)

    # -- players -----------------------------------------------------------

    def ring(self, c, r, w, col=None):
        col = col or self.st.ink
        cx, cy = self.px(c)
        rr = self.u(r)
        self.d.ellipse(
            [cx - rr, cy - rr, cx + rr, cy + rr],
            outline=col,
            width=max(1, int(round(self.u(w)))),
        )

    def disc(self, c, r, col=None):
        col = col or self.st.ink
        cx, cy = self.px(c)
        rr = self.u(r)
        self.d.ellipse([cx - rr, cy - rr, cx + rr, cy + rr], fill=col)

    def center_mark(self, c, r, w, col=None):
        """The center: a circle with an X through it, as coaches draw it."""
        self.ring(c, r, w, col)
        d = r * 0.66
        self.stroke([(c[0] - d, c[1] - d), (c[0] + d, c[1] + d)], w, col)
        self.stroke([(c[0] + d, c[1] - d), (c[0] - d, c[1] + d)], w, col)

    def xmark(self, c, half, w, col=None):
        self.stroke([(c[0] - half, c[1] - half), (c[0] + half, c[1] + half)], w, col)
        self.stroke([(c[0] + half, c[1] - half), (c[0] - half, c[1] + half)], w, col)

    def ball(self, c, length, angle=0.0, col=None):
        """A football: the lens of two circular arcs, pointed at both ends."""
        col = col or self.st.accent
        a = length / 2.0
        b = a * 0.58
        R = (a * a + b * b) / (2 * b)
        dy = R - b
        top, bot = [], []
        n = 48
        for i in range(n + 1):
            x = -a + 2 * a * i / n
            y = math.sqrt(max(R * R - x * x, 0.0)) - dy
            top.append((x, -y))
            bot.append((x, y))
        pts = top + bot[::-1]
        ca, sa = math.cos(angle), math.sin(angle)
        self.d.polygon(
            [self.px((c[0] + x * ca - y * sa, c[1] + x * sa + y * ca)) for x, y in pts],
            fill=col,
        )


# Candidates. The offense sits low in the square and the routes climb into the
# top two thirds, as the notation puts the defense above the line.

LINE_X = [0.500 + k * 0.090 for k in (-2, -1, 0, 1, 2)]


class W:
    """Stroke weights, in fractions of the side."""

    def __init__(self, reduced):
        k = 1.42 if reduced else 1.0
        self.los = 0.0145 * k
        self.route = 0.0140 * k
        self.ring = 0.0155 * k
        self.block = 0.0115 * k
        self.x = 0.0165 * k
        self.r = 0.037 * (1.30 if reduced else 1.0)
        self.xh = 0.036 * (1.30 if reduced else 1.0)


def line_of_scrimmage(p, y, w, ball=None, x0=0.100, x1=0.900):
    """The line, broken where the ball sits on it before the snap."""
    if ball is None:
        p.stroke([(x0, y), (x1, y)], w)
        return
    g = ball * 0.62
    p.stroke([(x0, y), (0.500 - g, y)], w)
    p.stroke([(0.500 + g, y), (x1, y)], w)
    p.ball((0.500, y), ball, angle=math.pi / 2)


def lineman(p, x, y, w, center=False):
    if center:
        p.center_mark((x, y), w.r, w.ring)
    else:
        p.ring((x, y), w.r, w.ring)


def pass_pro(p, x, y, w, top):
    """A block stub rising off a lineman and ending in the engage bar."""
    p.block([(x, y - w.r - 0.011), (x, top)], w.block, bar=2.0)


def tiny_pad(st):
    """The shared ground for the sub-32 px art: a heavy line of scrimmage."""
    p = Pad(st.S_side, st)
    p.stroke([(0.090, 0.500), (0.910, 0.500)], 0.058)
    return p


def a_pro_pass(st):
    """A: Pro Right. Two routes, a back in the flat, six men blocking."""
    if st.tiny:
        # The formation itself: three men on the line, the ball, one defender.
        p = Pad(st.S_side, st)
        p.stroke([(0.080, 0.452), (0.386, 0.452)], 0.054)
        p.stroke([(0.614, 0.452), (0.920, 0.452)], 0.054)
        p.ball((0.500, 0.452), 0.190, angle=math.pi / 2)
        for x in (0.222, 0.500, 0.778):
            p.ring((x, 0.766), 0.110, 0.064)
        p.xmark((0.500, 0.194), 0.122, 0.064)
        return p.img
    p = Pad(st.S_side, st)
    w = W(st.reduced)
    los_y = 0.600
    oy = los_y + w.r + 0.040
    line_of_scrimmage(p, los_y, w.los, ball=0.078 if not st.reduced else 0.092)

    xs = LINE_X if not st.reduced else [0.500 + k * 0.112 for k in (-1, 0, 1)]
    for x in xs:
        lineman(p, x, oy, w, center=abs(x - 0.500) < 1e-6)
        pass_pro(p, x, oy, w, 0.512)

    p.ring((0.500, oy + 0.112), w.r, w.ring)  # quarterback

    if not st.reduced:
        lineman(p, 0.770, oy, w)  # tight end, also protecting
        pass_pro(p, 0.770, oy, w, 0.512)
        p.ring((0.146, oy), w.r, w.ring)  # split end
        p.ring((0.856, oy), w.r, w.ring)  # flanker
        p.ring((0.402, oy + 0.216), w.r, w.ring)  # halfback

        p.arrow([(0.146, oy - w.r), (0.146, 0.146)], w.route)  # go
        p.arrow([(0.856, oy - w.r), (0.856, 0.330), (0.698, 0.184)], w.route)  # post
        p.arrow([(0.402 - w.r, oy + 0.216), (0.262, oy + 0.216), (0.206, 0.766)],
                w.route)  # back to the flat

        for x in (0.320, 0.500, 0.680):
            p.xmark((x, 0.440), w.xh, w.x)
        p.xmark((0.408, 0.318), w.xh, w.x)
        p.xmark((0.604, 0.318), w.xh, w.x)
        p.xmark((0.238, 0.352), w.xh, w.x)
    else:
        lineman(p, 0.760, oy, w)
        p.arrow([(0.760, oy - w.r), (0.760, 0.320), (0.586, 0.168)], w.route)
        p.xmark((0.500, 0.400), w.xh, w.x)
        p.xmark((0.278, 0.400), w.xh, w.x)
    return p.img


def b_inside_zone(st):
    """B: Gun, inside zone. Every lineman steps play side; the back is shaded."""
    if st.tiny:
        p = tiny_pad(st)
        p.disc((0.320, 0.830), 0.108, col=st.accent)
        p.arrow([(0.320, 0.722), (0.470, 0.640), (0.560, 0.170)], 0.070, head=2.2)
        p.xmark((0.250, 0.250), 0.110, 0.058)
        p.xmark((0.790, 0.250), 0.110, 0.058)
        return p.img
    p = Pad(st.S_side, st)
    w = W(st.reduced)
    run = 0.028 * (1.3 if st.reduced else 1.0)
    los_y = 0.545
    oy = los_y + w.r + 0.028
    line_of_scrimmage(p, los_y, w.los)

    xs = LINE_X if not st.reduced else [0.500 + k * 0.112 for k in (-1, 0, 1)]
    for x in xs:
        lineman(p, x, oy, w, center=abs(x - 0.500) < 1e-6)
        p.block([(x + 0.010, oy - w.r - 0.008), (x + 0.052, 0.498)], w.block, bar=2.0)
    if not st.reduced:
        lineman(p, 0.770, oy, w)
        p.block([(0.780, oy - w.r - 0.008), (0.822, 0.498)], w.block, bar=2.0)

    qb = (0.398, oy + 0.164)
    back = (0.578, oy + 0.164)
    p.ring(qb, w.r, w.ring)
    p.disc(back, w.r * 1.04, col=st.accent)  # shaded: he carries the ball

    # Threaded between the center and the play-side guard, as the gap requires.
    p.arrow(
        [(back[0] - w.r - 0.010, back[1]), (0.494, back[1] - 0.050),
         (0.553, oy), (0.560, 0.420), (0.572, 0.172)],
        run, head=2.4,
    )

    if not st.reduced:
        for x in (0.366, 0.456, 0.636):
            p.xmark((x, 0.408), w.xh, w.x)
        p.xmark((0.400, 0.290), w.xh, w.x)
        p.xmark((0.672, 0.290), w.xh, w.x)
    else:
        p.xmark((0.350, 0.380), w.xh, w.x)
        p.xmark((0.684, 0.380), w.xh, w.x)
    return p.img


def c_route_tree(st):
    """C: the receiver route tree off the line of scrimmage."""
    if st.tiny:
        p = Pad(st.S_side, st)
        p.stroke([(0.090, 0.746), (0.910, 0.746)], 0.056)
        p.disc((0.500, 0.864), 0.092, col=st.accent)
        for pts in (
            [(0.500, 0.716), (0.500, 0.098)],
            [(0.500, 0.560), (0.878, 0.470)],
            [(0.500, 0.560), (0.122, 0.470)],
            [(0.500, 0.348), (0.836, 0.124)],
            [(0.500, 0.348), (0.164, 0.124)],
        ):
            p.arrow(pts, 0.050, head=2.4)
        return p.img
    p = Pad(st.S_side, st)
    w = W(st.reduced)
    rw = w.route * 1.12
    r = w.r * 1.24
    los_y = 0.772
    line_of_scrimmage(p, los_y, w.los)
    p.disc((0.500, los_y + r + 0.024), r, col=st.accent)
    p.ring((0.500, los_y + r + 0.024), r, w.ring * 1.1)

    p.arrow([(0.500, los_y + 0.024), (0.500, 0.132)], rw)  # 9, go
    if not st.reduced:
        p.arrow([(0.500, 0.706), (0.744, 0.664)], rw)  # 1, flat
        p.arrow([(0.500, 0.706), (0.318, 0.590)], rw)  # 2, slant
        p.arrow([(0.500, 0.520), (0.788, 0.520)], rw)  # 5, out
        p.arrow([(0.500, 0.520), (0.212, 0.520)], rw)  # 6, dig
        p.arrow([(0.500, 0.372), (0.752, 0.206)], rw)  # 7, corner
        p.arrow([(0.500, 0.372), (0.248, 0.206)], rw)  # 8, post
    else:
        p.arrow([(0.500, 0.630), (0.796, 0.582)], rw)
        p.arrow([(0.500, 0.630), (0.204, 0.582)], rw)
        p.arrow([(0.500, 0.404), (0.780, 0.212)], rw)
        p.arrow([(0.500, 0.404), (0.220, 0.212)], rw)
    return p.img


def d_iso_route(st):
    """D: one receiver against one defender, and the throw that beats him."""
    if st.tiny:
        p = Pad(st.S_side, st)
        p.stroke([(0.080, 0.702), (0.920, 0.702)], 0.060)
        p.disc((0.272, 0.856), 0.106, col=st.accent)
        p.arrow([(0.272, 0.640), (0.272, 0.374), (0.716, 0.128)], 0.078, head=2.3)
        p.xmark((0.606, 0.512), 0.116, 0.062)
        return p.img
    p = Pad(st.S_side, st)
    w = W(st.reduced)
    r = w.r * (1.52 if not st.reduced else 1.34)
    rw = w.route * 1.62
    los_y = 0.616
    oy = los_y + r + 0.040

    line_of_scrimmage(p, los_y, w.los * 1.35)
    p.disc((0.318, oy), r, col=st.accent)  # the man the play is for, shaded
    p.ring((0.318, oy), r, w.ring * 1.45)
    if not st.reduced:
        # Linemen sit on the line of scrimmage; the mark's ring is tangent to it.
        p.center_mark((0.648, oy - 0.033), r, w.ring * 1.45)
        p.ring((0.648, oy + 0.170), r, w.ring * 1.45)  # quarterback

    # Post (8): vertical stem, then a hard break inside, away from the leverage.
    p.arrow([(0.318, oy - r), (0.318, 0.396), (0.652, 0.182)], rw)
    p.xmark((0.216, 0.444), w.xh * 1.38, w.x * 1.45)  # outside leverage, clear of the stem
    return p.img


def e_four_verticals(st):
    """E: four verticals. Four seams off one line, the shape of a stretched
    defense."""
    if st.tiny:
        p = Pad(st.S_side, st)
        p.stroke([(0.060, 0.760), (0.386, 0.760)], 0.056)
        p.stroke([(0.614, 0.760), (0.940, 0.760)], 0.056)
        p.ball((0.500, 0.760), 0.176, angle=math.pi / 2)
        for x, top in ((0.136, 0.196), (0.376, 0.128), (0.624, 0.128),
                       (0.864, 0.196)):
            p.arrow([(x, 0.716), (x, top)], 0.060, head=2.4)
        return p.img

    p = Pad(st.S_side, st)
    w = W(st.reduced)
    los_y = 0.646
    oy = los_y + w.r + 0.040
    line_of_scrimmage(p, los_y, w.los, ball=0.078 if not st.reduced else 0.092,
                      x0=0.070, x1=0.930)

    xs = ([0.500 + k * 0.068 for k in (-2, -1, 0, 1, 2)] if not st.reduced
          else [0.500 + k * 0.100 for k in (-1, 0, 1)])
    for x in xs:
        lineman(p, x, oy, w, center=abs(x - 0.500) < 1e-6)
        pass_pro(p, x, oy, w, 0.570)

    p.ring((0.500, oy + 0.126), w.r, w.ring)  # quarterback

    seams = ((0.126, 0.178), (0.266, 0.138), (0.734, 0.138), (0.874, 0.178))
    if st.reduced:
        seams = ((0.140, 0.182), (0.300, 0.136), (0.700, 0.136), (0.860, 0.182))
    for x, top in seams:
        p.ring((x, oy), w.r, w.ring)
        p.arrow([(x, oy - w.r), (x, top)], w.route)

    if not st.reduced:
        for x in (0.364, 0.500, 0.636):
            p.xmark((x, 0.506), w.xh, w.x)
        p.xmark((0.386, 0.316), w.xh, w.x)  # two deep, the coverage this beats
        p.xmark((0.614, 0.316), w.xh, w.x)
    else:
        p.xmark((0.414, 0.404), w.xh, w.x)
        p.xmark((0.586, 0.404), w.xh, w.x)
    return p.img


def f_board(st):
    """F: E's concept in the coach's board idiom."""
    return e_four_verticals(st)


CANDIDATES = [
    ("a_pro_pass", "A  Pro Right pass", a_pro_pass, paper),
    ("b_inside_zone", "B  Gun inside zone", b_inside_zone, paper),
    ("c_route_tree", "C  Route tree", c_route_tree, paper),
    ("d_iso_route", "D  Post vs. X", d_iso_route, paper),
    ("e_four_verticals", "E  Four verts", e_four_verticals, paper),
    ("f_board", "F  Four verts, board", f_board, board),
]


def level_for(size):
    if size >= 128:
        return FULL
    return MID if size >= 48 else TINY


def render(fn, mk_style, size, level=None):
    ss = min(4096, max(1024, size * 8))
    st = mk_style(level_for(size) if level is None else level)
    st.S_side = ss
    img = fn(st)
    return img.resize((size, size), Image.LANCZOS)


def contact_sheet(path, sizes, level=None):
    font = ImageFont.truetype("/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", 22)
    small = ImageFont.truetype("/usr/share/fonts/TTF/DejaVuSans.ttf", 17)
    cell = max(sizes) + 28
    gutter = 26
    label_w = 250
    block_w = label_w + sum(s + gutter for s in sizes) + 30
    row_h = cell + 18
    W = block_w * 2
    H = 62 + row_h * len(CANDIDATES)
    sheet = Image.new("RGB", (W, H), (250, 250, 250))
    d = ImageDraw.Draw(sheet)
    d.rectangle([block_w, 0, W, H], fill=(28, 28, 30))

    for b in range(2):
        x0 = b * block_w
        d.text((x0 + 24, 18), "on light" if b == 0 else "on dark",
               font=font, fill=(60, 60, 60) if b == 0 else (220, 220, 220))
        x = x0 + label_w
        for s in sizes:
            d.text((x + s / 2 - 12, 22), f"{s}", font=small,
                   fill=(120, 120, 120) if b == 0 else (150, 150, 150))
            x += s + gutter

    for i, (key, title, fn, mk) in enumerate(CANDIDATES):
        y = 62 + i * row_h
        for b in range(2):
            x0 = b * block_w
            d.text((x0 + 24, y + cell / 2 - 10), title, font=font,
                   fill=(40, 40, 40) if b == 0 else (235, 235, 235))
            x = x0 + label_w
            for s in sizes:
                img = render(fn, mk, s, level=level)
                sheet.paste(img, (int(x), int(y + (cell - s) / 2)), img)
                x += s + gutter
    sheet.save(path)


def pixel_peek(path):
    """The sub-64 px renders magnified without smoothing, to judge them honestly."""
    font = ImageFont.truetype("/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", 20)
    sizes = [64, 32, 16]
    zoom = 192
    W = 230 + len(sizes) * 2 * (zoom + 20)
    H = 46 + len(CANDIDATES) * (zoom + 20)
    sheet = Image.new("RGB", (W, H), (250, 250, 250))
    d = ImageDraw.Draw(sheet)
    x = 230
    for s in sizes:
        for tag in ("reduced", "full art"):
            d.text((x, 16), f"{s} px, {tag}", font=font, fill=(110, 110, 110))
            x += zoom + 20
    for i, (key, title, fn, mk) in enumerate(CANDIDATES):
        y = 46 + i * (zoom + 20)
        d.text((20, y + zoom / 2 - 10), title, font=font, fill=(40, 40, 40))
        x = 230
        for s in sizes:
            for lvl in (None, FULL):
                img = render(fn, mk, s, level=lvl).resize((zoom, zoom), Image.NEAREST)
                sheet.paste(img, (x, y), img)
                x += zoom + 20
    sheet.save(path)


def main():
    sizes = [256, 64, 32, 16]
    for key, _title, fn, mk in CANDIDATES:
        for s in (512, 256, 64, 32, 16):
            render(fn, mk, s).save(f"{OUT}/{key}_{s}.png")
        for s in (64, 32, 16):
            render(fn, mk, s, level=FULL).save(f"{OUT}/{key}_{s}_full_art.png")
    contact_sheet(f"{OUT}/candidates.png", sizes)
    contact_sheet(f"{OUT}/candidates_full_art.png", sizes, level=FULL)
    pixel_peek(f"{OUT}/small_sizes.png")
    print("wrote candidates")


if __name__ == "__main__":
    main()
