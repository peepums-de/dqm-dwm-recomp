# page.sh "styles" "places" : local/page/floor_NN_K_{now,before,gb}.png
cd "$(dirname "$0")/../../.."; mkdir -p local/page local/w/dbp; B=${BASE_EXE:?the program from before the change}
for n in $1; do for k in $2; do S=local/w/st/${n}_$k.state; P=local/page/floor_${n}_$k
 [ -f ${P}_before.png ] || SDL_AUDIO_DRIVER=dummy timeout 40 $B local/dwm.gbc --no-resume --data local/w/dbp --state $S --diorama --size 1280x720 --shot 60:${P}_before.png >/dev/null 2>&1
 SDL_AUDIO_DRIVER=dummy timeout 40 build-win/dwm-thor.exe local/dwm.gbc --no-resume --data local/w/dbp --state $S --diorama --size 1280x720 --shot 60:${P}_now.png >/dev/null 2>&1
 [ -f ${P}_gb.png ] || timeout 40 build-win/dwm-headless.exe local/dwm.gbc --state-in $S --frames 61 --shot 60:${P}_gb.png >/dev/null 2>&1
done; done
