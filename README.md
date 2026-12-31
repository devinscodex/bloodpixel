# bpx

Bloodpixel: a small software-rendered UI engine written in
[Blood](https://github.com/anomalyco/blood), for desktop and web. It draws into a
buffer you own and puts that buffer on screen. No GPU, no allocation while drawing.

## Layout

| Path | What it is |
|---|---|
| `bpx/bpx.blood` | the renderer: pure functions over a pixel buffer, any target |
| `bpx/window.blood`, `bpx/win.c` | the Windows window behind them |
| `clock/` | first application: a clock over ClocX styles, desktop and web |

## Drawing

A buffer is premultiplied RGBA, four bytes a pixel, rows from the top, `w` pixels
wide; the height follows from its length. Coordinates are `f32` pixels. Every
call clips to the buffer. Images you pass in are straight (not premultiplied) alpha.

| Call | Draws |
|---|---|
| `clear(mut out)` | transparent black everywhere |
| `line(mut out, w, x0, y0, x1, y1, width, ink)` | anti-aliased line with round ends; equal ends give a disc |
| `image(mut out, w, src, sw, sh, cx, cy, k, angle)` | image centred on a point, scaled by `k`, turned clockwise (radians) |
| `sprite(mut out, w, src, sw, sh, ax, ay, cx, cy, k, angle)` | the same about a pivot `(ax, ay)` in the image |
| `sprite_bounds(sw, sh, ax, ay, cx, cy, k, angle)` | the area that `sprite` covers, for partial redraws |

## Window (Windows)

One borderless, per-pixel-alpha window per process, dragged from anywhere.
`bpx.Window` provides `open`, `present` (whole buffer in, changed rectangle
shown), `wait` (sleeps; returns 0 on time out, else `CLOSE`, `MOVED` or `MENU`
for a right click), `position`, `topmost`, `handle`, `now_ms` and `log_to`.
Fully transparent pixels let clicks through.

## Write a program

Add a folder beside `clock/`, list it in `workspace.blood`, and give it a
`package.blood`:

```blood
Package {
    name: "dot"
    version: "0.1.0"
    entry: "dot.main"
    deps: [ Dep { name: "bpx", allow_ffi: true } ]
}
```

`dot/main.blood`:

```blood
namespace dot

pub fn main() {
    provide { bpx.Window } {
        run()
    }
}

fn run() needs { bpx.Window } {
    let face: Vec<u8> = std.Vec.filled(200u64 * 200u64 * 4u64, 0u8)
    bpx.line(mut face, 200u64, 100.0, 100.0, 100.0, 100.0, 160.0, bpx.Color { r: 180u8, g: 0u8, b: 30u8 })
    if bpx.Window.open(200u32, 200u32, 100i32, 100i32) == 0u32 { return }
    bpx.Window.present(face.view_of(), 0u32, 0u32, 200u32, 200u32)
    while bpx.Window.wait(1000u32) != bpx.CLOSE {}
}
```

Right click returns `MENU`; close with Alt+F4. On Windows: `blood build dot.main --release`.

## Build and check

```sh
blood test          # includes an exact-pixel test of the renderer
blood bench bpx     # timings below
./build.sh [/mnt/c/...]   # tests, web build, and from WSL the Windows clock
```

`build.sh` needs `wasm-ld`; the Windows build needs Blood, LLVM and Visual Studio
Build Tools on Windows. Built with Blood 0.0.27. Serve `clock/web/` over HTTP for
the web clock.

Clock: run `bloodclock.exe [styles folder]`, drag to move, right-click for the
menu. Settings, `favorites.txt` and the error log are in `%APPDATA%/bpx`. A `styles.txt` there names another styles folder.

## Speed

Median on one desktop core, release build, 440x440 buffer:

| Draw | Time |
|---|---|
| clear | 3 us |
| 8 px diagonal line | 0.28 ms |
| 150x12 sprite, scaled and turned | 0.08 ms |
| 314x314 image scaled to cover the buffer | 4 ms |

Large scaled images are the expensive case: draw them once into a base buffer and
copy it, as the clock does.

## Not there yet

Desktop text, widgets, pointer and keyboard events, resizable windows, Linux.

## The clock on Windows

Right-click: **Faces** (favorites first), **Favorite this face**, **Calendar**, **Alarms**, **Weather location**.
Scroll over the clock or drag its rim to resize.

- Calendar: arrows or wheel step months, click the title for the year, double-click a day for an alarm on it.
- Alarms are lines of `%APPDATA%\bpx\alarms.txt` (`once 2027-01-02 14:00 text`, `daily 07:30 text`); they ring
  only while the clock runs, and a one-time alarm missed while it was closed rings at the next start.
- Weather is off until switched on. It asks https://wttr.in through Windows' `curl.exe` every 30 minutes, for
  the place in `weather.txt` or, when empty, the one your internet address suggests.
