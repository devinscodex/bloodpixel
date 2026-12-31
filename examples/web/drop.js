// The same drawing as the other examples, on a canvas.
export function draw(wasm) {
  const W = 128, n = W * W * 4;
  const px = wasm.blood_alloc(n, 16) >>> 0;
  if (!px) throw new Error("out of memory");
  wasm.bpx_clear(px, n);
  wasm.bpx_line(px, n, W, 64, 64, 64, 64, 120, 0x6E0A14FF);
  wasm.bpx_line(px, n, W, 64, 64, 36, 44, 8, 0xE8DCC8FF);
  wasm.bpx_line(px, n, W, 64, 64, 104, 40, 5, 0xE8DCC8FF);
  wasm.bpx_straighten(px, n);
  return new Uint8ClampedArray(wasm.memory.buffer, px, n);
}

if (globalThis.document) {
  const { instance } = await WebAssembly.instantiateStreaming(fetch("../../dist/bpx.wasm"), {});
  instance.exports.__wasm_call_ctors?.();
  document.getElementById("drop").getContext("2d").putImageData(new ImageData(draw(instance.exports), 128, 128), 0, 0);
}
