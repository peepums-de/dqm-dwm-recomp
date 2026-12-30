#!/bin/sh
# Research (local): warp a field state to each fixed map (0..111) and dump its screens and tiles
# (HEADLESS_TILES) to local/tiles/map_XX.bin. usage: tools/tiles/harvest.sh STATE [FIRST LAST]
# It misses maps whose warp lands nowhere (the arena, 5d, in every review before 12-23): coverage.py dump makes those, and
# coverage.py check says what no one has looked at.
cd "$(dirname "$0")/../.."
S=$1
FIRST=${2:-0}
LAST=${3:-111}
mkdir -p local/tiles
for m in $(seq $FIRST $LAST); do
  hx=$(printf %02x $m)
  python local/diorama/warp.py $S local/tiles/warp.state $m 0 0x58 0x48
  HEADLESS_TILES=local/tiles/map_$hx.bin ./build-win/dwm-headless.exe local/dwm.gbc --state-in local/tiles/warp.state \
    --frames 400 --diorama-dump 390:local/tiles/last >/dev/null 2>&1
  [ -f local/tiles/map_$hx.bin ] && echo "map $hx ok" || echo "map $hx none"
done
