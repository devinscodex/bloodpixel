#!/usr/bin/env python3
# Draws the app icon, a drop of blood that tells 10:09, and writes
# assets/bloodclock.{svg,png,ico}. Needs Pillow; run only to change the art.
import math
import pathlib

from PIL import Image, ImageDraw

out = pathlib.Path(__file__).resolve().parent.parent / "assets"
out.mkdir(exist_ok=True)

# On a 256 grid: the drop's bulb, its point, and the dial's middle.
cx, cy, r, tip = 128.0, 156.0, 88.0, 8.0
side = math.acos(r / (cy - tip))  # where the straight flanks touch the bulb
left = (cx - r * math.sin(side), cy - r * math.cos(side))
right = (cx + r * math.sin(side), left[1])

EDGE, BLOOD, DEEP, BONE, SHINE = "#14070a", "#b3121f", "#7a0b15", "#f1e6d2", "#ffffff"


def hand(hours, length):
    a = hours / 12 * 2 * math.pi
    return (cx + length * math.sin(a), cy - length * math.cos(a))


hands = [(hand(10 + 9 / 60, 46), 17), (hand(9 / 5, 66), 12)]
ticks = [(hand(h, 70), hand(h, 80)) for h in (3, 6, 9)]


def render(size, detail):
    s = 4 * size / 256
    im = Image.new("RGBA", (4 * size, 4 * size))
    d = ImageDraw.Draw(im)

    def p(q):
        return (q[0] * s, q[1] * s)

    def disc(q, rad, fill):
        d.ellipse([p((q[0] - rad, q[1] - rad)), p((q[0] + rad, q[1] + rad))], fill=fill)

    def stroke(a, b, width, fill):
        d.line([p(a), p(b)], fill=fill, width=max(1, round(width * s)))
        disc(a, width / 2, fill)
        disc(b, width / 2, fill)

    def drop(grow, fill):
        disc((cx, cy), r + grow, fill)
        d.polygon([p((cx, tip - grow * 1.6)), p((right[0] + grow, right[1] - grow * 0.4)), p((cx, cy)),
                   p((left[0] - grow, left[1] - grow * 0.4))], fill=fill)

    drop(6, EDGE)
    drop(0, BLOOD)
    disc((cx, cy), r - 10, DEEP)
    if detail:
        for a, b in ticks:
            stroke(a, b, 7, BONE)
        d.arc([p((cx - r + 12, cy - r + 12)), p((cx + r - 12, cy + r - 12))], 190, 235, fill=SHINE, width=round(7 * s))
    for end, width in hands:
        stroke((cx, cy), end, width if detail else width * 1.6, BONE)
    disc((cx, cy), 13 if detail else 20, BONE)
    disc((cx, cy), 5 if detail else 0, BLOOD)
    return im.resize((size, size), Image.LANCZOS)


sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
art = [render(n, n >= 32) for n in sizes]
art[-1].save(out / "bloodclock.png", optimize=True)
art[-1].save(out / "bloodclock.ico", sizes=[(n, n) for n in sizes], append_images=art[:-1])


def pt(q):
    return f"{q[0]:.1f},{q[1]:.1f}"


svg = [
    '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">',
    f'<path d="M{cx},{tip} L{pt(right)} A{r},{r} 0 1 1 {pt(left)} Z" fill="{BLOOD}" stroke="{EDGE}" stroke-width="8"/>',
    f'<circle cx="{cx}" cy="{cy}" r="{r - 10}" fill="{DEEP}"/>',
    *(f'<path d="M{pt(a)} L{pt(b)}" stroke="{BONE}" stroke-width="7" stroke-linecap="round"/>' for a, b in ticks),
    *(f'<path d="M{cx},{cy} L{pt(end)}" stroke="{BONE}" stroke-width="{w}" stroke-linecap="round"/>' for end, w in hands),
    f'<circle cx="{cx}" cy="{cy}" r="13" fill="{BONE}"/><circle cx="{cx}" cy="{cy}" r="5" fill="{BLOOD}"/>',
    "</svg>",
]
(out / "bloodclock.svg").write_text("\n".join(svg) + "\n")
