#!/bin/sh
# Time the same line (440x440, 8 px wide, corner to corner) in each language.
# Prints nanoseconds per call and a hash of one call's pixels; equal hashes mean
# equal pixels. Needs Blood, gcc, clang, rustc, python3.
set -e
cd "$(dirname "$0")/../.."
B=${BLOOD:-$HOME/.local/blood-toolchain/blood}
RUSTC=${RUSTC:-$(command -v rustc || echo "$HOME/.cargo/bin/rustc")}
mkdir -p dist
"$B" build bpx --release --emit cdylib --emit-header dist/bpx.h -o dist/libbpx.so >/dev/null
(cd bench/lines/blood && "$B" build box --release --emit cdylib -o ../../../dist/libbox.so >/dev/null)
export LD_LIBRARY_PATH="$PWD/dist"
for cc in gcc clang; do
    "$cc" -O3 -march=native -ffp-contract=off bench/lines/line.c bench/lines/line.s -L dist -lbpx -lbox -lm -o "dist/line-$cc"
done
"$RUSTC" -C opt-level=3 -C target-cpu=native -C codegen-units=1 bench/lines/line.rs -o dist/line-rust
echo "blood   $(dist/line-gcc blood)"
echo "c-gcc   $(dist/line-gcc c)"
echo "c-clang $(dist/line-clang c)"
echo "rust    $(dist/line-rust)"
echo "asm     $(dist/line-gcc asm)"
echo "bpx     $(dist/line-gcc bpx)"   # the library itself, with the empty pixels skipped
echo "python  $(python3 bench/lines/line.py)"
