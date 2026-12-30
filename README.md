# px

Small software-rendered UI engine in Blood, for desktop and web.

- `px.blood`: anti-aliased lines and discs, scaled and rotated images, into a
  caller's premultiplied RGBA buffer. No allocation.
- `win.c`, `desktop.blood`: Windows layered window; drag to move, right-click to close.
- `web.blood`, `web/index.html`: WebAssembly into a canvas; text and layout are HTML and CSS.

First user: a clock over a ClocX PNG dial (`px.exe [dial.png]`, default arne167).
Not there yet: text, widgets, pointer events, Linux.

Build: `./build.sh [windows output folder]`. Serve `web/` over HTTP to try it.
