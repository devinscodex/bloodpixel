// rustc main.rs -L ../../dist -o drop && ./drop > drop.pam
use std::io::Write;

#[link(name = "bpx")]
extern "C" {
    fn bpx_clear(out: *mut u8, len: usize);
    fn bpx_line(out: *mut u8, len: usize, w: u32, x0: f32, y0: f32, x1: f32, y1: f32, width: f32, rgba: u32);
    fn bpx_straighten(out: *mut u8, len: usize);
}

const W: u32 = 128;

fn main() -> std::io::Result<()> {
    let mut px = vec![0u8; (W * W * 4) as usize];
    let (p, n) = (px.as_mut_ptr(), px.len());
    // SAFETY: `p` and `n` describe `px`, which outlives every call.
    unsafe {
        bpx_clear(p, n);
        bpx_line(p, n, W, 64.0, 64.0, 64.0, 64.0, 120.0, 0x6E0A14FF);
        bpx_line(p, n, W, 64.0, 64.0, 36.0, 44.0, 8.0, 0xE8DCC8FF);
        bpx_line(p, n, W, 64.0, 64.0, 104.0, 40.0, 5.0, 0xE8DCC8FF);
        bpx_straighten(p, n);
    }
    let mut out = std::io::stdout().lock();
    write!(out, "P7\nWIDTH {W}\nHEIGHT {W}\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n")?;
    out.write_all(&px)
}
