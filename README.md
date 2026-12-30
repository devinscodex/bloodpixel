# bpx

Our UI framework in Blood ("Bloodpixel"), for desktop and web.

- `bpx/`: the framework. Software renderer (anti-aliased lines and discs, scaled
  and turned images, into a premultiplied RGBA buffer, no allocation) and one
  borderless per-pixel-alpha window on Windows.
- `clock/`: the first application, a clock over ClocX styles, with a web page
  (WebAssembly into a canvas; text and layout in HTML and CSS).

Not there yet: desktop text, widgets, pointer events, Linux.

Run: `bloodclock.exe [styles folder]`. Drag to move, right-click for the menu. Settings,
`favorites.txt` and the error log are in `%APPDATA%/bpx`.

Build: `./build.sh [windows output folder]`. Serve `clock/web/` over HTTP.
