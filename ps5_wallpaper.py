"""Procedural phone backgrounds for Digamma's square FruitBasket textures.

SPDX-License-Identifier: GPL-3.0-or-later
"""

from math import hypot, sin, sqrt
from random import Random

from PIL import Image, ImageDraw


SIZE = (128, 128)


def _rgb(value):
    return (value >> 16, (value >> 8) & 255, value & 255)


def _unit(value):
    return max(0, min(1, value))


def _mix(a, b, amount):
    return tuple(round(u + (v - u) * amount) for u, v in zip(a, b))


def _glass(dark):
    # The folds follow pc/surfaces.h. Thicken the specular edges slightly
    # so they survive the small texture and BC7 compression.
    # The thin highlights span only a fraction of a compressed texel.
    image = Image.new("RGB", (SIZE[0] * 2, SIZE[1] * 3))
    pixels = image.load()
    base, glow, shade = map(_rgb, (0x050611, 0x221949, 0x050611) if dark else
                            (0x081942, 0x147cc2, 0x051636))
    palette = (
        (142, 0x423393, 0xab99ff), (80, 0x173d87, 0x67deff),
        (180, 0x30205f, 0x9981fc), (226, 0x104870, 0x59d5ff),
        (169, 0x242e74, 0x789fff), (172, 0x382979, 0x9b87ff),
    ) if dark else (
        (125, 0x64e4f7, 0x14409c), (63, 0x288ef5, 0x0b2371),
        (175, 0x2b85ed, 0x0c2551), (224, 0x35dfd2, 0x163eaf),
        (161, 0x2d71cc, 0x0e65a3), (166, 0x4978f0, 0x1d356d),
    )
    waves = [(width, _rgb(body), _rgb(edge)) for width, body, edge in palette]
    for i in range(image.width):
        x = (i + .5) * 432 / image.width
        arc = 204 - .35*x - .0027*(x-245)**2 + .000014*(x-245)**3
        crest = 352 + 95*sin(x*.007+.2) - .39*x
        swell = 594 - .36*x - 129*sin(x*.0064-.8)
        for j in range(image.height):
            y = (j + .5) * 768 / image.height
            c = _mix(base, glow, _unit(1 - ((x-398)/240)**2 - ((y-23)/210)**2))
            distances = (arc-y, arc+28+.0009*(x-392)**2-y, y-crest, y-swell,
                         y-swell-52-(x-100)*.13, 774-.34*x-y)
            for d, (width, body, edge) in zip(distances, waves):
                if abs(d) >= width:
                    continue
                k = _unit(1 - abs(d) * (3.2 if dark and d < 0 else 1) / width)
                c = _mix(c, body if dark or d >= 0 else edge, .88*k*k)
                c = _mix(c, edge if dark else (225, 251, 255), .70/(1+d*d*.065))
            dim = .78*_unit((314-x)/144)*_unit((175-y)/48) + .62*_unit((y-554)/108)
            pixels[i, j] = _mix(c, shade, dim)
    return image.resize(SIZE, Image.Resampling.LANCZOS)


# Draw at the phone's logical aspect ratio before resampling. Otherwise the
# full-screen stretch would squash the palms and turn the moon into an oval.
def _palm(draw, x, y, lean, size, color, seed):
    rng = Random(seed)
    bend = .5 * lean + rng.uniform(-.2, .2) * size
    trunk = []
    for i in range(31):
        t = i / 30
        u = x + lean*t + bend*t*(1-t)
        trunk.append((u, y + (770-y)*t, size*(.024+.02*t+.013*t**8)))
    draw.polygon([(u-r, v) for u, v, r in trunk] +
                 [(u+r, v) for u, v, r in reversed(trunk)], fill=color)

    # Each frond follows a quadratic arc with alternating tapered leaflets.
    for sign in (-1, 1):
        for cx, cy, ex, ey in ((.06,-.43,.23,-.63), (.23,-.73,.72,-.39),
                               (.61,-.55,.99,-.02), (.63,-.18,.81,.41),
                               (.34,-.02,.28,.61)):
            span = size * rng.uniform(.87, 1.08)
            cx, cy = sign*span*cx, span*(cy+rng.uniform(-.09,.09))
            ex, ey = sign*span*ex, span*(ey+rng.uniform(-.12,.12))
            prev = (x, y)
            for i in range(1, 17):
                t = i / 16
                u = x + t*(2*(1-t)*cx+t*ex)
                v = y + t*(2*(1-t)*cy+t*ey)
                draw.line([prev, (u, v)], fill=color, width=max(1, round(size*.036*(1-t))))
                dx, dy = u-prev[0], v-prev[1]
                length = max(.001, hypot(dx, dy))
                dx, dy = dx/length, dy/length
                for side in (-.62, 1):
                    reach = span * sqrt(4*t*(1-t)) * rng.uniform(.12,.23)
                    along, across = (.34+.49*t)*reach, sign*side*reach
                    tip = (u+along*dx-across*dy, v+along*dy+across*dx+.22*reach)
                    draw.polygon([prev, (u, v), tip], fill=color)
                prev = u, v


# Sky stops, glow, sunlight, text shadow, near and distant palms, moon.
_SHORES = (
    (0x495db4,0x9f70b7,0xed819e,0xffb567,0xffd793,
     0xffad87,0xffe3ab,0x292451,0x492859,0x89517b,0),
    (0xaf3095,0xce3e9c,0xe34b99,0xf4548b,0xff7497,
     0xff8bb0,0xffedcb,0x680d60,0x8e206f,0xc03789,0),
    (0x091333,0x313268,0x503464,0x86445b,0x190f26,
     0x6d549b,0xff9656,0x050922,0x090a21,0x211937,0xffdda1),
    (0x1b072b,0x4c154d,0x61184b,0x8d1d54,0x190921,
     0xbb267c,0xff3986,0x0e0318,0x10041a,0x360c32,0xffc8e2),
)


def _coast(palette):
    *sky, glow, light, shade, near, far, moon = map(_rgb, palette)
    night = bool(palette[-1])
    image = Image.new("RGB", SIZE)
    pixels = image.load()
    for j in range(image.height):
        y = (j+.5)*768/image.height
        step = int(y/192)
        base = _mix(sky[step], sky[step+1], y/192-step)
        if night:
            base = _mix(base, light, .62*_unit(1-abs(y-630)/130)**2)
        for i in range(image.width):
            x = (i+.5)*432/image.width
            k = _unit(1 - ((x-310)/222)**2 - ((y-153)/170)**2)
            c = _mix(_mix(base, glow, .84*k*k), light, .48*k**4)
            c = _mix(c, shade, .53*_unit((325-x)/113)*_unit((171-y)/40))
            if night:
                c = _mix(c, moon, .28*_unit(1-hypot(x-228,y-37)/54)**2)
            pixels[i, j] = c
    image = image.resize((432, 768), Image.Resampling.BICUBIC)
    draw = ImageDraw.Draw(image)
    for args in ((266,135,125,51,far,14), (314,98,96,70,far,27),
                 (377,48,82,120,near,47), (34,584,-29,93,far,34),
                 (99,644,-26,53,near,71), (418,627,26,79,near,8)):
        _palm(draw, *args)
    if night:
        mask = Image.new("L", image.size)
        disc = ImageDraw.Draw(mask)
        disc.ellipse((211,20,245,54), fill=255)
        disc.ellipse((218,13,252,47), fill=0)
        for x, y in ((153,23), (185,52), (203,12), (259,58), (270,25),
                     (299,43), (360,131), (413,95), (209,112), (239,87)):
            disc.ellipse((x-2,y-2,x+2,y+2), fill=190)
        image.paste(moon, mask=mask)
    return image.resize(SIZE, Image.Resampling.LANCZOS)


def wallpaper(index):
    """Return an opaque 128-square RGBA background in the PC menu order."""
    if index in (0, 1):
        image = Image.new("RGB", SIZE, "#000000" if index else "#f2f2f7")
    elif index in (2, 3):
        image = _glass(index == 3)
    elif 4 <= index < 8:
        image = _coast(_SHORES[index-4])
    else:
        raise ValueError(f"Unknown Digamma menu style {index}")
    return image.convert("RGBA")
