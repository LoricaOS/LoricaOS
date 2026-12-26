#!/usr/bin/env python3
"""Afterglow · original LoricaOS desktop artwork. Not a build dependency.

    python3 tools/afterglow.py out --sheet out/afterglow.png

Requires Pycairo and Pillow. Output is <out>/<app>/icon.png; point at
rootfs-desktop/apps to refresh the shipped set. The OS emblem isn't an app.
Geometry is in 144-unit masters: three units to a dock pixel, two to a
launcher pixel. The only type on the proof sheet is the OS's own UI font.
"""

import argparse
from contextlib import contextmanager
from math import cos, radians, sin, tau
from pathlib import Path
import sys

import cairo
from PIL import Image, ImageDraw, ImageFilter, ImageFont


SIZE = 144
SCALE = 4
PX = SIZE * SCALE


def rgba(hexcode):
    return tuple(v / 255 for v in bytes.fromhex(hexcode.ljust(8, "f")))


def gradient(paint, colors):
    for i, value in enumerate(colors):
        t, color = value if isinstance(value, tuple) else (i / (len(colors) - 1), value)
        paint.add_color_stop_rgba(t, *rgba(color))
    return paint


def linear(x0, y0, x1, y1, *colors):
    return gradient(cairo.LinearGradient(x0, y0, x1, y1), colors)


def down(y0, y1, *colors):
    return linear(0, y0, 0, y1, *colors)


def radial(x, y, radius, *colors):
    return gradient(cairo.RadialGradient(x, y, 0, x, y, radius), colors)


def line(*points):
    """An open path. Pairs are vertices, sextuples are cubic segments."""
    def trace(ctx):
        ctx.move_to(*points[0])
        for p in points[1:]:
            if len(p) == 2:
                ctx.line_to(*p)
            else:
                ctx.curve_to(*p)
    return trace


def shape(*points):
    def trace(ctx):
        line(*points)(ctx)
        ctx.close_path()
    return trace


def rect(x, y, w, h, r=0, k=.56):
    """Cubic corners. Increase k on the outer leather/glass silhouettes."""
    if not r:
        return lambda ctx: ctx.rectangle(x, y, w, h)
    a, b, d = x + w, y + h, r * (1 - k)
    return shape((x+r, y), (a-r, y), (a-d, y, a, y+d, a, y+r),
                 (a, b-r), (a, b-d, a-d, b, a-r, b),
                 (x+r, b), (x+d, b, x, b-d, x, b-r),
                 (x, y+r), (x, y+d, x+d, y, x+r, y))


def arc(x, y, r, start=0, end=360):
    return lambda ctx: ctx.arc(x, y, r, radians(start), radians(end))


def draw(ctx, path, width):
    path(ctx)
    if width:
        ctx.set_line_width(width)
        ctx.set_line_cap(cairo.LINE_CAP_ROUND)
        ctx.set_line_join(cairo.LINE_JOIN_ROUND)
        ctx.stroke()
    else:
        ctx.fill()


class Canvas:
    def __init__(self):
        self.surface = cairo.ImageSurface(cairo.FORMAT_ARGB32, PX, PX)
        self.ctx = cairo.Context(self.surface)
        self.ctx.scale(SCALE, SCALE)

    @contextmanager
    def layer(self, clip=None, *, x=0, y=0, angle=0):
        self.ctx.save()
        if clip:
            clip(self.ctx)
            self.ctx.clip()
        self.ctx.translate(x, y)
        self.ctx.rotate(radians(angle))
        yield
        self.ctx.restore()

    def paint(self, path, ink, width=0):
        if isinstance(ink, str):
            self.ctx.set_source_rgba(*rgba(ink))
        else:
            self.ctx.set_source(ink)
        draw(self.ctx, path, width)

    def light(self, x, y, radius, color):
        self.paint(arc(x, y, radius), radial(x, y, radius, color, color[:6]+"00"))

    def shadow(self, path, color, blur, dy=0, width=0):
        # Blur coverage, not color. Keep the current transform and clip so
        # shadows can fall across a tilted page or inside an inset screen.
        mask = cairo.ImageSurface(cairo.FORMAT_A8, PX, PX)
        pen = cairo.Context(mask)
        pen.set_matrix(self.ctx.get_matrix())
        pen.translate(0, dy)
        draw(pen, path, width)
        alpha = Image.frombytes("L", (PX, PX), mask.get_data())
        data = bytearray(alpha.filter(ImageFilter.GaussianBlur(blur * SCALE)).tobytes())
        soft = cairo.ImageSurface.create_for_data(data, cairo.FORMAT_A8, PX, PX)
        with self.layer():
            self.ctx.identity_matrix()
            self.ctx.set_source_rgba(*rgba(color))
            self.ctx.mask_surface(soft, 0, 0)

    def raise_face(self, path, ink, edge, depth=2, shade="10133260", rim=1.3):
        """A cast shadow, a narrow cut edge, then a top-lit enamel face."""
        self.shadow(path, shade, depth, depth * 1.5)
        with self.layer(y=depth):
            self.paint(path, edge)
        self.paint(path, ink)
        if rim:
            _, top, _, bottom = self.ctx_extents(path)
            self.paint(path, down(top, bottom, "ffffffc0", "ffffff28", "ffffff10"), rim)

    def ctx_extents(self, path):
        path(self.ctx)
        bounds = self.ctx.path_extents()
        self.ctx.new_path()
        return bounds

    def shell(self, colors, edge, bounce, *, x=8, y=7, w=128, h=127, r=39):
        """Shared continuous-corner shell, sky light and reflected horizon."""
        face = rect(x, y, w, h, r, .69)
        self.raise_face(face, linear(57, y, 84, y+h, *colors), edge, 2.2, "05082459", 0)
        with self.layer(face):
            self.light(28, 7, 87, "ffffff48")
            self.light(102, 143, 89, bounce)
            self.paint(face, down(y, y+h, "ffffff9c", "ffffff18", "ffffff04", "ffffff45"), 3)
            self.paint(rect(x+2, y+2, w-4, h-4, r-2, .69),
                       down(y, y+h, "ffffff3b", "ffffff00", "ffffff00"), 1.1)
        return face

    def image(self):
        # Cairo's ARGB32 is premultiplied and native-endian. Filter before
        # returning to straight RGBA so transparent edges stay clean.
        raw = "BGRa" if sys.byteorder == "little" else "aRGB"
        im = Image.frombytes("RGBa", (PX, PX), self.surface.get_data(), "raw", raw)
        return im.resize((SIZE, SIZE), Image.Resampling.BICUBIC).convert("RGBA")


def applications(c):
    face = c.shell(("8880ff", "5940ed", "3122b4"), "241274", "ad46ffbb")
    with c.layer(face):
        c.light(122, 21, 81, "ff9fff50")
        c.light(21, 115, 79, "2eacff80")
    # One of the four launch tiles lifts up out of its socket.
    for x, y, angle, colors, lip in (
        (49, 48, 0, ("ffffff", "e1f3ff", "a6d7ff"), "598bf9"),
        (97, 46, 24, ("fff7cd", "ffcb77", "ff8764"), "de4b5b"),
        (49, 95, 0, ("cefffa", "6ef4e1", "39cde2"), "197ecd"),
        (96, 95, 0, ("ffffff", "f2eaff", "dbbcff"), "a467fd"),
    ):
        with c.layer(x=x, y=y, angle=angle):
            tile = rect(-18, -18, 36, 36, 12, .69)
            c.raise_face(tile, down(-18, 18, *colors), lip, 3, "18066cb0")
            with c.layer(tile):
                c.paint(arc(-16, -32, 34), "ffffff3d")
                c.paint(line((-9, -13), (-2, -13)), "ffffffbe", 2)


def settings(c):
    c.shell(("7394d9", "3e559f", "1e2860"), "101838", "588bfbb0")
    p = c.paint
    p(arc(72, 71, 54), down(17, 126, "1e286391", "89d8ff38"))
    p(arc(72, 71, 54), down(17, 126, "233877", "9ad5ff88"), 1.4)

    def gear(ctx):
        for i in range(8):
            def point(a, r):
                t = tau*i/8 + radians(a)
                return 72 + r*cos(t), 70 + r*sin(t)

            if i == 0:
                ctx.move_to(*point(-22.5, 40))
            ctx.curve_to(*point(-12, 40), *point(-12, 40), *point(-10, 47))
            ctx.curve_to(*point(-9, 51), *point(-8, 51), *point(0, 51))
            ctx.curve_to(*point(8, 51), *point(9, 51), *point(10, 47))
            ctx.curve_to(*point(12, 40), *point(12, 40), *point(22.5, 40))
        ctx.close_path()

    c.raise_face(gear, linear(45, 24, 87, 116, "ffffff", "e4f3ff", "acc0ef", "f4f8ff"),
                 "7085c9", 3, "0a174fdc")
    p(arc(72, 70, 32), down(40, 100, "9cb1dd", "ffffff"), 2)
    p(arc(72, 70, 27), down(43, 97, "304074", "94a9d5", "fffaff"))
    p(arc(72, 70, 24), radial(78, 93, 46, "526ebd", "182759", "0e133f"))
    p(arc(72, 70, 18), down(52, 88, "000a39", "739be0"), 1.4)
    c.raise_face(arc(72, 70, 13), radial(67, 61, 23, "ceffff", "4ad8ff", "2476fb"),
                 "1c45c4", 1.6)
    p(arc(72, 70, 9, 213, 264), "ffffff9c", 2)


def files(c):
    p = c.paint
    tab = shape((9, 43), (9, 22, 14, 17, 33, 17), (51, 17),
                (66, 17, 63, 31, 80, 31), (112, 31),
                (130, 31, 135, 36, 135, 54), (132, 103),
                (132, 119, 126, 125, 111, 125), (31, 125),
                (18, 125, 12, 118, 12, 103))
    c.raise_face(tab, down(17, 76, "ffce5e", "ff8e2e", "cb521f"), "bb461c", 2.6)
    p(line((24, 30), (46, 30)), "ffed99", 4.5)
    for y, angle, ink in [(41, -4, "ffe9bb"), (46, 3, "fffcfa")]:
        with c.layer(x=72, y=y, angle=angle):
            page = rect(-53, 0, 106, 65, 9)
            c.raise_face(page, ink, "ffb446", 2, "a3371775")
    front = shape((7, 68), (6, 58, 10, 54, 21, 54), (45, 54),
                  (60, 54, 59, 64, 75, 64), (123, 64),
                  (135, 64, 138, 68, 137, 81), (133, 111),
                  (131, 124, 127, 128, 111, 128), (32, 128),
                  (17, 128, 12, 123, 11, 110))
    c.raise_face(front, down(54, 128, "fff290", "ffc644", "ff8b24"), "ed621c",
                 2.1, "8523087d", 1.8)
    with c.layer(front):
        c.light(25, 73, 80, "fffabe92")
        c.light(121, 121, 75, "ff583575")
        p(shape((0, 135), (151, 44), (151, 135)), "ff9c191e")
        p(line((85, 113), (116, 113)), "fff5b24d", 3.2)
        p(line((85, 111), (116, 111)), "da621084", 3.2)


def terminal(c):
    p = c.paint
    c.shell(("8eabdb", "485282", "272955"), "151637", "7569cd91",
            x=6, y=12, w=132, h=117, r=33)
    glass = rect(12, 18, 120, 105, 28, .69)
    p(glass, down(18, 123, "1e3350", "111833", "181434"))
    p(glass, down(18, 123, "13173c", "8493b078"), 1.6)
    with c.layer(glass):
        c.light(120, 111, 85, "5b3eff67")
        c.light(31, 67, 63, "0099b447")
        p(shape((0, 0), (138, 0), (16, 97)), "9adfff0b")
    for x, color in ((32, "ffad8e"), (43, "ffe48d"), (54, "6bffda")):
        p(arc(x, 35, 3.2), color)
    chevron = line((38, 57), (64, 78), (38, 100))
    c.shadow(chevron, "27e9ff60", 6, width=11)
    p(chevron, down(52, 104, "efffff", "7dfff5", "29e8e2"), 11.5)
    p(line((76, 99), (104, 99)), down(94, 104, "ffffff", "dddeff"), 10)


def calculator(c):
    p = c.paint
    c.shell(("566996", "334476", "20284f"), "121535", "797fd061",
            x=15, w=114, r=32)
    p(rect(26, 19, 92, 38, 14), down(19, 57, "141839", "7d8db6"))
    screen = rect(28, 21, 88, 34, 12)
    p(screen, down(21, 55, "142d4e", "175167"))
    with c.layer(screen):
        p(shape((0, 0), (86, 0), (42, 80), (0, 80)), "97e6ff16")
        c.light(99, 42, 42, "00ffed3a")
    for x in (77, 96):
        p(rect(x, 29, 11, 17, 2.7), "98fff1", 3.4)
    p(arc(68, 46, 2.3), "98fff1")
    for x in (29, 59):
        for y in (65, 96):
            key = rect(x, y, 24, 22, 8, .66)
            c.raise_face(key, down(y, y+22, "ffffff", "e6efff", "bbc9ec"),
                         "8595c5", 2.4, "070c2fa6")
    c.raise_face(rect(89, 65, 26, 53, 9, .66),
                 down(65, 118, "ffd37c", "ff9843", "ff6635"), "d14431", 2.4)
    p(line((95, 91), (109, 91)), "fff7dc", 4)
    p(line((102, 84), (102, 98)), "fff7dc", 4)


def editor(c):
    p = c.paint
    cover = rect(13, 9, 111, 124, 29, .68)
    c.raise_face(cover, down(9, 133, "6ebcff", "2773ff", "3a3be2"), "2a2e98", 2.4)
    page = rect(26, 16, 92, 108, 22, .66)
    c.raise_face(page, down(16, 124, "ffffff", "f5faff", "cfdeff"), "95aeeb", 2.2)
    p(line((20, 31), (20, 112)), "1051db6a", 1.6)
    for y, end in ((39, 78), (57, 99), (72, 94), (87, 70)):
        p(line((41, y), (end, y)), "4378eb" if y == 39 else "9bb3e0", 7 if y == 39 else 4)
    # A sharpened hexagonal pencil. The plane of each cut catches its own light.
    with c.layer(x=55, y=113, angle=-48):
        pencil = shape((0, 0), (22, -12), (99, -12), (106, -12, 109, -8, 109, -3),
                       (109, 3), (109, 8, 106, 12, 99, 12), (22, 12))
        c.shadow(pencil, "2013458a", 2.5, 3)
        p(pencil, down(-12, 12, "ffe89d", "ffb638", "f06a19"))
        with c.layer(pencil):
            p(rect(0, -12, 90, 7), "fff295b8")
            p(rect(0, 6, 90, 7), "e75811a6")
            p(rect(0, -12, 22, 24), down(-12, 12, "fff4cd", "ffdd9a", "d88045"))
            p(rect(0, -12, 9, 24), "2f3258")
            p(rect(91, -12, 20, 24), down(-12, 12, "ffb2ab", "ff5264", "c51447"))
            p(rect(82, -12, 10, 24), down(-12, 12, "9fb4dc", "ffffff", "9eb8de", "596796"))
            p(line((87, -12), (87, 12)), "41517b63", 1.4)
            p(line((25, -8), (100, -8)), "ffffff8f", 1.5)
        p(pencil, "9441245e", 1.1)


def installer(c):
    c.shell(("46e2df", "04bdb6", "047889"), "045270", "16fae097")
    p = c.paint
    tray = shape((21, 101), (29, 84), (31, 79, 36, 77, 41, 77), (103, 77),
                 (108, 77, 113, 79, 115, 84), (123, 101), (119, 112),
                 (25, 112))
    c.shadow(tray, "00475491", 3, 4)
    p(tray, down(77, 99, "b6c9ed", "f9ffff"))
    c.raise_face(rect(20, 94, 104, 25, 11), down(94, 119, "4f6992", "192b53"),
                 "0e2441", 1.5)
    p(line((33, 107), (88, 107)), "8da5d2a0", 5)
    p(line((33, 106), (88, 106)), "0c2142", 5)
    c.light(109, 106, 10, "27ffdfb3")
    p(arc(109, 106, 3.6), "78ffe2")
    arrow = shape((59, 26), (59, 22, 62, 20, 65, 20), (79, 20),
                  (83, 20, 85, 22, 85, 26), (85, 52), (100, 52),
                  (105, 52, 106, 56, 103, 59), (77, 86),
                  (74, 89, 70, 89, 67, 86), (41, 59), (38, 56, 39, 52, 44, 52), (59, 52))
    c.raise_face(arrow, down(20, 88, "ffffff", "eeffff", "bcfaff"), "5ccfd9",
                 2.4, "065372c4")
    with c.layer(arrow):
        p(shape((72, 89), (72, 58), (111, 48)), "79d4ef5f")
        p(shape((72, 89), (72, 58), (33, 48)), "ffffff8e")


def calendar(c):
    p = c.paint
    body = rect(10, 14, 124, 118, 31, .68)
    c.raise_face(body, down(14, 132, "ff896c", "fb345a", "e72c58"),
                 "ab1d4a", 2.5)
    page = shape((10, 47), (134, 47), (134, 99),
                 (134, 122, 128, 129, 103, 129), (41, 129),
                 (17, 129, 10, 123, 10, 99))
    c.raise_face(page, down(47, 129, "e7e8f6", "ffffff", "e6ecff"),
                 "a3b0d4", 2.5, "3712417a", 0)
    p(line((11, 46), (133, 46)), "bb133950", 2)
    p(line((11, 48), (133, 48)), "ffffffae", 2)
    for x in (42, 102):
        p(arc(x, 30, 9), down(21, 39, "a21547", "ffaca0"))
        p(arc(x, 29, 7), "8a1a45")
        c.raise_face(rect(x-5.5, 7, 11, 25, 5.5),
                     linear(x-6, 0, x+6, 0, "9aabcc", "ffffff", "f4f6ff", "98a7cb"),
                     "4f5b89", 1.4)
    # Two broad, cut strokes read even when the date is only 16 pixels tall.
    ink = down(60, 113, "2e447c", "202243")
    p(line((38, 72), (52, 64), (52, 108)), ink, 11)
    p(line((74, 65), (106, 65), (84, 108)), ink, 11)
    with c.layer(page):
        curl = shape((106, 129), (119, 127, 103, 105, 134, 104),
                     (129, 120, 118, 126, 106, 129))
        c.shadow(curl, "59648e59", 2, -1)
        p(curl, linear(114, 107, 127, 121, "ffffff", "c9d7fa", "97a8d6"))


def images(c):
    p = c.paint
    # Fanned prints; the front landscape echoes the V2 dusk, not a screenshot.
    card = rect(-58, -54, 116, 108, 22, .66)
    with c.layer(x=70, y=69, angle=-12):
        c.raise_face(card, down(-54, 54, "a899ff", "535aff", "5046ca"), "2c2995", 2.5)
    with c.layer(x=73, y=75, angle=7):
        c.raise_face(card, down(-54, 54, "ffffff", "eef7ff", "d6e4ff"), "909ed3", 2.1)
        window = rect(-50, -46, 100, 90, 15, .66)
        p(window, down(-46, 44, "3664cf", "9396fc", "ffae8f", "ffe3a6"))
        with c.layer(window):
            c.light(19, -16, 40, "ffdc859e")
            p(arc(19, -19, 11.4), down(-30, -8, "fff9cd", "ffda76"))
            p(shape((-55, 14), (-19, -21), (-12, -9), (-7, -6), (18, 16), (24, 50), (-55, 50)),
              down(-21, 29, "9bcdfe", "6166c9", "354086"))
            p(shape((-55, 15), (-19, -21), (-21, -5), (-16, -2), (-13, 6), (-51, 24)),
              "4560b0")
            p(shape((-34, -6), (-19, -21), (-12, -9), (-7, -6), (-17, -10), (-21, -7), (-23, -12)),
              "fff1e7")
            p(shape((-51, 26), (16, 5), (42, -12), (55, -4), (55, 54), (-55, 54)),
              down(-12, 42, "46f1e2", "16b4b9", "2263a6"))
            p(shape((-55, 5), (-24, 15), (2, 30), (55, 6), (55, 55), (-55, 55)),
              down(6, 45, "3463b7", "252576"))
            lake = shape((-55, 47), (-22, 28, 9, 21, 55, 15), (55, 45))
            p(lake, down(15, 45, "55d9da", "226489"))
            with c.layer(lake):
                c.light(19, 23, 19, "fff6a15e")
                for y, width in ((25, 9), (29, 6), (33, 3)):
                    p(line((19-width, y), (19+width, y)), "fff2afc4", 1.7)
        p(window, down(-46, 44, "0c207a59", "ffffff73"), 1.4)


def video(c):
    p = c.paint
    body = rect(11, 42, 122, 89, 28, .68)
    c.raise_face(body, linear(32, 51, 83, 132, "ff638c", "e03698", "7624c5"),
                 "491185", 2.6)
    with c.layer(body):
        c.light(121, 92, 79, "5e36ffc4")
        p(shape((5, 51), (146, 51), (5, 136)), "ffb4dc1c")
    # White diagonals reverse direction across the clapper hinge.
    for x, y, angle, skew in ((11, 40, 0, 12), (9, 25, -10, -12)):
        with c.layer(x=x, y=y, angle=angle):
            jaw = rect(0, 0, 122, 22, 7)
            c.raise_face(jaw, down(0, 22, "414668", "171938"), "111433", 1.5)
            with c.layer(jaw):
                for i in range(3):
                    t = 28 + i*34 - skew/2
                    p(shape((t, 0), (t+17, 0), (t+skew+17, 22), (t+skew, 22)),
                      down(0, 22, "ffffff", "c1d5f7"))
                p(rect(0, 0, 122, 3), "ffffff31")
    p(arc(23, 37, 5.2), down(32, 42, "f4f8ff", "8091c2"))
    play = shape((57, 78), (57, 72, 62, 70, 67, 73), (96, 90),
                 (101, 93, 101, 97, 96, 100), (67, 117),
                 (62, 120, 57, 118, 57, 112))
    c.raise_face(play, down(72, 118, "ffffff", "fff5fc", "ffc2f3"),
                 "c66ae6", 2, "67146088")
    with c.layer(play):
        p(shape((55, 117), (74, 96), (103, 95)), "ffffff6a")


def tunes(c):
    face = c.shell(("ff8767", "fe396b", "b8096c"), "851155", "fc3a859e")
    p = c.paint
    with c.layer(face):
        # Concentric grooves on translucent ruby vinyl, interrupted by a sheen.
        disc = arc(80, 76, 62)
        p(disc, radial(87, 77, 63, "f622708f", "a8065e91", "8800608f"))
        for r in range(32, 62, 5):
            p(arc(80, 76, r), "ffa6b82f", 1)
        with c.layer(disc):
            p(shape((80, 76), (-1, 14), (69, 3)), "fff6d534")
            p(shape((80, 76), (148, 144), (134, 82)), "ffa9bb36")
        p(disc, "fff6ef42", 1.2)
    note = shape((48, 89), (48, 48), (48, 43, 50, 39, 56, 38), (100, 27),
                 (106, 25, 110, 28, 110, 34), (110, 85),
                 (110, 97, 100, 104, 90, 104), (71, 104, 70, 84, 85, 79),
                 (90, 77, 95, 76, 100, 76), (100, 50), (58, 60), (58, 97),
                 (58, 110, 47, 116, 37, 116), (19, 116, 17, 96, 33, 92))
    c.raise_face(note, down(27, 116, "fffce4", "ffffff", "ffd9ef"),
                 "ee89ba", 2.6, "75033ca6")
    with c.layer(note):
        p(shape((23, 99), (117, 32), (117, 130), (23, 130)), "ffffff4f")


def run(c):
    face = c.shell(("ffc855", "ff8036", "eb323c"), "af223b", "ff9743cb")
    p = c.paint
    with c.layer(face):
        c.light(36, 27, 86, "ffef6288")
        # Light trails pass behind the bolt, never across its leading edge.
        for x, y, width in ((11, 56, 4), (0, 73, 8), (19, 90, 5)):
            p(line((x, y), (70, y)), linear(x, y, 67, y, "fffcd500", "fffccaaa"), width)
    bolt = shape((69, 24), (71, 21, 73, 20, 76, 20), (101, 20),
                 (106, 20, 106, 23, 104, 26), (81, 60), (106, 60),
                 (111, 60, 112, 64, 109, 67), (51, 123),
                 (48, 126, 45, 124, 47, 119), (63, 81), (37, 81),
                 (32, 81, 32, 78, 34, 75))
    c.raise_face(bolt, down(20, 123, "ffffff", "fffdeb", "ffe294"),
                 "ffae42", 2.3, "ad1e1d9b")
    with c.layer(bolt):
        p(shape((28, 82), (81, 60), (116, 60), (63, 81)), "ffe0a0")
        p(shape((81, 60), (105, 20), (58, 69)), "fff2cf")


def monitor(c):
    p = c.paint
    c.shell(("32899f", "12516d", "172c4e"), "0c1f3f", "1ad8d4a0")
    display = rect(15, 14, 114, 113, 32, .69)
    p(display, down(14, 127, "0d203e", "102944", "074451"))
    p(display, down(14, 127, "091b3b", "66ffeb8c"), 1.4)
    wave = [(14, 82), (33, 82), (47, 56), (64, 101), (82, 36),
            (97, 82), (108, 70), (130, 70)]
    with c.layer(display):
        for i in (28, 50, 72, 94, 116):
            p(line((i, 14), (i, 127)), "8cceda35", 1.3)
            p(line((14, i), (129, i)), "8cceda35", 1.3)
        p(shape(*wave, (130, 133), (14, 133)),
          down(41, 127, "17ffd892", "16eeb114"))
        c.shadow(line(*wave), "16ffd591", 6, width=10)
        p(line(*wave), linear(14, 75, 125, 64, "16e6e1", "5affba", "b3ffac"), 8)
        c.light(82, 36, 22, "a6fb4159")
        p(arc(82, 36, 6.5), "e9ffc0")


def network(c):
    face = c.shell(("52ceff", "197df5", "2440d3"), "1f279b", "3a72ff97")
    p = c.paint
    with c.layer(face):
        # A barely lit hemisphere under the signal.
        globe = arc(72, 181, 100)
        p(globe, down(81, 135, "6adeff60", "5767ff06"))
        p(globe, "a1eeff76", 1.3)
        with c.layer(globe):
            for dx in (-78, -35, 35, 78):
                p(line((72, 81), (72+dx*.7, 81, 72+dx, 112, 72+dx, 142)),
                  "c1f9ff42", 1.4)
            p(arc(72, -41, 147), "c1f9ff47", 1.4)
    for radius, w in ((72, 14), (47, 14), (23, 13)):
        signal = arc(72, 105, radius, 232, 308)
        c.shadow(signal, "10288c6f", 2.4, 3.5, w)
        p(signal, "8ccfff", w+1)
        with c.layer(y=-1.8):
            p(signal, down(104-radius-6, 118-radius*.8, "ffffff", "dbfcff"), w)
    c.raise_face(arc(72, 105, 10.5), down(95, 116, "c5fff7", "36ffdc"),
                 "12beca", 1.8)


def ipconfig(c):
    face = c.shell(("89f2d1", "30c7bc", "11909f"), "046776", "41e7da84")
    p = c.paint
    # An eight-contact plug on a short length of ribbed blue cable.
    with c.layer(face, x=75, y=68, angle=30):
        p(rect(-15, 17, 30, 93), linear(-15, 0, 15, 0, "173eb7", "408aff", "173abd"))
        p(line((-7, 41), (-7, 99)), "80e8ff60", 3)
        boot = rect(-24, 6, 48, 45, 12)
        c.raise_face(boot, linear(-24, 0, 24, 0, "2152d5", "5792ff", "2638bb"),
                     "173599", 2)
        for y in (32, 40):
            p(line((-17, y), (17, y)), "1c3aab92", 4)
            p(line((-17, y+2), (17, y+2)), "97d6ff87", 1.3)
        plug = rect(-34, -44, 68, 67, 11)
        c.raise_face(plug, down(-44, 23, "ffffff", "e6f9ff", "a1d8f5"), "629dca", 3)
        p(rect(-28, -38, 56, 29, 5), down(-38, -9, "223c76", "37649a"))
        for x in range(-21, 22, 6):
            p(rect(x-2, -34, 4, 21, 1.6), down(-34, -13, "ffe699", "ffae42", "fff3b9"))
        p(rect(-26, -3, 52, 18, 5), down(-3, 15, "75afd3", "eafcff"))
        c.raise_face(rect(-10, -2, 20, 28, 5), down(-2, 26, "f7ffff", "b6dbed"),
                     "618fcb", 1.6)
        p(line((-5, 15), (5, 15)), "6396c9", 2.3)
    with c.layer(face):
        p(face, down(112, 134, "b3ebff00", "b3ebff4d"), 3)


def disk_utility(c):
    p = c.paint
    case = rect(15, 7, 114, 127, 24, .65)
    c.raise_face(case, linear(19, 8, 105, 132, "ffffff", "b6c9e5", "e6f3ff", "8396bb"),
                 "4c6189", 2.3)
    well = rect(21, 13, 102, 101, 22, .65)
    p(well, down(13, 114, "40517a", "233358", "46537e"))
    p(well, down(13, 114, "465582", "ffffff"), 1.6)
    platter = arc(69, 61, 44)
    c.raise_face(platter, linear(39, 27, 89, 103, "a6e9ff", "617bd8", "9b99f4", "bdf7fd"),
                 "111737", 1.7)
    with c.layer(platter, x=69, y=61):
        # Paired highlights and split spectra on the polished platter.
        for angle, color in ((36, "edfaffd9"), (-12, "6e63dd9c"), (91, "56fbebcb"),
                             (123, "ffadefac"), (138, "fff5d0a8")):
            for offset in (0, 180):
                with c.layer(angle=angle+offset):
                    fan = shape((0, 0), (49, -19), (49, 19))
                    p(fan, linear(0, -15, 0, 15, color[:6]+"00", color, color[:6]+"00"))
        for r in (23, 33, 37, 39):
            p(arc(0, 0, r), "ffffff4d", 1)
    p(arc(69, 61, 16), "415080")
    c.raise_face(arc(69, 61, 12), down(49, 73, "ffffff", "9aafda"), "263b6a", 1.6)
    p(arc(69, 61, 5), down(56, 66, "20294f", "697eb2"))
    arm = shape((50, 89), (51, 84, 59, 80, 64, 80), (108, 85),
                (122, 87, 123, 108, 107, 108), (90, 108, 73, 94, 62, 92))
    c.raise_face(arm, linear(83, 81, 79, 106, "f5fbff", "abbde4", "7d95c5"),
                 "536891", 2, "070e3ea0")
    p(line((68, 86), (91, 94)), "54699c", 3.3)
    p(arc(106, 96, 9), "283863")
    p(arc(106, 96, 6), down(90, 102, "fff09d", "ff9548"))
    for x in (32, 112):
        p(arc(x, 25, 3.8), down(21, 29, "d4eaff", "7285b6"))
        p(line((x-1.5, 26.5), (x+1.5, 23.5)), "384369", 1.7)
    p(rect(34, 119, 76, 9, 4.5), down(119, 128, "1e2e55", "506395"))
    p(line((88, 123.5), (102, 123.5)), "6affdb", 4)


def feeds(c):
    p = c.paint
    # A folded news sheet: the clipped silhouette leaves a readable dog-ear.
    paper = shape((9, 45), (9, 17, 18, 8, 46, 8), (98, 8),
                  (126, 8, 135, 17, 135, 45), (135, 84),
                  (135, 91, 134, 94, 128, 100), (100, 128),
                  (95, 133, 91, 134, 84, 134), (46, 134),
                  (18, 134, 9, 125, 9, 97))
    c.raise_face(paper, linear(34, 8, 107, 127, "ffbe54", "ff7329", "e9324b"),
                 "b32c41", 2.4)
    with c.layer(paper):
        c.light(32, 24, 90, "fff7a369")
        c.light(103, 125, 67, "d8136d9c")
        p(shape((0, 0), (138, 0), (0, 100)), "ffffff0c")
    for r in (74, 43):
        wave = arc(37, 105, r, -88, -2)
        c.shadow(wave, "c22e226e", 2.7, 3, 15)
        with c.layer(y=2.3):
            p(wave, "ffc37b", 15)
        p(wave, down(29, 106, "ffffff", "fff9e0"), 15)
    c.raise_face(arc(41, 101, 11), down(90, 112, "ffffff", "fff3da"), "ffc37b")
    fold = shape((93, 132), (99, 125, 95, 116, 98, 109),
                 (104, 93, 124, 101, 134, 92), (132, 97, 130, 99, 126, 103),
                 (104, 125), (100, 129, 96, 131, 93, 132))
    with c.layer(paper):
        c.shadow(fold, "851a426e", 3, -2)
        p(fold, linear(102, 100, 116, 115, "fffbd6", "ffce7c", "ff9666"))
        p(fold, "fff7cf91", 1.2)


def merge_tiles(c):
    c.shell(("9565f7", "7536d2", "451784"), "2d1663", "d6398f90")
    p = c.paint
    with c.layer(x=52, y=54, angle=-9):
        tile = rect(-35, -35, 70, 70, 16, .65)
        c.raise_face(tile, down(-35, 35, "ffeb9b", "ffb54b", "ff805b"),
                     "c94b4a", 3, "2304438e")
        # The score tiles use drawn contours, not a font.
        two = line((-18, -10), (-15, -25, 9, -25, 9, -11),
                   (9, -1, -17, 6, -17, 16), (11, 16))
        p(two, "a63d38", 8.5)
    with c.layer(x=91, y=90, angle=9):
        tile = rect(-35, -35, 70, 70, 16, .65)
        c.raise_face(tile, down(-35, 35, "ff9979", "ff5261", "e72768"),
                     "ab1456", 3, "3e043796")
        p(line((8, 19), (8, -19), (-14, 6), (17, 6)), "fff9dd", 8)
    with c.layer(x=111, y=32, angle=12):
        p(shape((0, -13), (2, -3, 4, -2, 12, 0), (4, 2, 2, 3, 0, 13),
                (-2, 3, -4, 2, -12, 0), (-4, -2, -2, -3, 0, -13)), "fff3b0")


def snake(c):
    face = c.shell(("10897e", "065254", "113755"), "082d4c", "13817592")
    p = c.paint
    with c.layer(face):
        for row in range(6):
            for col in range(6):
                if (row+col) % 2:
                    p(rect(6+22*col, 5+22*row, 22, 22), "23ff990e")
    body = shape((67, 27), (42, 27), (9, 27, 10, 84, 44, 84), (89, 84),
                 (103, 84, 103, 101, 89, 101), (66, 101),
                 (47, 101, 42, 112, 29, 106), (35, 125, 63, 122, 89, 122),
                 (132, 122, 134, 62, 89, 62), (46, 62),
                 (34, 62, 34, 49, 46, 49), (67, 49))
    c.raise_face(body, linear(37, 25, 96, 125, "ebfc5a", "aee634", "27d579"),
                 "209a58", 2.5, "09203f9f")
    with c.layer(body):
        for x, y, angle in ((27, 52, -23), (52, 75, 12), (83, 75, -10), (109, 100, 21)):
            with c.layer(x=x, y=y, angle=angle):
                p(arc(0, -4, 5), "02875c4f")
                p(arc(6, 3, 2.5), "02875c4f")
        p(line((47, 67), (87, 67), (105, 67, 112, 76, 113, 87)), "f5ffb571", 3)
        p(line((49, 110), (59, 105, 65, 106, 87, 106)), "f5ffb584", 3)
    head = rect(45, 21, 37, 34, 15, .64)
    c.raise_face(head, down(21, 55, "eaff71", "98ec2c"), "4ab937", 2)
    for y in (29, 47):
        p(arc(68, y, 6.6), "ffffef")
        p(arc(70, y, 4.2), "142941")
        p(arc(71, y-2, 1.4), "ffffff")
    p(line((82, 38), (88, 38), (92, 35)), "ff7a72", 2.6)
    p(line((88, 38), (92, 41)), "ff7a72", 2.6)
    fruit = shape((110, 30), (95, 25, 92, 39, 100, 50), (105, 57, 108, 53, 111, 53),
                  (116, 53, 119, 57, 124, 45), (130, 30, 120, 26, 110, 30))
    p(shape((110, 30), (109, 22, 114, 19, 122, 19), (121, 27, 115, 29, 110, 30)), "aeff60")
    c.raise_face(fruit, down(29, 54, "ff9a61", "ff3d46", "e91b45"), "aa243f", 1.6)
    p(arc(105, 37, 4, 180, 264), "fff1ceb6", 2.5)


def minesweeper(c):
    face = c.shell(("a7c5ff", "7688d4", "494f9f"), "33336a", "c18af694")
    p = c.paint
    with c.layer(face):
        for x in (17, 55, 93):
            for y in (16, 54, 92):
                c.raise_face(rect(x, y, 34, 34, 9), down(y, y+34, "effaff", "bbc7f8"),
                             "8293d9", 1.6, "14196540", .9)
    p(line((32, 28), (32, 74)), "29315a", 5)
    flag = shape((30, 24), (45, 18, 55, 36, 74, 29), (65, 55, 48, 41, 30, 49))
    c.raise_face(flag, linear(30, 28, 70, 41, "ff6849", "ec1651", "ff3938"),
                 "be1749", 1.5)
    with c.layer(x=80, y=78):
        c.shadow(arc(0, 0, 36), "160e479d", 5, 6)
        for i in range(8):
            with c.layer(angle=i*45):
                p(rect(-6, -47, 12, 19, 4), linear(-6, 0, 6, 0, "1a234f", "626b9a", "111637"))
                p(rect(-7, -47, 14, 5, 2.5), down(-47, -42, "7584af", "1f2750"))
        globe = arc(0, 0, 34)
        p(globe, radial(-13, -19, 55, "667eab", "283561", "101530", "333675"))
        p(globe, down(-34, 34, "edf8ff8a", "7d88d735"), 1.2)
        p(arc(0, 0, 27, 209, 255), "deffff87", 3.2)
        p(arc(2, 2, 15), down(-13, 17, "101432", "8695cc"))
        c.light(2, 2, 24, "ff2e5a5e")
        p(arc(2, 2, 11), radial(-1, -3, 15, "ffdb7f", "ff444b", "dc1448"))
        p(arc(-1, -2, 3.6), "ffeba9ac")


# The first seven are the default dock, in display order.
APPS = (
    ("applications", "Applications", applications),
    ("settings", "Settings", settings),
    ("filemanager", "Files", files),
    ("terminal", "Terminal", terminal),
    ("calculator", "Calculator", calculator),
    ("editor", "Editor", editor),
    ("gui-installer", "Install LoricaOS", installer),
    ("disk-utility", "Disk Utility", disk_utility),
    ("calendar", "Calendar", calendar),
    ("run", "Run", run),
    ("imageviewer", "Images", images),
    ("tunes", "Tunes", tunes),
    ("video", "Video", video),
    ("feeds", "Feeds", feeds),
    ("sysmon", "System Monitor", monitor),
    ("netman", "Network Manager", network),
    ("ipconfig", "IPv4 Preferences", ipconfig),
    ("2048", "2048", merge_tiles),
    ("snake", "Snake", snake),
    ("minesweeper", "Minesweeper", minesweeper),
)


def proof_sheet(directory, output):
    """Review the actual exported files, not the drawing surfaces."""
    sheet = Image.new("RGB", (1120, 1260), "#171925")
    pen = ImageDraw.Draw(sheet)
    font = Path(__file__).resolve().parents[1] / "assets/LoricaSans-Regular.ttf"

    def text(x, y, s, size, color, anchor="ls"):
        pen.text((x, y), s, font=ImageFont.truetype(str(font), size), fill=color, anchor=anchor)

    def stamp(img, x, y, size):
        tile = img.resize((size, size), Image.Resampling.BOX)
        sheet.paste(tile, (x - size//2, y), tile)

    text(60, 75, "Afterglow", 46, "#ffffff")
    text(1060, 73, "LoricaOS    /    Desktop icons    /    144 px", 18, "#bdc3de", "rs")
    pen.line((60, 101, 1060, 101), fill="#393c51")
    pen.rectangle((0, 885, 1120, 1260), fill="#eff1fa")
    text(60, 926, "Launcher    /    72 px", 18, "#3e4261")
    pen.rectangle((0, 1138, 559, 1260), fill="#161821")
    pen.rectangle((560, 1138, 1120, 1260), fill="#ffffff")
    for x, color in ((0, "#bdc3de"), (560, "#3e4261")):
        text(x+60, 1174, "Dock    /    48 px", 17, color)
    for i, (app, name, _) in enumerate(APPS):
        with Image.open(directory / app / "icon.png") as img:
            x, y = 144 + 208*(i % 5), 121 + 186*(i // 5)
            stamp(img, x, y, SIZE)
            text(x, y+166, name, 17, "#e1e5fd", "ms")
            stamp(img, 92 + 104*(i % 10), 946 + 94*(i // 10), 72)
            if i < 7:
                for left in (0, 560):
                    stamp(img, left+100+i*60, 1189, 48)
    sheet.save(output)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("directory", type=Path, help="output apps directory")
    cli.add_argument("--sheet", type=Path, help="optional contact sheet PNG")
    args = cli.parse_args()
    for app, _, render in APPS:
        canvas = Canvas()
        render(canvas)
        folder = args.directory / app
        folder.mkdir(parents=True, exist_ok=True)
        canvas.image().save(folder / "icon.png", compress_level=9)
    if args.sheet:
        proof_sheet(args.directory, args.sheet)


if __name__ == "__main__":
    main()
