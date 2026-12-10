#!/bin/bash
# vram_route.sh LABEL VRAM_MB BALLAST_MB MINUTES [extra perf_route args, e.g. --env BB_X=0]
# Small-card test: BB_VRAM_LIMIT_MB=VRAM_MB makes the game's budget/quality decisions those of that card,
# tools/vram_ballast.c holds BALLAST_MB of real video memory so the driver's budget and spilling are real.
# Output: <agent>/vram/LABEL (perf_route.py output) + ballast log.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"; REPO="$(cd "$HERE/../.." && pwd)"; AGENT="$(dirname "$REPO")"
LABEL=$1; VRAM=$2; BALLAST=$3; MIN=$4; shift 4
OUT="$AGENT/vram/$LABEL"; mkdir -p "$OUT"
EXE="$AGENT/tmp/vram_ballast.exe"
if [ ! -f "$EXE" ]; then
  PATH=/c/msys64/mingw64/bin:$PATH gcc -O2 -I/e/games/bbport/deps/vkheaders "$REPO/tools/vram_ballast.c" -o "$EXE" -lvulkan-1
fi
BPID=""
if [ "$BALLAST" != "0" ]; then
  "$EXE" "$BALLAST" $((MIN*60+900)) > "$OUT/ballast.log" 2>&1 &
  BPID=$!; sleep 4
fi
trap '[ -n "$BPID" ] && kill $BPID 2>/dev/null || true' EXIT
python "$REPO/tools/mp/perf_route.py" run --variant solo --minutes "$MIN" --vram "$VRAM" --out "$OUT" --root "$AGENT/vramroot" "$@" || true
python "$REPO/tools/mp/perf_route.py" report --variant solo --minutes "$MIN" --out "$OUT" > "$OUT/report.txt" || true
