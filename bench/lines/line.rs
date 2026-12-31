//! The safe Rust port of bpx.line, with its own timer.
use std::hint::black_box;
use std::time::Instant;

fn mix(src: f32, under: u8, keep: f32) -> u8 {
    (src + under as f32 * keep + 0.5).min(255.0) as u8
}

fn clamp_to(v: f32, limit: usize) -> usize {
    v.max(0.0).min(limit as f32) as usize
}

#[allow(clippy::too_many_arguments)]
#[inline(never)]
fn line(out: &mut [u8], w: usize, x0: f32, y0: f32, x1: f32, y1: f32, width: f32, rgba: u32) {
    let h = out.len() / (w * 4);
    let half = width / 2.0;
    let pad = half + 1.0;
    let outer = (half + 0.5) * (half + 0.5);
    let inner = if half > 0.5 { (half - 0.5) * (half - 0.5) } else { -1.0 };
    let (vx, vy) = (x1 - x0, y1 - y0);
    let len2 = vx * vx + vy * vy;
    let [r, g, b, ink] = rgba.to_be_bytes().map(|c| c as f32);
    let (left, right) = (clamp_to(x0.min(x1) - pad, w), clamp_to(x0.max(x1) + pad + 1.0, w));
    let (top, bottom) = (clamp_to(y0.min(y1) - pad, h), clamp_to(y0.max(y1) + pad + 1.0, h));
    for y in top..bottom {
        let py = y as f32 + 0.5 - y0;
        let row = &mut out[y * w * 4..(y + 1) * w * 4];
        for x in left..right {
            let px = x as f32 + 0.5 - x0;
            let t = if len2 > 0.0 { ((px * vx + py * vy) / len2).max(0.0).min(1.0) } else { 0.0 };
            let (dx, dy) = (px - vx * t, py - vy * t);
            let d2 = dx * dx + dy * dy;
            if d2 >= outer {
                continue;
            }
            let cover = if d2 <= inner { 1.0 } else { (half + 0.5 - d2.sqrt()).min(1.0) };
            let a = cover * ink / 255.0;
            let keep = 1.0 - a;
            let p = &mut row[x * 4..x * 4 + 4];
            p[0] = mix(r * a, p[0], keep);
            p[1] = mix(g * a, p[1], keep);
            p[2] = mix(b * a, p[2], keep);
            p[3] = mix(a * 255.0, p[3], keep);
        }
    }
}

fn main() {
    const W: usize = 440;
    const CALLS: u32 = 2000;
    let mut px = vec![0u8; W * W * 4];
    let mut best = f64::MAX;
    for _ in 0..5 {
        px.fill(0);
        let start = Instant::now();
        for _ in 0..CALLS {
            line(black_box(&mut px), W, 20.0, 30.0, 420.0, 410.0, black_box(8.0), 0xE8DCC8C0);
        }
        best = best.min(start.elapsed().as_nanos() as f64 / CALLS as f64);
    }
    px.fill(0); // the check: one line on a clear buffer
    line(&mut px, W, 20.0, 30.0, 420.0, 410.0, 8.0, 0xE8DCC8C0);
    let hash = px.iter().fold(1469598103934665603u64, |h, &c| (h ^ c as u64).wrapping_mul(1099511628211));
    println!("{best:.0} {hash:016x}");
}
