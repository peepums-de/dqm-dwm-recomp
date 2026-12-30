# shot.sh TAG "styles" "positions" [exe] : 3 at once
cd "$(dirname "$0")/../../.."; T=$1; mkdir -p local/w/$T; EXE=${4:-build-win/dwm-thor.exe}; j=0
for n in $2; do for k in $3; do
 ( mkdir -p local/w/db$j; SDL_AUDIO_DRIVER=dummy timeout 90 $EXE local/dwm.gbc --no-resume --data local/w/db$j --state local/w/st/${n}_$k.state --diorama --size 1280x720 --shot 60:local/w/$T/${n}_$k.png >local/w/$T/${n}_$k.txt 2>&1 ) &
 j=$(((j+1)%3)); [ $j = 0 ] && wait
done; done; wait
