# DWM Thor

Dragon Warrior Monsters (USA, Game Boy Color) on dual screen Android and Windows. The game runs on a small
Game Boy Color core, and the routines the [DWM decomp](https://github.com/peepums-de/DWM-Decomp)
has already converted to C run as C in place of the original code. RetroAchievements
(casual) works through rcheevos. On dual screen Android the lower screen shows your party, the farm, the
library, a breeding planner, a map of the gate floor you're on, save-state slots, the achievements
and a menu.

You need your own dump of the USA release: MD5 `1ca6579359f21d8e27b446f865bf6b83`, SHA-1
`728e458d4b13cdc8a0026dc28c5a14f1d72d9da4` (the decomp's `baserom.gbc`). Nothing here contains game data.

## How it works

```
 the ROM ──► src/core  (GBC: CPU, PPU, APU, MBC5; flat memory, banks swapped in)
               │  every instruction fetch at a hooked address
               ▼
             src/hooks ──► src/gen/hook_table.c ──► the decomp's c/*.c
               (thunks generated from each function's @func/@in/@out comment)
```

A converted routine only runs as C after it has been checked in real play:

| Mode | What happens |
|---|---|
| `off` | the original code only (the reference) |
| `shadow` | the C runs on a copy of the machine, then the original runs; results and all memory are compared |
| `adopt` | shadow, but the C's registers are kept, which shows whether callers read registers the C leaves unset |
| `on` | the C replaces the routine |

`tools/verify_hooks.py` plays the game with random input in each mode and writes
`src/hooks/verified.txt`: the routines that are on by default. At the moment 1519 routines are
hooked and 188 are verified: every one the game called in two recorded runs of 20,000 frames
(different random input) matched the original in both shadow and adopt mode. The rest haven't been
called in those runs yet, so they stay off.

One exception in every mode: `DivideBByA` and `DivideHLByA` with a divisor of 0 always run the
original. The C is only defined above 0, but the game does divide by 0 (`DivideBByA` on the floor
change after a hole); in C that traps on x86 and gives other numbers on ARM.

The play can be random input from the battery save (`--sav`), random input from a save state
(`--state`, to start somewhere random input from the start never reaches), or a recording of real
play (`--replay`, below). Runs combine with `--merge`.

### Recordings of play

The app records your play for these tests: `recordings/` in its data folder holds pairs of
`NAME.state` (where the recording starts) and `NAME.inputs` (the buttons the game got each frame, and
whether instant text acted). A new pair starts every 10 minutes and whenever the game is changed some
other way (a rewind, a state loaded, a reset, converted C switched on or off). The newest 40 are
kept, about 7 KB a minute plus 300 KB a recording. Menu → Record play for tests turns it off. To
use one from an Android device:

```
adb shell "run-as org.dwmthor ls files/recordings"
adb exec-out run-as org.dwmthor cat files/recordings/NAME.state > local/rec/NAME.state
adb exec-out run-as org.dwmthor cat files/recordings/NAME.inputs > local/rec/NAME.inputs
python tools/verify_hooks.py local/dwm.gbc --replay local/rec/NAME
```

`dwm-headless ROM --replay NAME` plays one back exactly (a replay of a recording made with the
original code ends in the very state the app did). One made with converted C on may part from the
play somewhere, because the C takes no time, but it is still a fair test.

### Where the time goes

`python tools/profile.py ROM --sav SAV` (or `--state`, `--replay`) profiles every routine the game
runs: calls, machine cycles in the routine itself and with what it calls, and whether it is
converted or verified. With `--hooks on` the verified routines run as C, so the table shows what is
left, and `--unconverted` lists only what the decomp hasn't converted yet: the order to convert in
for speed. Calls, `rst`, interrupts and jumps onto a routine's first instruction (FarCall's) are
followed; a routine's "with callees" time includes interrupts that arrive while it runs.

### The hardware layer

The hardware layer is the decomp's `c/include/gb_hw.h` (with `gb_far.h` for far calls), adopted
from the draft in `hw/`. Converted C writes registers, video memory, palettes, the sprite table and
the cartridge's banks through calls (`gb_hw_write`, `gb_vram_copy`, `gb_palette_load`,
`gb_rom_select` ...) instead of plain memory, one call for each write the original makes, in the
same order. The decomp's `c/gb_hw_ref.c` is its test-library version (it logs every call). The port's version, at the end of `src/hooks/hooks.c`, writes through this
core's bus at that moment. In shadow mode it saves the machine at the first write that reaches
beyond memory and puts it back afterwards, and it compares the C's writes one for one with the
original's. So a routine that writes one register several times (a palette or VRAM port, a sound
channel set up and restarted) can be verified once its C uses these calls. The C runs in no time,
so when it reads a register that changes on its own again (a wait for STAT or LY), the hardware
runs for 8 M-cycles a read, as one pass of the original's loop.

Registers a routine leaves behind for its callers are declared in the decomp as `@out DE=@de`, single
flags (`ZF=@zf NF=@nf HF=@hf CF=@cf`), or all four flags (`F=@f`). The C reports them in `gb_regs`. The generated thunk loads `gb_regs` with the registers at
the call and copies the declared ones back afterwards.

## Build: Windows

The retcomm clang toolchain has cmake, ninja and clang:

```
cmake -S . -B build-win -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build build-win
```

- `build-win/dwm-thor.exe [rom] [--data DIR] [--import-sav FILE] [--hooks off|on|shadow]`: the game. Opened by a
  double click it asks for the ROM the first time (`rom.txt` in the data folder keeps where it is). `python
  pc/make_folder.py` puts it in a folder of its own with its licences (`local/pc`).
  Keys: X = A, Z = B, Enter = Start, Backspace = Select, Tab = fast forward (x1.5, x2, x4, off; on / off in a battle), R = auto battle (on / off),
  Q = instant text (hold), S = turbo A (hold), F2/F4 = save/load state, F3 = SGB border,
  F5 = hook report, F6 = screen filter, F7 = Diorama, F9 = flag a tile (Diorama), F11 = fullscreen, Esc = Settings, or back.
  Settings, Controls changes them.
- `build-win/dwm-headless.exe`: the same core without a window, for tests and `verify_hooks.py`.

`ref/dwm-decomp` must be a clone of the decomp (`git clone https://github.com/peepums-de/DWM-Decomp.git
ref/dwm-decomp`); the port is checked against its commit `e7216b0`. You can point `-DDWM_DECOMP_DIR=`
somewhere else. Nothing from it is copied into this repository: `src/gen` (generated from it, with
`tools/port_patches.py`'s patched copies) is not tracked.

## Build: Android

This uses the Docker image and volumes from the Oracles port:

```
docker run --rm -v "$PWD":/src -v oracles-gradle:/root/.gradle -v oracles-android-home:/root/.android -w /src/android oracles-android:latest sh ./gradlew assembleDebug
adb install -r android/app/build/outputs/apk/debug/app-debug.apk
```

On first launch the app asks for the ROM and, optionally, a `.sav` to import (SameBoy and most
emulators use the same 8 KB file). The panel's Files button returns to that screen, where you can
also export your save.

Controls on dual screen Android, until the player changes them (Settings, Controls; `src/app/controls.h`): the face buttons
follow their labels (A is A, B is B; Y also presses A; X opens the field menu, and presses B elsewhere). Start and Select are Start and Select. L2 steps fast forward through x1.5, x2, x4 and off (in a battle on and off), R2 turns auto battle on and off (in a
battle); rewind has no button until the player gives it one, and records nothing until then. Hold L1 for
instant text and R1 for turbo A (A pressed every other frame). On the field, hold B while walking to
run at twice the speed: the game's own move made twice a frame, as it does itself during a screen
scroll, so a step still ends on its block and encounters count per block as before (`app/assist.h`,
the trap in `core/cpu.c`; recordings mark the frames with `REC_RUN`).

## The lower screen (dual screen Android)

The panel is drawn the way the game draws its menus: its own font, window frames, divider lines,
▶ cursor, ♂/♀ signs, Lv and Ex marks and family emblems, read from the ROM (`ui_tiles` in
`src/app/avatar.c`: the font in bank `$4f`, the window tiles in bank `$2e`), in the menus' cream
and black, every Game Boy pixel 4x4 screen pixels. The colours go through the same screen filter as
the game. `dwm-headless --ui-dump PNG` writes those tiles.

- **Party**: each monster's sprite, level, +, gender, HP/MP, stats, skills with their MP cost, exp to
  the next level, the level it stops growing at, personality and parents.
- **Farm**: the monsters at the farm, the eggs, and any asleep in the save.
- **Library**: every species by family. The ones you've obtained are in colour; the rest show only
  their outline.
- **Breed**: pick the pedigree, then every partner shows its child, the child's +, the level it
  grows to, its starting stats and the skills it can learn, or why the pair can't breed. The panel
  runs the game's own breeding code on a copy of the game between frames and throws the copy away,
  so the answer is exactly what the shrine gives. Gender and resistances are rolled at the shrine.
- **Map**: inside a gate, the floor you're on: the screens you've walked through wall by wall,
  screens a MapHerb showed you by their shape, the exit once you've found it, chests and items, the
  floor's visitor, and you.
- **States**: where you left off and four slots, each with a picture of the moment it was saved.
  Saving over a slot asks for a second tap.
- **Awards**: RetroAchievements.
- **Menu**: the settings, each with all its choices shown and ▶ on the one in use; tap a choice to
  pick it (Diorama, fast forward, its speed in battles, screen filter, fill or pixel-perfect, sharp or smooth, SGB
  border, FPS, instant text always or with L1, recording play, original code or converted C). Below
  them, buttons for things that happen once: save the game, files, and reset (files and reset ask
  for a second tap). Every tap answers in a message window at the bottom.

The pages are built in `src/app/panel_data.c` from the game's memory and its ROM tables.
`dwm-headless --panel party|farm|library|breed:RECORD|map` prints the same text.

## Diorama

Menu → Diorama on dual screen Android, or F7 on Windows (then restart: the desktop app picks its OpenGL renderer
at launch, or start it with `--diorama`), draws the field as a small lit 3D diorama under a tilted
camera that follows you: the map's own pixels raised into walls, trees and sunken water, characters
standing up as cards, sun shadows, depth of field, bloom and sun glare. The game's windows, menus
stay flat on top, where the game puts them; the status bar under the field gives way to party
cards on the right (rounded, see-through: each monster's picture, name, level, HP and MP bars;
Menu → PARTY CARDS turns them off and brings the status bar back). A window the game draws over the
status bar's rows (a message box's bottom) still shows: from its left border tile to its right one,
where those tiles differ from the status bar's copy in the window map. Menus that cover the screen and
the area map show the normal picture. Transitions (a map change, a warp, the screen off between)
keep the last 3D picture with the game's fade instead of the flat picture for a moment.

- The map: DWM holds only the screen you're on. The other screens of the map come from the game's
  own `LoadCurrentMapScreen` run on the machine once per screen (when the map changes), after which
  the machine is put back exactly; `dwm-headless --diorama-every` builds the scene after every frame,
  and a replay ends in the same state with it as without it. A screen the map doesn't have (a gate
  floor's unused screens, a map with a corner missing) is filled with the map's most common solid
  block, so a sea floor is sea all round and a castle wall goes on, instead of a hole to nothing.
- Materials: the game knows only solid or walkable (a tile number below byte 6 of the map's record
  is solid). Which tiles are water, tree leaves, a bush or a dirt mound comes from a table per
  tileset (the compressed tiles the map's record names, bank:entry), in `tools/tiles/materials.txt`,
  turned into `src/diorama/materials.h` by `python tools/tiles/tiles.py header`. It was made from the
  tiles every map and every gate floor type really uses (`tools/tiles/harvest.sh`,
  `harvest_floors.py`: dumps in `local/tiles`), a first guess from the colour rules below, then
  checked by eye on sheets (`tiles.py sheets`, `labels`) and corrected (`tiles.py set`). Where the
  game animates a map's tiles (RunMapAnimation: water shifts sideways) the water entries agree. The
  gate floors share a layout: 000-02f walls, 030-033 floor, 034-03b two decorations (bushes, mounds,
  lava, rubble), 03c-03f the hole. Sky round the great tree is kept as water. With the table a block
  is water when all four tiles are, a shore when some are, a tree with two leaf tiles, a bush (walkable)
  with two bush tiles, and only a block with a mound tile can rise as a mound. A tileset not in the
  table (a map not reached by the harvest) falls back to the colour rules. `flat`: a floor that
  sprites lie on: a figure (not the party's) that is exactly a 16x16 block of these tiles lies flat
  on it instead of standing up (a warp's swirl: the game spins the floor's swirl by drawing other
  frames of it over it as sprites). The table also holds three
  shapes. `inset`: a picture set into a wall's front (a window, a door, up to 32 pixels tall): the
  wall keeps its shape, its front shows the picture the right way up (squeezed to the wall's height
  when taller; a plain wall's front shows the rows above its edge upside down, which suits bricks),
  and its top the wall's row above the picture. `stand`: furniture the game draws front on (a bookshelf, a chest of drawers, a pillar); a
  column of its tiles becomes a box as tall as the picture and a tile deep at its foot, the picture
  upright on its front, its top the picture's top rows, the ground behind it paved. `low`: a solid
  block with one of these tiles is a ledge 3 pixels high instead of a wall (a pool's rim, a plinth).
  A `model` line shapes one piece of furniture in 3D wherever its top-left tile is: a height per
  tile, its picture over it as everywhere else, and its background (the colour round its top and
  sides, where it reaches in from them) cut away to the floor. Only the castle (2a:00) and map $24
  (2d:04) have these shapes so far.
- Props: furniture modelled in 3D by hand in Big Baba Asset Studio (branch `dwm-art`: Game Boy art
  mode). `python tools/tiles/tiles.py art TILESET ANCHOR W H NAME` cuts the piece's picture out of
  the dumps (`local/models/NAME.png` and `.json`, its background clear); the studio lays it on the
  floor (a unit is a tile), you build over it with shapes, and each part shows the picture as the
  game draws it (a point a pixel higher shows the picture a pixel further up, so tops and fronts
  join), straight down, or not at all (its own colour). Trim background (File menu, or the art
  card) chooses what of the picture is background: Auto is the port's own rule, the magic wand
  takes a colour's patch (or that colour everywhere), the eraser and the lasso work by hand, each
  cutting away or keeping. File > Export for DWM writes `tools/tiles/models/NAME.dwm.json`
  (triangles in picture pixels, each corner with its picture pixel, and the trim as `mask`);
  `tiles.py header` puts every one in `materials.h` (the trim a bit per pixel). Wherever the anchor tile is, the scene
  levels the ground, lays the floor in front over the picture's place (or keeps the picture flat),
  and `diorama_gl.c` draws the mesh with the map's own pixels, lit and casting shadows, the
  background cut away as holes. The game's collision is unchanged. The castle's throne is the
  first (`tools/tiles/models/throne.baba.json` is its studio file).
- Heights: a 16x16 block is solid when its lower-right tile is below the map's lowest walkable tile,
  the game's own collision rule. Without the table: blue solid blocks become water (sunk, with ripples and glints;
  a strong blue, red under half of it, or a pale cyan: blue-grey mountains stay rock),
  green ones domed leaves, the rest walls 16 pixels tall. A solid block that is part water is a
  shore (the game draws a bank above the water from above): its water tiles are water and the rest a
  bank sloping down to it. A walkable block that is all strong leaf green, at least a quarter of it
  dark outline (a clump of leaves; bright grass with specks has about a seventh), among other ground
  is a bush (a green field stays flat, and so does a strip of grass; a block inside a thick clump counts when it is drawn with the same
  tiles as one that qualified): it is cut out of the ground (the ground's colours reached from
  the block's edge become see-through) and stands up as a card that sways in the wind and shakes
  as you walk through it (and settles when you stop in it), the ground under it paved with the map's plainest floor tile.
  A figure standing in a bush (the block under the middle of its feet) has its lowest 6 pixels in
  the leaves, all across it; no other bush hides a figure (the cards write no depth). Hiding by
  depth cut figures into quarters: a bush card's edge falls on a sprite piece's edge, and a row of
  bushes in front of a figure cut pieces out of it. A battle
  clears them from its lines and from in front of the enemies. A wall's face towards the camera shows the
  wall's bottom rows, which is where the game draws its fronts (brick, pillar bases, doors).
  A table drawn the other way (the throne's: a free-standing solid row, and in front of it a lone
  post at each end with two to four walkable blocks of its front between, unlike the floor below)
  gets that front row as its face instead, and the floor there is paved with the floor in front.
  A dirt mound (a walkable block with an orange-brown heap in its middle, not reaching the block's
  edge, so paths and wooden floors stay flat) rises as a dome over the heap: its biggest blob with
  the light patches inside filled in, highest furthest from its edge (at most 6 pixels), smoothed.
  It writes no depth: a figure standing in one has its lowest 3 pixels in the earth, as in a bush.
- Characters: OAM sprites grouped into figures, standing where they stand on the map. The party's
  pieces are told apart by tile: DrawFieldPlayerAndParty draws the player with tiles $00-$1f and
  follower k from $10 + $10k; the people and treasures use $50 on. (By position they weren't: a
  jellyfish is drawn 17 pixels wide, and walking through each other or bunched at a wall members
  overlap.) Anyone else's are grouped by OAM order and touching, at most about 16x16. They are drawn a little nearer than their block so a ledge or counter they stand behind
  in the game doesn't hide them. Behind real scenery they show through faintly. Their atlas is read
  at the centroid of each pixel's covered samples, so a card's edge never reads the next piece.
  Figures that overlap at much the same depth (the party walking sideways, a follower walking back
  through the player) are ordered by their whole-pixel feet, then as on the Game Boy by OAM order;
  their fractions of a pixel would swap them from frame to frame.
- Water: the game's colour only gives it a hue (a wide average, its wave pattern gone). Long swells
  and finer ripples tilt it, the sky shows in it at a slant (Fresnel), the sun glints, it is
  turquoise and clear near the shore with light rippling on the bottom and deep blue further out
  (each water pixel's distance to the shore, a texture), and soft foam comes and goes along the
  edge. What stands by the water shows in it: a pass at half size draws the world upside down
  (walls and trees mirrored at the banks' level, as if the water came up to them; the water's own
  level, 3 pixels down, shows hardly anything from this camera, and figures as their cards are
  drawn, flipped down), and the water reads it, rippled. A figure with water within 16 pixels in
  front of its feet (standing at a bank's edge) hangs from the water's edge, whole (from its feet
  the bank between hid all but its head); one further off has none (hung from its feet, a whole
  figure's length still reached water a tile away). Maps without water skip the pass.
- A battle starting: the world crumbles away, the far chunks first (the plane rebuilt in 16x16
  columns that shudder loose, tumble and fall into the dark, over the game's 90-frame battle
  transition), then the battle's ground comes back up out of the dark, the middle first. Both keep
  the game's time from the clock, which runs on while the game has the screen off to load the
  battle's pictures (counting pictures, the rise stopped there for a fifth of a second).
- Screen scrolls are seamless: the whole map is in view, so the game's slide to the next screen
  (a burst of double-speed walking, then a stop while 20 columns come in) would only be a pause.
  With Diorama up the player finishes the step across the edge at walking speed, then the slide runs
  in that one frame: its steps back to back, each queued strip written straight into VRAM, no status
  bar in the window, and the followers keep walking behind instead of being pulled onto the player
  (`app/assist.h`, the traps in `core/cpu.c`; recordings mark the frames with `REC_GLIDE`, and
  `dwm-headless --glide` does the same).
- Movement between pixels: the game moves the player 0.75 pixels a frame and draws it rounded
  down (one, one, one, none), which judders when a pixel is nine on the screen. The player is drawn
  at its real position (hPlayerXSub/hPlayerYSub), the followers at the average of their last four
  frames' places, and the camera follows the smooth path.
- Frame pacing: a display within 1.5% of the Game Boy's rate gets exactly one game frame a refresh
  (the game runs 0.45% fast on 60 Hz; the sound's rate adjustment takes it up). Counting by the
  clock alone made some refreshes run no frame and the next two. The log has a `pace:` line every
  600 refreshes.
- Figures: on a plain field frame the game's own drawing (DrawFieldPlayerAndParty, the map objects,
  the floor's treasures) runs again on the machine, which is then put back, the party with the scroll
  centred on the player, so nothing near the player is cut off at the screen's edge. Otherwise
  (menus, messages, scripts) the cards come from the hardware's OAM with the hardware's SCX/SCY,
  both the frame before's, so figures don't jump 8 pixels as a scroll starts and ends.
- Holes and portals: the game's warp effect is copied onto the 3D picture instead of handing back
  to the flat one. Its per-line scroll table (`$c100`, the LCD interrupt's mode in `wLCDStatMode`)
  moves each Game Boy line's slice of the picture (the squash to the middle line, the wave), the
  column wipe blanks from both sides, and the blank is the colour the game's own picture shows
  there; the scene is built live through it and holds only while the map changes.
- After a battle the scene holds the battle's picture until the field is drawn again (the game is
  back in field mode a few frames before that, with the battle's tiles still in VRAM), then puts
  back the field as it was when the battle started instead of building it again. On the GPU the
  plane's meshes (whole, and split for the crumble) and the shore are built one a frame, what the
  frame shows first, so a battle starting is no longer one long frame on the Thor.
- Battles are staged where they start: a clearing is levelled around the player, everything between
  it and the camera is cut down to stumps, and the camera comes down closer and lower. Your
  monsters stand in a line with their backs to the camera, the enemies in a line opposite, as the
  monsters' own small sprites from the ROM. The game's battle runs as always and the cards follow
  its tables live (`wBattleState`, `wBattleActingSlot`, `wBattleTargetSlot`, `wBattlerHP`,
  `wBattlerSlotStatus`): the one acting steps out at its target and holds until its action is over,
  one that loses HP flashes and shakes, one that gains HP glows, a knocked-out enemy fades away and a
  knocked-out party monster to a ghost. The animation runs on the game's frames, so it keeps pace
  with fast-forward. The battle's windows shrink to the top and bottom edges, and its effect sprites
  stay flat on top; the flat enemy picture is left out. A battle with no field scene behind it (the
  game was resumed in one) gets a meadow.
- Flag mode, for telling what the 3D view gets wrong: FLAG A TILE in the panel's Menu, R3 on
  Android, or F9 freezes the game and lights up the 16x16 block under you (a pulsing outline and an
  arrow over it). The d-pad moves it anywhere on the map (the camera follows), A asks "What's wrong
  with it?" (too tall, too short, should be flat, should stand up, wrong kind, wrong colours or
  picture, sprite problem, light or shadow, other), and a reason saves a report and resumes; B
  steps back. Reports go to `diorama-reports/` in the data folder (on Android
  `/data/data/org.dwmthor/files/diorama-reports`, read with `adb exec-out run-as org.dwmthor cat
  files/diorama-reports/NAME`), three files named `YYYYMMDD-HHMMSS-map<NN>-<reason>`: `.txt` (the map,
  the block's four tiles with their attributes, the collision threshold, the kind and heights it
  became, a map of the kinds around it, the sprite cards near it), `-3d.png` (the 3D picture with
  the block lit, no menu) and `-flat.png` (the game's own frame).
- While a menu or a message is up the 3D floor keeps its colours: the game loads its font over tile
  pictures the map uses, and draws its windows into the screen buffer the scene reads.
- `src/diorama/`: `diorama_scene.c` builds the scene (no GPU), `diorama_gl.c` draws it (OpenGL 3.3 / OpenGL ES
  3.0); the renderer comes from the Oracles port's voxel mode. `dwm-headless --diorama-dump
  FRAME:PREFIX` writes the scene's colours, heights and flat parts as pictures, and `dwm-thor --state
  FILE --diorama --size WxH --shot N:PNG` saves the 3D picture after N frames (one game frame a
  picture while testing). For tests: `--shot-every N:PREFIX`, `--turbo` (turbo A held) and
  `--flag-test N` (flag mode at frame N, a report at N + 10) on `dwm-thor`; `--stop-when ADDR=VAL`
  and `--mem-dump PATH` on `dwm-headless`.

## Instant text, turbo and rewind

- Instant text sets the game's own "print the rest of this page now" flag before each frame, the one
  a button press sets, except while the game waits for a button or a yes/no. The game draws a
  yes/no box over several frames before it starts to wait, so the flag stays off from a yes/no's
  control code until the next one; if a yes/no ever waits with the flag on (no cursor, a stuck game),
  instant text clears it. Headless: `HEADLESS_INSTANT_TEXT=1` turns it on outside a replay.
- Rewind keeps a snapshot every 3 frames (only what changed since the last one, packed), up to
  about 48 MB, and steps back one snapshot per frame while held.

## Saves

The app's data folder (Android: the app's internal storage; Windows: `%APPDATA%\DWM-Thor\dwm`) holds:

- `dwm.sav`: the cartridge save, written when the game finishes writing it and when you leave.
- `resume.state`: where you left off, written when you leave the app (Home, the app switcher, quit,
  the screen going off: the activity waits for the save before SDL stops the game's thread) and
  loaded on the next start.
- `state1.state` … `state4.state`: the save-state slots, each with a `.thumb` picture.
- `ra.ini`: your RetroAchievements login token (never your password).

## Super Game Boy borders

DWM has four SGB borders (forest, gate, stone dragon, sky) and picks one per area. On a Game Boy
Color it skips sending them but still records the one it wants in `wSGBBorder` ($c81b). At first
start the app runs the game's own `LoadSGBBorder` once for each border, on a machine told it is a
Super Game Boy. `src/core/sgb.c` decodes the SGB packets (CHR_TRN, PCT_TRN) and reads the screen
data the way the SGB does. The result is cached in `sgb_borders.bin` in the app's folder. After
that, the app draws whichever border the game names.

Turn it on or off with F3, or Menu → Super Game Boy border on dual screen Android. With the border on, the game
is smaller, because the picture becomes 256x224 instead of 160x144.

## Screen filter

F6, or Menu → Screen filter on dual screen Android, steps through four looks:

- off: the game's colours exactly as it sets them.
- GBC colours: as the Game Boy Color's own screen showed them, paler and slightly mixed (Gambatte's
  colour correction). The game's colours were chosen for that screen.
- GBC colours and LCD grid: the same, with the thin dark gaps between the screen's pixels. The grid is
  drawn at a whole-number scale into a picture, then that picture is scaled to fit in one step, so
  every gap is the same width. Below about 2.5x there is no room for gaps, and the grid is left out.
- GBC screen: the Game Boy Color's own pixels, measured from a microscope photograph: three upright
  stripes, red, green and blue, each with a notch at its lower left, on a dark grey.

## RetroAchievements

Casual (softcore) only, because RetroAchievements doesn't allow hardcore mode on an emulator it
doesn't know. The game is identified by the MD5 of the whole ROM, as RetroAchievements does for GBC
games. Memory is laid out as RetroAchievements expects for GBC (WRAM banks 2-7 at `$10000`, cart RAM
banks above that), so a set made for real hardware reads the same values here. Whether a set exists
for this ROM hasn't been checked yet: retroachievements.org blocks automated requests.

## Hardware registers

The decomp's C reads and writes the hardware registers ($ff00-$ff7f) as plain memory. This core keeps
some of them elsewhere (the sound registers live in the APU, the joypad and LY are worked out when
read), and many writes have side effects. So around every converted routine the hook layer sets each
register's memory byte to what the CPU would read, then writes each register the C changed through the
core's register code, in address order. Shadow mode records the original's register writes and
compares them with the C's. A routine that writes several values to one register (a palette or VRAM
port, a sound channel set up and restarted) cannot be checked this way and is reported as a mismatch.

## Party avatars (dual screen Android)

Each party card shows the monster's own small sprite, the one that follows you in the field and
appears in the INFO menu, animated as the menu animates it. `src/app/avatar.c` decodes it from the
ROM through the game's own tables: the sprite's compressed tiles, its six-frame metasprite, and its
object palette.

## Licence

GPL-3.0 (`LICENSE`). The core, the RetroAchievements glue, the HTTP code and the Android activity
come from the Oracles port (GPL-3.0). rcheevos is MIT, and SDL3 (including its Java files in
`android/app/src/main/java/org/libsdl`) is zlib.
