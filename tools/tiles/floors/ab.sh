# ab.sh "styles" K RUNS : build times of the old and the new program, turn about, one run at a time
cd "$(dirname "$0")/../../.."; mkdir -p local/w/ta local/w/tb local/w/dbt
for n in $1; do for r in $(seq $3); do
 for t in ta:local/w/base.exe tb:build-win/dwm-thor.exe; do SDL_AUDIO_DRIVER=dummy timeout 40 ${t#*:} local/dwm.gbc --no-resume --data local/w/dbt --state local/w/st/${n}_$2.state --diorama --size 1280x720 --shot 60:local/w/${t%%:*}/x.png > local/w/${t%%:*}/${n}_$r.txt 2>&1; done
done; done; python tools/tiles/floors/timing.py ta tb
