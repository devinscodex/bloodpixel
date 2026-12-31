#!/bin/sh
# Canvas 2D against bpx.wasm in headless Edge (WSL). Prints nanoseconds per line.
set -e
cd "$(dirname "$0")/../.."
B=${BLOOD:-$HOME/.local/blood-toolchain/blood}
"$B" build bpx --release --target wasm32-unknown-unknown --emit cdylib -o dist/bpx.wasm >/dev/null
win=/mnt/c/Users/$(cd /mnt/c && /mnt/c/Windows/System32/cmd.exe /c 'echo %USERNAME%' | tr -d '\r')
dir=$win/AppData/Local/Temp/bpx-web
mkdir -p "$dir"
python3 -c 'import base64,sys; open(sys.argv[3],"w").write(open(sys.argv[1]).read().replace("__WASM__", base64.b64encode(open(sys.argv[2],"rb").read()).decode()))' bench/lines/web.html dist/bpx.wasm "$dir/web.html"
edge="/mnt/c/Program Files (x86)/Microsoft/Edge/Application/msedge.exe"
url="file:///$(wslpath -m "$dir/web.html")"
"$edge" --headless=new --user-data-dir="$(wslpath -w "$dir/profile")" --no-first-run --virtual-time-budget=120000 --dump-dom "$url" 2>/dev/null | tr -d '\r' | sed -n 's/.*<pre id="out">//; /^canvas2d\|^bpx-wasm\|^running/p' | sed 's/<\/pre>.*//'
