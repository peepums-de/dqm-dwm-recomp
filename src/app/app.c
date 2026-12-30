// DWM Thor: the app. One SDL3 program for Windows and Android (the AYN Thor).
//
// It runs the game on the engine (src/core) with the converted routines as C (src/hooks), draws the
// picture on the main screen, plays the sound, keeps the battery save and a resume state, and
// drives RetroAchievements (src/ra). On Android the second screen is a Java panel
// (android/.../PanelPresentation.java) that reads the game's state and sends commands through
// the JNI functions at the end of this file.
//
// Desktop: dwm-thor [ROM] [--data DIR] [--hooks off|on|shadow] [--import-sav FILE] [--no-resume]
//          [--ra-login USER PASSWORD]
//   Opened by a double click it asks for the ROM the first time (desktop_pages.h) and keeps where it is.
//   keys (SETTINGS, Buttons changes them): arrows, Z = B, X = A, Enter = Start, Backspace = Select, C = menu,
//         Tab = fast forward on or off, R = auto battle on or off (in a battle), F2 = save state, F4 = load state, F3 = SGB border,
//         F5 = hooks report, F6 = screen filter, F7 = Diorama, F11 = full screen, Esc = SETTINGS, or back
//   tests: --state FILE (start there), --diorama, --size WxH, --shot N:PNG (save the picture after N
//          frames shown, then quit)
#include "core/gb.h"
#include "hooks/hooks.h"
#include "hooks/ff_music.h"
#include "core/sgb.h"
#include "app/avatar.h"
#include "app/rewind.h"
#include "app/panel_data.h"
#include "app/assist.h"
#include "ra/ra.h"
#include "diorama/diorama.h"
#include "diorama/battle_fx.h"
#include "diorama/battle_ahead.h"
#include "diorama/world.h"
#include "app/png.h"
#include "app/update.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DWM_USA_MD5 "1ca6579359f21d8e27b446f865bf6b83"
#define GB_FPS 59.7275005696
#define AUDIO_RATE 48000

// the screen filters, in the order the filter command steps through them
enum { FILTER_OFF, FILTER_COLOUR, FILTER_LCD, FILTER_GBC_SCREEN, FILTER_COUNT };
static const char *const filter_names[FILTER_COUNT] = {"Screen filter off", "GBC colours", "GBC colours and LCD grid",
                                                        "GBC screen (true sub-pixels)"};

typedef struct {
  bool integer_scale, smooth, resume, show_fps, sgb_border;
  int hooks;                 // HookMode
  int ff_speed;              // how many times as fast a battle runs once its button turns fast forward on
  int filter;                // FILTER_*
  bool instant_text;         // always, not only while L1 is held
  bool record_play;          // keep recordings of play for tests (app/assist.h)
  int diorama;                  // the display: DISPLAY_ORIGINAL, DISPLAY_DIORAMA (the field in 3D, diorama/diorama.h; needs the GL renderer,
                             // chosen at launch) or DISPLAY_ENHANCED
  int detail;                // Diorama's: DIORAMA_FULL, DIORAMA_LIGHT (diorama/diorama.h)
  int blur;                  // and its Miniature blur: DIORAMA_BLUR_*
  int distance;              // and its Camera distance: DIORAMA_NEAR, _STANDARD, _FAR
  bool party_cards;          // HD displays' Status: party cards on the right (1) or the classic bar (0)
  // the port's changes to the game, each with an off (the in-game SETTINGS page, settings_page)
  int menus;                 // the HD displays' menus: MENUS_GAME (the game's own cream windows),
                             // MENUS_PANELS (dark panels where the game has them), MENUS_COMPACT (smaller,
                             // the field menu in the top left as other Dragon Quest games have it)
  bool menu_party;           // HD menus: the field menu's party panel (pictures, names, levels)
  bool item_list;            // the whole bag on one page (HD menus); Select in the list sorts three ways
  bool run;                  // B held with a direction runs on the field (assist.h run_wanted)
  bool seamless;             // HD displays: no pause between screens, every screen's people kept
  bool start_screen;         // a start screen at launch (CONTINUE, NEW GAME, SETTINGS), not straight back in
  bool night_menus;          // the port's panels dark with light letters, not the game's cream and black
  int touch;                 // the on-screen buttons: TOUCH_* (app/touch.h), and how they are
  int touch_size, touch_opacity, touch_buzz;   // 0-2; 0-3; 0-2
  bool touch_left;
  int minimap;               // the gate floor's map in the lower right; -1: on where there is no second screen (overlays.h)
  // a PC's window (desktop.h) and sound
  bool full_screen;
  int volume;                // 0 off, 1 low, 2 medium, 3 full
  int win_w, win_h, win_x, win_y;   // 0 x 0: never opened yet
  int slow_told;             // Diorama ran slow here and that was said, once each (slow_note): SLOW_*, 1 the note of 0.3.1 and before
} Settings;
enum { WIN_NOWHERE = -100000 };

enum { MENUS_GAME, MENUS_PANELS, MENUS_COMPACT };
enum { SLOW_LIGHT = 2, SLOW_ENHANCED = 4 };
static Settings settings = {true, false, true, false, true, HOOK_ON, 4, FILTER_OFF, false, true, false, DIORAMA_FULL, DIORAMA_BLUR_FULL, DIORAMA_STANDARD, true,
                            MENUS_COMPACT, false, true, true, true, true, false, 0, 1, 1, 1, false, -1, false, 3, 0, 0, WIN_NOWHERE, WIN_NOWHERE};
static SDL_GLContext gl_context;  // the renderer's context when it is SDL's OpenGL (ES) one: Diorama draws in it
enum { DISPLAY_ORIGINAL = 0, DISPLAY_DIORAMA = 1, DISPLAY_ENHANCED = 2 };   // settings.diorama
static float picture_lag;          // how far the picture's moment is behind the last game frame, 0..1 of a frame (HD Enhanced)
static float shown_x, shown_y;     // where the last picture's camera was, on the map (DWM_PACE_TRACE)
static float fast_lag;             // the same while fast forwarding, else 0 (Diorama)
static bool diorama_failed;
static struct { long frame, hold; uint8_t buttons; } test_press[64];   // --press (test runs)
static int test_presses;
static struct { long frame; int cmd; } test_cmd[16];   // --command FRAME:N (test runs): what the panel sends, CMD_*
static int test_cmds;
static struct { long frame; uint16_t addr; uint8_t val; } test_poke[256];   // --poke FRAME:ADDR=VAL (hex, tests)
static int test_pokes;
static long test_frames;            // game frames run since launch, for --press
// tests on Windows: --shot N:PATH saves the window's picture after N frames shown, then quits
static long shot_frame = -1, shown_frames;
static long flag_test = -1;
static long shot_every;           // --shot-every N:PREFIX: PREFIX_<frame>.png every N display frames (tests)
static const char *shot_every_prefix;
static bool turbo_arg;            // --turbo: turbo A held from the start (tests)      // --flag-test N: flag mode at display frame N, a report at N + 10, the list open after
static const char *shot_path;
static bool shot_done, shot_failed;
// Test runs that behave as the real app does, hidden and silent (12-23): --pace HZ runs the loop as on
// a display of that rate, by a clock that moves 1/HZ a picture (no waiting; HZ:real waits as well), so
// some pictures have no new game frame and the water has the time it would have; --replay NAME plays a
// recording of play (NAME.state and NAME.inputs, app/assist.h) and ends with it; --skip N runs its
// first N game frames without pictures; --flicker FILE logs every picture (tools/check_flicker.py)
static bool was_rewinding;
static double pace_hz;
static bool pace_real;
static Uint64 pace_now;
static const char *replay_name, *flicker_path;
static uint8_t *replay_rec;
static long replay_frames, replay_at, replay_skip;
static Uint64 now_ns(void) { return pace_hz > 0 ? pace_now : SDL_GetTicksNS(); }
#ifdef __ANDROID__
#include <jni.h>
void android_poll_login(void);   // the panel's login, handed to rc_client on this thread
#endif
static char data_dir[1024];
static GB gb;
static uint8_t *rom;
static size_t rom_size;
static char rom_md5[33];
static bool rom_is_usa;
static uint8_t sram_last[0x8000];
static bool was_ram_enabled;

// --- files -----------------------------------------------------------------------------------------

static void path_in_data(char *out, size_t size, const char *name) { snprintf(out, size, "%s%s", data_dir, name); }

static uint8_t *read_file(const char *path, size_t *n) {
  size_t size = 0;
  void *data = SDL_LoadFile(path, &size);
  if (n) *n = size;
  return data;
}

// write next to the file and rename over it, so a crash never leaves half a save
static bool write_file_safely(const char *path, const void *data, size_t n) {
  char tmp[1100];
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  SDL_IOStream *io = SDL_IOFromFile(tmp, "wb");
  if (!io) return false;
  bool ok = SDL_WriteIO(io, data, n) == n;
  ok = SDL_CloseIO(io) && ok;
  if (!ok) return false;
  return SDL_RenamePath(tmp, path);
}

#include "app/controls.h"
static SDL_FRect game_rect;                   // where the Game Boy's own picture is, or would be
static bool test_run;      // (desktop.h: a test run's command line)
#include "app/touch.h"

// The flag reports' folder had another name up to 0.3.1: what is in it moves along, once.
static void keep_old_reports(void) {
  char from[1100], to[1100];
  path_in_data(from, sizeof from, "hd2d-reports");
  path_in_data(to, sizeof to, "diorama-reports");
  if (SDL_GetPathInfo(from, NULL) && !SDL_GetPathInfo(to, NULL)) SDL_RenamePath(from, to);
}

static void load_settings(void) {
  char path[1100];
  path_in_data(path, sizeof path, "settings.ini");
  size_t n;
  char *text = (char *)read_file(path, &n);
  if (!text) return;
  bool start_menu_off = false;
  for (char *line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
    char key[64];
    int v;
    if (sscanf(line, "%63[^=]=%d", key, &v) != 2) continue;
    if (controls_line(key, strchr(line, '=') + 1) || touch_line(key, strchr(line, '=') + 1)) continue;
    if (!strcmp(key, "integer_scale")) settings.integer_scale = v;
    else if (!strcmp(key, "smooth")) settings.smooth = v;
    else if (!strcmp(key, "resume")) settings.resume = v;
    else if (!strcmp(key, "show_fps")) settings.show_fps = v;
    else if (!strcmp(key, "sgb_border")) settings.sgb_border = v;
    else if (!strcmp(key, "hooks")) settings.hooks = v;
    else if (!strcmp(key, "ff_speed")) settings.ff_speed = v < 2 ? 2 : v > 16 ? 16 : v;
    else if (!strcmp(key, "instant_text")) settings.instant_text = v;
    else if (!strcmp(key, "record_play")) settings.record_play = v;
    else if (!strcmp(key, "diorama") || !strcmp(key, "hd2d")) settings.diorama = v;   // (hd2d: its name up to 0.3.1)
    else if (!strcmp(key, "diorama_detail")) settings.detail = v == DIORAMA_LIGHT ? DIORAMA_LIGHT : DIORAMA_FULL;
    else if (!strcmp(key, "diorama_blur")) settings.blur = v < DIORAMA_BLUR_OFF || v > DIORAMA_BLUR_FULL ? DIORAMA_BLUR_FULL : v;
    else if (!strcmp(key, "diorama_distance")) settings.distance = v < DIORAMA_NEAR || v > DIORAMA_FAR ? DIORAMA_STANDARD : v;
    else if (!strcmp(key, "party_cards")) settings.party_cards = v;
    else if (!strcmp(key, "menus")) settings.menus = v < MENUS_GAME || v > MENUS_COMPACT ? MENUS_COMPACT : v;
    else if (!strcmp(key, "menu_party")) settings.menu_party = v;
    else if (!strcmp(key, "item_list")) settings.item_list = v;
    else if (!strcmp(key, "start_menu")) start_menu_off = !v;   // (up to 0.1.7)
    else if (!strcmp(key, "run")) settings.run = v;
    else if (!strcmp(key, "seamless")) settings.seamless = v;
    else if (!strcmp(key, "start_screen")) settings.start_screen = v;
    else if (!strcmp(key, "night_menus")) settings.night_menus = v;
    else if (!strcmp(key, "slow_told")) settings.slow_told = v;
    else if (!strcmp(key, "minimap")) settings.minimap = v < 0 ? -1 : v != 0;
    else if (!strcmp(key, "touch")) settings.touch = v < 0 || v > TOUCH_OFF ? TOUCH_AUTO : v;
    else if (!strcmp(key, "touch_size")) settings.touch_size = v < 0 || v > 2 ? 1 : v;
    else if (!strcmp(key, "touch_opacity")) settings.touch_opacity = v < 0 || v > 3 ? 1 : v;
    else if (!strcmp(key, "touch_buzz")) settings.touch_buzz = v < 0 || v > 2 ? 1 : v;
    else if (!strcmp(key, "touch_left")) settings.touch_left = v != 0;
    else if (!strcmp(key, "full_screen")) settings.full_screen = v;
    else if (!strcmp(key, "volume")) settings.volume = v < 0 || v > 3 ? 3 : v;
    else if (!strcmp(key, "win_w")) settings.win_w = v;
    else if (!strcmp(key, "win_h")) settings.win_h = v;
    else if (!strcmp(key, "win_x")) settings.win_x = v;
    else if (!strcmp(key, "win_y")) settings.win_y = v;
    else if (!strcmp(key, "filter")) settings.filter = v < 0 || v >= FILTER_COUNT ? FILTER_OFF : v;
  }
  controls_loaded(start_menu_off);
  SDL_free(text);
}

static void save_settings(void) {
  char path[1100], text[4096];
  path_in_data(path, sizeof path, "settings.ini");
  int n = snprintf(text, sizeof text,
                   "integer_scale=%d\nsmooth=%d\nresume=%d\nshow_fps=%d\nsgb_border=%d\nhooks=%d\nff_speed=%d\nfilter=%d\n"
                   "instant_text=%d\nrecord_play=%d\ndiorama=%d\nparty_cards=%d\nmenus=%d\nmenu_party=%d\nitem_list=%d\n"
                   "run=%d\nseamless=%d\nstart_screen=%d\nnight_menus=%d\nminimap=%d\nslow_told=%d\ndiorama_detail=%d\ndiorama_blur=%d\ndiorama_distance=%d\n",
                   settings.integer_scale, settings.smooth, settings.resume, settings.show_fps, settings.sgb_border, settings.hooks,
                   settings.ff_speed, settings.filter, settings.instant_text,
                   settings.record_play, settings.diorama, settings.party_cards, settings.menus, settings.menu_party,
                   settings.item_list, settings.run, settings.seamless, settings.start_screen,
                   settings.night_menus, settings.minimap, settings.slow_told, settings.detail, settings.blur, settings.distance);
#ifndef __ANDROID__
  n += snprintf(text + n, sizeof text - (size_t)n, "full_screen=%d\nvolume=%d\nwin_w=%d\nwin_h=%d\nwin_x=%d\nwin_y=%d\n", settings.full_screen,
                settings.volume, settings.win_w, settings.win_h, settings.win_x, settings.win_y);
#endif
  if (touch_there)    // (the layout: touch.h)
    n += snprintf(text + n, sizeof text - (size_t)n, "touch=%d\ntouch_size=%d\ntouch_opacity=%d\ntouch_buzz=%d\ntouch_left=%d\n", settings.touch,
                  settings.touch_size, settings.touch_opacity, settings.touch_buzz, settings.touch_left), n += touch_write(text + n, sizeof text - (size_t)n);
  n += controls_write(text + n, sizeof text - (size_t)n);
  write_file_safely(path, text, (size_t)n);
}

// --- the battery save and save states --------------------------------------------------------------

static bool start_active(void);

static void save_sram(bool force) {
  size_t n = gb_sram_size(&gb);
  if (!n || start_active()) return;   // the start screen's pictures are not your game
  uint8_t buf[0x8000];
  gb_sram_get(&gb, buf);
  if (!force && !memcmp(buf, sram_last, n)) return;
  char path[1100];
  path_in_data(path, sizeof path, "dwm.sav");
  if (write_file_safely(path, buf, n)) memcpy(sram_last, buf, n);
  else SDL_Log("cannot write %s", path);
}

// The machine at the end of the last frame with no C call parked (hooks.c, the C stack): a state
// saved while one is parked (a message waiting for a button) would lose the call, so that frame's
// end is saved instead.
static uint8_t *good_state;
// Is this a place to come back to? Not the start screen's pictures, and not the game's own title and
// menu (game mode 0): leaving the app there would replace the place CONTINUE goes to with that menu.
static bool resume_worth(void) { return settings.resume && !start_active() && !(rom_is_usa && gb.mem[0xc88a] == 0); }
static void keep_good_state(void) {
  if (hook_c_busy()) return;
  if (!good_state) good_state = malloc(gb_state_size());
  if (good_state) gb_state_save(&gb, good_state);
}

static bool save_state(const char *name) {
  size_t n = gb_state_size();
  uint8_t *buf = malloc(n);
  if (!buf) return false;
  if (hook_c_busy() && good_state) memcpy(buf, good_state, n);
  else gb_state_save(&gb, buf);
  char path[1100];
  path_in_data(path, sizeof path, name);
  bool ok = write_file_safely(path, buf, n);
  free(buf);
  return ok;
}

// --- recordings of play ----------------------------------------------------------------------------
// For tests: the converted routines are checked in recorded play (tools/verify_hooks.py --replay),
// and real play reaches far more of the game than random input. In recordings/ in the data folder:
// NAME.state and NAME.inputs (format in app/assist.h), a new pair every 10 minutes of play and
// whenever the machine is changed some other way (a rewind, a state loaded, a reset, the hook mode).
// The newest REC_KEEP are kept: about 7 KB a minute of play, and 300 KB a recording for its state.
#define REC_KEEP 40
#define REC_FRAMES (36000)

static SDL_IOStream *rec_io;
static long rec_frames;
static uint8_t rec_buf[4096];
static size_t rec_n;

static void rec_flush(void) {
  if (rec_io && rec_n) SDL_WriteIO(rec_io, rec_buf, rec_n);
  rec_n = 0;
  if (rec_io) SDL_FlushIO(rec_io);
}

static void rec_stop(void) {
  if (!rec_io) return;
  rec_flush();
  SDL_CloseIO(rec_io);
  rec_io = NULL;
}

static int cmp_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

// the names start with the date and time, so the oldest sort first
static void rec_prune(const char *dir) {
  int n = 0;
  char **list = SDL_GlobDirectory(dir, "*.inputs", 0, &n);
  if (!list) return;
  qsort(list, (size_t)n, sizeof *list, cmp_name);
  for (int i = 0; i < n - REC_KEEP; i++) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", dir, list[i]);
    SDL_RemovePath(path);
    snprintf(path, sizeof path, "%s/%.*s.state", dir, (int)strcspn(list[i], "."), list[i]);
    SDL_RemovePath(path);
  }
  SDL_free(list);
}

static void rec_start(void) {
  char dir[1100], name[64], path[1200];
  path_in_data(dir, sizeof dir, "recordings");
  SDL_CreateDirectory(dir);
  static int seq;
  time_t now = time(NULL);
  strftime(name, sizeof name, "%Y%m%d-%H%M%S", localtime(&now));
  snprintf(name + strlen(name), sizeof name - strlen(name), "-%03d", seq++ % 1000);
  size_t n = gb_state_size();
  uint8_t *buf = malloc(n);
  if (!buf) return;
  gb_state_save(&gb, buf);
  snprintf(path, sizeof path, "%s/%s.state", dir, name);
  bool ok = write_file_safely(path, buf, n);
  free(buf);
  if (!ok) return;
  snprintf(path, sizeof path, "%s/%s.inputs", dir, name);
  rec_io = SDL_IOFromFile(path, "wb");
  if (!rec_io) return;
  uint8_t head[REC_HEADER];
  memcpy(head, REC_MAGIC, 8);
  head[8] = (uint8_t)hooks_mode();
  SDL_WriteIO(rec_io, head, sizeof head);
  rec_frames = 0;
  rec_n = 0;
  rec_prune(dir);
}

// before each frame the game runs: what it is given
static void rec_frame(uint8_t joy, uint8_t flags) {
  if (!settings.record_play) { rec_stop(); return; }
  if (rec_io && rec_frames >= REC_FRAMES) rec_stop();
  if (!rec_io) rec_start();
  if (!rec_io) return;
  rec_buf[rec_n++] = joy;
  rec_buf[rec_n++] = flags;
  if (rec_n == sizeof rec_buf) rec_flush();
  rec_frames++;
}

// put the machine in a saved state (a file's or the rewind history's)
static bool apply_state(const uint8_t *buf, size_t n, bool reset_ra) {
  rec_stop();
  hook_c_abandon();                   // a C call parked in the old machine is gone with it
  world_reset();                      // the other screens' people are the old machine's
  battle_ahead_stop();                // and what a battle's effect was about to do
  battle_fx_moved = true;
  ff_music_stop();
  if (!gb_state_load(&gb, buf, n)) return false;
  gb.rom = rom;
  gb_sram_get(&gb, sram_last);
  was_ram_enabled = gb.ram_enabled;
  if (reset_ra) ra_reset();
  return true;
}

static Rewind *rewind_hist;

static bool load_state(const char *name) {
  char path[1100];
  path_in_data(path, sizeof path, name);
  size_t n;
  uint8_t *buf = read_file(path, &n);
  if (!buf) return false;
  bool ok = apply_state(buf, n, true);
  SDL_free(buf);
  return ok;          // the rewind history stays: a load by mistake can be rewound out of
}

// the picture a state was saved at, for the panel's slot list: 160x144 RGBA, beside the state
static void save_thumb(const char *state_name) {
  char name[48], path[1100];
  snprintf(name, sizeof name, "%.*s.thumb", (int)(strcspn(state_name, ".")), state_name);
  path_in_data(path, sizeof path, name);
  static uint8_t rgba[FB_W * FB_H * 4];
  framebuffer_to_rgba(gb.frame, rgba);
  write_file_safely(path, rgba, sizeof rgba);
}

// --- messages on the main screen -------------------------------------------------------------------

static char note_text[2][128];
static Uint64 note_until;

static void note_on_screen(const char *line1, const char *line2) {
  snprintf(note_text[0], sizeof note_text[0], "%s", line1 ? line1 : "");
  snprintf(note_text[1], sizeof note_text[1], "%s", line2 ? line2 : "");
  note_until = SDL_GetTicks() + 3000;
}

static void panel_note(const char *line1, const char *line2);

// A message on the main screen, and on the Thor also in the lower screen's banner
static void note(const char *line1, const char *line2) {
  note_on_screen(line1, line2);
  panel_note(line1, line2);
}

// --- Super Game Boy borders (core/sgb.h) -------------------------------------------------------------

// The four borders, captured from the game once and kept in sgb_borders.bin (they come from the
// ROM, like the rest of the app's folder). The game names the one it wants in wSGBBorder.
static SgbBorder borders[SGB_BORDERS];
static bool borders_ok;
static SDL_Texture *border_tex[SGB_BORDERS];

#define BORDER_CACHE_MAGIC "DWSB1"

static void load_borders(void) {
  if (!rom_is_usa) return;   // the routine's address and wSGBBorder are the USA ROM's
  char path[1100];
  path_in_data(path, sizeof path, "sgb_borders.bin");
  size_t n, want = 8 + 32 + sizeof borders;
  uint8_t *d = read_file(path, &n);
  if (d && n == want && !memcmp(d, BORDER_CACHE_MAGIC, 5) && !memcmp(d + 8, rom_md5, 32)) {
    memcpy(borders, d + 40, sizeof borders);
    borders_ok = true;
  }
  SDL_free(d);
  if (borders_ok) return;
  Uint64 t0 = SDL_GetTicks();
  int got = sgb_capture_borders(&gb, borders);
  SDL_Log("sgb: captured %d borders in %d ms", got, (int)(SDL_GetTicks() - t0));
  if (got != SGB_BORDERS) return;
  borders_ok = true;
  uint8_t *out = SDL_malloc(want);
  if (!out) return;
  memset(out, 0, 40);
  memcpy(out, BORDER_CACHE_MAGIC, 5);
  memcpy(out + 8, rom_md5, 32);
  memcpy(out + 40, borders, sizeof borders);
  write_file_safely(path, out, want);
  SDL_free(out);
}

// The border to show now: the game's choice, or the title screen's (2) before it has made one.
static SDL_Texture *current_border(SDL_Renderer *ren) {
  if (!borders_ok || !settings.sgb_border) return NULL;
  uint8_t n = gb.mem[W_SGB_BORDER];
  if (n >= SGB_BORDERS) n = 2;
  if (!border_tex[n]) {
    static uint8_t rgba[SGB_W * SGB_H * 4];
    sgb_border_rgba(&borders[n], rgba);
    border_tex[n] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, SGB_W, SGB_H);
    if (!border_tex[n]) return NULL;
    SDL_UpdateTexture(border_tex[n], NULL, rgba, SGB_W * 4);
    SDL_SetTextureBlendMode(border_tex[n], SDL_BLENDMODE_BLEND);
  }
  return border_tex[n];
}

// --- commands (keys here, the panel on Android) ----------------------------------------------------

// the panel's state slots: CMD_SLOT_SAVE + n saves slot n (1-4), CMD_SLOT_LOAD + n loads it, and
// CMD_SLOT_LOAD + 0 loads the resume point (where you last left the game)
enum { CMD_SLOT_SAVE = 100, CMD_SLOT_LOAD = 200, STATE_SLOTS = 4 };

enum {
  CMD_SAVE_STATE = 1, CMD_LOAD_STATE, CMD_RESET, CMD_FF_TOGGLE, CMD_SCALE_TOGGLE, CMD_SMOOTH_TOGGLE,
  CMD_HOOKS_ON, CMD_HOOKS_OFF, CMD_RA_LOGOUT, CMD_SAVE_NOW, CMD_FPS_TOGGLE, CMD_BORDER_TOGGLE, CMD_FILTER_NEXT,
  CMD_INSTANT_TEXT_TOGGLE,
  // The activity was paused (Home, the app switcher): save and hold the game until it resumes. With
  // the panel showing on the lower screen the activity stays visible, so SDL never sends its own
  // background event; DwmActivity sends these instead.
  CMD_SUSPEND, CMD_RESUME, CMD_RECORD_TOGGLE, CMD_DIORAMA_TOGGLE, CMD_FLAG, CMD_CONTROLS, CMD_TOUCH, CMD_TITLE_TAP,
};
static bool suspended, resync;
static bool flag_asked;          // Diorama's flag mode in or out (F9, R3, the panel), done by the main loop

// The panel's menu sets a value directly: CMD_SET + key * 100 + value (the keys below). Its current
// values come from nativeSettings.
enum { CMD_SET = 1000 };
enum { SET_FF, SET_FF_SPEED, SET_FILTER, SET_SCALE, SET_SMOOTH, SET_BORDER, SET_FPS, SET_INSTANT, SET_RECORD,
       SET_HOOKS, SET_DIORAMA, SET_CARDS, SET_MENUS, SET_MENU_PARTY, SET_ITEM_LIST, SET_START_MENU_GONE, SET_RUN,
       SET_SEAMLESS, SET_START_SCREEN, SET_NIGHT_MENUS, SET_MINIMAP, SET_FF_BATTLE, SET_DETAIL, SET_BLUR, SET_DISTANCE, SET_KEYS };
static void set_setting(int key, int value);
static bool minimap_on(void);
static bool start_active(void);   // the start screen is up (its machine is the pictures', not a place to keep)

static SDL_Mutex *share_lock;    // guards what the panel reads and the command queue
static int cmd_queue[32], cmd_count;
// Fast forward is two switches that know nothing of each other (12-24, the user): the field's and the battles'. The
// game's own mode says which one counts, so a state loaded, a rewind or a reset needs nothing of its own. Off at launch
static int ff_field;             // outside battles: the speed in halves (3: x1.5), 0 off
static bool ff_battle;           // in battles: on, at settings.ff_speed; kept for the next battle
static Uint64 ff_off_at;         // when the game last went back to its own speed (now_ns): the card says x1 for a second
static Uint64 now_ns(void);
static bool ff_in_battle(void) { return rom && rom_is_usa && gb.mem[0xc88a] == 2; }     // wGameMode
static int ff_halves(void) { return !ff_in_battle() ? ff_field : ff_battle ? settings.ff_speed * 2 : 0; }   // the speed now
// its button (12-23, the user): on the field x1.5, x2, x4, off; in a battle on and off
static void ff_press(void) {
  if (ff_in_battle()) ff_battle = !ff_battle;
  else ff_field = ff_field == 0 ? 3 : ff_field == 3 ? 4 : ff_field == 4 ? 8 : 0;
}
static int state_slot = 1;

// settings.hooks: 0 the original code, 1 (HOOK_ON) the converted routines verified in play
// (src/hooks/verified.txt, compiled into the table), HOOKS_ALL_C every converted routine (12-18: the
// port running on C). The six LCD timing routines count their cycles (decomp 579e8a6) and match the
// original frame for frame since 12-18, WaitVRAM included (a parked call now hands the hardware its
// own register bytes back, c_park in hooks.c), so none is left out.
enum { HOOKS_ALL_C = 4 };
static bool hooks_restart_due;
static void hooks_start(void) {
  // a C call parked mid-frame (a message waiting for a button) finishes under the old mode first
  if (hook_c_busy()) { hooks_restart_due = true; return; }
  hooks_restart_due = false;
  bool all = settings.hooks == HOOKS_ALL_C;
  HookMode mode = !rom_is_usa ? HOOK_OFF : all ? HOOK_ON : (HookMode)settings.hooks;
  hooks_init(mode);
  if (mode == HOOK_ON) {
    for (int i = 0; i < hook_count; i++) hooks_enable(hook_table[i].name, all || hook_table[i].verified);
  }
}

// the display: the Game Boy's own picture, HD Enhanced (the map flat and whole, diorama/world.h's
// people on every screen), or Diorama
static void set_display(int d) {
  settings.diorama = d;
  save_settings();
  world_reset();
  if (d == DISPLAY_ORIGINAL) note("Original Game Boy", NULL);
  else if (d == DISPLAY_ENHANCED) note("HD Enhanced", NULL);
  else if (!gl_context) note("Diorama: restart the app", "to start it");
  else if (diorama_failed) note("Diorama needs OpenGL ES 3", NULL);
  else note("Diorama", NULL);
}

// Loading a state from the panel while the start screen is up leaves that screen, once the state is known
// to be good: else the title's scene would be left standing as if it were the game.
static int state_check(const char *name);
static void start_close(void);
static bool load_place(const char *name) {
  if (start_active()) {
    if (state_check(name) < 0) return false;
    start_close();
  }
  return load_state(name);
}

static void controls_open(void);
static void touch_page_open(void);
static void states_open(void);

static void start_tap(void);

static void run_command(int cmd) {
  // the start screen's machine is its pictures', never a game to keep
  if (start_active() && (cmd == CMD_SAVE_STATE || (cmd > CMD_SLOT_SAVE && cmd <= CMD_SLOT_SAVE + STATE_SLOTS))) {
    note("Continue your game first,", "then save a state");
    return;
  }
  if (start_active() && cmd == CMD_RESET) return;
  char name[32];
  snprintf(name, sizeof name, "state%d.state", state_slot);
  if (cmd >= CMD_SLOT_SAVE + 1 && cmd <= CMD_SLOT_SAVE + STATE_SLOTS) {
    char slot[32], line[48];
    snprintf(slot, sizeof slot, "state%d.state", cmd - CMD_SLOT_SAVE);
    bool ok = save_state(slot);
    if (ok) save_thumb(slot);
    snprintf(line, sizeof line, ok ? "Saved to slot %d" : "Could not save slot %d", cmd - CMD_SLOT_SAVE);
    note(line, NULL);
    return;
  }
  if (cmd >= CMD_SET && cmd < CMD_SET + SET_KEYS * 100) {
    set_setting((cmd - CMD_SET) / 100, (cmd - CMD_SET) % 100);
    return;
  }
  if (cmd >= CMD_SLOT_LOAD && cmd <= CMD_SLOT_LOAD + STATE_SLOTS) {
    char slot[32], line[48];
    int n = cmd - CMD_SLOT_LOAD;
    if (n == 0) snprintf(slot, sizeof slot, "resume.state");
    else snprintf(slot, sizeof slot, "state%d.state", n);
    bool ok = load_place(slot);
    if (n == 0) snprintf(line, sizeof line, ok ? "Back where you left off" : "No resume point yet");
    else snprintf(line, sizeof line, ok ? "Loaded slot %d" : "Slot %d is empty", n);
    note(line, NULL);
    return;
  }
  switch (cmd) {
  case CMD_SAVE_STATE: {
    bool ok = save_state(name);
    if (ok) save_thumb(name);
    note(ok ? "State saved" : "Could not save the state", NULL);
    break;
  }
  case CMD_LOAD_STATE: note(load_place(name) ? "State loaded" : "No saved state yet", NULL); break;
  case CMD_RESET:
    save_sram(false);
    rec_stop();
    gb_reset(&gb);
    ff_music_stop();
    world_reset();
    ra_reset();
    note("Reset", NULL);
    break;
  case CMD_FF_TOGGLE: ff_press(); break;      // (its card says so: overlays.h)
  case CMD_SCALE_TOGGLE:
    settings.integer_scale = !settings.integer_scale;
    save_settings();
    note(settings.integer_scale ? "Pixel-perfect size" : "Fill the screen", NULL);
    break;
  case CMD_SMOOTH_TOGGLE:
    settings.smooth = !settings.smooth;
    save_settings();
    note(settings.smooth ? "Smooth pixels" : "Sharp pixels", NULL);
    break;
  case CMD_FPS_TOGGLE:
    settings.show_fps = !settings.show_fps;
    save_settings();
    note(settings.show_fps ? "Frame rate shown" : "Frame rate hidden", NULL);
    break;
  case CMD_BORDER_TOGGLE:
    settings.sgb_border = !settings.sgb_border;
    save_settings();
    note(!settings.sgb_border ? "Border off" : borders_ok ? "Super Game Boy border on" : "No border for this ROM", NULL);
    break;
  case CMD_INSTANT_TEXT_TOGGLE:
    settings.instant_text = !settings.instant_text;
    save_settings();
    if (settings.instant_text) note("Instant text always", NULL);
    else {
      char t[64];
      const char *b = act_button(ACT_TEXT);
      snprintf(t, sizeof t, b[0] ? "Instant text while %s is held" : "Instant text off", b);
      note(t, NULL);
    }
    break;
  case CMD_FILTER_NEXT:
    settings.filter = (settings.filter + 1) % FILTER_COUNT;
    save_settings();
    note(filter_names[settings.filter], NULL);
    break;
  case CMD_HOOKS_ON: rec_stop(); settings.hooks = HOOK_ON; save_settings(); hooks_start(); note("Converted C routines on", NULL); break;
  case CMD_HOOKS_OFF: rec_stop(); settings.hooks = HOOK_OFF; save_settings(); hooks_start(); note("Original code only", NULL); break;
  case CMD_RA_LOGOUT: ra_logout(); break;
  case CMD_SAVE_NOW: save_sram(false); break;
  case CMD_RECORD_TOGGLE:
    settings.record_play = !settings.record_play;
    save_settings();
    note(settings.record_play ? "Recording play for tests" : "Not recording play", NULL);
    break;
  case CMD_DIORAMA_TOGGLE:
    // Original Game Boy, then HD Enhanced, then Diorama
    set_display(settings.diorama == DISPLAY_ORIGINAL ? DISPLAY_ENHANCED : settings.diorama == DISPLAY_ENHANCED ? DISPLAY_DIORAMA : DISPLAY_ORIGINAL);
    break;
  case CMD_FLAG: flag_asked = true; break;
  case CMD_CONTROLS: controls_open(); break;
  case CMD_TOUCH: touch_page_open(); break;
  case CMD_TITLE_TAP: start_tap(); break;
  case CMD_SUSPEND:
    if (suspended) break;
    rec_flush();
    save_sram(false);
    if (resume_worth() && save_state("resume.state")) save_thumb("resume.state");
    suspended = true;
    break;
  case CMD_RESUME:
    if (suspended) resync = true;
    suspended = false;
    break;
  default: break;
  }
}

// a setting to one value, through the same code (and the same note on the top screen) as its toggle
static void set_setting(int key, int value) {
  bool on = value != 0;
  switch (key) {
  case SET_FF: ff_field = value < 3 ? 0 : value > 32 ? 32 : value; break;   // (in halves)
  case SET_FF_BATTLE: ff_battle = on; break;
  case SET_FF_SPEED: {
    int v = value < 2 ? 2 : value > 16 ? 16 : value;
    if (v == settings.ff_speed) break;
    settings.ff_speed = v;
    save_settings();
    char t[40];
    snprintf(t, sizeof t, "Fast forward in battles: x%d", v);
    note(t, NULL);
    break;
  }
  case SET_FILTER:
    if (value < 0 || value >= FILTER_COUNT || value == settings.filter) break;
    settings.filter = value;
    save_settings();
    note(filter_names[value], NULL);
    break;
  case SET_SCALE: if (settings.integer_scale != on) run_command(CMD_SCALE_TOGGLE); break;
  case SET_SMOOTH: if (settings.smooth != on) run_command(CMD_SMOOTH_TOGGLE); break;
  case SET_BORDER: if (settings.sgb_border != on) run_command(CMD_BORDER_TOGGLE); break;
  case SET_FPS: if (settings.show_fps != on) run_command(CMD_FPS_TOGGLE); break;
  case SET_INSTANT: if (settings.instant_text != on) run_command(CMD_INSTANT_TEXT_TOGGLE); break;
  case SET_RECORD: if (settings.record_play != on) run_command(CMD_RECORD_TOGGLE); break;
  case SET_HOOKS:
    if (settings.hooks == value) break;
    rec_stop();
    settings.hooks = value == HOOKS_ALL_C ? HOOKS_ALL_C : on ? HOOK_ON : HOOK_OFF;
    save_settings();
    hooks_start();
    note(settings.hooks == HOOKS_ALL_C ? "Every converted C routine on" : on ? "Verified C routines on" : "Original code only", NULL);
    break;
  case SET_DIORAMA: if (settings.diorama != value && value >= 0 && value <= 2) set_display(value); break;
  case SET_DETAIL:
    if (settings.detail == value || value < DIORAMA_FULL || value > DIORAMA_LIGHT) break;
    settings.detail = value;
    save_settings();
    note(value == DIORAMA_LIGHT ? "Diorama detail: light" : "Diorama detail: full", NULL);
    break;
  case SET_BLUR:
    if (settings.blur == value || value < DIORAMA_BLUR_OFF || value > DIORAMA_BLUR_FULL) break;
    settings.blur = value;
    save_settings();
    note(value == DIORAMA_BLUR_OFF ? "Miniature blur off" : value == DIORAMA_BLUR_SOFT ? "Miniature blur: soft" : "Miniature blur: full", NULL);
    break;
  case SET_DISTANCE:
    if (settings.distance == value || value < DIORAMA_NEAR || value > DIORAMA_FAR) break;
    settings.distance = value;
    save_settings();
    note(value == DIORAMA_NEAR ? "Camera distance: near" : value == DIORAMA_FAR ? "Camera distance: far" : "Camera distance: standard", NULL);
    break;
  case SET_CARDS:
    if (settings.party_cards == on) break;
    settings.party_cards = on;
    save_settings();
    note(on ? "Status: party cards" : "Status: the classic bar", NULL);
    break;
  case SET_MINIMAP:
    if (minimap_on() == on && settings.minimap >= 0) break;
    settings.minimap = on;
    save_settings();
    note(on ? "Minimap on gate floors" : "Minimap off", NULL);
    break;
  case SET_MENUS:
    if (value < MENUS_GAME || value > MENUS_COMPACT || settings.menus == value) break;
    settings.menus = value;
    save_settings();
    note(value == MENUS_COMPACT ? "Menus: compact, top left" : value == MENUS_PANELS ? "Menus: panels where the game has them"
                                                                                    : "Menus: the game's own", NULL);
    break;
#define SET_BOOL(KEY, FIELD, ON, OFF) \
  case KEY: \
    if (settings.FIELD == on) break; \
    settings.FIELD = on; \
    save_settings(); \
    note(on ? ON : OFF, NULL); \
    break;
  SET_BOOL(SET_MENU_PARTY, menu_party, "Field menu: party panel shown", "Field menu: party panel hidden")
  SET_BOOL(SET_ITEM_LIST, item_list, "Items: the whole bag", "Items: the game's own list")
  SET_BOOL(SET_RUN, run, "Hold B to run", "Running off")
  SET_BOOL(SET_SEAMLESS, seamless, "Seamless screens on", "Screens pause at the edge, as the game does")
  SET_BOOL(SET_START_SCREEN, start_screen, "Start screen at launch", "Straight back where you left off at launch")
  SET_BOOL(SET_NIGHT_MENUS, night_menus, "Menus: dark panels", "Menus: the game's colours")
#undef SET_BOOL
  default: break;
  }
}

static void queue_command(int cmd) {
  SDL_LockMutex(share_lock);
  if (cmd_count < 32) cmd_queue[cmd_count++] = cmd;
  SDL_UnlockMutex(share_lock);
}

static void run_queued_commands(void) {
  int cmds[32], n;
  SDL_LockMutex(share_lock);
  n = cmd_count;
  memcpy(cmds, cmd_queue, sizeof(int) * (size_t)n);
  cmd_count = 0;
  SDL_UnlockMutex(share_lock);
  for (int i = 0; i < n; i++) run_command(cmds[i]);
}

// --- what the panel reads --------------------------------------------------------------------------

// $c000-$dfff with $d000 as WRAM bank 1 (the game's own view outside the few moments it maps bank 2)
static uint8_t panel_wram[0x2000];
static volatile bool panel_battle;
// the start screen, for the lower one: -1 not known yet, 0 the game is on, else INTRO_ON and what goes with it
enum { INTRO_ON = 1, INTRO_TAP = 2, INTRO_LOGO = 4 };     // (TAP: the title waits for any button; LOGO: logo_rgba is made)
static volatile int panel_intro = -1;
static uint32_t panel_frame;
static char *panel_ra_text;      // see build_ra_text
static uint32_t panel_ra_stamp;
#define RA_TOAST_LINES 8
static char panel_toasts[RA_TOAST_LINES][400];
static int panel_toast_count;

// a message for the panel's banner: an RA_TOAST_INFO line in the toast format (see take_toasts)
static void panel_note(const char *line1, const char *line2) {
  if (!share_lock) return;
  SDL_LockMutex(share_lock);
  if (panel_toast_count < RA_TOAST_LINES)
    snprintf(panel_toasts[panel_toast_count++], 400, "%d\t0\t%s\t%s\t", (int)RA_TOAST_INFO, line1 ? line1 : "",
             line2 ? line2 : "");
  SDL_UnlockMutex(share_lock);
}

static void share_frame(void) {
  SDL_LockMutex(share_lock);
  panel_battle = rom_is_usa && !start_active() && panel_in_battle(&gb);
  memcpy(panel_wram, gb.mem + 0xc000, 0x1000);
  memcpy(panel_wram + 0x1000, gb_wram_bank(&gb, 1), 0x1000);
  panel_frame++;
  if (!start_active()) panel_intro = 0;
  SDL_UnlockMutex(share_lock);
}

// The page the panel shows (panel_data.c), built on this thread between frames: when the panel asks
// for another page, and again every so often while it stays on one (breeding less often: it runs
// the game's breeding code once per partner).
static int panel_req_page = -1, panel_req_arg = -1, panel_built_page = -2, panel_built_arg = -2;
static char *panel_page_text;
static uint32_t panel_page_stamp;
static int panel_page_age;

static void build_panel_page(void) {
  SDL_LockMutex(share_lock);
  int page = panel_req_page, arg = panel_req_arg;
  SDL_UnlockMutex(share_lock);
  if (page < 0 || page >= PANEL_PAGES) return;
  int every = page == PANEL_BREED || (page == PANEL_LIBRARY && arg >= 0) ? 120 : 15;
  if (page == panel_built_page && arg == panel_built_arg && ++panel_page_age < every) return;
  panel_page_age = 0;
  static char buf[64 * 1024];
  panel_build(&gb, page, arg, buf, sizeof buf);
  SDL_LockMutex(share_lock);
  free(panel_page_text);
  size_t n = strlen(buf);
  panel_page_text = malloc(n + 32);
  if (panel_page_text) snprintf(panel_page_text, n + 32, "%d\t%d\n%s", page, arg, buf);
  panel_page_stamp++;
  SDL_UnlockMutex(share_lock);
  panel_built_page = page;
  panel_built_arg = arg;
}

static void tsv_clean(char *s) {
  for (; *s; s++) if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
}

// Achievements for the panel, as text: a header line, then one line per achievement:
//   L<TAB>login state<TAB>user<TAB>message
//   G<TAB>title<TAB>summary line
//   A<TAB>id<TAB>bucket<TAB>points<TAB>title<TAB>description<TAB>progress<TAB>badge
static void build_ra_text(void) {
  char user[96], msg[128];
  RaLogin st = ra_login_state(user, sizeof user, msg, sizeof msg);
  RaEntry *list = NULL;
  int n = ra_list(&list);
  size_t cap = 512 + (size_t)n * 600;
  char *text = malloc(cap);
  if (!text) { free(list); return; }
  size_t w = 0;
  tsv_clean(user); tsv_clean(msg);
  w += (size_t)snprintf(text + w, cap - w, "L\t%d\t%s\t%s\n", (int)st, user, msg);
  char title[128], line[160];
  snprintf(title, sizeof title, "%s", ra_game_title());
  snprintf(line, sizeof line, "%s", ra_game_line());
  tsv_clean(title); tsv_clean(line);
  w += (size_t)snprintf(text + w, cap - w, "G\t%s\t%s\n", title, line);
  for (int i = 0; i < n && w < cap - 600; i++) {
    RaEntry *e = &list[i];
    tsv_clean(e->title); tsv_clean(e->desc); tsv_clean(e->progress);
    w += (size_t)snprintf(text + w, cap - w, "A\t%u\t%d\t%u\t%s\t%s\t%s\t%s\n", e->id, (int)e->bucket, e->points, e->title,
                          e->desc, e->progress, e->badge);
  }
  free(list);
  SDL_LockMutex(share_lock);
  free(panel_ra_text);
  panel_ra_text = text;
  panel_ra_stamp++;
  SDL_UnlockMutex(share_lock);
}

// --- input -----------------------------------------------------------------------------------------

#include "app/desktop.h"

// --- drawing ---------------------------------------------------------------------------------------

static SDL_FRect cards_at;         // the party cards on this picture, all together (no width: none)

static void draw_text_box(SDL_Renderer *ren, int w, int h, const char *a, const char *b) {
  float scale = h >= 900 ? 3.0f : h >= 500 ? 2.0f : 1.0f;
  size_t most = SDL_strlen(a) > SDL_strlen(b) ? SDL_strlen(a) : SDL_strlen(b);
  while (scale > 1 && (most * 8 + 16) * scale > w) scale -= 1;    // (a narrow window: nothing past its sides)
  SDL_SetRenderScale(ren, scale, scale);
  float bw = (float)w / scale, len = (float)most * 8 + 16;
  // below whatever the system draws over the top of the window (the Thor keeps a strip there even
  // in fullscreen): SDL's safe area, and never closer than 64 pixels to the edge
  SDL_Rect safe = {0, 0, w, h};
  SDL_GetRenderSafeArea(ren, &safe);
  float top = (float)(safe.y > 64 ? safe.y : 64) / scale + 6;
  (void)h;
  SDL_FRect box = {(bw - len) / 2, top, len, b[0] ? 30.0f : 18.0f}, c = {cards_at.x / scale, cards_at.y / scale, cards_at.w / scale, cards_at.h / scale};
  // beside the party's cards, or under them where that leaves no room (4:3)
  if (c.w > 0 && box.x + box.w + 4 > c.x && box.x < c.x + c.w + 4 && box.y < c.y + c.h + 4 && box.y + box.h + 4 > c.y) {
    if (c.x - 8 - len >= 4) box.x = c.x - 8 - len;
    else box.y = c.y + c.h + 6;
  }
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(ren, 16, 16, 40, 220);
  SDL_RenderFillRect(ren, &box);
  SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
  SDL_RenderDebugText(ren, box.x + 8, box.y + 5, a);
  if (b[0]) {
    SDL_SetRenderDrawColor(ren, 200, 200, 255, 255);
    SDL_RenderDebugText(ren, box.x + 8, box.y + 17, b);
  }
  SDL_SetRenderScale(ren, 1, 1);
}

// --- turbo A (instant text is in app/assist.h) ----------------------------------------------------------
enum { W_FRAME_COUNTER = 0xc8a4 };   // wFrameCounter: turbo presses A on its odd frames

// --- the screen filter ------------------------------------------------------------------------------
// The Game Boy Color's own screen showed its colours paler and mixed into each other, and games were
// coloured for that screen. The colour filter is Gambatte's well-known approximation of it; the LCD
// filter adds the dark gaps between the screen's pixels.

static uint8_t gbc_lut[0x8000][3];

static void gbc_colour(uint16_t c, uint8_t out[3]) {
  if (settings.filter == FILTER_OFF) {
    int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    out[0] = (uint8_t)(r << 3 | r >> 2);
    out[1] = (uint8_t)(g << 3 | g >> 2);
    out[2] = (uint8_t)(b << 3 | b >> 2);
    return;
  }
  static bool made;
  if (!made) {
    for (int i = 0; i < 0x8000; i++) {
      int r = i & 31, g = (i >> 5) & 31, b = (i >> 10) & 31;
      int rr = (r * 13 + g * 2 + b) >> 1, gg = (g * 3 + b) << 1, bb = (r * 3 + g * 2 + b * 11) >> 1;   // 0..248
      gbc_lut[i][0] = (uint8_t)(rr * 255 / 248);
      gbc_lut[i][1] = (uint8_t)(gg * 255 / 248);
      gbc_lut[i][2] = (uint8_t)(bb * 255 / 248);
    }
    made = true;
  }
  memcpy(out, gbc_lut[c & 0x7fff], 3);
}

static void frame_to_rgba(const uint16_t *fb, uint8_t *rgba) {
  if (settings.filter == FILTER_OFF) { framebuffer_to_rgba(fb, rgba); return; }
  for (int i = 0; i < FB_W * FB_H; i++) {
    gbc_colour(fb[i], rgba + i * 4);
    rgba[i * 4 + 3] = 0xff;
  }
}

// --- textures that seldom change ---------------------------------------------------------------------
// The window layers, the figures' atlas, a battle's cards, the Game Boy's own picture: on most refreshes
// their pixels are what the texture already holds, and every upload is a copy through the driver and a
// texture the GPU takes in again. tex_put sends only pixels that differ from the last ones sent (to the
// same part of the same texture). Nothing is trusted for long: everything is sent again once in
// TEX_RESEND pictures, and at once after the renderer says its textures may be gone or the app comes
// back to the front, so a texture lost on the way comes back by itself.
enum { TEX_KEPT = 16, TEX_RESEND = 60 };
static uint32_t tex_epoch = 1;         // counts up when the textures may be gone (tex_forget)
static uint32_t pictures;              // pictures presented so far
static struct { SDL_Texture *tex; uint8_t *have; size_t n; SDL_Rect r; uint32_t epoch, at; } tex_kept[TEX_KEPT];

static void tex_forget(void) { tex_epoch++; }

static void tex_put(SDL_Texture *tex, const SDL_Rect *rect, const void *px, int pitch) {
  float tw = 0, th = 0;
  SDL_GetTextureSize(tex, &tw, &th);
  SDL_Rect r = rect ? *rect : (SDL_Rect){0, 0, (int)tw, (int)th};
  size_t n = (size_t)pitch * (size_t)r.h;
  int k = 0, old = 0;
  for (; k < TEX_KEPT && tex_kept[k].tex != tex; k++)
    if (!tex_kept[k].tex || (tex_kept[old].tex && pictures - tex_kept[k].at > pictures - tex_kept[old].at)) old = k;
  if (k == TEX_KEPT) k = old;          // (a new texture: a free place, else the one longest unused)
  bool same = tex_kept[k].tex == tex && tex_kept[k].have && tex_kept[k].n == n && !memcmp(&tex_kept[k].r, &r, sizeof r) &&
              tex_kept[k].epoch == tex_epoch && pictures - tex_kept[k].at < TEX_RESEND && !memcmp(tex_kept[k].have, px, n);
  if (same) return;
  SDL_UpdateTexture(tex, rect, px, pitch);
  if (tex_kept[k].n != n || !tex_kept[k].have) {
    free(tex_kept[k].have);
    tex_kept[k].have = malloc(n);
  }
  if (tex_kept[k].have) memcpy(tex_kept[k].have, px, n);
  tex_kept[k].tex = tex, tex_kept[k].n = n, tex_kept[k].r = r, tex_kept[k].epoch = tex_epoch, tex_kept[k].at = pictures;
}

// The Game Boy's picture as a texture (the main loop's `tex`). The HD displays draw their own scene and
// seldom need it, so it is made when something is about to draw it (draw_game), and sent only when the
// picture or the colour filter changed since it was last sent.
static SDL_Texture *game_tex;
static bool game_tex_stale;
static void game_picture(SDL_Texture *tex) {
  static uint16_t seen[FB_W * FB_H];
  static uint8_t rgba[FB_W * FB_H * 4];
  static int seen_filter = -1;
  static uint32_t epoch, at;
  if (tex != game_tex || !game_tex_stale) return;      // (the start screen's Original box has a texture of its own)
  game_tex_stale = false;
  bool same = seen_filter == (int)settings.filter && !memcmp(seen, gb.frame, sizeof seen);
  if (same && epoch == tex_epoch && pictures - at < TEX_RESEND) return;
  if (!same) {
    frame_to_rgba(gb.frame, rgba);
    memcpy(seen, gb.frame, sizeof seen);
    seen_filter = (int)settings.filter;
  }
  SDL_UpdateTexture(tex, NULL, rgba, FB_W * 4);
  epoch = tex_epoch, at = pictures;
}

// The LCD grid. The game and its grid are drawn together at a whole-number scale k (every Game Boy
// pixel k x k screen pixels, its last row and column darker), and that picture is then scaled to the
// game's size on screen in one step. Drawing the grid straight at a fractional scale cannot work:
// the GPU rounds the game's pixel edges its own way, and wherever that rounding and the grid's
// disagree a gap lands inside a pixel or two gaps touch, which shows as a stray line.
static SDL_Texture *lcd_target, *grid_tex;
static int lcd_k;

static bool lcd_prepare(SDL_Renderer *ren, int k) {
  if (lcd_target && lcd_k == k) return true;
  if (lcd_target) SDL_DestroyTexture(lcd_target);
  if (grid_tex) SDL_DestroyTexture(grid_tex);
  lcd_k = k;
  int w = FB_W * k, h = FB_H * k;
  lcd_target = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, w, h);
  grid_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
  if (!lcd_target || !grid_tex) return false;
  int gap = (int)SDL_roundf(k * 0.16f);           // about a sixth of a pixel, as on the screen
  if (gap < 1) gap = 1;
  uint8_t *px = SDL_malloc((size_t)w * h * 4);
  if (!px) return false;
  for (int y = 0; y < h; y++) {
    bool row_gap = y % k >= k - gap;
    uint8_t *p = px + (size_t)y * w * 4;
    for (int x = 0; x < w; x++, p += 4) {
      bool dark = row_gap || x % k >= k - gap;
      p[0] = p[1] = p[2] = dark ? 184 : 255;      // the gaps at 72%
      p[3] = 255;
    }
  }
  SDL_UpdateTexture(grid_tex, NULL, px, w * 4);
  SDL_free(px);
  SDL_SetTextureBlendMode(grid_tex, SDL_BLENDMODE_MOD);
  SDL_SetTextureScaleMode(grid_tex, SDL_SCALEMODE_NEAREST);
  SDL_SetTextureBlendMode(lcd_target, SDL_BLENDMODE_NONE);
  return true;
}

// the game with its grid, drawn at dst; false when the grid is not used (then draw the game plainly)
static bool draw_lcd(SDL_Renderer *ren, SDL_Texture *tex, const SDL_FRect *dst, float s) {
  if (s < 2.5f) return false;                     // too small for gaps to show as gaps
  int k = (int)SDL_ceilf(s - 0.01f);
  if (k > 8) k = 8;
  if (!lcd_prepare(ren, k)) return false;
  SDL_SetRenderTarget(ren, lcd_target);
  SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
  SDL_RenderTexture(ren, tex, NULL, NULL);
  SDL_RenderTexture(ren, grid_tex, NULL, NULL);
  SDL_SetRenderTarget(ren, NULL);
  // a whole-number scale shows the picture as it is; otherwise smooth scaling keeps every gap the same
  bool exact = SDL_fabsf(s - (float)k) < 0.01f;
  SDL_SetTextureScaleMode(lcd_target, exact ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
  SDL_RenderTexture(ren, lcd_target, NULL, dst);
  return true;
}

// The Game Boy Color's own screen, sub-pixel by sub-pixel. Measured from a microscope photograph of
// a GBC screen (gbcc.dev/technology/subpixels.jpg; the same numbers as libretro's authentic_gbc
// shader, CC0): square pixels, each three upright stripes red, green, blue from the left, every
// stripe lit over 0.296 of the pixel's width and 0.91 of its height, with a notch 0.115 wide and
// 0.166 tall cut from its lower left corner. Between the stripes the screen shows a dark grey, not
// black, and the stripes themselves are pale (each lets some of the other two colours through).
//
// Drawn like the grid: at a whole-number scale k into a picture, two layers over the game (one
// multiplied: how much of each colour each screen pixel lets through; one added: the grey between),
// worked out as exact areas so each screen pixel gets the share of each stripe it covers. Then the
// picture is scaled to fit in one step.
#define SUB_W 0.296f
#define SUB_H 0.910f
#define NOTCH_W 0.115f
#define NOTCH_H 0.166f
#define SUB_BLEED 0.35f      // how much of the other two colours a stripe lets through
#define SUB_LIFT 1.4f
#define GAP_GREY 26          // the grey between the stripes, added (of 255)

static SDL_Texture *real_target, *real_mask, *real_gap;
static int real_k;

// how much of [a, b) lies inside [lo, hi)
static float overlap(float a, float b, float lo, float hi) {
  float l = a > lo ? a : lo, r = b < hi ? b : hi;
  return r > l ? r - l : 0;
}

static bool real_prepare(SDL_Renderer *ren, int k) {
  if (real_target && real_k == k) return true;
  if (real_target) SDL_DestroyTexture(real_target);
  if (real_mask) SDL_DestroyTexture(real_mask);
  if (real_gap) SDL_DestroyTexture(real_gap);
  real_k = k;
  int w = FB_W * k, h = FB_H * k;
  real_target = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, w, h);
  real_mask = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
  real_gap = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
  if (!real_target || !real_mask || !real_gap) return false;
  // one Game Boy pixel is k x k screen pixels; for each screen pixel inside it, the area (as a share
  // of that screen pixel) each stripe covers: rectangles, so a product of overlaps along x and y
  float cov[3][64][64];
  if (k > 64) return false;
  float step = 1.0f / (float)k;
  for (int y = 0; y < k; y++) {
    float y0 = y * step, y1 = y0 + step;
    float lit_y = overlap(y0, y1, (1 - SUB_H) / 2, (1 + SUB_H) / 2) / step;
    float notch_y = overlap(y0, y1, (1 + SUB_H) / 2 - NOTCH_H, (1 + SUB_H) / 2) / step;
    for (int x = 0; x < k; x++) {
      float x0 = x * step, x1 = x0 + step;
      for (int c = 0; c < 3; c++) {
        float centre = (c + 0.5f) / 3, left = centre - SUB_W / 2;
        float lit_x = overlap(x0, x1, left, left + SUB_W) / step;
        float notch_x = overlap(x0, x1, left, left + NOTCH_W) / step;
        float v = lit_x * lit_y - notch_x * notch_y;
        cov[c][y][x] = v < 0 ? 0 : v;
      }
    }
  }
  uint8_t *mask = SDL_malloc((size_t)w * h * 4), *gap = SDL_malloc((size_t)w * h * 4);
  if (!mask || !gap) { SDL_free(mask); SDL_free(gap); return false; }
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      const int cy = y % k, cx = x % k;
      float lit = 0, ch[3] = {0, 0, 0};
      for (int c = 0; c < 3; c++) {
        float v = cov[c][cy][cx];
        lit += v;
        for (int o = 0; o < 3; o++) ch[o] += v * (o == c ? 1.0f : SUB_BLEED);
      }
      uint8_t *m = mask + ((size_t)y * w + x) * 4, *g = gap + ((size_t)y * w + x) * 4;
      for (int o = 0; o < 3; o++) {
        // a stripe passes its own colour whole and some of the others; lifted a little (clipped at
        // whole), since a third of a pixel per colour would leave the picture far darker than the
        // game's colours
        float v = ch[o] * SUB_LIFT;
        m[o] = (uint8_t)(v > 1 ? 255 : v * 255);
      }
      m[3] = 255;
      float dark = 1 - (lit > 1 ? 1 : lit);
      g[0] = g[1] = g[2] = (uint8_t)(GAP_GREY * dark);
      g[3] = 255;
    }
  SDL_UpdateTexture(real_mask, NULL, mask, w * 4);
  SDL_UpdateTexture(real_gap, NULL, gap, w * 4);
  SDL_free(mask);
  SDL_free(gap);
  SDL_SetTextureBlendMode(real_mask, SDL_BLENDMODE_MOD);
  SDL_SetTextureBlendMode(real_gap, SDL_BLENDMODE_ADD);
  SDL_SetTextureScaleMode(real_mask, SDL_SCALEMODE_NEAREST);
  SDL_SetTextureScaleMode(real_gap, SDL_SCALEMODE_NEAREST);
  SDL_SetTextureBlendMode(real_target, SDL_BLENDMODE_NONE);
  return true;
}

static bool draw_lcd_real(SDL_Renderer *ren, SDL_Texture *tex, const SDL_FRect *dst, float s) {
  // at least 6 screen pixels a Game Boy pixel inside the picture, so the stripes have room
  int k = (int)SDL_ceilf(s - 0.01f);
  if (k < 6) k = 6;
  if (k > 12) k = 12;
  if (!real_prepare(ren, k)) return false;
  SDL_SetRenderTarget(ren, real_target);
  SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
  SDL_RenderTexture(ren, tex, NULL, NULL);
  SDL_RenderTexture(ren, real_mask, NULL, NULL);
  SDL_RenderTexture(ren, real_gap, NULL, NULL);
  SDL_SetRenderTarget(ren, NULL);
  bool exact = SDL_fabsf(s - (float)k) < 0.01f;
  SDL_SetTextureScaleMode(real_target, exact ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
  SDL_RenderTexture(ren, real_target, NULL, dst);
  return true;
}

// --- Diorama ------------------------------------------------------------------------------------------

#include "watch.h"
static DioramaScene *diorama_scene;
static SDL_Texture *diorama_ui_tex, *diorama_fx_tex;
enum { BATTLE_UI_ALPHA = 175 };   // how solid a battle's windows are over the 3D picture

// A battle's windows over the 3D picture, a little smaller than the game draws them (pixels of the
// screen per Game Boy pixel, eased in as the camera comes down).
static float battle_ui_scale_of(const DioramaScene *v, int h) {
  float bt = v->battle;
  return (float)h / FB_H * (1 - 0.28f * (bt * bt * (3 - 2 * bt)));
}

// DWM_WIN_CHECK=1 (tests, tools/check_windows.py): where each picture's windows are drawn, by kind, and each pair where
// one of the message window's kind (M, its plate P, an answer A, one opening O) or a card stands on another window
static struct { char kind; SDL_FRect r; } win_seen[64];
static int win_seen_n, win_check = -1;
static void win_note(char kind, SDL_FRect r) {
  if (win_check < 0) win_check = getenv("DWM_WIN_CHECK") != NULL;
  if (win_check && win_seen_n < 64) win_seen[win_seen_n].kind = kind, win_seen[win_seen_n++].r = r;
}
static void win_report(int w, int h) {
  if (win_check <= 0) return;
  char line[1600];
  int at = snprintf(line, sizeof line, "win %llu:", (unsigned long long)gb.frame_count);
  for (int i = 0; i < win_seen_n && at < (int)sizeof line - 60; i++) {
    SDL_FRect a = win_seen[i].r;
    at += snprintf(line + at, sizeof line - at, " %c%.0f,%.0f,%.0f,%.0f", win_seen[i].kind, a.x, a.y, a.w, a.h);
    if (a.x < -2 || a.y < -2 || a.x + a.w > w + 2 || a.y + a.h > h + 2) at += snprintf(line + at, sizeof line - at, "[OUT]");
    for (int k = 0; k < i; k++) {
      SDL_FRect b = win_seen[k].r;
      char p = win_seen[k].kind, q = win_seen[i].kind;
      float x = fminf(a.x + a.w, b.x + b.w) - fmaxf(a.x, b.x), y = fminf(a.y + a.h, b.y + b.h) - fmaxf(a.y, b.y);
      if (x < 2 || y < 2 || (p == 'W' && q == 'W') || (p == 'M' && q == 'P')) continue;   // (the game's own layers; the plate on its window)
      at += snprintf(line + at, sizeof line - at, "[ON:%c:%.0fx%.0f]", p, x, y);
      if (at >= (int)sizeof line - 80) break;
    }
  }
  if (win_seen_n) printf("%s\n", line);
}

// one tile-sized piece of the battle's windows: tile (tx, ty) of the game's screen, cols x rows
// tiles, to (x, y) on the screen at s
static void ui_piece(SDL_Renderer *ren, int tx, int ty, int cols, int rows, float x, float y, float s) {
  SDL_FRect src = {tx * 8.0f, ty * 8.0f, cols * 8.0f, rows * 8.0f}, dst = {x, y, cols * 8 * s, rows * 8 * s};
  SDL_RenderTexture(ren, diorama_ui_tex, &src, &dst);
}

// The battle's windows, each where it suits the 3D battle: the party's status window (the one
// across the top, a column per monster) split into a small box under each monster; the command and
// message windows (those reaching the bottom) against the bottom left corner; other windows near
// the top against the top left, the rest as the game places them, around the middle.
// (v the scene, project where a map point is on the screen, 0..1: Diorama's camera or HD Enhanced's;
// no_message: the whole-width message window left out, HD Enhanced draws it as the field's)
static SDL_FRect talk_small;                  // the bag's description, with touch controls: big letters over the buttons' places (message_box_rect)
static SDL_FRect picture_rect;                // the Original display's picture with its border (draw_game)
static bool is_battle_message(int x0, int y0, int x1, int y1);
static SDL_FRect battle_window_at(const DioramaScene *v, int r, float s, float m, int w, int h) {
  int x0 = v->ui_rect[r].x0, y0 = v->ui_rect[r].y0, x1 = v->ui_rect[r].x1, y1 = v->ui_rect[r].y1;
  SDL_FRect src = {x0 * 8.0f, y0 * 8.0f, (x1 - x0 + 1) * 8.0f, (y1 - y0 + 1) * 8.0f}, dst = {0, 0, src.w * s, src.h * s};
  if (y1 >= 12 && touch_ui) {
    // between the thumbs, the game's whole width there: the windows beside one another stay so
    float room = tl.r - tl.l, t = s * fminf(1, fmaxf(tl.own ? 0.5f : 0.7f, room / (FB_W * s))), foot = tl.safe.y + tl.safe.h - fmaxf(m, 2 * tl.mm);
    dst = (SDL_FRect){tl.l + (room - FB_W * t) / 2 + src.x * t, foot - (FB_H - src.y) * t, src.w * t, src.h * t};
  }
  else if (y1 >= 12) dst.x = m + src.x * s, dst.y = h - m - (FB_H - src.y) * s;
  else if (y0 <= 5) dst.x = m + (touch_ui ? tl.safe.x : 0) + src.x * s, dst.y = m + src.y * s;
  else dst.x = w / 2.0f + (src.x - FB_W / 2.0f) * s, dst.y = h / 2.0f + (src.y - FB_H / 2.0f) * s;
  return dst;
}
// The party's boxes clear of the windows at the bottom, which hid their HP (12-24): all of them up over the
// message; one at a narrower window (the commands, the items) a little to its right where that does, else up.
// Returns how much of them shows: they are away while the camera is so close that they would be up on their monsters.
static float battle_boxes_clear(const DioramaScene *v, SDL_FRect box[3], const bool on[3], float s, float m, int w, int h, bool no_message) {
  float gap = 2 * s, up = 0;
  for (int r = 0; r < v->ui_rects; r++) {
    int x0 = v->ui_rect[r].x0, y0 = v->ui_rect[r].y0, x1 = v->ui_rect[r].x1, y1 = v->ui_rect[r].y1;
    if (y1 < 12) continue;
    SDL_FRect at = battle_window_at(v, r, s, m, w, h);
    bool message = is_battle_message(x0, y0, x1, y1);
    if (message && no_message) continue;
    for (int k = 0; k < 3; k++) {
      if (!on[k] || box[k].x >= at.x + at.w + gap || box[k].x + box[k].w + gap <= at.x || box[k].y + box[k].h + gap <= at.y) continue;
      if (message) {
        up = fmaxf(up, box[k].y + box[k].h + gap - at.y);
        continue;
      }
      float right = at.x + at.w + gap - box[k].x;
      if (right <= box[k].w * 0.4f && (k == 2 || !on[k + 1] || box[k].x + right + box[k].w + gap <= box[k + 1].x)) box[k].x += right;
      else box[k].y = at.y - gap - box[k].h;
    }
  }
  for (int k = 0; k < 3; k++) box[k].y -= up;
  return fminf(1, fmaxf(0, 1 - (up - h * 0.1f) / (h * 0.05f)));
}
static uint8_t ram1(uint16_t a);
static void battle_windows_of(SDL_Renderer *ren, const DioramaScene *v, bool (*project)(float, float, float, float *, float *),
                              int w, int h, bool no_message) {
  float s = battle_ui_scale_of(v, h), m = h * 0.02f;
  for (int r = 0; r < v->ui_rects; r++) {
    int x0 = v->ui_rect[r].x0, y0 = v->ui_rect[r].y0, x1 = v->ui_rect[r].x1, y1 = v->ui_rect[r].y1;
    if (x0 == 0 && y0 == 0 && x1 == 19 && y1 == 5) {
      // the status window: border, a 5-tile column per monster (name; HP; MP)
      float b = s * 0.72f, show = v->flat ? 1 : battle_fx.cards;    // (away while an effect plays on the enemies)
      SDL_FRect box[3] = {0};
      bool on[3];
      for (int k = 0; k < 3; k++) {
        float u, vv;
        // under the monster: just in front of its feet, on the ground
        on[k] = v->ally_on[k] && project(v->ally_x[k], v->battle_y + (v->flat ? 0 : diorama_floor_at(v, v->ally_x[k], v->ally_z[k])), v->ally_z[k] + 2, &u, &vv);
        if (on[k]) box[k] = (SDL_FRect){u * w - 7 * 8 * b / 2, vv * h + 2 * b, 7 * 8 * b, 5 * 8 * b};
      }
      int n = on[0] + on[1] + on[2];
      float need = n * 56 + (n - 1) * 2;
      bool row = false;
      if (touch_ui && n) {                      // between the thumbs; on a small 4:3 display in a row along the top
        float was = b, l = tl.l, end = tl.r;
        b = fminf(b, fmaxf(b * 0.8f, (tl.r - tl.l) / need));
        row = need * b > tl.r - tl.l + 1;
        if (row) l = settings.touch_left ? tl.fight.x + tl.fight.w + 3 * tl.k : tl.top_l, end = l + need * b;
        for (int k = 0; k < 3; k++) {
          if (!on[k]) continue;
          box[k].x += 28 * (was - b), box[k].w = 56 * b, box[k].h = 40 * b;
          box[k].x = row ? l : fmaxf(box[k].x, l), l = box[k].x + 58 * b;
          if (row) box[k].y = tl.row_y;
        }
        for (int k = 2; k >= 0; k--) if (on[k]) box[k].x = fminf(box[k].x, end - 56 * b), end = box[k].x - 2 * b;
      }
      if (!row) show *= battle_boxes_clear(v, box, on, s, m, w, h, no_message);
      if (show < 0.05f) continue;
      Uint8 solid;
      SDL_GetTextureAlphaMod(diorama_ui_tex, &solid);
      SDL_SetTextureAlphaMod(diorama_ui_tex, (Uint8)(solid * show));
      for (int k = 0; k < 3; k++) {
        if (!on[k]) continue;
        float bx = box[k].x, by = box[k].y;
        int c = 1 + 6 * k;
        win_note('U', box[k]);
        ui_piece(ren, 0, 0, 1, 1, bx, by, b);                       // corners and edges
        ui_piece(ren, 19, 0, 1, 1, bx + 6 * 8 * b, by, b);
        ui_piece(ren, 0, 5, 1, 1, bx, by + 4 * 8 * b, b);
        ui_piece(ren, 19, 5, 1, 1, bx + 6 * 8 * b, by + 4 * 8 * b, b);
        for (int t = 1; t <= 5; t++) {
          ui_piece(ren, t, 0, 1, 1, bx + t * 8 * b, by, b);
          ui_piece(ren, t, 5, 1, 1, bx + t * 8 * b, by + 4 * 8 * b, b);
        }
        for (int t = 1; t <= 3; t++) {
          ui_piece(ren, 0, 1, 1, 1, bx, by + t * 8 * b, b);
          ui_piece(ren, 19, 1, 1, 1, bx + 6 * 8 * b, by + t * 8 * b, b);
        }
        ui_piece(ren, c, 1, 5, 1, bx + 8 * b, by + 8 * b, b);       // the name
        ui_piece(ren, c, 3, 5, 2, bx + 8 * b, by + 2 * 8 * b, b);   // HP and MP
      }
      SDL_SetTextureAlphaMod(diorama_ui_tex, solid);
      continue;
    }
    if (no_message && is_battle_message(x0, y0, x1, y1)) continue;
    SDL_FRect src = {x0 * 8.0f, y0 * 8.0f, (x1 - x0 + 1) * 8.0f, (y1 - y0 + 1) * 8.0f}, dst = battle_window_at(v, r, s, m, w, h);
    // the name of the monster an order is for (PLAN): over that monster, by the menu's own count (wMenuCursors + 3)
    int k = gb.mem[W_MENU_CURSORS + 3] & 3;
    float u, vv;
    if (y0 > 5 && y1 < 12 && y1 - y0 == 2 && x1 - x0 < 8 && k < 3 && v->ally_on[k] && ram1(W_BATTLE_STATE) == 4) {
      float up = v->battle_y + (v->flat ? 0 : diorama_floor_at(v, v->ally_x[k], v->ally_z[k])) + v->ally_top[k] + 3;
      if (project(v->ally_x[k], up, v->ally_z[k], &u, &vv)) dst.x = roundf(u * w - dst.w / 2), dst.y = roundf(fmaxf(m, vv * h - dst.h));
    }
    win_note(is_battle_message(x0, y0, x1, y1) ? 'M' : 'V', dst);
    SDL_RenderTexture(ren, diorama_ui_tex, &src, &dst);
  }
}

// The game's own effect sprites (fx_rgba: a spell's flames), over the enemies. The Game Boy's battle shows the
// enemies alone, their feet on row 96, and never draws an effect on the party's side, whoever acts
// (PickBattleEffectForAction): so that row goes to their feet here, and the place the effect is for to its monster.
// (12-27: the picture's middle was on the display's, and an effect on the enemies burnt on the party's row)
static void battle_effect(SDL_Renderer *ren, const DioramaScene *v, bool (*project)(float, float, float, float *, float *), int w, int h, bool smooth) {
  enum { FEET = 96, W_EFFECT = 0xda81, W_POSITION = 0xdb54, W_ENEMIES = 0xdb75, W_SKILL = 0xdb8a, W_SPRITE_ON = 0xdd60, W_MODE = 0xdd68 };
  if (!diorama_fx_tex) {
    diorama_fx_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, FB_W, FB_H);
    if (diorama_fx_tex) SDL_SetTextureBlendMode(diorama_fx_tex, SDL_BLENDMODE_BLEND);
  }
  if (!diorama_fx_tex) return;
  tex_put(diorama_fx_tex, NULL, v->fx_rgba, FB_W * 4);
  SDL_SetTextureScaleMode(diorama_fx_tex, smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
  // each enemy's feet on the display, and the middle of their row
  float s = battle_ui_scale_of(v, h), at[3][2], mx = 0, my = 0;
  bool on[3];
  int n = 0;
  for (int k = 0; k < 3; k++) {
    int c = v->card_sprite[4 + k];
    float u, vv;
    on[k] = c >= 0 && project(battle_fx_home[4 + k][0], v->flat ? 0 : v->sprite[c].rise, battle_fx_home[4 + k][1] + 0.5f, &u, &vv);
    if (on[k]) at[k][0] = u * w, at[k][1] = vv * h, mx += at[k][0], my += at[k][1], n++;
  }
  if (n) mx /= n, my /= n;
  else mx = w / 2.0f, my = h / 2.0f + (FEET - FB_H / 2.0f) * s;
  // where the game draws each enemy, by how many there are; and an effect's place (its position code) as one of them
  static const uint8_t middle[3][3] = {{80}, {56, 104}, {32, 80, 128}};
  int all = ram1(W_ENEMIES), code = ram1(W_POSITION), k = -1;
  if (all < 1 || all > 3) all = n ? n : 1;
  bool each = ram1(W_EFFECT) == 0x2c || (ram1(W_EFFECT) == 0x15 && ram1(W_SKILL) == 0xc5);   // (one on every enemy)
  static int trace = -1;   // (DWM_FX_TRACE=1: each picture that shows one)
  if (trace < 0) trace = getenv("DWM_FX_TRACE") != NULL;
  if (trace) fprintf(stderr, "fx %lu skill %02x effect %02x on %d mode %d code %02x enemies %d target %d by %d\n", (unsigned long)gb.frame_count, ram1(W_SKILL), ram1(W_EFFECT), ram1(W_SPRITE_ON), ram1(W_MODE), code, all, ram1(0xdb89), ram1(0xdb88));
  if (ram1(W_SPRITE_ON) && !each) {
    if (ram1(W_MODE)) k = code == 1 ? (all == 1 ? 0 : all == 3 ? 1 : -1) : code == 2 || code == 3 ? code - 2 : code == 4 ? 0 : code == 6 ? 2 : -1;
    bool one = k >= 0 && k < all && on[k];
    // (on the one acting itself, MP drained to it: it has stepped forward)
    const DioramaSprite *o = one && ram1(0xdb88) == 4 + k ? &v->sprite[v->card_sprite[4 + k]] : NULL;
    float u, vv;
    if (o && project(o->x + o->w / 2, v->flat ? 0 : o->rise, o->z + 0.5f, &u, &vv)) at[k][0] = u * w, at[k][1] = vv * h;
    float x = one ? at[k][0] : mx, y = one ? at[k][1] : my, g = one ? middle[all - 1][k] : FB_W / 2.0f;
    SDL_RenderTexture(ren, diorama_fx_tex, NULL, &(SDL_FRect){x - g * s, y - FEET * s, FB_W * s, FB_H * s});
    return;
  }
  // one on each enemy: the picture in as many parts, each over its own
  for (k = 0; k < all; k++) {
    float g = middle[all - 1][k], a = k ? (middle[all - 1][k - 1] + g) / 2 : 0, b = k + 1 < all ? (g + middle[all - 1][k + 1]) / 2 : FB_W;
    float x = on[k] ? at[k][0] : mx + (g - FB_W / 2.0f) * s, y = on[k] ? at[k][1] : my;
    SDL_RenderTexture(ren, diorama_fx_tex, &(SDL_FRect){a, 0, b - a, FB_H}, &(SDL_FRect){x + (a - g) * s, y - FEET * s, (b - a) * s, FB_H * s});
  }
}
static void battle_windows(SDL_Renderer *ren, int w, int h) { battle_windows_of(ren, diorama_scene, diorama_gl_project, w, h, false); }

// --- party cards: Diorama's field shows the party on the right, a rounded see-through card for each
// monster (its picture, name, level, HP and MP), instead of the game's status bar under the field

enum { W_PARTY_ORDER = 0xca8e, W_RECORDS = 0xcac1, RECORD_SIZE = 0x95,
       M_NAME = 0x01, M_SPECIES = 0x09, M_STATUS = 0x4a, M_LEVEL = 0x4b, M_HP = 0x50, M_MAXHP = 0x52, M_MP = 0x54,
       M_MAXMP = 0x56 };

static uint8_t ram1(uint16_t a) {
  if (a >= 0xd000 && a < 0xe000 && gb.wram_mapped != 1) return gb.wram[1][a - 0xd000];
  return gb.mem[a];
}
static int ram16(uint16_t a) { return ram1(a) | ram1((uint16_t)(a + 1)) << 8; }

static void round_rect(SDL_Renderer *ren, SDL_FRect r, float rad, SDL_FColor c) {
  enum { SEG = 6 };
  SDL_Vertex vtx[1 + 4 * (SEG + 1)];
  int idx[3 * 4 * (SEG + 1)];
  vtx[0] = (SDL_Vertex){{r.x + r.w / 2, r.y + r.h / 2}, c, {0, 0}};
  int n = 1;
  const float corner[4][3] = {{r.x + r.w - rad, r.y + rad, -90}, {r.x + r.w - rad, r.y + r.h - rad, 0},
                              {r.x + rad, r.y + r.h - rad, 90}, {r.x + rad, r.y + rad, 180}};
  for (int k = 0; k < 4; k++)
    for (int i = 0; i <= SEG; i++) {
      float a = (corner[k][2] + 90.0f * i / SEG) * 3.14159265f / 180;
      vtx[n++] = (SDL_Vertex){{corner[k][0] + cosf(a) * rad, corner[k][1] + sinf(a) * rad}, c, {0, 0}};
    }
  int m = 0;
  for (int i = 1; i < n; i++) idx[m++] = 0, idx[m++] = i, idx[m++] = i + 1 < n ? i + 1 : 1;
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  SDL_RenderGeometry(ren, NULL, vtx, n, idx, m);
}

// HD menus: the game's windows and loose text as the party cards' panels, at the display's own
// resolution (diorama_scene.c style_ui); their letters and pictures (ui_rgba) go on top
typedef typeof(((DioramaScene *)0)->ui_panel[0]) UiPanel;
// The panels' colours. GAME is the game's own windows: the cream paper (#ffffd6) inside a black line,
// a line of paper and a black line twice as heavy, dark letters, the gold of its pictures (#bd9431)
// to light a choice and its brown (#7b4a10) for what is quieter. NIGHT is dark glass, light letters.
typedef struct {
  SDL_FColor paper, line, lit, rule;
  uint8_t ink[3], quiet[3], head[3];
} Theme;
static const Theme themes[2] = {
  {{1, 1, 0.84f, 0.97f}, {0.04f, 0.04f, 0.03f, 1}, {0.74f, 0.58f, 0.19f, 0.45f}, {0.04f, 0.04f, 0.03f, 1},
   {28, 26, 18}, {123, 74, 16}, {123, 74, 16}},
  {{0.06f, 0.08f, 0.13f, 0.88f}, {1, 1, 1, 0.30f}, {1, 1, 1, 0.18f}, {1, 1, 1, 0.30f},
   {255, 255, 255}, {170, 180, 200}, {255, 236, 150}},
};
#define TH (themes[settings.night_menus ? 1 : 0])

static SDL_FRect grow(SDL_FRect r, float d) { return (SDL_FRect){r.x - d, r.y - d, r.w + 2 * d, r.h + 2 * d}; }

// a window: `px` one of the game's pixels at this size, `rad` the corners' round
static void dq_window(SDL_Renderer *ren, SDL_FRect r, float px, float rad) {
  if (settings.night_menus) {
    round_rect(ren, grow(r, px / 3), rad + px / 3, TH.line);
    round_rect(ren, r, rad, TH.paper);
    return;
  }
  // inside the rectangle, as the game's corner tiles draw it
  SDL_FColor paper = TH.paper;
  paper.a = 1;
  round_rect(ren, r, rad, TH.line);
  round_rect(ren, grow(r, -px), rad - px > px ? rad - px : px, paper);
  round_rect(ren, grow(r, -2 * px), rad - 2 * px > px ? rad - 2 * px : px, TH.line);
  round_rect(ren, grow(r, -4 * px), rad - 4 * px > px ? rad - 4 * px : px, TH.paper);
}

static void ink(SDL_Texture *t, const uint8_t c[3]) { SDL_SetTextureColorMod(t, c[0], c[1], c[2]); }

// Where a panel's frame goes, in Game Boy pixels. The game leaves one pixel between a window's top
// edge and its letters, two under them and beside its cursor: here three on every side (the night
// theme's thin line leaves six as it is). Loose text gets the same round its letters.
static SDL_FRect window_frame(const UiPanel *p) {
  SDL_FRect r = {p->x0, p->y0, p->x1 - p->x0 + 1.0f, p->y1 - p->y0 + 1.0f};
  if (settings.night_menus) return r;
  if ((p->x0 + 2) % 8 == 0 && (p->y0 + 1) % 8 == 0) return (SDL_FRect){r.x - 5, r.y - 6, r.w + 10, r.h + 12};
  int top = p->y0 % 8 == 2 ? 1 : -1;            // (a piece cut off by another window ends as it did)
  return (SDL_FRect){r.x, r.y - top, r.w, r.h + top};
}

static void ui_panels(SDL_Renderer *ren, const UiPanel *p, int n, const SDL_FRect *game) {
  float s = game->w / FB_W, u = s / 3;
  for (int k = 0; k < n; k++) {
    SDL_FRect r = {game->x + p[k].x0 * s, game->y + p[k].y0 * s, (p[k].x1 - p[k].x0 + 1) * s, (p[k].y1 - p[k].y0 + 1) * s};
    if (p[k].rule) {
      // a divider: a line across the window
      round_rect(ren, (SDL_FRect){r.x, r.y + s / 2 - u, r.w, 2 * u}, u, TH.rule);
      continue;
    }
    SDL_FRect f = window_frame(&p[k]);
    r = (SDL_FRect){game->x + f.x * s, game->y + f.y * s, f.w * s, f.h * s};
    win_note('W', r);
    dq_window(ren, r, s, settings.night_menus ? 5 * u : 3 * s);
  }
}

static SDL_Texture *font_tex;           // the game's font (avatar.h's ui_tiles), white on clear
static SDL_Texture *card_pic[3];        // each card's monster, its six frames one under another
static int card_species[3] = {-1, -1, -1};

enum { GLYPH_PERCENT = UI_TILES_H / 8 * 16, GLYPH_SLASH };   // the port's own, in a row of its own under the game's
// a character code of the game's font for an ASCII one (digits, letters, the marks names use), -1
// for a space (panel_data.c's decode the other way)
static int font_code(char ch) {
  if (ch >= '0' && ch <= '9') return ch - '0';
  if (ch >= 'A' && ch <= 'Z') return 0x24 + ch - 'A';
  if (ch >= 'a' && ch <= 'z') return 0x3e + ch - 'a';
  switch (ch) {
  case '\'': return 0x5c;
  case ',': return 0x5e;
  case '.': return 0x5f;
  case '!': return 0x63;
  case '?': return 0x64;
  case '-': return 0x9c;
  case '+': return 0xa2;
  case ':': return 0xa3;
  case '%': return GLYPH_PERCENT;
  case '/': return GLYPH_SLASH;
  default: return -1;
  }
}

// the game's font as a texture, white on clear (made on first use)
static bool ensure_font(SDL_Renderer *ren) {
  if (font_tex) return true;
  if (!rom || !rom_is_usa) return false;
  static uint8_t px[UI_TILES_W * UI_TILES_H];
  static uint32_t rgba[UI_TILES_W * (UI_TILES_H + 8)];
  static const uint8_t own[2][8] = {{0x00, 0x62, 0x64, 0x08, 0x10, 0x26, 0x46, 0x00}, {0x02, 0x04, 0x04, 0x08, 0x10, 0x20, 0x20, 0x40}};
  if (!ui_tiles(rom, rom_size, px)) return false;
  for (int i = 0; i < UI_TILES_W * UI_TILES_H; i++) rgba[i] = px[i] == 3 ? 0xffffffffu : 0;
  for (int i = 0; i < 128; i++) rgba[(UI_TILES_H + i % 64 / 8) * UI_TILES_W + i / 64 * 8 + i % 8] = own[i / 64][i % 64 / 8] >> (7 - i % 8) & 1 ? 0xffffffffu : 0;
  font_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, UI_TILES_W, UI_TILES_H + 8);
  if (!font_tex) return false;
  SDL_UpdateTexture(font_tex, NULL, rgba, UI_TILES_W * 4);
  SDL_SetTextureBlendMode(font_tex, SDL_BLENDMODE_BLEND);
  SDL_SetTextureScaleMode(font_tex, SDL_SCALEMODE_NEAREST);
  return true;
}
static void glyph(SDL_Renderer *ren, int code, float x, float y, float size) {
  if (code < 0 || code > GLYPH_SLASH) return;
  SDL_FRect src = {(code % 16) * 8.0f, (code / 16) * 8.0f, 8, 8}, dst = {x, y, size, size};
  SDL_RenderTexture(ren, font_tex, &src, &dst);
}
static void card_text(SDL_Renderer *ren, const char *t, float x, float y, float size, bool right) {
  if (right) x -= strlen(t) * size;
  for (; *t; t++, x += size) glyph(ren, font_code(*t), x, y, size);
}

// --- the port's own menu work: the field menu on Start / X, the bag sorted from the item list, and
// the SETTINGS page (Select on the field menu's commands) where each of the port's changes to the
// game is switched on or off. The game is told only through assist.h's helpers, before a frame, so a
// recording replays them (REC_MENU, REC_SORT_*).

static bool menu_open_due;                                 // field_menu_open before the next frame
static int bag_sort_due = -1, bag_sort_shown = -1, bag_sort_next;   // BAG_SORT_*: due, last done, the next Select's

// a choice on the SETTINGS page: its set_setting key and values. The lower screen's list (PanelPresentation.java
// CHOICES) has the same groups, names, order and sentences: change both.
enum { ONLY_HD = 1, ONLY_ORIGINAL, ONLY_DIORAMA };   // does something in those displays only: said in the foot, grey in the others
typedef struct {
  const char *label;
  int key, n;
  const char *names[4];
  int values[4];
  const char *help[4];                        // what each choice does, in the page's foot while the row is lit (one: for them all)
  int only;
  const char *group;                          // the heading over it: the first row of a group
} PageOpt;

enum { PAGE_UPDATES = -100, PAGE_FLAGS = -101, PAGE_CONTROLS = -102, PAGE_ACCOUNT = -103, PAGE_STATES = -104, PAGE_QUIT = -106, PAGE_TOUCH = -107, PAGE_LAYOUT = -108 };   // rows that do something instead of choosing a setting
enum { PAGE_FULL = -200, PAGE_WINDOW = -201, PAGE_SOUND = -202 };   // a PC's own choices
enum { TOUCH_SHOW = -300, TOUCH_SIZE = -301, TOUCH_OPACITY = -302, TOUCH_BUZZ = -303, TOUCH_HAND = -304 };   // the touch controls' page

static const PageOpt page_opts[] = {
  {"Display", SET_DIORAMA, 3, {"Original", "HD Enhanced", "Diorama"}, {DISPLAY_ORIGINAL, DISPLAY_ENHANCED, DISPLAY_DIORAMA},
   {"The Game Boy's own picture.", "The whole map, wide, no pause between screens.", "The world as a 3D model."}, .group = "DISPLAY"},
  {"Diorama detail", SET_DETAIL, 2, {"Full", "Light"}, {DIORAMA_FULL, DIORAMA_LIGHT},
   {"Everything drawn.", "Less to draw: a softer picture, no reflections in water, no sun rays."}, ONLY_DIORAMA},
  {"Camera distance", SET_DISTANCE, 3, {"Near", "Standard", "Far"}, {DIORAMA_NEAR, DIORAMA_STANDARD, DIORAMA_FAR},
   {"Closer to you. Battles stay as they are.", "As the scenes were made for.", "More of the map. Battles stay as they are."}, ONLY_DIORAMA},
  {"Miniature blur", SET_BLUR, 3, {"Off", "Soft", "Full"}, {DIORAMA_BLUR_OFF, DIORAMA_BLUR_SOFT, DIORAMA_BLUR_FULL},
   {"Sharp all over.", "A little soft far from you.", "Soft in front of you and behind, as in a photo of a model."}, ONLY_DIORAMA},
  {"Size", SET_SCALE, 2, {"Fill", "Pixel-perfect"}, {0, 1}, {"The picture as big as the screen allows.", "Every Game Boy pixel the same size, so a little smaller."}},
  {"Pixels", SET_SMOOTH, 2, {"Sharp", "Smooth"}, {0, 1}, {"Hard edges, as drawn.", "Soft edges."}},
  {"Screen filter", SET_FILTER, 4, {"Off", "GBC", "Grid", "Screen"}, {FILTER_OFF, FILTER_COLOUR, FILTER_LCD, FILTER_GBC_SCREEN},
   {"The colours as they are.", "The Game Boy Color's own colours.", "Its colours, and the gaps between its pixels.", "Its colours, and its pixels' stripes."}, ONLY_ORIGINAL},
  {"SGB border", SET_BORDER, 2, {"Off", "On"}, {0, 1}, {"No border.", "The Super Game Boy's border round the picture."}, ONLY_ORIGINAL},

  {"Menus", SET_MENUS, 3, {"Game", "Panels", "Compact"}, {MENUS_GAME, MENUS_PANELS, MENUS_COMPACT},
   {"The game's own windows.", "Redrawn windows, where the game has them.", "Smaller, the field menu in the top left."}, ONLY_HD, .group = "MENUS"},
  {"Menu colours", SET_NIGHT_MENUS, 2, {"Game", "Night"}, {0, 1}, {"The game's cream and black.", "Dark windows, light letters."}},
  {"Menu party", SET_MENU_PARTY, 2, {"Hidden", "Shown"}, {0, 1}, {"The field menu without the party under it.", "The party under the field menu."}, ONLY_HD},
  {"Item list", SET_ITEM_LIST, 2, {"Game", "Whole bag"}, {0, 1}, {"The game's five a page.", "The whole bag at once, with ways to sort it."}, ONLY_HD},
  {"Status", SET_CARDS, 2, {"Classic bar", "Cards"}, {0, 1}, {"The game's bar: level, HP and MP.", "A card for each monster."}, ONLY_HD},
  {"Minimap", SET_MINIMAP, 2, {"Off", "On"}, {0, 1}, {"No map over the game.", "A small map of the floor on gate floors."}},

  {"Hold B to run", SET_RUN, 2, {"Off", "On"}, {0, 1}, {"Always walking, as in the game.", "Twice as fast while B is held."}, .group = "PLAY"},
  {"Seamless map", SET_SEAMLESS, 2, {"Off", "On"}, {0, 1}, {"A pause at each screen's edge.", "No pause at a screen's edge, and everyone stays in place."}, ONLY_HD},
  {"Instant text", SET_INSTANT, 2, {"Hold", "Always"}, {0, 1}, {"Letters one by one. Holding its button shows all of them.", "Every message at once."}},
  {"Fast forward", SET_FF, 4, {"Off", "x1.5", "x2", "x4"}, {0, 3, 4, 8}, {"Outside battles, until you change it or close the game."}},
  {"Fast forward in battles", SET_FF_BATTLE, 2, {"Off", "On"}, {0, 1}, {"Battles at the game's speed.", "Battles at the speed in the next row."}},
  {"Battle speed", SET_FF_SPEED, 4, {"x2", "x3", "x4", "x8"}, {2, 3, 4, 8}, {"How fast battles go with fast forward on."}},

  {"Controls", PAGE_CONTROLS, 1, {"Change"}, {0}, {"Which button or key does what."}, .group = "SYSTEM"},
  {"Touch controls", PAGE_TOUCH, 1, {"Change"}, {0}, {"The buttons on the screen: size, look and layout."}},      // (left out where there is no touch screen: page_at)
#ifdef DESKTOP
  {"Full screen", PAGE_FULL, 2, {"Off", "On"}, {0, 1}, {"In a window.", "The whole display."}},
  {"Window", PAGE_WINDOW, 4, {"800x720", "1280x720", "1600x900", "1920x1080"}, {0, 1, 2, 3}, {"The window's size."}},
  {"Sound", PAGE_SOUND, 4, {"Off", "Low", "Medium", "Full"}, {0, 1, 2, 3}, {"How loud the game is."}},
#endif
  {"Save states", PAGE_STATES, 1, {"Open"}, {0}, {"Keep the game exactly as it is now, or go back to a state."}},
  {"Start screen", SET_START_SCREEN, 2, {"Off", "On"}, {0, 1}, {"The app opens right where you left off.", "The app opens with Continue, New game and Settings."}},
  {"Achievements", PAGE_ACCOUNT, 1, {"Sign in"}, {0}, {"RetroAchievements, with a free account."}},
#if !defined DESKTOP || defined _WIN32
  {"Updates", PAGE_UPDATES, 1, {"Check now"}, {0}, {"Looks for a newer version of this port."}},
#endif
#ifdef DESKTOP
  {"Quit", PAGE_QUIT, 1, {""}, {0}, {"Closes the game. Your place is kept."}},
#endif

  {"Frame rate", SET_FPS, 2, {"Hidden", "Shown"}, {0, 1}, {"Pictures a second, in the corner."}, .group = "FOR TESTERS"},
  {"Test recording", SET_RECORD, 2, {"Off", "On"}, {0, 1}, {"Nothing is recorded.", "Keeps your last 40 play recordings on this device to help find bugs. Nothing is sent."}},
#ifdef DESKTOP
  {"Flag reports", PAGE_FLAGS, 1, {"Open folder"}, {0}, {"The Diorama pictures you flagged."}},
#else
  {"Flag reports", PAGE_FLAGS, 1, {"Export"}, {0}, {"Copies your Diorama flag reports, to paste to the developer."}},
#endif
};
static const PageOpt touch_opts[] = {
  {"Touch controls", TOUCH_SHOW, 3, {"Auto", "On", "Off"}, {TOUCH_AUTO, TOUCH_ON, TOUCH_OFF},
   {"Shown when you touch the screen, away when you use a controller.", "Always shown.", "Never shown."}},
  {"Button size", TOUCH_SIZE, 3, {"Small", "Medium", "Large"}, {0, 1, 2}, {"How big all the buttons are."}},
  {"Button opacity", TOUCH_OPACITY, 4, {"35%", "55%", "75%", "90%"}, {0, 1, 2, 3}, {"How strongly the buttons are drawn."}},
  {"Vibration", TOUCH_BUZZ, 3, {"Off", "Light", "Strong"}, {0, 1, 2}, {"A short buzz with each press."}},
  {"Buttons", TOUCH_HAND, 2, {"Right-handed", "Left-handed"}, {0, 1}, {"The cross on the left, A and B on the right.", "A and B on the left, the cross on the right."}},
  {"Edit layout", PAGE_LAYOUT, 1, {"Open"}, {0}, {"Move, resize or hide each button."}},
};
enum { PAGE_OPTS = sizeof page_opts / sizeof page_opts[0], TOUCH_OPTS = sizeof touch_opts / sizeof touch_opts[0] };

static struct {
  bool on;
  int sel;
  bool touch;                // the touch controls' page over it
  int sel_was;               // the row under that page
  bool alone;                // there is none under it: the lower screen opened it
  bool follow;               // the rows move so that the lit one is in sight (a button or a key chose it)
  float scroll, scroll_max;  // how far the rows are moved up, in pixels
} spage;
static void touch_page_open(void) {      // (from the lower screen: left again, it goes back to the game)
  memset(&spage, 0, sizeof spage);
  spage.on = spage.touch = spage.follow = spage.alone = true;
}
static int page_rows(void) { return spage.touch ? TOUCH_OPTS : PAGE_OPTS - !touch_there; }
static const PageOpt *page_at(int i) {
  if (spage.touch) return &touch_opts[i];
  for (int k = 0; k <= i && !touch_there; k++) if (page_opts[k].key == PAGE_TOUCH) i++;
  return &page_opts[i];
}
static bool page_grey(const PageOpt *o) {
  return o->only == ONLY_DIORAMA ? settings.diorama != DISPLAY_DIORAMA : o->only && (o->only == ONLY_ORIGINAL) != (settings.diorama == DISPLAY_ORIGINAL);
}

static int page_value(int key) {
  switch (key) {
  case SET_DIORAMA: return settings.diorama;
  case SET_HOOKS: return settings.hooks == HOOKS_ALL_C ? HOOKS_ALL_C : settings.hooks == HOOK_ON;
  case SET_DETAIL: return settings.detail;
  case SET_BLUR: return settings.blur;
  case SET_DISTANCE: return settings.distance;
  case SET_MENUS: return settings.menus;
  case SET_MENU_PARTY: return settings.menu_party;
  case SET_ITEM_LIST: return settings.item_list;
  case SET_RUN: return settings.run;
  case SET_SEAMLESS: return settings.seamless;
  case SET_CARDS: return settings.party_cards;
  case SET_MINIMAP: return minimap_on();
  case SET_FF_SPEED: return settings.ff_speed;
  case SET_FF: return ff_field;
  case SET_FF_BATTLE: return ff_battle;
  case SET_SCALE: return settings.integer_scale;
  case SET_SMOOTH: return settings.smooth;
  case SET_RECORD: return settings.record_play;
  case SET_INSTANT: return settings.instant_text;
  case SET_FILTER: return settings.filter;
  case SET_BORDER: return settings.sgb_border;
  case SET_FPS: return settings.show_fps;
  case SET_START_SCREEN: return settings.start_screen;
  case SET_NIGHT_MENUS: return settings.night_menus;
  case TOUCH_SHOW: return settings.touch;
  case TOUCH_SIZE: return settings.touch_size;
  case TOUCH_OPACITY: return settings.touch_opacity;
  case TOUCH_BUZZ: return settings.touch_buzz;
  case TOUCH_HAND: return settings.touch_left;
#ifdef DESKTOP
  case PAGE_FULL: return settings.full_screen;
  case PAGE_WINDOW: return window_index();
  case PAGE_SOUND: return settings.volume;
#endif
  default: return 0;
  }
}

// The Settings page's rows, so that the lower screen's list is the same one: "key label group only value names values
// sentences", the last three with '|' between (group: the heading over it, only on its first row; only: 1 the HD
// displays, 2 the original one, 3 Diorama). DWM_PAGE_LIST=FILE writes it (tools/panel_shots.py)
static void page_list(char *t, size_t size) {
  size_t n = 0;
  t[0] = 0;
  for (int i = 0; i < PAGE_OPTS; i++) {
    const PageOpt *o = &page_opts[i];
    if (o->key == PAGE_TOUCH && !touch_there) continue;
    char names[128] = "", values[64] = "", help[400] = "";
    for (int k = 0; k < o->n; k++) {
      size_t a = strlen(names), b = strlen(values), c = strlen(help);
      snprintf(names + a, sizeof names - a, "%s%s", k ? "|" : "", o->names[k]);
      snprintf(values + b, sizeof values - b, "%s%d", k ? "|" : "", o->values[k]);
      snprintf(help + c, sizeof help - c, "%s%s", k ? "|" : "", o->help[k] ? o->help[k] : o->help[0]);
    }
    int w = snprintf(t + n, size - n, "%d\t%s\t%s\t%d\t%d\t%s\t%s\t%s\n", o->key, o->label, o->group ? o->group : "",
                     o->only, page_value(o->key), names, values, help);
    if (w < 0 || (size_t)w >= size - n) break;
    n += (size_t)w;
  }
}

static int page_index(const PageOpt *o) {
  int v = page_value(o->key);
  for (int i = 0; i < o->n; i++)
    if (o->values[i] == v) return i;
  return 0;
}

// The Updates row: the Android app checks this port's GitHub releases and offers a newer one
// (Updater.java, through DwmActivity.checkForUpdatesNow); elsewhere there is nothing to update
static void call_activity_static(const char *name) {
#ifdef __ANDROID__
  JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
  jobject act = (jobject)SDL_GetAndroidActivity();
  if (env && act) {
    jclass c = (*env)->GetObjectClass(env, act);
    jmethodID m = c ? (*env)->GetStaticMethodID(env, c, name, "()V") : NULL;
    if (m) (*env)->CallStaticVoidMethod(env, c, m);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (c) (*env)->DeleteLocalRef(env, c);
    (*env)->DeleteLocalRef(env, act);
  }
#else
  (void)name;
#endif
}

#ifdef _WIN32
static void update_page_ask(void);
#endif
static void check_updates_now(void) {
#ifdef __ANDROID__
  call_activity_static("checkForUpdatesNow");
#elif defined(_WIN32)
  update_page_ask();
#else
  note("New versions are on the release page.", NULL);
#endif
}

// The Flag reports row: the Diorama flag reports onto the clipboard to paste to the developer
// (FlagExport.java, through DwmActivity.exportFlagsNow); on Windows they are in the data folder
static void export_flags_now(void) {
#ifdef __ANDROID__
  call_activity_static("exportFlagsNow");
#else
  char p[1100], url[1200];
  path_in_data(p, sizeof p, "diorama-reports");
  SDL_CreateDirectory(p);
  snprintf(url, sizeof url, "file:///%s", p);
  for (char *q = url; *q; q++) if (*q == '\\') *q = '/';
  if (!SDL_OpenURL(url)) note("The reports' folder:", p);
#endif
}

static bool menus_up(void);
static bool edit_up(void);
static bool pages_input(uint8_t pressed);
static void pages_draw(SDL_Renderer *ren, int w, int h);
static bool start_active(void);
static void ra_open_login(void);
static bool signed_in(void) {
  char user[64], msg[128];
  return ra_login_state(user, sizeof user, msg, sizeof msg) == RA_LOGGED_IN;
}
#ifdef DESKTOP
static void login_open(void);

// a PC's own rows: true when the row was one
static bool page_desktop(const PageOpt *o, int d) {
  int next = o->values[(page_index(o) + d + o->n) % o->n];
  switch (o->key) {
  case PAGE_FULL: if (!full_screen()) window_keep(); full_screen_set(next != 0); break;
  case PAGE_WINDOW: window_set(next, d); break;
  case PAGE_SOUND: settings.volume = next; volume_set(); break;
  case PAGE_QUIT: if (d > 0) quit_asked = true; return true;
  default: return false;
  }
  save_settings();
  return true;
}
static const char *page_text_pc(const PageOpt *o, char *buf, size_t size) {
  if (o->key == PAGE_WINDOW && window_index() < 0) {
    int w = settings.win_w, h = settings.win_h;
    if (app_win && !full_screen()) SDL_GetWindowSize(app_win, &w, &h);
    snprintf(buf, size, "%dx%d", w, h);
    return buf;
  }
  return o->names[page_index(o)];
}
#else
static bool page_desktop(const PageOpt *o, int d) { (void)o, (void)d; return false; }
static const char *page_text_pc(const PageOpt *o, char *buf, size_t size) { (void)buf, (void)size; return o->names[page_index(o)]; }
#endif
// what a row shows, where that isn't one of its names
static const char *page_text(const PageOpt *o, char *buf, size_t size) {
  if (o->key == PAGE_ACCOUNT) return signed_in() ? "Sign out" : "Sign in";
  if (o->key != SET_INSTANT || settings.instant_text) return page_text_pc(o, buf, size);
  const char *b = act_button(ACT_TEXT);
  if (!b[0] || touch_shown()) return "Off";
  snprintf(buf, size, "Hold %s", b);
  return buf;
}

static void touch_buzz(int ms);
static void edit_open(void);                  // touch_edit.h
static void settings_page_input(uint8_t pressed) {
  if (pressed & (JOY_B | JOY_SELECT | JOY_START)) {
    if (spage.touch && !spage.alone) spage.touch = false, spage.sel = spage.sel_was, spage.follow = true;
    else spage.on = spage.touch = spage.alone = false;
    return;
  }
  int rows = page_rows();
  if (pressed & JOY_UP) spage.sel = (spage.sel + rows - 1) % rows;
  if (pressed & JOY_DOWN) spage.sel = (spage.sel + 1) % rows;
  if (pressed & (JOY_UP | JOY_DOWN)) spage.follow = true;
  int d = (pressed & (JOY_RIGHT | JOY_A)) ? 1 : (pressed & JOY_LEFT) ? -1 : 0;
  if (d) {
    const PageOpt *o = page_at(spage.sel);
    if (o->key == PAGE_TOUCH) { if (d > 0) spage.touch = true, spage.sel_was = spage.sel, spage.sel = 0, spage.follow = true; return; }
    if (o->key == PAGE_LAYOUT) { if (d > 0) edit_open(); return; }
    if (spage.touch) {
      int next = o->values[(page_index(o) + d + o->n) % o->n];
      switch (o->key) {
      case TOUCH_SHOW: settings.touch = next; break;
      case TOUCH_SIZE: settings.touch_size = next; break;
      case TOUCH_OPACITY: settings.touch_opacity = next; break;
      case TOUCH_BUZZ: settings.touch_buzz = next, touch_buzz(12); break;
      default: settings.touch_left = next; break;
      }
      save_settings();
      return;
    }
    if (o->key == PAGE_CONTROLS) { if (d > 0) controls_open(); return; }
    if (o->key == PAGE_STATES) { if (d > 0) states_open(); return; }
    if (o->key == PAGE_ACCOUNT) {
      if (d > 0 && signed_in()) ra_logout(), note("Signed out", NULL);
      else if (d > 0) ra_open_login();
      return;
    }
    if (page_desktop(o, d)) return;
    if (o->key == PAGE_UPDATES || o->key == PAGE_FLAGS) {
      if (d > 0) (o->key == PAGE_UPDATES ? check_updates_now : export_flags_now)();
    } else set_setting(o->key, o->values[(page_index(o) + d + o->n) % o->n]);
  }
}

// The buttons on their way to the game (each display frame, before the game frames): the SETTINGS
// page takes them all while it's up; the field menu's button (Start or X, unless the player chose others) opens
// it where A would; Select in the item list sorts the bag the next of three ways. A button that did one
// of these doesn't reach the game until it is let go.
static bool start_active(void);
static void start_input(uint8_t pressed);

// (`menu`: the field menu's button is held; `spare_b`: one that is nothing else, a B where no menu opens)
static void game_buttons(uint8_t *joy, bool menu, bool spare_b) {
  static uint8_t was, held_mask;
  static bool menu_was;
  uint8_t j = (uint8_t)(*joy | (spare_b ? JOY_B : 0));
  uint8_t pressed = (uint8_t)(j & ~was);
  bool menu_new = menu && !menu_was;
  was = j, menu_was = menu;
  if (menus_up()) {
    // the keyboard's, the mouse's and a finger's presses come as events (menu_event); its keys still down when the
    // menu closes are held back from the game
    pressed |= menu_keys;
    j |= menu_kb, was = j;
  }
  menu_keys = 0;
  if (pages_input(pressed)) { held_mask = j; *joy = 0; return; }
  if (spage.on || start_active()) {
    if (spage.on) settings_page_input(pressed);
    else start_input(pressed);
    held_mask = j;
    *joy = 0;
    return;
  }
  if (rom && rom_is_usa) {
    if (menu_new && field_menu_allowed(&gb)) {
      menu_open_due = true;
      held_mask |= (uint8_t)(j & (JOY_START | JOY_B));
    } else if ((pressed & JOY_SELECT) && field_menu_up(&gb) && gb.mem[W_FIELD_MENU_STATE] == 2) {
      // the field menu's Select closed it; here it opens the SETTINGS page
      spage.on = true;
      held_mask = j;
      *joy = 0;
      return;
    } else if (settings.item_list && (pressed & JOY_SELECT) && item_list_up(&gb)) {
      bag_sort_due = bag_sort_next;
      bag_sort_next = (bag_sort_next + 1) % BAG_SORTS;
      held_mask |= JOY_SELECT;
    }
  }
  held_mask &= j;
  *joy = (uint8_t)(j & ~held_mask);
}

#define KEYS_CHANGE keys_line("+Left Right change")

static int text_wrapped(SDL_Renderer *ren, const char *t, float x, float y, float g, float pitch, int cols);

// Every row as big as a hand held screen needs (a finger's 7 mm, 6 where a controller is used), as many as there is
// room for, on a device; a PC's window has them closer. The rest is reached by moving on (the lit row stays in sight)
// or by a drag; in the foot, what the lit row's choice does.
static void settings_page_draw(SDL_Renderer *ren, int w, int h) {
  static bool was_on;
  if (!spage.on) { was_on = false; return; }
  if (!ensure_font(ren)) return;
  if (!was_on) was_on = spage.follow = true;
  bool finger = touch_shown(), device = touch_there && tl.mm > 0;
  int rows = page_rows();
  enum { COLS = 36 };
  float g = h / (h < 800 ? 40.0f : 48.0f), pitch = g * 1.55f, m = h * 0.03f, beside = finger ? 2 * tl.back.w + 2 * m : 0;
  SDL_FRect safe = device ? tl.safe : (SDL_FRect){0, 0, (float)w, (float)h};
  if (device) pitch = fmaxf(pitch, (finger ? 7 : 6) * tl.mm), g = pitch / 2.4f;
  g = fminf(g, (safe.w - beside - 2 * m) / COLS), pitch = fminf(pitch, g * 2.6f);
  if (device) pitch = fmaxf(pitch, (finger ? 7 : 6) * tl.mm);
  float hp = g * 2.1f, all = 0, sel_y = 0, sel_h = pitch;             // hp: a group's heading
  for (int i = 0; i < rows; i++) {
    float head = page_at(i)->group && !spage.touch ? hp : 0;
    if (i == spage.sel) sel_y = all, sel_h = head + pitch;
    all += head + pitch;
  }
  float fg = g * 0.72f, fp = fg * 1.4f, top = 2.6f * g, foot = 2 * fp + 0.9f * g + (finger ? 0.5f : 1.7f) * g;
  float pw = COLS * g, ph = fminf(top + all + foot, safe.h - 2 * m);
  SDL_FRect r = {roundf(device ? safe.x + (safe.w - pw) / 2 : m), roundf(device ? safe.y + (safe.h - ph) / 2 : m), pw, ph};
  if (finger && r.x < tl.back.x + tl.back.w + m && tl.back.x < w / 2.0f) r.x = fminf(tl.back.x + tl.back.w + m, w - pw - m);
  SDL_FRect view = {r.x, r.y + top, r.w, r.h - top - foot};
  spage.scroll_max = fmaxf(0, all - view.h);
  if (spage.follow) {
    if (sel_y < spage.scroll) spage.scroll = sel_y;
    if (sel_y + sel_h > spage.scroll + view.h) spage.scroll = sel_y + sel_h - view.h;
  }
  spage.scroll = fminf(fmaxf(spage.scroll, 0), spage.scroll_max);
  float u = g / 8;
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  hit_clear();
  dq_window(ren, r, g / 8, 6 * u);
  float x = r.x + g, y = view.y - spage.scroll;
  ink(font_tex, TH.head);
  card_text(ren, spage.touch ? "TOUCH CONTROLS" : "SETTINGS", x, r.y + 1.1f * g, g, false);
  SDL_SetRenderClipRect(ren, &(SDL_Rect){(int)view.x, (int)view.y, (int)view.w, (int)view.h});
  for (int i = 0; i < rows; i++, y += pitch) {
    const PageOpt *o = page_at(i);
    if (o->group && !spage.touch) {
      ink(font_tex, TH.head);
      card_text(ren, o->group, x, y + hp - 1.3f * g, g * 0.8f, false);
      float lx = x + (strlen(o->group) + 1) * g * 0.8f;
      round_rect(ren, (SDL_FRect){lx, y + hp - 0.95f * g, r.x + r.w - 1.2f * g - lx, fmaxf(1, u * 0.8f)}, 0.4f * u, TH.rule);
      y += hp;
    }
    SDL_FRect row = {r.x + g * 0.6f, y, r.w - g * 1.4f, pitch}, seen;
    char buf[32];
    if (!SDL_GetRectIntersectionFloat(&row, &view, &seen)) continue;
    hit_add(seen, i, 0);
    if (i == spage.sel) round_rect(ren, row, 3 * u, TH.lit);
    ink(font_tex, TH.ink);
    if (page_grey(o)) SDL_SetTextureAlphaMod(font_tex, 105);
    float ty = y + (pitch - g) / 2;
    card_text(ren, o->label, x, ty, g, false);
    card_text(ren, page_text(o, buf, sizeof buf), r.x + r.w - 1.4f * g, ty, g, true);
    SDL_SetTextureAlphaMod(font_tex, 255);
  }
  SDL_SetRenderClipRect(ren, NULL);
  if (spage.scroll_max > 0) {                 // how far down, on the right edge
    float bh = view.h * view.h / all;
    round_rect(ren, (SDL_FRect){r.x + r.w - 0.72f * g, view.y + (view.h - bh) * spage.scroll / spage.scroll_max, 0.3f * g, bh}, 0.15f * g, TH.rule);
  }
  // the foot: what this is, for the choice it has now
  const PageOpt *o = page_at(spage.sel);
  int at = page_index(o);
  const char *what = o->help[at] ? o->help[at] : o->help[0];
  char line[160];
  snprintf(line, sizeof line, "%s%s", o->only == ONLY_HD ? "HD displays only. " : o->only == ONLY_ORIGINAL ? "Original display only. " : o->only == ONLY_DIORAMA ? "Diorama only. " : "", what ? what : "");
  y = r.y + r.h - foot + 0.45f * g;
  round_rect(ren, (SDL_FRect){r.x + g, y - 0.2f * g, r.w - 2 * g, fmaxf(1, u * 0.8f)}, 0.4f * u, TH.rule);
  ink(font_tex, TH.ink);
  text_wrapped(ren, line, x, y + 0.35f * g, fg, fp, (int)((r.w - 2 * g) / fg));
  if (!finger) {
    ink(font_tex, TH.quiet);
    card_text(ren, KEYS_CHANGE, x, r.y + r.h - 1.7f * g, g * 0.75f, false);
  }
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}

// Where the menus go: where the game has them, or (compact) smaller: the field menu in the top left
// of the display, everything else (messages, choices) at the bottom in the middle
static SDL_FRect ui_place(const SDL_FRect *game, int h, bool field_menu) {
  if (settings.menus != MENUS_COMPACT) return *game;
  float s = game->w / FB_W, m = h * 0.03f;
  if (field_menu) {
    float us = s * 0.6f;
    return (SDL_FRect){m, m, FB_W * us, FB_H * us};
  }
  float us = s * 0.8f;
  return (SDL_FRect){game->x + (game->w - FB_W * us) / 2, game->y + game->h - FB_H * us - m * 0.3f, FB_W * us, FB_H * us};
}

// the whole bag instead of the game's five-name window (cells 8,2 to 19,12): a column for each of the game's
// pages of five, so Left and Right (the game's page turns) go across and Up and Down along one; the
// game's cursor (page * 5 + row) lit, and the order Select last sorted by
enum { BAG_ROOM = 20 };
static int bag_count(void) {
  int n = 0;
  for (int i = 0; i < BAG_ROOM; i++) n += gb.mem[W_INVENTORY + i] != 0 && gb.mem[W_INVENTORY + i] != 0xff;
  return n;
}
static void bag_count_text(char *t, size_t size, const char *before) {
  int n = bag_count();
  snprintf(t, size, "%s%d/%d%s", before, n, BAG_ROOM, n >= BAG_ROOM ? " full" : "");
}
// at a shop and at the vault, beside the gold: how full the bag is. `gold` is the gold's window as drawn
static void bag_plate(SDL_Renderer *ren, SDL_FRect gold, float us, int w) {
  if (!ensure_font(ren)) return;
  char t[24];
  bag_count_text(t, sizeof t, "Bag ");
  float g = 8 * us, pw = strlen(t) * g + 14 * us, gap = 2 * us, end = !touch_ui ? w - 2 * us : gold.y > tl.ff.y + tl.ff.h ? tl.safe.x + tl.safe.w - 2 * us : tl.talk_r;
  SDL_FRect p = {gold.x + gold.w + gap, gold.y, pw, gold.h};
  if (p.x + p.w > end) g = 6 * us, p.w = strlen(t) * g + 12 * us;
  if (p.x + p.w > end) return;
  win_note('b', p);
  dq_window(ren, p, us, settings.night_menus ? 5 * us / 3 : 3 * us);
  ink(font_tex, bag_count() >= BAG_ROOM ? TH.head : TH.ink);
  card_text(ren, t, p.x + (p.w - strlen(t) * g) / 2, p.y + (p.h - g) / 2, g, false);
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}
static void bag_list_draw(SDL_Renderer *ren, const SDL_FRect *r, int w) {
  if (!ensure_font(ren)) return;
  int n = gb.mem[W_MENU_LIST_COUNT];
  if (n > 20) n = 20;
  int sel = gb.mem[W_MENU_CURSORS + 2] * 5 + (gb.mem[W_MENU_CURSORS + 1] & 0x7f);
  enum { COL = 68 };
  // under the command window (its bottom edge is at 37), all four columns on the display: further left
  // or smaller where the menus are drawn big (Panels)
  float ls = r->w / FB_W, m = w * 0.012f, bw = 4 * COL + 10, us = fminf(ls, (w - 2 * m) / bw), u = us / 3;
  if (touch_ui) {                             // no wider than its pages, its letters 2 mm at least: over the buttons' places if need be
    bw = (n > 15 ? 4 : n > 10 ? 3 : 2) * COL + 10;
    us = fminf(fmaxf(fminf(ls, (tl.fit_r - tl.fit_l) / bw), 2 * tl.mm / 6), (tl.safe.w - 2 * m) / bw), u = us / 3;
  }
  SDL_FRect p = {roundf(fmaxf(m, fminf(r->x + 2 * ls, w - m - bw * us))), roundf(r->y + 40 * ls), bw * us, 64 * us};
  if (touch_ui) p.x = roundf(fminf(fmaxf((tl.fit_l + tl.fit_r - p.w) / 2, tl.safe.x + m), tl.safe.x + tl.safe.w - m - p.w));
  // (clear of the button that sorts it, where there is room beside it)
  SDL_FRect sort = tl.extra;
  if (touch_ui && touch_meet(p, sort, 3 * us)) {
    float left = sort.x - 4 * us - p.w, right = sort.x + sort.w + 4 * us;
    if (left >= tl.safe.x + 2 * us) p.x = roundf(left);
    else if (right + p.w <= tl.safe.x + tl.safe.w - 2 * us) p.x = roundf(right);
  }
  win_note('B', p);
  dq_window(ren, p, us, settings.night_menus ? 5 * u : 3 * us);
  static const char *const order[BAG_SORTS] = {"by number", "by name", "most held"};
  char head[48];
  if (touch_ui) snprintf(head, sizeof head, "%s", bag_sort_shown >= 0 ? order[bag_sort_shown] : "");
  else snprintf(head, sizeof head, "%s%s%s%s", act_button(ACT_SELECT), act_button(ACT_SELECT)[0] ? " sorts" : "", bag_sort_shown >= 0 && act_button(ACT_SELECT)[0] ? ": " : "", bag_sort_shown >= 0 ? order[bag_sort_shown] : "");
  float g = 5 * us;
  ink(font_tex, TH.quiet);
  card_text(ren, head, p.x + 7 * us, p.y + 7 * us, g, false);
  bag_count_text(head, sizeof head, "");
  ink(font_tex, bag_count() >= BAG_ROOM ? TH.head : TH.ink);
  card_text(ren, head, p.x + p.w - 7 * us, p.y + 7 * us, g, true);
  ink(font_tex, TH.ink);
  float gy = 6 * us, pitch = 9 * us;
  for (int i = 0; i < n; i++) {
    float x = p.x + (8 + (i / 5) * COL) * us, y = p.y + 15 * us + (i % 5) * pitch;
    if (i == sel)
      round_rect(ren, (SDL_FRect){x - 2.5f * us, y - 1.5f * us, (COL - 3) * us, pitch}, 2 * u, TH.lit);
    card_text(ren, panel_item_name(&gb, gb.mem[W_INVENTORY + i]), x, y, gy, false);
  }
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}

// --- the message window in the HD displays: a wide window across the bottom of the display, the
// game's own lines in it, and the speaker's name on a plate over its top-left edge (as Dragon Quest
// games since VIII have it). Only where the game names the speaker:
//  - the message itself: the game writes "King:", "Watabou:" at the start of a line (the colon is
//    glyph $a3); "*:" (glyph $9f, the asterisk) is someone it doesn't name. The printer's place in
//    the message (wTextReadPointer, or wTextResumePointer while it prints an inserted name) is read
//    back to the message's start (the $f0 that ends the one before): the last name line up to there.
//  - a service screen (wFieldModeFlags bit 4) whose message names nobody: the service's own keeper
//    (wServiceMenuType, docs/findings/scripts_events.md section 11 of the decomp).
// The name and the asterisk are taken out of the window's lines (their glyphs matched cell by cell),
// since the plate has the name.

enum { W_TEXT_BANK = 0xc824, W_TEXT_READ = 0xc82d, W_TEXT_RESUME = 0xc831,
       W_MODE_FLAGS = 0xc8eb, W_SERVICE_TYPE = 0xc8ef, GLYPH_COLON = 0xa3, GLYPH_STAR = 0x9f, SPEAKER_MAX = 12 };

static bool name_glyph(uint8_t c) { return c >= 0x24 && c <= 0x57; }   // A-Z a-z

// The speaker the message names at the printer's place: its glyphs into name, their count (0: none)
static int text_speaker(uint8_t *name) {
  int bank = gb.mem[W_TEXT_BANK];
  int p = (gb.mem[W_TEXT_FLAGS] & 0x10) ? gb.mem[W_TEXT_RESUME] | gb.mem[W_TEXT_RESUME + 1] << 8
                                        : gb.mem[W_TEXT_READ] | gb.mem[W_TEXT_READ + 1] << 8;
  // bank $41: names, labels and menu words, never a speech
  if (bank == 0x41 || bank == 0 || p < 0x4000 || p >= 0x8000 || (size_t)(bank + 1) * 0x4000 > rom_size) return 0;
  const uint8_t *b = rom + (size_t)bank * 0x4000 - 0x4000;   // b[address]
  int end = p;
  if (end > 0x4000 && b[end - 1] == 0xf0) end--;      // the printer done: the message it printed
  int start = end;
  while (start > 0x4000 && end - start < 2048 && b[start - 1] != 0xf0) start--;
  bool anchored = start > 0x4000 && b[start - 1] == 0xf0;
  int n = 0;
  for (int k = start; k < end && k < 0x7ff0; k++) {
    // a line's start: the message's, or after a control code (not an inserted name's)
    bool line = k == start ? anchored : b[k - 1] >= 0xe0 && b[k - 1] != 0xf6 && b[k - 1] != 0xf9;
    if (!line) continue;
    int m = 0;
    bool lower = false;
    while (m < SPEAKER_MAX && name_glyph(b[k + m])) lower |= b[k + m] >= 0x3e, m++;
    int j = k + m;
    if (m == 0 && b[j] == GLYPH_STAR) j++;
    if (b[j] != GLYPH_COLON) continue;
    // the line being printed counts as soon as it starts (the name looked ahead to its colon)
    if (m >= 2 && lower && b[k] < 0x3e) memcpy(name, b + k, (size_t)m), n = m;
    else n = 0;   // "*:", or a colon after no name: someone unnamed
  }
  return n;
}

// The speaker's name as glyphs: the message's, else a service's keeper
static int speaker(uint8_t *name) {
  int n = text_speaker(name);
  if (n) return n;
  if (gb.mem[W_MODE_FLAGS] & 0x10) {
    // the keepers by the game's own words for them (the base messages of section 11)
    static const char *const keeper[16] = {[0] = "Shopkeeper", [2] = "Vault Keeper", [3] = "Pulio", [4] = "Receptionist",
                                           [7] = "Egg Appraiser", [8] = "Librarian", [9] = "Monster Namer",
                                           [10] = "Medal Man", [12] = "Shopkeeper"};
    const char *t = keeper[gb.mem[W_SERVICE_TYPE] & 15];
    for (n = 0; t && t[n] && n < SPEAKER_MAX + 4; n++) {
      int c = font_code(t[n]);
      name[n] = c < 0 ? 0xe0 : (uint8_t)c;      // $e0: a blank glyph
    }
    return n;
  }
  return 0;
}

// each glyph's ink (every pixel not the paper's colour 1) as 64 bits, a row a byte
static uint64_t glyph_ink[256];
static bool glyph_ink_ok;
static bool ensure_glyph_ink(void) {
  if (glyph_ink_ok) return true;
  if (!rom || !rom_is_usa) return false;
  static uint8_t px[UI_TILES_W * UI_TILES_H];
  if (!ui_tiles(rom, rom_size, px)) return false;
  for (int g = 0; g < 256; g++) {
    uint64_t m = 0;
    for (int y = 0; y < 8; y++)
      for (int x = 0; x < 8; x++)
        if (px[((g / 16) * 8 + y) * UI_TILES_W + (g % 16) * 8 + x] != 1) m |= 1ull << (y * 8 + x);
    glyph_ink[g] = m;
  }
  return glyph_ink_ok = true;
}

// what the window shows in cell (cx, cy): its opaque pixels as 64 bits
static uint64_t cell_ink(const uint8_t *rgba, int cx, int cy) {
  uint64_t m = 0;
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++)
      if (rgba[((cy * 8 + y) * FB_W + cx * 8 + x) * 4 + 3]) m |= 1ull << (y * 8 + x);
  return m;
}

// The cells at the start of row cy (cells c0 to c1) that are the speaker's "Name:" or "*:": all of
// them, or those printed so far when nothing follows yet; 0 when the row starts otherwise
static int name_cells(const uint8_t *rgba, int c0, int c1, int cy, const uint8_t *name, int n) {
  uint8_t pat[2][SPEAKER_MAX + 2];
  int len[2] = {n + 1, 2};
  memcpy(pat[0], name, (size_t)n), pat[0][n] = GLYPH_COLON;
  pat[1][0] = GLYPH_STAR, pat[1][1] = GLYPH_COLON;
  for (int k = n ? 0 : 1; k < 2; k++) {
    int m = 0;
    while (m < len[k] && c0 + m <= c1 && cell_ink(rgba, c0 + m, cy) == glyph_ink[pat[k][m]] && glyph_ink[pat[k][m]]) m++;
    if (m == len[k]) return m;
    if (m == 0) continue;
    bool rest_blank = true;
    for (int c = c0 + m; c <= c1 && rest_blank; c++) rest_blank = cell_ink(rgba, c, cy) == 0;
    if (rest_blank) return m;
  }
  return 0;
}

static bool row_blank(const uint8_t *rgba, int c0, int c1, int cy) {
  for (int c = c0; c <= c1; c++)
    if (cell_ink(rgba, c, cy)) return false;
  return true;
}

// --- the message's lines rewrapped to the wide window. The game breaks its lines for a window 16
// letters wide; here the lines of one paragraph are joined and wrapped again at the wide window's
// width. A paragraph starts at the message's start, at a speaker's line ("Name:", "*:", ":") and
// after a clear ($f2) or a return home ($f3); a wait for a button ($f7, $fb) after a sentence's end
// starts a new line (most waits inside a sentence are only where the game's two lines were full).
// The whole paragraph is laid out from the message (the letters to come too), and only those the
// printer has drawn are shown: a word never moves once it is there. The last three lines show.
// Not for text laid out by cursor moves ($e8) or menu lines ($f1): those keep the game's own rows.

enum { FLOW_MAX = 768, FLOW_LINES = 3, FLOW_PITCH = 12, GLYPH_SPACE = 0x62 };
enum { FLOW_GLYPH, FLOW_SPACE, FLOW_BREAK };
typedef struct {
  int n;
  uint8_t kind[FLOW_MAX], code[FLOW_MAX], printed[FLOW_MAX];
} Flow;

static void flow_put(Flow *f, int kind, uint8_t code, bool printed) {
  if (f->n >= FLOW_MAX) return;
  f->kind[f->n] = (uint8_t)kind, f->code[f->n] = code, f->printed[f->n] = printed;
  f->n++;
}

// an inserted text (the player's name, a buffer a command filled): its letters from work RAM
static void flow_insert(Flow *f, uint16_t at, int cap, int shown) {
  for (int i = 0, k = 0; i < cap; i++) {
    uint8_t c = gb.mem[at + i];
    if (c == 0xf0) break;
    if (c >= 0xe0 || c == 0x8d || c == 0x8e) continue;
    flow_put(f, c == GLYPH_SPACE ? FLOW_SPACE : FLOW_GLYPH, c, k < shown);
    k++;
  }
}

// A wait for a button: a new line after the end of a sentence (. ! ? ... " ) or a closing bracket);
// in the middle of one (the game's window of two lines was full) the text goes on after it
static void flow_wait(Flow *f, bool drawn) {
  int i = f->n - 1;
  while (i >= 0 && f->kind[i] == FLOW_SPACE) i--;
  if (i < 0 || f->kind[i] != FLOW_GLYPH) return;
  switch (f->code[i]) {
  case 0x5f: case 0x61: case 0x63: case 0x64: case 0x65: case 0xa1: case 0xa4: flow_put(f, FLOW_BREAK, 0, drawn); break;
  default: break;
  }
}

// Whether a speaker's line ("Name:", "*:" or ":") starts at b[k]; *skip the cells of its prefix
// to leave out ("Name:" and "*:"; a bare colon, a sign's text, stays)
static bool speaker_line(const uint8_t *b, int k, int *skip) {
  int m = 0;
  while (m < SPEAKER_MAX && name_glyph(b[k + m])) m++;
  int j = k + m;
  if (m == 0 && b[j] == GLYPH_STAR) j++;
  if (b[j] != GLYPH_COLON) return false;
  *skip = j > k ? j + 1 - k : 0;
  return true;
}

// Where the message the printer is in starts (-1: not known): the address the game looked up
// (wTextMessageGroup, wTextMessageIndex in the bank's group list, text.md section 1) when the
// printer's place is inside it, else the byte after the $f0 before the place
static int message_start(int bank, const uint8_t *b, int end) {
  static const struct { uint8_t bank; uint16_t list; } lists[] = {
    {0x4c, 0x4009}, {0x4f, 0x5010}, {0x3f, 0x4485}, {0x18, 0x561d}, {0x56, 0x664b}, {0x59, 0x52f9}};
  int list = 0x4007;
  for (size_t i = 0; i < sizeof lists / sizeof *lists; i++)
    if (lists[i].bank == bank) list = lists[i].list;
  if (bank != 0x55) {
    int g = list + 2 * gb.mem[0xc822];
    int ml = g < 0x7ffe ? b[g] | b[g + 1] << 8 : 0;
    int m = ml >= 0x4000 && ml < 0x7ffe - 2 * gb.mem[0xc823] ? ml + 2 * gb.mem[0xc823] : 0;
    int at = m ? b[m] | b[m + 1] << 8 : 0;
    if (at >= 0x4000 && at <= end) {
      int k = at;
      while (k < end && b[k] != 0xf0) k += b[k] == 0xfb ? 2 : 1;
      if (k >= end) return at;
    }
  }
  int start = end;
  while (start > 0x4000 && end - start < 2048 && b[start - 1] != 0xf0) start--;
  return start > 0x4000 && b[start - 1] == 0xf0 ? start : -1;
}

// The paragraph the printer is in, from the message in the ROM: false when it can't be read so
static bool flow_text(Flow *f) {
  f->n = 0;
  int bank = gb.mem[W_TEXT_BANK];
  bool inserting = (gb.mem[W_TEXT_FLAGS] & 0x10) != 0;
  int read = gb.mem[W_TEXT_READ] | gb.mem[W_TEXT_READ + 1] << 8, resume = gb.mem[W_TEXT_RESUME] | gb.mem[W_TEXT_RESUME + 1] << 8;
  int p = inserting ? resume : read;
  if (bank == 0x41 || bank == 0 || p <= 0x4000 || p >= 0x7f00 || (size_t)(bank + 1) * 0x4000 > rom_size) return false;
  const uint8_t *b = rom + (size_t)bank * 0x4000 - 0x4000;
  // the printer's place: bytes before pos are drawn; inside an insert, the insert's code is at pos
  // and its first ins letters are drawn
  int pos = p, ins = 0;
  if (inserting) {
    if (b[p - 1] == 0xf6) pos = p - 1, ins = read - 0xc0c8;
    else if (p - 2 > 0x4000 && b[p - 2] == 0xf9) pos = p - 2, ins = read - (0xc180 + b[p - 1]);
    else return false;
    if (ins < 0 || ins > 32) return false;
  }
  int end = pos;
  if (!inserting && end > 0x4000 && b[end - 1] == 0xf0) end--;
  int start = message_start(bank, b, end);
  if (start < 0) return false;
  // the paragraph's start: the last one begun before the printer's place
  int para = start, skip0 = 0, skip;
  for (int k = start; k < end; k++) {
    if (k > start && (b[k - 1] == 0xf2 || b[k - 1] == 0xf3)) para = k, skip0 = 0;
    bool line = k == start || (b[k - 1] >= 0xe0 && b[k - 1] != 0xf6 && b[k - 1] != 0xf9);
    if (line && speaker_line(b, k, &skip)) para = k, skip0 = skip;
    // a control code's argument is not a letter
    if (b[k] == 0xe8) k += 2;
    else if (b[k] == 0xe9 || b[k] == 0xf8 || b[k] == 0xf9 || b[k] == 0xfb || b[k] == 0xfc) k++;
  }
  // the paragraph, letters to come and all, up to the next one
  for (int k = para + skip0; k < 0x7ff0; k++) {
    uint8_t c = b[k];
    bool drawn = k < pos;
    if (k > para && (b[k - 1] >= 0xe0 && b[k - 1] != 0xf6 && b[k - 1] != 0xf9) && speaker_line(b, k, &skip)) break;
    if (c < 0xe0) {
      if (c == 0x8d || c == 0x8e) continue;
      flow_put(f, c == GLYPH_SPACE ? FLOW_SPACE : FLOW_GLYPH, c, drawn);
      continue;
    }
    switch (c) {
    case 0xf0: case 0xf2: case 0xf3: return true;
    case 0xe8: case 0xf1: return false;               // rows of a list or a menu: the game's own
    case 0xef: flow_put(f, FLOW_SPACE, GLYPH_SPACE, drawn); break;   // the game's line break: a space
    case 0xf7: flow_wait(f, drawn); break;
    case 0xfb: flow_wait(f, drawn); k++; break;
    case 0xe9: case 0xf8: case 0xfc: k++; break;
    case 0xf6: flow_insert(f, 0xca42, 8, k < pos ? 99 : k == pos && inserting ? ins : 0); break;
    case 0xf9: flow_insert(f, (uint16_t)(0xc180 + b[k + 1]), 24, k < pos ? 99 : k == pos && inserting ? ins : 0); k++; break;
    default: break;                                    // sounds, speed, the arrow, a question
    }
  }
  return true;
}

// The paragraph laid out cols letters wide: each token's line and column (-1: not placed)
static int flow_layout(const Flow *f, int cols, int16_t *line, int16_t *col) {
  int l = 0, c = 0;
  for (int i = 0; i < f->n; i++) {
    line[i] = col[i] = -1;
    if (f->kind[i] == FLOW_BREAK) {
      if (c > 0) l++, c = 0;
      continue;
    }
    if (f->kind[i] == FLOW_SPACE) {
      if (c > 0 && c < cols && !(i > 0 && f->kind[i - 1] == FLOW_SPACE)) c++;
      continue;
    }
    // the first letter of a word: the word on this line if it fits, else on the next
    if (i == 0 || f->kind[i - 1] != FLOW_GLYPH) {
      int len = 0;
      while (i + len < f->n && f->kind[i + len] == FLOW_GLYPH) len++;
      if (c > 0 && c + len > cols) l++, c = 0;
    }
    if (c >= cols) l++, c = 0;
    line[i] = (int16_t)l, col[i] = (int16_t)c++;
  }
  return l + 1;
}

// The message window's text as the game shows it: its last drawn cell's picture (0: none)
// (a cell a sprite covers matches no glyph and doesn't count)
static uint64_t window_last_ink(const uint8_t *rgba, int c0, int c1, int r0, int r1) {
  uint64_t last = 0;
  for (int r = r0; r <= r1; r++)
    for (int c = c0; c <= c1; c++) {
      uint64_t m = cell_ink(rgba, c, r);
      if (!m) continue;
      for (int g = 0; g < 256; g++)
        if (glyph_ink[g] == m) { last = m; break; }
    }
  return last;
}

// Draw the paragraph rewrapped into the box's text room (x, y, cols wide); false when the game's
// window doesn't show what the message says it has drawn (then its own rows are drawn)
static bool flow_draw(SDL_Renderer *ren, const uint8_t *rgba, int c0, int c1, int r0, int r1, float x, float y, int cols, float us) {
  static Flow f, g;     // f: the paragraph drawn; g: the one read this frame
  static int16_t line[FLOW_MAX], col[FLOW_MAX];
  // the last paragraph drawn, kept while the window shows the same picture: when the message is
  // done and the printer goes on to a list or a menu (a shop's), its words stay where they were
  static uint64_t kept_hash;
  static int kept_cols, kept_last = -1;
  if (cols < 8 || !ensure_font(ren)) return false;
  uint64_t hash = 1469598103934665603ull;
  for (int r = r0; r <= r1; r++)
    for (int c = c0; c <= c1; c++) hash = (hash ^ cell_ink(rgba, c, r)) * 1099511628211ull;
  int last = -1, prev = -1;
  if (flow_text(&g)) {
    // the last letter drawn, against the window's last drawn cell (one letter either way: the
    // printer's place moves on in the frame it draws)
    for (int i = 0; i < g.n; i++)
      if (g.kind[i] == FLOW_GLYPH && g.printed[i] && glyph_ink[g.code[i]]) prev = last, last = i;
    if (last < 0) {    // a new paragraph (a new speaker) not begun yet: the box empty
      kept_last = -1;
      return true;
    }
    uint64_t shown = window_last_ink(rgba, c0, c1, r0, r1);
    if (shown != glyph_ink[g.code[last]] && (prev < 0 || shown != glyph_ink[g.code[prev]])) {
      // the next letter may already be on the screen
      int next = last + 1;
      while (next < g.n && g.kind[next] != FLOW_GLYPH) next++;
      if (!(next < g.n && shown == glyph_ink[g.code[next]])) last = -1;
    }
    if (last >= 0) f = g, flow_layout(&f, cols, line, col), kept_hash = hash, kept_cols = cols, kept_last = last;
  }
  if (last < 0) {
    if (kept_last < 0 || hash != kept_hash || cols != kept_cols) {
      kept_last = -1;
      return false;
    }
    last = kept_last;
  }
  int bottom = line[last], first = bottom - (FLOW_LINES - 1) > 0 ? bottom - (FLOW_LINES - 1) : 0;
  ink(font_tex, TH.ink);
  for (int i = 0; i < f.n; i++) {
    if (f.kind[i] != FLOW_GLYPH || !f.printed[i] || line[i] < first || line[i] > bottom) continue;
    glyph(ren, f.code[i], x + col[i] * 8 * us, y + (line[i] - first) * FLOW_PITCH * us, 8 * us);
  }
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
  return true;
}

// The message window: panel k of v, when it is one (the game's whole-width window of four lines'
// room at the bottom or the top of its screen)
static bool is_message_panel(const UiPanel *q) {
  int hgt = q->y1 - q->y0;
  return !q->rule && q->x0 <= 10 && q->x1 >= FB_W - 10 && hgt >= 30 && hgt <= 60 && (q->y1 >= FB_H - 24 || q->y0 <= 10);
}

// a window the game draws against the message window for an answer (YES / NO at row 8, column 14)
static bool is_answer_panel(const UiPanel *q, const UiPanel *msg) {
  if (q->rule || q->x0 < FB_W / 2 || q->y1 - q->y0 > 48) return false;
  return msg->y0 > FB_H / 2 ? q->y1 <= msg->y0 + 4 && q->y1 >= msg->y0 - 16 : q->y0 >= msg->y1 - 4 && q->y0 <= msg->y1 + 32;
}

static SDL_Texture *msg_tex;   // the game's window layer as it is (the menu layer's copy has the message taken out)

// the speaker's plate: its letters' size and its height, and how much of it stands over the window
#define PLATE_OVER 0.68f
static float plate_glyph(float us) { return 8 * fmaxf(1, roundf(us * 0.85f)); }
static float plate_height(float us) { return plate_glyph(us) + 13 * us; }

// Where the message window goes: wide across the bottom of the display; *us the display pixels a
// game pixel there (a whole number, a little under the field's)
// Diorama: at the top instead while the player would be under it and the game has its own window at the top
// (it puts it there when the player is low on its screen: at a map's bottom edge, where the camera stops, the
// box hid whoever was speaking: the minister at the castle's door, the old man at the tree's foot). Settled as the
// window opens and kept until it has gone, so it never jumps in the middle of a talk. 12-23, round 23
// How many pieces of the people round the player (who a scene or a service is about: within reach) a box on the
// display covers, or comes within m pixels of covering.
static int people_under(const DioramaScene *v, const SDL_FRect *r, int w, int h, float reach, float m) {
  int n = 0;
  for (int i = 0; i < v->sprites; i++) {
    const DioramaSprite *s = &v->sprite[i];
    float x = s->x + s->w / 2, px, py;
    if (s->flat || fabsf(x - v->player_x) > reach || fabsf(s->z - v->player_z) > reach) continue;
    if (!diorama_gl_project(x, s->rise + s->lift + s->h / 2, s->z, &px, &py)) continue;
    n += px * w > r->x - m && px * w < r->x + r->w + m && py * h > r->y - m && py * h < r->y + r->h + m;
  }
  return n;
}

// (also where the game's window at the bottom of its square screen leaves someone in sight whom the wide box
// would cover, and the top is clear: 08's old man before the throne)
// Never with another window open or a service's menus about to open (bit 4 of wFieldModeFlags): the other windows
// stand at the top, and the box hid a shop's BUY and SELL and the gold. Then it is at the bottom, and stays there
// till it has gone (message_company: menu_layer sets it each picture, before it asks where the box goes).
static bool message_company;

// the script that opens the window goes on to a service (command $ff04 among the words it has left, watch_word's
// addresses): a shop's box opens empty a second before the service starts, and would jump down from the top then
static bool service_ahead(void) {
  if (!rom_is_usa || !(ram1(0xd8d7) & 1) || ram1(0xd8d3) > 0x70 || rom_size < 0x40000) return false;
  unsigned word, at = watch_word(&gb, rom, &word), bank = ram1(0xd8d3) < 6 ? 0xc : ram1(0xd8d3) < 0x20 ? 0xd : ram1(0xd8d3) < 0x40 ? 0xe : 0xf;
  for (int k = 1; k <= 64; k++) {
    unsigned a = bank * 0x4000 + ((at + 2 * k) & 0x3fff);
    word = rom[a] | rom[(a & ~0x3fffu) | ((a + 1) & 0x3fff)] << 8;
    if (word == 0xff04) return true;
    if (word == 0xffff) return false;
  }
  return false;
}
static bool touch_high;     // touch controls: between the thumbs its letters would be too small to read (message_box_rect)
static bool message_on_top(const UiPanel *msg, int w, int h, SDL_FRect low, float high_y) {
  float box_top = low.y;
  static bool top;
  static uint64_t seen;
  const DioramaScene *v = diorama_scene;
  if (message_company) {
    top = false, seen = gb.frame_count;
    return false;
  }
  if (gb.frame_count - seen > 8 && touch_ui) top = touch_high;
  else if (gb.frame_count - seen > 8) {
    float px, py;
    top = msg->y0 <= 10 && v && !v->flat && v->battle <= 0 &&
          diorama_gl_project(v->player_x, (float)diorama_lift_at(v, v->player_x, v->player_z), v->player_z + (float)diorama_lift_at(v, v->player_x, v->player_z), &px, &py) &&
          py * h > box_top - h * 0.03f;
    SDL_FRect high = {low.x, high_y, low.w, low.h};
    if (service_ahead()) top = false, v = NULL;
    // (the top only where it covers fewer people: the coliseum's other party lost their heads to it; and not in
    // the sky palace, whose view goes down for a message, nor over an arena's crowd)
    if (!top && msg->y0 > 10 && v && !v->flat && v->battle <= 0 && !(v->sky_rows && v->bare) && !v->crowded)
      top = people_under(v, &low, w, h, 40, 0) >= 2 && people_under(v, &high, w, h, 112, h * 0.05f) < people_under(v, &low, w, h, 112, 0);
  }
  seen = gb.frame_count;
  if (touch_ui && top && v)                   // (a list or the bag is up there: under it, small)
    for (int k = 0; k < v->ui_panels; k++) if (!is_message_panel(&v->ui_panel[k]) && !is_answer_panel(&v->ui_panel[k], msg)) return false;
  return top;
}

static SDL_FRect message_box_rect(const UiPanel *msg, int w, int h, float *us_out) {
  int cx0 = (msg->x0 - 2) / 8, cx1 = (msg->x1 - 5) / 8, cy0 = (msg->y0 - 2) / 8, cy1 = (msg->y1 - 5) / 8;
  float s = h / (float)FB_H, us = s >= 2 ? roundf(s * 0.8f) : s;
  float m = h * 0.035f;
  // room for three rewrapped lines (flow_draw), or the game's own rows
  float us0 = us, cols = (cx1 - cx0 - 1) * 8 + 28;
  if (touch_ui) while (us > 2 && cols * us > tl.r - tl.l) us--;
  bool bag = touch_ui && settings.item_list && settings.menus != MENUS_GAME && rom_is_usa && item_list_up(&gb), big = bag;
  touch_high = us < us0 && 8 * us < 2.6f * tl.mm;
  if (touch_ui && !bag) {                      // (a shop's or the vault's list is up there: the message stays at the bottom)
    SDL_FRect low = {tl.l, h * 0.7f, tl.r - tl.l, h * 0.25f};
    big = 8 * us < 2 * tl.mm && !message_on_top(msg, w, h, low, m);
  }
  if (big) while (8 * us < 2 * tl.mm && cols * (us + 1) <= tl.safe.w - 2 * m) us++;     // (2 mm at least: over the buttons, which are faint then)
  float tw = (cx1 - cx0 - 1) * 8 * us, th = fmaxf((cy1 - cy0 - 1) * 8, 8 + (FLOW_LINES - 1) * FLOW_PITCH) * us;
  float padx = 14 * us, top = 10 * us, bottom = 8 * us;
  float bw = fminf(w - 2 * m, fmaxf(tw + 2 * padx, w * 0.72f)), bh = th + top + bottom;
  *us_out = us;
  float y = h - m - bh;
  if (touch_ui) {
    bw = fminf(bw, fmaxf(tl.r - tl.l, tw + 2 * padx)), y = tl.safe.y + tl.safe.h - fmaxf(m, 2 * tl.mm) - bh;
    SDL_FRect low = {roundf((tl.l + tl.r - bw) / 2), roundf(y), roundf(bw), roundf(bh)};
    if (big) return talk_small = low;
    if (!message_on_top(msg, w, h, low, m)) return low;
    // along the top, up to the fast forward button
    for (us = us0; us > 2 && cols * us > tl.talk_r - tl.talk_l; ) us--;
    *us_out = us;
    bw = fminf(tl.talk_r - tl.talk_l, w * 0.72f);
    bh = (fmaxf((cy1 - cy0 - 1) * 8, 8 + (FLOW_LINES - 1) * FLOW_PITCH) + 18) * us;
    y = tl.safe.y + m + plate_height(us) * PLATE_OVER;
    return (SDL_FRect){roundf(fminf(fmaxf((w - bw) / 2, tl.talk_l), tl.talk_r - bw)), roundf(y), roundf(bw), roundf(bh)};
  }
  // (as far down as its plate stands over it)
  float high = m + plate_height(us) * PLATE_OVER;
  if (message_on_top(msg, w, h, (SDL_FRect){(w - bw) / 2, y, bw, bh}, high)) y = high;
  return (SDL_FRect){roundf((w - bw) / 2), roundf(y), roundf(bw), roundf(bh)};
}

// The message window (panel msg, and answer panels ans) drawn wide at the bottom of the display
// (right: how far right the windows above it reach, which an answer window keeps clear of)
static void message_box(SDL_Renderer *ren, const DioramaScene *v, const UiPanel *msg, const UiPanel *ans, int nans, float right, int w, int h) {
  if (!msg_tex) {
    msg_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, FB_W, FB_H);
    if (!msg_tex) return;
    SDL_SetTextureBlendMode(msg_tex, SDL_BLENDMODE_BLEND);
  }
  tex_put(msg_tex, NULL, v->ui_rgba, FB_W * 4);
  SDL_SetTextureScaleMode(msg_tex, SDL_SCALEMODE_NEAREST);
  // the window's cells: its border cells round the lines' room
  int cx0 = (msg->x0 - 2) / 8, cx1 = (msg->x1 - 5) / 8, cy0 = (msg->y0 - 2) / 8, cy1 = (msg->y1 - 5) / 8;
  int c0 = cx0 + 1, c1 = cx1 - 1, r0 = cy0 + 1, r1 = cy1 - 1;
  if (c1 < c0 || r1 < r0) return;
  float us, s = h / (float)FB_H;
  SDL_FRect box = message_box_rect(msg, w, h, &us);
  float padx = 14 * us, top = 10 * us;
  float ux = s >= 2 ? roundf(us / 3) : us / 3;
  win_note('M', box);
  dq_window(ren, box, us, settings.night_menus ? 5 * ux : 3 * us);
  // the speaker, on a plate over the window's top-left edge
  uint8_t name[SPEAKER_MAX + 4];
  int n = rom_is_usa ? speaker(name) : 0;
  bool ink_ok = ensure_glyph_ink();
  if (n && ensure_font(ren)) {
    float g = plate_glyph(us), ph = plate_height(us), pw = n * g + 14 * us;
    SDL_FRect plate = {box.x + 10 * us, roundf(box.y - ph * PLATE_OVER), roundf(pw), roundf(ph)};
    win_note('P', plate);
    dq_window(ren, plate, us, settings.night_menus ? 4 * ux : 3 * us);
    ink(font_tex, TH.head);
    for (int i = 0; i < n; i++) glyph(ren, name[i], plate.x + 7 * us + i * g, plate.y + (ph - g) / 2, g);
    SDL_SetTextureColorMod(font_tex, 255, 255, 255);
  }
  // the lines rewrapped to the window (flow_draw); else the game's own rows, a row that starts with
  // the speaker's name (or "*:") without it, a row left empty that way taken out with the blank
  // row under it
  float x = box.x + padx, y = box.y + top;
  int shift = 0, cols = (int)((box.w - 2 * padx) / (8 * us));
  bool flowed = ink_ok && rom_is_usa && flow_draw(ren, v->ui_rgba, c0, c1, r0, r1, x, y, cols, us);
  for (int r = r0; r <= r1 && !flowed; r++) {
    int skip = ink_ok ? name_cells(v->ui_rgba, c0, c1, r, name, n) : 0;
    if (skip && row_blank(v->ui_rgba, c0 + skip, c1, r)) {
      if (r + 1 <= r1 && row_blank(v->ui_rgba, c0, c1, r + 1)) r++, shift += 2;
      else shift += 1;
      continue;
    }
    SDL_FRect src = {(c0 + skip) * 8.0f, r * 8.0f, (c1 - c0 - skip + 1) * 8.0f, 8};
    SDL_FRect dst = {x, y + (r - r0 - shift) * 8 * us, src.w * us, 8 * us};
    SDL_RenderTexture(ren, msg_tex, &src, &dst);
  }
  // the bottom border's row: the "more" arrow (a sprite) in the middle of the window's bottom edge
  {
    SDL_FRect src = {cx0 * 8.0f, cy1 * 8.0f, (cx1 - cx0 + 1) * 8.0f, 8};
    SDL_FRect dst = {roundf(box.x + box.w / 2 - src.w * us / 2), box.y + box.h - 8 * us, src.w * us, 8 * us};
    SDL_RenderTexture(ren, msg_tex, &src, &dst);
  }
  // an answer window (YES / NO) over the message window's right end
  for (int k = 0; k < nans; k++) {
    const UiPanel *q = &ans[k];
    int ax0 = (q->x0 - 2) / 8, ax1 = (q->x1 - 5) / 8, ay0 = (q->y0 - 2) / 8, ay1 = (q->y1 - 5) / 8;
    SDL_FRect src = {ax0 * 8.0f, ay0 * 8.0f, (ax1 - ax0 + 1) * 8.0f, (ay1 - ay0 + 1) * 8.0f};
    SDL_FRect dst = {box.x + box.w - 6 * us - src.w * us, box.y - 4 * us - src.h * us, src.w * us, src.h * us};
    if (box.y < h * 0.3f) dst.y = box.y + box.h + 4 * us;    // (the box at the top: under it)
    SDL_FRect f = window_frame(q);
    float clear = right + 2 * us - (f.x - src.x) * us, most = w - 2 * us - (f.x - src.x + f.w) * us;
    if (dst.x < clear) dst.x = roundf(fmaxf(dst.x, fminf(clear, most)));
    if (touch_ui && box.y < h * 0.3f) {       // (clear of the thumbs' buttons)
      float l, r;
      touch_free(dst.y, dst.y + dst.h, tl.safe.x, tl.safe.x + tl.safe.w, 1 << T_PAD | 1 << T_A | 1 << T_B, &l, &r);
      if (r - l >= dst.w) dst.x = roundf(fmaxf(l, fminf(dst.x, r - dst.w)));
    }
    SDL_FRect pr = {dst.x + (f.x - src.x) * us, dst.y + (f.y - src.y) * us, f.w * us, f.h * us};
    win_note('A', pr);
    dq_window(ren, pr, us, settings.night_menus ? 5 * ux : 3 * us);
    SDL_RenderTexture(ren, msg_tex, &src, &dst);
  }
}

// The game's windows in the HD displays: the panels, then their letters and pictures; the field
// menu's party panel left out (settings.menu_party), the whole bag instead of the item list's page
// (settings.item_list), the message window wide at the bottom (message_box), and where to find the
// SETTINGS page
// A dungeon floor's party strip: the game's two rows of loose text across the screen's bottom (each
// monster's icon, HP and MP). style_ui makes loose text a panel hugging its letters (y0 = row * 8 - 1),
// whose frame would cover them: it is drawn as its own window, padded, at the bottom middle.
static bool is_party_strip(const UiPanel *q) {
  return !q->rule && (q->y0 + 1) % 8 == 0 && q->y0 >= 104 && q->y1 >= FB_H - 8 && q->x1 - q->x0 >= 120;
}

// The strip with all of it at once (Status: Classic bar). The game shows either each monster's HP and
// MP or its level and status icons, and Start flips between them (DrawPartyMonsterStatus 00:2468,
// FieldUpdateInputAndModes); with Start opening the menu here the level stayed. So each monster's box
// is three rows of the game's own tiles: its icon and LV, then H, then M (as the game prints them,
// numbers right-aligned on blanks), and the status icons (status bits 0, 2, 7: tiles $d7-$d9) in a
// column beside them. Drawn from VRAM and background palette 7, as the game draws its bar.
enum { STRIP_BOX = 8, STRIP_COLS = 3 * STRIP_BOX - 1, STRIP_ROWS = 3, STRIP_W = STRIP_COLS * 8, STRIP_H = STRIP_ROWS * 8 };
static uint32_t strip_px[STRIP_H * STRIP_W];

static void strip_digits(uint8_t *at, int n, int value) {
  for (int k = n - 1; k >= 0; k--, value /= 10) at[k] = k < n - 1 && value == 0 ? 0xe0 : (uint8_t)(0xf0 + value % 10);
}

static bool full_strip(void) {
  int count = ram1(W_PARTY_COUNT);
  if (count == 0 || !(gb.mem[0xff40] & 0x80)) return false;
  uint8_t t[STRIP_ROWS][STRIP_COLS];
  memset(t, 0xe0, sizeof t);
  for (int i = 0; i < 3 && i < count; i++) {
    int r = ram1((uint16_t)(W_PARTY_ORDER + i));
    if (r == 0xff || (r & 0x7f) >= 20) continue;
    uint16_t b = (uint16_t)(W_RECORDS + (r & 0x7f) * RECORD_SIZE);
    int c = i * STRIP_BOX, st = ram1((uint16_t)(b + M_STATUS));
    t[0][c] = (uint8_t)(0xda + i), t[0][c + 1] = 0xde, t[0][c + 2] = 0xdf, t[0][c + 3] = 0xe4;
    strip_digits(&t[0][c + 4], 2, ram1((uint16_t)(b + M_LEVEL)));
    t[1][c + 1] = 0xe1, t[1][c + 2] = 0xe3;
    strip_digits(&t[1][c + 3], 3, ram16((uint16_t)(b + M_HP)));
    t[2][c + 1] = 0xe2, t[2][c + 2] = 0xe3;
    strip_digits(&t[2][c + 3], 3, ram16((uint16_t)(b + M_MP)));
    t[0][c + 6] = (st & 0x01) ? 0xd7 : 0xe0;
    t[1][c + 6] = (st & 0x04) ? 0xd8 : 0xe0;
    t[2][c + 6] = (st & 0x80) ? 0xd9 : 0xe0;
  }
  const uint8_t *vram = gb_vram_bank(&gb, 0);
  // the paper: the blank tile's colour (the bar's icons use colour 0 too: the second one is red)
  int paper = ((vram[0xe0 * 16 + 1] >> 7) & 1) << 1 | ((vram[0xe0 * 16] >> 7) & 1);
  for (int row = 0; row < STRIP_ROWS; row++)
    for (int col = 0; col < STRIP_COLS; col++) {
      uint8_t code = t[row][col];
      bool icon = code >= 0xd7 && code <= 0xdd;
      const uint8_t *d = vram + code * 16;     // tiles $80 up: the same place in both addressings
      for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
          int ci = ((d[y * 2 + 1] >> (7 - x)) & 1) << 1 | ((d[y * 2] >> (7 - x)) & 1);
          uint32_t *o = &strip_px[(row * 8 + y) * STRIP_W + col * 8 + x];
          *o = 0;
          if (ci == paper) continue;            // the paper: the window's own
          uint16_t c = (uint16_t)(gb.bg_pal[(7 * 4 + ci) * 2] | gb.bg_pal[(7 * 4 + ci) * 2 + 1] << 8);
          uint8_t rgb[3];
          gbc_colour(c, rgb);
          if (settings.night_menus && !icon) {
            // letters light on the dark panel, as diorama_scene.c's style_ui makes them
            int lum = (rgb[0] * 3 + rgb[1] * 6 + rgb[2]) / 10, l = 255 - lum * 2 / 3;
            rgb[0] = rgb[1] = (uint8_t)(l - 8), rgb[2] = (uint8_t)l;
          }
          *o = rgb[0] | (uint32_t)rgb[1] << 8 | (uint32_t)rgb[2] << 16 | 0xffu << 24;
        }
    }
  return true;
}

static SDL_FRect touch_slot(int h);
static SDL_FRect strip_shown;   // where it is in this picture (the minimap stands clear of it)

// the strip's window: cols x rows tiles, padded, at the bottom middle (over `above`, the message
// window's top, when there is one); *us the display pixels a game pixel there
static SDL_FRect party_strip_rect(int cols, int rows, int w, int h, float *us_out, float above) {
  float s = h / (float)FB_H, us = s >= 2 ? roundf(s * 0.65f) : s, m = h * 0.035f;
  float bw = cols * 8 * us + 2 * 8 * us, bh = rows * 8 * us + 13 * us;
  float bottom = above > 0 ? above - 3 * us : h - m;
  if (touch_ui) {                             // along the top: a thumb is over its place at the bottom
    SDL_FRect slot = touch_slot(h);
    while (us > 2 && (cols * 8 + 16) * us > slot.w) us--;
    *us_out = us, bw = (cols * 8 + 16) * us;
    return (SDL_FRect){roundf(slot.x + (slot.w - bw) / 2), roundf(slot.y), roundf(bw), roundf((rows * 8 + 13) * us)};
  }
  *us_out = us;
  return (SDL_FRect){roundf((w - bw) / 2), roundf(bottom - bh), roundf(bw), roundf(bh)};
}

// a copy of the window layer as a texture of its own, for a part drawn somewhere else
static SDL_Texture *layer_copy(SDL_Renderer *ren, SDL_Texture **tex, const uint32_t *pixels, int pw, int ph) {
  if (!*tex) {
    *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, pw, ph);
    if (!*tex) return NULL;
    SDL_SetTextureBlendMode(*tex, SDL_BLENDMODE_BLEND);
  }
  tex_put(*tex, NULL, pixels, pw * 4);
  SDL_SetTextureScaleMode(*tex, SDL_SCALEMODE_NEAREST);
  return *tex;
}

// The field menu's party panel (menu_party shown, the menu's commands up): the game clears the screen
// under its windows and draws each monster's portrait (rows 7-12), and its name, LV, H and M (rows
// 14-17, with its animated icon, a sprite reaching up into row 13). Over the field those were loose
// pictures and a strip of text hugged by a frame: here they are one window under the command windows
// (from y 62: the Select hint is at 40-60), in the layer's scale (smaller when the display has no room
// under them: Panels on a 16:9 display).
static bool menu_party_view(void) {
  return rom && rom_is_usa && settings.menus != MENUS_GAME && settings.menu_party && field_menu_up(&gb) &&
         gb.mem[W_FIELD_MENU_STATE] <= 2 && !gb.mem[W_MENU_PLAYER_INFO];
}

static void menu_party_draw(SDL_Renderer *ren, SDL_Texture *tex, const SDL_FRect *r, int h) {
  enum { TOP = 62, PAD = 6, SRC_Y = 56, SRC_H = 88, X0 = 8, CW = 144 };
  float us = r->w / FB_W, ps = us;
  float top = r->y + TOP * us, need = PAD * 2 + SRC_H, room = h - h * 0.02f - top;
  if (need * ps > room) ps = fmaxf(room / need, us * 0.6f);
  float bw = (CW + 2 * PAD) * ps, x = roundf(r->x + (X0 - PAD) * us + ((CW + 2 * PAD) * us - bw) / 2);
  SDL_FRect box = {x, roundf(top), roundf(bw), roundf(need * ps)};
  win_note('Y', box);
  float u = ps / 3;
  if (settings.night_menus) dq_window(ren, box, ps, 5 * u);
  else dq_window(ren, box, ps, 3 * ps);
  SDL_FRect src = {X0, SRC_Y, CW, SRC_H}, dst = {box.x + PAD * ps, box.y + PAD * ps, CW * ps, SRC_H * ps};
  SDL_RenderTexture(ren, tex, &src, &dst);
}

// The message window opening or closing (bit 0 of wFieldModeFlags, wMessageWindowState 1-9 and 12-20:
// the game draws it over about eight frames from its middle row out, and takes it back the other way,
// its edges first and the letters left standing): how far it is open, 0 when it isn't doing either,
// and where it will be, as a panel. The HD displays grow and shrink their own window instead.
static float message_moving(UiPanel *msg) {
  enum { W_MODE_FLAGS = 0xc8eb, W_MESSAGE_STATE = 0xc915, W_MESSAGE_MAP = 0xc919 };
  if (!rom || !rom_is_usa || ram1(0xc88a) != 1 || !(ram1(W_MODE_FLAGS) & 1)) return 0;
  int st = ram1(W_MESSAGE_STATE);
  if (st < 1 || st > 20 || st == 10 || st == 11) return 0;
  int at = ram1(W_MESSAGE_MAP) | ram1(W_MESSAGE_MAP + 1) << 8;
  int row = (((at & 0x3ff) >> 5) - gb.mem[0xff42] / 8) & 31;
  if (row > 13) return 0;
  *msg = (UiPanel){2, (int16_t)(row * 8 + 2), 19 * 8 + 5, (int16_t)((row + 4) * 8 + 5), 0};
  return st < 10 ? st / 10.0f : (21 - st) / 10.0f;
}

static bool cell_drawn(const uint32_t *layer, int cx, int cy) {
  for (int y = cy * 8; y < cy * 8 + 8; y++)
    for (int x = cx * 8; x < cx * 8 + 8; x++)
      if (layer[y * FB_W + x] >> 24) return true;
  return false;
}

// A small window the game opens over part of another one's line (the shop's how-many box over the
// first letter of an item's name) goes beside that window instead: how far, in Game Boy pixels, 0 for
// one that cuts no word. Whole words under a window stay under it, as in the game.
static int beside(const DioramaScene *v, const uint32_t *px, const UiPanel *pan, int k) {
  const UiPanel *b = &pan[k];
  if (b->rule || b->x0 % 8 != 2 || b->y0 % 8 != 2 || b->x1 - b->x0 >= 64) return 0;
  const uint32_t *below = (const uint32_t *)(const void *)v->ui_below;
  int bx0 = b->x0 / 8, bx1 = b->x1 / 8, by0 = b->y0 / 8, by1 = b->y1 / 8;
  for (int j = k - 1; j >= 0; j--) {
    const UiPanel *a = &pan[j];
    if (a->rule || a->x0 % 8 != 2 || a->y0 % 8 != 2) continue;
    int ax0 = a->x0 / 8, ax1 = a->x1 / 8, ay0 = a->y0 / 8, ay1 = a->y1 / 8;
    for (int y = by0 > ay0 ? by0 : ay0 + 1; y <= by1 && y < ay1; y++) {
      SDL_FRect fa = window_frame(a), fb = window_frame(b);
      if (bx1 > ax0 && bx1 + 1 < ax1 && cell_drawn(below, bx1, y) && cell_drawn(px, bx1 + 1, y)) return (int)(fa.x - 2 - (fb.x + fb.w));
      if (bx0 < ax1 && bx0 - 1 > ax0 && cell_drawn(below, bx0, y) && cell_drawn(px, bx0 - 1, y)) return (int)(fa.x + fa.w + 2 - fb.x);
    }
  }
  return 0;
}

static void menu_layer(SDL_Renderer *ren, const DioramaScene *v, const SDL_FRect *game, int w, int h) {
  if (edit_up()) return;                      // (the layout editor: the map alone)
  static uint32_t px[FB_W * FB_H];
  UiPanel pan[48];
  int np = 0;
  bool usa = rom && rom_is_usa, styled = settings.menus != MENUS_GAME;
  bool menu = usa && field_menu_up(&gb);
  bool commands = menu && gb.mem[W_FIELD_MENU_STATE] == 2;
  bool hide_party = styled && menu && !settings.menu_party && gb.mem[W_FIELD_MENU_STATE] <= 2 && !gb.mem[W_MENU_PLAYER_INFO];
  bool party_view = styled && menu_party_view();
  bool whole_bag = styled && usa && settings.item_list && item_list_up(&gb);
  memcpy(px, v->ui_rgba, sizeof px);
  for (int k = 0; k < v->ui_panels && np < 48; k++) {
    UiPanel q = v->ui_panel[k];
    if ((hide_party || party_view) && q.y0 >= 36) continue;
    if (whole_bag && q.x0 >= 60 && q.y0 >= 14 && q.y1 <= 110) continue;
    pan[np++] = q;
  }
  // the party panel's pictures and lines from a copy of the layer (menu_party_draw)
  static SDL_Texture *party_tex;
  SDL_Texture *party_pic = party_view ? layer_copy(ren, &party_tex, px, FB_W, FB_H) : NULL;
  if (hide_party || party_view) memset(px + 40 * FB_W, 0, (size_t)(FB_H - 40) * FB_W * 4);
  // the field menu's other pages draw a monster's portrait loose on the cleared screen (INFO: under
  // the names): a window round it, as round the menu's own pictures (else it stood on the field)
  else if (styled && menu && !whole_bag && np < 48) {
    int x0 = FB_W, y0 = FB_H, x1 = -1, y1 = -1;
    for (int y = 40; y < FB_H; y++)
      for (int x = 0; x < FB_W; x++) {
        if (!(px[y * FB_W + x] >> 24)) continue;
        bool in = false;
        for (int k = 0; k < np && !in; k++)
          in = !pan[k].rule && x >= pan[k].x0 - 2 && x <= pan[k].x1 + 2 && y >= pan[k].y0 - 2 && y <= pan[k].y1 + 2;
        if (in) continue;
        x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
      }
    if (x1 - x0 >= 15 && y1 - y0 >= 15)
      pan[np++] = (UiPanel){(int16_t)(x0 - 6), (int16_t)(y0 - 6), (int16_t)(x1 + 6), (int16_t)(y1 + 6), 0};
  }
  if (whole_bag)
    for (int y = 16; y < 104; y++) memcpy(px + y * FB_W + 64, &v->ui_below[(y * FB_W + 64) * 4], 96 * 4);   // (OPTN's end was under it)
  // using an item: the HP window stands on the left half of what the item does ("between / HP" was left of it): away
  // while the monster is chosen
  if (styled && menu && !whole_bag && gb.mem[W_FIELD_MENU_STATE] == 3 && (gb.mem[W_MENU_CURSORS] & 0x7f) == 1)
    for (int k = 0; k < np; k++) {
      bool cut_off = false;
      if (pan[k].rule || pan[k].x0 != 66 || pan[k].y0 != 106 || pan[k].x1 != 157) continue;
      for (int i = 0; i < np; i++) cut_off |= !pan[i].rule && pan[i].x0 == 2 && pan[i].y0 == 106 && pan[i].x1 == 69;
      if (!cut_off) continue;
      memmove(&pan[k], &pan[k + 1], (size_t)(np - k - 1) * sizeof *pan), np--;
      for (int y = 104; y < FB_H; y++) memset(px + y * FB_W + 72, 0, (FB_W - 72) * 4);
      break;
    }
  // the message window and its answer window come out of the layer: message_box draws them
  UiPanel msg = {0}, ans[4];
  int nans = 0;
  bool has_msg = false;
  // (the player's own page under the commands, wFieldMenuShowPlayerInfo, has the party's lines where a message would be)
  bool own_page = menu && gb.mem[W_FIELD_MENU_STATE] <= 2 && gb.mem[W_MENU_PLAYER_INFO];
  for (int k = 0; styled && !own_page && k < np && !has_msg; k++)
    if (is_message_panel(&pan[k])) msg = pan[k], has_msg = true;
  if (has_msg) {
    int kept = 0;
    for (int k = 0; k < np; k++) {
      bool out = !memcmp(&pan[k], &msg, sizeof msg) || (pan[k].rule && pan[k].y0 >= msg.y0 && pan[k].y1 <= msg.y1);
      if (!out && nans < 4 && is_answer_panel(&pan[k], &msg)) ans[nans++] = pan[k], out = true;
      if (!out) pan[kept++] = pan[k];
    }
    np = kept;
    for (int k = -1; k < nans; k++) {
      const UiPanel *q = k < 0 ? &msg : &ans[k];
      int x0 = (q->x0 - 2) / 8 * 8, x1 = ((q->x1 - 5) / 8 + 1) * 8, y0 = (q->y0 - 2) / 8 * 8, y1 = ((q->y1 - 5) / 8 + 1) * 8;
      // (what an answer window covered shows again: a shop's prices)
      for (int y = y0; y < y1 && y < FB_H; y++) memcpy(px + y * FB_W + x0, &v->ui_below[(y * FB_W + x0) * 4], (size_t)(x1 - x0) * 4);
    }
  }
  // opening or closing: what the game has drawn of it so far comes out (with the status bar's rows
  // under it), and the box is drawn growing or shrinking where it goes
  UiPanel moving;
  float open = styled && !has_msg ? message_moving(&moving) : 0;
  if (open > 0) {
    int y0 = moving.y0 - 2, y1 = moving.y1 + 3, kept = 0;
    if (y1 > 128) y1 = FB_H;
    for (int k = 0; k < np; k++)
      if (pan[k].y1 < y0 + 4 || pan[k].y0 > y1 - 4) pan[kept++] = pan[k];
    np = kept;
    memset(px + y0 * FB_W, 0, (size_t)(y1 - y0) * FB_W * 4);
  }
  message_company = usa && (gb.mem[W_MODE_FLAGS] & 0x10);
  for (int k = 0; k < np; k++) message_company |= !pan[k].rule && !is_party_strip(&pan[k]);
  // the floor's party strip comes out too: party_strip draws it (over the message window when both
  // are up), all of it at once (full_strip), else the game's own rows
  UiPanel strip = {0};
  bool has_strip = false;
  for (int k = 0; styled && !menu && k < np && !has_strip; k++)
    if (is_party_strip(&pan[k])) {
      strip = pan[k], has_strip = true;
      memmove(&pan[k], &pan[k + 1], (size_t)(np - k - 1) * sizeof *pan), np--;
    }
  float strip_us = 0, msg_us = 0;
  SDL_FRect strip_box = {0};
  // (touch controls: not while the message has the top of the display)
  bool strip_away = has_strip && touch_ui && (has_msg || open > 0) && message_box_rect(has_msg ? &msg : &moving, w, h, &msg_us).y < h * 0.3f;
  if (has_strip) {
    // (over it from its first frame of opening to its last of closing)
    float above = has_msg || open > 0 ? message_box_rect(has_msg ? &msg : &moving, w, h, &msg_us).y : 0;
    if (above < h * 0.3f) above = 0;    // (at the top: not in the strip's way)
    static SDL_Texture *strip_tex, *full_tex;
    int c0 = (strip.x0 + 2) / 8, c1 = (strip.x1 - 9) / 8, r0 = (strip.y0 + 1) / 8, r1 = (strip.y1 - 8) / 8;
    float ux;
    if (strip_away) (void)0;
    else if (full_strip() && layer_copy(ren, &full_tex, strip_px, STRIP_W, STRIP_H)) {
      strip_box = party_strip_rect(STRIP_COLS, STRIP_ROWS, w, h, &strip_us, above);
      ux = strip_us >= 2 ? roundf(strip_us / 3) : strip_us / 3;
      win_note('S', strip_box);
      dq_window(ren, strip_box, strip_us, settings.night_menus ? 5 * ux : 3 * strip_us);
      SDL_RenderTexture(ren, full_tex, NULL, &(SDL_FRect){strip_box.x + 8 * strip_us, strip_box.y + 7 * strip_us, STRIP_W * strip_us, STRIP_H * strip_us});
      strip_shown = strip_box;
    } else if (layer_copy(ren, &strip_tex, px, FB_W, FB_H)) {
      strip_box = party_strip_rect(c1 - c0 + 1, r1 - r0 + 1, w, h, &strip_us, above);
      ux = strip_us >= 2 ? roundf(strip_us / 3) : strip_us / 3;
      win_note('S', strip_box);
      dq_window(ren, strip_box, strip_us, settings.night_menus ? 5 * ux : 3 * strip_us);
      SDL_FRect src = {c0 * 8.0f, r0 * 8.0f, (c1 - c0 + 1) * 8.0f, (r1 - r0 + 1) * 8.0f};
      SDL_RenderTexture(ren, strip_tex, &src, &(SDL_FRect){strip_box.x + 8 * strip_us, strip_box.y + 7 * strip_us, src.w * strip_us, src.h * strip_us});
      strip_shown = strip_box;
    }
    // the layer's own drawing leaves it out
    int y0 = (strip.y0 + 1) / 8 * 8;
    for (int y = y0; y < FB_H; y++) memset(px + y * FB_W, 0, FB_W * 4);
    if (touch_ui) has_strip = false;          // (at the top: in no window's way)
  }
  // a window that cuts a word of the one under it: out of the layer, drawn beside that one
  static uint32_t aside_px[FB_W * FB_H];
  static SDL_Texture *aside_tex;
  UiPanel aside = {0};
  int aside_dx = 0;
  for (int k = np - 1; styled && k > 0 && !aside_dx; k--) {
    if (!(aside_dx = beside(v, px, pan, k))) continue;
    aside = pan[k];
    memmove(&pan[k], &pan[k + 1], (size_t)(np - k - 1) * sizeof *pan), np--;
    memset(aside_px, 0, sizeof aside_px);
    int x0 = aside.x0 / 8 * 8, n = (aside.x1 / 8 + 1) * 8 - x0;
    for (int y = aside.y0 / 8 * 8; y < (aside.y1 / 8 + 1) * 8 && y < FB_H; y++) {
      memcpy(aside_px + y * FB_W + x0, px + y * FB_W + x0, (size_t)n * 4);
      memcpy(px + y * FB_W + x0, &v->ui_below[(y * FB_W + x0) * 4], (size_t)n * 4);
    }
  }
  tex_put(diorama_ui_tex, NULL, px, FB_W * 4);
  SDL_SetTextureScaleMode(diorama_ui_tex, settings.smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
  SDL_FRect r = ui_place(game, h, menu);
  if (touch_ui && styled) {
    if (menu && settings.menus == MENUS_COMPACT) r.x = tl.fit_l, r = touch_fit(r, 0.7f), r.y = tl.safe.y + h * 0.03f;
    else r = touch_fit(r, 0.7f);
  }
  if ((has_msg && message_box_rect(&msg, w, h, &msg_us).y >= h * 0.3f) || has_strip) {
    // the other windows (a shop's list) up out of the message window's and the strip's way
    int low = -1, high = FB_H;
    for (int k = 0; k < np; k++)
      if (!pan[k].rule) low = pan[k].y1 > low ? pan[k].y1 : low, high = pan[k].y0 < high ? pan[k].y0 : high;
    float sc = r.h / FB_H, us = 0, top = has_strip ? strip_box.y - 3 * strip_us : message_box_rect(&msg, w, h, &us).y - 3 * us;
    // (the speaker's plate stands a little over the box: message_box)
    uint8_t name[SPEAKER_MAX + 4];
    if (!has_strip && rom_is_usa && speaker(name)) top -= plate_height(us) * PLATE_OVER;
    float over = r.y + (low + 1) * sc - top, room = r.y + high * sc - h * 0.02f;
    if (low >= 0 && over > fmaxf(room, 0)) {
      // too tall to stand over it at that size (the farm's six commands): smaller, a whole number
      // of display pixels a game pixel where the display has enough of them
      float at = h * 0.02f, fit = (top - at) / (low + 1 - high);
      if (fit >= 3) fit = floorf(fit);
      if (fit > 0 && fit < sc) {
        r.x = roundf(r.x + (r.w - FB_W * fit) / 2), r.w = FB_W * fit, r.h = FB_H * fit;
        r.y = roundf(at - high * fit);
      }
    } else if (low >= 0 && over > 0) r.y -= roundf(over);
    // Diorama: at the display's left when they would stand over the people it is about (the farm's commands hid
    // Pulio and the first monster he hands over). Settled as they open, kept until they have gone. 12-23, round 23
    static bool aside_left;
    static uint64_t with_windows;
    if (low >= 0 && !menu && !v->flat && v->battle <= 0) {
      int x0 = FB_W;
      float k2 = r.w / FB_W;
      for (int k = 0; k < np; k++) if (!pan[k].rule && pan[k].x0 < x0) x0 = pan[k].x0;
      if (gb.frame_count - with_windows > 8) aside_left = false;
      for (int k = 0; k < np && !aside_left; k++) {
        SDL_FRect f = window_frame(&pan[k]), at = {r.x + f.x * k2, r.y + f.y * k2, f.w * k2, f.h * k2};
        aside_left = !pan[k].rule && people_under(v, &at, w, h, 40, 0) >= 2;
      }
      with_windows = gb.frame_count;
      if (aside_left) r.x = roundf(fminf(r.x, (touch_ui ? tl.fit_l : h * 0.035f) - (x0 - 3) * k2));
    }
  }
  // a display about as wide as it is high has no room for an answer window beside a list (YES / NO stood on a shop's
  // prices): the list smaller, its left end and its bottom where they were
  if (has_msg && nans) {
    float us, foot = message_box_rect(&msg, w, h, &us).y, sc = r.w / FB_W, left = w, right = 0, low = 0, widest = 0;
    for (int k = 0; k < nans; k++) widest = fmaxf(widest, window_frame(&ans[k]).w);
    for (int k = 0; k < np; k++) {
      SDL_FRect f = window_frame(&pan[k]);
      if (pan[k].rule) continue;
      left = fminf(left, r.x + f.x * sc), low = fmaxf(low, r.y + (f.y + f.h) * sc);
      if (r.y + (f.y + f.h) * sc > foot - 44 * us) right = fmaxf(right, r.x + (f.x + f.w) * sc);
    }
    float room = w - (widest + 4) * us;
    if (foot >= h * 0.3f && right > room && room > left) {
      float to = sc * (room - left) / (right - left), k;
      if (to >= 3) to = floorf(to);
      k = to / sc;
      r = (SDL_FRect){roundf(left - (left - r.x) * k), roundf(low - (low - r.y) * k), FB_W * to, FB_H * to};
    }
  }
  ui_panels(ren, pan, np, &r);
  SDL_RenderTexture(ren, diorama_ui_tex, NULL, &r);
  if (aside_dx && layer_copy(ren, &aside_tex, aside_px, FB_W, FB_H)) {
    float sc = r.w / FB_W;
    SDL_FRect f = window_frame(&aside), at = r;
    at.x += aside_dx * sc;
    // (inside the display, over the other window again where there is no room beside it)
    at.x = fmaxf(at.x, sc - f.x * sc), at.x = fminf(at.x, w - sc - (f.x + f.w) * sc);
    ui_panels(ren, &aside, 1, &at);
    SDL_RenderTexture(ren, aside_tex, NULL, &at);
  }
  if (styled && usa && (gb.mem[W_MODE_FLAGS] & 0x10) && (gb.mem[W_SERVICE_TYPE] == 0 || gb.mem[W_SERVICE_TYPE] == 2 || gb.mem[W_SERVICE_TYPE] == 12))
    for (int k = 0; k < np; k++) {
      if (pan[k].rule || pan[k].y0 > 16 || pan[k].x0 < 60 || pan[k].y1 - pan[k].y0 > 24) continue;
      SDL_FRect f = window_frame(&pan[k]);
      float sc = r.w / FB_W;
      bag_plate(ren, (SDL_FRect){r.x + f.x * sc, r.y + f.y * sc, f.w * sc, f.h * sc}, sc, w);
      break;
    }
  if (party_pic) menu_party_draw(ren, party_pic, &r, h);
  if (whole_bag) bag_list_draw(ren, &r, w);
  if (styled && commands && ensure_font(ren) && !own_page && !touch_ui) {      // (the player's own page has lines there)
    float us = r.w / FB_W, u = us / 3;
    char hint[48];
    snprintf(hint, sizeof hint, "%s: Settings", act_button(ACT_SELECT));
    if (hint[0] == ':') snprintf(hint, sizeof hint, "Settings: under OPTN");
    SDL_FRect t = {r.x + 2 * us, r.y + 40 * us, strlen(hint) * 6 * us + 14 * us, 20 * us};
    win_note('H', t);
    dq_window(ren, t, us, settings.night_menus ? 4 * u : 3 * us);
    ink(font_tex, TH.quiet);
    card_text(ren, hint, t.x + 7 * us, t.y + 7 * us, 6 * us, false);
    SDL_SetTextureColorMod(font_tex, 255, 255, 255);
  }
  if (has_msg) {
    // the windows an answer window would stand on (by their rows: the gold box up in the corner isn't one)
    float right = 0, sc = r.w / FB_W, us, foot = message_box_rect(&msg, w, h, &us).y;
    for (int k = 0; k < np; k++) {
      SDL_FRect f = window_frame(&pan[k]);
      if (!pan[k].rule && r.y + (f.y + f.h) * sc > foot - 44 * us) right = fmaxf(right, r.x + (f.x + f.w) * sc);
    }
    message_box(ren, v, &msg, ans, nans, right, w, h);
  }
  if (open > 0) {
    float us;
    SDL_FRect box = message_box_rect(&moving, w, h, &us);
    float bh = roundf(fmaxf(box.h * open, 12 * us));
    box.y = roundf(box.y + (box.h - bh) / 2), box.h = bh;
    float ux = us >= 2 ? roundf(us / 3) : us / 3;
    win_note('O', box);
    dq_window(ren, box, us, settings.night_menus ? 5 * ux : 3 * us);
  }
}

// The party cards (Status: Cards), when they show: on the field, not in a battle or its crumble, not
// under a window (the compact field menu in the top left leaves them the room, unless it shows the
// party itself: menu_party_view)
static bool cards_shown(const DioramaScene *v) {
  if (!settings.party_cards || v->battle > 0 || v->crumble > 0 || ((touch_shown() || edit_up()) && menus_up())) return false;
  // (a scene running, Diorama: the King walked out behind them, and they came and went between its messages. A script
  // of a few frames, as on entering a map, doesn't count; 12-23, round 23)
  static uint64_t since, last;
  uint64_t now = gb.frame_count;
  if (rom && rom_is_usa && (ram1(0xd8d7) & 1) && !(ram1(0xc969) == 0 && ram1(0xc968) >= 0x54 && ram1(0xc968) <= 0x59)) {   // (54-59: a maze's belts are scripts too)
    if (!since || now < last || now > last + 20) since = now;
    last = now;
  } else if (since && now >= last && now <= last + 20 && ((ram1(0xc8eb) & 0x20) || ram1(0xc88f))) last = now;   // its warp to another map: still the scene
  else if (now < last || now > last + 20) since = 0;
  if (!v->flat && since && now >= since + 8) return false;
  if (!v->ui_panels) return true;
  if (touch_ui) return false;                 // (the menu has their place)
  return settings.menus == MENUS_COMPACT && rom && rom_is_usa && field_menu_up(&gb) && !menu_party_view() &&
         !(settings.item_list && item_list_up(&gb));     // (the whole bag reaches over to the right)
}

// (two thirds of their first size: 12-20, "make the cards smaller")
static void party_cards(SDL_Renderer *ren, int w, int h) {
  if (!ensure_font(ren)) return;
  int count = ram1(W_PARTY_COUNT);
  float u = h / 220.0f * 0.66f, cw = 100 * u, ch = 38 * u, m = 8 * u;
  int shown = 0;
  SDL_FRect slot = {0};
  if (touch_ui) {                             // a row along the top: A and B have the right side
    slot = touch_slot(h);
    float fit = fminf(1, slot.w / (310 * u));
    u *= fit, cw *= fit, ch *= fit;
  }
  for (int i = 0; i < 3 && i < count; i++) {
    int r = ram1((uint16_t)(W_PARTY_ORDER + i));
    if (r == 0xff || (r & 0x7f) >= 20) continue;
    uint16_t b = (uint16_t)(W_RECORDS + (r & 0x7f) * RECORD_SIZE);
    int species = ram1((uint16_t)(b + M_SPECIES)), level = ram1((uint16_t)(b + M_LEVEL));
    int hp = ram16((uint16_t)(b + M_HP)), maxhp = ram16((uint16_t)(b + M_MAXHP));
    int mp = ram16((uint16_t)(b + M_MP)), maxmp = ram16((uint16_t)(b + M_MAXMP));
    if (card_species[i] != species) {
      static uint8_t frames[AVATAR_FRAMES * AVATAR_W * AVATAR_H * 4];
      if (card_pic[i]) SDL_DestroyTexture(card_pic[i]);
      card_pic[i] = NULL;
      if (avatar_rgba(rom, rom_size, (uint8_t)species, frames)) {
        card_pic[i] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, AVATAR_W, AVATAR_H * AVATAR_FRAMES);
        if (card_pic[i]) {
          SDL_UpdateTexture(card_pic[i], NULL, frames, AVATAR_W * 4);
          SDL_SetTextureBlendMode(card_pic[i], SDL_BLENDMODE_BLEND);
          SDL_SetTextureScaleMode(card_pic[i], SDL_SCALEMODE_NEAREST);
        }
      }
      card_species[i] = species;
    }
    float x = w - m - cw, y = m + shown * (ch + 5 * u);
    if (touch_ui) x = slot.x + shown * (cw + 5 * u), y = slot.y;
    if (!shown++) cards_at = (SDL_FRect){x, y, cw, ch};
    else cards_at.w = x + cw - cards_at.x, cards_at.h = y + ch - cards_at.y;
    bool down = hp == 0;
    win_note('C', (SDL_FRect){x, y, cw, ch});
    dq_window(ren, (SDL_FRect){x, y, cw, ch}, u * 0.9f, 7 * u);
    if (card_pic[i]) {
      int f = (SDL_GetTicks() / 400) & 1;
      SDL_FRect src = {0, (float)(f * AVATAR_H), AVATAR_W, AVATAR_H}, dst = {x + 5 * u, y + 7 * u, 26 * u, 26 * u};
      SDL_SetTextureColorMod(card_pic[i], down ? 110 : 255, down ? 110 : 255, down ? 110 : 255);
      SDL_RenderTexture(ren, card_pic[i], &src, &dst);
    }
    // the name in the game's own letters (its codes straight from the record), the level
    float tx = x + 35 * u, fs = 7 * u, ss = 6 * u;
    char lv[8];
    snprintf(lv, sizeof lv, "Lv%d", level);
    float room = x + cw - 6 * u - strlen(lv) * ss - 2 * u - tx;
    ink(font_tex, TH.ink);
    for (int k = 0; k < 8 && (k + 1) * fs <= room; k++) {
      uint8_t c = ram1((uint16_t)(b + M_NAME + k));
      if (c == 0xf0) break;
      glyph(ren, c, tx + k * fs, y + 6 * u, fs);
    }
    ink(font_tex, TH.quiet);
    card_text(ren, lv, x + cw - 6 * u, y + 7 * u, ss, true);
    // HP and MP: a bar and the number
    for (int k = 0; k < 2; k++) {
      int v = k ? mp : hp, mx = k ? maxmp : maxhp;
      float by = y + (k ? 27 : 18) * u;
      char num[8];
      snprintf(num, sizeof num, "%d", v);
      ink(font_tex, TH.quiet);
      glyph(ren, font_code(k ? 'M' : 'H'), tx, by - u, ss);
      card_text(ren, num, x + cw - 6 * u, by - u, ss, true);
      float bx0 = tx + 8 * u, bx1 = x + cw - 6 * u - 3 * ss - 3 * u;
      SDL_FRect bar = {bx0, by + u, bx1 - bx0, 3.5f * u};
      round_rect(ren, bar, 1.7f * u, (SDL_FColor){0, 0, 0, settings.night_menus ? 0.45f : 0.22f});
      float frac = mx > 0 ? (float)v / mx : 0;
      if (frac > 1) frac = 1;
      SDL_FColor fill = k ? (SDL_FColor){0.36f, 0.62f, 1, 0.95f}
                          : frac > 0.5f ? (SDL_FColor){0.36f, 0.88f, 0.45f, 0.95f}
                          : frac > 0.25f ? (SDL_FColor){0.98f, 0.82f, 0.25f, 0.95f} : (SDL_FColor){0.98f, 0.35f, 0.30f, 0.95f};
      if (frac > 0) round_rect(ren, (SDL_FRect){bar.x, bar.y, fmaxf(bar.w * frac, 3.5f * u), bar.h}, 1.7f * u, fill);
    }
  }
}

static void plain_text(SDL_Renderer *ren, const char *t, float x, float y, float size, const uint8_t c[3]);
#include "app/overlays.h"

// The field in 3D over the whole screen, and what the game draws over the field (its windows, the
// status bar) flat on top, where the flat picture would have it. False, and nothing drawn, outside
// the field or without the GL it needs: the caller draws the flat picture.
static int gl_box_x, gl_box_y, gl_out_h;   // Diorama into a box of the start screen (0: the window)

static void enemy_names(SDL_Renderer *ren, const DioramaScene *v, int w, int h);
static bool present_diorama(SDL_Renderer *ren, int w, int h, const SDL_FRect *game) {
  if (settings.diorama != DISPLAY_DIORAMA || !gl_context || diorama_failed) return false;
  if (!diorama_scene && !(diorama_scene = calloc(1, sizeof *diorama_scene))) return false;
  diorama_scene->flat = false;
  diorama_look.detail = settings.detail, diorama_look.blur = settings.blur, diorama_look.distance = settings.distance;
  // what it costs, in the log every 600 frames of 3D: frames a second, CPU per frame
  static Uint64 since, build_ns, draw_ns, frames;
  Uint64 t0 = SDL_GetTicksNS();
  diorama_scene->time = (float)((double)now_ns() / 1e9);
  diorama_scene->lag = fast_lag;
  // (the field menu draws its own party where the status bar was: not hidden then)
  diorama_scene->hide_status = settings.party_cards && !(rom && rom_is_usa && field_menu_up(&gb));
  int built = diorama_scene_build(diorama_scene, &gb, gbc_colour);
  if (!built) return false;
  battle_fx_update(diorama_scene, &gb);
  Uint64 t1 = SDL_GetTicksNS();
  build_ns += t1 - t0;
  if (!since) since = t0;
  if (++frames == 600) {
    double secs = (t0 - since) / 1e9;
    SDL_Log("diorama: %.1f fps at %dx%d, CPU per frame: scene %.2f ms, draw %.2f ms", secs > 0 ? (frames - 1) / secs : 0, w, h,
            build_ns / 1e6 / frames, draw_ns / 1e6 / frames);
    since = build_ns = draw_ns = frames = 0;
  }
  if (!SDL_FlushRenderer(ren)) return false;
  if (SDL_GL_GetCurrentContext() != gl_context && !SDL_GL_MakeCurrent(SDL_GetRenderWindow(ren), gl_context)) return false;
  if (!diorama_gl_ready()) {
    diorama_failed = true;
    note("Diorama needs OpenGL ES 3", NULL);
    return false;
  }
  shown_x = diorama_scene->focus_x, shown_y = diorama_scene->focus_z;
  bool drawn = diorama_gl_draw(diorama_scene, gl_box_x, gl_box_y, w, h, gl_out_h ? gl_out_h : h);
  Uint64 t2 = SDL_GetTicksNS();
  draw_ns += t2 - t1;
  // a frame that took long enough to be felt (a hitch), when it happens
  if (t2 - t0 > 25000000)
    SDL_Log("diorama: slow frame %llu: scene %.1f ms, draw %.1f ms (%s)", (unsigned long long)gb.frame_count,
            (t1 - t0) / 1e6, (t2 - t1) / 1e6, built == DIORAMA_HELD ? "held" : "built");
  if (!drawn) return false;
  if (built == DIORAMA_BUILT && cards_shown(diorama_scene)) party_cards(ren, w, h), cards_drawn = true;
  bool in_battle = diorama_scene->battle > 0 && diorama_scene->ui_rects > 0;
  if (in_battle && built == DIORAMA_BUILT) enemy_names(ren, diorama_scene, w, h);
  if (diorama_scene->ui_any) {
    if (!diorama_ui_tex) {
      diorama_ui_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, FB_W, FB_H);
      if (diorama_ui_tex) SDL_SetTextureBlendMode(diorama_ui_tex, SDL_BLENDMODE_BLEND);
    }
    if (diorama_ui_tex) {
      SDL_SetTextureScaleMode(diorama_ui_tex, settings.smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
      if (in_battle) {
        // a battle's windows see-through, all of each window evenly
        // (the layer as it is; menu_layer sends its own, with windows taken out of it)
        tex_put(diorama_ui_tex, NULL, diorama_scene->ui_rgba, FB_W * 4);
        SDL_SetTextureAlphaMod(diorama_ui_tex, BATTLE_UI_ALPHA);
        battle_windows(ren, w, h);
        SDL_SetTextureAlphaMod(diorama_ui_tex, 255);
      }
      else menu_layer(ren, diorama_scene, game, w, h);
    }
  }
  if (in_battle && diorama_scene->fx_any) battle_effect(ren, diorama_scene, diorama_gl_project, w, h, settings.smooth);
  return true;
}

// --- HD Enhanced -------------------------------------------------------------------------------------

// The map flat as the Game Boy draws it, all of it, the camera on the player wherever the screens
// meet: a texture of the map's colours, two of only the pixels that cover sprites (colours 1 to 3,
// for sprites behind the background; those of tiles over all sprites), and the figures between.
// Between game frames (a display faster than 60 Hz) the camera and the party are placed between
// where they were and where they are (flat_alpha). False outside the field: the flat picture.
static SDL_Texture *flat_tex[3], *flat_atlas_tex;

// The map flat at (ox, oy), s display pixels a map pixel. While a battle starts (v->crumble, 0
// whole .. 1 gone) it breaks up as Diorama's does: 16 x 16 pieces from the edges in, each shaking
// loose, turning and falling away into the dark; the battle's ground comes back the same way.
static float flat_fract(float x) { return x - floorf(x); }
static void flat_map(SDL_Renderer *ren, SDL_Texture *tex, const DioramaScene *v, float ox, float oy, float s, int tw, int th) {
  if (v->crumble <= 0) {
    SDL_RenderTexture(ren, tex, NULL, &(SDL_FRect){ox, oy, tw * s, th * s});
    return;
  }
  SDL_BlendMode was;
  SDL_GetTextureBlendMode(tex, &was);
  SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
  for (int z = 0; z < th; z += 16)
    for (int x = 0; x < tw; x += 16) {
      float cx = x + 8.0f, cz = z + 8.0f;
      float d = fminf(1, hypotf(cx - v->crumble_x, cz - v->crumble_z) / 220.0f);
      float hs = flat_fract(sinf(cx * 12.9898f + cz * 78.233f) * 43758.5453f);
      float t = fminf(1, fmaxf(0, (v->crumble - ((1 - d) * 0.62f + hs * 0.13f)) / 0.25f));
      if (t >= 1) continue;
      float k = t < 0.25f ? t / 0.25f : 1, shake = sinf(t * 60 + hs * 40) * 0.8f * (1 - k * k * (3 - 2 * k));
      float grow = 1 - 0.5f * t * t, angle = t * t * (flat_fract(hs * 7.31f) - 0.5f) * 2.8f * 57.2958f;
      float pw = fminf(16, tw - x), ph = fminf(16, th - z);
      SDL_FRect src = {(float)x, (float)z, pw, ph};
      SDL_FRect dst = {ox + (cx + shake) * s - pw * s * grow / 2, oy + (cz + t * t * 40) * s - ph * s * grow / 2, pw * s * grow, ph * s * grow};
      if (t <= 0) {
        // a piece at rest: edge to edge with its neighbours on whole display pixels (no seams)
        float l = roundf(ox + x * s), r = roundf(ox + (x + pw) * s), u = roundf(oy + z * s), d = roundf(oy + (z + ph) * s);
        dst = (SDL_FRect){l, u, r - l, d - u};
      }
      SDL_SetTextureAlphaMod(tex, (Uint8)((1 - t) * 255));
      SDL_RenderTextureRotated(ren, tex, &src, &dst, angle, NULL, SDL_FLIP_NONE);
    }
  SDL_SetTextureAlphaMod(tex, 255);
  SDL_SetTextureBlendMode(tex, was);
}

// HD Enhanced's battle: Diorama's staging flat. The field's map stays (its people gone), and the
// battle is framed as Diorama's camera frames it (diorama_battle_camera): the monsters where Diorama's
// picture shows them and as big (the party's monsters in front with their backs to us, the enemies
// in a line up the picture; their own small sprites, as Diorama's cards: lunging, flashing, shaking,
// fading as the battle's tables say), the map behind at that scale round where the camera looks.
// The zoom eases in from the field's framing as Diorama's camera does (v->battle). The battle's windows
// are laid out as Diorama's (each monster's box under it), the message window wide at the bottom as
// the field's (message_box's look), and the game's effect sprites over the middle.
static struct { float vp[16], up[3], w, h; } fb;      // this frame's battle framing (flat_battle_point)
// where map point (x, y up, z) is on the display: Diorama's battle camera
static void flat_battle_point(float x, float y, float z, float *sx, float *sy) {
  const float *m = fb.vp;
  float cx = m[0] * x + m[4] * y + m[8] * z + m[12], cy = m[1] * x + m[5] * y + m[9] * z + m[13];
  float cw = m[3] * x + m[7] * y + m[11] * z + m[15];
  if (cw < 1e-3f) cw = 1e-3f;
  float bx = (0.5f + 0.5f * cx / cw) * fb.w, by = (0.5f - 0.5f * cy / cw) * fb.h;
  *sx = bx, *sy = by;
}
static bool flat_project(float x, float y, float z, float *u, float *vv) {
  float sx, sy;
  flat_battle_point(x, y, z, &sx, &sy);
  *u = sx / fb.w, *vv = sy / fb.h;
  return true;
}
static bool is_battle_message(int x0, int y0, int x1, int y1) { return x0 == 0 && x1 == 19 && y1 == 17 && y0 >= 11 && y0 <= 13; }

// the battle's message window (tiles x0..x1, y0..y1 of the game's screen) as the field's: wide across
// the bottom, the game's lines in it on clear paper, the "more" arrow on its bottom edge; under the
// party's boxes (top: their bottom), as big as message_box's where there is room
static void flat_battle_message(SDL_Renderer *ren, const DioramaScene *v, int x0, int y0, int x1, int y1, int w, int h, float top) {
  static SDL_Texture *tex;
  static uint32_t px[FB_W * FB_H];
  if (!tex) {
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, FB_W, FB_H);
    if (!tex) return;
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
  }
  const uint32_t *ui = (const uint32_t *)v->ui_rgba;
  memset(px, 0, sizeof px);
  int c0 = x0 + 1, c1 = x1 - 1, r0 = y0 + 1, r1 = y1 - 1;
  // the paper: the commonest colour inside
  uint32_t paper = ui[(r0 * 8) * FB_W + c0 * 8];
  {
    uint32_t seen[8] = {0};
    int count[8] = {0}, n = 0, best = 0;
    for (int y = r0 * 8; y < r1 * 8 + 8; y++)
      for (int x = c0 * 8; x < c1 * 8 + 8; x++) {
        uint32_t c = ui[y * FB_W + x];
        int k = 0;
        while (k < n && seen[k] != c) k++;
        if (k == n && n < 8) seen[n++] = c;
        if (k < n) count[k]++;
      }
    for (int k = 0; k < n; k++)
      if (count[k] > count[best]) best = k;
    if (n) paper = seen[best];
  }
  uint32_t light = 0xffe8e8e8u;
  for (int y = r0 * 8; y < r1 * 8 + 8; y++)
    for (int x = c0 * 8; x < c1 * 8 + 8; x++) {
      uint32_t c = ui[y * FB_W + x];
      if (c != paper && (c >> 24)) px[y * FB_W + x] = settings.night_menus ? light : c;
    }
  // the bottom edge's cells that aren't plain edge: the arrow's pixels (where they differ from it)
  int ey = y1 * 8;
  for (int cx = c0 + 1; cx <= c1; cx++)
    for (int y = 0; y < 8; y++)
      for (int x = 0; x < 8; x++) {
        uint32_t c = ui[(ey + y) * FB_W + cx * 8 + x], e = ui[(ey + y) * FB_W + c0 * 8 + x];
        if (c != e && c != paper && (c >> 24)) px[(ey + y) * FB_W + cx * 8 + x] = settings.night_menus ? light : c;
      }
  tex_put(tex, NULL, px, FB_W * 4);
  float s = h / (float)FB_H, m = h * 0.02f, room = h - m - top - 0.01f * h;
  float us = s >= 2 ? roundf(s * 0.8f) : s;
  float th0 = (r1 - r0 + 1) * 8, padx = 14, ptop = 6, pbot = 6;
  while (us > 2 && (th0 + ptop + pbot) * us > room) us--;
  if (touch_ui) while (us > 2 && ((c1 - c0 + 1) * 8 + 2 * padx) * us > tl.r - tl.l) us--;
  float tw = (c1 - c0 + 1) * 8 * us, bh = (th0 + ptop + pbot) * us;
  float bw = fminf(w - 2 * m, fmaxf(tw + 2 * padx * us, w * 0.72f));
  SDL_FRect box = {roundf((w - bw) / 2), roundf(h - m - bh), roundf(bw), roundf(bh)};
  if (touch_ui) {
    bw = fminf(bw, fmaxf(tl.r - tl.l, tw + 2 * padx * us));
    box.x = roundf((tl.l + tl.r - bw) / 2), box.w = roundf(bw), box.y = roundf(tl.safe.y + tl.safe.h - fmaxf(m, 2 * tl.mm) - bh);
  }
  float ux = s >= 2 ? roundf(us / 3) : us / 3;
  dq_window(ren, box, us, settings.night_menus ? 5 * ux : 3 * us);
  win_note('M', box);
  SDL_FRect src = {c0 * 8.0f, r0 * 8.0f, tw / us, th0};
  SDL_RenderTexture(ren, tex, &src, &(SDL_FRect){box.x + padx * us, box.y + ptop * us, tw, th0 * us});
  SDL_FRect asrc = {c0 * 8.0f, ey, (c1 - c0 + 1) * 8.0f, 8};
  SDL_RenderTexture(ren, tex, &asrc, &(SDL_FRect){roundf(box.x + box.w / 2 - asrc.w * us / 2), box.y + box.h - 8 * us, asrc.w * us, 8 * us});
}

// the battle's own background as the Game Boy shows it (its white, a fade or a flash in it): the
// commonest colour down the picture's left and right edges between the status and message windows
static void battle_paper(uint8_t out[3]) {
  uint16_t seen[16];
  int count[16], n = 0, best = 0;
  for (int y = 48; y < 96; y++)
    for (int x = 0; x < FB_W; x += (x == 7 ? FB_W - 15 : 1)) {
      uint16_t c = gb.frame[y * FB_W + x];
      int k = 0;
      while (k < n && seen[k] != c) k++;
      if (k == n) {
        if (n == 16) continue;
        seen[n] = c, count[n++] = 0;
      }
      count[k]++;
    }
  for (int k = 1; k < n; k++)
    if (count[k] > count[best]) best = k;
  gbc_colour(n ? seen[best] : 0x7fff, out);
}

// The name the game gives enemy slot s in its messages ("Dracky", "Slime1" and "Slime2" when several
// share a kind: the species' name, then a number, 1 for the first, when another enemy has the same species;
// WriteBattlerName / AppendEnemyNameSuffix), as glyph codes; 0 when it has none
static int enemy_name(int s, uint8_t *out, int max) {
  int sp = ram1((uint16_t)(0xdc3c + s)), count = (ram1(0xda02) & 3) + 1;
  if (sp == 0xff || !rom) return 0;
  const char *t = panel_species_name(&gb, sp);
  int n = 0;
  for (; t[n] && n < max - 1; n++) {
    int c = font_code(t[n]);
    out[n] = c < 0 ? 0xe0 : (uint8_t)c;
  }
  int before = 0;
  bool shared = false;
  for (int k = 4; k < 4 + count && k < 8; k++)
    if (k != s && ram1((uint16_t)(0xdc3c + k)) == sp) shared = true, before += k < s;
  if (shared && n < max) out[n++] = (uint8_t)(0x0b + before);   // the game's own: glyph $0b on ("Slime1", "Slime2")
  return n;
}

// Diorama: each enemy's name over its head, the letters alone in a dark outline, coloured by its health as
// the later Dragon Quest games do: white, yellow from half of its HP down, orange from a quarter down. Away
// while a blow or an effect plays on the enemies (battle_fx.names), back in its new colour. A name that
// would touch one already placed goes up over it.
static void enemy_names(SDL_Renderer *ren, const DioramaScene *v, int w, int h) {
  static const uint8_t colours[3][3] = {{255, 255, 255}, {255, 232, 48}, {255, 140, 40}};
  // how tall each one's picture is, the taller of its two frames: the name stays where it is as it moves
  static int tall[3], of[3];
  for (int k = 0; k < 3; k++) {
    int sp = ram1((uint16_t)(0xdc40 + k)) + 1, t = v->card_sprite[4 + k] < 0 ? 0 : battle_fx_tall(v, 4 + k);
    if (of[k] != sp || v->battle < 0.1f) of[k] = sp, tall[k] = 0;
    if (t > tall[k]) tall[k] = t;
  }
  // a blow shown here takes the HP only when the game has said so: that one's name waits for it (one struck
  // down doesn't come back for a moment)
  static float there[3], last;
  float dt = v->time - last;
  last = v->time;
  for (int k = 0; k < 3; k++) {
    if (battle_fx_told(4 + k)) there[k] = 0;
    else there[k] = dt < 0 || dt > 0.5f ? 1 : fminf(1, there[k] + dt * 6);
  }
  float all = battle_fx.names * fminf(1, fmaxf(0, (v->battle - 0.7f) / 0.3f)) * (1 - fminf(1, fmaxf(0, v->crumble)));
  if (all < 0.02f || !rom_is_usa || !ensure_font(ren)) return;
  float us = fmaxf(1, roundf(h / 300.0f)), g = 8 * us, m = h * 0.02f;   // (about the party's names' size)
  SDL_FRect placed[3];
  int np = 0;
  for (int s = 4; s < 7; s++) {
    int i = v->card_sprite[s];
    if (i < 0) continue;
    const DioramaSprite *o = &v->sprite[i];
    float a = all * there[s - 4] * fminf(1, fmaxf(0, o->alpha)), u, vv;
    int hp = ram16((uint16_t)(0xdba3 + 2 * s)), max = ram16((uint16_t)(0xdbb3 + 2 * s));   // wBattlerHP, wBattlerMaxHP
    uint8_t name[24];
    int n = enemy_name(s, name, (int)sizeof name);
    if (a < 0.02f || !n || max <= 0 || hp <= 0) continue;
    if (!diorama_gl_project(battle_fx_home[s][0], o->rise + tall[s - 4] + 4, battle_fx_home[s][1], &u, &vv)) continue;
    SDL_FRect p = {roundf(fminf(fmaxf(m, u * w - n * g / 2), w - m - n * g)), roundf(fmaxf(m, vv * h - g)), n * g, g};
    // clear of the names already placed: up over them, or under them where the picture's top is in the way
    for (int tries = 0, k = 0, dir = -1; k < np && tries < 12; k++) {
      const SDL_FRect *q = &placed[k];
      if (p.x >= q->x + q->w + g / 2 || q->x >= p.x + p.w + g / 2 || p.y >= q->y + g + 2 * us || q->y >= p.y + g + 2 * us) continue;
      if (dir < 0 && q->y - g - 3 * us < m) dir = 1;
      p.y = q->y + dir * (g + 3 * us);
      tries++, k = -1;
    }
    // (at the enemy's feet where the touch controls' buttons are)
    if (touch_ui && (SDL_HasRectIntersectionFloat(&p, &tl.fight) || SDL_HasRectIntersectionFloat(&p, &tl.ff)) && diorama_gl_project(battle_fx_home[s][0], o->rise, battle_fx_home[s][1], &u, &vv)) p.y = roundf(vv * h + g / 2);
    placed[np++] = p;
    win_note('N', p);
    const uint8_t *c = colours[hp * 4 <= max ? 2 : hp * 2 <= max ? 1 : 0];
    SDL_SetTextureAlphaMod(font_tex, (Uint8)(a * a * 255));      // (the outline is eight copies: it would stay behind)
    SDL_SetTextureColorMod(font_tex, 20, 16, 28);
    for (int k = 0; k < n; k++)
      for (int d = 0; d < 9; d++)
        if (d != 4) glyph(ren, name[k], p.x + k * g + (d % 3 - 1) * us, p.y + (d / 3 - 1) * us, g);
    SDL_SetTextureAlphaMod(font_tex, (Uint8)(a * 255));
    SDL_SetTextureColorMod(font_tex, c[0], c[1], c[2]);
    for (int k = 0; k < n; k++) glyph(ren, name[k], p.x + k * g, p.y, g);
    SDL_SetTextureColorMod(font_tex, 255, 255, 255);
    SDL_SetTextureAlphaMod(font_tex, 255);
  }
}

// each enemy's name on a small plate over its card (the message window's speaker plate), fading
// with it; kept off the top edge and off each other (a plate that would touch one already placed
// goes up over it). card: each sprite's rectangle on the display
static void enemy_plates(SDL_Renderer *ren, const DioramaScene *v, const SDL_FRect *card, int h) {
  if (!rom_is_usa || !ensure_font(ren)) return;
  static SDL_Texture *tex;
  enum { PW = 512, PH = 96 };
  if (!tex) {
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, PW, PH);
    if (!tex) return;
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
  }
  float us = fmaxf(1, floorf(h / (float)FB_H * 0.6f)), g = 8 * us, ph = g + 10 * us, m = h * 0.02f;
  float ux = us >= 2 ? roundf(us / 3) : us / 3;
  SDL_FRect placed[3];
  int np = 0;
  for (int s = 4; s < 7; s++) {
    int i = v->card_sprite[s];
    if (i < 0) continue;
    const DioramaSprite *o = &v->sprite[i];
    float a = fminf(1, fmaxf(0, o->alpha));
    if (a <= 0.01f) continue;
    uint8_t name[24];
    int n = enemy_name(s, name, (int)sizeof name);
    if (!n) continue;
    float pw = fminf(PW, n * g + 14 * us);
    // the card's picture's top: its empty rows above the monster left out
    SDL_FRect r = card[i];
    float top = r.y + r.h * 0.12f;
    SDL_FRect p = {roundf(r.x + r.w / 2 - pw / 2), roundf(fmaxf(m, top - ph - 2 * us)), roundf(pw), roundf(ph)};
    for (int k = 0; k < np; k++)
      if (p.x < placed[k].x + placed[k].w + 2 * us && placed[k].x < p.x + p.w + 2 * us && p.y < placed[k].y + placed[k].h + us &&
          placed[k].y < p.y + p.h + us)
        p.y = fmaxf(m, placed[k].y - p.h - us);
    if (touch_ui && (SDL_HasRectIntersectionFloat(&p, &tl.fight) || SDL_HasRectIntersectionFloat(&p, &tl.ff))) p.y = roundf(r.y + r.h + 2 * us);
    placed[np++] = p;
    win_note('N', p);
    // drawn into its own picture, then put on the display at the card's alpha
    SDL_Texture *was = SDL_GetRenderTarget(ren);
    SDL_Rect vp;
    SDL_GetRenderViewport(ren, &vp);
    SDL_SetRenderTarget(ren, tex);
    SDL_SetRenderViewport(ren, NULL);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
    SDL_RenderClear(ren);
    dq_window(ren, (SDL_FRect){0, 0, p.w, p.h}, us, settings.night_menus ? 4 * ux : 3 * us);
    ink(font_tex, TH.head);
    for (int k = 0; k < n; k++) glyph(ren, name[k], 7 * us + k * g, roundf((p.h - g) / 2), g);
    SDL_SetTextureColorMod(font_tex, 255, 255, 255);
    SDL_SetRenderTarget(ren, was);
    SDL_SetRenderViewport(ren, &vp);
    SDL_SetTextureAlphaMod(tex, (Uint8)(a * 255));
    SDL_RenderTexture(ren, tex, &(SDL_FRect){0, 0, p.w, p.h}, &p);
    SDL_SetTextureAlphaMod(tex, 255);
  }
}

static void flat_battle_draw(SDL_Renderer *ren, const DioramaScene *v, int w, int h) {
  static SDL_Texture *cards;
  fb.w = (float)w, fb.h = (float)h;
  diorama_battle_camera(v, w, h, fb.vp, fb.up);
  // the whole picture the battle's background (no map: the user, 12-18). The fade veil drawn last
  // goes over it too, so the colour is taken back by as much first: after it, the Game Boy's.
  uint8_t c[3];
  battle_paper(c);
  // (while the battle's ground rises, Diorama's darkness is left out: the background is the game's
  // own picture coming up from black)
  float fade = v->crumble > 0 ? 0 : v->fade;
  float a = fminf(fabsf(fade), 1), vc = fade > 0 ? 255.0f : 0.0f;
  if (a < 0.999f)
    for (int k = 0; k < 3; k++) c[k] = (uint8_t)fminf(255, fmaxf(0, roundf((c[k] - a * vc) / (1 - a))));
  SDL_SetRenderDrawColor(ren, c[0], c[1], c[2], 255);
  SDL_RenderFillRect(ren, NULL);
  if (!cards) {
    cards = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, DIORAMA_ATLAS_W, DIORAMA_ATLAS_H);
    if (cards) SDL_SetTextureScaleMode(cards, SDL_SCALEMODE_NEAREST);
  }
  static SDL_FRect card_rect[DIORAMA_SPRITES_MAX];
  if (cards) {
    tex_put(cards, NULL, v->atlas, DIORAMA_ATLAS_W * 4);
    // back to front: the enemies' line, then the party's
    int order[64], n = 0;
    for (int i = 0; i < v->sprites && n < 64; i++) order[n++] = i;
    for (int i = 1; i < n; i++)
      for (int j = i; j > 0 && v->sprite[order[j]].z < v->sprite[order[j - 1]].z; j--) {
        int t = order[j];
        order[j] = order[j - 1], order[j - 1] = t;
      }
    float gone = 1;                   // (as Diorama: the battlers stand while the ground rises)
    for (int k = 0; k < n; k++) {
      const DioramaSprite *o = &v->sprite[order[k]];
      SDL_FRect src = {o->u0 * DIORAMA_ATLAS_W, o->v0 * DIORAMA_ATLAS_H, o->w, o->h};
      // Diorama's card: standing at its foot, facing the camera
      float z = o->z + 0.5f, ax, ay, bx, by;
      float lo[3] = {o->x, fb.up[1] * o->lift, z + fb.up[2] * o->lift};
      float hi[3] = {o->x + o->w, fb.up[1] * (o->lift + o->h), z + fb.up[2] * (o->lift + o->h)};
      flat_battle_point(lo[0], lo[1], lo[2], &ax, &ay);
      flat_battle_point(hi[0], hi[1], hi[2], &bx, &by);
      SDL_FRect dst = {roundf(ax), roundf(by), roundf(bx - ax), roundf(ay - by)};
      card_rect[order[k]] = dst;
      {
        // a faint soft shadow under it (on the plain background they floated): an oval at its
        // feet (where it stands, not where it lunges or hops), darkest in the middle
        float sx, sy, rx = (bx - ax) * 0.42f;
        flat_battle_point(o->x + o->w / 2.0f, 0, z, &sx, &sy);
        float ry = rx * 0.28f, al = 0.22f * fminf(1, fmaxf(0, o->alpha)) / (1 + o->lift * 0.06f);
        enum { N = 24 };
        SDL_Vertex q[N + 1];
        int idx[N * 3];
        q[0] = (SDL_Vertex){{sx, sy}, {0, 0, 0, al}, {0, 0}};
        for (int i = 0; i < N; i++) {
          float t = i * 6.2831853f / N;
          q[i + 1] = (SDL_Vertex){{sx + cosf(t) * rx, sy + sinf(t) * ry}, {0, 0, 0, 0}, {0, 0}};
          idx[i * 3] = 0, idx[i * 3 + 1] = 1 + i, idx[i * 3 + 2] = 1 + (i + 1) % N;
        }
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        SDL_RenderGeometry(ren, NULL, q, N + 1, idx, N * 3);
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
      }
      SDL_SetTextureBlendMode(cards, SDL_BLENDMODE_BLEND);
      SDL_SetTextureAlphaMod(cards, (Uint8)(fminf(1, fmaxf(0, o->alpha * gone)) * 255));
      SDL_RenderTexture(ren, cards, &src, &dst);
      if (o->flash > 0) {
        // towards white: the same picture again, added
        SDL_SetTextureBlendMode(cards, SDL_BLENDMODE_ADD);
        SDL_SetTextureAlphaMod(cards, (Uint8)(fminf(1, o->flash * o->alpha * gone) * 255));
        SDL_RenderTexture(ren, cards, &src, &dst);
        SDL_RenderTexture(ren, cards, &src, &dst);
      }
    }
    SDL_SetTextureAlphaMod(cards, 255);
    SDL_SetTextureBlendMode(cards, SDL_BLENDMODE_BLEND);
  }
  if (cards) enemy_plates(ren, v, card_rect, h);
  float bs = battle_ui_scale_of(v, h);
  if (v->fx_any) battle_effect(ren, v, flat_project, w, h, false);
  if (v->ui_any) {
    if (!diorama_ui_tex) {
      diorama_ui_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, FB_W, FB_H);
      if (diorama_ui_tex) SDL_SetTextureBlendMode(diorama_ui_tex, SDL_BLENDMODE_BLEND);
    }
    if (diorama_ui_tex) {
      tex_put(diorama_ui_tex, NULL, v->ui_rgba, FB_W * 4);
      SDL_SetTextureScaleMode(diorama_ui_tex, settings.smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
      SDL_SetTextureAlphaMod(diorama_ui_tex, BATTLE_UI_ALPHA);
      battle_windows_of(ren, v, flat_project, w, h, true);
      SDL_SetTextureAlphaMod(diorama_ui_tex, 255);
      // the message window, under the party's boxes
      float b = bs * 0.72f, top = 0;
      for (int k = 0; k < 3; k++) {
        float u, vv;
        if (v->ally_on[k] && flat_project(v->ally_x[k], 0, v->ally_z[k] + 2, &u, &vv)) top = fmaxf(top, vv * h + 2 * b + 5 * 8 * b);
      }
      for (int r = 0; r < v->ui_rects; r++)
        if (is_battle_message(v->ui_rect[r].x0, v->ui_rect[r].y0, v->ui_rect[r].x1, v->ui_rect[r].y1))
          flat_battle_message(ren, v, v->ui_rect[r].x0, v->ui_rect[r].y0, v->ui_rect[r].x1, v->ui_rect[r].y1, w, h, top);
    }
  }
  // the game's fade and flashes (the battle's palettes against the colours it means)
  if (fade != 0) {
    Uint8 c = fade > 0 ? 255 : 0;
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, c, c, c, (Uint8)(fminf(fabsf(fade), 1) * 255));
    SDL_RenderFillRect(ren, NULL);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
  }
}
static bool flat_fit;     // the start screen's title: the whole map in the view, no status bar or windows
static void title_monsters(SDL_Renderer *ren, const DioramaScene *v, float ox, float oy, float s);
static bool present_flat(SDL_Renderer *ren, int w, int h, const SDL_FRect *game) {
  if (settings.diorama != DISPLAY_ENHANCED) return false;
  static DioramaScene *flat_scene;      // its own: the start screen draws Diorama's in the same frame
  if (!flat_scene && !(flat_scene = calloc(1, sizeof *flat_scene))) return false;
  DioramaScene *v = flat_scene;
  static Uint64 cost_ns, cost_n;
  Uint64 t0 = SDL_GetTicksNS();
  if (!v->flat) v->colours_version++;
  v->flat = true;
  v->time = (float)((double)now_ns() / 1e9);
  v->hide_status = (settings.party_cards && !(rom && rom_is_usa && field_menu_up(&gb))) || flat_fit;
  if (!diorama_scene_build(v, &gb, gbc_colour) || v->w <= 0 || v->h <= 0) return false;
  // the map's textures, when its colours changed
  static uint32_t seen = ~0u;
  static int tw, th;
  if (v->w != tw || v->h != th) {
    for (int k = 0; k < 3; k++) SDL_DestroyTexture(flat_tex[k]), flat_tex[k] = NULL;
    tw = v->w, th = v->h, seen = ~0u;
  }
  if (!flat_tex[0])
    for (int k = 0; k < 3; k++) {
      flat_tex[k] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, tw, th);
      if (!flat_tex[k]) return false;
      SDL_SetTextureBlendMode(flat_tex[k], k ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
      SDL_SetTextureScaleMode(flat_tex[k], SDL_SCALEMODE_NEAREST);
    }
  if (seen != v->colours_version) {
    seen = v->colours_version;
    static uint32_t over[DIORAMA_MAX_W * DIORAMA_MAX_H];
    SDL_UpdateTexture(flat_tex[0], NULL, v->rgba, tw * 4);
    for (int k = 1; k < 3; k++) {
      for (int i = 0; i < tw * th; i++) over[i] = (v->flat_flag[i] & k) ? v->rgba[i] : 0;
      SDL_UpdateTexture(flat_tex[k], NULL, over, tw * 4);
    }
  }
  if (!flat_atlas_tex) {
    flat_atlas_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, DIORAMA_FLAT_ATLAS_W, DIORAMA_FLAT_ATLAS_H);
    if (!flat_atlas_tex) return false;
    SDL_SetTextureBlendMode(flat_atlas_tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(flat_atlas_tex, SDL_SCALEMODE_NEAREST);
  }
  if (v->flat_sprites) {
    SDL_Rect rows = {0, 0, DIORAMA_FLAT_ATLAS_W, (v->flat_sprites + 31) / 32 * 16};
    tex_put(flat_atlas_tex, &rows, v->flat_atlas, DIORAMA_FLAT_ATLAS_W * 4);
  }
  // the camera, once a game frame: on the player (the middle of the player's figure), kept inside
  // the map; a map narrower than the view in its middle
  // a whole number of display pixels a game pixel: at 7.5 (1080 lines) the map's pixels came out 7 and
  // 8 wide by turns, and the pattern moved with the camera (the picture crawled as it scrolled)
  float s = fmaxf(1, roundf(h / (float)FB_H));
  if (flat_fit) s = fmaxf(1, floorf(fminf(w / (float)tw, h / (float)th)));
  float vw = w / s, vh = h / s;
  (void)game;
  // each party member's middle, once a game frame: the player's for the camera, and each member's
  // own for its place between game frames (a follower doesn't move as the player does: it starts,
  // stops and turns later, so it can't take the player's step)
  enum { MEMBERS = 4 };
  static struct { uint64_t frame, before; float cx[2], cy[2], px[2], py[2], mx[2][MEMBERS], my[2][MEMBERS]; bool ok, mok[2][MEMBERS]; } cam;
  if (v->flat_battle) {
    cam.ok = false;                   // (back on the field the camera starts again on the player)
    flat_battle_draw(ren, v, w, h);
    return true;
  }
  if (!cam.ok || cam.frame != gb.frame_count) {
    float px = v->player_x, py = v->player_z;
    float l[MEMBERS], r[MEMBERS], t[MEMBERS], b[MEMBERS];
    for (int k = 0; k < MEMBERS; k++) l[k] = t[k] = 1e9f, r[k] = b[k] = -1e9f;
    for (int i = 0; i < v->flat_sprites; i++) {
      const DioramaFlatSprite *o = &v->flat_sprite[i];
      if (o->member < 0 || o->member >= MEMBERS) continue;
      int k = o->member;
      l[k] = fminf(l[k], o->x), r[k] = fmaxf(r[k], o->x + 8), t[k] = fminf(t[k], o->y), b[k] = fmaxf(b[k], o->y + o->h);
    }
    if (r[0] > l[0]) px = (l[0] + r[0]) / 2, py = (t[0] + b[0]) / 2;
    for (int k = 0; k < MEMBERS; k++) {
      cam.mx[0][k] = cam.mx[1][k], cam.my[0][k] = cam.my[1][k], cam.mok[0][k] = cam.ok && cam.mok[1][k];
      cam.mok[1][k] = r[k] > l[k];
      cam.mx[1][k] = (l[k] + r[k]) / 2, cam.my[1][k] = (t[k] + b[k]) / 2;
      if (cam.mok[0][k] && (fabsf(cam.mx[1][k] - cam.mx[0][k]) > 8 || fabsf(cam.my[1][k] - cam.my[0][k]) > 8)) cam.mok[0][k] = false;
    }
    float cx = v->w <= vw ? v->w / 2.0f : fminf(fmaxf(px, vw / 2), v->w - vw / 2);
    float cy = v->h <= vh ? v->h / 2.0f : fminf(fmaxf(py, vh / 2), v->h - vh / 2);
    bool jump = !cam.ok || fabsf(px - cam.px[1]) > 64 || fabsf(py - cam.py[1]) > 64;
    cam.cx[0] = jump ? cx : cam.cx[1], cam.cy[0] = jump ? cy : cam.cy[1];
    cam.px[0] = jump ? px : cam.px[1], cam.py[0] = jump ? py : cam.py[1];
    cam.cx[1] = cx, cam.cy[1] = cy, cam.px[1] = px, cam.py[1] = py;
    cam.before = cam.ok ? cam.frame : gb.frame_count, cam.frame = gb.frame_count, cam.ok = true;
  }
  static int flat_trace = -1;      // (asked once: this runs every picture)
  if (flat_trace < 0) flat_trace = getenv("DWM_FLAT_TRACE") != NULL;
  if (flat_trace) {
    static uint64_t traced = ~0ull;
    if (traced != gb.frame_count) {
      traced = gb.frame_count;
      fprintf(stderr, "F %llu", (unsigned long long)gb.frame_count);
      for (int i = 0; i < v->flat_sprites; i++)
        if (v->flat_sprite[i].member >= 0) fprintf(stderr, " %d:%.2f,%.2f", v->flat_sprite[i].member, v->flat_sprite[i].x, v->flat_sprite[i].y);
      fprintf(stderr, "\n");
    }
  }
  // (two game frames in this picture: from the one before them)
  float a = 1 - picture_lag / (cam.frame > cam.before ? (float)(cam.frame - cam.before) : 1);
  float cx = cam.cx[0] + (cam.cx[1] - cam.cx[0]) * a, cy = cam.cy[0] + (cam.cy[1] - cam.cy[0]) * a;
  shown_x = cx, shown_y = cy;
  float mdx[MEMBERS], mdy[MEMBERS];
  for (int k = 0; k < MEMBERS; k++) {
    bool both = cam.mok[0][k] && cam.mok[1][k];
    mdx[k] = both ? (cam.mx[0][k] - cam.mx[1][k]) * (1 - a) : 0;
    mdy[k] = both ? (cam.my[0][k] - cam.my[1][k]) * (1 - a) : 0;
  }
  // the map's top-left on the display, on a whole display pixel
  float ox = roundf(w / 2.0f - cx * s), oy = roundf(h / 2.0f - cy * s);
  if (flat_fit) {
    // round the map, its corner's colour (the sky round the farm)
    uint32_t c = v->rgba[0], d = v->rgba[(th - 1) * tw];
    SDL_SetRenderDrawColor(ren, c & 0xff, c >> 8 & 0xff, c >> 16 & 0xff, 255);
    SDL_RenderFillRect(ren, &(SDL_FRect){0, 0, (float)w, oy + th * s / 2});
    SDL_SetRenderDrawColor(ren, d & 0xff, d >> 8 & 0xff, d >> 16 & 0xff, 255);
    SDL_RenderFillRect(ren, &(SDL_FRect){0, oy + th * s / 2, (float)w, h - (oy + th * s / 2)});
  }
  // round the map, black as the palette registers show it (white in a fade to white): the map's own
  // colours are the registers' (a fade or a flash is in them, not a veil over the picture)
  else {
    uint8_t c[3];
    gbc_colour(v->flat_margin, c);
    SDL_SetRenderDrawColor(ren, c[0], c[1], c[2], 255);
    SDL_RenderFillRect(ren, NULL);
  }
  flat_map(ren, flat_tex[0], v, ox, oy, s, tw, th);
  // (the figures go before the ground as a battle starts: Diorama's)
  Uint8 figures = (Uint8)(v->crumble > 0 ? fmaxf(0, 1 - v->crumble * 4) * 255 : 255);
  SDL_SetTextureAlphaMod(flat_atlas_tex, figures);
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < v->flat_sprites; i++) {
      const DioramaFlatSprite *o = &v->flat_sprite[i];
      if (o->behind != (pass == 0)) continue;
      bool m = o->member >= 0 && o->member < MEMBERS;
      float x = o->x + (m ? mdx[o->member] : 0), y = o->y + (m ? mdy[o->member] : 0);
      SDL_FRect src = {o->ax, o->ay, 8, o->h}, dst = {roundf(ox + x * s), roundf(oy + y * s), 8 * s, o->h * s};
      SDL_RenderTexture(ren, flat_atlas_tex, &src, &dst);
    }
    // the background's colours 1 to 3 over the sprites behind it; then the tiles over every sprite
    if (v->flat_bg_master) flat_map(ren, flat_tex[pass + 1], v, ox, oy, s, tw, th);
    if (pass == 0 && flat_fit) title_monsters(ren, v, ox, oy, s);
  }
  if (!flat_fit && cards_shown(v)) party_cards(ren, w, h), cards_drawn = true;
  // the game's windows and status bar, where the game's own picture has them
  if (v->ui_any && !flat_fit) {
    if (!diorama_ui_tex) {
      diorama_ui_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, FB_W, FB_H);
      if (diorama_ui_tex) SDL_SetTextureBlendMode(diorama_ui_tex, SDL_BLENDMODE_BLEND);
    }
    if (diorama_ui_tex) menu_layer(ren, v, game, w, h);
  }
  // the game's fade, to black or white, as far as the map's colours don't have it yet (a frame held)
  if (v->fade != 0) {
    Uint8 c = v->fade > 0 ? 255 : 0;
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, c, c, c, (Uint8)(fminf(fabsf(v->fade), 1) * 255));
    SDL_RenderFillRect(ren, NULL);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
  }
  cost_ns += SDL_GetTicksNS() - t0;
  if (++cost_n == 600) {
    SDL_Log("hd enhanced: %.2f ms a picture, %d figures, map %dx%d", cost_ns / 1e6 / cost_n, v->flat_sprites, tw, th);
    cost_ns = cost_n = 0;
  }
  return true;
}

// the picture as drawn so far, to a PNG
static bool read_to_png(SDL_Renderer *ren, const char *path) {
  bool ok = false;
  SDL_Surface *s = SDL_RenderReadPixels(ren, NULL);
  SDL_Surface *c = s ? SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGB24) : NULL;
  if (c) {
    uint8_t *rgb = malloc((size_t)c->w * c->h * 3);
    if (rgb) {
      for (int y = 0; y < c->h; y++) memcpy(rgb + (size_t)y * c->w * 3, (uint8_t *)c->pixels + (size_t)y * c->pitch, (size_t)c->w * 3);
      ok = png_write_rgb(path, rgb, c->w, c->h);
      free(rgb);
    }
  }
  SDL_DestroySurface(c);
  SDL_DestroySurface(s);
  return ok;
}

// --shot: the picture as shown
static void save_shot(SDL_Renderer *ren) {
  shot_failed = !read_to_png(ren, shot_path);
  if (shot_failed) fprintf(stderr, "dwm-thor: could not write %s\n", shot_path);
  shot_done = true;
}

// --- Diorama's flag mode ------------------------------------------------------------------------------
// For telling what the 3D view gets wrong while playing. F9, R3 or the panel's FLAG button freezes
// the game over the 3D picture and lights up the 16 x 16 block under the player; the d-pad moves it
// (anywhere on the map, the camera follows), A asks what's wrong with it, a reason saves a report
// and resumes, B steps back. A report is three files in the data folder's diorama-reports/:
// YYYYMMDD-HHMMSS-map<NN>-<reason>.txt (what the scene made of the block: diorama_scene_describe),
// -3d.png (the picture with the block lit, no menu) and -flat.png (the game's own frame).

// "Flag for manual modeling": a piece to model by hand in the studio, not a rule to fix
// (tools/tiles/flags.py scan files those reports in tools/tiles/manual/).
enum { FLAG_REASONS = 10 };
static const char *const flag_labels[FLAG_REASONS] = {
  "Too tall", "Too short", "Should be flat", "Should stand up", "Wrong kind (wall/water/tree)",
  "Wrong colours or picture", "Sprite problem", "Light or shadow", "Other", "Flag for manual modeling"};
static const char *const flag_keys[FLAG_REASONS] = {
  "too-tall", "too-short", "should-be-flat", "should-stand-up", "wrong-kind", "wrong-colours", "sprite-problem", "light-shadow", "other",
  "manual-model"};

static struct {
  bool on, choosing;
  int sel, saved;
  uint8_t held;                // the buttons down last frame (a press is a new one)
  int hold;                    // frames a direction has been held (it repeats)
  char capture[1300];          // the next 3D picture goes here (present)
  bool captured;
} flag;
static bool diorama_shown;        // the last picture was the 3D one

static void flag_open(void) {
  if (!diorama_scene) return;
  int px = gb.mem[0xff92] | gb.mem[0xff93] << 8, py = (gb.mem[0xff95] | gb.mem[0xff96] << 8) + 4;
  int x = px & ~15, z = py & ~15;
  if (x > diorama_scene->w - 16) x = diorama_scene->w - 16;
  if (z > diorama_scene->h - 16) z = diorama_scene->h - 16;
  diorama_scene->mark_x = x < 0 ? 0 : x;
  diorama_scene->mark_z = z < 0 ? 0 : z;
  diorama_scene->mark_on = true;
  flag.on = true;
  flag.choosing = false;
  flag.sel = 0;
  flag.hold = 0;
  note_until = 0;
}

static void flag_close(void) {
  flag.on = flag.choosing = false;
  if (diorama_scene) diorama_scene->mark_on = false;
  resync = true;               // the game's clock starts again from now
}

static void flag_draw(SDL_Renderer *ren, int w, int h) {
  float k = h >= 900 ? 3.0f : h >= 500 ? 2.0f : 1.0f;
  float bw = w / k, bh = h / k;
  SDL_SetRenderScale(ren, k, k);
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  // a bobbing arrow over the block: the block itself may be behind a figure or a wall
  float u, v;
  if (diorama_scene && diorama_gl_project(diorama_scene->mark_x + 8.0f, 30.0f, diorama_scene->mark_z + 8.0f, &u, &v)) {
    float ax = u * bw, ay = v * bh - 6 + 3 * sinf(SDL_GetTicks() / 160.0f);
    SDL_FColor ink = {0.06f, 0.06f, 0.16f, 0.9f}, gold = {1.0f, 0.86f, 0.24f, 1.0f};
    SDL_Vertex out[3] = {{{ax - 9, ay - 11}, ink}, {{ax + 9, ay - 11}, ink}, {{ax, ay + 4}, ink}};
    SDL_Vertex in[3] = {{{ax - 6, ay - 9}, gold}, {{ax + 6, ay - 9}, gold}, {{ax, ay + 1}, gold}};
    SDL_RenderGeometry(ren, NULL, out, 3, NULL, 0);
    SDL_RenderGeometry(ren, NULL, in, 3, NULL, 0);
  }
  if (!flag.choosing) {
    char line[120];
    int at = snprintf(line, sizeof line, "FLAG A TILE   d-pad: move   %s: what's wrong?", act_button(ACT_A));
    at += snprintf(line + at, sizeof line - (size_t)at, "   %s: leave", act_button(ACT_B));
    if (flag.saved) snprintf(line + at, sizeof line - (size_t)at, "   (%d saved)", flag.saved);
    float len = (float)strlen(line) * 8 + 24;
    SDL_FRect box = {(bw - len) / 2, bh - 30, len, 20};
    SDL_SetRenderDrawColor(ren, 16, 16, 40, 225);
    SDL_RenderFillRect(ren, &box);
    SDL_SetRenderDrawColor(ren, 255, 220, 60, 255);
    SDL_RenderRect(ren, &box);
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
    SDL_RenderDebugText(ren, box.x + 12, box.y + 6, line);
  } else {
    // the list on the side away from the block
    float u = 0.5f, v = 0.5f;
    bool left = false;
    if (diorama_scene && diorama_gl_project(diorama_scene->mark_x + 8.0f, 8, diorama_scene->mark_z + 8.0f, &u, &v)) left = u > 0.5f;
    float pw = 30 * 8 + 32, ph = (FLAG_REASONS + 4) * 14 + 24;
    SDL_FRect box = {left ? 12 : bw - pw - 12, (bh - ph) / 2, pw, ph};
    SDL_SetRenderDrawColor(ren, 16, 16, 40, 230);
    SDL_RenderFillRect(ren, &box);
    SDL_SetRenderDrawColor(ren, 255, 220, 60, 255);
    SDL_RenderRect(ren, &box);
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
    SDL_RenderDebugText(ren, box.x + 16, box.y + 12, "What's wrong with it?");
    for (int i = 0; i < FLAG_REASONS; i++) {
      float y = box.y + 12 + (i + 2) * 14;
      if (i == flag.sel) {
        SDL_FRect bar = {box.x + 8, y - 3, pw - 16, 14};
        SDL_SetRenderDrawColor(ren, 255, 220, 60, 255);
        SDL_RenderFillRect(ren, &bar);
        SDL_SetRenderDrawColor(ren, 16, 16, 40, 255);
      } else SDL_SetRenderDrawColor(ren, 220, 220, 255, 255);
      SDL_RenderDebugText(ren, box.x + 16, y, flag_labels[i]);
    }
    SDL_SetRenderDrawColor(ren, 160, 160, 200, 255);
    char keys[80];
    int kn = snprintf(keys, sizeof keys, "%s: save", act_button(ACT_A));
    snprintf(keys + kn, sizeof keys - (size_t)kn, "   %s: back", act_button(ACT_B));
    SDL_RenderDebugText(ren, box.x + 16, box.y + 12 + (FLAG_REASONS + 3) * 14, keys);
  }
  SDL_SetRenderScale(ren, 1, 1);
}

static void present(SDL_Renderer *ren, SDL_Texture *tex, double fps);

// The report for the lit block; the 3D picture is one more frame drawn without the menu.
static bool flag_save(SDL_Renderer *ren, SDL_Texture *tex, int reason) {
  char dir[1100], base[1200], path[1300];
  path_in_data(dir, sizeof dir, "diorama-reports");
  SDL_CreateDirectory(dir);
  SDL_Time now = 0;
  SDL_DateTime dt = {0};
  SDL_GetCurrentTime(&now);
  SDL_TimeToDateTime(now, &dt, true);
  int map = gb.mem[0xc968];
  snprintf(base, sizeof base, "%s/%04d%02d%02d-%02d%02d%02d-map%02x-%s", dir, dt.year, dt.month, dt.day, dt.hour, dt.minute,
           dt.second, map, flag_keys[reason]);
  static char text[8192];
  int px = gb.mem[0xff92] | gb.mem[0xff93] << 8, py = gb.mem[0xff95] | gb.mem[0xff96] << 8;
  int cx = gb.mem[0xffb7] | gb.mem[0xffb8] << 8, cy = gb.mem[0xffbb] | gb.mem[0xffbc] << 8;
  int n = snprintf(text, sizeof text,
                   "Diorama flag: %s (%s)\nwhen: %04d-%02d-%02d %02d:%02d:%02d\nbuild: %s\nplayer: map pixel %d,%d\n"
                   "camera: the screen's top-left at map pixel %d,%d\nfield flags $%02x, screen index %d\nscreen filter: %s\n\n",
                   flag_labels[reason], flag_keys[reason], dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second, __DATE__ " " __TIME__,
                   px, py, cx, cy, gb.mem[0xc8eb], gb.mem[0xc925], filter_names[settings.filter]);
  if (n > 0 && n < (int)sizeof text && diorama_scene)
    diorama_scene_describe(diorama_scene, diorama_scene->mark_x, diorama_scene->mark_z, text + n, sizeof text - (size_t)n);
  snprintf(path, sizeof path, "%s.txt", base);
  bool ok = write_file_safely(path, text, strlen(text));
  static uint8_t rgba[FB_W * FB_H * 4], rgb[FB_W * FB_H * 3];
  frame_to_rgba(gb.frame, rgba);
  for (int i = 0; i < FB_W * FB_H; i++) memcpy(&rgb[i * 3], &rgba[i * 4], 3);
  snprintf(path, sizeof path, "%s-flat.png", base);
  ok = png_write_rgb(path, rgb, FB_W, FB_H) && ok;
  flag.choosing = false;
  flag.captured = false;
  snprintf(flag.capture, sizeof flag.capture, "%s-3d.png", base);
  present(ren, tex, 0);
  ok = flag.captured && ok;
  flag.capture[0] = 0;
  SDL_Log("flag: %s %s", ok ? "saved" : "could not save", base);
  return ok;
}

// One display frame of flag mode: the buttons pressed since the last one.
static void flag_frame(SDL_Renderer *ren, SDL_Texture *tex, uint8_t joy) {
  uint8_t press = joy & (uint8_t)~flag.held;
  uint8_t dirs = joy & (JOY_UP | JOY_DOWN | JOY_LEFT | JOY_RIGHT);
  if (dirs && dirs == (flag.held & (JOY_UP | JOY_DOWN | JOY_LEFT | JOY_RIGHT))) {
    // a held direction repeats: after a third of a second, then 10 steps a second
    if (++flag.hold >= 20 && (flag.hold - 20) % 6 == 0) press |= dirs;
  } else flag.hold = 0;
  flag.held = joy;
  if (flag.choosing) {
    if (press & JOY_UP) flag.sel = (flag.sel + FLAG_REASONS - 1) % FLAG_REASONS;
    if (press & JOY_DOWN) flag.sel = (flag.sel + 1) % FLAG_REASONS;
    if (press & JOY_B) flag.choosing = false;
    else if (press & JOY_A) {
      bool ok = flag_save(ren, tex, flag.sel);
      if (ok) flag.saved++;
      flag_close();
      char msg[64];
      snprintf(msg, sizeof msg, ok ? "Flag saved (%d this session)" : "Couldn't save the flag", flag.saved);
      note(msg, NULL);
    }
    return;
  }
  DioramaScene *v = diorama_scene;
  if (press & JOY_B) { flag_close(); return; }
  if (press & JOY_A) { flag.choosing = true; return; }
  if ((press & JOY_LEFT) && v->mark_x >= 16) v->mark_x -= 16;
  if ((press & JOY_RIGHT) && v->mark_x + 32 <= v->w) v->mark_x += 16;
  if ((press & JOY_UP) && v->mark_z >= 16) v->mark_z -= 16;
  if ((press & JOY_DOWN) && v->mark_z + 32 <= v->h) v->mark_z += 16;
}

// --- the start screen --------------------------------------------------------------------------------
// Instead of going straight back into the resume point (settings.start_screen): CONTINUE, NEW GAME
// (first the Visual Options: Original Game Boy, HD Enhanced, Diorama, each beside a live picture of
// itself) and SETTINGS. The pictures are the game itself, nothing packaged: it boots to a town field
// with the developers' debug test party (wDebugTestParty: random monsters, a different set each
// time by the frame the field starts on), then two machines walk the same scripted path from there
// across a screen edge and back: one with the original code and the game's slide between screens
// (the Original box), one seamless with the converted C (the HD boxes), each loaded into `gb` in
// turn. The main machine is the previews' meanwhile: CONTINUE loads the resume point, NEW GAME
// powers on with the cartridge save as it was.

// START_PREP: the first time on this cartridge, what the app makes from it, shown as it happens;
// START_RA: after the Visual Options, RetroAchievements' sign-in before the game starts
// START_WARN: a new game while there is an old one; START_GO: the game's own title and menu run unseen
enum { START_PREP, START_TITLE, START_MAIN, START_VISUAL, START_RA, START_WARN, START_GO };
// the start menu's rows (VS MODE and BREEDING can't be chosen yet)
#ifdef DESKTOP
enum { ITEM_CONTINUE, ITEM_NEW, ITEM_VS, ITEM_BREED, ITEM_SETTINGS, ITEM_QUIT, START_ITEMS };
#else
enum { ITEM_CONTINUE, ITEM_NEW, ITEM_VS, ITEM_BREED, ITEM_SETTINGS, START_ITEMS };
#endif
// what START_GO goes to: the opening; the game saved in the Journal; that one, to keep it, and then the opening
enum { GO_NEW = 1, GO_JOURNAL, GO_KEEP };
static struct {
  bool on;
  int phase, sel;
  int build;                 // 0 booting, 1 entering the field, 2 settled, 3 walking; -1 no pictures
  long boot_frames, boot_at, settle;
  int tries;
  uint8_t *snap, *ma, *mb;   // the field's first frame; the original machine; the seamless one
  uint8_t *lg;               // a third machine, from power on to the title screen, for the logo
  int logo;                  // 0 none, 1 booting to it, 2 have it
  long logo_frames;          // how far the logo's machine has got (START_PREP's bar)
  Uint64 prep_done;          // when START_PREP had everything (it holds a moment, then the title)
  size_t n;
  long t;                    // frame of the walk
  int due;                   // game frames due (the main loop's count)
  char source[32];           // what CONTINUE loads, "" for nothing
  uint8_t sram[0x8000];      // the cartridge save as it was, for NEW GAME
  int go, slot;              // START_GO: GO_*; the free state slot an old game is kept in, 0 for none
  long go_frames, go_wait;
  SDL_Texture *otex;         // the original machine's picture
} start;

// the resume point, or with none the newest state slot
static void start_find_source(void) {
  start.source[0] = 0;
  Sint64 best = 0;
  for (int k = 0; k <= STATE_SLOTS && !(start.source[0] && k == 1 && !strcmp(start.source, "resume.state")); k++) {
    char name[32], path[1100];
    if (k == 0) snprintf(name, sizeof name, "resume.state");
    else snprintf(name, sizeof name, "state%d.state", k);
    path_in_data(path, sizeof path, name);
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info) || info.type != SDL_PATHTYPE_FILE) continue;
    if (k == 0 && !settings.resume) continue;
    if (!start.source[0] || info.modify_time > best) best = info.modify_time, snprintf(start.source, sizeof start.source, "%s", name);
  }
}

// Is there a game saved in the Journal (sSaveExists)?
static bool start_journal(void) { return rom_is_usa && start.sram[2] != 0; }
static bool start_can_continue(void) { return start.source[0] || start_journal(); }

// a state file: 1 in the game, 0 on the title or the game's own menu, -1 none or not a state
static int state_check(const char *name) {
  char path[1100];
  path_in_data(path, sizeof path, name);
  size_t n;
  uint8_t *buf = read_file(path, &n), *was = malloc(gb_state_size());
  int in = -1;
  if (buf && was) {
    gb_state_save(&gb, was);
    if (gb_state_load(&gb, buf, n)) in = !rom_is_usa || gb.mem[0xc88a] != 0 ? 1 : 0;
    gb_state_load(&gb, was, gb_state_size());
    gb.rom = rom;
  }
  SDL_free(buf);
  free(was);
  return in;
}

static int free_slot(void) {
  for (int k = 1; k <= STATE_SLOTS; k++) {
    char name[32], path[1100];
    snprintf(name, sizeof name, "state%d.state", k);
    path_in_data(path, sizeof path, name);
    if (!SDL_GetPathInfo(path, NULL)) return k;
  }
  return 0;
}

static bool copy_in_data(const char *from, const char *to) {
  char a[1100], b[1100];
  path_in_data(a, sizeof a, from);
  path_in_data(b, sizeof b, to);
  size_t n;
  uint8_t *buf = read_file(a, &n);
  bool ok = buf && write_file_safely(b, buf, n);
  SDL_free(buf);
  return ok;
}

// The game's logo, from its own title screen (a machine run from power on to it, the first time; then
// title_logo.rgba in the data folder, made from the player's own cartridge): every pixel not the
// screen's paper, above the copyright lines.
enum { LOGO_FRAME = 1260, LOGO_ROWS = 104 };
static uint8_t logo_rgba[FB_W * FB_H * 4];
static int logo_w, logo_h;
static bool logo_new;
static SDL_Texture *logo_tex;

static void title_logo_load(void) {
  char path[1100];
  path_in_data(path, sizeof path, "title_logo.rgba");
  size_t n;
  uint8_t *b = read_file(path, &n);
  if (b && n >= 4) {
    int w = b[0] | b[1] << 8, h = b[2] | b[3] << 8;
    if (w > 0 && h > 0 && w <= FB_W && h <= FB_H && n == 4 + (size_t)w * h * 4) {
      memcpy(logo_rgba, b + 4, (size_t)w * h * 4);
      logo_w = w, logo_h = h, logo_new = true, start.logo = 2;
    }
  }
  SDL_free(b);
}

static void title_logo_take(void) {
  static uint8_t px[FB_W * FB_H * 4];
  frame_to_rgba(gb.frame, px);
  uint32_t paper;
  memcpy(&paper, px + (2 * FB_W + 2) * 4, 4);
  int x0 = FB_W, y0 = LOGO_ROWS, x1 = -1, y1 = -1;
  for (int y = 0; y < LOGO_ROWS; y++)
    for (int x = 0; x < FB_W; x++) {
      uint32_t c;
      memcpy(&c, px + (y * FB_W + x) * 4, 4);
      if (c == paper) continue;
      if (x < x0) x0 = x;
      if (x > x1) x1 = x;
      if (y < y0) y0 = y;
      if (y > y1) y1 = y;
    }
  if (x1 < x0 || y1 < y0) { start.logo = -1; return; }
  // a margin of paper round it, then clear only the paper reached from outside (the paper inside the
  // letters' shading stays)
  x0 = x0 > 0 ? x0 - 1 : 0, y0 = y0 > 0 ? y0 - 1 : 0, x1 = x1 < FB_W - 1 ? x1 + 1 : x1, y1 = y1 < LOGO_ROWS - 1 ? y1 + 1 : y1;
  logo_w = x1 - x0 + 1, logo_h = y1 - y0 + 1;
  static uint8_t out[FB_W * FB_H];
  static int stack[FB_W * FB_H];
  memset(out, 0, sizeof out);
  int sp = 0;
  for (int y = 0; y < logo_h; y++)
    for (int x = 0; x < logo_w; x++)
      if (x == 0 || y == 0 || x == logo_w - 1 || y == logo_h - 1) stack[sp++] = y * logo_w + x;
  while (sp > 0) {
    int at = stack[--sp], x = at % logo_w, y = at / logo_w;
    if (out[at]) continue;
    uint32_t c;
    memcpy(&c, px + ((y0 + y) * FB_W + x0 + x) * 4, 4);
    if (c != paper) continue;
    out[at] = 1;
    if (x > 0) stack[sp++] = at - 1;
    if (x < logo_w - 1) stack[sp++] = at + 1;
    if (y > 0) stack[sp++] = at - logo_w;
    if (y < logo_h - 1) stack[sp++] = at + logo_w;
    if (sp > FB_W * FB_H - 4) break;
  }
  for (int y = 0; y < logo_h; y++)
    for (int x = 0; x < logo_w; x++) {
      uint8_t *o = logo_rgba + (y * logo_w + x) * 4, *i = px + ((y0 + y) * FB_W + x0 + x) * 4;
      memcpy(o, i, 4);
      o[3] = out[y * logo_w + x] ? 0 : 255;
    }
  logo_new = true;
  start.logo = 2;
  static uint8_t file[4 + FB_W * FB_H * 4];
  file[0] = (uint8_t)logo_w, file[1] = (uint8_t)(logo_w >> 8), file[2] = (uint8_t)logo_h, file[3] = (uint8_t)(logo_h >> 8);
  memcpy(file + 4, logo_rgba, (size_t)logo_w * logo_h * 4);
  char path[1100];
  path_in_data(path, sizeof path, "title_logo.rgba");
  write_file_safely(path, file, 4 + (size_t)logo_w * logo_h * 4);
}

static void start_open(void) {
  start.on = true;
  start.phase = START_TITLE;
  start_find_source();
  memcpy(start.sram, sram_last, sizeof start.sram);
  start.sel = start_can_continue() ? ITEM_CONTINUE : ITEM_NEW;
  start.n = gb_state_size();
  if (!start.snap) start.snap = malloc(start.n), start.ma = malloc(start.n), start.mb = malloc(start.n);
  start.build = rom_is_usa && start.snap && start.ma && start.mb ? 0 : -1;
  start.boot_frames = start.settle = start.t = 0;
  start.tries = 0;
  start.boot_at = 290 + (long)(SDL_GetTicksNS() / 1000 % 150);   // the party's monsters: by this frame
  if (getenv("DWM_START_BOOT")) start.boot_at = atol(getenv("DWM_START_BOOT"));   // tests: a fixed party
  rec_stop();
  hook_c_abandon();
  world_reset();
  gb_reset(&gb);
  if (!start.logo) title_logo_load();
  // nothing made from this cartridge yet: show it being made
  if (start.logo != 2 && start.build >= 0) start.phase = START_PREP, start.prep_done = 0, start.logo_frames = 0;
  if (!start.logo && start.build >= 0 && (start.lg || (start.lg = malloc(start.n)))) {
    gb_state_save(&gb, start.lg);
    start.logo = 1;
  }
  // the seamless machine runs the verified C whatever the Code setting (put back on leaving)
  if (start.build >= 0) {
    hooks_init(HOOK_ON);
    for (int i = 0; i < hook_count; i++) hooks_enable(hook_table[i].name, hook_table[i].verified);
  }
}

static void start_close(void) {
  start.on = false;
  world_reset();
  hooks_start();
}

// The walk, by where the hero is (each machine its own: the original stops at the screen's edge to
// slide): still in the middle of a screen, right to the middle of the next, still, back, still.
enum { WALK_FROM = 248, WALK_TO = 408, WALK_Y = 200, WALK_REST = 45 };
typedef struct { int phase, wait; } Walk;
static Walk walk[2];

static uint8_t start_script(Walk *k) {
  int x = gb.mem[0xff92] | gb.mem[0xff93] << 8;
  switch (k->phase) {
  case 0: case 2:
    if (++k->wait < WALK_REST) return 0;
    k->wait = 0, k->phase++;
    return k->phase == 1 ? JOY_RIGHT : JOY_LEFT;
  case 1: if (x < WALK_TO) return JOY_RIGHT; k->phase = 2; return 0;
  case 3: if (x > WALK_FROM) return JOY_LEFT; k->phase = 4; return 0;
  default: k->wait++; return 0;                       // 4: done, until the other is too
  }
}

static void start_load(uint8_t *buf) {
  gb_state_load(&gb, buf, start.n);
  gb.rom = rom;
}

static void start_go(int go) {
  start.phase = START_GO;
  start.go = go;
  start.go_frames = 0;
  start.go_wait = (long)(SDL_GetTicksNS() / 1000 % 60);   // the game's random numbers: never the same start
  rec_stop();
  hook_c_abandon();
  gb_reset(&gb);
  gb_sram_set(&gb, start.sram, gb_sram_size(&gb));
}

static void start_play(void) {
  start_close();
  gb_sram_get(&gb, sram_last);
  was_ram_enabled = gb.ram_enabled;
  ra_reset();
}

// START_GO: the game's logos, title and menu with the buttons pressed for the player, nothing shown,
// until the game itself is on (mode 1). If it doesn't get there the game starts at its own title.
static void start_go_run(void) {
  hook_active = false;
  Uint64 until = SDL_GetTicksNS() + 12000000;
  do {
    long f = start.go_frames++;
    bool menu = gb.mem[0xc88a] == 0 && gb.mem[0xc88b] == 1;       // wGameMode, wGameModeState
    gb.joy = 0;
    if (!menu) gb.joy = f % 16 < 4 ? JOY_START : 0;
    else if (gb.mem[0xc850] == 0 && f % 16 < 4) {                 // wFadeMode
      int want = start_journal() && start.go == GO_NEW ? 1 : 0;   // with no save NEW GAME is the only row
      if (gb.mem[0xc8d2] != 1) gb.joy = start.go == GO_NEW ? 0 : JOY_A;   // the Journal's summary
      else if ((gb.mem[0xc8da] & 0x7f) != want) gb.joy = JOY_DOWN;
      else if (start.go_wait <= 0) gb.joy = JOY_A;
    }
    if (menu && start.go_wait > 0) start.go_wait--;
    gb_run_frame(&gb);
    if (gb.mem[0xc88a] == 1 && gb.mem[0xc88e] == 0) {             // wGameModeChangeRequest: the change is done
      gb.joy = 0;
      if (start.go == GO_KEEP) {
        // a moment on, its picture is up: into the slot, then the new game
        for (int i = 0; i < 90; i++) gb_run_frame(&gb);
        char slot[32];
        snprintf(slot, sizeof slot, "state%d.state", start.slot);
        if (save_state(slot)) save_thumb(slot);
        start_go(GO_NEW);
      } else {
        start_play();
        if (start.go == GO_JOURNAL) note("Back at your last Journal entry", NULL);
        else if (start.slot > 0) {
          char line[64];
          snprintf(line, sizeof line, "Your old game is in state slot %d", start.slot);   // (Settings, Save states)
          note(line, NULL);
        }
      }
      return;
    }
    if (gb.hung || start.go_frames > 6000) {
      SDL_Log("start: the game's menu was not passed (go %d)", start.go);
      gb_reset(&gb);
      gb_sram_set(&gb, start.sram, gb_sram_size(&gb));
      start_play();
      return;
    }
  } while (SDL_GetTicksNS() < until);
}

// NEW GAME. An old game is kept first: its resume point (or the Journal's game) in a free state slot,
// where the panel's States page loads it, save and all; and always its files in old-games/DATE.
static void start_new_game(void) {
  int go = GO_NEW;
  start.slot = 0;
  if (start_can_continue()) {
    char dir[64], to[128], path[1100];
    SDL_Time now = 0;
    SDL_DateTime dt = {0};
    SDL_GetCurrentTime(&now);
    SDL_TimeToDateTime(now, &dt, true);
    path_in_data(path, sizeof path, "old-games");
    SDL_CreateDirectory(path);
    snprintf(dir, sizeof dir, "old-games/%04d%02d%02d-%02d%02d%02d", dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
    path_in_data(path, sizeof path, dir);
    SDL_CreateDirectory(path);
    snprintf(to, sizeof to, "%s/dwm.sav", dir);
    path_in_data(path, sizeof path, to);
    bool ok = write_file_safely(path, start.sram, gb_sram_size(&gb));
    static const char *const files[] = {"resume.state", "resume.thumb"};
    for (int i = 0; i < 2; i++) {
      path_in_data(path, sizeof path, files[i]);
      if (!SDL_GetPathInfo(path, NULL)) continue;
      snprintf(to, sizeof to, "%s/%s", dir, files[i]);
      ok = copy_in_data(files[i], to) && ok;
    }
    if (!ok) {   // no room, say: then the old game stays as it is
      note("Could not back up your old game", "The new game was not started");
      start.phase = START_MAIN;
      start.sel = ITEM_NEW;
      return;
    }
    start.slot = free_slot();
    if (start.slot && state_check("resume.state") == 1) {
      snprintf(to, sizeof to, "state%d.state", start.slot);
      if (copy_in_data("resume.state", to)) {
        snprintf(to, sizeof to, "state%d.thumb", start.slot);
        copy_in_data("resume.thumb", to);
      } else start.slot = 0;
    } else if (start.slot && start_journal()) go = GO_KEEP;
    else start.slot = 0;
  }
  start_go(go);
}

// the previews' game frames: booting to the field, then each machine a frame of the walk
static void start_run(void) {
  int frames = start.due;
  start.due = 0;
  if (start.phase == START_GO) { start_go_run(); return; }
  if (start.build < 0) return;
  if (start.build < 3) {
    hook_active = false;
    for (int i = 0; i < 60 && start.build < 3; i++) {
      gb.joy = 0;
      gb_run_frame(&gb);
      start.boot_frames++;
      if (start.build == 0 && start.boot_frames >= start.boot_at && (gb.mem[0xff40] & 0x80)) {
        // (with the LCD on: while it is off the game is unpacking its next screen, and the jump ran that on into garbage,
        // "illegal opcode at 00:87ea" at five of the 150 boot frames)
        // straight to the field (game mode 1) at map 4, the debug test party in it
        static const uint16_t a[] = {0xc88b, 0xc88c, 0xc88d, 0xc96e, 0xc970, 0xc972};
        for (size_t k = 0; k < sizeof a / sizeof a[0]; k++) gb.mem[a[k]] = 0;
        gb.mem[0xc88a] = 1, gb.mem[0xc8ab] = 1, gb.mem[0xc96c] = 1, gb.mem[0xc96d] = 4;
        gb.mem[0xc96f] = WALK_FROM & 0xff, gb.mem[0xc970] = WALK_FROM >> 8;
        gb.mem[0xc971] = WALK_Y & 0xff, gb.mem[0xc972] = WALK_Y >> 8, gb.mem[0xc88e] = 1;
        start.build = 1;
      } else if (start.build == 1 && gb.mem[0xc88a] == 1 && gb.mem[0xc88f] == 0 && gb.mem[0xc850] == 0 &&
                 gb.mem[0xc8eb] == 0) {
        if (++start.settle >= 30) {
          gb_state_save(&gb, start.snap);
          memcpy(start.ma, start.snap, start.n);
          memcpy(start.mb, start.snap, start.n);
          start.build = 3;
          start.t = 0;
        }
      }
      if (gb.hung || start.boot_frames > start.boot_at + 600) {
        // a few boot frames don't take the jump (the title mid-change): power on and try another
        if (++start.tries >= 4) { start.build = -1; break; }
        gb_reset(&gb);
        start.build = 0;
        start.boot_frames = start.settle = 0;
        start.boot_at = 290 + (start.boot_at - 290 + 37) % 150;
      }
    }
    if (start.build == 3) start_load(start.mb);
    return;
  }
  if (start.logo == 1) {
    start_load(start.lg);
    hook_active = false;
    Uint64 until = SDL_GetTicksNS() + 6000000;
    for (int i = 0; i < 200 && gb.frame_count < LOGO_FRAME && SDL_GetTicksNS() < until; i++) {
      gb.joy = 0;
      gb_run_frame(&gb);
    }
    start.logo_frames = (long)gb.frame_count;
    if (gb.frame_count >= LOGO_FRAME || gb.hung) {
      if (gb.hung) start.logo = -1;
      else title_logo_take();
      free(start.lg), start.lg = NULL;
    } else gb_state_save(&gb, start.lg);
    start_load(start.mb);
  }
  static uint8_t rgba[FB_W * FB_H * 4];
  for (int f = 0; f < frames && f < 3; f++) {
    if (start.t == 0 || (walk[0].phase == 4 && walk[1].phase == 4 && walk[0].wait >= WALK_REST && walk[1].wait >= WALK_REST) ||
        start.t > 1200) {
      start.t = 0;
      memset(walk, 0, sizeof walk);
      memcpy(start.ma, start.snap, start.n);
      memcpy(start.mb, start.snap, start.n);
      world_reset();
    }
    start.t++;
    start_load(start.ma);
    hook_active = false;
    gb.joy = start_script(&walk[0]);
    gb_run_frame(&gb);
    gb_state_save(&gb, start.ma);
    frame_to_rgba(gb.frame, rgba);
    if (start.otex) SDL_UpdateTexture(start.otex, NULL, rgba, FB_W * 4);
    start_load(start.mb);
    hook_active = hooks_mode() != HOOK_OFF;
    gb.joy = start_script(&walk[1]);
    gb.glide_armed = glide_wanted(&gb);
    hook_c_suppress(1);          // no C call parked across frames: the machine is swapped out after each
    gb_run_frame(&gb);
    hook_c_suppress(-1);
    gb.glide_armed = false;
    world_step(&gb);
    gb_state_save(&gb, start.mb);
  }
}

// text wrapped to `cols` characters a line; returns the lines drawn
static int text_wrapped(SDL_Renderer *ren, const char *t, float x, float y, float g, float pitch, int cols) {
  int lines = 0;
  while (*t) {
    while (*t == ' ') t++;
    int n = (int)strlen(t);
    if (n > cols) {
      n = cols;
      while (n > 0 && t[n] != ' ') n--;
      if (n == 0) n = cols;
    }
    char line[128];
    snprintf(line, sizeof line, "%.*s", n < 127 ? n : 127, t);
    if (ren) card_text(ren, line, x, y + lines * pitch, g, false);   // (none: only counted)
    lines++;
    t += n;
  }
  return lines;
}

static void draw_game(SDL_Renderer *ren, SDL_Texture *tex, int w, int h);

// a live picture in a box: `display` drawn as the game would be, in the box
static void start_box(SDL_Renderer *ren, SDL_Texture *tex, SDL_FRect b, int display, int out_h) {
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderFillRect(ren, &b);
  if (start.build < 3) {
    if (ensure_font(ren)) {
      float g = b.h / 14;
      SDL_SetTextureColorMod(font_tex, 150, 160, 180);
      card_text(ren, start.build < 0 ? "No picture" : "Loading", b.x + b.w / 2 - 3.5f * g, b.y + b.h / 2 - g / 2, g, false);
      SDL_SetTextureColorMod(font_tex, 255, 255, 255);
    }
    return;
  }
  int saved = settings.diorama;
  settings.diorama = display;
  SDL_Rect vp = {(int)b.x, (int)b.y, (int)b.w, (int)b.h};
  SDL_SetRenderViewport(ren, &vp);
  gl_box_x = vp.x, gl_box_y = vp.y, gl_out_h = out_h;
  draw_game(ren, display == DISPLAY_ORIGINAL ? start.otex : tex, vp.w, vp.h);
  gl_box_x = gl_box_y = gl_out_h = 0;
  SDL_SetRenderViewport(ren, NULL);
  settings.diorama = saved;
}

static bool start_active(void) { return start.on; }

// Monsters about the farm on the title: a dozen kinds picked at random, each on the open grass
// (a 16-pixel block all in the colours of the block the hero stands on), wandering a few blocks
// at a time in straight lines and resting between, in the game's own walking frames.
enum { ROAMERS = 12 };
static struct { float x, y, tx, ty; int dir, wait, species; bool flip, ok; } roam[ROAMERS];
static SDL_Texture *roam_tex[ROAMERS];
static int roam_n = -1;
static uint32_t grass[8];
static int grass_n;

static bool roam_open(const DioramaScene *v, int bx, int by) {
  if (bx < 0 || by < 0 || bx + 16 > v->w || by + 16 > v->h) return false;
  unsigned seen = 0;
  for (int y = by; y < by + 16; y++)
    for (int x = bx; x < bx + 16; x++) {
      uint32_t c = v->rgba[y * v->w + x];
      int k = 0;
      while (k < grass_n && grass[k] != c) k++;
      if (k == grass_n) return false;
      seen |= 1u << k;
    }
  return seen == (1u << grass_n) - 1;     // every grass colour in it (not a patch of plain cream cloud)
}

static void roam_start(SDL_Renderer *ren, const DioramaScene *v) {
  roam_n = 0;
  grass_n = 0;
  for (int y = WALK_Y - 8; y < WALK_Y + 8; y++)
    for (int x = WALK_FROM - 8; x < WALK_FROM + 8; x++) {
      if (x < 0 || y < 0 || x >= v->w || y >= v->h) continue;
      uint32_t c = v->rgba[y * v->w + x];
      int k = 0;
      while (k < grass_n && grass[k] != c) k++;
      if (k == grass_n && grass_n < 8) grass[grass_n++] = c;
    }
  if (!grass_n) return;
  static uint8_t frames[AVATAR_W * AVATAR_H * AVATAR_FRAMES * 4];
  for (int tries = 0; tries < 400 && roam_n < ROAMERS; tries++) {
    int bx = (int)SDL_rand(v->w / 16) * 16, by = (int)SDL_rand(v->h / 16) * 16;
    if (!roam_open(v, bx, by)) continue;
    if (abs(by + 8 - WALK_Y) < 24 && bx + 8 > WALK_FROM - 24 && bx + 8 < WALK_TO + 24) continue;   // the hero's path
    bool near = false;
    for (int k = 0; k < roam_n; k++) near |= fabsf(roam[k].x - (bx + 8)) < 32 && fabsf(roam[k].y - (by + 8)) < 32;
    if (near) continue;
    int species = 1 + (int)SDL_rand(215);
    if (!avatar_rgba(rom, rom_size, (uint8_t)species, frames)) continue;
    SDL_DestroyTexture(roam_tex[roam_n]);
    roam_tex[roam_n] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, AVATAR_W, AVATAR_H * AVATAR_FRAMES);
    if (!roam_tex[roam_n]) continue;
    SDL_UpdateTexture(roam_tex[roam_n], NULL, frames, AVATAR_W * 4);
    SDL_SetTextureBlendMode(roam_tex[roam_n], SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(roam_tex[roam_n], SDL_SCALEMODE_NEAREST);
    roam[roam_n] = (typeof(roam[0])){(float)bx + 8, (float)by + 8, (float)bx + 8, (float)by + 8, 0, (int)SDL_rand(120),
                                     species, false, true};
    roam_n++;
  }
}

// one sixtieth of a second for each
static void roam_step(const DioramaScene *v) {
  for (int k = 0; k < roam_n; k++) {
    typeof(roam[0]) *r = &roam[k];
    if (r->x == r->tx && r->y == r->ty) {
      if (r->wait > 0) { r->wait--; continue; }
      // a new leg: 1 to 3 blocks one way, every block on it open
      int d = (int)SDL_rand(4), len = 1 + (int)SDL_rand(3);
      int dx = d == 2 ? -16 : d == 3 ? 16 : 0, dy = d == 0 ? 16 : d == 1 ? -16 : 0;
      int bx = (int)r->x - 8, by = (int)r->y - 8, n = 0;
      while (n < len && roam_open(v, bx + dx * (n + 1), by + dy * (n + 1))) n++;
      if (!n) { r->wait = 20; continue; }
      r->tx = r->x + dx * n, r->ty = r->y + dy * n;
      r->dir = d == 0 ? 0 : d == 1 ? 4 : 2;
      r->flip = d == 3;
      r->wait = 40 + (int)SDL_rand(160);
    }
    float sp = 0.5f;
    if (r->x < r->tx) r->x = fminf(r->x + sp, r->tx);
    else if (r->x > r->tx) r->x = fmaxf(r->x - sp, r->tx);
    else if (r->y < r->ty) r->y = fminf(r->y + sp, r->ty);
    else if (r->y > r->ty) r->y = fmaxf(r->y - sp, r->ty);
  }
}

static void title_monsters(SDL_Renderer *ren, const DioramaScene *v, float ox, float oy, float s) {
  if (roam_n < 0) roam_start(ren, v);
  static Uint64 last;
  Uint64 now = SDL_GetTicksNS();
  int steps = last ? (int)((now - last) * 60 / 1000000000ull) : 1;
  if (steps > 0) last = now;
  if (steps > 10) steps = 10;
  while (steps-- > 0) roam_step(v);
  int beat = (int)(now / 1000000ull / 250) & 1;
  // further up the screen drawn first
  int order[ROAMERS];
  for (int k = 0; k < roam_n; k++) order[k] = k;
  for (int i = 1; i < roam_n; i++)
    for (int j = i; j > 0 && roam[order[j]].y < roam[order[j - 1]].y; j--) {
      int t = order[j];
      order[j] = order[j - 1], order[j - 1] = t;
    }
  for (int i = 0; i < roam_n; i++) {
    int k = order[i];
    if (!roam_tex[k]) continue;
    bool moving = roam[k].x != roam[k].tx || roam[k].y != roam[k].ty;
    int f = roam[k].dir + (moving ? beat : (int)(now / 1000000ull / 600) & 1);
    SDL_FRect src = {0, (float)(f * AVATAR_H), AVATAR_W, AVATAR_H};
    SDL_FRect dst = {roundf(ox + roundf(roam[k].x - 12) * s), roundf(oy + roundf(roam[k].y - 16) * s), AVATAR_W * s, AVATAR_H * s};
    SDL_RenderTextureRotated(ren, roam_tex[k], &src, &dst, 0, NULL, roam[k].flip ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE);
  }
}

static const struct { const char *name, *text; int display; } start_looks[3] = {
  {"Original Game Boy", "Play it as it was on the Game Boy and Game Boy Color, pixel-perfect, with the Super Game Boy borders if you like.",
   DISPLAY_ORIGINAL},
  {"HD Enhanced", "Widescreen HD. Continuous map, without loading.",
   DISPLAY_ENHANCED},
  {"Diorama", "The world as a little 3D model, built from the game's own pixels.",
   DISPLAY_DIORAMA},
};

// a line of a start page's window: the text on the left, its state on the right
static void page_line(SDL_Renderer *ren, SDL_FRect p, float y, float g, const char *text, const char *state, bool done) {
  ink(font_tex, done ? TH.ink : TH.quiet);
  card_text(ren, text, p.x + g * 1.5f, y, g, false);
  if (state && *state) {
    ink(font_tex, done ? TH.head : TH.quiet);
    card_text(ren, state, p.x + p.w - g * 1.5f - strlen(state) * g, y, g, false);
  }
}

#ifdef DESKTOP
#define SETTINGS_ABOUT "Every option. While you play, Esc opens them."
#else
#define SETTINGS_ABOUT "Every option, also in the field menu, under OPTN."
#endif
#define RA_ABOUT "Casual mode: save states and fast forward stay on. You can sign in or out later in Settings."

static void start_draw_page(SDL_Renderer *ren, int w, int h, float m) {
  if (settings.night_menus) SDL_SetRenderDrawColor(ren, 9, 11, 19, 255);
  else SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderFillRect(ren, NULL);
  float g1 = h / 17.0f, g2 = h / 26.0f, g3 = h / 40.0f;
  SDL_FRect p = {w * 0.12f, m + g1 * 2.0f, w * 0.76f, 0};
  SDL_SetTextureColorMod(font_tex, 255, 255, 214);
  if (start.phase == START_PREP) {
    const char *t = "Getting your cartridge ready";
    char a[96], b[96], c[96], d[96];
    int conv = 0;
    for (int i = 0; i < hook_count; i++) conv += hook_table[i].verified;
    snprintf(a, sizeof a, "%s", rom_is_usa ? "Dragon Warrior Monsters USA" : "not the USA release");
    snprintf(b, sizeof b, "%d captured", borders_ok ? SGB_BORDERS : 0);
    snprintf(c, sizeof c, "%d routines", conv);
    bool scene = start.build >= 3 || start.build < 0, logo = start.logo != 1;
    if (logo) snprintf(d, sizeof d, "%s", start.logo == 2 ? "done" : "none");
    else if (!scene) snprintf(d, sizeof d, "waiting");
    else snprintf(d, sizeof d, "working");
    g3 = h / 42.0f;
    p.w = fminf(w * 0.9f, g3 * 54), p.x = (w - p.w) / 2;
    p.h = g3 * 2.2f * 7 + g3 * 3.4f;
    p.y = fmaxf(m + g1 * 1.6f, (h - p.h) / 2);
    card_text(ren, t, w / 2.0f - strlen(t) * g2 / 2, p.y - g2 * 2.2f, g2, false);
    dq_window(ren, p, g3 / 5, g3);
    float y = p.y + g3 * 1.6f, step = g3 * 2.2f;
    page_line(ren, p, y, g3, "Cartridge", a, rom_is_usa), y += step;
    page_line(ren, p, y, g3, "Super Game Boy borders", b, borders_ok), y += step;
    page_line(ren, p, y, g3, "Converted code, matched to it", c, conv > 0), y += step;
    page_line(ren, p, y, g3, "The scene behind the title", scene ? "done" : "playing", scene), y += step;
    page_line(ren, p, y, g3, "The title logo, from the cartridge", d, logo), y += step;
    // the logo's bar
    SDL_FRect bar = {p.x + g3 * 1.5f, y + g3 * 0.2f, p.w - g3 * 3, g3 * 0.8f};
    round_rect(ren, bar, g3 * 0.4f, (SDL_FColor){TH.quiet[0] / 255.0f, TH.quiet[1] / 255.0f, TH.quiet[2] / 255.0f, 0.35f});
    float k = logo ? 1.0f : scene ? (float)start.logo_frames / LOGO_FRAME : 0;
    if (k > 0) round_rect(ren, (SDL_FRect){bar.x, bar.y, bar.w * fminf(k, 1), bar.h}, g3 * 0.4f, TH.lit);
    y += step;
    ink(font_tex, TH.quiet);
    card_text(ren, "Compilation will only need to run once,", p.x + g3 * 1.5f, y, g3, false);
    card_text(ren, "or any time a major code revision is needed.", p.x + g3 * 1.5f, y + g3 * 1.4f, g3, false);
    if (scene && logo) {
      if (!start.prep_done) start.prep_done = SDL_GetTicks();
      else if (SDL_GetTicks() - start.prep_done > 1500) start.phase = START_TITLE;
    }
    SDL_SetTextureColorMod(font_tex, 255, 255, 255);
    return;
  }
  // START_RA
  const char *t = "RetroAchievements";
  float step = touch_shown() ? fmaxf(g3 * 2.4f, 7 * tl.mm) : g3 * 2.4f;
  p.h = g3 * 2.2f * 7 + 2 * (step - g3 * 2.4f);
  p.y = fmaxf(m + g1 * 1.6f, (h - p.h) / 2);
  card_text(ren, t, w / 2.0f - strlen(t) * g2 / 2, p.y - g2 * 2.2f, g2, false);
  char user[64], msg[128], line[200];
  RaLogin st = ra_login_state(user, sizeof user, msg, sizeof msg);
  if (st == RA_LOGGED_IN) snprintf(line, sizeof line, "Signed in as %s.%s%s", user, msg[0] ? " " : "", msg);
  else if (st == RA_LOGGING_IN) snprintf(line, sizeof line, "Signing in...");
  else if (st == RA_LOGIN_FAILED) snprintf(line, sizeof line, "That did not work: %s", msg);
  else snprintf(line, sizeof line, "Sign in to earn achievements as you play.");
  const char *rows[2];
  rows[0] = st == RA_LOGGED_IN ? "Start the game" : st == RA_LOGGING_IN ? "Signing in..." : "Sign in";
  rows[1] = st == RA_LOGGED_IN ? "Sign out" : "Play without signing in";
  dq_window(ren, p, g3 / 5, g3);
  float y = p.y + g3 * 1.6f, cols = (p.w - g3 * 3) / g3;
  ink(font_tex, TH.ink);
  y += text_wrapped(ren, line, p.x + g3 * 1.5f, y, g3, g3 * 1.7f, (int)cols) * g3 * 1.7f;
  ink(font_tex, TH.quiet);
  y += text_wrapped(ren, RA_ABOUT,
                    p.x + g3 * 1.5f, y + g3 * 0.4f, g3, g3 * 1.7f, (int)cols) * g3 * 1.7f + g3 * 1.4f;
  for (int i = 0; i < 2; i++) {
    bool sel = i == start.sel, can = !(i == 0 && st == RA_LOGGING_IN);
    SDL_FRect at = {p.x + g3, y - g3 * 0.45f, p.w - 2 * g3, step - g3 * 0.5f};
    hit_add(at, i, 0);
    if (sel) round_rect(ren, at, g3 * 0.5f, TH.lit);
    ink(font_tex, can ? TH.ink : TH.quiet);
    card_text(ren, rows[i], p.x + g3 * 1.8f, at.y + (at.h - g3) / 2, g3, false);
    y += step;
  }
  SDL_SetTextureColorMod(font_tex, 255, 255, 214);
  const char *keys = keys_line("choose");
  card_text(ren, keys, w / 2.0f - strlen(keys) * g3 / 2, h - m - g3, g3, false);
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}

// The app's version for the start screen's top left: the Android package's (DwmActivity.appVersion),
// CMakeLists.txt's (the same number) in a desktop build
static const char *app_version(void) {
  static char v[32];
  if (v[0]) return v;
#ifndef __ANDROID__
  snprintf(v, sizeof v, "v%s, PC", DWM_VERSION);
#else
  JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
  jobject act = (jobject)SDL_GetAndroidActivity();
  if (env && act) {
    jclass c = (*env)->GetObjectClass(env, act);
    jmethodID m = c ? (*env)->GetStaticMethodID(env, c, "appVersion", "()Ljava/lang/String;") : NULL;
    jstring js = m ? (jstring)(*env)->CallStaticObjectMethod(env, c, m) : NULL;
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (js) {
      const char *u = (*env)->GetStringUTFChars(env, js, NULL);
      if (u) { if (u[0]) snprintf(v, sizeof v, "v%s", u); (*env)->ReleaseStringUTFChars(env, js, u); }
      (*env)->DeleteLocalRef(env, js);
    }
    if (c) (*env)->DeleteLocalRef(env, c);
    (*env)->DeleteLocalRef(env, act);
  }
#endif
  return v;
}

static void start_draw_page_or_menu(SDL_Renderer *ren, SDL_Texture *tex, int w, int h);

static bool touch_back_shown(void);
static void start_draw(SDL_Renderer *ren, SDL_Texture *tex, int w, int h) {
  start_draw_page_or_menu(ren, tex, w, h);
  if (!ensure_font(ren) || touch_back_shown()) return;
  float g = h / 54.0f;
  SDL_SetTextureColorMod(font_tex, 255, 255, 214);
  SDL_SetTextureAlphaMod(font_tex, 200);
  card_text(ren, app_version(), h * 0.02f, h * 0.02f, g, false);
  SDL_SetTextureAlphaMod(font_tex, 255);
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}

static void start_draw_page_or_menu(SDL_Renderer *ren, SDL_Texture *tex, int w, int h) {
  if (!ensure_font(ren)) return;
  if (!start.otex) {
    start.otex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, FB_W, FB_H);
    if (start.otex) SDL_SetTextureScaleMode(start.otex, SDL_SCALEMODE_NEAREST);
  }
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  float m = h * 0.04f;
  if (start.phase == START_GO) return;   // black, a moment
  if (start.phase == START_PREP || start.phase == START_RA) { start_draw_page(ren, w, h, m); return; }
  if (start.phase != START_VISUAL) {
    // the farm, all of it, in HD Enhanced: the party walking and monsters about; the logo over it
    if (start.build == 3) {
      flat_fit = true;
      start_box(ren, tex, (SDL_FRect){0, 0, (float)w, (float)h}, DISPLAY_ENHANCED, h);
      flat_fit = false;
    } else {
      SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
      SDL_RenderFillRect(ren, NULL);
    }
    float logo_bottom = h * 0.36f;
    if (logo_new && logo_w > 0) {
      SDL_DestroyTexture(logo_tex);
      logo_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, logo_w, logo_h);
      if (logo_tex) {
        SDL_UpdateTexture(logo_tex, NULL, logo_rgba, logo_w * 4);
        SDL_SetTextureBlendMode(logo_tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(logo_tex, SDL_SCALEMODE_NEAREST);
      }
      logo_new = false;
    }
    if (logo_tex) {
      float k = floorf(fminf(w * 0.6f / logo_w, h * 0.3f / logo_h));
      if (k < 1) k = 1;
      SDL_FRect d = {roundf((w - logo_w * k) / 2), roundf(h * 0.05f), logo_w * k, logo_h * k};
      SDL_RenderTexture(ren, logo_tex, NULL, &d);
      logo_bottom = d.y + d.h;
    }
    if (start.phase == START_TITLE) {
      // the prompt, blinking
      if ((SDL_GetTicks() / 600) % 3 != 2) {
        const char *t = touch_shown() ? "Tap to start" : "Press any button";
        float g = h / 20.0f, tw = strlen(t) * g, x = roundf((w - tw) / 2), y = roundf(h * 0.89f);
        dq_window(ren, (SDL_FRect){x - g, y - g * 0.7f, tw + 2 * g, g * 2.4f}, g / 8, g / 2);
        ink(font_tex, TH.ink);
        card_text(ren, t, x, y, g, false);
        SDL_SetTextureColorMod(font_tex, 255, 255, 255);
      }
      return;
    }
    bool warn = start.phase == START_WARN;
    bool finger = touch_shown();
    float g2 = h / 27.0f, g3 = h / 46.0f, row = finger ? fminf(fmaxf(g2 * 1.75f, 7 * tl.mm), h * 0.11f) : g2 * 1.75f;
    int rows = warn ? 2 : START_ITEMS, lines = warn ? 6 : finger ? 0 : 2;
    SDL_FRect p = {0, logo_bottom + h * 0.03f, 32 * g3 + 2 * g2, 0};
    p.x = roundf((w - p.w) / 2);
    p.h = g2 * 1.2f + rows * row + (warn ? g2 * 2 : 0) + g3 * 1.6f * lines + g3 * (finger ? 0.6f : 3.2f);
    if (p.y + p.h > h - m) p.y = h - m - p.h;
    dq_window(ren, p, g3 / 6, g3);
    float x = p.x + g2, y = p.y + g2;
    int cols = (int)((p.w - 2 * g2) / g3);
    if (warn) {
      ink(font_tex, TH.head);
      card_text(ren, "Start a new game?", x, y, g2, false);
      y += g2 * 1.9f;
      char t[256];
      if (start.slot) snprintf(t, sizeof t, "You have a game already. It is backed up first, in state slot %d. The first time the new game saves, it replaces your old save.", start.slot);
      else snprintf(t, sizeof t, "You have a game already. All %d state slots are full, so its backup is only a file on this device. The first time the new game saves, it replaces your old save.", STATE_SLOTS);
      ink(font_tex, TH.ink);
      text_wrapped(ren, t, x, y, g3, g3 * 1.6f, cols);
      y += g3 * 1.6f * lines + g2 * 0.4f;
    }
    static const char *const items[START_ITEMS] = {"Continue", "New game", "VS Mode", "Breeding", "Settings",
#ifdef DESKTOP
                                                    "Quit"
#endif
    };
    static const char *const answers[2] = {"No, go back", "Yes, new game"};
    for (int i = 0; i < rows; i++) {
      const char *t = warn ? answers[i] : items[i];
      bool soon = !warn && (i == ITEM_VS || i == ITEM_BREED);
      bool can = warn || (!soon && (i != ITEM_CONTINUE || start_can_continue()));
      SDL_FRect line = {x - g2 * 0.5f, y - g2 * 0.35f, p.w - g2, finger ? row * 0.94f : g2 * 1.65f};
      float ty = finger ? line.y + (line.h - g2) / 2 : y;
      if (can) hit_add(line, i, 0);
      if (i == start.sel) round_rect(ren, line, g3 * 0.6f, TH.lit);
      ink(font_tex, TH.ink);
      if (!can) SDL_SetTextureAlphaMod(font_tex, 95);   // greyed out
      card_text(ren, t, x, ty, g2, false);
      SDL_SetTextureAlphaMod(font_tex, can ? 255 : 150);
      if (soon) card_text(ren, "coming soon", x + 9.5f * g2, ty + g2 - g3, g3, false);
      SDL_SetTextureAlphaMod(font_tex, 255);
      y += row;
    }
    ink(font_tex, TH.quiet);
    if (!warn && !finger) {
      const char *about = start.sel == ITEM_NEW ? "From the opening. You choose how it looks first."
                          : start.sel == ITEM_SETTINGS ? SETTINGS_ABOUT
#ifdef DESKTOP
                          : start.sel == ITEM_QUIT ? "Close the game."
#endif
                          : !start.source[0] ? "Your last Journal entry."
                          : strcmp(start.source, "resume.state") ? "From your newest saved state." : "Back where you left off.";
      text_wrapped(ren, about, x, y + g2 * 0.2f, g3, g3 * 1.6f, cols);
    }
    if (!finger) card_text(ren, keys_line("choose"), x, p.y + p.h - g2 * 0.6f - g3, g3, false);
    SDL_SetTextureColorMod(font_tex, 255, 255, 255);
    return;
  }
  // Visual Options: a row for each, its live picture on the right
  if (settings.night_menus) SDL_SetRenderDrawColor(ren, 9, 11, 19, 255);
  else SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderFillRect(ren, NULL);
  float g1 = h / 17.0f, g2 = h / 26.0f, g3 = h / 52.0f;
  float title = g1, tl0 = m, tl1 = w - m;             // clear of BACK, which a 4:3 display has no room for beside it
  if (touch_back_shown()) {
    if (tl.back.x < w / 2.0f) tl0 = tl.back.x + tl.back.w + m;
    else tl1 = tl.back.x - m;
    title = fminf(g1, (tl1 - tl0) / 14);
  }
  card_text(ren, "Visual Options", fminf(fmaxf(w / 2.0f - 7 * title, tl0), tl1 - 14 * title), m + (g1 - title) / 2, title, false);
  float top = m + g1 * 1.8f, bottom = h - m - g3 * 3.4f;
  if (touch_back_shown()) top = fmaxf(top, tl.back.y + tl.back.h);      // (each row leaves 3% of itself above its window)
  float rh = (bottom - top) / 3;
  for (int i = 0; i < 3; i++) {
    float y = top + i * rh;
    float bh = rh * 0.76f, bw = fminf(bh * 16 / 9, w * 0.42f);
    SDL_FRect box = {w - m * 0.5f - g3 * 1.2f - bw, y + (rh - bh) / 2, bw, bh};   // inside its row's window
    bool sel = i == start.sel;
    SDL_FRect row = {m * 0.5f, y + rh * 0.03f, w - m, rh * 0.94f};
    hit_add(row, i, 0);
    if (settings.night_menus) {
      if (sel) round_rect(ren, row, g3, (SDL_FColor){1, 1, 1, 0.10f});
    } else {
      dq_window(ren, row, g3 / 6, g3);
      if (sel) round_rect(ren, grow(row, -g3 * 0.6f), g3 * 0.5f, TH.lit);
    }
    float tx = m * 1.4f, cols = (box.x - m - tx) / g3;
    if (settings.night_menus) SDL_SetTextureColorMod(font_tex, sel ? 255 : 150, sel ? 236 : 155, sel ? 150 : 170);
    else ink(font_tex, sel ? TH.ink : TH.head);
    card_text(ren, start_looks[i].name, tx, y + rh * 0.2f, g2, false);
    if (settings.night_menus) SDL_SetTextureColorMod(font_tex, sel ? 220 : 130, sel ? 225 : 135, sel ? 235 : 150);
    else ink(font_tex, sel ? TH.ink : TH.quiet);
    float ty = y + rh * 0.2f + g2 * 1.8f, tg = g3;      // (smaller where a narrow window gives it more lines than the row holds)
    while (tg > g3 * 0.6f && ty + (text_wrapped(NULL, start_looks[i].text, 0, 0, tg, 0, (int)(cols * g3 / tg)) - 1) * tg * 1.7f + tg > row.y + row.h - g3 * 0.8f) tg *= 0.95f;
    text_wrapped(ren, start_looks[i].text, tx, ty, tg, tg * 1.7f, (int)(cols * g3 / tg));
    SDL_SetTextureColorMod(font_tex, 255, 255, 255);
    start_box(ren, tex, box, start_looks[i].display, h);
    if (start_looks[i].display == DISPLAY_DIORAMA && !gl_context) {
      SDL_SetTextureColorMod(font_tex, 255, 200, 120);
      card_text(ren, "restart to see", box.x + g3, box.y + g3, g3, false);
      SDL_SetTextureColorMod(font_tex, 255, 255, 255);
    }
  }
  if (settings.night_menus) SDL_SetTextureColorMod(font_tex, 175, 185, 205);
  else SDL_SetTextureColorMod(font_tex, 255, 255, 214);
  const char *foot = "All settings can be changed at any time in the settings menu while playing.";
  bool two = strlen(foot) * g3 > w - m;               // (a narrow window: in two lines)
  if (two) {
    static const char *const part[2] = {"All settings can be changed at any time", "in the settings menu while playing."};
    for (int k = 0; k < 2; k++) card_text(ren, part[k], w / 2.0f - strlen(part[k]) * g3 / 2, h - m - g3 * (3.1f - 1.4f * k), g3, false);
  } else card_text(ren, foot, w / 2.0f - strlen(foot) * g3 / 2, h - m - g3 * 2.6f, g3, false);
  const char *keys = keys_line("start");
  card_text(ren, keys, w / 2.0f - strlen(keys) * g3 / 2, h - m - g3 * (two ? 0.2f : 1), g3, false);
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}

static int start_look_sel(void) { return settings.diorama == DISPLAY_ENHANCED ? 1 : settings.diorama == DISPLAY_DIORAMA ? 2 : 0; }

// RetroAchievements' sign-in: on Android its own page (LoginActivity: the name and password go
// straight to ra_login); on a PC desktop_pages.h's page
static void ra_open_login(void) {
#ifdef __ANDROID__
  JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
  jobject act = (jobject)SDL_GetAndroidActivity();
  if (env && act) {
    jclass c = (*env)->GetObjectClass(env, act);
    jmethodID m = c ? (*env)->GetMethodID(env, c, "openLogin", "()V") : NULL;
    if (m) (*env)->CallVoidMethod(env, act, m);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (c) (*env)->DeleteLocalRef(env, c);
    (*env)->DeleteLocalRef(env, act);
  }
#else
  login_open();
#endif
}

// a tap on the lower screen's logo: any button, where the title asks for one
static void start_tap(void) {
  if (start.on && start.phase == START_TITLE) start.phase = START_MAIN;
}

static void start_input(uint8_t pressed) {
  if (start.phase == START_PREP || start.phase == START_GO) return;   // they move on by themselves
  if (start.phase == START_TITLE) {
    if (pressed) start.phase = START_MAIN;
    return;
  }
  if (start.phase == START_MAIN) {
    if (pressed & JOY_B) { start.phase = START_TITLE; return; }
    int step = pressed & JOY_DOWN ? 1 : pressed & JOY_UP ? START_ITEMS - 1 : 0;
    if (step) do start.sel = (start.sel + step) % START_ITEMS;
      while (start.sel == ITEM_VS || start.sel == ITEM_BREED || (start.sel == ITEM_CONTINUE && !start_can_continue()));
    if (!(pressed & (JOY_A | JOY_START))) return;
    if (start.sel == ITEM_CONTINUE) {
      if (!start_can_continue()) return;
      // a place left on the game's own menu is no place: the Journal's game then
      if (start_journal() && (!start.source[0] || state_check(start.source) != 1)) { start_go(GO_JOURNAL); return; }
      char src[32];
      snprintf(src, sizeof src, "%s", start.source);
      start_close();
      if (load_state(src)) note(strcmp(src, "resume.state") ? "Loaded your newest saved state" : "Back where you left off", NULL);
    } else if (start.sel == ITEM_NEW) {
      if (start_can_continue()) {
        start.phase = START_WARN;
        start.sel = 0;
        start.slot = free_slot();
      } else {
        start.phase = START_VISUAL;
        start.sel = start_look_sel();
      }
    } else if (start.sel == ITEM_SETTINGS) {
      spage.on = true;
      spage.sel = 0;
    }
#ifdef DESKTOP
    else if (start.sel == ITEM_QUIT) quit_asked = true;
#endif
    return;
  }
  if (start.phase == START_WARN) {
    if (pressed & (JOY_UP | JOY_DOWN)) start.sel ^= 1;
    if ((pressed & JOY_B) || ((pressed & (JOY_A | JOY_START)) && start.sel == 0)) { start.phase = START_MAIN; start.sel = ITEM_NEW; return; }
    if (pressed & (JOY_A | JOY_START)) start.phase = START_VISUAL, start.sel = start_look_sel();
    return;
  }
  if (start.phase == START_RA) {
    char user[64], msg[128];
    RaLogin st = ra_login_state(user, sizeof user, msg, sizeof msg);
    if (pressed & (JOY_UP | JOY_DOWN)) start.sel ^= 1;
    if (pressed & JOY_B) { start.phase = START_VISUAL; start.sel = start_look_sel(); return; }
    if (!(pressed & (JOY_A | JOY_START))) return;
    if (start.sel == 1) {
      if (st == RA_LOGGED_IN) ra_logout();
      else start_new_game();
    } else if (st == RA_LOGGED_IN) start_new_game();
    else if (st != RA_LOGGING_IN) ra_open_login();
    return;
  }
  if (pressed & JOY_UP) start.sel = (start.sel + 2) % 3;
  if (pressed & JOY_DOWN) start.sel = (start.sel + 1) % 3;
  if (pressed & JOY_B) { start.phase = START_MAIN; start.sel = ITEM_NEW; return; }
  if (pressed & (JOY_A | JOY_START)) {
    int d = start_looks[start.sel].display;
    if (settings.diorama != d) set_display(d);
    // then RetroAchievements, before the game starts
    start.phase = START_RA;
    start.sel = 0;
  }
}

#include "app/controls_page.h"

// the buttons' names for the lower screen's texts (nativeSettings), made here on the main thread
static char hints_shared[256];
static void controls_hints(void) {
  static int turn;
  if (turn++ % 30) return;
  char t[256];
  int n = snprintf(t, sizeof t, "minimap=%d\n", minimap_on());
  static const int acts[] = {ACT_RW, ACT_FF, ACT_AUTO, ACT_TEXT, ACT_TURBO, ACT_FLAG, ACT_SELECT, ACT_MENU, ACT_A, ACT_B};
  for (size_t i = 0; i < sizeof acts / sizeof acts[0]; i++) n += snprintf(t + n, sizeof t - (size_t)n, "b_%s=%s\n", act_keys[acts[i]], act_button(acts[i]));
  if (!share_lock) return;
  SDL_LockMutex(share_lock);
  memcpy(hints_shared, t, sizeof t);
  SDL_UnlockMutex(share_lock);
}

// the game's picture for the display in settings.diorama, filling w by h (the window, or a box of the
// start screen with the renderer's viewport on it)
static void draw_game(SDL_Renderer *ren, SDL_Texture *tex, int w, int h) {
  {
    diorama_ui_style = settings.menus != MENUS_GAME;
  // the game's place without a border, for Diorama's flat parts
    float s = (float)w / FB_W < (float)h / FB_H ? (float)w / FB_W : (float)h / FB_H;
    if (settings.integer_scale && s >= 1) s = (float)(int)s;
    SDL_FRect game = {(w - FB_W * s) / 2, (h - FB_H * s) / 2, FB_W * s, FB_H * s};
    game_rect = game;
    diorama_shown = present_diorama(ren, w, h, &game);
    scene_drawn = diorama_shown || present_flat(ren, w, h, &game);
    if (scene_drawn) return;
  }
  game_picture(tex);
  SDL_Texture *border = current_border(ren);
  // with a border the picture is the SGB's 256x224 screen, the game at (48, 40) inside it
  int pw = border ? SGB_W : FB_W, ph = border ? SGB_H : FB_H;
  float s = (float)w / pw < (float)h / ph ? (float)w / pw : (float)h / ph;
  if (settings.integer_scale && s >= 1) s = (float)(int)s;
  float ox = (w - pw * s) / 2, oy = (h - ph * s) / 2;
  picture_rect = (SDL_FRect){ox, oy, pw * s, ph * s};
  if (border) {
    // the border's colour 0 shows the backdrop: the game's own background colour 0
    uint8_t c[3];
    gbc_colour((uint16_t)(gb.bg_pal[0] | gb.bg_pal[1] << 8), c);
    SDL_SetRenderDrawColor(ren, c[0], c[1], c[2], 255);
    SDL_FRect back = {ox, oy, pw * s, ph * s};
    SDL_RenderFillRect(ren, &back);
    SDL_SetTextureScaleMode(border, settings.smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    SDL_RenderTexture(ren, border, NULL, &back);
    ox += SGB_GAME_X * s;
    oy += SGB_GAME_Y * s;
  }
  SDL_FRect dst = {ox, oy, FB_W * s, FB_H * s};
  game_rect = dst;
  bool drawn = settings.filter == FILTER_LCD ? draw_lcd(ren, tex, &dst, s)
               : settings.filter == FILTER_GBC_SCREEN ? draw_lcd_real(ren, tex, &dst, s) : false;
  if (!drawn) {
    SDL_SetTextureScaleMode(tex, settings.smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    SDL_RenderTexture(ren, tex, NULL, &dst);
  }
}

// --flicker FILE: a line of FILE a picture (what the scene did), and in FILE.bin per picture 32 x 18
// patches of the picture (mean and brightest, a byte each: luma) and 32 x 18 of the Game Boy's own
static void flicker_log(SDL_Renderer *ren) {
  enum { GX = 32, GY = 18 };
  static FILE *txt, *bin;
  if (!txt) {
    char p[1100];
    snprintf(p, sizeof p, "%s.bin", flicker_path);
    txt = fopen(flicker_path, "w"), bin = fopen(p, "wb");
    if (!txt || !bin) { fprintf(stderr, "dwm-thor: could not write %s\n", flicker_path); shot_failed = shot_done = true; return; }
    fprintf(txt, "game time shown mean max bloom over nan px pz fx fz fade heights colours map floor flags screen battle\n");
    diorama_gl_probe.on = true;
  }
  SDL_Surface *s = SDL_RenderReadPixels(ren, NULL);
  SDL_Surface *c = s ? SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGB24) : NULL;
  if (!c) { SDL_DestroySurface(s); return; }
  static float mean[GX * GY];
  uint8_t top[GX * GY] = {0};
  long n[GX * GY] = {0};
  double sum[GX * GY] = {0}, all = 0;
  int max = 0;
  for (int y = 0; y < c->h; y++) {
    const uint8_t *q = (const uint8_t *)c->pixels + (size_t)y * c->pitch;
    int gy = y * GY / c->h;
    for (int x = 0; x < c->w; x++, q += 3) {
      int l = (q[0] * 77 + q[1] * 150 + q[2] * 29) >> 8, k = gy * GX + x * GX / c->w;
      sum[k] += l, n[k]++;
      if (l > top[k]) top[k] = (uint8_t)l;
    }
  }
  for (int k = 0; k < GX * GY; k++) {
    mean[k] = (float)(sum[k] / (double)(n[k] ? n[k] : 1)), all += mean[k];
    if (top[k] > max) max = top[k];
  }
  static float gbm[GX * GY];
  static uint8_t rgba[FB_W * FB_H * 4];
  frame_to_rgba(gb.frame, rgba);
  for (int k = 0; k < GX * GY; k++) {
    double t = 0;
    for (int y = 0; y < 8; y++)
      for (int x = 0; x < 5; x++) { const uint8_t *q = &rgba[((k / GX * 8 + y) * FB_W + k % GX * 5 + x) * 4]; t += q[0] * 77 + q[1] * 150 + q[2] * 29; }
    gbm[k] = (float)(t / 40 / 256);
  }
  fwrite(mean, sizeof mean, 1, bin), fwrite(top, sizeof top, 1, bin), fwrite(gbm, sizeof gbm, 1, bin);
  const DioramaScene *v = diorama_scene;
  fprintf(txt, "%ld %.4f %d %.3f %d %.1f %d %d %.3f %.3f %.3f %.3f %.3f %u %u %02x %d %02x %d %.2f\n", test_frames, (double)now_ns() / 1e9, diorama_shown,
          all / (GX * GY), max, diorama_gl_probe.bloom, diorama_gl_probe.over, diorama_gl_probe.nan, v ? v->player_x : 0, v ? v->player_z : 0, v ? v->focus_x : 0,
          v ? v->focus_z : 0, v ? v->fade : 0, v ? v->heights_version : 0, v ? v->colours_version : 0, gb.mem[0xc968], gb.mem[0xc969], gb.mem[0xc8eb],
          gb.mem[0xc925], v ? v->battle : 0);
  SDL_DestroySurface(c);
  SDL_DestroySurface(s);
}

// called about once a second: ten of them under 50 pictures in Diorama, and the player is told, once each, of Light detail, or with that
// on of the lighter display (whoever saw the note of 0.3.1, which knew only the display, is told of Light too)
static void slow_note(double fps) {
  static int slow;
  int which = settings.detail == DIORAMA_LIGHT ? SLOW_ENHANCED : SLOW_LIGHT;
  if (settings.slow_told & which || settings.diorama != DISPLAY_DIORAMA || !diorama_shown || start.on || menus_up() || ff_halves() || (test_run && !SDL_getenv("DWM_SLOW_TEST"))) { slow = 0; return; }
  slow = fps < 50 ? slow + 1 : 0;
  if (slow < 10) return;
  settings.slow_told |= which;
  slow = 0;
  save_settings();
  note_on_screen("Diorama is slow on this device.", which == SLOW_LIGHT ? "Settings, Diorama detail: try Light." : "Settings, Display: HD Enhanced runs faster.");
  note_until += 4000;
}

static void present(SDL_Renderer *ren, SDL_Texture *tex, double fps) {
  pictures++;
  if (start.on) start_run();
  game_tex = tex, game_tex_stale = true;      // (made when drawn: game_picture)
  SDL_SetTextureScaleMode(tex, settings.smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
  int w, h;
  SDL_GetCurrentRenderOutputSize(ren, &w, &h);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderClear(ren);
  diorama_ui_style = settings.menus != MENUS_GAME;
  diorama_ui_light = settings.night_menus;
  hit_clear();
  touch_ui = false;
  if (touch_there) touch_layout(w, h);        // (off too: SETTINGS goes by its millimetres)
  if (start.on) start_draw(ren, tex, w, h);
  else {
    cards_drawn = false, cards_at = strip_shown = talk_small = (SDL_FRect){0}, win_seen_n = 0;
    touch_ui = touch_shown() && !flag.on;
    draw_game(ren, tex, w, h);
    if (!flag.on && !menus_up()) overlays_draw(ren, w, h);
    win_report(w, h);
    if (diorama_shown) {
      if (flag.capture[0]) {
        flag.captured = read_to_png(ren, flag.capture);
        flag.capture[0] = 0;
      }
      if (flag.on) flag_draw(ren, w, h);
    }
  }
  if (!edit_up()) settings_page_draw(ren, w, h), pages_draw(ren, w, h);   // (the layout editor has the display to itself)
  touch_draw(ren);
  if (touch_ui && cards_at.w > 0 && tl.menu.y < cards_at.y + cards_at.h) cards_at.h = fmaxf(cards_at.h, tl.menu.y + tl.menu.h - cards_at.y);   // (a note clear of MENU beside them too)
  if (SDL_GetTicks() < note_until) draw_text_box(ren, w, h, note_text[0], note_text[1]);
  if (settings.show_fps && !start.on) {   // (the start screen runs no game frames of its own)
    char t[32];
    snprintf(t, sizeof t, "%.1f", fps);
    SDL_SetRenderScale(ren, 2, 2);
    SDL_SetRenderDrawColor(ren, 255, 255, 0, 255);
    SDL_RenderDebugText(ren, 4, 4, t);
    SDL_SetRenderScale(ren, 1, 1);
  }
  if (shot_every > 0) {
    static long n;
    if (++n % shot_every == 0) {
      char p[1100];
      snprintf(p, sizeof p, "%s_%05ld.png", shot_every_prefix, n);
      read_to_png(ren, p);
      // DWM_SHOT_GB=1: the Game Boy's own picture beside it, to compare frame by frame
      static int gb_too = -1;
      if (gb_too < 0) gb_too = getenv("DWM_SHOT_GB") != NULL;
      if (gb_too) {
        static uint8_t rgba[FB_W * FB_H * 4], rgb[FB_W * FB_H * 3];
        frame_to_rgba(gb.frame, rgba);
        for (int i = 0; i < FB_W * FB_H; i++) memcpy(rgb + i * 3, rgba + i * 4, 3);
        snprintf(p, sizeof p, "%s_%05ld_gb.png", shot_every_prefix, n);
        png_write_rgb(p, rgb, FB_W, FB_H);
      }
    }
  }
  if (flicker_path) flicker_log(ren);
  if (shot_path && !shot_done && ++shown_frames >= shot_frame) save_shot(ren);
  SDL_RenderPresent(ren);
}

// --- RetroAchievements pop-ups ---------------------------------------------------------------------

static void take_toasts(void) {
  RaToast t;
  while (ra_take_toast(&t)) {
    char line[128];
    if (t.kind == RA_TOAST_UNLOCK) snprintf(line, sizeof line, "Achievement: %s (%u)", t.title, t.points);
    else snprintf(line, sizeof line, "%s", t.title);
    note_on_screen(line, t.text);   // the panel gets the full toast below
    SDL_LockMutex(share_lock);
    if (panel_toast_count < RA_TOAST_LINES) {
      char *o = panel_toasts[panel_toast_count++];
      snprintf(o, 400, "%d\t%u\t%s\t%s\t%s", (int)t.kind, t.points, t.title, t.text, t.badge);
    }
    SDL_UnlockMutex(share_lock);
  }
}

// --- start-up --------------------------------------------------------------------------------------

static bool load_rom(const char *path, char *err, size_t err_size) {
  size_t n;
  uint8_t *data = read_file(path, &n);
  if (!data) { snprintf(err, err_size, "No ROM at %s", path); return false; }
  gb_init(&gb);
  if (!gb_load_rom(&gb, data, n)) { snprintf(err, err_size, "That file is not a Game Boy ROM this app runs"); SDL_free(data); return false; }
  rom = data;
  rom_size = n;
  ra_md5_hex(rom, rom_size, rom_md5);
  rom_is_usa = !strcmp(rom_md5, DWM_USA_MD5);
  return true;
}

static void find_data_dir(const char *given) {
  if (given) {
    snprintf(data_dir, sizeof data_dir, "%s", given);
  } else {
#ifdef __ANDROID__
    const char *p = SDL_GetAndroidInternalStoragePath();
    snprintf(data_dir, sizeof data_dir, "%s", p ? p : ".");
#else
    char *p = SDL_GetPrefPath("DWM-Thor", "dwm");
    snprintf(data_dir, sizeof data_dir, "%s", p ? p : ".");
    SDL_free(p);
#endif
  }
  size_t n = strlen(data_dir);
  if (n && data_dir[n - 1] != '/' && data_dir[n - 1] != '\\' && n + 1 < sizeof data_dir) strcat(data_dir, "/");
  SDL_CreateDirectory(data_dir);
}

// a test run (12-22): a command line with one of the test switches. Its errors go to stderr with exit code 1,
// never to a box; and with --shot or --shot-every no window is ever seen. The switches are looked for
// before anything else is read, so an error in an earlier argument is one too
static bool test_shots;

static void find_test_switches(int argc, char **argv) {
  static const char *const names[] = {"--shot", "--shot-every", "--replay", "--flicker", "--pace", "--press", "--command", "--poke", "--flag-test",
                                      "--key", "--text", "--mouse", "--touch", "--finger", "--pick", "--pad", "--pad-press", "--pad-off", "--watch"};
  for (int i = 1; i < argc; i++)
    for (int k = 0; k < (int)(sizeof names / sizeof names[0]); k++)
      if (!strcmp(argv[i], names[k])) test_run = true, test_shots |= k < 5 || !strcmp(names[k], "--pick");
}

static SDL_AssertState SDLCALL assert_to_stderr(const SDL_AssertData *d, void *user) {
  (void)user;
  fprintf(stderr, "dwm-thor: SDL assertion: %s (%s:%d)\n", d->condition, d->filename, d->linenum);
  fflush(stderr);
  _Exit(1);
}

#ifdef _WIN32
__declspec(dllimport) unsigned __stdcall SetErrorMode(unsigned mode);
#endif

// the other boxes a test run could bring up: SDL's assertions, Windows' own for a crash
static void no_boxes(void) {
  SDL_SetAssertionHandler(assert_to_stderr, NULL);
#ifdef _WIN32
  SetErrorMode(0x0001 | 0x0002 | 0x8000);   // SEM_FAILCRITICALERRORS, SEM_NOGPFAULTERRORBOX, SEM_NOOPENFILEERRORBOX
  _set_error_mode(_OUT_TO_STDERR);
#endif
}

static void fatal(SDL_Window *win, const char *msg) {
  if (test_run || hidden) { fprintf(stderr, "dwm-thor: %s\n", msg); fflush(stderr); return; }
  SDL_Log("%s", msg);
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Dragon Warrior Monsters", msg, win);
}

int main(int argc, char **argv) {
  const char *rom_arg = NULL, *data_arg = NULL, *import_sav = NULL, *ra_user = NULL, *ra_pass = NULL;
  int hooks_arg = -1, diorama_arg = -1, win_w = FB_W * 5, win_h = FB_H * 5;
  bool sized = false;
  bool no_resume = false, start_arg = false, asks = false;   // (asks: a test of the first run, --pick)
  const char *state_arg = NULL;
  char rom_path[1100], err[1200] = "";   // (err: the first thing wrong with the arguments, in a test run)
#ifdef _WIN32
  int update_code = 0;
  if (update_first(&argc, argv, &update_code)) return update_code;
#endif
  find_test_switches(argc, argv);
  for (int i = 1; i < argc; i++) hidden |= !strcmp(argv[i], "--hidden");
  if (hidden) test_run = test_shots = false;
  if (test_run || hidden) no_boxes();
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
    if (!strcmp(a, "--data") && v) { data_arg = v; i++; }
    else if (!strcmp(a, "--hooks") && v) {
      hooks_arg = !strcmp(v, "on") ? HOOK_ON : !strcmp(v, "all") ? HOOKS_ALL_C : !strcmp(v, "shadow") ? HOOK_SHADOW : HOOK_OFF; i++;
    }
    else if (!strcmp(a, "--import-sav") && v) { import_sav = v; i++; }
    else if (!strcmp(a, "--no-resume")) no_resume = true;
    else if (!strcmp(a, "--start-screen")) start_arg = true;   // the start screen even with --no-resume (tests)
    else if (!strcmp(a, "--state") && v) { state_arg = v; i++; }
    else if (!strcmp(a, "--size") && v) { sscanf(v, "%dx%d", &win_w, &win_h); sized = true; i++; }
    else if (!strcmp(a, "--diorama")) diorama_arg = DISPLAY_DIORAMA;
    else if (!strcmp(a, "--enhanced")) diorama_arg = DISPLAY_ENHANCED;
    else if (!strcmp(a, "--press") && v && test_presses < 64) {
      // test runs: FRAME:BUTTONS[:HOLD] (a+b, start, ...), counted in game frames from the start
      char buf[96], *p1, *p2;
      snprintf(buf, sizeof buf, "%s", v);
      if ((p1 = strchr(buf, ':'))) {
        *p1++ = 0;
        if ((p2 = strchr(p1, ':'))) *p2++ = 0;
        static const char *const names[8] = {"a", "b", "select", "start", "right", "left", "up", "down"};
        uint8_t b = 0;
        for (char *t = strtok(p1, "+"); t; t = strtok(NULL, "+"))
          for (int k = 0; k < 8; k++)
            if (!strcmp(t, names[k])) b |= (uint8_t)(1 << k);
        test_press[test_presses].frame = atol(buf), test_press[test_presses].buttons = b;
        test_press[test_presses++].hold = p2 ? atol(p2) : 6;
        if (!b && !err[0]) snprintf(err, sizeof err, "--press %s: no such button", v);
      } else if (!err[0]) snprintf(err, sizeof err, "--press %s: not FRAME:BUTTONS[:HOLD]", v);
      i++;
    }
    else if (!strcmp(a, "--poke") && v && test_pokes < 256) {
      // test runs: FRAME:ADDR=VAL (hex address and value), written to work RAM before that game frame
      long fr;
      unsigned ad, va;
      if (sscanf(v, "%ld:%x=%x", &fr, &ad, &va) == 3)
        test_poke[test_pokes].frame = fr, test_poke[test_pokes].addr = (uint16_t)ad, test_poke[test_pokes++].val = (uint8_t)va;
      else if (!err[0]) snprintf(err, sizeof err, "--poke %s: not FRAME:ADDR=VAL", v);
      i++;
    }
    else if (!strcmp(a, "--command") && v && strchr(v, ':') && test_cmds < 16) {
      test_cmd[test_cmds].frame = atol(v), test_cmd[test_cmds++].cmd = atoi(strchr(v, ':') + 1);
      i++;
    }
    else if (!strcmp(a, "--flag-test") && v) { flag_test = atol(v); i++; }
    else if (!strcmp(a, "--watch-max") && v) { watch.max = atol(v); i++; }   // (before --watch or after it)
    else if (!strcmp(a, "--watch") && v) {                                   // a scripted scene from start to end (watch.h)
      if (!watch_open(v) && !err[0]) snprintf(err, sizeof err, "--watch %s: not LOG:GROUP:SCRIPT:OPTIONS", v);
      i++;
    }
    else if (!strcmp(a, "--shot-every") && v) { shot_every = atol(v); shot_every_prefix = strchr(v, ':') ? strchr(v, ':') + 1 : v; i++; }
    else if (!strcmp(a, "--replay") && v) { replay_name = v; i++; }
    else if (!strcmp(a, "--skip") && v) { replay_skip = atol(v); i++; }
    else if (!strcmp(a, "--flicker") && v) { flicker_path = v; i++; }
    else if (!strcmp(a, "--pace") && v) {
      pace_hz = atof(v), pace_real = strstr(v, ":real") != NULL;
      if ((pace_hz < 20 || pace_hz > 1000) && !err[0]) snprintf(err, sizeof err, "--pace %s: not HZ[:real]", v);
      i++;
    }
#ifdef DESKTOP
    else if ((!strcmp(a, "--key") || !strcmp(a, "--text") || !strcmp(a, "--mouse")) && v) {
      if (!test_event_arg(a, v) && !err[0]) snprintf(err, sizeof err, "%s %s: not understood", a, v);
      i++;
    }
    else if (!strcmp(a, "--touch") && v) {
      touch_there = true;
      if ((sscanf(v, "%f:%d,%d,%d,%d", &touch_test_mm, &touch_test_cut[0], &touch_test_cut[1], &touch_test_cut[2], &touch_test_cut[3]) < 1 || touch_test_mm <= 0) && !err[0])
        snprintf(err, sizeof err, "--touch %s: not PIXELS_A_MM[:L,T,R,B]", v);
      i++;
    }
    else if (!strcmp(a, "--finger") && v) {
      if (!test_finger_arg(v) && !err[0]) snprintf(err, sizeof err, "--finger %s: not FRAME:FINGER:X:Y[:HOLD[:X2:Y2]]", v);
      i++;
    }
    else if ((!strcmp(a, "--pad") || !strcmp(a, "--pad-press") || !strcmp(a, "--pad-off")) && v) {
      if (!test_pad_arg(a, v) && !err[0]) snprintf(err, sizeof err, "%s %s: not understood", a, v);
      i++;
    }
    else if (!strcmp(a, "--pick") && v) { if (test_picks < 8) test_pick[test_picks++] = v; i++; }
#endif
    else if (!strcmp(a, "--turbo")) turbo_arg = true;
    else if (!strcmp(a, "--shot") && v) { shot_frame = atol(v); shot_path = strchr(v, ':') ? strchr(v, ':') + 1 : v; i++; }
    else if (!strcmp(a, "--ra-login") && i + 2 < argc) { ra_user = argv[i + 1]; ra_pass = argv[i + 2]; i += 2; }
    else if (test_run && a[0] == '-') {
      if (!err[0])
        snprintf(err, sizeof err, !strcmp(a, "--press") && v ? "%s: more than 64 of them" : !strcmp(a, "--poke") && v ? "%s: more than 256 of them"
                                  : "%s: no such switch, or nothing after it", a);
      if (v && (!strcmp(a, "--press") || !strcmp(a, "--poke"))) i++;
    }
    else if (a[0] != '-') rom_arg = a;
  }
#ifdef DESKTOP
  asks = test_picks > 0;
#endif
  if (test_run) {
    // everything that can be wrong is looked at here, before SDL opens anything
    if (!err[0] && shot_path && (shot_frame < 0 || shot_path[-1] != ':' || !shot_path[0])) snprintf(err, sizeof err, "--shot: not FRAME:PATH");
    if (!err[0] && shot_every_prefix && (shot_every < 1 || shot_every_prefix[-1] != ':' || !shot_every_prefix[0]))
      snprintf(err, sizeof err, "--shot-every: not N:PREFIX");
    if (!err[0] && (win_w < 1 || win_h < 1)) snprintf(err, sizeof err, "--size: not WxH");
    static char replay_state[1100];
    if (replay_name) {
      snprintf(replay_state, sizeof replay_state, "%s.inputs", replay_name);
      size_t n = 0;
      replay_rec = read_file(replay_state, &n);
      if (!err[0] && (!replay_rec || n < REC_HEADER || memcmp(replay_rec, REC_MAGIC, 8))) snprintf(err, sizeof err, "Not a recording: %s", replay_state);
      replay_frames = ((long)n - REC_HEADER) / 2;
      snprintf(replay_state, sizeof replay_state, "%s.state", replay_name);
      state_arg = replay_state;
    }
    const char *const files[2] = {state_arg, import_sav};
    for (int k = 0; k < 2; k++) {
      FILE *f = files[k] && !err[0] ? fopen(files[k], "rb") : NULL;
      if (f) fclose(f);
      else if (files[k] && !err[0]) snprintf(err, sizeof err, "No %s at %s", k ? "save" : "state", files[k]);
    }
    if (!err[0] && !asks) {
      if (rom_arg) snprintf(rom_path, sizeof rom_path, "%s", rom_arg);
      else find_data_dir(data_arg), path_in_data(rom_path, sizeof rom_path, "dwm.gbc");
      load_rom(rom_path, err, sizeof err);
    }
    if (err[0]) { fatal(NULL, err); return 1; }
  }

  SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
  // a test run (--shot, --shot-every) makes no sound: it plays the game far too fast, unseen
  if (test_shots || hidden) SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
  if (test_shots || hidden) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   // (a hidden window is never in front)
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
    snprintf(err, sizeof err, "The game could not start: %s", SDL_GetError());
    fatal(NULL, err);
    return 1;
  }
  share_lock = SDL_CreateMutex();
  find_data_dir(data_arg);
#ifdef DESKTOP
  if (!test_run && already_open()) { fatal(NULL, "The game is already open. Look for its window on the taskbar."); SDL_Quit(); return 0; }
  only_virtual = test_run || hidden;
#endif
  load_settings();
  keep_old_reports();
#ifndef __ANDROID__
  if (SDL_getenv("DWM_PAGE_LIST")) {
    static char list[8192];
    page_list(list, sizeof list);
    SDL_SaveFile(SDL_getenv("DWM_PAGE_LIST"), list, strlen(list));
  }
#endif
#ifdef _WIN32
  update_open(data_dir);
#endif
  if (hooks_arg >= 0) settings.hooks = hooks_arg;
  if (diorama_arg >= 0) settings.diorama = diorama_arg;
  if (test_shots) settings.record_play = false;

  bool start_wanted = start_arg || (settings.start_screen && !state_arg && !no_resume);
  // Diorama draws with GL in the renderer's own context. On Android SDL's renderer is OpenGL ES
  // anyway: ask for ES 3.0, so Diorama can be switched on from the panel at any time. On a desktop
  // the OpenGL renderer is asked for only when Diorama is on at launch.
#ifdef __ANDROID__
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  const char *gl_driver = "opengles2";
#else
  const char *gl_driver = settings.diorama == DISPLAY_DIORAMA || start_wanted || !test_run ? "opengl" : NULL;   // (Diorama can be switched on at any time)
  if (!sized && !test_run) window_first(), win_w = settings.win_w, win_h = settings.win_h;
#endif
  // test pictures (--shot, --shot-every) in a hidden window: nothing comes up over the desktop or
  // takes the keyboard while they run
  SDL_Window *win = SDL_CreateWindow("Dragon Warrior Monsters", win_w, win_h,
                                     SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY
                                     | (test_shots || hidden ? SDL_WINDOW_HIDDEN : 0)
#ifdef __ANDROID__
                                     | SDL_WINDOW_FULLSCREEN      // no status bar over the game
#endif
                                     );
  if (!win) {
    snprintf(err, sizeof err, "The game could not open its window: %s", SDL_GetError());
    fatal(NULL, err);
    return 1;
  }
  SDL_Renderer *ren = gl_driver ? SDL_CreateRenderer(win, gl_driver) : NULL;
  if (!ren) {
    if (gl_driver) SDL_Log("no GL renderer for Diorama: %s", SDL_GetError());
    SDL_GL_ResetAttributes();
    ren = SDL_CreateRenderer(win, NULL);
  }
  if (!ren) {
    snprintf(err, sizeof err, "The game could not draw on this graphics card: %s", SDL_GetError());
    fatal(win, err);
    return 1;
  }
  app_win = win, app_ren = ren;
#ifdef DESKTOP
  test_pads_add();
  if (!sized && !test_run) window_place();
  if (settings.full_screen) full_screen_set(true);
#endif
  {
    const char *name = SDL_GetRendererName(ren);
    if (name && (!strcmp(name, "opengl") || !strcmp(name, "opengles2"))) gl_context = SDL_GL_GetCurrentContext();
  }
  SDL_SetRenderVSync(ren, 1);
  SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, FB_W, FB_H);

  if (rom_arg) snprintf(rom_path, sizeof rom_path, "%s", rom_arg);
  else path_in_data(rom_path, sizeof rom_path, "dwm.gbc");
#ifdef DESKTOP
  // no command line: the ROM in the data folder, else where the player said it is, else ask
  if (!test_run || asks) {
    bool have = !asks && file_there(rom_path);
    char why[300] = "";
    if (rom_arg && !have) rom_right(rom_arg, why, sizeof why);
    if (!have && !rom_arg && rom_remembered(rom_path, sizeof rom_path)) have = rom_right(rom_path, why, sizeof why);
    if (!have && !rom_ask(win, ren, rom_path, sizeof rom_path, why)) { SDL_Quit(); return asks ? 3 : 0; }
    if (asks && !load_rom(rom_path, err, sizeof err)) { fatal(win, err); SDL_Quit(); return 1; }
  }
#endif
  if (!test_run && !asks && !load_rom(rom_path, err, sizeof err)) {   // (a test run has it already)
    fatal(win, err);
    SDL_Quit();
    return 1;
  }
  load_borders();
  gb_reset(&gb);
  // rewind: a snapshot every few frames, up to 48 MB of differences (about a minute of play)
  // kept only while rewind is on a button (rewind_mapped)
  uint8_t *rewind_buf = malloc(gb_state_size());
  int rewind_tick = 0;

  // the battery save: an imported one replaces it
  char sav_path[1100];
  path_in_data(sav_path, sizeof sav_path, "dwm.sav");
  if (import_sav) {
    size_t n;
    uint8_t *s = read_file(import_sav, &n);
    if (s) { write_file_safely(sav_path, s, n); SDL_free(s); }
  }
  {
    size_t n;
    uint8_t *s = read_file(sav_path, &n);
    if (s) { gb_sram_set(&gb, s, n); SDL_free(s); }
    gb_sram_get(&gb, sram_last);
  }
  if (state_arg) {
    size_t n;
    uint8_t *s = read_file(state_arg, &n);
    bool ok = s && apply_state(s, n, true);
    SDL_free(s);
    if (!ok && test_run) {
      snprintf(err, sizeof err, "Not a state this app loads: %s", state_arg);
      fatal(win, err);
      SDL_Quit();
      return 1;
    }
    if (!ok) note("Could not load", state_arg);
  } else if (!start_wanted && settings.resume && !no_resume && load_state("resume.state")) note("Resumed where you left off", NULL);
  hooks_start();
  if (start_wanted) start_open();
  if (!rom_is_usa) note("This is not the USA ROM:", "the converted routines stay off");

  ra_init(data_dir, "DWMThor/0.1.0");
  if (!replay_rec) ra_game_start(&gb, rom_md5);   // (a replay is no play)
  if (ra_user && ra_pass) ra_login(ra_user, ra_pass);

  // Diorama's shaders are set up now, before the first picture and the sound: done at Diorama's first picture they held the
  // game still, a quarter of a second and more the first time after an install (12-24). The driver keeps them after that
  if (gl_context && SDL_FlushRenderer(ren) && (SDL_GL_GetCurrentContext() == gl_context || SDL_GL_MakeCurrent(SDL_GetRenderWindow(ren), gl_context))) diorama_gl_ready();

  SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, AUDIO_RATE};
  SDL_AudioStream *audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
  if (audio) SDL_ResumeAudioStreamDevice(audio);
#ifdef DESKTOP
  app_audio = audio;
  volume_set();
#endif

  pace_now = 1000000000ull;
  Uint64 t_prev = now_ns();
  double due = 0, fps = 0;
  Uint64 fps_t = t_prev;
  int fps_frames = 0, pictures = 0;        // (game frames; what the display got)
  uint32_t ra_stamp_seen = 0;
  bool running = true, paused = false;
  while (running) {
    SDL_Event ev;
#ifdef DESKTOP
    test_events();
    desktop_frame();
#endif
    while (SDL_PollEvent(&ev)) {
      // the renderer's textures may be gone, or its place changed: every texture is sent again (tex_put)
      if (ev.type == SDL_EVENT_RENDER_TARGETS_RESET || ev.type == SDL_EVENT_RENDER_DEVICE_RESET || ev.type == SDL_EVENT_RENDER_DEVICE_LOST ||
          ev.type == SDL_EVENT_DID_ENTER_FOREGROUND || ev.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED || ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
        tex_forget();
      if (menu_event(&ev)) continue;
      switch (ev.type) {
      case SDL_EVENT_QUIT: case SDL_EVENT_TERMINATING: running = false; break;
      case SDL_EVENT_GAMEPAD_ADDED: SDL_OpenGamepad(ev.gdevice.which); break;
      case SDL_EVENT_GAMEPAD_REMOVED: SDL_CloseGamepad(SDL_GetGamepadFromID(ev.gdevice.which)); break;
      case SDL_EVENT_WILL_ENTER_BACKGROUND:
        rec_flush();
        save_sram(false);
        if (resume_worth() && save_state("resume.state")) save_thumb("resume.state");
        paused = true;
        break;
      case SDL_EVENT_DID_ENTER_FOREGROUND: paused = false; t_prev = SDL_GetTicksNS(); due = 0; break;
      case SDL_EVENT_KEY_DOWN:
        if (ev.key.repeat) break;
        switch (ev.key.key) {
        case SDLK_F5: hooks_report(stdout, false); fflush(stdout); break;
        case SDLK_AC_BACK: break;     // the Thor's Back is the Game Boy's Select (read as a button)
        default: break;
        }
        break;
      default: break;
      }
    }
    run_queued_commands();
    if (start.on) panel_intro = INTRO_ON | (start.phase == START_TITLE ? INTRO_TAP : 0) | (start.logo == 2 ? INTRO_LOGO : 0);
#ifdef __ANDROID__
    android_poll_login();
#endif
    ra_pump();
    {
      // the panel's text follows the list and the sign-in state (and the game line under it)
      static RaLogin login_seen = (RaLogin)-1;
      static char line_seen[160];
      char u[8], m[8];
      RaLogin st = ra_login_state(u, sizeof u, m, sizeof m);
      if (ra_list_stamp() != ra_stamp_seen || st != login_seen || strncmp(line_seen, ra_game_line(), sizeof line_seen - 1)) {
        ra_stamp_seen = ra_list_stamp();
        login_seen = st;
        snprintf(line_seen, sizeof line_seen, "%s", ra_game_line());
        build_ra_text();
      }
    }
    if (paused || suspended) { SDL_Delay(50); continue; }
    if (resync) { resync = false; t_prev = SDL_GetTicksNS(); due = 0; }

#ifdef DESKTOP
    if (quit_asked) running = false;
#endif
    // what is held (controls.h). A menu has the keyboard's presses as events: the game's keys it holds wait
    Held held = {0};
    {
      static bool acts_was[ACTS];
      bool up = menus_up();
      Held kb = {0};
      if (!(cpage.on && cpage.wait)) pads_held(&held, up);
      for (int a = ACT_FLAG; a < ACTS; a++) {
        bool on = held.on[a];
        if (on && !acts_was[a] && !up) act_do(a);
        acts_was[a] = on;
      }
      touch_frame(up);
      if (!up && !flag.on) touch_held(&held);
      keys_held(up ? &kb : &held);
      menu_kb = kb.joy;
      controls_hints();
    }
    if (only_virtual && SDL_getenv("DWM_HELD_TRACE")) {       // (tests: what the buttons do, a line a change)
      static uint32_t was;
      uint32_t is = held.joy | (uint32_t)held.spare_b << 30;
      for (int a = 8; a < ACTS; a++) is |= (uint32_t)held.on[a] << a;
      if (is != was) {
        fprintf(stderr, "held");
        for (int a = 0; a < ACTS; a++) if (is >> a & 1) fprintf(stderr, " %s", act_keys[a]);
        fprintf(stderr, held.spare_b ? " spare_b\n" : "\n");
      }
      was = is;
    }
    if (test_run && SDL_getenv("DWM_HELD_TRACE")) {
      static int was = -1;
      int ff = ff_halves(), is = ff << 11 | ff_field << 5 | ff_battle << 4 | ff_in_battle() << 3 | auto_battle | (rewind_hist != NULL) << 1;
      if (is != was) fprintf(stderr, "switch %ld ff %d auto %d rewind %d field %d battle %d in %d\n", test_frames, ff, auto_battle, rewind_hist != NULL, ff_field, ff_battle, ff_in_battle());
      was = is;
    }
    uint8_t joy = held.joy;
    bool rw = held.on[ACT_RW], quick_text = held.on[ACT_TEXT], turbo = held.on[ACT_TURBO];

    // Diorama's flag mode: the game stands still while it's on; afterwards the buttons still down
    // from it don't reach the game until let go
    {
      static uint8_t joy_mask;
      static long loops;
      if (flag_test >= 0) {
        loops++;
        if (loops == flag_test) { if (diorama_shown) flag_open(); else SDL_Log("flag-test: no 3D picture"); }
        if (loops == flag_test + 5 && flag.on && diorama_scene->mark_x >= 64) diorama_scene->mark_x -= 64;   // off the player
        if (loops == flag_test + 10 && flag.on) {
          SDL_Log("flag-test: %s", flag_save(ren, tex, 0) ? "saved" : "not saved");
          flag.choosing = true;
          flag.sel = FLAG_REASONS - 1;
        }
      }
      if (flag_asked) {
        flag_asked = false;
        if (flag.on) flag_close();
        else if (diorama_shown) { flag_open(); flag.held = joy; }
        else note(settings.diorama == DISPLAY_DIORAMA ? "Flagging works on the field in Diorama" : "Flagging is for Diorama: turn it on first", NULL);
      }
      if (flag.on) {
        flag_frame(ren, tex, joy);
        if (!flag.on) joy_mask = joy;
        else {
          present(ren, tex, fps);
          if (!diorama_shown) flag_close();
          if (shot_done) running = false;
          continue;
        }
      }
      joy_mask &= joy;
      joy &= (uint8_t)~joy_mask;
    }
    // test runs' presses (--press) as if from the pad (they come once a game frame: --shot runs one a loop)
    for (int k = 0; k < test_cmds; k++)
      if (test_cmd[k].cmd && test_frames >= test_cmd[k].frame) run_command(test_cmd[k].cmd), test_cmd[k].cmd = 0;
    for (int k = 0; k < test_presses; k++)
      if (test_frames >= test_press[k].frame && test_frames < test_press[k].frame + test_press[k].hold) joy |= test_press[k].buttons;
    game_buttons(&joy, held.on[ACT_MENU], held.spare_b);
    if (watch.on) joy = watch_joy(&gb, rom);
    quick_text = quick_text || settings.instant_text;
    turbo = turbo || turbo_arg;
    static int ff_was;
    int ff = start.on ? 0 : ff_halves();
    bool fast = ff != 0;
    if (ff_was && !ff) ff_off_at = now_ns();
    ff_was = ff;
    if (rewind_mapped() != (rewind_hist != NULL)) {
      rewind_free(rewind_hist);
      rewind_hist = rewind_mapped() ? rewind_new(gb_state_size(), 48u << 20) : NULL;
    }

    // rewind (on no button until the player gives it one): one snapshot back per display frame, about three times the speed
    // of play; the game stands still meanwhile
    if (rw && rewind_hist && rewind_buf) {
      if (rewind_pop(rewind_hist, rewind_buf)) {
        apply_state(rewind_buf, gb_state_size(), false);
        share_frame();
        note_on_screen("<< Rewind", NULL);
      } else {
        note_on_screen("<< Rewind", "No further back");
      }
      was_rewinding = true;
      t_prev = SDL_GetTicksNS();
      due = 0;
      present(ren, tex, fps);
      continue;
    }
    if (was_rewinding) {
      // RetroAchievements starts its conditions over from here (softcore allows going back)
      was_rewinding = false;
      ra_reset();
      if (rewind_hist && rewind_buf) {
        gb_state_save(&gb, rewind_buf);
        rewind_push(rewind_hist, rewind_buf);
      }
      note_until = 0;
    }

    // how many game frames are due: the Game Boy runs at 59.73 frames a second whatever the
    // display does; while fast-forwarding, several per display frame
    // A display close to the Game Boy's rate (60 Hz against 59.73) gets exactly one game frame a
    // refresh: counting by the clock alone, the jitter of each refresh's time makes some refreshes
    // run none and the next two, a visible hitch every few seconds or more. The game then runs
    // 0.45% fast, which the sound's rate adjustment below takes up. A refresh that came late still
    // catches up.
    if (pace_hz > 0) {
      static Uint64 real0, pics;
      pace_now += (Uint64)(1e9 / pace_hz);
      if (!real0) real0 = SDL_GetTicksNS();
      Uint64 until = real0 + (Uint64)((double)++pics * 1e9 / pace_hz), at = SDL_GetTicksNS();
      if (pace_real && at < until) SDL_DelayPrecise(until - at);
      if (pace_real) pace_now = 1000000000ull + SDL_GetTicksNS() - real0;   // (late pictures come late, as they do)
    }
    Uint64 now = now_ns();
    double step = (double)(now - t_prev) * GB_FPS / 1e9;
    static double avg_step = 1;
    if (step < 4) avg_step += (step - avg_step) * 0.02;
    bool locked = fabs(avg_step - 1) < 0.015;
    t_prev = now;
    // battle effects at x4 were over in a third of a second and at x8 in a sixth: they go twice as fast at most up to
    // x4, 2.8 times at x8, 4 at x16
    battle_fx_haste = ff > 4 ? (float)(ff / 2.0 / fmax(2, sqrt(ff / 2.0))) : 1;
    int frames;
    static double lag;        // how far the picture's own moment is behind the last game frame run, in frames
    if (fast) {
      // so many times as many, spread evenly: x1.5 at 60 Hz is two and one by turns, x2 at 120 Hz one each time. A
      // refresh counts as exactly its part of a frame where the display's rate allows (as above)
      double times = ff / 2.0, most = times > 4 ? times + 2 : fmax(3, 2 * times);
      int n = avg_step > 0.01 ? (int)(1 / avg_step + 0.5) : 0;
      bool even = n >= 1 && fabs(avg_step * n - 1) < 0.015;
      due = fmin(due + (even ? fmax(floor(step * n + 0.5), 1) / n : step) * times, most);
      frames = even ? (int)ceil(due - 1e-6) : (int)(due + 0.5);
      if (frames < 0) frames = 0;
      lag = frames - due + (even ? 0 : 0.5);
    } else {
      due = fmin(due + step, 3);
      frames = (int)(due + 0.5);
      lag = 0;
    }
    if (locked && !fast && frames == 0 && due > 0.25) frames = 1;
    if (test_frames < replay_skip) frames = (int)(replay_skip - test_frames < 600 ? replay_skip - test_frames : 600);
    else if ((test_shots || shot_path || shot_every) && pace_hz <= 0) frames = 1;   // test pictures (--shot, --shot-every): one game frame a picture
    {
      // in the log every 600 refreshes: how many ran no game frame, one, two, three
      static int pace[4], pace_n;
      pace[frames < 3 ? frames : 3]++;
      if (++pace_n == 600) {
        SDL_Log("pace: %.2f game frames a refresh (%s), refreshes with 0/1/2/3+: %d %d %d %d", avg_step,
                locked ? "locked" : "by the clock", pace[0], pace[1], pace[2], pace[3]);
        memset(pace, 0, sizeof pace), pace_n = 0;
      }
    }
    due -= frames;
    if ((!fast && locked && due < 0) || due < -1) due = 0;
    if (xpage.on && !start.on) test_frames += frames, frames = 0, due = 0;   // the save states window: the game stands still
    if (start.on) start.due += frames, test_frames += frames, frames = 0;   // the start screen's pictures run them (start_run)
    for (int f = 0; f < frames && !gb.hung; f++) {
      gb.joy = joy;
      for (int k = 0; k < test_pokes; k++) {
        uint16_t a = test_poke[k].addr;
        if (test_poke[k].frame != test_frames || a < 0xc000 || a >= 0xe000) continue;
        if (a >= 0xd000 && gb.wram_mapped != 1) gb.wram[1][a - 0xd000] = test_poke[k].val;   // bank 1 of work RAM
        else gb.mem[a] = test_poke[k].val;
      }
      test_frames++;
      if (turbo) {
        // A pressed on every other frame of the game's own counter, so each press is a new one
        if (gb.mem[W_FRAME_COUNTER] & 1) gb.joy |= JOY_A;
        else gb.joy &= (uint8_t)~JOY_A;
      }
      if (auto_battle && !replay_rec && rom_is_usa) {
        // a message stands for 0.7 s, or 0.35 s in fast forward, whatever the speed
        int ff = ff_halves();
        gb.joy = auto_battle_joy(&gb, gb.joy, ff ? 10 * (unsigned)ff : 42);
      }
      // an effect plays: its numbers are looked up ahead, with no button down (diorama/battle_ahead.h)
      bool ahead = settings.diorama == DISPLAY_DIORAMA && gl_context && !diorama_failed && (!fast || battle_ahead_hold()) && !replay_rec;
      if (ahead && battle_ahead_hold()) gb.joy = 0;
      bool run = settings.run && run_wanted(&gb), original = false;
      // the Diorama view has the whole map up: a screen scroll is only a pause there
      // HD Enhanced and Diorama: the whole map up, every screen's people kept (diorama/world.h)
      bool whole = settings.seamless &&
                   (settings.diorama == DISPLAY_ENHANCED || (settings.diorama == DISPLAY_DIORAMA && gl_context && !diorama_failed));
      bool glide = whole && glide_wanted(&gb);
      // the field menu on Start or X, the bag sorted from the item list (game_buttons): before the frame
      int extra = 0;
      if (menu_open_due && field_menu_allowed(&gb)) field_menu_open(&gb), extra |= REC_MENU;
      menu_open_due = false;
      if (bag_sort_due >= 0 && item_list_up(&gb)) {
        static uint8_t rank[256];
        static bool ranked;
        if (!ranked) panel_item_rank(&gb, rank), ranked = true;
        bag_sort(&gb, bag_sort_due, rank);
        extra |= (bag_sort_due + 1) << REC_SORT_SHIFT;
        bag_sort_shown = bag_sort_due;
      }
      bag_sort_due = -1;
      // OPTN's SETTINGS row (assist.h optn_step): the recording keeps the pad's buttons, the frame
      // runs without the ones it took
      static OptnState optn;
      static uint8_t optn_prev;
      uint8_t pad = gb.joy;
      bool optn_open = false;
      if (!replay_rec && rom && rom_is_usa && optn_step(&gb, &optn, optn_prev, &gb.joy, &optn_open)) extra |= REC_OPTN;
      optn_prev = pad;
      if (optn_open) spage.on = true;
      if (replay_rec) {
        // a recording: the buttons and what the app did before the frame, as it wrote them (headless.c --replay)
        if (replay_at >= replay_frames) { shot_done = true; break; }
        const uint8_t *r = replay_rec + REC_HEADER + replay_at * 2;
        static OptnState ro;
        gb.joy = r[0], quick_text = (r[1] & REC_INSTANT_TEXT) != 0;
        run = (r[1] & REC_RUN) != 0 && !rec_original(&gb, r[1]), original = rec_original(&gb, r[1]), glide = (r[1] & REC_GLIDE) != 0, whole = (r[1] & REC_WORLD) != 0;
        if (r[1] & REC_MENU) field_menu_open(&gb);
        if (r[1] & REC_SORT_MASK) {
          static uint8_t rank[256];
          panel_item_rank(&gb, rank);
          bag_sort(&gb, ((r[1] & REC_SORT_MASK) >> REC_SORT_SHIFT) - 1, rank);
        }
        if (r[1] & REC_OPTN) optn_step(&gb, &ro, replay_at ? r[-2] : 0, &gb.joy, NULL);
        replay_at++;
      }
      if (ahead) original = battle_ahead_original();
      rec_frame(pad, (quick_text ? REC_INSTANT_TEXT : 0) | (run || original ? REC_RUN : 0) | (glide ? REC_GLIDE : 0) | (whole ? REC_WORLD : 0) | extra);
      if (quick_text) instant_text_step(&gb);
      gb.run_armed = run;
      gb.glide_armed = glide;
      uint8_t had = gb.joy;
      bool hooked = hook_active;
      if (original) hook_active = false;
      unsigned resets = gb_sound_resets;
      if (fast && !ff_music_on() && rom_is_usa) ff_music_start(&gb);
      gb_run_frame(&gb);
      ff_music_frame(&gb, fast, gb_sound_resets != resets);
      hook_active = hooked;
      gb.run_armed = gb.glide_armed = false;
      if (ahead) battle_ahead_frame(&gb, had, quick_text, fast ? 1 : 5);
      else battle_ahead_stop();
      if (whole) world_step(&gb);
      if (settings.diorama) diorama_scene_frame(&gb);
      if (settings.diorama == DISPLAY_DIORAMA) battle_fx_frame(&gb);
      if (hooks_mode() == HOOK_ON) keep_good_state();
      if (hooks_restart_due && !hook_c_busy()) hooks_start();
      panel_track(&gb);
      if (!replay_rec) ra_frame();
      if (rewind_hist && rewind_buf && !hook_c_busy() && ++rewind_tick >= 3) {
        rewind_tick = 0;
        gb_state_save(&gb, rewind_buf);
        rewind_push(rewind_hist, rewind_buf);
      }
      // the game finished writing its save: keep it
      if (was_ram_enabled && !gb.ram_enabled) save_sram(false);
      was_ram_enabled = gb.ram_enabled;
      fps_frames++;
      // a battle began or ended: this picture's other frames were counted at the other switch's speed
      if (fast && ff_halves() != ff) frames = f + 1, due = 0;
    }
    if (frames) share_frame();
    // HD Enhanced between game frames: where this display frame falls between the last two
    if ((test_shots || shot_path || shot_every) && pace_hz <= 0) lag = 0;
    else if (!fast) lag = locked ? 0 : 0.5 - due;
    if (start.on || xpage.on) lag = 0;
    picture_lag = (float)fmin(fmax(lag, 0), 1);
    fast_lag = fast ? picture_lag : 0;
    build_panel_page();
    take_toasts();

    // sound: the APU makes 48 kHz; a slight rate change keeps the queue near 60 ms whatever the
    // display's refresh, so there are neither gaps nor a growing delay
    static int16_t samples[APU_RING * 2];
    uint32_t got = apu_read_samples(&gb.apu, samples, APU_RING);
    // fast forward: the music and the sounds at their own speed, by the clock (hooks/ff_music.h), and after it until the
    // game's next piece
    static double sound_due;
    if (fast && ff_music_on() && !xpage.on) {
      sound_due += fmin(step, 3);
      ff_music_run((int)sound_due);
      sound_due -= (int)sound_due;
    } else sound_due = 0.5;
    if (ff_music_on()) got = ff_music_read(samples, APU_RING);
    bool mute = fast && !ff_music_on();
    if (test_run && SDL_getenv("DWM_SOUND_OUT")) {      // (tests: what is played, 48 kHz stereo 16 bit)
      static FILE *out;
      if (!out) out = fopen(SDL_getenv("DWM_SOUND_OUT"), "wb");
      if (out && !mute) fwrite(samples, 4, got, out);
    }
    // (another ROM's fast forward has no sound: it fades out, and after a gap, whatever made it, starts with a little in
    // hand: from an empty queue it crackled until the rate had filled it)
    static bool sounding;
    if (audio && mute && sounding && got) {
      int n = got < 480 ? (int)got : 480;
      for (int i = 0; i < n * 2; i++) samples[i] = (int16_t)(samples[i] * (n - i / 2) / n);
      SDL_PutAudioStreamData(audio, samples, n * 4);
      sounding = false;
    }
    if (audio && !mute && got) {
      int queued = SDL_GetAudioStreamQueued(audio) / 4;
      if (!queued || !sounding) {
        static const int16_t quiet[AUDIO_RATE / 20 * 2];
        if (queued < AUDIO_RATE / 20) SDL_PutAudioStreamData(audio, quiet, (AUDIO_RATE / 20 - queued) * 4), queued = AUDIO_RATE / 20;
        int n = got < 480 ? (int)got : 480;
        for (int i = 0; i < n * 2; i++) samples[i] = (int16_t)(samples[i] * (i / 2) / n);
        sounding = true;
      }
      double ms = queued * 1000.0 / AUDIO_RATE;
      float ratio = (float)(1.0 + (ms - 60.0) / 60.0 * 0.005);
      if (ratio < 0.99f) ratio = 0.99f;
      if (ratio > 1.01f) ratio = 1.01f;
      SDL_SetAudioStreamFrequencyRatio(audio, ratio);
      if (ms < 200) SDL_PutAudioStreamData(audio, samples, (int)got * 4);
    }
    if (gb.hung) { note("The game stopped:", gb.stop_reason); }

    pictures++;
    if (now - fps_t > 1000000000ull) {
      fps = fps_frames * 1e9 / (double)(now - fps_t);
      slow_note(pictures * 1e9 / (double)(now - fps_t));
      fps_frames = pictures = 0;
      fps_t = now;
    }
    if (test_frames >= replay_skip) present(ren, tex, fps);
#ifdef _WIN32
    update_tick();
#endif
    // (tests: each picture, how many game frames it ran, its speed, its moment, the camera and the player as drawn)
    if (test_run && SDL_getenv("DWM_PACE_TRACE"))
      fprintf(stderr, "pace %llu ran %d halves %d lag %.3f cam %.3f %.3f player %.3f %.3f sound %d ms, its own %d\n", (unsigned long long)gb.frame_count, frames, ff, lag, shown_x, shown_y,
              diorama_scene && settings.diorama == DISPLAY_DIORAMA ? diorama_scene->player_x : 0, diorama_scene && settings.diorama == DISPLAY_DIORAMA ? diorama_scene->player_z : 0,
              audio ? SDL_GetAudioStreamQueued(audio) * 10 / (AUDIO_RATE * 4 / 100) : -1, ff_music_on());
    if (watch.on && diorama_scene && watch_look(&gb, rom, diorama_scene, diorama_shown)) running = false;
    if (shot_done) running = false;
  }

  save_sram(false);
  rec_stop();
  if (resume_worth() && save_state("resume.state")) save_thumb("resume.state");
#ifdef DESKTOP
  if (!test_run) window_keep(), save_settings();
#endif
  if (hooks_mode() != HOOK_OFF) hooks_report(stdout, false);
  ra_game_end();
  SDL_DestroyTexture(tex);
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return shot_failed;
}

// --- the Android panel's side (PanelPresentation.java, RetroAchievementsActivity.java) -------------
#ifdef __ANDROID__
#include <jni.h>

JNIEXPORT jbyteArray JNICALL Java_org_dwmthor_DwmActivity_nativeWram(JNIEnv *env, jclass cls) {
  (void)cls;
  if (!share_lock) return NULL;
  jbyteArray out = (*env)->NewByteArray(env, 0x2000);
  if (!out) return NULL;
  SDL_LockMutex(share_lock);
  (*env)->SetByteArrayRegion(env, out, 0, 0x2000, (const jbyte *)panel_wram);
  SDL_UnlockMutex(share_lock);
  return out;
}

// A species' six sprite frames (app/avatar.h), RGBA, or null when the ROM has none for it.
// the panel asks for a page (panel_data.h's PANEL_*, with its argument)
JNIEXPORT void JNICALL Java_org_dwmthor_DwmActivity_nativePanelRequest(JNIEnv *env, jclass cls, jint page, jint arg) {
  (void)env, (void)cls;
  if (!share_lock) return;
  SDL_LockMutex(share_lock);
  panel_req_page = page;
  panel_req_arg = arg;
  SDL_UnlockMutex(share_lock);
}

JNIEXPORT jint JNICALL Java_org_dwmthor_DwmActivity_nativePanelStamp(JNIEnv *env, jclass cls) {
  (void)env, (void)cls;
  return (jint)panel_page_stamp;
}

// the last page built: "page<TAB>arg" on the first line, then the page
JNIEXPORT jstring JNICALL Java_org_dwmthor_DwmActivity_nativePanelText(JNIEnv *env, jclass cls) {
  (void)cls;
  if (!share_lock) return NULL;
  SDL_LockMutex(share_lock);
  jstring s = panel_page_text ? (*env)->NewStringUTF(env, panel_page_text) : NULL;
  SDL_UnlockMutex(share_lock);
  return s;
}

JNIEXPORT jbyteArray JNICALL Java_org_dwmthor_DwmActivity_nativeAvatar(JNIEnv *env, jclass cls, jint species) {
  (void)cls;
  if (!rom || !rom_is_usa || species < 0 || species > 255) return NULL;
  static uint8_t rgba[AVATAR_FRAMES * AVATAR_W * AVATAR_H * 4];   // the panel asks from one thread
  if (!avatar_rgba(rom, rom_size, (uint8_t)species, rgba)) return NULL;
  jbyteArray out = (*env)->NewByteArray(env, (jsize)sizeof rgba);
  if (out) (*env)->SetByteArrayRegion(env, out, 0, (jsize)sizeof rgba, (const jbyte *)rgba);
  return out;
}

// the settings the panel's menu shows, as "key=value" lines (the values CMD_SET takes)
JNIEXPORT jstring JNICALL Java_org_dwmthor_DwmActivity_nativePageList(JNIEnv *env, jclass cls) {
  (void)cls;
  char t[8192];
  page_list(t, sizeof t);
  return (*env)->NewStringUTF(env, t);
}

JNIEXPORT jstring JNICALL Java_org_dwmthor_DwmActivity_nativeSettings(JNIEnv *env, jclass cls) {
  (void)cls;
  char t[1024];
  snprintf(t, sizeof t,
           "ff=%d\nff_speed=%d\nfilter=%d\ninteger_scale=%d\nsmooth=%d\nsgb_border=%d\nshow_fps=%d\n"
           "instant_text=%d\nrecord_play=%d\nhooks=%d\ndiorama=%d\nparty_cards=%d\nmenus=%d\nmenu_party=%d\n"
           "item_list=%d\nrun=%d\nseamless=%d\nstart_screen=%d\nnight_menus=%d\nff_battle=%d\n",
           ff_field, settings.ff_speed, settings.filter, settings.integer_scale, settings.smooth,
           settings.sgb_border, settings.show_fps, settings.instant_text, settings.record_play,
           settings.hooks == HOOKS_ALL_C ? HOOKS_ALL_C : settings.hooks == HOOK_ON, settings.diorama, settings.party_cards,
           settings.menus, settings.menu_party, settings.item_list, settings.run, settings.seamless,
           settings.start_screen, settings.night_menus, ff_battle);
  if (share_lock) {
    SDL_LockMutex(share_lock);
    snprintf(t + strlen(t), sizeof t - strlen(t), "%s", hints_shared);
    SDL_UnlockMutex(share_lock);
  }
  return (*env)->NewStringUTF(env, t);
}

// the menus' font and window tiles as colour numbers (avatar.h's ui_tiles), for the panel
JNIEXPORT jbyteArray JNICALL Java_org_dwmthor_DwmActivity_nativeUiTiles(JNIEnv *env, jclass cls) {
  (void)cls;
  if (!rom || !rom_is_usa) return NULL;
  static uint8_t px[UI_TILES_W * UI_TILES_H];
  if (!ui_tiles(rom, rom_size, px)) return NULL;
  jbyteArray out = (*env)->NewByteArray(env, (jsize)sizeof px);
  if (out) (*env)->SetByteArrayRegion(env, out, 0, (jsize)sizeof px, (const jbyte *)px);
  return out;
}

// The menus' four colours as 0xRRGGBB, through the screen filter so the panel matches the game:
// the menu palette is cream, cream, orange (the family emblems) and black.
JNIEXPORT jintArray JNICALL Java_org_dwmthor_DwmActivity_nativeUiPalette(JNIEnv *env, jclass cls) {
  (void)cls;
  static const uint16_t menu[4] = {0x6bff, 0x6bff, 0x021b, 0x0000};
  jint c[4];
  for (int i = 0; i < 4; i++) {
    uint8_t rgb[3];
    gbc_colour(menu[i], rgb);
    c[i] = rgb[0] << 16 | rgb[1] << 8 | rgb[2];
  }
  jintArray out = (*env)->NewIntArray(env, 4);
  if (out) (*env)->SetIntArrayRegion(env, out, 0, 4, c);
  return out;
}

// the same into the panel's own array: it asks five times a second
JNIEXPORT jboolean JNICALL Java_org_dwmthor_DwmActivity_nativeUiPaletteInto(JNIEnv *env, jclass cls, jintArray four) {
  (void)cls;
  static const uint16_t menu[4] = {0x6bff, 0x6bff, 0x021b, 0x0000};
  if (!four || (*env)->GetArrayLength(env, four) < 4) return JNI_FALSE;
  jint c[4];
  for (int i = 0; i < 4; i++) {
    uint8_t rgb[3];
    gbc_colour(menu[i], rgb);
    c[i] = rgb[0] << 16 | rgb[1] << 8 | rgb[2];
  }
  (*env)->SetIntArrayRegion(env, four, 0, 4, c);
  return JNI_TRUE;
}

// The gate floor the game is on, for the panel's MAP tab (PanelPresentation.followFloor): gate * 256 +
// floor, -1 off a floor, -2 while a map change runs or before the game is up.
JNIEXPORT jint JNICALL Java_org_dwmthor_DwmActivity_nativeFloorKey(JNIEnv *env, jclass cls) {
  (void)env, (void)cls;
  if (!share_lock) return -2;
  SDL_LockMutex(share_lock);
  uint8_t change = panel_wram[0x088f], is_floor = panel_wram[0x0969], gate = panel_wram[0x0935], floor = panel_wram[0x0939];
  SDL_UnlockMutex(share_lock);
  if (change) return -2;
  return is_floor ? gate << 8 | floor : -1;
}

// a battle is on, for the lower screen's Party page (as of the last frame it was given)
JNIEXPORT jboolean JNICALL Java_org_dwmthor_DwmActivity_nativeInBattle(JNIEnv *env, jclass cls) {
  (void)env, (void)cls;
  return panel_battle;
}

// the start screen is up (panel_intro)
JNIEXPORT jint JNICALL Java_org_dwmthor_DwmActivity_nativeIntro(JNIEnv *env, jclass cls) {
  (void)env, (void)cls;
  return panel_intro;
}

// the title's logo as title_logo.rgba has it: width and height (two bytes each, low first), then RGBA; NULL before it is made
JNIEXPORT jbyteArray JNICALL Java_org_dwmthor_DwmActivity_nativeLogo(JNIEnv *env, jclass cls) {
  (void)cls;
  if (panel_intro < 0 || !(panel_intro & INTRO_LOGO)) return NULL;
  jbyte size[4] = {(jbyte)logo_w, (jbyte)(logo_w >> 8), (jbyte)logo_h, (jbyte)(logo_h >> 8)};
  jbyteArray a = (*env)->NewByteArray(env, 4 + logo_w * logo_h * 4);
  if (!a) return NULL;
  (*env)->SetByteArrayRegion(env, a, 0, 4, size);
  (*env)->SetByteArrayRegion(env, a, 4, logo_w * logo_h * 4, (const jbyte *)logo_rgba);
  return a;
}

JNIEXPORT jint JNICALL Java_org_dwmthor_DwmActivity_nativeFrame(JNIEnv *env, jclass cls) {
  (void)env, (void)cls;
  return (jint)panel_frame;
}

JNIEXPORT void JNICALL Java_org_dwmthor_DwmActivity_nativeCommand(JNIEnv *env, jclass cls, jint cmd) {
  (void)env, (void)cls;
  if (share_lock) queue_command(cmd);
}

// whether CMD_SUSPEND has run (the resume point is saved): onPause waits for it, as SDL then
// stops the game's thread when the screen goes off, and the save would wait for the next resume
JNIEXPORT jboolean JNICALL Java_org_dwmthor_DwmActivity_nativeSuspended(JNIEnv *env, jclass cls) {
  (void)env, (void)cls;
  if (!share_lock) return JNI_TRUE;
  SDL_LockMutex(share_lock);
  bool s = suspended;
  SDL_UnlockMutex(share_lock);
  return s ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL Java_org_dwmthor_DwmActivity_nativeRaStamp(JNIEnv *env, jclass cls) {
  (void)env, (void)cls;
  return (jint)panel_ra_stamp;
}

JNIEXPORT jstring JNICALL Java_org_dwmthor_DwmActivity_nativeRaText(JNIEnv *env, jclass cls) {
  (void)cls;
  if (!share_lock) return NULL;
  SDL_LockMutex(share_lock);
  jstring s = (*env)->NewStringUTF(env, panel_ra_text ? panel_ra_text : "");
  SDL_UnlockMutex(share_lock);
  return s;
}

JNIEXPORT jstring JNICALL Java_org_dwmthor_DwmActivity_nativeTakeToasts(JNIEnv *env, jclass cls) {
  (void)cls;
  if (!share_lock) return NULL;
  char buf[RA_TOAST_LINES * 402];
  size_t w = 0;
  buf[0] = 0;
  SDL_LockMutex(share_lock);
  for (int i = 0; i < panel_toast_count; i++) w += (size_t)snprintf(buf + w, sizeof buf - w, "%s\n", panel_toasts[i]);
  panel_toast_count = 0;
  SDL_UnlockMutex(share_lock);
  if (!w) return NULL;                 // (none, as nearly every time: the panel takes null as it took "")
  return (*env)->NewStringUTF(env, buf);
}

// login runs on the game's thread: the panel hands the details over and forgets them
static char pending_user[128], pending_pass[128];
static bool pending_login;

JNIEXPORT void JNICALL Java_org_dwmthor_DwmActivity_nativeRaLogin(JNIEnv *env, jclass cls, jstring user, jstring pass) {
  (void)cls;
  const char *u = (*env)->GetStringUTFChars(env, user, NULL);
  const char *p = (*env)->GetStringUTFChars(env, pass, NULL);
  SDL_LockMutex(share_lock);
  snprintf(pending_user, sizeof pending_user, "%s", u);
  snprintf(pending_pass, sizeof pending_pass, "%s", p);
  pending_login = true;
  SDL_UnlockMutex(share_lock);
  (*env)->ReleaseStringUTFChars(env, user, u);
  (*env)->ReleaseStringUTFChars(env, pass, p);
}

void android_poll_login(void) {
  char u[128], p[128];
  bool go;
  SDL_LockMutex(share_lock);
  go = pending_login;
  pending_login = false;
  memcpy(u, pending_user, sizeof u);
  memcpy(p, pending_pass, sizeof p);
  memset(pending_pass, 0, sizeof pending_pass);
  SDL_UnlockMutex(share_lock);
  if (go) ra_login(u, p);
  memset(p, 0, sizeof p);
}
#endif
