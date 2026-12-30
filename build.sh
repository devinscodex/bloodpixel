#!/bin/sh
# web/px.wasm, and from WSL the Windows px.exe when an output folder is given:
#   ./build.sh [/mnt/c/...]
# Needs Blood and wasm-ld; for Windows also Blood, LLVM and VS Build Tools there.
set -e
cd "$(dirname "$0")"
B=${BLOOD:-$HOME/.local/blood-toolchain/blood}
"$B" test
"$B" build px --target wasm32-unknown-unknown --emit cdylib -o web/px.wasm
[ -n "$1" ] || exit 0
win=/mnt/c/Users/$(cd /mnt/c && cmd.exe /c 'echo %USERNAME%' | tr -d '\r')
editbin=$(ls "/mnt/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC"/*/bin/Hostx64/x64/editbin.exe | tail -1)
mkdir -p "$win/px-build" "$1"
cp ./*.blood package.lock win.c "$win/px-build/"
(cd "$win/px-build" && "$win/AppData/Local/Programs/Blood/bin/blood.exe" build px.main --release -o px.exe)
cp "$win/px-build/px.exe" "$1/"
(cd "$1" && "$editbin" /nologo /SUBSYSTEM:WINDOWS px.exe)
