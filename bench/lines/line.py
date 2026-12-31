"""The pure Python port of bpx.line, with its own timer. No third-party packages."""
import math
import struct
import time

W, CALLS = 440, 3


def f32(v):
    """Round to single precision, so the output can match the others."""
    return struct.unpack("f", struct.pack("f", v))[0]


def line(out, w, x0, y0, x1, y1, width, rgba):
    h = len(out) // (w * 4)
    half = f32(width / 2)
    pad = f32(half + 1)
    outer = f32(f32(half + 0.5) * f32(half + 0.5))
    inner = f32(f32(half - 0.5) * f32(half - 0.5)) if half > 0.5 else -1.0
    vx, vy = f32(x1 - x0), f32(y1 - y0)
    len2 = f32(f32(vx * vx) + f32(vy * vy))
    r, g, b, ink = rgba.to_bytes(4, "big")

    def clamp_to(v, limit):
        return int(min(max(v, 0.0), limit))

    left, right = clamp_to(min(x0, x1) - pad, w), clamp_to(max(x0, x1) + pad + 1, w)
    top, bottom = clamp_to(min(y0, y1) - pad, h), clamp_to(max(y0, y1) + pad + 1, h)
    for y in range(top, bottom):
        py = f32(y + 0.5 - y0)
        for x in range(left, right):
            px = f32(x + 0.5 - x0)
            t = 0.0
            if len2 > 0:
                t = min(max(f32(f32(f32(px * vx) + f32(py * vy)) / len2), 0.0), 1.0)
            dx, dy = f32(px - f32(vx * t)), f32(py - f32(vy * t))
            d2 = f32(f32(dx * dx) + f32(dy * dy))
            if d2 >= outer:
                continue
            cover = 1.0 if d2 <= inner else min(f32(f32(half + 0.5) - f32(math.sqrt(d2))), 1.0)
            a = f32(f32(cover * ink) / 255)
            keep = f32(1 - a)
            o = (y * w + x) * 4
            for c, src in enumerate((f32(r * a), f32(g * a), f32(b * a), f32(a * 255))):
                out[o + c] = int(min(f32(f32(src + f32(out[o + c] * keep)) + 0.5), 255.0))


best = math.inf
for _ in range(1):
    px = bytearray(W * W * 4)
    start = time.perf_counter_ns()
    for _ in range(CALLS):
        line(px, W, 20.0, 30.0, 420.0, 410.0, 8.0, 0xE8DCC8C0)
    best = min(best, (time.perf_counter_ns() - start) / CALLS)
px = bytearray(W * W * 4)  # the check: one line on a clear buffer
line(px, W, 20.0, 30.0, 420.0, 410.0, 8.0, 0xE8DCC8C0)
digest = 1469598103934665603
for c in px:
    digest = ((digest ^ c) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
print(f"{best:.0f} {digest:016x}")
