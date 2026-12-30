# Notes for agents

- Never commit or upload the ROM, saves or states. Those live in `local/` (ignored).
  `ref/dwm-decomp` is a clone of a private repository: read it, don't edit it here.
- After changing the decomp's C, or pulling a newer decomp: `cmake --build build-win` regenerates
  `src/gen`. Then run `python tools/verify_all.py local/dwm.gbc --sav local/sameboy.sav` before
  trusting a routine in `on` mode: every play at once (seeds 7, 11, 2; `local/diorama/battle1.state` and
  `enc_6740.state`, since random input from the start never reaches battles; the debug plays), each a
  `tools/verify_hooks.py` run (logs and results in `local/verify/`), then verified.txt written once:
  safe in some play, wrong in none. One play alone: `verify_hooks.py ... --write --merge` as before.
  `src/hooks/excluded.txt` lists routines a play once showed wrong; no verify puts them back.
  `dwm-headless --hooks on` without `--only` turns on every converted routine, not the verified list
  (the app does): pass `--only` with verified.txt's names to test what ships. After a verify, also
  render `enc_6740.state` at frame 600 with `--shot` (12-17: a white picture was C that left IME off:
  `ei` is a comment in the decomp's C; such routines and their C callers are in excluded.txt).
  A C call that yields ~300 frames in shadow/adopt is abandoned and counted wrong (SHADOW_YIELD_MAX).
  `--only` limits `on` mode only: shadow and adopt run every converted routine's C. C calls C
  directly, so turning off a hook doesn't stop a C caller reaching it: exclude the top-level ones.
  In `on` mode a top-level C call runs on its own stack (`src/hooks/co.c`: fibers on Windows, an asm
  switch on arm64): when gb_hw_yield, gb_hw_delay, a polling gb_hw_read or gb_hw_missing_routine reaches
  the frame's end it parks (`c_park`), the host frame runs (input, picture), and the next step() resumes
  it, so a wait on a button ends (12-18). While one is parked the app saves the last frame without one
  (`keep_good_state`), skips rewind and defers code-mode changes; loading a state abandons it.
  `DWM_NO_C_STACK=1` turns it off. Shadow/adopt can't park (they abandon long waits as before). The
  app runs VERIFIED C (settings.ini hooks: 0 ORIGINAL, 1 VERIFIED C, 4 ALL C, `--hooks all`: every converted
  routine; the user had the Code toggle taken out of the settings page and the panel 12-18). Research aids:
  `DWM_HOOK_TRACE=1` (each C call and every millionth hardware write, stderr), `HEADLESS_BREAK=BB:AAAA`
  (registers each time the original reaches an address), a note after 2M polls of one register.
- The game's developer DEBUG MODE (game mode 7: GOTO PROGRAM, MONSTER, GAME EDIT, SOUND TEST,
  BATTLE EDIT) is in the ROM behind `jr $044d` at 00:03f6. `dwm-headless --debug-shortcut` makes it
  `jr nz` in memory: hold A+B and press Select (twice from the field) to open it. Test runs only.
  Example: `--debug-shortcut --press 10:a+b:120 --press 40:select:6 --press 80:select:6` from
  `local/diorama/throne.state`; then down x4 + A is BATTLE EDIT, down x2 + A GAME EDIT.
  `python tools/debug_plays.py local/dwm.gbc --make --verify` builds test states through it
  (`local/debug/`: battles by enemy template, a floor with the debug party, a release list after a
  forced recruit) with `dwm-headless --poke FRAME:ADDR=VAL`, then verifies from each; recordings
  it writes (NAME.inputs) run as `verify_hooks --replay`. These took the list from 996 to 1348 (12-17).
  The decomp's reach recipes (12-17, from its own scratch folder; the data the plays need is copied
  into `tools/reach_data.py`) took it to 2601: `svc_*` (each service, reopened by
  `dwm-headless --reopen ADDR=VAL,...` whenever the field is quiet 60 frames, buttons held off then;
  sets split by `;` are used in turn, `--reopen-wait N`, `--reopen-unstick` opens a waiting message's
  window and clears a script stuck 1500 frames), `bf_*` (`--force-actions HEX,...`: the game's debug
  forced action at each command menu, HP/MP 999), `md_*` (game modes by `$c88a/$c88b/$c88e`),
  `sc_scripts*` (all 102 script commands, each after a warp to its own map: on another map they move
  objects that aren't there, from garbage), `mp_warps*`, `it_bag*`. `DWM_REOPEN_TRACE=1` prints when
  each set opens. Per-play verify arguments are `debug_plays.VERIFY_ARGS` (verify_all passes them).
  Rounds 2 and 3 (12-18) added: `--when "COND:POKES"` (on the frame COND becomes true) and `--while`
  (every frame it holds); COND `ADDR=V`, `!`, `<`, `>` joined by `,`; POKES `ADDR=V`, `^ | &`, `joy&V`,
  `joy|V` (`joy|0` does nothing), sets split by `;` used in turn each time the rule fires
  (`DWM_RULE_TRACE=1`). `--reopen` takes the same operators; `--reopen-keys` keeps the random keys while
  quiet. `--battle-s` refills both sides at each command menu (HP/MP 999, rank, no conditions).
  `--link-partner` is a fake second Game Boy in the core (`link_partner` in io.c: replies by rule,
  `--link-reply MODE:STATE=BYTE` to quit or refuse); a play started "COLD" boots with the save. Test
  pokes (rules, reopen sets, `--battle-s`) wait while the LCD is off (a routine running across
  frames would see them as its own writes). They must land on the same frames in every mode: a
  checked call open across one is left uncompared (`hook_shadow_poked`). Gating them on open calls
  (12-18) made an adopt run with nothing adopted part from off, and the search blamed every routine
  for 7 hours; verify_hooks now stops a play whose empty adopt run differs. `python tools/unreached.py
  --note TAG [--targets FILES]` writes local/unreached_by_file.txt from every play's "called" list,
  verified.txt and local/reached_ever.txt (a union it keeps: `--make` re-makes states and a random
  play then goes another way); tools/unreachable.txt (the decomp's proofs) is counted apart.
  `--only verified` turns on what the app does; `--only @FILE` reads the names from a file (a list
  of thousands passes a command line's length). The C reads ROM through a copy mirrored to 256 banks
  (`hook_rom`): a garbage bank read past the 2 MB image and crashed. `local/unreached_by_file.txt`
  lists routines no play entered by a call (jump-table steps never show there even when run).
- A routine is verified only if `adopt` mode matches `off` frame for frame. A shadow mismatch is a
  wrong result. An adopt-only difference means the binding comment is missing an output.
- HD Enhanced (settings diorama=2; the panel's DISPLAY: ORIGINAL 0 / HD ENHANCED 2 / Diorama 1, `--enhanced`
  on the Windows app): the map flat and whole, widescreen, the camera on the player (`present_flat`
  in app.c, `build_flat_colours`/`build_flat_sprites` in diorama_scene.c, `v->flat`). Both HD displays
  arm glide and `world_step` (`src/diorama/world.c`, REC_WORLD in recordings, `dwm-headless --world`):
  on map entry it builds every screen's people from LoadMapObjects (0b:02 then 0b:07, IE cleared
  during the call: those routines `ei` and VBlank ran a field frame inside), keeps each other
  screen's machine and runs its people every frame (UpdateAllMapObjects 06:4028, DrawMapObjects
  06:01); on entering a screen whose records the game built fresh, the ghost's records replace them
  once the scroll ends. `DWM_WORLD_TRACE=1` prints it. Floors are left out (their records are kept).
  Between game frames the camera and the party are interpolated (`flat_alpha`); DwmActivity asks for
  the top screen's 120 Hz mode, but the Thor's system peak refresh rate (60 on 12-18) caps it.
  ORIGINAL code still pauses ~8 frames at a screen edge (the scroll's own waits); C doesn't.
  12-18 fixes (the user's new game): HD Enhanced's colours are the palette registers' (`shown_colour`,
  `flat_recolour`, `flat_index` in diorama_scene.c; a fade or the tree's pulse is in the map's colours,
  also with a message up) and round the map is black as the registers show it (`flat_margin`): the
  white veil over the whole picture made fades and flashes grey; `fade` is now only a held frame's rest.
  (Battles: see the 12-18 battles note below.) The field's own figures are redrawn with a message or menu up
  too (followers past the 160x128 screen vanished). World (both HD displays): a ghost's person is
  not drawn while the live screen has the same event number on a record the game switched on or
  changed, or while a script runs (`live_has`; the opening's Milayou walked into the kitchen and
  still lay in bed next door); ghosts are made during scripts and messages (`buildable`, they were
  missing for a whole cutscene); a story change on the same map keeps drawing the old ghosts until
  they're remade, and screens whose list didn't change keep theirs (people don't jump); no record
  swap on entering a screen while the ghosts are stale. These change REC_WORLD replays that cross
  such moments. `DWM_SHOT_GB=1` with `--shot-every` also writes each frame's Game Boy picture
  (PREFIX_N_gb.png) for frame-by-frame comparison. 12-18 battles in HD Enhanced: Diorama's battle
  staged flat (`v->flat_battle`, `flat_battle_draw` in app.c) on the game's own plain background (the
  user: no map, the battle white as the original; tried and rejected: the field's map behind, then a
  zoomed-in piece of it): the whole picture the colour the Game Boy shows (`battle_paper`: the
  commonest colour of the frame's edge columns, rows 48-95; taken back by the fade veil's amount so
  fades and flashes come out as the GB's). On it, framed by Diorama's battle camera (`diorama_battle_camera`
  in diorama_gl.c, no GL: the cards where and as big as Diorama's picture shows them), Diorama's battle cards
  from `v->sprite`/`v->atlas` (lunge, flash, shake, fade) with a faint soft oval shadow at each one's
  feet, each enemy's name on a plate over its card (`enemy_plates`, `enemy_name`: the species name from
  bank $41 and, when another enemy shares the species, the game's own number, glyph $0b + how many come
  before it, "Slime1"; following the card, fading with it; `DioramaScene.card_sprite` maps battle slots to
  cards; HD Enhanced only), `fx_rgba` as Diorama, the windows by `battle_windows_of` (scene + a projection; Diorama's own is
  `battle_windows`) except the message window: `flat_battle_message`, message_box's look wide at the
  bottom under the party's boxes (paper cleared; its scale drops until it fits). It starts with
  Diorama's crumble drawn flat (`flat_map`: 16 px pieces shaking loose and falling, the same timing as
  diorama_gl.c) into black, then the game's own fade up to white; it ends by staying on the battle through
  its fade (a frame all white or black after it is held, `diorama_scene_build`).
- HD menus (both HD displays, `style_ui` in diorama_scene.c): the game's windows (corner tiles $fa-$fd,
  dividers $ec $eb $ed) and runs of loose text become `ui_panel`s the app draws as the party cards'
  rounded panels (`ui_panels` in app.c); ui_rgba keeps only light letters, pictures and sprites, and
  the blank tile's colour ($e0, the "paper") is clear, so the field shows through. `ui_mask` is
  where the game's picture is UI (ui_at reads it). `DWM_UI_DUMP=1` prints the screen's tile grid.
  The Windows app takes `--press FRAME:BUTTONS[:HOLD]` for test runs (they go through `game_buttons`
  like the pad's). 12-18 (`menu_layer`, `ui_place` in app.c): settings.menus GAME / PANELS / COMPACT
  (the field menu at 0.6 in the display's top left, messages at 0.8 bottom middle); the field menu's
  party panel hidden (`menu_party`); ITEM's list replaced by the whole bag, a column per game page
  (`item_list`, `bag_list_draw`); Start or the pad's X opens the field menu (`start_menu`,
  assist.h `field_menu_open`, REC_MENU); Select in the item list sorts by number / name / most held
  (`bag_sort`, REC_SORT_*); Select on the field menu's commands opens the app's SETTINGS page
  (`page_opts`: every change of the port, also on the panel's Menu tab), and so does OPTN's fifth row
  SETTINGS after JOURNAL (assist.h `optn_step`: the box drawn two rows longer into the tile buffer and
  background map, a cursor value 4 the game's own routine draws nowhere, REC_OPTN on each frame it
  ran; `HEADLESS_OPTN=1` runs it in headless); `run` and `seamless` switch
  off hold-B running and glide/world. A window cut by one drawn over it still becomes a panel.
  Colours (`Theme`, `dq_window` in app.c): GAME (default) draws every panel as the game's own window,
  cream #ffffd6 inside a black line, a cream line and a heavier black line, dark letters (the game's own
  colours: diorama_scene.c `diorama_ui_light` 0), gold #bd9431 to light a choice, brown #7b4a10 for headings;
  `night_menus` (Menu colours: Night) is the earlier dark glass with light letters.
  12-18 message window (`message_box` in app.c, menus PANELS / COMPACT, both HD displays, not
  battles): the game's whole-width message window (`is_message_panel`) is drawn wide at the
  display's bottom (72% of the width, the game's lines at a whole-number scale ~0.8 of the field's),
  its YES/NO window (`is_answer_panel`) over its right end; the other windows (a shop's list) move up
  out of its way (`message_box_rect`). The speaker's name sits on a plate over
  its top-left edge only where the game names them: the message's own "Name:" at a line start
  (`text_speaker`: wTextBank $c824, wTextReadPointer $c82d / wTextResumePointer $c831 while an
  inserted name prints, read back to the $f0 before; "*:" (glyph $9f) clears it, bank $41 never
  counts), else a service's keeper by wServiceMenuType $c8ef while wFieldModeFlags bit 4 is set
  (Shopkeeper, Vault Keeper, Pulio, Receptionist, Egg Appraiser, Librarian, Monster Namer, Medal
  Man). The "Name:" and "*:" cells are taken out of the lines (`name_cells`, glyph ink from the
  font); a line left empty goes with the blank row under it. Generic people (the game's "*:") get
  no plate. Test messages: `dwm-thor --poke FRAME:ADDR=VAL` (hex, work RAM) runs a script of
  message numbers from $c700 (debug_plays' Poke C, plus the window opened four frames later as
  `--reopen-unstick` does) from `local/debug/svc_base.state`.
  Reflow (`flow_text`, `flow_layout`, `flow_draw`): the paragraph the printer is in is read from the
  ROM (start: the address wTextMessageGroup $c822 / wTextMessageIndex $c823 give in the bank's group
  list, `message_start`, else the $f0 before), its lines joined and wrapped at the window's width
  (~25 letters), the last three lines shown, only the letters already printed, each where it stays.
  A paragraph starts at a speaker's line or a clear / home; a wait ($f7, $fb) breaks the line only
  after a sentence's end (. ! ? ... " )): inside a sentence it only marks where the game's two lines
  were full. Player name and buffer inserts ($f6, $f9) come from RAM. The last printed letter is
  checked against the window's last drawn cell (one letter either way); a mismatch, bank $41,
  cursor moves ($e8) or menu lines ($f1) draw the game's own rows. When the message is done and the
  printer moves on (a shop's list), the last paragraph stays while the window's cells don't change.
  HD Enhanced resumed with a message or menu up builds its colours from the tile pictures load_map's
  run of LoadCurrentMapScreen left (`cache.vram`, `tile_vram` in diorama_scene.c): the font is over
  the map's tiles in live video memory then. Diorama still waits for it to close (`build_heights`).
  A floor's party strip (the game's loose text on the bottom rows: icons, HP / MP or LV; v0.1.0 drew
  it as a loose-text panel hugging its letters, the frame over them) is taken out of the layer
  (`is_party_strip`: a loose panel, y0 = row * 8 - 1, from row 13 down, 120+ px wide) and drawn as its
  own padded window (~0.65 of the field's scale), bottom middle, above the message window when
  both are up (`party_strip_rect`); other windows move up out of its way. Hidden when party cards
  are on (`hide_status`), not while the field menu is up (its rows are the menu's then).
- 12-20 status and field menu (both HD displays, app.c): settings.party_cards is the Status choice
  (SETTINGS page "Status: Classic bar / Cards", panel Menu tab STATUS; key still `party_cards`). The
  game's floor bar shows either HP/MP or LV and status icons, flipped by Start (DrawPartyMonsterStatus,
  wPartyStatusBarMode); Start opens the menu here, so it stayed on LV. The classic bar (`full_strip`)
  is three rows of the game's own tiles per monster (icon LV, HP, MP; status icons $d7-$d9 beside),
  drawn from VRAM and BG palette 7 (paper = the blank tile $e0's colour: the second icon is red in
  colour 0); the game's own rows only with no party. Cards are 0.66 of their old size (`party_cards`,
  `cards_shown`; hidden under the whole bag) and HD Enhanced draws them too. Field menu: the game
  takes the player and party out of OAM (portraits and icons go there): diorama_scene.c keeps the last
  field frame's figures while FLAG_MENU is up (`figures_field`, `figures_key`; off in battles and the
  OAM path). The field stops under the menu in the original too, so the party standing still is
  right; the menu's icons animate as the game draws them. With Menu party shown and the commands up
  (`menu_party_view`) the party page (rows 7-17: portraits, names, LV, H, M, the icon sprites reaching
  into row 13) is one window from y 56 (`menu_party_draw`, smaller when Panels leaves no room), cards
  hidden; other pages get a window round a loose portrait (INFO). Test: `--press 5:start` from
  local/flicker/thor.state; `--press 30:a` opens INFO.
- 12-21 windows (a tester's photo: broken boxes in both HD displays; diorama_scene.c, app.c): `ui_windows`
  finds each window's whole rectangle, its border tiles seen or under a window already found (the shop's
  how-many box over its list), and lists them bottom to top; `ui_pieces` takes what is left (a window
  opening, closing or drawn row by row). The message window opens and closes from its middle row
  (wMessageWindowState 1-9, 12-20): `message_moving` (app.c) takes the game's half-drawn rows out and
  draws the box growing or shrinking in its place. `ui_page`: a page in the field's place (the
  library's book) is all UI, no paper colour. Menus: Game draws the game's own pixels under `ui_mask`.
  Windows too tall for the room over the message box are drawn smaller (menu_layer).
  A window opened over another overwrites its tiles: `ui_remember` keeps what each window had there
  (`DioramaScene.ui_below`, forgotten when the row's other letters change), so a small window that cuts a
  word (`beside` in app.c: the shop's how-many box) is drawn beside the other one and YES / NO stands
  clear of the list, its prices shown. A state loaded with the box already open has nothing to put back.
  Frames leave 3 Game Boy pixels round the letters on every side (`window_frame`; the game leaves 1 on
  top); the plates, the Select hint, the bag and the floor's strip have the same. The whole bag stands
  under the command window, smaller where it would leave the display. Larger windows still cover part
  of others as in the game (OPTN over INFO / SKIL).
  The fall back to the Game Boy picture at Pulio's first monster: the story moved on under a message,
  and load_map's calls hung on wDecompressBusy (the frame ended inside an unpack). `map_call` clears
  it and runs with IE 0; the map's tile pictures then come from LoadMapTilesetAndSize (`cache.vram`),
  since the font is over the live ones. Figures are drawn whole (hSpriteClipMode 0) under messages and
  services, also in scripts; a service's pages that hide them keep the last ones.
  `DWM_UI_CHECK=1` logs each frame the scene fell back ("none ... line N"), 2 also the tile grid.
  Test runs with `--shot`/`--shot-every` make no sound (SDL's dummy audio driver).
  To run a map's script: warp, then poke d8d3 map, d8d4 script, d8d5/d8d6 position - 1 (`ff ff` for its
  start: at 0 its operands run as message numbers, and one past $9ff goes off StartTextByNumber's table).
- Figures' cards (12-27, diorama_gl.c `a_cell`): what a card reads from the atlas is clamped inside its own picture. Without it the Thor's GPU
  read a clear row just past the edge and a line of the floor showed between a figure's halves ("every other step": where its middle fell on a
  row of the screen). The PC doesn't show it; take `centroid` off `v_uv` in the sprite shaders to see it there.
- Lower screen (PanelPresentation `followFloor`, 12-20): a gate floor switches to MAP (from
  nativeWram: $c969, gate $c935, floor $c939, not while $c88f is set); leaving the gate puts back the
  tab from before; a tab picked on a floor stays until the next floor.
  While the start screen is up (12-27, `followIntro`) it shows the game's logo alone on cream over everything (`nativeLogo`: title_logo.rgba,
  made from the player's cartridge; plain cream until it is made); a tap is any button on the title (CMD_TITLE_TAP, `start_tap`), nothing later.
  `panel_intro` in app.c says which. Its tests: `intro N` and `logo` steps in tools/panel_shots.
- Start screen (settings.start_screen, default on; `--start-screen` forces it with `--no-resume`): at
  launch CONTINUE (resume.state, else the newest slot), NEW GAME (Visual Options: Original Gameboy, HD
  Enhanced, Diorama, each beside a live picture; then power on with the cartridge save) and SETTINGS.
  The pictures are scripted, nothing packaged (`start_run` in app.c): the game boots, at a frame from
  290-440 (`DWM_START_BOOT=N` fixes it) gets field mode 1 at map 4 (248,200) with wDebugTestParty
  (a random party; a frame that doesn't take the jump retries), then two machines walk to the next
  screen's middle (408) and back by position (`Walk`): one original code with the slide (the Original
  box), one verified C seamless with world (the HD boxes), swapped into `gb` in turn (C stack
  suppressed so nothing parks). While it's up the main loop runs no frames and nothing saves
  (resume.state, dwm.sav, rewind). `draw_game` draws a display into a box (viewport; Diorama through
  `gl_box_*`); HD Enhanced has its own scene (`flat_scene`). On Windows the GL renderer is chosen
  whenever the start screen will show.
  12-18 phases (`START_PREP, START_TITLE, START_MAIN, START_VISUAL, START_RA`): a first run (no
  title_logo.rgba yet) opens on PREP, "Getting your cartridge ready" (`start_draw_page`: cartridge,
  SGB borders, the verified routine count, the scene behind the title, the logo with a bar; on to the
  title 1.5 s after all are done). A on Visual Options sets the display and opens START_RA (sign in /
  play without; signed in: start / sign out; B back): `ra_open_login` calls DwmActivity.openLogin
  over JNI on Android; on Windows it says to use `--ra-login`. `start_new_game` goes on from there.
  12-23: NEW GAME goes straight to the opening (`START_GO`, `start_go_run`: the game's logos, title and menu are run
  unseen with the buttons pressed for the player, original code, until game mode 1). With an old game `START_WARN` asks
  first (No is the first answer); then `start_new_game` copies dwm.sav and the resume point to `old-games/DATE/` and the
  resume point (or the Journal's game) into a free state slot. CONTINUE with only a Journal save, or a resume point left on
  the game's own menu, loads the Journal's game the same way. `resume_worth`: the app never saves resume.state on the game's
  title or menu (mode 0). VS MODE and BREEDING are greyed out, "coming soon" (the user, 12-23), the cursor skips them; in the
  original both only say "Not ready for link up" on one device. `python tools/check_start.py` (22 s) presses through it all.
  Android build type `fresh` (`gradlew assembleFresh`: org.dwmthor.fresh, "DWM fresh test", beside
  the real app) is for first-run tests: LauncherActivity starts the game by itself once a USA ROM
  is picked on a first run. The panel's DISPLAY row (Menu tab) shows the current look and CHANGE:
  a tap opens VISUAL OPTIONS on the lower screen (`looksOpen`, `showLooks` in PanelPresentation),
  the start screen's three choices and blurbs.
- PC version and Controls (12-23): the app opens by a double click: `rom_ask` (desktop_pages.h) asks for the ROM the first time
  and keeps its path in `rom.txt`; window, full screen and volume are in settings.ini (`desktop.h`); Esc opens SETTINGS. `python
  pc/make_folder.py` makes the folder players get (`local/pc`, a shortcut to it is on the user's desktop: run it again after a
  change they should see). **`python tools/check_pc.py`** (~40 s) runs it all hidden and silent on copies. `--hidden` is a launch as
  a player's (no test pace, settings saved) with no window, sound or box: never run a plain launch without it.
  Every button and key goes through `controls.h` (`Binds`, two a action, pad and keyboard lists; kept in settings.ini as
  `pad_ACTION` / `key_ACTION` once changed); `pads_held` / `keys_held` fill a `Held` each picture, menus get keys, mouse and touch as
  events (`menu_event`, `hits`). The page is controls_page.h (SETTINGS, and CONTROLS on the lower screen). The old "Menu button"
  setting (`start_menu`) is gone: 0 in an old file becomes lists where X is a spare B (`controls_loaded`). Text that names a button
  asks `act_button`; the panel gets the names as `b_ACTION` lines in nativeSettings. Test controllers: `--pad xbox|ps|switch|small`,
  `--pad-press FRAME:PAD:NAME[:HOLD]`, `--pad-off`, `DWM_HELD_TRACE=1`; keys and mouse `--key`, `--mouse`.
- One-screen features (12-23, for v0.2): `src/app/overlays.h` (minimap of a gate floor: settings.minimap, -1 on unless there is a second
  screen, drawn from panel_data's `panel_map`; the fast forward card; a battle's two icons), `states_page.h` (Save states window, Settings or
  a button of its own; the game stands still under it). Fast forward is two switches apart from each other (12-24): `ff_field`
  (halves: x1.5, x2, x4, off, a press a step) and `ff_battle` (on / off, at settings.ff_speed); `ff_halves()` is the speed now, by wGameMode, and
  `ff_press` (L2 or Tab) changes the one that counts where you are. The card says x1 for a second when the game goes back to its own speed.
  Its game frames are spread by the clock in the main loop (`lag`: how far a picture is behind the last one run; HD Enhanced and
  Diorama draw the party and the camera there: `picture_lag`, `DioramaScene.lag`), `DWM_PACE_TRACE=1` prints each picture's; auto battle (`auto_battle`, R2 / R) presses the command menu's FIGHT through `auto_battle_joy` (assist.h), before the look-ahead's
  filter, so recordings hold what the game got. Rewind has no button by default and keeps no history until it has one (`rewind_mapped`).
  Triggers count as down over 12000 and up under 7000. **`python tools/check_single.py`** (~1 min; `--only two`: the two fast forward switches; `--out` when two runs go at once) checks them; `DWM_HELD_TRACE=1` prints
  "switch FRAME ff auto rewind field battle in" (ff in halves, the speed now; in: a battle); `--pad-press FRAME:PAD:lefttrigger=12500` holds a trigger part of the way.
- Music in fast forward (12-24; `src/hooks/ff_music.c`): a second copy of the game's sound driver (the decomp's C, every global
  renamed, its own memory and `Apu`), run by the clock while the game runs fast. It starts as the game's stands and follows what the
  game starts (`ff_music_frame` after each game frame reads the sound slots; `gb_sound_resets` counts InitSound's NR52 writes) and its
  volume; it never writes to the game. After fast forward it stays the one heard, a frame to each of the game's, until the game's next
  piece, so the music never jumps. A jingle the game has already heard out at its speed is heard out before the next piece (a battle's
  opening); a sound asked for again and again (letters, steps) keeps its usual beat; other sound effects play at once, whole.
  A routine missing from that file would be the game's own, on its memory: the build stops (`-Werror=undefined-internal`).
  **`python tools/check_music.py ROM STATE_OR_RECORDING... [--app dwm-thor.exe]`**: the driver against the game's byte for byte, and the
  app's sound at x1.5, x2, x4 against x1's. `DWM_SOUND_OUT=FILE` writes what a test run plays (48 kHz stereo), `DWM_MUSIC_TRACE=1` what starts.
- Settings, one list (12-27): `page_opts[]` in app.c is the only source: groups, names, choices, a sentence a choice, ONLY_HD /
  ONLY_ORIGINAL (greyed). `page_list()` writes it as text, the lower screen's Menu tab reads it (nativePageList, `Choice` in
  PanelPresentation) and `DWM_PAGE_LIST=FILE` writes it on a PC (check_pc, check_touch and panel_shots walk rows by name from it).
- The lower screen on a PC (12-27): `python tools/panel_shots.py ROM OUT STEPS` draws the real PanelPresentation.java with stubs of
  Android (`tools/panel_shots/`, docker) at 1240x1080. Look at these after any change to the panel. In a battle (`panel_in_battle`) it
  goes to Party with an ENEMIES window (`put_enemies`) and back afterwards. A Library card lists the pairs that make a monster
  (`put_makers`, from the game's tables at 16:4974 / 16:4b30; `dwm-headless --breed-check` compares every pair with the game's routine).
- Auto battle also presses A on a battle's message that has waited 0.7 s (0.35 s in fast forward), never on a question (assist.h `auto_battle_message`).
- Windows updater (12-24; `src/app/update_win.c`, its window `update_page.h`): the program updates itself, no helper. Everything is made
  ready in `dwm-update` beside the exe (journal `dwm-update.txt`, `new`, `old`), the new exe runs once unseen (`--update-check`),
  then it waits for the old one to close (`--update-finish`), renames each file into place, the exe last, and starts it; the first
  picture writes "good" (`update_works`), else `old` comes back. `update.txt` in the data folder: last look, version put off.
  A release needs `dwm-thor-vX.Y.Z-windows.zip` with the folder `DQM-DWM Recomp/`, that exe name, README.txt (its first line starts
  "DQM-DWM Recomp for Windows"), LICENSE.txt and `licences/NAME.txt`: any other file and older versions refuse the zip (`name_ours`).
  After a change: builds with `-DDWM_UPDATE_TEST=ON`, one with `-DDWM_TEST_VERSION=0.2.2` and one with `=0.3`, then `python tools/check_update.py
  OLD.exe NEW.exe --release EXE` (a minute, a made-up GitHub on this machine). Test runs and `--hidden` never ask GitHub by themselves.
- A parked C call shares its globals (gb_regs, gb_bank, the register copies) with C that `gb_call` runs meanwhile: `parked_keep` /
  `parked_back` in hooks.c put them back (12-23; HD Enhanced's figures under a menu left a floor's mounds as brown dirt).
- C called from C never reaches the CPU's traps (hold-B run, glide): `tools/port_patches.py` writes
  patched copies of a few decomp files into `src/gen/patched` at build time (exact find/replace,
  fails if one doesn't match once) calling `src/hooks/assist_c.c`. `dwm-headless --run` holds B.
- `gb_hw_cycles(t)` / `gb_hw_cycles_into(t)` (hooks.c): the decomp's clock for the four timing
  routines (T-cycles; `into` stops mid-instruction, no interrupt). The core ticks before its bus
  access, so `into(t)` runs t+4 and the next span 4 less. The six timed routines (`timed_routines`
  in hooks.c) get no closing `ret` time; a gb_hw_cycles since the last access stops polling ticks.
  12-18: all six match off frame for frame (ALL C runs them). A parked C call (`c_park`) hands the
  core its own register bytes while the host frame runs (io_hw_enter/leave): before that a state or
  hash taken then held the C's copies (WaitVRAM "parted" in battles). `--hashlog` marks a frame
  "parked": the CPU waits at the call's entry while the original may be deeper (a VBlank handler),
  so the dead stack the hash zeroes is another window; skip those frames when comparing.
  `DWM_STAT_LOG=FROM:TO` prints each STAT read the program makes and each interrupt (frames).
- Party layout for the panel: `wPartyCount $ca8d`, `wPartyOrder $ca8e` (3 record numbers, `$ff` empty),
  records at `$cac1 + n*$95`. Gold is 3 bytes at `$ca4b`, low byte first.
- Thor: the top screen is display 0 and the lower screen is display 4 (a Presentation).
  `screencap -d` takes the physical ids from `dumpsys SurfaceFlinger --display-id`.
  `adb shell input keyevent` presses are too short for the game; use `--longpress`. Gamepad keycodes
  (`KEYCODE_BUTTON_A`) reach SDL as unknown keys: use the keyboard ones (`KEYCODE_X` = A, `KEYCODE_Z`
  = B, `KEYCODE_ENTER` = Start, `KEYCODE_DPAD_*`). Start the app with
  `monkey -p org.dwmthor -c android.intent.category.LAUNCHER 1` (DwmActivity isn't exported).
- Before `adb install -r` on the Thor, press `KEYCODE_HOME` and check `files/resume.state` was just
  written: DwmActivity's onPause saves it (CMD_SUSPEND); the install kills the process. Back up
  `files/settings.ini` before tapping panel settings and put it back afterwards.
- The hardware layer (registers, VRAM, palettes, OAM, banks as calls) is the decomp's
  `c/include/gb_hw.h` (with `gb_far.h`), adopted from the draft in `hw/` (the build includes the
  decomp's copy first). The port's version is at the end of `src/hooks/hooks.c` (writes through the
  bus; in shadow mode it saves and restores the machine and compares the C's writes one for one with
  the original's, from `bus_write_watch`). C runs in no time, so a repeated read of a register that
  changes on its own (a wait on STAT or LY) runs the hardware 8 M-cycles a read (`gb_hw_read`);
  `io_hw_enter`/`io_hw_leave` give the core its own register bytes meanwhile, and registers the
  hardware moved (`io_moved`) are not counted as the C's writes. A wait on memory that only an
  interrupt handler sets calls `gb_hw_yield` (agreed with the decomp 12-11): 8 M-cycles pass, and a
  due interrupt (IME on) runs its original handler, hooks off, back to the routine's own PC and SP.
  `dwm-headless --state-in S --yield-test` checks that path (PC, SP and registers come back).
  Jumps through a pointer (`gb_jump_hl`, the decomp's `c/gb_jump.c`) use `src/gen/gb_jump_routines.c`,
  which gen_hooks writes with the decomp's own `ccheck.jump_table_source`; a target with no C yet
  runs as the original (`gb_hw_missing_routine`: registers from and back to gb_regs, hooks off,
  until it returns; `--missing-test ADDR` compares that with the CPU running it straight).
  `gb_restart` longjmps out of the C and the CPU goes on at $015a. gen_hooks' `NOT_HOOKED` keeps
  the lone `jp hl` routines unhooked: JumpTable (rst $00) runs on into $0008 without a call, and
  the LCD status cases it reaches leave through InterruptExit, so hooked they never return.
  `c/gb_hw_ref.c` (the decomp's test hardware layer) is left out of the build.
- Panel tabs on display 4: x = 124 + 288·n, y=50 for Party, Farm, Library, Breed and y=115 for Map,
  States, Awards, Menu.
- Write files with the editor tools. Bash heredocs on this machine eat backslashes.
- The per-frame hash (`--hashlog`) leaves out the 512 bytes below SP. Without that, a `push af`
  leaves flag bits in dead stack and makes a routine look unsafe.
- The panel (`PanelPresentation`) draws everything through `GameUi`: pages of windows, text and
  sprites in Game Boy pixels. Its tabs window is two rows of four at the top.
- On a cold start Android can drop SDL's fullscreen flags and leave the status and navigation bars
  over the game; `DwmActivity.hideSystemBars` hides them again.
- `--sgb-dump PREFIX`, `--avatar-dump PNG` and `--ui-dump PNG` on dwm-headless write the SGB borders and every
  species' sprite frames, so you can check them by eye.
- Converted C sees the hardware registers through `io_sync_in`/`io_sync_out` in `src/hooks/hooks.c`
  (the APU keeps its own registers, so `gb_mem[$ff10..$ff3f]` is stale otherwise). Shadow mode also
  compares register writes, through `io_write_watch` in `core/bus.c`.
- Diorama (`src/diorama/`): the scene builder runs the game's `LoadCurrentMapScreen` on the machine and
  restores it. After touching it, check a replay's `--hash` is the same with and without
  `--diorama-every`. Test renders on Windows: `dwm-thor ROM --data local/diorama/data --state S --diorama
  --size 1280x720 --shot 90:OUT.png` (use a test data folder: the app writes resume.state there).
  `local/diorama/warp.py` makes a state that warps to another map, for scenes you haven't reached.
  `--shot`/`--shot-every` open the window hidden (the user works on this machine: never put a
  test window in front of them). Battles in Diorama: `local/diorama/enc_6740.state` is 8 frames before a random encounter on a beach
  floor, `battle1.state` a battle with no field scene (the meadow). Without vsync the Windows app
  draws far faster than the game runs; `--shot`/`--shot-every` make it one game frame a picture.
  Flag reports from the Thor: whenever the Thor is connected, first run `python tools/tiles/flags.py scan`
  (DWM_ADB = the adb path): it pulls new reports into `local/diorama-reports/` and lists the ones to fix
  (fix them, then `flags.py done BASE`); "Flag for manual modeling" reports go to `tools/tiles/manual/`,
  a folder each (pictures, block.png, where.txt) for the user to model in the studio: don't fix those.
  Testers' reports (12-18): the panel's Menu tab EXPORT FLAGS (`FlagExport.java`) puts every report's
  text on the clipboard as a `DWM-FLAGS 1` block (version, device, `=== BASE` + the .txt each, newest
  that fit 500 KB); CLEAR FLAGS (tap twice) deletes them. When the user pastes one, save it to a file and
  run `python tools/tiles/flags.py import FILE` (`-` for stdin): it undoes chat mangling (quotes, `>`,
  CRLF, blank lines), writes new reports with a `BASE.from` (version, device), lists them as scan
  does and makes the pictures again here (warp to the report's map and position from throne.state,
  headless frame and a hidden Diorama render, no lit block); dungeon floors are skipped.
- Diorama scene tool (12-18, Fable's design: scratchpad tool_design.md, summary here): `tools/tiles/scene.py`.
  A tileset family's catalog (`tools/tiles/catalog/FAMILY.txt`, README there) gives each tile key
  (`@PAL` when the palette changes its meaning) a role from a closed set (ground, top, face, void,
  liquid, edge, decal, stairs, object, canopy) and stamps (2x2 doors, signs: one object). A decal (door,
  sign, ladder, hatch) never changes its host's shape: structure is solved as if it were not there.
  `scene.py build MM` writes `tools/tiles/levels/MM.txt` (levels, a letter grid, a roles grid: the port
  builds from roles, not collision) and `local/scenes/MM.json`; heights from the drops between platforms
  (face rows x 8, ladders weighted), disagreements printed. Map fixes: `tools/tiles/scenes/MM.txt`
  (`fix cA-B rC-D ROLE WHAT [level=X]`). `scene.py at MM C R` (why a tile is what it is), `overlay`,
  `check` (runs the port hidden with `DWM_DIORAMA_SCENE_DUMP` and checks S1 walkable flat, S2 ground never
  a face, R3 objects not torn, R2 no towers, S9 all labelled), `proof MM [--user]` (local/proofs:
  original, overlay, game camera, side, top + checks; states in local/scenes/states/map_MM_X_Y.state).
  `tools/tiles/user_rules.txt`: each thing the user has said and the check that holds it. Process: checks
  pass, a second agent reviews the agent sheets blind, then the user gets the --user sheets.
  `scene.py states MM` makes the screen states (the party warped onto the walkable block nearest each
  screen's middle). On roles maps (12-18): mist (role m) stays on the bark as DIORAMA_MAT_MIST (232 + how
  light the game drew it) and terrain_fs drifts soft cream there (never on sides, never over anything);
  cloud puffs only for sky clouds; cloud_base gives mist plain bark (never a sign or banner). Ladders
  (role l) are read as a carpenter would: rails = columns wood (palette's two lightest) 80% of the way
  down, rungs = rows mostly wood between two rails 4-16 px apart, one wood colour (the second lightest)
  for every ladder. The mesh's floor on oblique maps is `low` (the lowest bark) - 160, and terrain_fs
  repeats the picture's last two tile rows below it (the trunk goes on down). Oblique shade is warm.
  Tree view (catalog `view tree`, levels file `view tree`, DioramaLevels.tree; user 12-18 "a tree, not a
  mountain"): bark with no platform over or under it in its column (scene.py's leftover runs) is roles
  p / n (mist on it; role_at reads them as f / m) and `apply_tree` stands each connected piece upright
  on one plane (no step, no lean; R2 skips it and the leaves on its top); a deck's front lip (role k,
  catalog `rim`) bevels where the picture has more rows than the drop, so the bark under it stands
  straight (no bands). Below the picture: `trunk[x]` (the column's bottom row is bark) sends walls over
  sky down to deep_h; elsewhere a wall over sky stops at the lowest thing in its cell (`under[]`,
  `sky_floor` in diorama_gl.c: no beams); terrain_fs goes on there only in bark (planks, rims, signs,
  ladders are DIORAMA_MAT_DECK 250, stepped past 16 rows at a time; a column with no bark there takes
  the widest run of plain bark on the bottom rows, `u_bark`). Sky cloud puffs drift to and fro
  inside their rows' open sky only. The oblique sun is upper right (the left pillar's shadow falls off
  the map). Map fixes live in tools/tiles/scenes/MM.txt (`level=` takes a letter or a height). A
  deck's rim takes the level of the deck over it. `DioramaScene.step`: 1 where a cell's height is a
  face's (a leaning face's tiny tops, lit as the face: N_UPF), 2 a backdrop (role b, catalog/fix role
  `backdrop`: 01's forest far below): its own level, no sides, drawn 1.6x out along the eye's ray
  (N_FAR: the same on the screen, behind it all, hazed and blurred, no shadow). Depth of field on
  oblique maps keeps 0.3 of the depth sharp (the tall trunk).
  12-18 round 8: step 1 (lit as a face) only where the picture the lid shows is a face; cells whose
  picture is sky are void (no fins); a pillar piece's plane is capped at the front of the deck above
  it, and the air that frees in front of a piece reaching the picture's bottom gets under DEEP (its
  sides go down, no sky slit); oblique sides take the bark swatch where the pixel isn't plain; FOV 16
  on oblique maps outside battle (24 elsewhere); oblique shadow 0.7-1.0; ladder rails 0.5x the wood,
  rungs slim. `DWM_OBL_TRACE=1` prints pillar pieces and ladder boxes. `tiles.py header` embeds only
  levels files that have levels (a file of '?' made every room flat). `scene.py states` puts the
  party on a plain floor block (not conveyors or warps). A guess at room objects from the floor
  showing through them was tried and dropped: objects get labels per tileset (stand works: 2a:00's
  bookcases). Maps 00/0b/0e/11/14/15/20/21/22 share a screen list (one place); 17 shows castle
  graphics over garbage (likely unused); 5e is a white room.
  Panel Menu tab (12-18): labels wrap, choices flow onto further lines, a scroll bar always shows.
  12-18 rounds 8-9 (map 01): a pillar piece is also capped at the back wall of a deck below it; no
  face pixel (pillars aside) stands in front of the ground at its foot (apply_levels, "a wall never
  leans out"); a lid showing the picture above its top edge is void except over the trunk at the map's
  side (`edge_trunk`: a piece touching a side AND the bottom); the column fill stops at a sky gap
  (cells of the same height past it showed the crown as loose blocks). The backdrop's lid takes the
  height the trunk beside it gives its top row (they meet there), goes on to the grid's end and, in the
  mesh, 512 past the map's side and 48 in under the trunk (terrain_fs repeats its leaves; no
  below-ground darkening, lit flat). Crown steps show leaves down their sides. Oblique shade keeps
  0.68 of the colour. The scene dump appends step, under and the material after height. The process
  is the user-level skill `pixel-to-3d` (%USERPROFILE%\.claude\skills; its source and tools are the repo C:\pixel-to-3d, `python C:/pixel-to-3d/p3dcli.py help`). Room objects: the
  labels from the 12-18 pass (55 tilesets, stand/low/inset/flat) are in materials.txt; round things
  (3c's eggs) wait for a model in tools/tiles/manual (a cut-out of the floor round a stand box was
  tried: it showed the box's inside).
  12-18 round 12 (map 01, Fable review yes): oblique maps skip the below-ground darkening and the
  foot band (terrain_fs: the trunk under level 0 went near black with a hard edge). The crown (role c)
  is one mass (`crown_h` in build_oblique): in each crown column every cell from its front back to z 0
  rises to the highest crown front anywhere (the edge pillar's), so its leaves stand upright on the
  plane of what is under them and nothing rises past them; terrain_fs repeats the picture's top 16
  rows above row 0 (fronts and sides). Oblique leaves and bark sides take one light (leaves the lid's,
  sides the fronts'). Mist fades within 12 px of a corner (`mist_fade`: a face beside it in its row on
  another plane) and is softened 9 x 9 on the CPU in build_colours (the shader reads one sample; its
  edge goes warm tan, not grey). A lip tile (role k) the game walks on is DIORAMA_MAT_DECK_LIT (251):
  lit as the deck, every pixel.
  **No Thor builds or installs until the user has reviewed proofs and says the rendering is solved.**
- Diorama cliff maps (12-18, "oblique": the great tree, map 01, tileset 2a:08): a point at height y on
  ground row z shows picture row z - y, so bark stands upright under the ledge it belongs to and the
  ledges are flat (`build_oblique` in diorama_scene.c: `height[]` int16, `lift[]` per picture pixel;
  diorama_gl.c `u_oblique`, sprites `rise`). Its layout comes from a levels file
  (`tools/tiles/levels/MM.txt`, README there): a letter per tile (its level's height), seeded by
  `python tools/tiles/levels.py seed MM` from the game's own data (walkable areas = platforms, a ladder's
  length = the drop), `levels.py overlay MM` (local/tiles/levels_MM.png, the map tinted by level: read
  this, not a 3D shot, to judge a layout), `levels.py check` (a sign or door split across levels).
  `tiles.py header` embeds them. Test views without blur or clouds: `DWM_DIORAMA_VIEW=PITCH,YAW[,ZOOM]`
  (`15,70,2.2` from the side). On these maps the sun is in front and the shadow box follows the view's
  height. materials.txt `oblique` (every unlisted solid tile a face), `face=`, `ladder=`, `cloud=`
  (drawn as the tile beside it, plus drifting cloud puffs in their rows: DioramaScene.cloud, kept behind
  ledges and clear round the player), `sky=` (DIORAMA_MAT_SKY: the clear colour, not a plane). Farm posts
  are cylinder props from `tools/tiles/make_posts.py`. Map 3c's eggs are 1 px cube props from
  `tools/tiles/make_eggs.py` (12-22; `propmesh.py`: voxels to merged quads, picture coordinates only; lit DIORAMA_PROP_FIGURE, the black
  outline a shell DIORAMA_PROP_RIM drawn where it faces away). 00's throne is `make_throne.py`'s too (12-22;
  `models/throne.baba.json` is the earlier studio model, no longer what ships). 1b's is `make_throne_1b.py`
  (its outline is read from `local/tiles/map_1b.bin`); a big monster on a prop is one figure (`big` in build_sprites). A Fable review of every map's render (12-18,
  scratchpad audit) agreed: faces upright, never painted on lids; round things lathes; stairs ramps.
- Diorama materials (water, leaves, bush, mound, the shapes stand, low and inset (a window or door in a wall, drawn upright on its front), flat (a floor that sprites over it lie on: a warp's swirl), and `model` lines: a height per tile for a piece of furniture) come from `tools/tiles/materials.txt` per tileset and
  tile, not from colours. To fix one: `python tools/tiles/tiles.py labels TS` (tile numbers on the
  map), `tiles.py set TS MATERIAL TILES` (or `-`), `tiles.py header`, rebuild. The dumps it reads
  (`local/tiles`) come from `tools/tiles/harvest.sh local/diorama/throne.state` and
  `harvest_floors.py local/diorama/enc_6700.state`; a garbled dump (map 17) means the warp hadn't loaded.
  12-19 rooms: a tileset line's token `room` (every indoor map's) makes `upright_walls` (diorama_scene.c)
  stand a plain wall's bottom rows upright at its foot (u_facade, `step` 3 at the foot row) and its
  lid show the rows above them (a back wall from the map's top: 16-32 rows, one height per stretch;
  an inner wall 16 rows and stood forward so what is behind it shows); insets there are plain wall
  and cards there get no `card_back`. Card cuts: `card.WAY=` in materials.txt forces a way (colour,
  pattern, ref, edge, whole, under, outline); hand masks per prop are `tools/tiles/cutmasks/TS.txt`
  (`python tools/tiles/cuts.py mask MM C R W H NAME --way WAY`; `#` kept, `*` kept and glowing (a
  flame, alpha 0xfc), a prop's top row starts a new card in a stack: 3b's audience). Their second
  column is the picture in 4 levels for editing: game graphics, keep it out of commits.
  `python tools/tiles/cuts.py STATE OUT.png` (`DWM_CARD_CUTS`) shows every card's ways side by side.
  12-22 rooms: `dais=` labels a low platform's stepped sides, front and stairs (`raise_daises`: 6 px high,
  flat top, figures rise on the slope; its top needs no label). The room's outside tile is read from the
  tile's own pixels (v->rgba is built after the heights). `card_ground` picks the plain floor under a card
  from the pixels cut away from it. A prop with `"ground": "wall"` hangs on a room's wall, which keeps its
  shape (`make_torches.py`: map 23's bowls and flames). Rules for rooms stay behind `v->room`, so the
  outdoor maps don't move. After a merge that touches the scene builder or labels, render every room and
  compare with the renders from before it, run `scene.py check 01`, and compare map 01's
  `DWM_DIORAMA_SCENE_DUMP`: it must be byte for byte the same. Water, swirls and clouds always differ.
  `DWM_RENDER_JOBS=N` limits `scene.py proof`'s renders at once.
  12-22 round 20 (`upright_walls`): a back wall starts under the outside's black (`outside_top`); the side
  walls end where it stands (`wall_cut`: no horns, no black blocks); a beam goes on over bookcases against
  it; a front wall one tile deep stands 4 rows forward with floor behind it, a thicker one is a quarter
  high where furniture is right behind it. A sky that is a pattern goes on round a room (`sky_x`: 47).
  12-22 round 20 labels (materials.txt's head lists them): `low.counter`, `dais.down`, `inset.glow`, `flat.steps`;
  per tileset `ground=TILE` (the floor under its cards), `front=N` (low walls from tile row N on), `place=sky` (open
  air: no water label allowed, `scene.py check` W3).
  12-22 outdoors: 04 (the farm) and 02 are platforms on a treetop: every blue place is sky, never water (the user).
  Their clouds are the game's own cloud pixels, softened, drawn first (`v->bank`, `bank_fs`; `bank_[]` is their tone:
  0.92 washed 04 out, 0.83 was grey); 01 keeps the old puffs. The forest (53, 61-64; `v->hangs`): trunks cut to the
  drawing on open ground, crowns over them, the drawing's tan laid as dark warm shade between the trunks, the sun's
  shadow tinted the same. The user approved both looks, shade and clouds
  included: `local/scenes/diff/approved_1222_final/`; show them any later change. 44 / 4b: one sheet of lava or swamp
  (`moat`, N_MOAT). Top faces with a flag in bits 11-12 of the mesh's normal code: N_SKY 3, N_MOAT 2.
  12-22 round 20, later (materials.txt tokens; tiles.py keeps each in its own slot): `forward=N` (a front wall stands N rows
  forward: 54 / 55), `climb` (a strip up a cliff goes on over it: 60, 65-67), `shade=warm` (33's sand), `shaft=N` (18: the
  well's wall from row N stands upright, `raise_shaft`; who climbs its rope rises with it, `diorama_lift_at`), `flat.sunk` (4d's
  low ground). `DioramaScene.red_floor` is a red room's own warm shade, read from its floor. `sky_h` (3e): a sky that changes down
  the picture, mirrored above the picture's top. `UprightRun.twin` (12): a wall drawn twice is the upper room's rail and the
  lower room's wall. A room card wider than it is tall casts its shadow from under it. New generated props: `make_bark.py`
  (07), `make_beds_05.py`, `gargoyle_49`. Cut masks are git-ignored: when a worktree adds or changes one, copy it over by
  hand (compare with `cmp`; `cp -n` keeps the old one: 1b's table was cut wrong) before `tiles.py header`.
  `place=sea` (46: the user says its blue is water): the map's water goes on all round it (`DioramaScene.sea`, N_SKY quads).
  `land.sh "MESSAGE" SNAP [NEXT_TIP]` commits a checked merge, keeps its renders as the next baseline and merges the next tip.
  Merges of Diorama work: helpers in `local/diorama-work` (`full_checks.sh NAME BASE`: hashes, map 01's dump, every room and
  dungeon against `local/scenes/diff/BASE_*`, a sheet of pairs). `DWM_THOR_EXE=PATH` makes `scene.py proof` use a frozen
  copy of the program. Pictures for the user go on their private "Diorama proofs" page (`gallery.py` builds it).
  12-22 rounds 21-22 (materials.txt tokens): `inset.seat` (47, 4d: a throne in a wall that figures sit on), `flat.hole` (50, 5a,
  5f: a round hole, whole on the floor), room token `glowing` (48, 49: its flames light the floor). `make_town.py`:
  32's little town, one prop. `DIORAMA_PROP_SHADE` (13): a prop's face in shade. `DWM_NO_PEOPLE=1` leaves the figures out of a test
  render. Shadows on cream floors are a warm brown (`cream_floor` in diorama_scene.c, how warm in `v->dusk`). Test runs (`--shot`,
  `--shot-every`, `--press`, `--poke`, `--flag-test`) print any error and exit 1, never a box; still give them a `timeout`.
  12-23 round 23, scenes: while a script runs (over 80 frames, or on a new map) Diorama's camera keeps to the game's own screen (`stage` in
  scene_build, 4 px a frame, no glide between maps; `v->sharp_z` is the row in focus). `script_leap`: a script walks the player straight up
  over a room's wall (Terry's leap into the drawer): in the air before the furniture; hops from the script's tables are `script_hops`.
  `light_on`: palettes brighter with black still black: the map drawn in them
  (08's pulses). `whole_at_edge`: a scene's people keep their last whole figure over the game's screen edge. world.c `acted`: a scene's actor isn't drawn again as another screen's person. app.c `message_on_top`: the message box
  goes to the top when the game's own is there and the player would be under it. A service's windows that would cover
  the people go to the display's left (`people_under`, `aside_left`). `dwm-thor --replay NAME --shot-every` renders a recording.
  12-22 round 21: `raise_upper` (map 12): a wall drawn twice with stairs beside it makes the room behind it an upper
  floor. Everything is built on one level; `v->lift` (each cell's floor) is added when drawn (`chunk_up` in the shaders,
  `diorama_floor_at` for figures, cards, camera and battles). A shaft's open dark counts as the room's outside (18).
  12-23 round 23 (materials.txt tokens): `air=L,R,TILES` (with place=sky: open sky between columns, 45's palace, `make_palace.py`),
  `empty=N,..` (screens nobody comes to are the dark outside: 2f), `short` (back walls only two tiles tall stand upright: 09).
  Gate floors (`gate=face` on 28:00-0f): a wall's front stands upright, its top is flat, its back row is open ground (`gate_walls`, `gate_lid`,
  `gate_colours`), a battle clears whole blocks (`gate_arena`). A prop's light codes go up to 17: the vertex shader's limit is 0.069.
  Props: ground `"beside"` (the ground to its left goes on under it: a table on a rug), `"tops": 64 + H` (a bed: whoever is
  exactly on it lies in it), DIORAMA_PROP_DEEP (fades into the cloud below). `make_terry.py` (2f; reads its hand mask
  cutmasks/2d-1a.txt), `make_halls.py` (09). A battle never stands in a prop with ground `"none"` nobody stands on (`no_floor`).
  12-23 round 23: `tools/tiles/far.txt` (scenery behind a map drawn from its own tiles, `draw_far`: 4a's mountains, 3a's sky);
  catalog roles `slope`, `brink=1` and scene fix `keep` (catalog/README.md); 4a is a roles map (a cascade of paths). A battle there
  stands on two stretches of the path (`step_cost`, `battle.up`). `DioramaScene.endless`: a map that is one tile over and over (5e, all
  white) goes on out of sight, with little bloom. Water, clouds and swirls differ from run to run with the same program too.
  12-23 round 23, polish (materials.txt tokens): `place=round` (44, 4b: the lava or swamp round a platform goes on all round the
  map in its own tiles, `DioramaScene.round`, with the bridge or path that leaves it; no token, it ends at the map's edge),
  `sky.face` (47: rock hanging in the open sky under a room), `side=leaves` (02: the leaves down the meadow's right side lie along
  its edge; 04 is left as approved), `head=N` (48: the field's camera looks N pixels further up, room for a tall boss).
  Figures: `u_least` in sprite_fs, a figure takes a third of a shadow at most (its shadow on the ground is whole). A big monster
  is one figure (`big` in build_sprites): three sprites or more in a row of one picture mark it, all that touches it in its
  palette joins; in pieces each row stood on its own feet and it was squashed into the ground (43, 3c, 4a, 4c, 4e).
  `cream_floor`: bright cream with grey lines is warm too, props' ground takes the room's average. `u_void` (composite_fs):
  the dark round a room takes a third of its bright edges' bloom; 4a, 4b and 44 have 0.45 of the bloom. `mend_seams` (4e): faces go on across the screens' seam.
  `scene.py check 4a` says S1 / S2 FAIL: its levels file is drawn by hand and the check compares with scene.py's own guess.
- Treasure chests (12-24): the red Dragon Quest chest everywhere in both HD displays, our own model (`make_chest.py`: Diorama's solid, HD Enhanced's
  16 x 16 picture in `src/diorama/chest_art.h`, its colours Game Boy Color ones). Gate floors: `floor_chests` reads the game's list ($d793) and the game's
  own sprite (tiles $18-$1f, palette 0) is left out (`chest_sprite`); drawn as near as figures (`u_near_by`). Rooms: a prop per tileset (`TILES` in
  make_chest.py) and `flat_map_chests`. No black along the seam: it read as half open. ORIGINAL and the maps' star are the game's.
  The look is the user's choice (their yes, 12-24): one 16 x 16 drawing (`SHUT_ART`, `OPEN_ART`, 7 colours) for both displays, raised a pixel a
  map pixel, no outline. A finer model was turned down ("too high quality"): never raise its resolution. 2a:00's opened pair is `PAIR_ART`
  (darker outer columns, or the two read as one). An open box needs its front wall's inner side, or the sun shines out at its foot.
- Coverage (12-23): `python tools/tiles/coverage.py check` lists every place, battle and scripted scene nobody has looked at (read from
  the ROM's own tables; marks in `tools/tiles/reviewed.txt`). Never say everything is reviewed unless it exits 0. `watch_scenes.py run ID` plays a scene.
  The message window goes to the top only where it hides fewer people there (`message_on_top`), never over an arena's crowd or in the sky palace.
- Windows on windows (12-24): `python tools/check_windows.py --exe EXE` (hidden; `--quick` a minute, `--only TEXT`) after any change to where a
  window goes: `DWM_WIN_CHECK=1` prints each picture's windows by kind and every pair where one stands on another. The message box goes to the top
  only with no other window open (`message_company`) and no service ahead in its script (`service_ahead`). In a battle the party's boxes keep clear
  of the windows at the bottom (`battle_boxes_clear`).
- Flashes as you walk (12-23): `python tools/check_flicker.py` (35 s, hidden; exit 1 on a flash) after any change to diorama_gl.c's
  light, water or post passes; no still shows them. The one found: the glare (composite_fs shafts and ghosts, towards a point off the
  picture's lower right) read the bloom clamped at the edge, so one bright corner pixel stood for everything past it, and with each step of
  the camera it was ground or not: the whole picture went 6 of 255 lighter and back. The picture's buffers now go on mirrored
  (`target_make`). v0.1.3's guard against NaN in the bloom doesn't touch this (and the buffers are 8 bits a channel: no NaN is stored in them).
  Test switches of the Windows app, hidden and silent: `--replay NAME` (the app's own recordings; `--skip N` game frames first), `--pace HZ[:real]`
  (the app's real loop on a clock of that rate; `--shot` alone runs one game frame a picture), `--flicker FILE` (a line a picture, FILE.bin the
  patches); `DWM_PROBE_FLOAT=1` counts values past white and NaN in half-float buffers.
  12-23 round 23 figures (diorama_scene.c build_sprites): only a warp's own swirl lies down (`world_swirl`: the object with sprite
  $4d), on whatever block; one on a flight of steps (`flat.steps`) stands on its middle step (`steps_on`); the party is ordered by
  its places, the player first; figures on one spot that aren't known apart keep the game's sprite order. `doorway()`: an
  open doorway drawn in a wall stays in its front (03). `u_near_by` 20: who stands right behind a wall is drawn whole.
  `python tools/tiles/figures.py OUTDIR STATE...` lists every figure the scenery hides, that lies down or whose feet are off the
  ground (`DWM_FIG_SEEN=1`; FEET on steps and on two-part monsters is a false alarm). New warps' swirls are labelled `flat`.
  12-23 round 23, later: `shade=none` (4c: faces keep the drawing's own colours in the shade, `u_plain`), `haze=TILES` (4c's dome: a far glow's
  dither made one soft glow, `soften_haze`); a front wall up to a block wide is low, not whole, where a flat thing (24's warp) lies behind it.
- Diorama props (a throne) are modelled in Big Baba Asset Studio (`C:\big-baba-asset-studio`, the
  user's private repo, branch `dwm-art`; commit only when asked): `tiles.py art TS ANCHOR W H NAME`
  makes the picture (`local/models`, game graphics: never commit), the studio exports
  `tools/tiles/models/NAME.dwm.json`, then `tiles.py header` and rebuild. Test the studio hidden:
  `STUDIO_TEST=script.js STUDIO_SHOT=out.png ./node_modules/.bin/electron .` (test runs draw
  offscreen, no window). The user's installed studio (Program Files, now 1.5.12) is 1.5.2, whose source
  isn't in that repo, plus the DWM changes: that source is the worktree `C:\big-baba-asset-studio-1.5.3`
  (uncommitted, node_modules a junction to the repo's). Rebuild and reinstall from there
  (`electron-builder --win nsis --x64`, then the installer with `/S /allusers`: the user approves
  the admin prompt). That is their only install (the AppData copy was removed on request): never
  install with `/currentuser`, it makes a second copy. `dwm-art` alone (1.4.x) would drop 1.5.2's work.
  Generated props (12-22, round 19): `make_torches.py` (map 23's bowls, `"ground": "wall"`: hung on a
  room's wall, which keeps its shape) and `make_roofs.py` (map 3f's house and church, 45 degree roofs).
  A textured face's rgb is how it is lit (diorama.h DIORAMA_PROP_FLAME / _GLOW / _WALL); a flame's or a cross's
  outline is a hand mask of its tiles (cutmasks/2d-02.txt, 24-00.txt; "alone": its card never runs on
  into another thing's). Keys `---` are not the prop's (ground, trees); cards and insets all inside its
  tiles are dropped. A prop over 40 high on a map seen whole is seen through a 10 degree lens from
  further back, all of it in the picture (`fit_props`, `TALL_FOV_DEG`; a battle there blends to its own 24).
  `"ground": "plain"` (`make_boulders.py`: map 33's balls) lays the plainest floor near it under the prop, never
  what is in front, and takes the floor's colour off the edge of the wall beside it.
  `"none"` (`make_roots.py`: map 08's root wall, bent round the throne, and its floor) leaves nothing in its
  tiles but the mesh, the map's own floor there gets no sides (`v->bare`), and the 10 degree lens stays close;
  `"cut": true` with no mask cuts the background by its colour; `"tops": N` lets figures
  stand on it up to height N (a seat, not its back). `make_pots.py`: map 02's stall (one prop with its mat, the
  picture lying flat under it) and map 04's jar.
  Battles keep every battler whole (12-22, `place_battle`, `clear_sight` in diorama_scene.c): lines from each one to the
  battle's camera against the props' meshes and the cards. A thing too big to leave out (`big_prop`) moves the battle
  to the nearest place it hides least; small ones in the way are left out until `restore_field`; what a big one still
  hides is drawn over it (`depth_z`). `DWM_ARENA_TRACE=1` prints it.
  On 4e's pillar (`battle.ledge`, round 20) `place_on_ledge` takes both lines to its top, closer together, at that
  height (`v->battle_y`: the cards, the camera and the party's boxes read it); nothing is levelled there either.
  In a room (`battle.whole`, round 20) nothing is levelled: `place_battle` looks for the spot where both lines stand on
  floor (`room_cost`), a dais is stood on, a pool under a battler becomes the floor beside it (`pave_feet`), a wall
  leant into or a low step before the feet is drawn over (depth_z). Only a room with no such spot (37) is levelled where
  the battle was (`clear_arena`). Islands (02, 04) move a battle off the sky and the hanging leaves (`off_island`); a
  small thing drawn flat under a battler outdoors goes (`pave_thing`: a tile the map has four times at most). A
  platform in a moat (44, 4b) counts as a room: one block of floor under a battler past its edge. An
  island's crumble chunks are closed 20 deep, not to its cliffs' feet (`chunk_floor`, diorama_gl.c).
  12-23 round 23, gate floors (tilesets 28:00-0f, one set of block numbers; token `gate=face|drum|peak`, `gate_walls` in
  diorama_scene.c): walls as the picture draws them, 08's columns and 0b / 0c / 0f's mountains things of their own
  (`DioramaScene.heap`, `build_heap` in diorama_gl.c). A floor's screens are made one by one, so a wall's first row can end at a
  screen's edge with no front: it is a wall half as high there. `DioramaScene.glow` turns the bloom and glare down (0f).
  The mountains (12-23, the user's choice "6B"): steep spikes, two or three a block, higher the further in from open ground, each two
  faces with the drawing's own colours (`build_heap`, `gate_colours`). One broad mountain a block (088ddeb) was built and turned
  down by the user: a reviewer who finds the spikes busy doesn't undo that.
  12-23 round 23, arenas (`make_arena.py`: 5d's tournament stage, 52's coliseum): one `"none"` prop as big as the screen, the
  walkable floor the map's own (`---`). Keys `***` (KEY_CROWD) are the spectators' blocks: `crowd_colours` cuts whoever is drawn
  there to the black outline each time the colours are made (no masks; both crowds and the animation follow) and writes the seats'
  pattern under them, which DIORAMA_PROP_CLOTH faces show. A prop wider than 128 crumbles a face at a time. `place_in_arena`: the
  match is in the middle, nothing levelled. In tests a battle needs real enemies (`--poke FRAME:da02=2`, templates from da03):
  template 0 is all zeros, a DrakSlime with no HP that is never drawn. The crowd moves under a message too (`crowd_moves`: the
  seats' tiles alone are read again; everything else keeps its colours then). DIORAMA_PROP_GROUND: a face with the floor's picture
  and light, for sand past what is walked on (52). 5d's stands are steps (`TIERED` in make_arena.py; `--flat`
  gives the earlier ones): their tops and fronts are pictures `crowd_colours` puts in rows 16-47 of the crowd's part of `rgba`. 52's three matches: teams at da03 (first), d9d1 and d9d9, two bytes each.
  12-23 round 23: `make_cave.py` (06's gatehouse, a `"none"` prop): the drawing is kept whole, nearly flat, leaning back a little; as a dome
  or with every stone rounded it was smeared (two blind reviews).
- Sprite sheets: `tiles.py sheetdump` writes every map dump and the monsters to `tools/tiles/sheets/`
  (game graphics, in .gitignore: never commit or upload). The studio's File > Open Sprite Sheet
  (src/sheet.js) boxes a section: the model keeps the sheet path and `rect`, and a map section's
  export carries `keys` (all its tiles), so the port places the prop only where every tile
  matches (`keys_at` in diorama_scene.c). Monster sections model but don't export (no port support).
  `tools/tiles/assets.py` (run by sheetdump) adds every other asset from the ROM, a folder each:
  tilesets, monsters (field sprites, portraits, named), people, font, menus, battle, sgb.
- Studio tile cards: "Split into tile cards" makes a `card` part (geometry.js: w, h, bend, curl,
  depth, an `artUv` attribute) per untrimmed 8x8 tile with `dwmRect`; its picture mapping is
  `card` (gbart.js mapOf, shader mode 3), exported as pixel UVs the port's prop shader reads as is.
  A card is voxels: only the pixels the trim keeps (`_cardParams` in viewport.js passes them as
  `solid`), each a column `depth` deep (Z scale stretches it) with sides in its own colour.
  Snap to Floor (End, `snapToFloor` in app.js) rests the lowest visible vertex on y = 0; the
  toolbar's Floor toggle (`app.floorLock`) does it after each change. With several parts of one
  shape picked, the turn/size gizmos and the inspector's rotation, scale and shape settings change
  each in place (viewport `_inPlace`, inspector `sameIds`).
- Studio sculpt blocks (`src/sculpt.js`, shape `sculpt`, Sculpt on the left rail: tools in the left
  panel `#sculptPanel`, `renderSculptPanel` in inspector.js): voxels a game pixel each in `node.vox`
  ({x, y, z, wrap, bits base64, pw, ph, ox, oz, px, py, sd}: pw/ph the piece of the picture, px/py
  its corner in the whole picture (a converted card's tile), ox/oz the grid cell of the piece's
  corner, so the grid grows past its edge without moving, `voxApply`; sd the cube sides' depth).
  wrap `front`: the picture running through the block; `cube`: on all four sides (back read from
  behind, sides across the depth); `game`: as the game draws it; `top`: straight down. Each face is
  one picture pixel (flat), exported like a card (map `card`, dwmRect the whole picture): the port
  needs nothing new. New blocks (`voxShape`): Stone (front), Cube (both outlines), Puff (inflated
  from the outline), Round (a disc per row), Game outline. Any part sculpts: in Sculpt mode the first
  press turns the picked part into voxels in place (`sculptConvert`: a card from its kept pixels and
  depth, `voxFromCard`; other shapes `voxelizeTris` in model space), one undo step of its own.
  Tools: Grab (`grabVox`: pull / push the surface from the stroke's start, soft falloff), Erase, Add,
  Smooth (`smoothOps`, majority of 26 neighbours); keys G E A S [ ] M. Viewport `_sculptPointer` takes
  left drags on the picked part (`hooks.sculptTarget`, Sculpt mode only), one undo a stroke. Tile
  cards: param `wrap` 1 (Tile card panel, Sides) puts the picture on the back and the left / right
  sides, each piece one pixel's colour; "Make it a cube" sets depth = width with the wrap.
- Studio picking (viewport `_pointer`): the Select tool (V, `app.gizmo` 'select') hides the handles;
  a left drag draws a box (`pickBox`, `hooks.onSelectBox`, Shift adds), middle-drag orbits. A click
  where you just clicked picks the next part behind (`pickAll`); a click on a handle that doesn't
  drag picks the part under it. Handle size: `setHandleScale` (- / =, the view bar's Handles menu,
  localStorage `bbas.handleScale`). Cards: "Split into cards" takes a size (8, 4, 2, 1 px,
  `splitIntoCards(size)`); `splitCards(size)` splits the picked cards in place (Tile card panel).
- Studio speed with many parts: the viewport merges all card parts into one mesh per material
  (`_rebuildBatch`, `batchGroup`: the originals hidden but still picked and exported; the parts
  being dragged stay out), the parts tree draws only its visible rows past 300 (`drawTreeWindow`),
  and a pick holding more than 48 parts draws their boxes as one line set (`_refreshOutlines`).
  `t25`-style check: 1818 pixel cards render in ~4 ms, 34 draw calls.
- Studio Auto 3D (Sculpt panel tile, Game Boy art card button; `voxAuto` in sculpt.js,
  `newSculpt('auto')`): a creature or person (`artKind`: kind monsters/portraits, or the path) is a
  Puff; a tall picture the same left and right a Round; a map prop a staircase in game wrap, each
  column read bottom up, a stretch between black outline pixels that is lighter than the one under it
  a top (going back), the rest walls (going up), smoothed over five columns.
- Studio joints: the joint card moves a joint's point and leaves its parts where they are
  (`moveJointPoint(id, 'middle' | 'bottom' | 'origin' | [x, y, z])`, the Point row; Pivot only does it
  by dragging). Floor (`app.floorLock`, its own top-bar group) works in every mode: in Animate
  `snapToFloor` keys pos at the playhead, in Scene `liftActors` (scene-ui.js) lifts the actor.
  Colours: Copy colour / Paste colour / Paste look (`copyColour`, `pasteColour` in inspector.js,
  Ctrl+Shift+C / V; a #RRGGBB on the clipboard pastes too).
- Coffins (12-23, Diorama battles only; the user: allies only, enemies keep their embers): one of the party that falls
  becomes the coffin of the walking party (`coffin_rgba` in avatar.c: sprite 1, read from the ROM) until it is revived.
  `GONE` in battle_fx.c times it: 20 frames after the blow's number, from the look-ahead (`ev.fell`), the game's own
  collapse (action state $1a on its target, a second before the status byte says 1) or the status byte; `battle_fx_fallen`
  is what diorama_scene.c draws. A state loaded or a rewind shows the status byte at once, with no change played.
- Battle effects and fast forward (12-24, a tester: the Dragon's breath drew nothing): `battle_fx_frame` (app.c, after every game
  frame, Diorama) copies the battle's memory and `battle_fx_update` plays the copies one by one, then draws once: with one look a
  picture, fast forward at 30-40 pictures a second skipped the frames that end an enemy's action and its next effect never began.
  Anything that reads what the game did goes in `fx_step`, anything drawn after it. Effects run on their own clock
  (`battle_fx_haste`: 2x at most up to x4, 2.8 at x8, 4 at x16); `gs`, `g0` and `_g` fields are game frames. A plain blow's number is kept
  when it strikes (`atk_said`). Breaths (`breath(s)`: $5c-$63, $6a-$6d): lean back, blow, settle; `stream` is what comes out.
  Battlers with depth_z 150 (small rooms) and their effects share the front 2% of the depth, in their own order.
  Test effects at x2-x16 with 60, 40, 30 and 20 pictures a second and late pictures, and with an effect just before the one looked at.
  The seven moves the game draws nothing for (12-24, proposals): Beat, Defeat, Sacrifice, HighJump, K.O.Dance, LegSweep, BigTrip have
  scenes of their own in battle_fx.c. Each target's result is read from the game before it shows (a fall bursts, a target that holds
  fizzles). To test your party's death moves poke `$db73` to 0: at 1 (scripted fights) they always fail. HighJump's airborne mark is
  `$db06+8s & 0x0c`, a trip `$db05+8t & 4`; both last past the move's own turn.
- Heat (12-24, a tester: the device runs warmer than with the first version). Measured on the Thor, v0.2 to this: Diorama's
  graphics chip busy on the farm 78% to 19%, a battle 56% to 24%, a gate floor 76% to 35%; about 60% fewer instructions in all
  three displays; the same 59.7 pictures a second. What holds it, and what breaks it:
  - `src/core/tick.h`: one machine cycle is one inlined function; dots where nothing happens are one step (`ppu.c`), and the sound
    unit runs late (`gb->apu_lag`): **code that touches `gb->apu` in the middle of a frame calls `gb_apu_sync(gb)` first**.
    `dwm-headless --statelog FILE` writes a hash of the whole machine and of the sound each frame (FILE.aux: ghosts and scene):
    compare it with the program from before after any change to the core or the hooks.
  - `terrain_fs` is built once whole and six more times with fixed constants (`TERRAIN_KINDS` in diorama_gl.c); `terrain_kind()` picks
    one only when every constant holds for the map. **A new uniform or map rule in terrain_fs has to be looked at there**: a kind
    that folds it away draws the map wrong. `DWM_TERRAIN_KINDS=0` draws all with the whole shader, `DWM_SHADER_TRACE=1` names the kind.
  - An island's sky and clouds (02, 04) are drawn after the ground, where it is empty; the sun's glare in a pass of its own.
  - Every Diorama program is built at launch (`diorama_gl_ready` before the main loop): about half a second the first time after an
    install, 15 ms later. A program made at its first use is a hitch in play.
  - `tex_put` (app.c) sends a texture only when its pixels changed (all again each 60 pictures and after a reset): a texture it
    serves is never also written with SDL_UpdateTexture. `env_once.h`: getenv is asked once.
- Diorama's own settings (12-30; SETTINGS under DISPLAY, `ONLY_DIORAMA`: grey in the other displays; `diorama_look` in diorama.h, set
  before each `diorama_gl_draw`). Detail (`diorama_detail`): Light draws the 3D picture at 3/4 of the size each way (`w`, `h` in
  diorama_gl_draw are its own size, `out_w`, `out_h` the display's), nothing mirrored in water, no sun shafts and ghosts. Full has to stay
  the picture it was, pixel for pixel: compare with `--pace 60 --shot` (without `--pace` the clock is the real one and two runs of one program
  differ; the party cards' small pictures always go by it). `DWM_GPU_TIME=1` prints the graphics chip's ms a pass every 300 pictures: at
  1080p a big chip idles at a low clock and the numbers jump, so compare at 3840x2160, in turns, the lowest of three. RTX 3070 at 4K, Full to Light:
  04 1.01 to 0.70 ms, 46 (water) 1.85 to 1.02, a battle 1.19 to 0.76. Not measured on a slow device.
  Miniature blur (`diorama_blur`): Soft takes half of the blurred copy (`u_most`), Off makes none: what the bloom is made from is
  blurred at the bloom's own size then, so the light stays the same (made from the sharp picture it all got lighter).
  Camera distance (`diorama_distance`): Near 0.8, Far 1.3 times as much of the map across. Battles stay at Standard (from nearer the
  party's boxes come over the monsters and the command window), Near steps back to Standard while a scene is played (`v->staged`), and
  whether a tall prop's map gets the long lens goes by Standard's view.
  `slow_note` says Light first, then HD Enhanced (`slow_told` bits: 1 the note up to 0.3.1, 2, 4).
- Shimmers (12-30, battle_fx.c, drawings $36-$3c, `fx_shimmer`): the moves that strengthen or weaken and had no drawing (the original shows
  none on either side). Rising, on whoever it helps: ChargeUP 41, SuckAir 43, Focus 54 (orange); Ironize 2a, Cover 88, Guardian 89,
  Defence 8d, StrongD 8e, SuckAll 8f, BladeD 90 (blue); SideStep 77, Imitate 7f, TailWind 8a, StormWind 8b, Dodge 8c (green). Falling,
  on whoever it hit, only when it worked: Radiant 73 (white and grey), EerieLite 74 (violet), UltraDown 82 (Sap's cyan), WarCry 7d (red). Arrows over the head say which way it
  goes (up / down, as Upper and Sap); falling ones have a broken ring that closes in. PsycheUp 56 is an attack (1.5 times, last in the turn): none. `soft_step`
  starts them from the battle's own marks ($db02 + 8 * slot), not from the messages: the ones on oneself say nothing after their name.
  Still without: LifeSong, Surge, ThickFog, Whistle, Chance, the calls and summons, Run and plain hits (not buffs or debuffs).
- Touch controls (12-27, Android; issue 1): `touch.h` (settings, the layout in millimetres, `tl`: where every button and the game's windows
  go), `touch_input.h` (fingers, drawing), `touch_edit.h` (the layout editor: SETTINGS, Touch controls, Edit layout; saved as `touch_layout=1` and
  a line a button: corner, mm, mm, size, shown). Auto: a touch brings them, a controller's button or a key sends them away; with them away the
  picture is the same as without them. While `touch_ui` is set windows keep between the thumbs (`tl.l`..`tl.r`, `touch_fit`), the party's cards
  and the minimap along the top. On the PC only for tests: `--touch PIXELS_A_MM[:L,T,R,B]` (cutouts), `--finger FRAME:FINGER:X:Y[:HOLD[:X2:Y2]]`;
  `python tools/check_touch.py --exe FILE` (10 s) presses through it all. `SDL_RENDER_DRIVER=opengl` for hidden runs: with the monitor asleep
  the usual renderer runs a few pictures a second and check_pc.py runs out of time.
- 12-27 (for v0.3.1): the game's own effect sprites (`fx_rgba`) are placed by `battle_effect` (app.c), both HD displays: the Game Boy's row 96
  is the enemies' feet, and the effect's place (wBattleEffectPosition $db54, how many $db75) its monster; $2c, and $15 for skill $c5, one on each.
  The original never draws an effect on the party's side (PickBattleEffectForAction), whoever acts. `DWM_FX_TRACE=1` prints each. Diorama has its
  own effect for every action that has one, so there it is only a fallback. Figures behind a bank of the gate floors 0d / 0e (the first gate's)
  are mirrored in the water again: v0.1.7 had taken it out on a review, the user wants it.
