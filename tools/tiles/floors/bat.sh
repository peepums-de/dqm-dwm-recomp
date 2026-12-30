# bat.sh TAG NN K ENEMIES [slot] : a forced battle on state NN_K, A over and over, B after it; a picture every 12 frames -> local/w/bat/TAG
cd "$(dirname "$0")/../../.."; O=local/w/bat/$1; mkdir -p $O local/w/dbb${5:-0}; E=$(($4-1)); P=""
for f in $(seq 90 30 690); do P="$P --press $f:a:5"; done
for f in $(seq 714 66 ${LAST:-1600}); do P="$P --press $f:b:5 --press $((f+22)):b:5 --press $((f+44)):a:5"; done   # (B says no to a recruit; 64 presses at most)
SDL_AUDIO_DRIVER=dummy timeout 100 ${EXE:-build-win/dwm-thor.exe} local/dwm.gbc --no-resume --data local/w/dbb${5:-0} --state local/w/st/$2_$3.state --diorama --size 640x360 \
 --poke 20:da02=$E --poke 20:da03=1 --poke 20:da04=0 --poke 20:da05=2 --poke 20:da06=0 --poke 20:da07=3 --poke 20:da08=0 --poke 20:c905=0 --poke 20:da09=1 --poke 20:c8eb=40 $P \
 --shot-every 12:$O/f --shot ${END:-1700}:$O/end.png > $O/log.txt 2>&1; echo "$1 exit $?"
