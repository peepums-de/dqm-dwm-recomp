cd "$(dirname "$0")/../../.."; mkdir -p local/w/st; export LAY=c1e4702c3a1548f88b97bb6304a2d5f0
P=${1:-"72 88"}; STY=${2:-"00 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d 0e 0f"}
for n in $STY; do
 S=local/cov/floor_${n}_0.state
 if [ ! -f local/w/d_$n.bin ]; then python tools/tiles/floors/at.py $S local/w/a.state 24 232 >/dev/null
 python - <<X
d=bytearray(open('local/w/a.state','rb').read());b=len(d)-65536;d[b+0xc88f]=0;open('local/w/a.state','wb').write(d)
X
 HEADLESS_TILES=local/w/d_$n.bin timeout 60 build-win/dwm-headless.exe local/dwm.gbc --state-in local/w/a.state --frames 20 --diorama-dump 15:local/w/last >/dev/null 2>&1; fi
 i=0
 while read p; do python tools/tiles/floors/at.py $S local/w/a.state $p local/w/d_$n.bin >/dev/null
  timeout 60 build-win/dwm-headless.exe local/dwm.gbc --state-in local/w/a.state --frames 200 --state-out local/w/st/${n}_$i.state >/dev/null 2>&1; i=$((i+1)); done < tools/tiles/floors/pos.txt
done
