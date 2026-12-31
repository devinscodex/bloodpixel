#!/bin/sh
# Build the library for this machine and the web, run every example and check
# that they draw the same bytes. Needs Blood, a C compiler, rustc, python3, node
# and wasm-ld (Rust ships one).
set -e
cd "$(dirname "$0")/.."
B=${BLOOD:-$HOME/.local/blood-toolchain/blood}
RUSTC=${RUSTC:-$(command -v rustc || echo "$HOME/.cargo/bin/rustc")}
if ! command -v wasm-ld >/dev/null && [ -z "$BLOOD_WASM_LD" ]; then
    BLOOD_WASM_LD=$(ls "$("$RUSTC" --print sysroot)"/lib/rustlib/*/bin/gcc-ld/wasm-ld | head -1)
    export BLOOD_WASM_LD
fi
mkdir -p dist
"$B" build bpx --emit cdylib --emit-header dist/bpx.h -o dist/libbpx.so
"$B" build bpx --target wasm32-unknown-unknown --emit cdylib -o dist/bpx.wasm
export LD_LIBRARY_PATH="$PWD/dist"
cc examples/c/main.c -I dist -L dist -lbpx -o dist/c && dist/c > dist/c.pam
cc examples/asm/drop.s -L dist -lbpx -o dist/asm && dist/asm > dist/asm.pam
"$RUSTC" examples/rust/main.rs -L dist -o dist/rust && dist/rust > dist/rust.pam
python3 examples/python/drop.py > dist/python.pam
node --input-type=module -e '
import fs from "node:fs";
import { draw } from "./examples/web/drop.js";
const { instance } = await WebAssembly.instantiate(fs.readFileSync("dist/bpx.wasm"), {});
instance.exports.__wasm_call_ctors?.();
const head = "P7\nWIDTH 128\nHEIGHT 128\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n";
fs.writeFileSync("dist/wasm.pam", Buffer.concat([Buffer.from(head), Buffer.from(draw(instance.exports))]));
'
for f in asm rust python wasm; do
    cmp dist/c.pam dist/$f.pam
    echo "$f matches C"
done
