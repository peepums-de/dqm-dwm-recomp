// The continuous world's ghost screens (world.h).
#include "diorama/world.h"
#include "hooks/hooks.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "diorama/env_once.h"

enum {
  W_FADE_MODE = 0xc850, W_GAME_MODE = 0xc88a, W_MAP_CHANGE = 0xc88f, W_PLAYER_PAUSE = 0xc8a8,
  W_FIELD_STARTED = 0xc8ea, W_DECOMPRESS_BUSY = 0xda78, W_FIELD_FLAGS = 0xc8eb, W_SCREEN_INDEX = 0xc925, W_DUNGEON_FLOOR = 0xc939,
  W_CUR_MAP = 0xc968, W_CUR_MAP_IS_FLOOR = 0xc969, W_OB_PALS = 0xc7d7, W_SCRIPT_FLAGS = 0xd8d7,
  W_STORY = 0xd92a, STORY_BYTES = 192, W_LINK_ACTIVE = 0xc86c,
  W_MAP_OBJECTS = 0xd7d2, MAP_OBJECTS_SIZE = 0x101, W_SHADOW_OAM = 0xc000,
  H_PLAYER_X = 0xff92, H_PLAYER_Y = 0xff95, H_PLAYER_X_SUB = 0xff91, H_PLAYER_Y_SUB = 0xff94,
  H_PLAYER_FACING = 0xff8e, H_MAP_W = 0xff9d, H_MAP_H = 0xff9f, H_SCROLL_X = 0xffb7, H_SCROLL_Y = 0xffbb,
  H_NEXT_SPRITE_SLOT = 0xffcb, H_DEBUG_PAUSE = 0xc8aa,
  FIELD_MODE = 1, SCREEN_W = 160, SCREEN_H = 128,
  // UpdateMapObjectsIfAllowed's stop bits, and UpdateFieldPlayer's (it runs the objects only then)
  OBJECTS_STOPPED = 0x9a, PLAYER_STOPPED = 0x60, FIELD_SCROLLING = 0x04,
  UPDATE_ALL_OBJECTS = 0x4028,      // bank $06
  CALL_LIMIT = 2000000,
};

// A machine of its own: its GB and the 64 KB gb_mem holds while it runs. A ghost runs where it lies:
// gb_mem takes its 64 KB for the calls and gives them back, the GB is used as it is. Until 12-24 each
// ghost was a save state loaded into the live machine, saved again and the live one loaded back: three
// copies of 300 KB a ghost a frame, most of what the HD displays moved through memory.
typedef struct {
  GB m;
  uint8_t mem[0x10000];
} Machine;

typedef struct {
  bool exists;                  // a screen of the map (not a missing one)
  Machine *state;               // the machine with this screen's objects; NULL for the screen the
                                // player is on (the game has its people)
  uint8_t initial[MAP_OBJECTS_SIZE];   // its records as LoadMapObjects builds them
} Ghost;

static struct {
  bool valid;
  uint64_t key;                 // the map and the story when the ghosts were made (map_key)
  uint64_t id;                  // the map alone (map_id)
  int sw, sh;                   // the map in screens
  int screen;                   // the screen the player was on after the last step
  int entering;                 // a screen just entered whose people aren't settled yet, or -1
  uint8_t records[MAP_OBJECTS_SIZE];   // the game's records then
  Ghost g[16];
} w;

static WorldGhost drawn[16];
static int drawn_n;
static uint64_t drawn_id;
static Machine *live;           // the machine as the last step left it (the frame before, at the next)
static Machine *aside;          // a ghost that is only drawn runs here, and stays as it was
static uint8_t *whole;          // a save state of the live machine while the ghosts are made (build)
static size_t state_n;

// What gb_state_save does, into a machine: the live one as it is now (its pictures and sound aside)
static void machine_take(Machine *to, GB *gb) {
  gb_apu_sync(gb);
  gb_sync_stores(gb);
  gb_copy_lean(&to->m, gb);
  memcpy(to->mem, gb_mem, sizeof to->mem);
}
static void machine_copy(Machine *to, const Machine *from) {
  gb_copy_lean(&to->m, &from->m);
  memcpy(to->mem, from->mem, sizeof to->mem);
}
// what gb_state_load leaves of the machine it loads into, and what it sets
static void machine_enter(GB *m, const GB *gb) {
  memcpy((uint8_t *)m + GB_STATE_BYTES, (const uint8_t *)gb + GB_STATE_BYTES, sizeof(GB) - GB_STATE_BYTES);
  m->rom = gb->rom, m->rom_size = gb->rom_size;
  m->mem = gb_mem;
  m->hung = false;
  m->apu_lag = 0;
  m->apu.ring_r = m->apu.ring_w;
}
// the part no state holds (the run and glide switches, a stop's reason) is one for every machine
static void machine_leave(const GB *m, GB *gb) {
  memcpy((uint8_t *)gb + GB_STATE_BYTES, (const uint8_t *)m + GB_STATE_BYTES, sizeof(GB) - GB_STATE_BYTES);
  gb->mem = gb_mem;
}
// a machine's memory where it lies ($d000-$dfff: bank 1 of work RAM, as rd)
static void machine_rd_block(const Machine *g, uint16_t a, uint8_t *out, int n) {
  for (int i = 0; i < n; i++) {
    uint16_t at = (uint16_t)(a + i);
    out[i] = at >= 0xd000 && at < 0xe000 && g->m.wram_mapped != 1 ? g->m.wram[1][at - 0xd000] : g->mem[at];
  }
}

static uint8_t rd(GB *gb, uint16_t a) {
  if (a >= 0xd000 && a < 0xe000 && gb->wram_mapped != 1) return gb->wram[1][a - 0xd000];
  return gb->mem[a];
}
static int rd16(GB *gb, uint16_t a) { return rd(gb, a) | rd(gb, (uint16_t)(a + 1)) << 8; }
static void wr(GB *gb, uint16_t a, uint8_t v) {
  if (a >= 0xd000 && a < 0xe000 && gb->wram_mapped != 1) gb->wram[1][a - 0xd000] = v;
  else gb->mem[a] = v;
}
static void rd_block(GB *gb, uint16_t a, uint8_t *out, int n) { for (int i = 0; i < n; i++) out[i] = rd(gb, (uint16_t)(a + i)); }
static void wr_block(GB *gb, uint16_t a, const uint8_t *in, int n) { for (int i = 0; i < n; i++) wr(gb, (uint16_t)(a + i), in[i]); }

static uint64_t fnv(uint64_t h, const void *p, size_t n) {
  const uint8_t *b = p;
  for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001b3ull;
  return h;
}

// the map, as far as its screens' people go: which map, its size, the story (a flag changes who stands where)
static uint64_t map_key(GB *gb) {
  uint8_t k[8 + STORY_BYTES];
  int n = 0;
  k[n++] = rd(gb, W_CUR_MAP);
  k[n++] = rd(gb, W_CUR_MAP_IS_FLOOR);
  k[n++] = rd(gb, W_DUNGEON_FLOOR);
  for (int i = 0; i < 4; i++) k[n++] = rd(gb, (uint16_t)(H_MAP_W + i));
  for (int i = 0; i < STORY_BYTES; i++) k[n++] = rd(gb, (uint16_t)(W_STORY + i));
  return fnv(0xcbf29ce484222325ull, k, (size_t)n);
}

// the map alone: which map and its size (the story aside)
static uint64_t map_id(GB *gb) {
  uint8_t k[8];
  int n = 0;
  k[n++] = rd(gb, W_CUR_MAP);
  k[n++] = rd(gb, W_CUR_MAP_IS_FLOOR);
  k[n++] = rd(gb, W_DUNGEON_FLOOR);
  for (int i = 0; i < 4; i++) k[n++] = rd(gb, (uint16_t)(H_MAP_W + i));
  return fnv(0xcbf29ce484222325ull, k, (size_t)n);
}

// MapScreenTables (0b:4b43): $ffff for a screen the map doesn't have (diorama_scene.c screen_exists)
static bool screen_exists(GB *gb, int map, int idx) {
  size_t bank = 0x0b * 0x4000 - 0x4000;
  size_t t = bank + 0x4b43 + (size_t)map * 2;
  if (t + 1 >= gb->rom_size) return false;
  int list = gb->rom[t] | gb->rom[t + 1] << 8;
  if (list < 0x4000 || list >= 0x8000) return false;
  size_t e = bank + (size_t)list + (size_t)idx * 2;
  if (e + 1 >= gb->rom_size) return false;
  int rec = gb->rom[e] | gb->rom[e + 1] << 8;
  return rec >= 0x4000 && rec < 0x8000;
}

// The game's routine on the machine, no interrupt taken meanwhile: some routines `ei` (around
// WaitVRAM), and the vertical blank's handler would run a field frame in the middle of the call, on
// a machine with the player put somewhere else. The machine is put back afterwards in any case.
static bool call(GB *gb, uint16_t addr) {
  uint8_t ie = gb->mem[0xffff];
  gb->mem[0xffff] = 0;
  bool ok = gb_call(gb, addr, CALL_LIMIT) && !gb->hung;
  gb->mem[0xffff] = ie;
  return ok;
}

static bool far_call(GB *gb, uint8_t bank, uint8_t entry) {
  gb->h = bank, gb->l = entry;
  return call(gb, 0x0010);
}

static void trace(const char *fmt, ...) {
  static int on = -1;
  if (on < 0) on = getenv("DWM_WORLD_TRACE") != NULL;
  if (!on) return;
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "world: ");
  vfprintf(stderr, fmt, ap);
  fprintf(stderr, "\n");
  va_end(ap);
}

// a ghost no longer wanted: the player is on its screen
static void drop(int s) {
  free(w.g[s].state);
  w.g[s].state = NULL;
}

void world_reset(void) {
  w.valid = false;
  drawn_n = 0;
}

// a field frame where the people may move: what UpdateFieldPlayer and UpdateMapObjectsIfAllowed ask
static bool objects_move(GB *gb) {
  uint8_t f = rd(gb, W_FIELD_FLAGS);
  return !(f & (OBJECTS_STOPPED | PLAYER_STOPPED)) && !rd(gb, W_FADE_MODE) && !rd(gb, W_PLAYER_PAUSE) &&
         !rd(gb, W_MAP_CHANGE) && !rd(gb, H_DEBUG_PAUSE);
}

// a field frame on an ordinary map where ghosts can be made: the screen settled (no scroll, warp,
// battle or fade). A script or a message may be running: a map entered in a cutscene gets its other
// screens' people from its first frame (waiting for the script's end left them out till then)
enum { FIELD_UNSETTLED = 0x04 | 0x20 | 0x40 };
static bool buildable(GB *gb) {
  return (gb->mem[0xff40] & 0x80) && rd(gb, W_GAME_MODE) == FIELD_MODE && !rd(gb, W_MAP_CHANGE) &&
         !rd(gb, W_CUR_MAP_IS_FLOOR) && !rd(gb, W_LINK_ACTIVE) && !(rd(gb, W_FIELD_FLAGS) & FIELD_UNSETTLED) &&
         !rd(gb, W_FADE_MODE);
}

// Each other screen: the player put in it, the game's LoadCurrentMapScreen (bank $0b entry 2: the
// screen index, the scroll, the tiles) and LoadMapObjects (entry 7), from the machine as it is.
// The story changed on the same map (a cutscene): a screen whose list is the same as before keeps its
// ghost, so its people go on from where they are; the others start again from their new list.
static bool build(GB *gb, uint64_t key, uint64_t id) {
  int mw = rd16(gb, H_MAP_W), mh = rd16(gb, H_MAP_H);
  if (mw < SCREEN_W || mh < SCREEN_H) return false;
  w.sw = (mw + SCREEN_W - 1) / SCREEN_W, w.sh = (mh + SCREEN_H - 1) / SCREEN_H;
  if (w.sw > 4) w.sw = 4;
  if (w.sh > 4) w.sh = 4;
  static Ghost old[16];
  bool again = w.valid && w.id == id;
  for (int i = 0; i < 16; i++) {
    old[i] = w.g[i];
    if (!again) free(old[i].state);
    old[i].state = again ? old[i].state : NULL;
    w.g[i].state = NULL;
    w.g[i].exists = false;
  }
  int map = rd(gb, W_CUR_MAP), cur = rd(gb, W_SCREEN_INDEX);
  gb_state_save(gb, whole);
  machine_take(live, gb);
  for (int s = 0; s < 16; s++) {
    if (s % 4 >= w.sw || s / 4 >= w.sh || !screen_exists(gb, map, s)) continue;
    gb_state_load(gb, whole, state_n);
    int px = (s % 4) * SCREEN_W + SCREEN_W / 2, py = (s / 4) * SCREEN_H + SCREEN_H / 2;
    wr(gb, H_PLAYER_X, (uint8_t)px), wr(gb, H_PLAYER_X + 1, (uint8_t)(px >> 8));
    wr(gb, H_PLAYER_Y, (uint8_t)py), wr(gb, H_PLAYER_Y + 1, (uint8_t)(py >> 8));
    wr(gb, W_FIELD_FLAGS, 0);
    wr(gb, W_SCRIPT_FLAGS, 0);          // no script runs on a ghost: its people go their own ways
    wr(gb, W_FIELD_STARTED, rd(gb, W_FIELD_STARTED) & 0x7f);       // records, not the tiles only
    wr(gb, W_DECOMPRESS_BUSY, 0);       // the frame may have ended in the middle of an unpack: see map_call
    bool a = far_call(gb, 0x0b, 2), b = a && far_call(gb, 0x0b, 7);
    trace("map %02x screen %d: %s", map, s, a && b && rd(gb, W_SCREEN_INDEX) == s ? "ghost made" : "failed");
    if (!a || !b || rd(gb, W_SCREEN_INDEX) != s) continue;
    Ghost *g = &w.g[s];
    rd_block(gb, W_MAP_OBJECTS, g->initial, MAP_OBJECTS_SIZE);
    g->exists = true;
    if (s == cur) continue;             // the game has these people
    if (old[s].state && !memcmp(old[s].initial, g->initial, MAP_OBJECTS_SIZE)) {
      g->state = old[s].state;          // the same people as before: they go on
      old[s].state = NULL;
      continue;
    }
    g->state = calloc(1, sizeof *g->state);
    if (g->state) machine_take(g->state, gb);
  }
  for (int i = 0; i < 16; i++) free(old[i].state), old[i].state = NULL;
  gb_state_load(gb, whole, state_n);
  w.valid = true;
  w.key = key;
  w.id = id;
  w.screen = cur;
  w.entering = -1;
  rd_block(gb, W_MAP_OBJECTS, w.records, MAP_OBJECTS_SIZE);
  return true;
}

// A person of a ghost that the live game has on the player's screen: the same event (script number,
// who the person is) on a record the game switched on or changed there (a cutscene brings someone in
// from another screen: the opening's Milayou walks in from the bedroom, where her ghost still lay in
// bed), or on any record while a script runs. The live game's wins: the ghost's isn't drawn.
enum { REC = 32, REC_OFF = 0x40, REC_SPRITE = 1, REC_EVENT = 4 };
static uint8_t live_rec[MAP_OBJECTS_SIZE];
// A scene's actor (no event: $ff) is put on the list of every screen it will walk through: the old man who
// leads Terry out of the throne's hall and up the tree stood on each ladder ahead as well as beside him.
// While a script runs, whoever has been on the player's screen in it is only there. 12-23, round 23
static bool acted[256];
static uint64_t acted_id;
bool world_actors_once;                 // (Diorama only: diorama_scene_build sets it)
static const uint8_t *live_init;        // the player's screen's records as LoadMapObjects made them (or NULL)
static bool live_script;

static bool rec_on(const uint8_t *r) { return r[0] != 0xff && !(r[0] & REC_OFF) && r[REC_SPRITE] != 0xff; }

static bool live_has(const uint8_t *g) {
  if (!rec_on(g)) return false;
  if (g[REC_EVENT] == 0xff) return world_actors_once && live_script && acted[g[REC_SPRITE]];
  for (int i = 0; i < 8 && live_rec[i * REC] != 0xff; i++) {
    const uint8_t *l = &live_rec[i * REC], *n = live_init ? &live_init[i * REC] : NULL;
    if (!rec_on(l) || l[REC_EVENT] != g[REC_EVENT]) continue;
    bool changed = !n || ((l[0] ^ n[0]) & REC_OFF) || l[REC_SPRITE] != n[REC_SPRITE];
    if (changed || live_script) return true;
  }
  return false;
}

int world_swirl(GB *gb) {
  for (int i = 0; i < 8; i++) {
    uint8_t r[REC];
    rd_block(gb, (uint16_t)(W_MAP_OBJECTS + i * REC), r, REC);
    if (r[0] == 0xff) break;
    if (!(r[0] & REC_OFF) && r[1] == 0x4d && !r[0x0f]) return r[0x16];
  }
  return -1;
}

// one ghost on the machine: its people take a step (when the field's did), then are drawn with the
// scroll at its screen's corner
static bool trace_people;       // DWM_WORLD_TRACE=2: every record, each time one is switched
typedef struct { int px, py; uint8_t sub[2], facing; } PlayerAt;
static PlayerAt player_at(GB *gb) {
  return (PlayerAt){rd16(gb, H_PLAYER_X), rd16(gb, H_PLAYER_Y), {rd(gb, H_PLAYER_X_SUB), rd(gb, H_PLAYER_Y_SUB)}, rd(gb, H_PLAYER_FACING)};
}
// (`real` is the live machine, its 64 KB kept by the caller: gb_mem is the ghost's from here on)
static void run_ghost(GB *real, int s, bool move, const PlayerAt *at, WorldGhost *out) {
  Ghost *g = &w.g[s];
  int px = at->px, py = at->py;
  uint8_t sub[2] = {at->sub[0], at->sub[1]}, facing = at->facing;
  GB *gb = &g->state->m;
  if (!move) gb_copy_lean(&aside->m, gb), gb = &aside->m;       // drawn only: the ghost itself stays as it is
  memcpy(gb_mem, g->state->mem, sizeof gb_mem);
  machine_enter(gb, real);
  // where the player really is: a person at the edge turns or stops for the player across it
  wr(gb, H_PLAYER_X, (uint8_t)px), wr(gb, H_PLAYER_X + 1, (uint8_t)(px >> 8));
  wr(gb, H_PLAYER_Y, (uint8_t)py), wr(gb, H_PLAYER_Y + 1, (uint8_t)(py >> 8));
  wr(gb, H_PLAYER_X_SUB, sub[0]), wr(gb, H_PLAYER_Y_SUB, sub[1]), wr(gb, H_PLAYER_FACING, facing);
  if (move) {
    bus_write(gb, 0x2000, 6);
    call(gb, UPDATE_ALL_OBJECTS);
  }
  int sx = (s % 4) * SCREEN_W, sy = (s / 4) * SCREEN_H;
  wr(gb, H_SCROLL_X, (uint8_t)sx), wr(gb, H_SCROLL_X + 1, (uint8_t)(sx >> 8));
  wr(gb, H_SCROLL_Y, (uint8_t)sy), wr(gb, H_SCROLL_Y + 1, (uint8_t)(sy >> 8));
  memset(&gb->mem[W_SHADOW_OAM], 0, 160);
  gb->mem[H_NEXT_SPRITE_SLOT] = 0;
  // the people the live game has: switched off for the drawing only (put back before the ghost is kept)
  uint8_t was[8];
  bool hid[8] = {0};
  for (int i = 0; i < 8; i++) {
    uint16_t a = (uint16_t)(W_MAP_OBJECTS + i * REC);
    uint8_t r[REC];
    rd_block(gb, a, r, REC);
    if (r[0] == 0xff) break;
    if (live_has(r)) was[i] = r[0], hid[i] = true, wr(gb, a, (uint8_t)(r[0] | REC_OFF));
  }
  if (trace_people)
    for (int i = 0; i < 8; i++) {
      uint8_t r[REC];
      rd_block(gb, (uint16_t)(W_MAP_OBJECTS + i * REC), r, REC);
      if (r[0] == 0xff) break;
      trace("  ghost %d.%d: %02x sprite %02x event %02x at %d,%d%s", s, i, r[0], r[1], r[4], r[8] | r[9] << 8, r[10] | r[11] << 8, hid[i] ? " (the live game's)" : "");
    }
  bus_write(gb, 0x2000, 1);
  out->n = 0;
  out->screen = s;
  if (far_call(gb, 0x06, 0x01)) {
    int n = gb->mem[H_NEXT_SPRITE_SLOT];
    for (int i = 0; i < n && i < 40; i++) {
      const uint8_t *e = &gb->mem[W_SHADOW_OAM + i * 4];
      if (e[0] == 0 || e[0] >= 160 || e[1] == 0 || e[1] >= 168) continue;
      out->spr[out->n++] = (WorldSprite){(int16_t)(sx + e[1] - 8), (int16_t)(sy + e[0] - 16), e[2], e[3]};
    }
    memcpy(out->vram[0], gb_vram_bank(gb, 0), 0x1000);
    memcpy(out->vram[1], gb_vram_bank(gb, 1), 0x1000);
    for (int i = 0; i < 32; i++) out->ob_pal[i] = (uint16_t)rd16(gb, (uint16_t)(W_OB_PALS + i * 2));
    out->tall = (gb->mem[0xff40] & 0x04) != 0;
    out->swirl = world_swirl(gb);
  }
  for (int i = 0; i < 8; i++)
    if (hid[i]) wr(gb, (uint16_t)(W_MAP_OBJECTS + i * REC), was[i]);
  if (move) {
    gb_apu_sync(gb);
    memcpy(g->state->mem, gb_mem, sizeof gb_mem);
  }
  machine_leave(gb, real);
}

void world_step(GB *gb) {
  if (hook_c_busy()) return;          // a C call waits mid-frame: no game code runs meanwhile
  if (!live || !aside || !whole) {
    state_n = gb_state_size();
    if (!live) live = calloc(1, sizeof *live);
    if (!aside) aside = calloc(1, sizeof *aside);
    if (!whole) whole = malloc(state_n);
    if (!live || !aside || !whole) return;
  }
  if (rd(gb, W_GAME_MODE) != FIELD_MODE || rd(gb, W_MAP_CHANGE) || rd(gb, W_CUR_MAP_IS_FLOOR)) {
    drawn_n = 0;
    return;
  }
  uint64_t key = map_key(gb), id = map_id(gb);
  int cur = rd(gb, W_SCREEN_INDEX);
  if (!w.valid || w.key != key) {
    // the story changed on the same map: the ghosts go on (and are drawn) until they can be made
    // again, never all gone for the length of a cutscene
    bool same_map = w.valid && w.id == id;
    if (!(buildable(gb) && build(gb, key, id)) && !same_map) {
      drawn_n = 0;
      w.valid = false;
      return;
    }
  }
  bool stale = w.key != key;
  gb_apu_sync(gb);
  // the player crossed into another screen this frame: the screen left gets a ghost, the machine
  // as the last step left it (still on that screen: its tiles, its records)
  if (cur != w.screen && cur < 16 && w.screen < 16) {
    Ghost *left = &w.g[w.screen];
    if (left->exists) {
      if (!left->state) left->state = calloc(1, sizeof *left->state);
      if (left->state) machine_copy(left->state, live);
    }
    if (w.entering >= 0 && w.entering != cur) drop(w.entering);
    w.entering = cur;
    w.screen = cur;
  }
  // the screen entered, once the scroll is over (the game builds its records on the way): its
  // ghost's records instead, unless the game's aren't the fresh list (an entry script moved
  // someone, or the story picked another list): then the game's stand
  if (w.entering >= 0 && !(rd(gb, W_FIELD_FLAGS) & FIELD_SCROLLING)) {
    Ghost *g = &w.g[w.entering];
    uint8_t now[MAP_OBJECTS_SIZE];
    rd_block(gb, W_MAP_OBJECTS, now, MAP_OBJECTS_SIZE);
    bool fresh = !memcmp(now, g->initial, MAP_OBJECTS_SIZE);
    if (g->state && fresh && !stale && !rd(gb, W_SCRIPT_FLAGS)) {
      uint8_t theirs[MAP_OBJECTS_SIZE];
      gb_sync_stores(gb);
      machine_rd_block(g->state, W_MAP_OBJECTS, theirs, MAP_OBJECTS_SIZE);
      gb->hung = false;                 // (as the state loads this was)
      wr_block(gb, W_MAP_OBJECTS, theirs, MAP_OBJECTS_SIZE);
      trace("screen %d: its people as they were", w.entering);
    } else
      trace("screen %d: the game's own people (%s)", w.entering,
            !g->state ? "no ghost" : !fresh ? "not the fresh list" : stale ? "the story changed" : "a script");
    drop(w.entering);
    w.entering = -1;
  }
  // every ghost of the map (not the screen being entered: the game has its people)
  bool move = objects_move(gb);
  rd_block(gb, W_MAP_OBJECTS, live_rec, MAP_OBJECTS_SIZE);
  live_init = cur < 16 && w.g[cur].exists && !stale ? w.g[cur].initial : NULL;
  live_script = rd(gb, W_SCRIPT_FLAGS) != 0;
  if (!live_script || acted_id != id) memset(acted, 0, sizeof acted), acted_id = id;
  for (int i = 0; i < 8 && live_rec[i * REC] != 0xff; i++)
    if (rec_on(&live_rec[i * REC]) && live_rec[i * REC + REC_EVENT] == 0xff) acted[live_rec[i * REC + REC_SPRITE]] = true;
  {
    static uint8_t last[8][3];
    static long at;
    const char *t = getenv("DWM_WORLD_TRACE");
    at++;
    trace_people = false;
    for (int i = 0; i < 8 && t && t[0] == '2'; i++)
      if (last[i][0] != live_rec[i * REC] || last[i][1] != live_rec[i * REC + 1] || last[i][2] != live_rec[i * REC + 4]) trace_people = true;
    for (int i = 0; i < 8; i++) last[i][0] = live_rec[i * REC], last[i][1] = live_rec[i * REC + 1], last[i][2] = live_rec[i * REC + 4];
    if (trace_people) {
      trace("step %ld, screen %d%s%s, player %d,%d", at, cur, live_init ? "" : " no initial", live_script ? " script" : "", rd16(gb, H_PLAYER_X), rd16(gb, H_PLAYER_Y));
      for (int i = 0; i < 8 && live_rec[i * REC] != 0xff; i++) {
        const uint8_t *r = &live_rec[i * REC];
        char h[REC * 3 + 1];
        for (int k = 0; k < REC; k++) snprintf(h + k * 3, 4, "%02x ", r[k]);
        trace("  live %d: %s", i, h);
      }
    }
  }
  machine_take(live, gb);
  PlayerAt at = player_at(gb);
  drawn_n = 0;
  for (int s = 0; s < 16; s++) {
    if (!w.g[s].state || s == cur) continue;
    run_ghost(gb, s, move, &at, &drawn[drawn_n]);
    drawn_n++;
  }
  if (drawn_n) {
    // the live machine again: its GB was never touched, its 64 KB come back
    memcpy(gb_mem, live->mem, sizeof gb_mem);
    gb->hung = false;
    gb->apu_lag = 0;
  }
  rd_block(gb, W_MAP_OBJECTS, w.records, MAP_OBJECTS_SIZE);
  drawn_id = id;
}

int world_ghosts(const WorldGhost **out) {
  *out = drawn;
  return drawn_n;
}

bool world_current(GB *gb) { return w.valid && drawn_id == map_id(gb); }
