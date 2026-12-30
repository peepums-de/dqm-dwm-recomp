// Diorama mode's scene (diorama.h): the map as a height field with colours, the sprites as cards, and
// what the game draws over the field, from the machine after a frame.
//
// The map: DWM keeps only the screen you're on in memory (wBGTileBuffer). The other screens of the
// map are made by running the game's own LoadCurrentMapScreen (0b:40ce) on the machine once per
// screen, with the player put in that screen, and reading back the tile numbers, the colour
// attributes and the palettes it leaves; then the machine is put back as it was. That happens when
// the map changes (or a story flag changes one of its screens), not every frame. The tile
// pictures are shared by the whole map and read live from video memory every frame, so animated
// tiles (water) move everywhere.
//
// Heights: a tile below the map's "lowest walkable tile" (byte 6 of the map record) is solid, the
// game's own collision rule. What kind of solid is guessed from its colours: blue is water (sunk),
// green is leaves (a dome), anything else a wall or furniture (a block 16 pixels tall).
#include "diorama/diorama.h"
#include "diorama/battle_fx.h"
#include "app/avatar.h"
#include "diorama/materials.h"
#include "diorama/chest_art.h"
#include "diorama/world.h"
#include "hooks/hooks.h"
#include <math.h>
#include <time.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "diorama/env_once.h"

enum {
  W_BG_ATTRS = 0xc200, W_BG_TILES = 0xc300, W_BG_PALS = 0xc797, W_OB_PALS = 0xc7d7,
  W_GAME_MODE = 0xc88a, W_MAP_CHANGE = 0xc88f, W_FIELD_STARTED = 0xc8ea, W_FIELD_FLAGS = 0xc8eb,
  W_SCREEN_INDEX = 0xc925, W_DUNGEON_FLOOR = 0xc939, W_FLOOR_LAYOUTS = 0xc940, W_FLOOR_EXIT = 0xc960,
  W_CUR_MAP = 0xc968, W_CUR_MAP_IS_FLOOR = 0xc969, W_STORY = 0xd92a, STORY_BYTES = 192,
  H_PLAYER_X = 0xff92, H_PLAYER_Y = 0xff95, H_MAP_W = 0xff9d, H_MAP_H = 0xff9f, H_SCROLL_X = 0xffb7, H_SCROLL_Y = 0xffbb,
  MAP_RECORDS = 0x26dd, FLOOR_RECORDS = 0x2a5d,
  FIELD_MODE = 1,
  FLAG_MESSAGE = 0x01, FLAG_MENU = 0x02, FLAG_SCROLL = 0x04, FLAG_SERVICE = 0x10, FLAG_WARP = 0x20, FLAG_BATTLE = 0x40,
  SCREEN_W = 160, SCREEN_H = 128, TW = 20, TH = 16,
};

// a tile's kind
// K_BANK: the dry part of a solid block that is mostly shore (a bank going down to the water);
// K_BUSH: a walkable clump of leaves (the player walks through it), lower than a tree
// (a trace's clock: Android has timespec_get from version 10 only)
static void trace_clock(struct timespec *t) {
#ifdef __ANDROID__
  clock_gettime(CLOCK_MONOTONIC, t);
#else
  timespec_get(t, TIME_UTC);
#endif
}
enum { K_VOID, K_FLOOR, K_WALL, K_WATER, K_LEAVES, K_BANK, K_BUSH, K_SKY };

typedef struct {
  bool ok;
  uint8_t tile[TH][TW], attr[TH][TW];
  uint16_t pal[32];
} Screen;

static struct {
  bool valid;
  uint64_t key;
  int w, h, sw, sh;           // the map in pixels and in screens
  uint8_t threshold;          // lowest walkable tile number
  bool table;                 // the map's tileset is in the material table (materials.h): mat holds it
  uint8_t mat[512];           // DIORAMA_TM_* by video memory bank << 8 | tile number
  uint8_t cut[512];           // a card tile's cut (materials.txt card.WAY): 0 the port's choice, else the way + 1; a low one's: 1 a counter
  bool has_cmask[512];        // a card tile's mask by hand (materials.h diorama_card_masks)
  bool ctop[512];             // a card tile in its prop's top row (diorama_card_masks top)
  uint8_t cprop[512];         // which thing's, for one that stands alone (diorama_card_masks prop)
  uint8_t cmask[512][8], cglow[512][8];
  uint8_t bank, entry;        // the tileset (the record's compressed tiles), for its models
  Screen s[16];
  uint32_t version;           // changes whenever a screen changed
  bool vram_ok;               // vram: the tile pictures as the game loads them for the map (no font
  uint8_t vram[2][0x1800];    // over them: HD Enhanced's colours when it starts with a message up)
} cache;

static const uint8_t *tile_vram[2];   // set: tile_pixels reads these instead of live video memory

static uint32_t built_version = ~0u;
static uint64_t coloured_key;
static uint8_t kind[(DIORAMA_MAX_H / 8) * (DIORAMA_MAX_W / 8)];

void diorama_scene_invalidate(void) { cache.valid = false; coloured_key = 0; }

// --- memory -----------------------------------------------------------------------------------------

static uint8_t rd(GB *gb, uint16_t a) {
  if (a >= 0xd000 && a < 0xe000 && gb->wram_mapped != 1) return gb->wram[1][a - 0xd000];
  return gb->mem[a];
}
static int rd16(GB *gb, uint16_t a) { return rd(gb, a) | rd(gb, (uint16_t)(a + 1)) << 8; }
static void wr(GB *gb, uint16_t a, uint8_t v) {
  if (a >= 0xd000 && a < 0xe000 && gb->wram_mapped != 1) gb->wram[1][a - 0xd000] = v;
  else gb->mem[a] = v;
}

static uint64_t fnv(uint64_t h, const void *p, size_t n) {
  const uint8_t *b = p;
  for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001b3ull;
  return h;
}

// everything that decides what the map's screens look like
static uint64_t map_key(GB *gb) {
  uint8_t k[8 + 16 + 1 + 8 + 4 + STORY_BYTES];
  int n = 0;
  k[n++] = rd(gb, W_CUR_MAP);
  k[n++] = rd(gb, W_CUR_MAP_IS_FLOOR);
  for (int i = 0; i < 16; i++) k[n++] = rd(gb, (uint16_t)(W_FLOOR_LAYOUTS + i));
  k[n++] = rd(gb, W_DUNGEON_FLOOR);
  for (int i = 0; i < 8; i++) k[n++] = rd(gb, (uint16_t)(W_FLOOR_EXIT + i));
  for (int i = 0; i < 4; i++) k[n++] = rd(gb, (uint16_t)(H_MAP_W + i));
  for (int i = 0; i < STORY_BYTES; i++) k[n++] = rd(gb, (uint16_t)(W_STORY + i));
  return fnv(0xcbf29ce484222325ull, k, (size_t)n);
}

// the screen the game holds right now (tile numbers, attributes, palettes from their buffers)
static void read_screen(GB *gb, Screen *s) {
  for (int y = 0; y < TH; y++)
    for (int x = 0; x < TW; x++) {
      s->tile[y][x] = rd(gb, (uint16_t)(W_BG_TILES + y * 32 + x));
      uint8_t a = rd(gb, (uint16_t)(W_BG_ATTRS + y * 16 + x / 2));
      s->attr[y][x] = (x & 1) ? a & 15 : a >> 4;
    }
  for (int i = 0; i < 32; i++) s->pal[i] = (uint16_t)rd16(gb, (uint16_t)(W_BG_PALS + i * 2));
  s->ok = true;
}

// Whether screen idx of the map exists: MapScreenTables (0b:4b43) has $ffff for a missing one, a
// generated floor $fx in wFloorScreenLayouts. A missing one must not be loaded: the game would
// unpack whatever the bad pointer points at, over memory.
static bool screen_exists(GB *gb, int map, bool floor, int idx) {
  if (floor) return (rd(gb, (uint16_t)(W_FLOOR_LAYOUTS + idx)) & 0xf0) != 0xf0;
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

// A screen the map doesn't have (a generated floor's unused screens, a map with a corner missing)
// is filled with the map's most common solid block (four tiles and their attributes), drawn in
// the palettes of a screen that has it: the sea round a beach floor, the rock round a cave, a
// castle's wall, instead of a hole down to nothing.
static void fill_missing_screens(void) {
  enum { MAXB = 64 };
  struct { uint8_t t[4], a[4]; int n, screen; } seen[MAXB];
  int nseen = 0, missing = 0;
  for (int sy = 0; sy < cache.sh; sy++)
    for (int sx = 0; sx < cache.sw; sx++) {
      const Screen *s = &cache.s[sy * 4 + sx];
      if (!s->ok) { missing++; continue; }
      for (int by = 0; by < TH / 2; by++)
        for (int bx = 0; bx < TW / 2; bx++) {
          if (s->tile[by * 2 + 1][bx * 2 + 1] >= cache.threshold) continue;   // walkable
          uint8_t t[4], a[4];
          for (int q = 0; q < 4; q++) t[q] = s->tile[by * 2 + q / 2][bx * 2 + q % 2], a[q] = s->attr[by * 2 + q / 2][bx * 2 + q % 2];
          int k = 0;
          while (k < nseen && (memcmp(seen[k].t, t, 4) || memcmp(seen[k].a, a, 4))) k++;
          if (k == nseen) {
            if (nseen == MAXB) continue;
            memcpy(seen[k].t, t, 4), memcpy(seen[k].a, a, 4), seen[k].n = 0, seen[k].screen = sy * 4 + sx, nseen++;
          }
          seen[k].n++;
        }
    }
  if (!missing || !nseen) return;
  int best = 0;
  for (int k = 1; k < nseen; k++)
    if (seen[k].n > seen[best].n) best = k;
  for (int sy = 0; sy < cache.sh; sy++)
    for (int sx = 0; sx < cache.sw; sx++) {
      Screen *s = &cache.s[sy * 4 + sx];
      if (s->ok) continue;
      for (int y = 0; y < TH; y++)
        for (int x = 0; x < TW; x++) {
          int q = (y & 1) * 2 + (x & 1);
          s->tile[y][x] = seen[best].t[q], s->attr[y][x] = seen[best].a[q];
        }
      memcpy(s->pal, cache.s[seen[best].screen].pal, sizeof s->pal);
      s->ok = true;
    }
}

// A routine of the game's bank $0b on the machine, no interrupt taken meanwhile: it does `ei` (round
// WaitVRAM), and the vertical blank's handler would run a field frame in the middle of it (with a
// service's menu coming up it never came back). The frame may also have ended with the game in the
// middle of unpacking something: its unpacker waits for wDecompressBusy, which nothing would clear
// here (Pulio's farm: every screen of the map failed, and the picture was the game's own).
static bool map_call(GB *gb, uint8_t entry) {
  enum { W_DECOMPRESS_BUSY = 0xda78 };
  uint8_t ie = gb->mem[0xffff];
  gb->mem[0xffff] = 0;
  wr(gb, W_DECOMPRESS_BUSY, 0);
  gb->h = 0x0b, gb->l = entry;
  bool ok = gb_call(gb, 0x0010, 2000000) && !gb->hung;
  gb->mem[0xffff] = ie;
  return ok;
}

// Every screen of the map, by the game's own LoadCurrentMapScreen on the machine, then put back.
static bool load_map(GB *gb) {
  int w = rd16(gb, H_MAP_W), h = rd16(gb, H_MAP_H);
  if (w < SCREEN_W || h < SCREEN_H || w > DIORAMA_MAX_W || h > DIORAMA_MAX_H) return false;
  size_t n = gb_state_size();
  uint8_t *saved = malloc(n);
  if (!saved) return false;
  gb_state_save(gb, saved);
  int map = rd(gb, W_CUR_MAP);
  bool floor = rd(gb, W_CUR_MAP_IS_FLOOR) != 0;
  size_t rec = (size_t)(floor ? FLOOR_RECORDS : MAP_RECORDS) + (size_t)(map & (floor ? 15 : 127)) * 8;
  cache.threshold = rec + 6 < gb->rom_size ? gb->rom[rec + 6] : 0x30;
  // the tiles' materials, when the tileset the record names (bank, entry) is in the table
  cache.table = false;
  memset(cache.mat, 0, sizeof cache.mat);
  memset(cache.cut, 0, sizeof cache.cut);
  memset(cache.has_cmask, 0, sizeof cache.has_cmask);
  memset(cache.ctop, 0, sizeof cache.ctop);
  cache.bank = rec + 1 < gb->rom_size ? gb->rom[rec + 1] : 0, cache.entry = rec < gb->rom_size ? gb->rom[rec] : 0;
  for (size_t i = 0; rec + 1 < gb->rom_size && i < sizeof diorama_tilesets / sizeof diorama_tilesets[0]; i++) {
    const DioramaTileset *t = &diorama_tilesets[i];
    if (t->bank != gb->rom[rec + 1] || t->entry != gb->rom[rec]) continue;
    cache.table = true;
    for (int k = 0; k < t->count; k++) {
      uint16_t e = diorama_tile_materials[t->start + k];
      cache.mat[e & 511] = (uint8_t)((e >> 9) & 15);
      cache.cut[e & 511] = (uint8_t)(e >> 13);
    }
    for (size_t q = 0; q < sizeof diorama_card_masks / sizeof diorama_card_masks[0]; q++) {
      const DioramaCardMask *cm = &diorama_card_masks[q];
      if (cm->bank != t->bank || cm->entry != t->entry) continue;   // (tile 0 with an empty top row is a tile too: 32's mountains, 12-22, round 19)
      cache.has_cmask[cm->key & 511] = true;
      cache.ctop[cm->key & 511] = cm->top;
      cache.cprop[cm->key & 511] = cm->prop;
      memcpy(cache.cmask[cm->key & 511], cm->rows, 8);
      memcpy(cache.cglow[cm->key & 511], cm->glow, 8);
    }
  }
  cache.w = w, cache.h = h;
  cache.sw = (w + SCREEN_W - 1) / SCREEN_W, cache.sh = (h + SCREEN_H - 1) / SCREEN_H;
  if (cache.sw > 4) cache.sw = 4;
  if (cache.sh > 4) cache.sh = 4;
  memset(cache.s, 0, sizeof cache.s);
  // the map's tile pictures: live video memory, or with a message, a menu or a service's window up
  // (their letters lie over some of them) as the game loads them again when a menu closes
  // (LoadMapTilesetAndSize, entry 1)
  bool lettered = (rd(gb, W_FIELD_FLAGS) & (FLAG_MESSAGE | FLAG_MENU | FLAG_SERVICE)) != 0;
  cache.vram_ok = !lettered || map_call(gb, 1);
  for (int b = 0; b < 2; b++) memcpy(cache.vram[b], gb_vram_bank(gb, b), 0x1800);
  for (int sy = 0; sy < cache.sh; sy++)
    for (int sx = 0; sx < cache.sw; sx++) {
      if (!screen_exists(gb, map, floor, sy * 4 + sx)) continue;
      gb_state_load(gb, saved, n);              // each from the machine as it was
      int px = sx * SCREEN_W + SCREEN_W / 2, py = sy * SCREEN_H + SCREEN_H / 2;
      wr(gb, H_PLAYER_X, (uint8_t)px);
      wr(gb, H_PLAYER_X + 1, (uint8_t)(px >> 8));
      wr(gb, H_PLAYER_Y, (uint8_t)py);
      wr(gb, H_PLAYER_Y + 1, (uint8_t)(py >> 8));
      wr(gb, W_FIELD_FLAGS, 0);                                      // bits 1 and 3 skip the tiles
      wr(gb, W_FIELD_STARTED, rd(gb, W_FIELD_STARTED) & 0x7f);      // so does bit 7 here
      if (map_call(gb, 2)) read_screen(gb, &cache.s[sy * 4 + sx]);
    }
  gb_state_load(gb, saved, n);
  free(saved);
  fill_missing_screens();
  // (screens nobody comes to, materials.txt empty=: the dark outside, the tile in the corner of the first of the others)
  for (size_t k = 0; cache.table && cache.bank && k < sizeof diorama_empty_screens / sizeof diorama_empty_screens[0]; k++)
    for (int i = 0; i < 16 && diorama_empty_screens[k].bank == cache.bank && diorama_empty_screens[k].entry == cache.entry; i++)
      if (diorama_empty_screens[k].screens >> i & 1 && cache.s[i].ok) {
        int from = 0;
        while (from < 15 && (diorama_empty_screens[k].screens >> from & 1 || !cache.s[from].ok)) from++;
        const Screen *o = &cache.s[from];
        memset(cache.s[i].tile, o->tile[0][0], sizeof cache.s[i].tile), memset(cache.s[i].attr, o->attr[0][0], sizeof cache.s[i].attr);
        memcpy(cache.s[i].pal, o->pal, sizeof o->pal);
      }
  cache.version++;
  return true;
}

// --- the plane --------------------------------------------------------------------------------------

static void raw_rgb(uint16_t c, int *r, int *g, int *b) { *r = c & 31, *g = (c >> 5) & 31, *b = (c >> 10) & 31; }

// a tile's 64 colour numbers, from live video memory
static void tile_pixels(GB *gb, uint8_t lcdc, uint8_t t, int bank, uint8_t out[64]) {
  uint16_t addr = (lcdc & 0x10) ? (uint16_t)(0x8000 + t * 16) : (uint16_t)(0x9000 + (int8_t)t * 16);
  const uint8_t *d = (tile_vram[bank] ? tile_vram[bank] : gb_vram_bank(gb, bank)) + (addr - 0x8000);
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++) {
      int bit = 7 - x;
      out[y * 8 + x] = (uint8_t)((((d[y * 2 + 1] >> bit) & 1) << 1) | ((d[y * 2] >> bit) & 1));
    }
}

static int imin(int a, int b) { return a < b ? a : b; }

// the material of map tile (tx, ty) from the table (DIORAMA_TM_NONE without one)
static int tile_mat(int tx, int ty) {
  const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
  if (!cache.table || !s->ok) return DIORAMA_TM_NONE;
  return cache.mat[((s->attr[ty % TH][tx % TW] >> 3) & 1) << 8 | s->tile[ty % TH][tx % TW]];
}
// the map tile's key (video memory bank << 8 | tile number), -1 where no screen is
static int tile_key(int tx, int ty) {
  const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
  if (!s->ok) return -1;
  return ((s->attr[ty % TH][tx % TW] >> 3) & 1) << 8 | s->tile[ty % TH][tx % TW];
}
// how many of the 16 x 16 block's four tiles are of material m
static int block_mats(int bx, int by, int m) {
  int n = 0;
  for (int q = 0; q < 4; q++) n += tile_mat(bx * 2 + q % 2, by * 2 + q / 2) == m;
  return n;
}

static int lum5(uint16_t c) { int r, g, b; raw_rgb(c, &r, &g, &b); return r * 3 + g * 6 + b; }   // 0..310

// The kinds of the tiles and the heights of every pixel.
// a tile's colour sums (5-bit channels times 64): water blue
// water is a strong blue, red under half the blue (0 to 3 of 31 against 17 to 31 on the levels seen),
// or a pale cyan, green as strong as blue (foamy shallows: 15 to 18, 28, 28). Blue-grey mountains
// (red 11 to 14, green 13 to 16, blue 17 to 21) are rock
static bool watery(const int *c) {
  return c[2] > c[0] + 6 * 64 && c[2] * 4 >= c[1] * 3 && (c[2] > c[0] * 2 || c[1] * 10 >= c[2] * 9);
}
// a strong leaf green (a bush; sand and pale grass are a little green too)
static bool bushy(const int *c) { return c[1] > c[0] + 7 * 64 && c[1] > c[2] + 7 * 64; }
// a table's post: a solid block, solid behind it, walkable in front of it and not solid on
// either side (a building's wall goes on)
static bool front_post(int TWm, int BW, int bx, int by) {
#define BK(x, y) kind[((y) * 2) * TWm + (x) * 2]
  return BK(bx, by) == K_WALL && BK(bx, by - 1) == K_WALL && BK(bx, by + 1) == K_FLOOR &&
         (bx == 0 || BK(bx - 1, by) != K_WALL) && (bx + 1 >= BW || BK(bx + 1, by) != K_WALL);
#undef BK
}

// whether two 16 x 16 blocks' colours are far apart (a table's panel, not the floor going on)
static bool block_unlike(const int (*sum)[3], int TWm, int ax, int ay, int bx, int by) {
  int d = 0;
  for (int c = 0; c < 3; c++) {
    int a = 0, b = 0;
    for (int q = 0; q < 4; q++) {
      a += sum[(ay * 2 + q / 2) * TWm + ax * 2 + q % 2][c];
      b += sum[(by * 2 + q / 2) * TWm + bx * 2 + q % 2][c];
    }
    d += abs(a - b) / 4;
  }
  return d > 24 * 64;
}

// the 16 x 16 block's four tiles and their attributes, as one number (two blocks drawn alike)
static uint64_t block_tiles(int bx, int by) {
  uint64_t sig = 0;
  for (int q = 0; q < 4; q++) {
    int tx = bx * 2 + q % 2, ty = by * 2 + q / 2;
    const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
    sig = sig << 16 | (uint64_t)(s->tile[ty % TH][tx % TW] << 8 | s->attr[ty % TH][tx % TW]);
  }
  return sig;
}

// The material table's shapes (materials.h). A wall block with a low tile is a ledge a few pixels
// high (a pool's rim, a pillar's plinth), not a wall. A column of standing-furniture tiles is one
// picture of something standing (a bookshelf, a chest of drawers): a box as tall as the picture and
// a tile deep at its foot, the picture upright on its front (diorama_gl.c, DioramaScene.stand); the
// ground behind it is level, hidden by it. A model (a throne) is shaped in 3D: a height per tile,
// its picture over it, and the background round its top and sides cut away to the floor.
enum { LOW_H = 3 };
static struct { int x0, y0, x1, y1; } model_at[8];   // the models on this map (map pixels)
static int models;
static uint8_t model_cut[DIORAMA_MAX_W * DIORAMA_MAX_H];    // a model's pixels cut away (its background)

// map pixel (x, y)'s colour as the game stores it (15 bits), 0x8000 where no screen
static uint16_t map_colour(GB *gb, uint8_t lcdc, int x, int y) {
  const Screen *s = &cache.s[(y / 8 / TH) * 4 + x / 8 / TW];
  if (!s->ok) return 0x8000;
  uint8_t t = s->tile[(y / 8) % TH][(x / 8) % TW], a = s->attr[(y / 8) % TH][(x / 8) % TW], px[64];
  tile_pixels(gb, lcdc, t, (a >> 3) & 1, px);
  return s->pal[(a & 7) * 4 + px[(y % 8) * 8 + x % 8]];
}

// A piece of furniture's background (a model's, a prop's; tools/tiles/tiles.py cut_background is
// the same rule): the colour most of its picture's top row and sides are, cut away where it reaches
// in from them (the same colour inside its outline stays; its foot stands on the ground, not an
// edge the background comes in from). The picture: map pixels x0, y0, w x h (at most CUT_MAX
// square); cut: w x h, true where cut away.
enum { CUT_MAX = 160 };   // (a whole screen: the arenas, 52 and 5d; round 23)
static void cut_background(GB *gb, uint8_t lcdc, int x0, int y0, int w, int h, bool *cut) {
  static uint16_t c[CUT_MAX * CUT_MAX];
  static int stack[CUT_MAX * CUT_MAX];
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) c[y * w + x] = map_colour(gb, lcdc, x0 + x, y0 + y);
  uint16_t bg = 0;
  int best = 0;
  for (int k = 0; k < w + 2 * h; k++) {
    uint16_t e = k < w ? c[k] : c[((k - w) / 2) * w + ((k - w) % 2 ? w - 1 : 0)];
    int n = 0;
    for (int x = 0; x < w; x++) n += c[x] == e;
    for (int y = 0; y < h; y++) n += (c[y * w] == e) + (c[y * w + w - 1] == e);
    if (n > best) best = n, bg = e;
  }
  int top = 0;
  memset(cut, 0, sizeof *cut * (size_t)w * h);
#define SEED(X, Y) do { int p_ = (Y) * w + (X); if (!cut[p_] && c[p_] == bg) cut[p_] = true, stack[top++] = p_; } while (0)
  for (int x = 0; x < w; x++) SEED(x, 0);
  for (int y = 0; y < h; y++) {
    SEED(0, y);
    SEED(w - 1, y);
  }
  while (top) {
    int p = stack[--top], x = p % w, y = p / w;
    if (x > 0) SEED(x - 1, y);
    if (x + 1 < w) SEED(x + 1, y);
    if (y > 0) SEED(x, y - 1);
    if (y + 1 < h) SEED(x, y + 1);
  }
#undef SEED
}

// where a piece of furniture's top-left tile is (anchor: video memory bank << 8 | tile number)
static bool anchor_at(int tx, int ty, uint16_t anchor) {
  const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
  return s->ok && (((s->attr[ty % TH][tx % TW] >> 3) & 1) << 8 | s->tile[ty % TH][tx % TW]) == anchor;
}

// all of a w x h piece's tiles from (tx, ty), top row first (0xffff: any tile, or none; KEY_CROWD: any
// tile, but the piece's: a seat of the arena's stands, whoever sits there or nobody; 12-23, round 23)
enum { KEY_ANY = 0xffff, KEY_CROWD = 0xfffe };
static bool keys_at(int tx, int ty, int w, int h, const uint16_t *keys) {
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      if (keys[j * w + i] < KEY_CROWD && !anchor_at(tx + i, ty + j, keys[j * w + i])) return false;
  return true;
}

// Each model of the map's tileset wherever its top-left tile is: its heights, its background cut
// away to the floor.
static void shape_models(DioramaScene *v, GB *gb, uint8_t lcdc) {
  int W = v->w, TWm = W / 8, THm = v->h / 8;
  static bool cut[CUT_MAX * CUT_MAX];
  for (size_t m = 0; m < sizeof diorama_models / sizeof diorama_models[0]; m++) {
    const DioramaModel *md = &diorama_models[m];
    if (!md->w || md->bank != cache.bank || md->entry != cache.entry || md->w * 8 > CUT_MAX || md->h * 8 > CUT_MAX) continue;
    for (int ty = 0; ty + md->h <= THm; ty++)
      for (int tx = 0; tx + md->w <= TWm; tx++) {
        if (!anchor_at(tx, ty, md->anchor)) continue;
        int x0 = tx * 8, y0 = ty * 8, w = md->w * 8, h = md->h * 8;
        cut_background(gb, lcdc, x0, y0, w, h, cut);
        for (int y = 0; y < h; y++)
          for (int x = 0; x < w; x++) {
            int i = (y0 + y) * W + x0 + x;
            model_cut[i] = cut[y * w + x];
            v->height[i] = (int8_t)(cut[y * w + x] ? 0 : md->height[(y / 8) * md->w + x / 8]);
          }
        if (models < (int)(sizeof model_at / sizeof model_at[0]))
          model_at[models].x0 = x0, model_at[models].y0 = y0, model_at[models].x1 = x0 + w, model_at[models].y1 = y0 + h, models++;
      }
  }
}

const DioramaPropVert *diorama_prop_mesh(int id, int *n) {
  if (id < 0 || id >= (int)(sizeof diorama_props / sizeof diorama_props[0]) || !diorama_props[id].count) return *n = 0, NULL;
  *n = (int)diorama_props[id].count;
  return &diorama_prop_verts[diorama_props[id].first];
}
int diorama_chest_prop(bool open) { return open ? DIORAMA_CHEST_OPEN : DIORAMA_CHEST_SHUT; }
bool diorama_prop_stood_on(int id) { return id >= 0 && id < (int)(sizeof diorama_props / sizeof diorama_props[0]) && diorama_props[id].tops; }

// What a figure stands on where a prop is (a throne's walkable seat: the game lets you walk there,
// so its figure stands on the mesh's top, not in it): per map pixel, the top of the props' meshes
// there (their upward faces, the highest), eased off round them a pixel of height per RAMP_RISE
// so a figure steps up and down rather than jumping. Built with the props (shape_props).
enum { RAMP_RISE = 2 };
static uint8_t prop_top[DIORAMA_MAX_W * DIORAMA_MAX_H], prop_own[DIORAMA_MAX_W * DIORAMA_MAX_H];   // prop_own: without the ramps

static void prop_tops(DioramaScene *v) {
  int W = v->w, H = v->h;
  memset(prop_top, 0, (size_t)W * H);
  if (!v->props) return;
  for (int k = 0; k < v->props; k++) {
    int n;
    // (a wall's torch, a house: nobody stands on it; its ramp lifted whoever walked by the wall)
    if (diorama_props[v->prop[k].id].wall || !diorama_props[v->prop[k].id].tops) continue;
    const DioramaPropVert *m = diorama_prop_mesh(v->prop[k].id, &n);
    float ox = v->prop[k].x, oz = v->prop[k].z;
    for (int t = 0; t + 2 < n; t += 3) {
      const DioramaPropVert *a = &m[t], *b = &m[t + 1], *c = &m[t + 2];
      if (a->ny + b->ny + c->ny < 0.9f) continue;   // (tops only: walls stand on a line)
      float ax = ox + a->x, az = oz + a->z, bx = ox + b->x, bz = oz + b->z, cx = ox + c->x, cz = oz + c->z;
      float d = (bx - ax) * (cz - az) - (cx - ax) * (bz - az);
      if (fabsf(d) < 1e-3f) continue;
      int x0 = (int)floorf(fminf(ax, fminf(bx, cx))), x1 = (int)ceilf(fmaxf(ax, fmaxf(bx, cx)));
      int z0 = (int)floorf(fminf(az, fminf(bz, cz))), z1 = (int)ceilf(fmaxf(az, fmaxf(bz, cz)));
      for (int z = z0 < 0 ? 0 : z0; z < z1 && z < H; z++)
        for (int x = x0 < 0 ? 0 : x0; x < x1 && x < W; x++) {
          float px = x + 0.5f, pz = z + 0.5f;
          float wb = ((px - ax) * (cz - az) - (cx - ax) * (pz - az)) / d;
          float wc = ((bx - ax) * (pz - az) - (px - ax) * (bz - az)) / d;
          if (wb < 0 || wc < 0 || wb + wc > 1) continue;
          float y = a->y + (b->y - a->y) * wb + (c->y - a->y) * wc;
          int hy = (int)lroundf(fminf(fmaxf(y, 0), 120)), most = diorama_props[v->prop[k].id].tops & 63;
          if (most > 1 && hy > most) continue;   // (its seat: never up on its back)
          if (hy > prop_top[z * W + x]) prop_top[z * W + x] = (uint8_t)hy;
        }
    }
  }
  // the ramps: two sweeps of a distance transform, falling RAMP_RISE a pixel (4 ways); over the ground
  // only: a seat's own top stays level up to its back (12-22, 1b's big monster stood halfway up the back)
  memcpy(prop_own, prop_top, (size_t)W * H);
#define EASE(I, J) do { int e_ = prop_top[J] - RAMP_RISE; if (e_ > prop_top[I]) prop_top[I] = (uint8_t)e_; } while (0)
  for (int z = 0; z < H; z++)
    for (int x = 0; x < W; x++) {
      if (x > 0) EASE(z * W + x, z * W + x - 1);
      if (z > 0) EASE(z * W + x, (z - 1) * W + x);
    }
  for (int z = H - 1; z >= 0; z--)
    for (int x = W - 1; x >= 0; x--) {
      if (x < W - 1) EASE(z * W + x, z * W + x + 1);
      if (z < H - 1) EASE(z * W + x, (z + 1) * W + x);
    }
  for (int i = 0; i < W * H; i++)
    if (prop_own[i]) prop_top[i] = prop_own[i];
#undef EASE
}

// A prop's flame (12-22, round 19): the pixels its tile's hand mask (diorama_card_masks) has glowing. Its
// mesh's flame faces show only those (diorama.h DioramaPropVert).
static int prop_mask(int x, int y) {   // 0 cut away, 1 the thing, 2 its flame, -1 no mask
  const Screen *s = &cache.s[(y / 8 / TH) * 4 + x / 8 / TW];
  int key = tile_key(x / 8, y / 8);
  if (!s->ok || key < 0 || !cache.has_cmask[key]) return -1;
  int a = s->attr[(y / 8) % TH][(x / 8) % TW];
  int r = a & 0x40 ? 7 - y % 8 : y % 8, b = a & 0x20 ? x % 8 : 7 - x % 8;
  return (cache.cglow[key][r] >> b) & 1 ? 2 : (cache.cmask[key][r] >> b) & 1;
}
static bool prop_flame(int x, int y) { return prop_mask(x, y) == 2; }
static bool prop_bare(int x, int y) { return prop_mask(x, y) == 0; }

// whether tile (i, j) of a prop is its own (not one its keys leave open: the ground or a tree round it)
static bool prop_owns(const DioramaProp *pd, int i, int j) { return !pd->keys || pd->keys[j * pd->w + i] != 0xffff; }

// Each prop of the map's tileset wherever its top-left tile is (and, picked from a sheet, all its
// tiles): the ground under it level (its
// mesh stands on it, diorama_gl.c), its background (as trimmed in the studio, or the port's own rule)
// marked in model_cut when the prop cuts it away.
static void shape_props(DioramaScene *v, GB *gb, uint8_t lcdc) {
  int W = v->w, TWm = W / 8, THm = v->h / 8;
  static bool cut[CUT_MAX * CUT_MAX];
  for (size_t m = 0; m < sizeof diorama_props / sizeof diorama_props[0]; m++) {
    const DioramaProp *pd = &diorama_props[m];
    if (!pd->count || pd->bank != cache.bank || pd->entry != cache.entry || pd->w * 8 > CUT_MAX || pd->h * 8 > CUT_MAX) continue;
    for (int ty = 0; ty + pd->h <= THm; ty++)
      for (int tx = 0; tx + pd->w <= TWm; tx++) {
        if ((pd->anchor < KEY_CROWD && !anchor_at(tx, ty, pd->anchor)) || v->props >= (int)(sizeof v->prop / sizeof v->prop[0])) continue;
        if (pd->keys && !keys_at(tx, ty, pd->w, pd->h, pd->keys)) continue;
        int x0 = tx * 8, y0 = ty * 8, w = pd->w * 8, h = pd->h * 8;
        // the background: as trimmed in the studio, or the port's own rule
        if (pd->cut && pd->mask) {
          int rb = (w + 7) / 8;
          for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) cut[y * w + x] = (pd->mask[y * rb + x / 8] >> (7 - x % 8)) & 1;
        } else if (pd->cut) cut_background(gb, lcdc, x0, y0, w, h, cut);
        else memset(cut, 0, sizeof cut[0] * (size_t)w * h);
        for (int y = 0; y < h; y++)
          for (int x = 0; x < w; x++) {
            int i = (y0 + y) * W + x0 + x;
            if (!prop_owns(pd, x / 8, y / 8)) continue;
            model_cut[i] = cut[y * w + x];
            // (hung on a wall, 23's torches: the wall keeps its shape; 12-22, round 19)
            if (!pd->wall) v->height[i] = pd->pave == 3 ? DIORAMA_VOID : 0;   // (3: nothing there but its mesh, 08's roots)
          }
        // (the ground in a 16 x 16 block the game blocks for the building's sake: no wall of its own; a
        // stub of ground stood up by the church's cross)
        for (int j = 0; j < pd->h && pd->keys && !pd->wall && pd->pave != 3; j++)
          for (int c = 0; c < pd->w; c++)
            for (int q = 0; q < 4 && prop_owns(pd, c, j); q++) {
              int gx = (tx + c) / 2 * 2 + q % 2, gy = (ty + j) / 2 * 2 + q / 2;
              if (gx >= TWm || gy >= THm || kind[gy * TWm + gx] != K_WALL || tile_mat(gx, gy) != DIORAMA_TM_NONE) continue;
              for (int p = 0; p < 64; p++) v->height[(gy * 8 + p / 8) * W + gx * 8 + p % 8] = 0;
            }
        int k = v->props++;
        v->bare |= pd->pave == 3;
        v->prop[k].x = (int16_t)x0, v->prop[k].z = (int16_t)y0, v->prop[k].w = (int16_t)w, v->prop[k].h = (int16_t)h;
        v->prop[k].id = (int16_t)m;
        // (a card all in its tiles is the prop's: 3f's fires on the roofs; 12-22, round 19)
        for (int c = 0; c < v->cards;) {
          int cx0 = v->card[c].x0, cx1 = v->card[c].x1, cz0 = v->card[c].z - v->card[c].h, cz1 = v->card[c].z;
          bool own = cx0 >= x0 && cx1 <= x0 + w && cz0 >= y0 && cz1 <= y0 + h;
          for (int y = cz0; y < cz1 && own; y += 8)
            for (int x = cx0; x < cx1 && own; x += 8) own = prop_owns(pd, (x - x0) / 8, (y - y0) / 8);
          if (own) v->card[c] = v->card[--v->cards];
          else c++;
        }
        // (nor a counter's front read into a row of its tiles: 2f's stools before the table; 12-23, round 23)
        for (int c = 0; c < v->fronts;) {
          int fx = v->front[c].x0 > x0 ? v->front[c].x0 : x0, fz = v->front[c].z;
          bool own = fx < v->front[c].x1 && fx < x0 + w && fz >= y0 && fz < y0 + h && prop_owns(pd, (fx - x0) / 8, (fz - y0) / 8);
          if (own) v->front[c] = v->front[--v->fronts];
          else c++;
        }
        // (nor a door set in its wall: the prop has it)
        for (int c = 0; c < v->stands && !pd->wall;) {
          int zt = v->stand[c].z - v->stand[c].inset;
          bool own = v->stand[c].inset && v->stand[c].x0 >= x0 && v->stand[c].x1 <= x0 + w && zt >= y0 && v->stand[c].z <= y0 + h &&
                     prop_owns(pd, (v->stand[c].x0 - x0) / 8, (zt - y0) / 8);
          if (own) v->stand[c] = v->stand[--v->stands];
          else c++;
        }
      }
  }
  prop_tops(v);
}

// A cloud drawn over the picture (material cloud): the nearest tile two, four ... tiles away (the same
// place in a 16 x 16 block) that is no cloud, what is behind it. (tx, ty) in, the tile out.
// With a levels file's roles, mist on bark takes plain bark (never a sign, banner or leaves beside
// it) and a cloud in the sky takes sky.
static char role_at(int tx, int ty);
static void cloud_base(int *tx, int *ty) {
  int TWm = cache.sw * TW, THm = cache.sh * TH;
  char want = role_at(*tx, *ty) == 'm' ? 'f' : role_at(*tx, *ty) == 'v' ? 'v' : 0;
  for (int d = 2; d <= 16; d += 2)
    for (int k = 0; k < 4; k++) {
      int x = *tx + (k == 0 ? -d : k == 1 ? d : 0), y = *ty + (k == 2 ? -d : k == 3 ? d : 0);
      if (x < 0 || y < 0 || x >= TWm || y >= THm || tile_key(x, y) < 0 || tile_mat(x, y) == DIORAMA_TM_CLOUD) continue;
      if (want && role_at(x, y) != want) continue;
      *tx = x, *ty = y;
      return;
    }
}

// Oblique maps (a tileset with face tiles): the picture is the world seen from the front and above,
// a point at height y on ground row z drawn at row z - y. Read each pixel column from the bottom up:
// walkable rows are ground at the level reached; face rows (a cliff, a wall's front, a ladder) stand
// up, each raising the level a pixel, so the ledge above a cliff sits on its top; other solid rows (a
// wall's top, a tree's crown) are flat at the level; ground after them drops back to the level in
// front of the wall. Sky rows rise like a face but are not drawn (the sky colour is behind).
// height[] holds the ground's rows (each picture row lands on row + its level), lift[] each picture
// pixel's level. Ground the column leaves out (behind a wall, past a face's top) keeps the height of
// the ground in front of it.
// 1: face tiles listed; 2: every solid tile not listed is a face (materials.txt "oblique")
static bool room_tileset(void);
static bool hedge_foot(const DioramaScene *v, int tx, int ty);
static int oblique_tileset(void) {
  if (!cache.table) return 0;
  for (size_t i = 0; i < sizeof diorama_oblique_tilesets / sizeof diorama_oblique_tilesets[0]; i++)
    if (diorama_oblique_tilesets[i][0] == cache.bank && diorama_oblique_tilesets[i][1] == cache.entry && cache.bank) return 2;
  for (int k = 0; k < 512; k++)
    if (cache.mat[k] == DIORAMA_TM_FACE || cache.mat[k] == DIORAMA_TM_LADDER) return 1;
  return 0;
}

static void apply_levels(DioramaScene *v, const DioramaLevels *L, uint8_t *cls, int16_t *plane, uint8_t *orphan);
static void apply_tree(DioramaScene *v, const DioramaLevels *L, uint8_t *cls, int16_t *plane);
static void seed_levels(const DioramaScene *v, const uint8_t *cls, int map, const char *path);

// the map's levels file (tools/tiles/levels/MM.txt, materials.h diorama_levels), if it has one
//
// Its grids are by position, made from one picture of each screen; a screen has others (a stall put up, a
// door open, a warp: the story picks one, coverage.py). What is really there is told by the screen's own
// tiles: the version with the most blocks the same gives its grids, and a block that is not that
// version's takes its tile numbers' roles (12-23, round 23: 02's stall and 04's bridge were built as the
// open sky the first picture has there).
static uint8_t shore[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];   // levels_of: a leaf tile that lies flat (role s; an r everywhere else)

static uint16_t block_sig(const Screen *s, int b) {
  uint32_t h = 0x811c9dc5u;
  for (int p = 0; p < 2; p++)
    for (int q = 0; q < 4; q++) h = (h ^ (p ? s->attr : s->tile)[b / 10 * 2 + q / 2][b % 10 * 2 + q % 2]) * 0x01000193u;
  return (uint16_t)(h >> 16 ^ h);
}

static const DioramaLevels *levels_of(int map, int tw, int th) {
  static DioramaLevels cur;
  static char grid[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8) + 1], roles[sizeof grid];
  const DioramaLevels *L = NULL;
  for (size_t i = 0; i < sizeof diorama_levels / sizeof *diorama_levels && !L; i++)
    if (diorama_levels[i].grid && diorama_levels[i].map == map && diorama_levels[i].w == tw && diorama_levels[i].h == th) L = &diorama_levels[i];
  if (!L || !L->roles) return L;
  const char *by_key = NULL;
  for (size_t i = 0; i < sizeof diorama_levels_keys / sizeof *diorama_levels_keys && !by_key; i++)
    if (diorama_levels_keys[i].role && diorama_levels_keys[i].map == map) by_key = diorama_levels_keys[i].role;
  memcpy(grid, L->grid, (size_t)(tw * th)), memcpy(roles, L->roles, (size_t)(tw * th));
  for (int sy = 0; sy < cache.sh; sy++)
    for (int sx = 0; sx < cache.sw; sx++) {
      const Screen *s = &cache.s[sy * 4 + sx];
      if (!s->ok) continue;
      const DioramaLevelsScreen *hit = NULL;
      int most = -1;
      for (size_t i = 0; i < sizeof diorama_levels_screens / sizeof *diorama_levels_screens; i++) {
        const DioramaLevelsScreen *e = &diorama_levels_screens[i];
        if (e->map != map || e->x != sx || e->y != sy) continue;
        int n = 0;
        for (int b = 0; b < 80; b++) n += e->sig[b] == block_sig(s, b);
        if (n > most) most = n, hit = e;
      }
      if (most < 0) continue;   // (a screen the map hasn't, filled from the others)
      if (getenv("DWM_LEVELS_TRACE")) fprintf(stderr, "levels: map %02x screen %d,%d %s, %d of 80 blocks the same\n", map, sx, sy, hit->grid ? "another version" : "first version", most);
#define AT(x, y) ((sy * TH + (y)) * tw + sx * TW + (x))
      for (int i = 0; i < TH * TW && hit->grid; i++)
        grid[AT(i % TW, i / TW)] = hit->grid[i], roles[AT(i % TW, i / TW)] = hit->roles[i];
      for (int k = 0; k < TH * TW && most < 80; k++) {
        int x = k % TW, y = k / TW, i = AT(x, y);
        if (hit->sig[y / 2 * 10 + x / 2] == block_sig(s, y / 2 * 10 + x / 2)) continue;
        char r = by_key ? by_key[((s->attr[y][x] >> 3) & 1) << 8 | s->tile[y][x]] : '.';
        if (r == '.') r = s->tile[y][x] >= cache.threshold ? 'g' : roles[i] == 'v' ? 'f' : roles[i];   // (never open sky by itself)
        if (r == roles[i] && grid[i] != '?') continue;
        roles[i] = r;
        if (r == 'v') { grid[i] = '.'; continue; }
        char near = 0;   // the level of the nearest tile that has one
        for (int d = 0; d < tw + th && !near; d++) {
          const int nx[4] = {-d, d, 0, 0}, ny[4] = {0, 0, d, -d};
          for (int q = 0; q < 4 && !near; q++) {
            int gx = sx * TW + x + nx[q], gy = sy * TH + y + ny[q];
            if (gx >= 0 && gy >= 0 && gx < tw && gy < th && grid[gy * tw + gx] >= 'A' && grid[gy * tw + gx] <= 'Z') near = grid[gy * tw + gx];
          }
        }
        grid[i] = near ? near : '?';
      }
#undef AT
    }
  for (int i = 0; i < tw * th; i++) shore[i] = roles[i] == 'y', roles[i] = shore[i] ? 'r' : roles[i];
  cur = *L, cur.grid = grid, cur.roles = roles;
  return &cur;
}

enum { C_GROUND, C_FACE, C_TOP, C_SKY, C_WATER };

// A tree (the levels file's view tree): the trunk's edge, where the picture has bark with no platform
// over or under it (roles p, and n for mist on it), is one upright pillar: each connected piece of it
// a single plane, standing on what is under its lowest row (the frontmost of its columns), so it
// rises straight with no step or lean (12-18: the user's "one tall pillar", "this is a tree").
static const DioramaLevels *tree_levels;
static uint8_t deep_front[DIORAMA_MAX_W * DIORAMA_MAX_H];   // apply_tree: open air in front of the trunk, its sides go down deep
static bool edge_trunk[DIORAMA_MAX_W];   // apply_tree: columns of a pillar piece at the map's left or right edge
enum { MIST_FADE = 12 };
static uint8_t mist_fade[DIORAMA_MAX_W * DIORAMA_MAX_H];   // build_oblique: mist's distance (px, up to MIST_FADE) from a corner of the bark
static bool pillar_role(int tx, int ty) {
  const DioramaLevels *cur_levels = tree_levels;
  if (!cur_levels || !cur_levels->roles || tx < 0 || ty < 0 || tx >= cur_levels->w || ty >= cur_levels->h) return false;
  char c = cur_levels->roles[ty * cur_levels->w + tx];
  if (c == 'p' || c == 'n') return true;
  // the trunk's ragged edge beside a pillar (role e: bark and sky, the green outline) stands with
  // it, not on planes of its own (spikes in the sky)
  if (c != 'e') return false;
  static const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
  for (int d = 0; d < 4; d++) {
    int x = tx + dx[d], y = ty + dy[d];
    if (x < 0 || y < 0 || x >= cur_levels->w || y >= cur_levels->h) continue;
    char n = cur_levels->roles[y * cur_levels->w + x];
    if (n == 'p' || n == 'n') return true;
  }
  return false;
}
static void apply_tree(DioramaScene *v, const DioramaLevels *L, uint8_t *cls, int16_t *plane) {
  int W = v->w, H = v->h, TWm = W / 8, THm = H / 8;
  static int16_t comp[(DIORAMA_MAX_H / 8) * (DIORAMA_MAX_W / 8)], best[(DIORAMA_MAX_H / 8) * (DIORAMA_MAX_W / 8)];
  static int stack[(DIORAMA_MAX_H / 8) * (DIORAMA_MAX_W / 8)];
  int nc = 0;
  tree_levels = L;
  for (int t = 0; t < TWm * THm; t++) comp[t] = -1;
  for (int t = 0; t < TWm * THm; t++) {
    if (comp[t] >= 0 || !pillar_role(t % TWm, t / TWm)) continue;
    int sp = 0;
    stack[sp++] = t, comp[t] = (int16_t)nc;
    while (sp) {
      int u = stack[--sp], ux = u % TWm, uy = u / TWm;
      static const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
      for (int d = 0; d < 4; d++) {
        int nx = ux + dx[d], ny = uy + dy[d], n = ny * TWm + nx;
        // a piece is one level's: the bark under a deck's far tip (its own letter) is not the trunk's
        if (nx < 0 || ny < 0 || nx >= TWm || ny >= THm || comp[n] >= 0 || !pillar_role(nx, ny) || L->grid[n] != L->grid[u]) continue;
        comp[n] = (int16_t)nc, stack[sp++] = n;
      }
    }
    best[nc++] = INT16_MIN;
  }
  // between a deck and the one under it, where the picture gives more rows than the drop: the bark
  // stands straight up from the lower deck's back and the deck's front lip (its rim, role k) bevels
  // the difference, so the bark is never drawn out into bands
  for (int x = 0; x < W; x++)
    for (int r = 1; r < H; r++) {
      int i = r * W + x;
      if (cls[i] != C_FACE || (cls[i - W] != C_GROUND && cls[i - W] != C_WATER)) continue;
      int ga = r - 1, la = v->lift[ga * W + x], nr = 0, gb = r;
      while (gb < H && cls[gb * W + x] == C_FACE) gb++;
      if (gb >= H || (cls[gb * W + x] != C_GROUND && cls[gb * W + x] != C_WATER)) continue;
      while (r + nr < gb && L->roles[((r + nr) / 8) * TWm + x / 8] == 'k') nr++;
      int lb = v->lift[gb * W + x], nb = gb - r - nr, pb = gb + lb;
      if (!nr || lb >= la || lb + nb > la || gb - r <= la - lb) continue;
      for (int q = r + nr; q < gb; q++) plane[q * W + x] = (int16_t)pb, v->lift[q * W + x] = (int16_t)(pb - q);
      int p0 = ga + 1 + la, top = lb + nb;   // the rim from the deck's front at its height to the bark's top
      for (int k = 0; k < nr; k++) {
        int q = r + k, y = la - (la - top) * (k + 1) / nr;
        int p = p0 + (pb - p0) * (k + 1) / nr;
        if (p - q < y) p = q + y;
        plane[q * W + x] = (int16_t)(q + y), v->lift[q * W + x] = (int16_t)y;
        (void)p;
      }
      r = gb;
    }
  memset(edge_trunk, 0, sizeof edge_trunk);
  for (int c = 0; c < nc; c++) {
    bool edge = false;
    for (int ty = 0; ty < THm && !edge; ty++) edge = comp[ty * TWm] == c || comp[ty * TWm + TWm - 1] == c;
    // (the trunk at the map's side reaches the picture's bottom; a piece under a deck's end that
    // only touches the side is not it: round 9, its lid over the crown stood as a loose block)
    bool bottom = false;
    for (int tx = 0; tx < TWm && !bottom; tx++) bottom = comp[(THm - 1) * TWm + tx] == c;
    if (!edge || !bottom) continue;
    for (int t = 0; t < TWm * THm; t++)
      if (comp[t] == c)
        for (int x = (t % TWm) * 8; x < (t % TWm) * 8 + 8; x++) edge_trunk[x] = true;
  }
  if (!nc) return;
  (void)L;
  // each column's lowest pillar pixel of a piece: the plane of what is under it (or beside it)
  for (int x = 0; x < W; x++)
    for (int r = 0; r < H; r++) {
      int t = (r / 8) * TWm + x / 8, i = r * W + x;
      if (comp[t] < 0 || cls[i] == C_SKY) continue;
      int below = r + 1 < H ? ((r + 1) / 8) * TWm + x / 8 : -1;
      if (below >= 0 && comp[below] == comp[t] && cls[i + W] != C_SKY) continue;
      int p = INT16_MIN;
      if (r + 1 < H && cls[i + W] != C_SKY) p = plane[i + W];
      for (int d = 1; p == INT16_MIN && d < W; d++)
        for (int s = -1; s <= 1 && p == INT16_MIN; s += 2) {
          int xx = x + s * d;
          if (xx < 0 || xx >= W || comp[(r / 8) * TWm + xx / 8] >= 0 || cls[r * W + xx] == C_SKY) continue;
          p = plane[r * W + xx];
        }
      if (p > best[comp[t]]) best[comp[t]] = (int16_t)p;
    }
  // but never in front of the deck it hangs under: a piece whose top meets a deck or its lip (roles
  // g h k) stands no further forward than that deck's front edge (12-18: bark under a deck stood out
  // in front of it, its lid showing the deck's planks, a fin in the sky at the trunk's edge)
  // (a piece that reaches the picture's bottom is the trunk going on down: the open air in front of
  // it, where it stood before, goes down deep at its sides too, or a slit of sky opens there)
  static bool reach[(DIORAMA_MAX_H / 8) * (DIORAMA_MAX_W / 8)];
  static int16_t uncapped[(DIORAMA_MAX_H / 8) * (DIORAMA_MAX_W / 8)];
  for (int c = 0; c < nc; c++) reach[c] = false, uncapped[c] = best[c];
  for (int x = 0; x < W; x++)
    if (comp[(THm - 1) * TWm + x / 8] >= 0) reach[comp[(THm - 1) * TWm + x / 8]] = true;
  memset(deep_front, 0, (size_t)W * H);
  for (int x = 0; x < W; x++)
    for (int r = 1; r < H; r++) {
      int t = (r / 8) * TWm + x / 8, i = r * W + x;
      if (comp[t] < 0 || cls[i] == C_SKY || best[comp[t]] == INT16_MIN) continue;
      int ta = ((r - 1) / 8) * TWm + x / 8;
      if (comp[ta] == comp[t] && cls[i - W] != C_SKY) continue;   // not the piece's top in this column
      char ra = L->roles[ta];
      if (cls[i - W] != C_SKY && ra && strchr("ghk", ra)) {
        int cap = cls[i - W] == C_FACE ? plane[i - W] : r + v->lift[i - W];
        if (cap < best[comp[t]]) best[comp[t]] = (int16_t)cap;
      }
    }
  // nor in front of the back wall of a deck below it: where a column of the piece ends on a lower
  // deck's wall (a face of another level, ground under it), the piece stands no further forward than
  // that wall (12-18 round 8: the trunk's foot stood over the lowest deck's two left columns)
  for (int x = 0; x < W; x++)
    for (int r = 0; r + 1 < H; r++) {
      int t = (r / 8) * TWm + x / 8, i = r * W + x, tb = ((r + 1) / 8) * TWm + x / 8;
      if (comp[t] < 0 || comp[tb] == comp[t] || cls[i] == C_SKY || cls[i + W] != C_FACE || best[comp[t]] == INT16_MIN) continue;
      int q = r + 1;
      while (q < H && cls[q * W + x] == C_FACE) q++;
      if (q >= H || cls[q * W + x] != C_GROUND) continue;
      if (plane[i + W] < best[comp[t]]) best[comp[t]] = plane[i + W];
    }
  for (int x = 0; x < W; x++)
    for (int r = 0; r < H; r++) {
      int t = (r / 8) * TWm + x / 8, c = comp[t];
      if (c < 0 || !reach[c] || best[c] >= uncapped[c] || best[c] == INT16_MIN) continue;
      for (int z = best[c]; z < uncapped[c] && z < H; z++) deep_front[z * W + x] = 1;
    }
  if (getenv("DWM_OBL_TRACE"))
    for (int c = 0; c < nc; c++) {
      int x0 = 999, x1 = -1, y0 = 999, y1 = -1;
      for (int t = 0; t < TWm * THm; t++)
        if (comp[t] == c) x0 = t % TWm < x0 ? t % TWm : x0, x1 = t % TWm > x1 ? t % TWm : x1, y0 = t / TWm < y0 ? t / TWm : y0, y1 = t / TWm > y1 ? t / TWm : y1;
      fprintf(stderr, "pillar %d: c%d-%d r%d-%d plane %d\n", c, x0, x1, y0, y1, best[c]);
    }
  for (int r = 0; r < H; r++)
    for (int x = 0; x < W; x++) {
      int t = (r / 8) * TWm + x / 8, i = r * W + x;
      if (comp[t] < 0 || cls[i] != C_FACE || best[comp[t]] == INT16_MIN) continue;
      plane[i] = best[comp[t]], v->lift[i] = (int16_t)(best[comp[t]] - r);
    }
}

// A levels file says, per tile, which level (A-Z, its height in the file) a tile belongs to, or '.'
// (open sky). The picture's pixels still say ground or face; the letter says where: ground lies flat
// at its level; a face is the front of its level's ledge above it (hanging from that edge) or the
// back of its level's ledge below it (rising from there), straight up, and leans evenly where the
// picture gives it more rows than the drop to the next ledge. '?' keeps what the rules worked out.
static uint8_t airy[DIORAMA_MAX_W * DIORAMA_MAX_H];   // build_heights: the pixels of the open sky's colour (a sky tile's, in its palette)
static uint8_t pixno[DIORAMA_MAX_W * DIORAMA_MAX_H];  // build_heights: each pixel's colour number in its palette
static int16_t hung[DIORAMA_MAX_W * DIORAMA_MAX_H];   // hang_fringe: a leaf moved to its lobe's front edge: 1 + the row of the edge right over it (0: not moved)
static bool lobed;   // some were
static uint8_t open_px[DIORAMA_MAX_W * DIORAMA_MAX_H];   // cave drawn in the corners of the platform's own tiles (DioramaScene.wall_rows)
static int back_wall;   // the plane (ground row) the levels file's back wall (role w) stands on, -1 without one
// The leaves round a floating meadow (role r fringe: 02's island in the sky), a pixel at a time; those
// of the sky's colour are open air. Leaves with ground right under them in their column lie flat at
// its height (the rim along the top); leaves under the ground's edge hang from it, straight down;
// what has no ground over it (beside a ledge) does as the leaves or ground beside it in its row:
// flat down to that ledge's edge, hanging under it (12-22, round 19).
static void hang_fringe(DioramaScene *v, const DioramaLevels *L, uint8_t *cls, int16_t *plane) {
  int W = v->w, H = v->h, TWm = W / 8;
  enum { UNSET = -30000, FLAT = 30000 };
  static int16_t edge[DIORAMA_MAX_W * DIORAMA_MAX_H];   // the row of the ground's edge a leaf hangs from, FLAT or UNSET
  bool any = false;
#define FRINGE(i) (L->roles[((i) / W / 8) * TWm + (i) % W / 8] == 'r')
  for (int i = 0; i < W * H; i++) edge[i] = UNSET, any |= FRINGE(i);
  if (!any) return;
  // (the sky's or cloud's colour number in the leaves' own palette, bright green or cream, where it
  // touches a sky pixel of that number: the picture's square corners round the leaves)
  static int st[DIORAMA_MAX_W * DIORAMA_MAX_H];
  static uint8_t seen[DIORAMA_MAX_W * DIORAMA_MAX_H];
  int sp = 0;
  for (int i = 0; i < W * H; i++)
    if ((seen[i] = cls[i] == C_SKY)) st[sp++] = i;
  while (sp > 0) {
    int i = st[--sp], x = i % W, r = i / W;
    cls[i] = C_SKY, v->lift[i] = 0, plane[i] = (int16_t)r;
    const int nb[4] = {x > 0 ? i - 1 : -1, x < W - 1 ? i + 1 : -1, r > 0 ? i - W : -1, r < H - 1 ? i + W : -1};
    for (int q = 0; q < 4; q++)
      if (nb[q] >= 0 && !seen[nb[q]] && pixno[nb[q]] == pixno[i] && FRINGE(nb[q])) seen[nb[q]] = 1, st[sp++] = nb[q];
  }
  for (int tz = 0; tz + 1 < H / 8 && v->leaf_x < 0; tz++)
    for (int tx = 0; tx + 1 < TWm && v->leaf_x < 0; tx++) {
      bool all = true;
      for (int q = 0; q < 256 && all; q++) {
        int i = (tz * 8 + q / 16) * W + tx * 8 + q % 16;
        all = FRINGE(i) && cls[i] != C_SKY && airy[i] != 1 && tile_mat(i % W / 8, i / W / 8) == DIORAMA_TM_LEAVES;
      }
      if (all) v->leaf_x = tx * 8, v->leaf_z = tz * 8;
    }
  if (v->leaf_x < 0) v->leaf_x = v->leaf_z = 0;
  for (int x = 0; x < W; x++) {
    int from = UNSET;
    for (int r = 0; r < H; r++) {
      int i = r * W + x;
      if (cls[i] == C_GROUND) from = r, edge[i] = FLAT;
      else if (cls[i] == C_SKY) from = UNSET;
      else if (shore[(r / 8) * TWm + x / 8]) from = r, edge[i] = FLAT;
      else if (FRINGE(i)) edge[i] = (int16_t)from;
      else from = UNSET;
    }
    bool flat = false;
    for (int r = H - 1; r >= 0; r--) {
      int i = r * W + x;
      if (cls[i] == C_GROUND) flat = true;
      else if (!FRINGE(i) || cls[i] == C_SKY) flat = false;
      else if (flat) edge[i] = FLAT;
    }
  }
  // leaves down a ledge's right side (the left sides, seen past the hanging leaves, are whole), the ground going on beside them 24 rows or more past the edge over them, lie along
  // it, those under its front corner hang from there: hung from the edge over them they stood far behind, and the
  // ground ended in a straight bare cut (02's right side; 12-23, round 23)
  bool along = false;   // (materials.txt side=leaves)
  for (size_t k = 0; cache.table && cache.bank && k < sizeof diorama_side_tilesets / sizeof diorama_side_tilesets[0]; k++)
    along |= diorama_side_tilesets[k][0] == cache.bank && diorama_side_tilesets[k][1] == cache.entry;
  for (int x = 0; x < W && along; x++)
    for (int r = 1; r < H; r++) {
      int from = edge[r * W + x], last = -1, e = r;
      if (from == FLAT || from == UNSET || from != r - 1) continue;
      for (; e < H && edge[e * W + x] == from; e++) {
        bool beside = false;
        for (int d = 1; d <= 16 && !beside && x >= d; d++) {
          int q = e * W + x - d;
          if (cls[q] == C_GROUND) beside = true;
          else if (!FRINGE(q) && cls[q] != C_SKY) break;
        }
        if (beside) last = e;
      }
      if (last - from >= 24)
        for (int q = r; q < e; q++) edge[q * W + x] = q <= last ? FLAT : (int16_t)last;
      r = e - 1;
    }
  static int16_t near[DIORAMA_MAX_W];
  for (int r = 0; r < H; r++) {
    for (int x = 0; x < W; x++) {
      int i = r * W + x;
      near[x] = edge[i];
      if (edge[i] != UNSET || !FRINGE(i) || cls[i] == C_SKY) continue;
      for (int d = 1; d < 64 && near[x] == UNSET; d++) {
        if (x - d >= 0 && edge[i - d] != UNSET) near[x] = edge[i - d];
        else if (x + d < W && edge[i + d] != UNSET) near[x] = edge[i + d];
      }
    }
    for (int x = 0; x < W; x++) edge[r * W + x] = near[x];
  }
  // a lobe of leaves (between two valleys of its outline) is one: what of it is below the foremost
  // edge it hangs from hangs from that one. A column at a time, a drawn tip was cut where the ground
  // over it ended, a straight box in front and the rest far behind it (02, 12-22, round 20)
  static int32_t part[DIORAMA_MAX_W * DIORAMA_MAX_H];
  memset(hung, 0, sizeof hung[0] * (size_t)W * H);
  lobed = false;
  memset(part, 0, sizeof part[0] * (size_t)W * H);
#define HANGS(i) (FRINGE(i) && cls[i] != C_SKY && edge[i] != FLAT && edge[i] != UNSET)
  for (int i0 = 0, id = 0; i0 < W * H; i0++) {
    if (part[i0] || !HANGS(i0)) continue;
    static int16_t low[DIORAMA_MAX_W], fore[DIORAMA_MAX_W];
    static uint8_t cut[DIORAMA_MAX_W];
    int x0 = W, x1 = -1;
    for (int x = 0; x < W; x++) low[x] = fore[x] = -1;
    sp = 0, st[sp++] = i0, part[i0] = ++id;
    while (sp > 0) {
      int i = st[--sp], x = i % W, r = i / W;
      if (r > low[x]) low[x] = (int16_t)r;
      if (edge[i] > fore[x]) fore[x] = edge[i];
      x0 = imin(x0, x), x1 = x > x1 ? x : x1;
      const int nb[4] = {x > 0 ? i - 1 : -1, x < W - 1 ? i + 1 : -1, r > 0 ? i - W : -1, r < H - 1 ? i + W : -1};
      for (int q = 0; q < 4; q++)
        if (nb[q] >= 0 && !part[nb[q]] && HANGS(nb[q])) part[nb[q]] = id, st[sp++] = nb[q];
    }
    // (a valley: the highest of the outline 12 to either side, 6 at least above it somewhere there)
    memset(cut, 0, sizeof cut);
    for (int x = x0 + 1, last = -100; x < x1; x++) {
      int l = low[x], r2 = low[x];
      bool least = x - last > 8;
      for (int d = 1; d <= 12 && least; d++) {
        if (x - d >= x0) least = low[x - d] >= low[x], l = low[x - d] > l ? low[x - d] : l;
        if (least && x + d <= x1) least = low[x + d] >= low[x], r2 = low[x + d] > r2 ? low[x + d] : r2;
      }
      if (least && l >= low[x] + 6 && r2 >= low[x] + 6) cut[x] = 1, last = x;
    }
    for (int a = x0; a <= x1;) {
      int b = a, front = -1;
      while (b < x1 && !cut[b + 1]) b++;
      for (int x = a; x + 5 <= b; x++) {   // (six columns at least hang from it)
        int e = fore[x];
        for (int d = 1; d < 6; d++) e = imin(e, fore[x + d]);
        front = e > front ? e : front;
      }
      // (a deep one only: a rim two tiles deep, 04's farm, is right as it is)
      int deep = 0;
      for (int x = a; x <= b; x++) deep = low[x] - front > deep ? low[x] - front : deep;
      if (deep <= 20) front = -1;
      // (no more than 12 past it: along a slanting shore the whole of it stood out as a spur)
      static uint8_t reach[DIORAMA_MAX_W];
      for (int x = a; x <= b; x++) {
        reach[x] = 0;
        for (int d = -12; d <= 12 && !reach[x]; d++) reach[x] = x + d >= a && x + d <= b && fore[x + d] >= front - 1;
      }
      for (int r = front + 1; front >= 0 && r < H; r++)
        for (int x = a; x <= b; x++)
          if (reach[x] && part[r * W + x] == id && edge[r * W + x] < front) lobed = true, hung[r * W + x] = (int16_t)(edge[r * W + x] + 1), edge[r * W + x] = (int16_t)front;
      a = b + 1;
    }
  }
#undef HANGS
  for (int i = 0; i < W * H; i++) {
    if (!FRINGE(i) || cls[i] == C_SKY) continue;
    int ch = L->grid[(i / W / 8) * TWm + i % W / 8], lv = ch >= 'A' && ch <= 'Z' ? L->level[ch - 'A'] : 0, r = i / W;
    if (edge[i] == FLAT || edge[i] == UNSET) cls[i] = C_GROUND, v->lift[i] = (int16_t)lv, plane[i] = (int16_t)(r + lv);
    else v->lift[i] = (int16_t)(lv - (r - edge[i])), plane[i] = (int16_t)(edge[i] + lv);
  }
#undef FRINGE
}

// ground and rock beside the open air (roles j and i, 4a's brinks): their pixels of the air's colour that join the
// air are air too, or the platforms had square green tiles round them over what lies behind (round 23)
static void brink_air(const DioramaLevels *L, int W, int H, uint8_t *cls) {
  static int st[DIORAMA_MAX_W * DIORAMA_MAX_H];
  int sp = 0;
  for (int i = 0; i < W * H; i++) if (cls[i] == C_SKY) st[sp++] = i;
  while (sp > 0) {
    int i = st[--sp], x = i % W, r = i / W;
    const int nb[4] = {x > 0 ? i - 1 : -1, x < W - 1 ? i + 1 : -1, r > 0 ? i - W : -1, r < H - 1 ? i + W : -1};
    for (int q = 0; q < 4; q++) {
      int j = nb[q];
      if (j < 0 || cls[j] == C_SKY || !airy[j]) continue;
      char c = L->roles[(j / W / 8) * (W / 8) + j % W / 8];
      if (c == 'j' || c == 'i') cls[j] = C_SKY, st[sp++] = j;
    }
  }
}

static void apply_levels(DioramaScene *v, const DioramaLevels *L, uint8_t *cls, int16_t *plane, uint8_t *orphan) {
  int W = v->w, H = v->h, TWm = W / 8;
  static int16_t top[DIORAMA_MAX_W][26], bot[DIORAMA_MAX_W][26];
  // the roles (scene.py ROLE_CHARS) decide ground or face, not the collision: g ground, h a decal on
  // the ground, f face, d a decal on a face, l a ladder, m mist on a face, e an edge (its sky pixels
  // stay void), t top, c canopy, v void, q liquid
  if (L->roles)
    for (int r = 0; r < H; r++)
      for (int x = 0; x < W; x++) {
        int i = r * W + x;
        switch (L->roles[(r / 8) * TWm + x / 8]) {
        case 'g': case 'h': cls[i] = C_GROUND; break;
        case 's': case 'j': cls[i] = C_GROUND; break;   // (s a slope, below; j, i beside the open air: brink_air)
        case 'i': cls[i] = C_FACE; break;
        case 'q': cls[i] = C_WATER; break;
        case 'f': case 'd': case 'l': case 'm': case 'k': case 'p': case 'n': case 'w': cls[i] = C_FACE; break;
        case 'e': if (cls[i] != C_SKY) cls[i] = C_FACE; break;
        case 't': case 'c': case 'b': cls[i] = C_TOP; break;
        case 'v': cls[i] = C_SKY; break;
        case 'r': cls[i] = airy[i] == 1 ? C_SKY : C_FACE; break;   // (hang_fringe says which lie flat)
        case 'x': cls[i] = C_GROUND; break;
        default: break;
        }
      }
  if (L->roles) brink_air(L, W, H, cls);
  for (int x = 0; x < W; x++)
    for (int k = 0; k < 26; k++) top[x][k] = bot[x][k] = -1;
  for (int r = 0; r < H; r++)
    for (int x = 0; x < W; x++) {
      int c = cls[r * W + x], ch = L->grid[(r / 8) * TWm + x / 8];
      if ((c != C_GROUND && c != C_WATER) || ch < 'A' || ch > 'Z') continue;
      int k = ch - 'A';
      if (top[x][k] < 0) top[x][k] = (int16_t)r;
      bot[x][k] = (int16_t)r;
    }
  for (int r = 0; r < H; r++)
    for (int x = 0; x < W; x++) {
      int i = r * W + x, ch = L->grid[(r / 8) * TWm + x / 8], c = cls[i];
      orphan[i] = 0;
      if (ch == '?') continue;
      if (ch == '.' || ch < 'A' || ch > 'Z') { cls[i] = C_SKY; continue; }
      int k = ch - 'A', lv = L->level[k];
      if (c == C_SKY) { v->lift[i] = (int16_t)lv, plane[i] = (int16_t)(r + lv); continue; }
      if (c == C_GROUND || c == C_WATER || c == C_TOP) { v->lift[i] = (int16_t)lv, plane[i] = (int16_t)(r + lv); continue; }
      // a face: its ledge in this column, or the nearest column that has it
      int cx = x;
      for (int d = 0; d < W && top[cx][k] < 0; d++) {
        if (x - d >= 0 && top[x - d][k] >= 0) { cx = x - d; break; }
        if (x + d < W && top[x + d][k] >= 0) { cx = x + d; break; }
      }
      if (top[cx][k] < 0) { v->lift[i] = (int16_t)lv, plane[i] = (int16_t)(r + lv); continue; }
      // the nearest other ground in this column the other way (the next ledge), for the lean
      if (bot[cx][k] < r) {
        int edge = bot[cx][k], down = lv - (r - edge), rb = -1, lb = 0;
        for (int q = r + 1; q < H; q++)
          if (cls[q * W + x] == C_GROUND || cls[q * W + x] == C_WATER) { rb = q, lb = v->lift[q * W + x]; break; }
        int even = rb > edge && lb < lv ? lb + (lv - lb) * (rb - r) / (rb - edge) : down;
        int h = down > even ? down : even;
        v->lift[i] = (int16_t)h, plane[i] = (int16_t)(r + h);
      } else {
        int edge = top[cx][k], up = lv + (edge - r), ra = -1, la = 0;
        for (int q = r - 1; q >= 0; q--)
          if (cls[q * W + x] == C_GROUND || cls[q * W + x] == C_WATER) { ra = q, la = v->lift[q * W + x]; break; }
        int even = ra >= 0 && ra < edge && la > lv ? lv + (la - lv) * (edge - r) / (edge - ra) : up;
        int h = up < even ? up : even;
        v->lift[i] = (int16_t)h, plane[i] = (int16_t)(r + h);
      }
    }
  // a slope (role s, 4a's path): evenly from the level of the ground over it to that of the ground under it
  for (int x = 0; x < W && L->roles; x++)
    for (int r = 0; r < H; r++) {
      int r1 = r;
#define SLOPE(q) (L->roles[((q) / 8) * TWm + x / 8] == 's')
      while (r1 < H && SLOPE(r1)) r1++;
      if (r1 == r) continue;
      int here = v->lift[r * W + x], a = r > 0 && cls[(r - 1) * W + x] == C_GROUND ? v->lift[(r - 1) * W + x] : here;
      int b = r1 < H && cls[r1 * W + x] == C_GROUND ? v->lift[r1 * W + x] : here;
      for (int q = r; q < r1; q++) {
        int h = a + (int)lroundf((float)((b - a) * (q - r + 1)) / (float)(r1 - r + 1));
        v->lift[q * W + x] = (int16_t)h, plane[q * W + x] = (int16_t)(q + h);
      }
      r = r1;
#undef SLOPE
    }
  if (L->tree && L->roles) apply_tree(v, L, cls, plane);
  // a wall never leans out over the floor at its foot: going up a column from a ground pixel, no face
  // pixel stands further forward than that ground's back (12-18 round 8: a deck's lip leant out, a
  // block standing on the deck below with that deck's planks painted up its front, a washed strip).
  // The trunk's pillar pieces keep their one plane.
  for (int x = 0; x < W; x++) {
    int cap = 1 << 30;
    for (int r = H - 1; r >= 0; r--) {
      int i = r * W + x, c = cls[i];
      if (c == C_GROUND || c == C_WATER) { cap = plane[i]; continue; }
      if (c != C_FACE) { cap = 1 << 30; continue; }
      if (L->tree && L->roles && pillar_role(x / 8, r / 8)) continue;
      if (plane[i] > cap) plane[i] = (int16_t)cap, v->lift[i] = (int16_t)(cap - r);
    }
  }
  if (L->roles) hang_fringe(v, L, cls, plane);
  // a back wall (role w: 4e's cave, 4c's dome in the dark): the scenery behind everything the map
  // stands on, upright on one plane, at the back of the ground furthest back (12-22, round 19)
  bool any_wall = false;
  for (int i = 0; i < W * H && L->roles; i++) {
    any_wall |= L->roles[(i / W / 8) * TWm + i % W / 8] == 'w';
    if ((cls[i] == C_GROUND || cls[i] == C_WATER) && (back_wall < 0 || plane[i] < back_wall)) back_wall = plane[i];
  }
  if (!any_wall) back_wall = -1;
  // rows of nothing but back wall at the picture's top (4e): the cave goes on past the picture in
  // them (diorama_gl.c), and cave drawn in the corners of the platform's and the rock's own tiles is a
  // hole it shows through (a plain brown rectangle lay round the platform's top; round 20)
  for (int ty = 0; any_wall && ty < H / 8; ty++) {
    bool all = true;
    for (int tx = 0; tx < TWm; tx++) all &= L->roles[ty * TWm + tx] == 'w';
    if (!all) break;
    v->wall_rows = ty * 8 + 8;
  }
  if (v->wall_rows < 32) v->wall_rows = 0;
  if (v->wall_rows) {
#define WALL(i) (L->roles[((i) / W / 8) * TWm + (i) % W / 8] == 'w')
    static int st[DIORAMA_MAX_W * DIORAMA_MAX_H];
    int n[4] = {0}, bg = 0, sp = 0;
    for (int i = 0; i < W * v->wall_rows; i++) n[pixno[i] & 3]++;
    for (int k = 1; k < 4; k++) if (n[k] > n[bg]) bg = k;
    // (of the cave's own colour: the same number is the rock's middle green in its palette, and the
    // pillar's shoulders were shot through with holes, round 20)
#define SHOWN(i) (cache.s[((i) / W / 8 / TH) * 4 + (i) % W / 8 / TW].pal[(cache.s[((i) / W / 8 / TH) * 4 + (i) % W / 8 / TW].attr[((i) / W / 8) % TH][((i) % W / 8) % TW] & 7) * 4 + pixno[i]])
    int brown = 0;
    while (pixno[brown] != bg) brown++;
    brown = SHOWN(brown);
    for (int i = 0; i < W * H; i++) if (WALL(i) && pixno[i] == bg) st[sp++] = i;
    while (sp > 0) {
      int i = st[--sp], x = i % W, r = i / W;
      const int nb[4] = {x > 0 ? i - 1 : -1, x < W - 1 ? i + 1 : -1, r > 0 ? i - W : -1, r < H - 1 ? i + W : -1};
      for (int q = 0; q < 4; q++)
        if (nb[q] >= 0 && !open_px[nb[q]] && !WALL(nb[q]) && pixno[nb[q]] == bg && SHOWN(nb[q]) == brown) open_px[nb[q]] = 1, st[sp++] = nb[q];   // (the picture only: cut out of the shape, the rock's edges hung in shreds)
    }
#undef SHOWN
#undef WALL
  }
  for (int i = 0; i < W * H && any_wall; i++)
    if (L->roles[(i / W / 8) * TWm + i % W / 8] == 'w' && cls[i] == C_FACE) plane[i] = (int16_t)back_wall, v->lift[i] = (int16_t)(back_wall - i / W);
  // a top (the canopy's leaves) over a face lies flat on the face's top
  for (int x = 0; x < W; x++)
    for (int r = H - 2; r >= 0; r--) {
      int i = r * W + x, ch = L->grid[(r / 8) * TWm + x / 8], below = cls[i + W];
      if (cls[i] != C_TOP || ch == '?' || (below != C_FACE && below != C_TOP)) continue;
      int h = v->lift[i + W] + (below == C_FACE);
      v->lift[i] = (int16_t)h, plane[i] = (int16_t)(r + h);
    }
}

// DWM_LEVELS_DUMP=FILE: the levels file the rules would make for this map, to start one from: each
// height a letter (highest A); a ground tile its ground's letter; a face tile the ledge below it in
// its column (it rises from that ledge's back), else the ledge above it, else '?'; sky '.'
static void seed_levels(const DioramaScene *v, const uint8_t *cls, int map, const char *path) {
  int W = v->w, H = v->h, TWm = W / 8, THm = H / 8;
  int heights[26], nh = 0;
  for (int i = 0; i < W * H; i++) {
    if (cls[i] != C_GROUND && cls[i] != C_WATER) continue;
    int h = v->lift[i], k = 0;
    while (k < nh && heights[k] != h) k++;
    if (k == nh && nh < 26) heights[nh++] = h;
  }
  for (int a = 0; a < nh; a++)
    for (int b = a + 1; b < nh; b++)
      if (heights[b] > heights[a]) { int t = heights[a]; heights[a] = heights[b], heights[b] = t; }
  FILE *f = fopen(path, "w");
  if (!f) return;
  fprintf(f, "# map %02x, tileset %02x:%02x: seeded by DWM_LEVELS_DUMP (tools/tiles/levels/README.md)\nmap %02x\n", map, cache.bank, cache.entry, map);
  for (int k = 0; k < nh; k++) fprintf(f, "level %c %d\n", 'A' + k, heights[k]);
  fprintf(f, "grid\n");
  for (int ty = 0; ty < THm; ty++) {
    for (int tx = 0; tx < TWm; tx++) {
      int n[5] = {0}, gl = -1;
      for (int q = 0; q < 64; q++) {
        int i = (ty * 8 + q / 8) * W + tx * 8 + q % 8;
        n[cls[i]]++;
        if ((cls[i] == C_GROUND || cls[i] == C_WATER) && gl < 0) gl = v->lift[i];
      }
      char ch = '?';
      if (n[C_SKY] == 64) ch = '.';
      else if (gl >= 0 && n[C_GROUND] + n[C_WATER] >= 16) {
        for (int k = 0; k < nh; k++) if (heights[k] == gl) ch = (char)('A' + k);
      } else {
        int x = tx * 8 + 4, found = -1;
        for (int r = ty * 8 + 8; r < H && found < 0; r++)
          if (cls[r * W + x] == C_GROUND || cls[r * W + x] == C_WATER) found = v->lift[r * W + x];
          else if (cls[r * W + x] == C_SKY) break;
        for (int r = ty * 8 - 1; r >= 0 && found < 0; r--)
          if (cls[r * W + x] == C_GROUND || cls[r * W + x] == C_WATER) found = v->lift[r * W + x];
        for (int k = 0; k < nh; k++) if (heights[k] == found) ch = (char)('A' + k);
        if (n[C_SKY] > 48) ch = '.';
      }
      fputc(ch, f);
    }
    fputc('\n', f);
  }
  fclose(f);
  fprintf(stderr, "levels: wrote %s (map %02x, %d levels)\n", path, map, nh);
}

static const DioramaLevels *cur_levels;   // the map's levels file while building (ladder_tile)

// a ladder tile: its role in the levels file, else its material
static bool ladder_tile(int tx, int ty) {
  if (cur_levels && cur_levels->roles) return cur_levels->roles[ty * cur_levels->w + tx] == 'l';
  return tile_mat(tx, ty) == DIORAMA_TM_LADDER;
}

// a tile's role in the levels file (tools/tiles/scene.py), 0 without one
static char role_at(int tx, int ty) {
  if (!cur_levels || !cur_levels->roles || tx < 0 || ty < 0 || tx >= cur_levels->w || ty >= cur_levels->h) return 0;
  char c = cur_levels->roles[ty * cur_levels->w + tx];
  return c == 'p' ? 'f' : c == 'n' ? 'm' : c;   // the trunk's edge pillar is bark / mist like any other
}

static void build_oblique(DioramaScene *v, int map, const uint8_t *dark, const uint8_t *wood) {
  int W = v->w, H = v->h, TWm = W / 8;
  v->lboxes = 0;
  tree_levels = cur_levels && cur_levels->tree ? cur_levels : NULL;   // pillar_role: this map's, or none
  v->leaf_x = -1;
  int mode = oblique_tileset();
  const DioramaLevels *levels = map >= 0 ? levels_of(map, TWm, H / 8) : NULL;
  cur_levels = levels;
  if (levels && !mode) mode = 1;
  v->oblique = mode > 0, v->moat = 0, v->round = false;
  if (!v->oblique) return;
  static uint8_t cls[DIORAMA_MAX_W * DIORAMA_MAX_H];
  static int comp[DIORAMA_MAX_W * DIORAMA_MAX_H], comp_level[DIORAMA_MAX_W * DIORAMA_MAX_H / 4], stack[DIORAMA_MAX_W * DIORAMA_MAX_H];
  for (int r = 0; r < H; r++)
    for (int x = 0; x < W; x++) {
      int tx = x / 8, ty = r / 8, m = tile_mat(tx, ty), k = kind[ty * TWm + tx];
      if (m == DIORAMA_TM_CLOUD) {
        // a cloud drawn on the picture: as what is behind it (cloud_base)
        int bx = tx, by = ty;
        cloud_base(&bx, &by);
        m = tile_mat(bx, by), k = kind[by * TWm + bx];
      }
      cls[r * W + x] = m == DIORAMA_TM_SKY || k == K_VOID || k == K_SKY ? C_SKY
                     : m == DIORAMA_TM_FACE || m == DIORAMA_TM_LADDER ? C_FACE
                     : k == K_WATER ? C_WATER
                     : k == K_FLOOR || k == K_BUSH || k == K_BANK ? C_GROUND
                     : mode == 2 && m == DIORAMA_TM_NONE ? C_FACE : C_TOP;
    }
  if (getenv("DWM_OBL_DUMP"))
    for (int ty = 0; ty < H / 8; ty++) {
      for (int tx = 0; tx < TWm; tx++) fputc("GFTSW"[cls[(ty * 8 + 4) * W + tx * 8 + 4]], stderr);
      fputc(' ', stderr);
      for (int tx = 0; tx < TWm; tx++) fputc("v.#Lwbs~"[kind[ty * TWm + tx] < 8 ? kind[ty * TWm + tx] : 0], stderr);
      fputc('\n', stderr);
    }
  // each piece of ground (a ledge) is level: pass 1 reads every column on its own, then a piece's
  // height is the highest its columns reached, and pass 2 builds with that
  int comps = 0;
  for (int i = 0; i < W * H; i++) comp[i] = -1;
  for (int i = 0; i < W * H; i++) {
    if (comp[i] >= 0 || (cls[i] != C_GROUND && cls[i] != C_WATER)) continue;
    if (comps >= (int)(sizeof comp_level / sizeof comp_level[0])) break;
    int sp = 0;
    stack[sp++] = i, comp[i] = comps;
    while (sp > 0) {
      int j = stack[--sp], x = j % W, r = j / W;
      const int nb[4] = {x > 0 ? j - 1 : -1, x < W - 1 ? j + 1 : -1, r > 0 ? j - W : -1, r < H - 1 ? j + W : -1};
      for (int q = 0; q < 4; q++)
        if (nb[q] >= 0 && comp[nb[q]] < 0 && (cls[nb[q]] == C_GROUND || cls[nb[q]] == C_WATER)) comp[nb[q]] = comps, stack[sp++] = nb[q];
    }
    comp_level[comps++] = 0;
  }
  // plane[]: where a face pixel stands (its ground row: its row + its height); orphan: a face pixel
  // with no ground under it in its column (a strip of bark to the bottom of the picture)
  static int16_t plane[DIORAMA_MAX_W * DIORAMA_MAX_H];
  static uint8_t orphan[DIORAMA_MAX_W * DIORAMA_MAX_H];
  for (int pass = 0; pass < 2; pass++)
    for (int x = 0; x < W; x++) {
      int level = 0, front = 0, prev = C_GROUND;
      bool ground_below = false;
      for (int r = H - 1; r >= 0; r--) {
        int i = r * W + x, c = cls[i];
        if (c == C_FACE || c == C_SKY) {
          if (prev != C_FACE && prev != C_SKY) front = level;
          level++;
        } else {
          if ((c == C_GROUND || c == C_WATER) && prev == C_TOP) level = front;
          if (comp[i] >= 0) {
            if (!pass && level > comp_level[comp[i]]) comp_level[comp[i]] = level;
            if (pass) level = comp_level[comp[i]];
          }
          if (c != C_TOP) ground_below = true;
        }
        if (pass) {
          v->lift[i] = (int16_t)level;
          plane[i] = (int16_t)(r + level);
          orphan[i] = (c == C_FACE || c == C_SKY) && !ground_below;
        }
        prev = c;
      }
    }
  // a face between two ledges is the front of the ledge above it: it hangs from that ledge's edge,
  // straight down, and never reaches above it (bottom-up counting could, and then lifted part of
  // the platform into a wall). Where the picture gives it more rows than the drop, it leans back
  // evenly to the ledge below
  for (int x = 0; x < W; x++) {
    int ra = -1;
    for (int r = 0; r < H; r++) {
      int c = cls[r * W + x];
      if (c == C_GROUND || c == C_WATER) {
        if (ra >= 0 && r - ra > 1) {
          bool faces = true;
          for (int q = ra + 1; q < r && faces; q++) faces = cls[q * W + x] == C_FACE;
          int la = v->lift[ra * W + x], lb = v->lift[r * W + x], n = r - ra;
          if (faces && la > lb)
            for (int q = ra + 1; q < r; q++) {
              int down = la - (q - ra), even = lb + (la - lb) * (r - q) / n, lv = down > even ? down : even;
              v->lift[q * W + x] = (int16_t)lv, plane[q * W + x] = (int16_t)(q + lv), orphan[q * W + x] = 0;
            }
        }
        ra = r;
      } else if (c != C_FACE) ra = -1;
    }
  }
  // an orphan face stands where the face beside it at the same row stands (the nearest that has
  // ground under it), so the cliff is one surface: no strip of it juts out or sinks in
  for (int r = 0; r < H; r++)
    for (int x = 0; x < W; x++) {
      int i = r * W + x;
      if (!orphan[i]) continue;
      for (int d = 1; d < W; d++) {
        int j = -1;
        if (x - d >= 0 && (cls[i - d] == C_FACE || cls[i - d] == C_SKY) && !orphan[i - d]) j = i - d;
        else if (x + d < W && (cls[i + d] == C_FACE || cls[i + d] == C_SKY) && !orphan[i + d]) j = i + d;
        if (j < 0) continue;
        plane[i] = plane[j], v->lift[i] = (int16_t)(plane[j] - r);
        break;
      }
    }
  if (map >= 0 && getenv("DWM_LEVELS_DUMP")) seed_levels(v, cls, map, getenv("DWM_LEVELS_DUMP"));
  if (!levels) cur_levels = NULL;
  back_wall = -1;
  v->wall_rows = 0;
  memset(open_px, 0, (size_t)W * H);
  v->leaf_x = -1;
  if (levels) apply_levels(v, levels, cls, plane, orphan);
  // the ladders as the carpenter made them: rails (columns of a ladder that are wood, its palette's
  // two lightest colours, nearly all the way down) and rungs (rows that are wood between a pair of
  // rails), each a box out of the face; the dark gaps between them are the bark behind
  {
    static uint8_t rail[DIORAMA_MAX_W * DIORAMA_MAX_H];
    memset(rail, 0, (size_t)W * H);
    (void)dark;
#define LAD(i) (cls[i] == C_FACE && ladder_tile(((i) % W) / 8, ((i) / W) / 8))
    for (int x = 0; x < W; x++)
      for (int r = 0; r < H; r++) {
        int i = r * W + x;
        if (!LAD(i)) continue;
        int r2 = r, n = 0;
        while (r2 + 1 < H && LAD((r2 + 1) * W + x) && plane[(r2 + 1) * W + x] == plane[i]) r2++;
        for (int q = r; q <= r2; q++) n += wood[q * W + x];
        if (r2 - r >= 5 && n * 10 >= (r2 - r + 1) * 8 && v->lboxes < 4096) {
          int b = v->lboxes - 1;
          if (b >= 0 && v->lbox[b].x1 == x - 1 && v->lbox[b].x0 >= x - 2 && v->lbox[b].r0 == r && v->lbox[b].r1 == r2 && v->lbox[b].p == plane[i])
            v->lbox[b].x1 = (int16_t)x;
          else v->lbox[v->lboxes].x0 = v->lbox[v->lboxes].x1 = (int16_t)x, v->lbox[v->lboxes].r0 = (int16_t)r, v->lbox[v->lboxes].r1 = (int16_t)r2,
               v->lbox[v->lboxes].p = plane[i], v->lbox[v->lboxes].rgb = 0xc0c0c0, v->lboxes++;
          for (int q = r; q <= r2; q++) rail[q * W + x] = 1;
        }
        r = r2;
      }
    // rungs: in each row, between a rail and the next one 4 to 16 pixels on, mostly wood
    for (int r = 0; r < H; r++)
      for (int x = 0; x < W; x++) {
        int i = r * W + x;
        if (!rail[i] || (x + 1 < W && rail[i + 1])) continue;   // the right edge of a rail
        int x2 = x + 4;
        while (x2 < W && x2 <= x + 16 && !rail[r * W + x2]) x2++;
        if (x2 >= W || x2 > x + 16 || plane[r * W + x2] != plane[i]) continue;
        int n = 0;
        for (int q = x + 1; q < x2; q++) n += LAD(r * W + q) && wood[r * W + q];
        if (n * 10 < (x2 - x - 1) * 6 || v->lboxes >= 4096) continue;
        int b = v->lboxes - 1;
        while (b >= 0 && !(v->lbox[b].x0 == x + 1 && v->lbox[b].x1 == x2 - 1 && v->lbox[b].r1 == r - 1 && v->lbox[b].p == plane[i]) && v->lbox[b].r1 >= r - 1) b--;
        if (b >= 0 && v->lbox[b].x0 == x + 1 && v->lbox[b].x1 == x2 - 1 && v->lbox[b].r1 == r - 1 && v->lbox[b].p == plane[i] && v->lbox[b].r1 - v->lbox[b].r0 < 2)
          v->lbox[b].r1 = (int16_t)r;
        else v->lbox[v->lboxes].x0 = (int16_t)(x + 1), v->lbox[v->lboxes].x1 = (int16_t)(x2 - 1), v->lbox[v->lboxes].r0 = v->lbox[v->lboxes].r1 = (int16_t)r,
             v->lbox[v->lboxes].p = plane[i], v->lbox[v->lboxes].rgb = 0xc0c0c0, v->lboxes++;
      }
#undef LAD
    if (getenv("DWM_OBL_TRACE"))
      for (int b = 0; b < v->lboxes; b++)
        fprintf(stderr, "lbox x %d-%d r %d-%d p %d\n", v->lbox[b].x0, v->lbox[b].x1, v->lbox[b].r0, v->lbox[b].r1, v->lbox[b].p);
  }
  // (a wall that ends on the map's lowest ground, 44's clearing over the lava, goes no further down)
  int lowest = 0;
  for (int i = 0; i < W * H; i++)
    if ((cls[i] == C_GROUND || cls[i] == C_WATER) && v->lift[i] < lowest) lowest = v->lift[i];
  for (int x = 0; x < W; x++) {
    int i = (H - 1) * W + x;
    char rl = role_at(x / 8, H / 8 - 1);
    v->trunk[x] = cls[i] == C_FACE && (!rl || strchr("fpmnelkwi", rl)) && !(lowest < 0 && !tree_levels && v->lift[i] >= lowest);   // (the great tree does go on under its lowest landing: 01_1_3_v2, round 23)
    if (v->far_w && cls[i] == C_GROUND) v->trunk[x] = 1;   // (4a's lowest path: rock under it too, the mountain goes on down)
  }
  for (int i = 0; i < W * H; i++) v->under[i] = DIORAMA_UNDER_NONE;
  for (int r = 0; r < H; r++)
    for (int x = 0; x < W; x++) {
      int i = r * W + x, c = cls[i];
      if (c == C_SKY || role_at(x / 8, r / 8) == 'b') continue;
      int z = c == C_FACE ? plane[i] - 1 : r + v->lift[i];
      if (z < 0 || z >= H) continue;
      int16_t *u = &v->under[z * W + x];
      if (r == H - 1 && v->trunk[x]) *u = DIORAMA_UNDER_DEEP;
      else if (*u != DIORAMA_UNDER_DEEP && v->lift[i] < *u) *u = v->lift[i];
    }
  // an island's leaves go in under the ground they hang from, less deep the further back: its corners
  // and lobes have leaves down their sides (12-22, round 19)
  if (v->leaf_x >= 0)
    for (int x = 0; x < W; x++)
      for (int z = H - 2, deep = 0; z >= 0; z--) {
        int i = z * W + x, u = v->under[i];
        bool own = cls[i] == C_GROUND && v->lift[i] == 0;
        deep = !own ? 0 : deep < 0 ? deep + z % 2 : 0;
        if (u != DIORAMA_UNDER_NONE && u < deep) deep = u;
        if (own && deep < u) v->under[i] = (int16_t)deep;
      }
  // (a depth fewer than 5 columns wide is a stray leaf tip's: its sides hung as threads in the sky)
  if (v->leaf_x >= 0)
    for (int z = 0; z < H; z++) {
      static int16_t row[DIORAMA_MAX_W];
      for (int x = 0; x < W; x++) row[x] = cls[z * W + x] == C_GROUND && v->under[z * W + x] < 0 ? v->under[z * W + x] : 0;
      for (int x = 0; x < W; x++) {
        if (!row[x]) continue;
        int best = 0;
        for (int a = x - 4; a <= x; a++) {
          int most = a < 0 || a + 4 >= W ? 0 : row[a];
          for (int q = 1; q < 5 && most; q++)
            if (row[a + q] > most) most = row[a + q];
          if (most < best) best = most;
        }
        v->under[z * W + x] = (int16_t)best;
      }
    }
  // the ground's own side beside leaves that hang from further back: down to a line from theirs to its
  // front's leaves, so the two lobes meet (a slit of sky stood between them, 02; round 20)
  memset(v->side_low, 0, sizeof v->side_low[0] * (size_t)W * H);
  if (v->leaf_x >= 0 && lobed)
    for (int x = 0; x < W; x++)
      for (int s = -1; s <= 1; s += 2) {
        if (x + s < 0 || x + s >= W) continue;
#define SIDE(z) (cls[(z) * W + x] == C_GROUND && v->lift[(z) * W + x] == 0 && cls[(z) * W + x + s] != C_GROUND)
        for (int z = 1; z < H - 1; z++) {
          if (!SIDE(z) || SIDE(z - 1)) continue;
          int z1 = z, own = 0, near = 0, back = 0;
          while (z1 + 1 < H && SIDE(z1 + 1)) z1++;
          own = imin(v->under[z1 * W + x], v->under[(z1 - 1) * W + x]);
          // (at each end the leaves in the first columns beside it: longer, it hung out below them)
          for (int q = 1; q <= 4 && x + s * q >= 0 && x + s * q < W; q++) {
            int b = 0, n = 0;
            for (int k = z - 2 > 0 ? z - 2 : 0; k <= z; k++)
              if (v->under[k * W + x + s * q] != DIORAMA_UNDER_NONE) b = imin(b, v->under[k * W + x + s * q]);
            // (and what goes on behind a part hung further forward, below)
            for (int r = z; r < H && r < z + 96; r++) {
              int i = r * W + x + s * q, e = hung[i] - 1;
              if (e >= z - 2 && e <= z && cls[i] == C_FACE && -v->lift[i] <= 14) b = imin(b, e - r);
            }
            for (int k = z1 - 2; k <= z1 + 1; k++)
              if (v->under[k * W + x + s * q] != DIORAMA_UNDER_NONE) n = imin(n, v->under[k * W + x + s * q]);
            if (b < 0 && (back == 0 || q <= 2)) back = imin(back, b);
            if (n < 0 && (near == 0 || n > near)) near = n;
          }
          if (near == 0) near = (own < -96 ? -96 : own) * 5 / 6;
          if (back < -96) back = -96;
          if (getenv("DWM_LOBE_TRACE") && back < 0) fprintf(stderr, "side x %d s %d z %d-%d own %d near %d back %d\n", x, s, z, z1, own, near, back);
          static const uint8_t foot[16] = {0, 0, 1, 3, 3, 2, 0, 0, 2, 4, 4, 3, 1, 1, 0, 2};   // (its foot in steps like theirs)
          if (back < 0)
            for (int q = z; q <= z1; q++) {
              int d = back + (near - back) * (q - z) / (z1 - z + 1) + (q - z < 2 ? 0 : foot[(q - z) % 16]);
              v->side_low[q * W + x] = (int16_t)(d < -1 ? d : -1);
            }
          z = z1;
        }
#undef SIDE
      }
  if (tree_levels)
    for (int i = 0; i < W * H; i++)
      if (deep_front[i]) v->under[i] = DIORAMA_UNDER_DEEP;
  v->low = 0, v->back_wall = back_wall;
  for (int i = 0; i < W * H; i++)
    if (cls[i] != C_SKY && v->lift[i] < v->low && role_at(i % W / 8, i / W / 8) != 'b') v->low = v->lift[i];
  // each column's ground: ground and tops lie at their rows + height; a face pixel makes the ground
  // north of where it stands at least its height (a cliff, solid behind)
  static int16_t rec[DIORAMA_MAX_H];
  for (int x = 0; x < W; x++) {
    for (int z = 0; z < H; z++) v->height[z * W + x] = DIORAMA_VOID, rec[z] = DIORAMA_VOID;
    for (int r = 0; r < H; r++) {
      int i = r * W + x, c = cls[i], level = v->lift[i];
      if (c == C_FACE) {
        int z = plane[i] - 1;
        if (z >= H) z = H - 1;
        // (an island's leaves have only air behind them)
        if (z >= 0 && level > rec[z] && !(v->leaf_x >= 0 && lobed && role_at(x / 8, r / 8) == 'r')) rec[z] = (int16_t)level;
      } else if (c != C_SKY) {
        int z = r + level;
        if (z >= 0 && z < H) v->height[z * W + x] = (int16_t)(c == C_WATER ? level - 3 : level);
      }
    }
    // (the solid behind a face of the trunk's bottom row goes on down with it: its sides too, or
    // a step in the trunk's front opens a slit of sky below the picture)
    int deep_z = -1;
    if (v->trunk[x]) {
      int i = (H - 1) * W + x;
      if (cls[i] == C_FACE) deep_z = plane[i] - 1;
    }
    int run = DIORAMA_VOID;
    for (int z = H - 1; z >= 0; z--) {
      if (rec[z] > run) run = rec[z];
      if (deep_z >= 0 && z < deep_z && tree_levels) v->under[z * W + x] = DIORAMA_UNDER_DEEP;
      int h = v->height[z * W + x];
      v->step[z * W + x] = 0;
      // (a lid of bark, a leaning face's treads, is lit as the face; a lid that shows a deck's
      // picture, the deck's rows between those its pixels land on, as a floor)
      if (run != DIORAMA_VOID && (h == DIORAMA_VOID || run > h)) {
        int pr = z - run;
        v->height[z * W + x] = (int16_t)run;
        v->step[z * W + x] = pr < 0 || pr >= H || cls[pr * W + x] == C_FACE;
      }
    }
    // ground left out between two pieces (behind a wall) keeps the height of the ground in front
    int north = 0;
    while (north < H && v->height[north * W + x] == DIORAMA_VOID) north++;
    for (int z = H - 1, h = DIORAMA_VOID; z >= north; z--) {
      if (v->height[z * W + x] != DIORAMA_VOID) h = v->height[z * W + x];
      else if (h != DIORAMA_VOID) v->height[z * W + x] = (int16_t)h;
    }
  }
  // a cell whose picture is sky (the open air beside the tree, filled behind like the ground) is
  // nothing: its walls showed the bark beside it as fins and spikes in the sky
  // (and the fill goes no further back past such a gap: what it raised beyond showed the picture
  // far above it, leaves and bark at the wrong height, as loose blocks in the sky; 12-18 round 9)
  for (int x = 0; x < W; x++)
    for (int z = H - 1, gap = DIORAMA_VOID; z >= 0; z--) {
      int hz = v->height[z * W + x], pr = z - hz;
      if (hz == DIORAMA_VOID || pr < 0 || pr >= H) { gap = DIORAMA_VOID; continue; }
      int c = cls[pr * W + x];
      bool own = (c == C_GROUND || c == C_TOP || c == C_WATER) && v->lift[pr * W + x] == hz;
      if (c == C_SKY) gap = hz;
      else if (hz == gap && !own) v->height[z * W + x] = DIORAMA_VOID;
      else gap = DIORAMA_VOID;
    }
  for (int z = 0; z < H; z++)
    for (int x = 0; x < W; x++) {
      int hz = v->height[z * W + x], pr = z - hz;
      // (the cave's own picture, cave_wall, is on one plane behind it all: a wall here as well showed its
      // clouds cut off square where the picture has the rock, round 20)
      if (v->wall_rows && z < back_wall) { v->height[z * W + x] = DIORAMA_VOID; continue; }
      if (z == back_wall - 1) continue;   // (its top row, whatever the picture has there)
      // (and its last rows, beside the lowest ledge: scraps of rock hung in the air under 4e's, round 20)
      if (v->wall_rows && z >= back_wall && hz < 0 && hz != DIORAMA_VOID && role_at(x / 8, imin(pr, H - 1) / 8) == 'w') { v->height[z * W + x] = DIORAMA_VOID; continue; }
      // (the last row of what a pillar's face fills behind it, showing the first of the pillar's top:
      // white lines behind 4c's pillars)
      if (back_wall > 0 && hz != DIORAMA_VOID && pr >= 0 && pr < H && z + 1 < H && v->height[(z + 1) * W + x] > hz && cls[pr * W + x] == C_GROUND && v->lift[pr * W + x] != hz) v->height[z * W + x] = DIORAMA_VOID;
      if (hz != DIORAMA_VOID && pr >= 0 && pr < H && cls[pr * W + x] == C_SKY) v->height[z * W + x] = DIORAMA_VOID;
      // (a lid showing the picture above its top edge: nothing is there but the trunk at the map's
      // side, going on up past the picture; 12-18 round 8: grey murk over the crown)
      if (hz != DIORAMA_VOID && pr < 0 && !edge_trunk[x]) v->height[z * W + x] = DIORAMA_VOID;
    }
  // (over far scenery, 4a: what is filled in behind a column's last ground shows the picture again too low, a
  // second strip of path behind the path; round 23)
  for (int x = 0; x < W && v->far_w; x++)
    for (int z = 0; z < H; z++)
      if (v->under[z * W + x] == DIORAMA_UNDER_NONE && (z == 0 || v->height[(z - 1) * W + x] == DIORAMA_VOID)) v->height[z * W + x] = DIORAMA_VOID;
  // an island's leaves reaching past the ground over them hang from a row of leaves at its height
  // (step 5: a sheet, no sides; diorama_gl.c; round 20)
  if (v->leaf_x >= 0 && lobed && cur_levels)
    for (int i = 0; i < W * H; i++) {
      int x = i % W, r = i / W, c = plane[i] * W + x, ch = cur_levels->grid[(r / 8) * (W / 8) + x / 8];
      if (cls[i] != C_FACE || role_at(x / 8, r / 8) != 'r' || plane[i] < 0 || plane[i] >= H) continue;
      if (v->height[c] == DIORAMA_VOID) v->height[c] = (int16_t)(ch >= 'A' && ch <= 'Z' ? cur_levels->level[ch - 'A'] : 0), v->step[c] = 5, v->under[c] = v->lift[i];
      else if (v->step[c] == 5 && v->lift[i] < v->under[c]) v->under[c] = v->lift[i];
    }
  // (and where a lobe's lower part hangs further forward, the part behind goes on 14 rows down behind
  // it: a seam of sky showed between them, seen from above)
  if (v->leaf_x >= 0 && lobed)
    for (int i = 0; i < W * H; i++) {
      int x = i % W, r = i / W, e = hung[i] - 1;
      if (e < 0 || cls[i] != C_FACE || -v->lift[i] > 14) continue;
      int d = e - r;   // (its height there, below level 0)
      for (int z = e - 1; z <= e; z++)
        if (z >= 0 && v->height[z * W + x] != DIORAMA_VOID && d < v->under[z * W + x]) v->under[z * W + x] = (int16_t)d;
    }
  // ground under level 0 lies further back than the picture draws it, and the grid's front rows were
  // left empty: it goes on to the edge (terrain_fs repeats its last rows; 44's lava, 4b's swamp)
  for (int x = 0; x < W; x++) {
    int i = (H - 1) * W + x, lv = cls[i] == C_GROUND || cls[i] == C_WATER ? v->lift[i] : 0;
    for (int z = H + lv; z < H; z++)
      if (z >= 0 && v->height[z * W + x] == DIORAMA_VOID) v->height[z * W + x] = (int16_t)lv;
  }
  // a platform in a sheet of ground lower than it (44's lava, 4b's swamp): each picture row where it is
  // and the sheet everywhere else. Filled solid behind each face, the lava behind the bridge's rail
  // stood 24 up as a slab, the far edge had steps and the front cliff no lava at its foot (12-22, round 20)
  int sheet = 0;
  for (int i = 0; i < W * H; i++)
    if ((cls[i] == C_GROUND || cls[i] == C_WATER) && v->lift[i] < sheet) sheet = v->lift[i];
#define SHEET(R, X) ((cls[(R) * W + (X)] == C_GROUND || cls[(R) * W + (X)] == C_WATER) && v->lift[(R) * W + (X)] == sheet)
  if (sheet < 0 && back_wall < 0 && !tree_levels) {
    v->moat = -sheet;
    for (int x = 0; x < W; x++) {
      for (int z = 0; z < H; z++) {
        int pr = z - sheet;
        v->height[z * W + x] = (int16_t)sheet;
        v->step[z * W + x] = pr < H && SHEET(pr, x) ? 0 : 7;
      }
      for (int r = 0; r < H; r++) {
        int i = r * W + x, face = cls[i] == C_FACE;
        if (cls[i] == C_SKY || SHEET(r, x)) continue;
        int z = face ? plane[i] - 1 : r + v->lift[i], h = face ? plane[i] - r : v->lift[i];
        if (z < 0 || z >= H || h <= v->height[z * W + x]) continue;
        v->height[z * W + x] = (int16_t)h, v->step[z * W + x] = (uint8_t)face;
      }
    }
    // the sheet's plainest block: the one of the commonest tiles
    int best = -1;
    for (int bz = 0; bz + 16 <= H; bz += 16)
      for (int bx = 0; bx + 16 <= W; bx += 16) {
        int n = 0, all = 1;
        for (int k = 0; k < 256 && all; k++) all = SHEET(bz + k / 16, bx + k % 16);
        for (int t = 0; t < TWm * (H / 8) && all; t++)
          for (int k = 0; k < 4; k++) n += tile_key(t % TWm, t / TWm) == tile_key(bx / 8 + k % 2, bz / 8 + k / 2);
        if (all && n > best) best = n, v->hang_x = bx, v->hang_z = bz;
      }
    if (best < 0) v->moat = 0;
    for (size_t k = 0; cache.table && cache.bank && best >= 0 && k < sizeof diorama_round_tilesets / sizeof diorama_round_tilesets[0]; k++)
      v->round |= diorama_round_tilesets[k][0] == cache.bank && diorama_round_tilesets[k][1] == cache.entry;
    if (v->round) {
      // the sheet's tiles that stand alone, as often as the picture has them; one always beside the same other (a
      // spike's quarter, the shore under a cliff) is part of something
      static int16_t at[DIORAMA_MAX_W * DIORAMA_MAX_H / 64];
      int n = 0, THm = H / 8, count = 0;
      v->spike[0] = v->spike[1] = -1;
      for (int t = 0; t < TWm * THm; t++) {
        int tx = t % TWm, ty = t / TWm, key = tile_key(tx, ty), same = 0, right = -1, left = -1;
        bool all = key >= 0, r1 = true, l1 = true;
        for (int k = 0; k < 64 && all; k++) all = SHEET(ty * 8 + k / 8, tx * 8 + k % 8);
        if (!all) continue;
        for (int q = 0; q < TWm * THm; q++) {
          if (tile_key(q % TWm, q / TWm) != key) continue;
          int r = q % TWm + 1 < TWm ? tile_key(q % TWm + 1, q / TWm) : -1, l = q % TWm ? tile_key(q % TWm - 1, q / TWm) : -1;
          if (same++ == 0) right = r, left = l;
          r1 &= r == right && r >= 0, l1 &= l == left && l >= 0;
        }
        if (same < 2) continue;
        if (!r1 && !l1) at[n++] = (int16_t)t;
        else if (r1 && tx % 2 == 0 && ty % 2 == 0 && ty + 1 < THm) {
          bool block = true;
          for (int k = 0; k < 256 && block; k++) block = SHEET(ty * 8 + k / 16, tx * 8 + k % 16);
          // (the one whose lower half is one thing too)
          if (block && ++count == 1) v->spike[0] = (int16_t)(tx * 8), v->spike[1] = (int16_t)(ty * 8);
        }
      }
      for (int k = 0; k < 24 && n; k++) {
        int t = at[(k * n + n / 2) / 24];
        v->lava[k][0] = (int16_t)(t % TWm * 8), v->lava[k][1] = (int16_t)(t / TWm * 8);
      }
      if (!n) v->round = false;
    }
  }
#undef SHEET
  // a box standing on the ground (role x, its front's tiles: 02's chests): as deep as its front is
  // tall, its lid the picture's rows over the front (12-22, round 19). Where those rows go up to the picture's top
  // they are the ground behind it (4a's altar: its snow lay on the altar's lid, 16 higher than the snow beside it,
  // spikes where the two outlines met): a slab, the ground whole behind it (12-23, round 23)
  for (int x = 0; x < W; x++)
    for (int r = 0; r < H; r++) {
      int r1 = r, lv = v->lift[r * W + x];
      while (r1 < H && role_at(x / 8, r1 / 8) == 'x') r1++;
      for (int q = r1 > r && 2 * r - r1 <= 0 ? r1 - 7 : r; q < r1; q++)
        if (q + lv >= 0 && q + lv < H) v->height[(q + lv) * W + x] = (int16_t)(lv + r1 - r);
      if (r1 > r) r = r1;
    }
  // a tree's crown (role c, the leaves along the picture's top) is one mass of leaves: in each of its
  // columns everything from its front back to the grid's end rises to one height, the highest the
  // crown's front reaches anywhere, so the leaves stand upright on the plane of what is under them
  // (the picture's crown rows, then its top rows again above, diorama_gl.c) and nothing, the trunk's
  // edge pillar included, rises past them (round 12: flat boxes at four heights, sky over them, the
  // edge pillar's top a loose tower)
  // mist that reaches a corner of the bark (the face beside it in its row stands on another plane)
  // fades out before it: the two planes show the picture at different heights on the screen, so a
  // puff across the corner tore in two (round 12); build_colours scales the mist by this
  for (int r = 0; r < H; r++)
    for (int x = 0; x < W; x++) {
      int i = r * W + x, d = MIST_FADE;
      char rl = role_at(x / 8, r / 8);
      if (cls[i] == C_FACE && rl == 'm')
        for (int k = 1; k < MIST_FADE && d == MIST_FADE; k++)
          for (int s = -1; s <= 1; s += 2) {
            int xx = x + s * k;
            if (xx < 0 || xx >= W || cls[r * W + xx] != C_FACE) continue;
            if (abs(plane[r * W + xx] - plane[i]) > 2) d = k;
          }
      mist_fade[i] = (uint8_t)d;
    }
  if (tree_levels) {
    static int16_t crown_z[DIORAMA_MAX_W];
    int crown_h = DIORAMA_VOID;
    for (int x = 0; x < W; x++) {
      crown_z[x] = -1;
      for (int r = 0; r < H; r++)
        if (role_at(x / 8, r / 8) == 'c' && cls[r * W + x] != C_SKY && r + v->lift[r * W + x] > crown_z[x]) crown_z[x] = (int16_t)(r + v->lift[r * W + x]);
      if (crown_z[x] >= H) crown_z[x] = (int16_t)(H - 1);
      if (crown_z[x] > crown_h) crown_h = crown_z[x];
    }
    for (int x = 0; x < W && crown_h != DIORAMA_VOID; x++)
      for (int z = 0; z <= crown_z[x]; z++)
        if (v->height[z * W + x] == DIORAMA_VOID || v->height[z * W + x] < crown_h) v->height[z * W + x] = (int16_t)crown_h, v->step[z * W + x] = 0;
  }
  // what hangs under a block reaches its front: a face drawn one cell behind a deck's front edge (a
  // pillar piece capped there) carries its depth forward through the cells of the same height in
  // front of it, or the deck's front shows nothing under it (round 10: the branch deck over sky)
  for (int x = 0; x < W; x++)
    for (int z = 1; z < H; z++) {
      int i = z * W + x, hz = v->height[i];
      if (hz == DIORAMA_VOID || v->height[i - W] != hz) continue;
      int16_t ub = v->under[i - W];
      if (ub == DIORAMA_UNDER_DEEP || ub == DIORAMA_UNDER_NONE || v->under[i] == DIORAMA_UNDER_DEEP) continue;
      if (ub < v->under[i]) v->under[i] = ub;
    }
  // a backdrop (role b: the forest far below the tree, seen past the trunk): its cells are drawn far
  // off along the eye's ray (diorama_gl.c N_FAR), the same on the screen, behind everything, in the haze
  // Its top edge meets the trunk beside it where the picture has them meet (12-18 round 9: a lid at
  // its own level sat lower and apart, a green box in the sky): the lid's height is the height the
  // trunk's plane gives the backdrop's top row (a lid and an upright face show the picture at
  // different scales, so they can agree on one row: the top, where the treetops touch the trunk)
  for (int x = 0; x < W; x++) {
    int top = -1;
    for (int r = 0; r < H && top < 0; r++)
      if (role_at(x / 8, r / 8) == 'b') top = r;
    if (top < 0) continue;
    int y = DIORAMA_VOID;
    for (int x2 = x - 1; x2 >= 0 && y == DIORAMA_VOID; x2--)
      if (cls[top * W + x2] == C_FACE) y = plane[top * W + x2] - top;
    // (the cells the column fill gave it at its own level are nothing now)
    for (int r = top; r < H && y != DIORAMA_VOID; r++) {
      int i = r * W + x, z = r + v->lift[i];
      if (role_at(x / 8, r / 8) == 'b' && z >= 0 && z < H) v->height[z * W + x] = DIORAMA_VOID, v->step[z * W + x] = 0;
    }
    for (int r = top; r < H; r++) {
      int i = r * W + x, ly = y == DIORAMA_VOID ? v->lift[i] : y, z = r + ly;
      if (cls[i] == C_SKY || role_at(x / 8, r / 8) != 'b' || z < 0 || z >= H) continue;
      v->step[z * W + x] = 2, v->height[z * W + x] = (int16_t)ly;   // its own lid, whatever a wall behind made it
    }
    // and on past the picture's bottom (its last rows again, diorama_gl.c), to the grid's end: the
    // forest goes on below the frame as the trunk does
    if (y != DIORAMA_VOID && role_at(x / 8, H / 8 - 1) == 'b')
      for (int z = H + y; z < H; z++)
        if (z >= 0) v->step[z * W + x] = 2, v->height[z * W + x] = (int16_t)y;
  }
  // DWM_DIORAMA_SCENE_DUMP=FILE: what was built, for tools/tiles/scene.py check: "DWMSCN1", map, w, h
  // (16 bits each), then per picture pixel its class (0 ground, 1 face, 2 top, 3 void, 4 liquid),
  // its height (lift) and its plane (16 bits each), then the height field (16 bits a cell)
  const char *dump = getenv("DWM_DIORAMA_SCENE_DUMP");
  if (dump && map >= 0) {
    FILE *f = fopen(dump, "wb");
    if (f) {
      uint16_t hdr[3] = {(uint16_t)map, (uint16_t)W, (uint16_t)H};
      fwrite("DWMSCN1", 1, 7, f);
      fwrite(hdr, 2, 3, f);
      fwrite(cls, 1, (size_t)W * H, f);
      fwrite(v->lift, 2, (size_t)W * H, f);
      fwrite(plane, 2, (size_t)W * H, f);
      fwrite(v->height, 2, (size_t)W * H, f);
      fwrite(v->step, 1, (size_t)W * H, f);    // (after: step, under, the picture's alpha = material)
      fwrite(v->under, 2, (size_t)W * H, f);
      for (int i = 0; i < W * H; i++) fputc((int)(v->rgba[i] >> 24), f);
      fclose(f);
    }
  }
}

// how high a picture pixel's ground is: 0 but on an oblique map (build_oblique)
float diorama_lift_at(const DioramaScene *v, float x, float z) {
  if (v->shaft && !v->oblique) return z < v->shaft + 1 ? v->shaft + 1 - z : 0;   // (up its rope)
  if (!v->oblique) return 0;
  int xi = (int)x, zi = (int)z;
  if (xi < 0) xi = 0;
  if (zi < 0) zi = 0;
  if (xi >= v->w) xi = v->w - 1;
  if (zi >= v->h) zi = v->h - 1;
  return v->lift[zi * v->w + xi];
}

// A room with an upper floor (raise_upper, map 12's library): how high the floor under a figure at (x, z)
// is, the stairs one slope; the camera's own way between the two, the same slope wherever it looks
static float upper_slope(const DioramaScene *v, float z) { return v->upper * fminf(fmaxf((v->upper_b - z) / (v->upper_b - v->upper_a), 0), 1); }
float diorama_floor_at(const DioramaScene *v, float x, float z) {
  if (!v->upper || v->w < 8) return 0;
  int tx = (int)fminf(fmaxf(x, 0), v->w - 1.0f) / 8;
  return v->upper_stair[tx] ? upper_slope(v, z) : z < v->upper_z ? (float)v->upper : 0;
}
float diorama_floor_view(const DioramaScene *v, float z) { return v->upper ? upper_slope(v, z) : 0; }

static bool plain_ground(const DioramaScene *v, int tx, int ty);
static bool colour_in(uint32_t c, const uint32_t *set, int n) {
  for (int q = 0; q < n; q++)
    if (set[q] == c) return true;
  return false;
}

// what the ground under card k copies: the left x of the tile column beside it, or CARD_FRONT, the
// tile row in front of it; of those (not cards, on the map) the one whose floor at the card's foot is
// lowest, the left, the right, the front if they are alike (a brazier by the room's wall stands on
// the floor at its other side; one in a passage two tiles wide between walls, on the floor in front
// of it); -1 when none will do
enum { CARD_FRONT = -2, CARD_OWN = -3 };
static int card_side(const DioramaScene *v, int k) {
  int x0 = v->card[k].x0, x1 = v->card[k].x1, z = v->card[k].z, ty = (z - 1) / 8, W = v->w, best = -1, low = 0;
  bool front = z + 8 <= v->h;
  for (int x = x0; front && x < x1; x += 8) front = tile_mat(x / 8, ty + 1) != DIORAMA_TM_CARD;
  // (in a wood of cards, the nearest tile column out at its sides that isn't one)
  int l = x0 - 8, r = x1;
  while (l >= 0 && l >= x0 - 32 && tile_mat(l / 8, ty) == DIORAMA_TM_CARD) l -= 8;
  while (r + 8 <= W && r < x1 + 32 && tile_mat(r / 8, ty) == DIORAMA_TM_CARD) r += 8;
  const int at[3] = {l >= 0 && tile_mat(l / 8, ty) != DIORAMA_TM_CARD ? l : -1,
                     r + 8 <= W && tile_mat(r / 8, ty) != DIORAMA_TM_CARD ? r : -1, front ? CARD_FRONT : -1};
  // (in a room, not water where one of the others is floor: 28's and 26's pillars stand on the floor at
  // the pool's edge, and the water beside them, the lowest, sank the ground under them; 12-22 round 19)
#define SIDE_H(q) (at[q] == CARD_FRONT ? v->height[z * W + x0] : v->height[(z - 1) * W + at[q]])
  bool dry = false;
  for (int q = 0; q < 3 && room_tileset(); q++) dry = dry || (at[q] != -1 && SIDE_H(q) == 0);
  for (int q = 0; q < 3; q++) {
    if (at[q] == -1 || (dry && SIDE_H(q) < 0)) continue;
    int hq = SIDE_H(q);
    if (best == -1 || hq < low || (hq == low && best != CARD_FRONT && abs(at[q] - x0) < abs(best - x0) && at[q] != CARD_FRONT)) best = at[q], low = hq;
  }
#undef SIDE_H
  // (on ground the player walks on, only a wall beside it, or nothing (a wood along the map's edge):
  // its own ground, level; 32's trees beside the castle stood on its wall's height; 12-22, round 19)
  bool own = best == -1 || (low > 0 && low != DIORAMA_VOID);
  for (int x = x0; own && x < x1; x += 8) own = best == -1 || kind[ty * (W / 8) + x / 8] == K_FLOOR;
  // (nor in a room a wall at both sides and in front, where the floor goes on right behind all of it: 05's hay
  // along the front hedge stood on slabs of the hedge as tall as it; 12-23, round 23)
  int by = (z - v->card[k].h) / 8 - 1;
  bool open = !own && front && low > 0 && low != DIORAMA_VOID && room_tileset() && by >= 0;
  for (int x = x0; open && x < x1; x += 8) open = plain_ground(v, x / 8, by) && v->height[by * 8 * W + x] == 0;
  own = own || open;
  return own ? CARD_OWN : best;
}

// what the top of an inset picture (tile column tx, rows z - ph .. z) shows: its tile column when
// the row over it is on the map, else the nearest column at its side that isn't inset there; -1 none
// is pixel (x, y) of a card (x0..x1) the room behind the thing. By pattern (pattern 1): the pixel at
// the same place in a tile beside the card (the first two out on each side that aren't cards) has
// its colour, the floor's or the wall's pattern going on behind it (12-18: a pot's black outline and
// grey body are the cracked floor's colours too, and a set of colours took the pot). By colour
// (pattern 0, where the pattern beside it isn't the one behind it: a brazier's bricks by the
// room's edge): one of the colours bg round it
// a card's background, read off the picture beside it 16 pixels at a time (floors and bricks repeat
// every 16: 12-18, 8 tore 0f's barrels, half their pixels read off the next brick) (c 0, 1: the
// first and second place out at its left that isn't on a card, past other cards (barrels stacked
// round a hole have the floor two barrels off); 2, 3 at its right; 4, 5 the first and second in
// front of its foot: a row of trees along the map's top has nothing at its sides): 1 pixel (x, y)
// has the colour there, 0 not, -1 nothing to read there
static int card_ref(const DioramaScene *v, int x0, int x1, int z, int c, int x, int y) {
  int rx = x, ry = y;
  if (c < 4) {
    int found = -1, s = c < 2 ? -16 : 16;
    rx = -1;
    for (int xr = x + s; xr >= 0 && xr < v->w && xr > x0 - 112 && xr < x1 + 112; xr += s) {
      if (xr >= x0 && xr < x1) continue;
      if (tile_mat(xr / 8, y / 8) == DIORAMA_TM_CARD) continue;
      if (++found == c % 2) { rx = xr; break; }
    }
  } else {
    ry = y + 16 * ((z - y + 15) / 16) + (c - 4) * 16;
  }
  if (rx < 0 || rx >= v->w || ry < 0 || ry >= v->h || tile_mat(rx / 8, ry / 8) == DIORAMA_TM_CARD) return -1;
  return !((v->rgba[y * v->w + x] ^ v->rgba[ry * v->w + rx]) & 0xffffffu);
}

// is pixel (x, y) of a card (x0..x1, rows top..z) the room behind the thing, by pattern: the first of
// the card's references (order: the one that fits its edge best first) that can be read has its
// colour there, and with r 1 the pixels round it in the card too (12-18: a pot's black outline and
// grey body are the cracked floor's colours as well, and a set of colours took the pot; a busy
// floor's three colours match a barrel's insides here and there, a pixel at a time)
static bool card_pat(const DioramaScene *v, int x0, int x1, int top, int z, int x, int y, const int *dx, const int *dy, const int *order, int r) {
  for (int q = 0; q < 6; q++) {
    int c = order[q], m = card_ref(v, x0, x1, z, c, x, y);
    if (m < 0) continue;
    if (!m) return false;
    for (int b = -r; b <= r; b++)
      for (int a = -r; a <= r; a++)
        if (x + a >= x0 && x + a < x1 && y + b >= top && y + b < z && card_ref(v, x0, x1, z, c, x + a, y + b) == 0) return false;
    return true;
  }
  return false;
}

// the ground each of a card's tiles is drawn over: of the tiles round it (12 out each way) that aren't
// cards, the one whose pixels agree with it in most places, as the corner of that tile in the map's
// picture (-1: none agrees with a quarter of it). The game draws a brazier over the very floor tile
// that lies round it elsewhere (12-18: comparing with the picture beside a thing missed wherever the
// floor beside it is another tile, a carpet's edge or a wall's foot)
static int16_t under_at[(DIORAMA_MAX_W / 8) * 8][2];
static void card_under(const DioramaScene *v, int x0, int x1, int z, int h) {
  int cw = x1 - x0, W = v->w, TWm = v->w / 8, THm = v->h / 8;
  for (int ty = (z - h) / 8; ty < z / 8; ty++)
    for (int tx = x0 / 8; tx < x1 / 8; tx++) {
      int t = (ty - (z - h) / 8) * (cw / 8) + tx - x0 / 8, best = 15;
      under_at[t][0] = under_at[t][1] = -1;
      for (int ry = ty - 12; ry <= ty + 12; ry++)
        for (int rx = tx - 12; rx <= tx + 12; rx++) {
          if (rx < 0 || ry < 0 || rx >= TWm || ry >= THm || tile_mat(rx, ry) == DIORAMA_TM_CARD) continue;
          // (agreeing in two colours at least, 4 pixels each: 05's tree creature agreed with a black
          // doorway in its dark pixels and stood on black, 12-19)
          int n = 0, nc = 0;
          uint32_t col[4];
          int cn[4] = {0};
          for (int i = 0; i < 64; i++) {
            uint32_t a = v->rgba[(ty * 8 + i / 8) * W + tx * 8 + i % 8] & 0xffffffu;
            if ((a ^ v->rgba[(ry * 8 + i / 8) * W + rx * 8 + i % 8]) & 0xffffffu) continue;
            n++;
            int c = 0;
            while (c < nc && col[c] != a) c++;
            if (c == nc && nc < 4) col[nc++] = a;
            if (c < 4) cn[c]++;
          }
          int two = 0;
          for (int c = 0; c < nc; c++) two += cn[c] >= 4;
          if (n > best && n < 64 && two >= 2) best = n, under_at[t][0] = (int16_t)(rx * 8), under_at[t][1] = (int16_t)(ry * 8);
        }
    }
}

static int lum8(uint32_t c);
// is tile (tx, ty) plain floor (no material)
static bool plain_ground(const DioramaScene *v, int tx, int ty) {
  return tx >= 0 && ty >= 0 && tx < v->w / 8 && ty < v->h / 8 && tile_mat(tx, ty) == DIORAMA_TM_NONE && kind[ty * (v->w / 8) + tx] == K_FLOOR;
}

// a room's cards, once cut: the ground under each tile again (under_at), by the pixels where the room
// shows only (card_under compares the whole tile, and 07's statue agreed with the cyan border's tile
// in its own cream; 12-22 round 19): the plain floor tile that has nine in ten of them, 6 at least
// (not black alone, a doorway's: 05's boulders stood on one), the commonest on the map of those alike.
// A tile the thing covers takes the ground of the nearest one that has it, the tile of that floor's
// block at the same place. False: none was found, under_at is as it was
// by_shade: the same by each pixel's shade (its palette's entry, shade_at), not its colour, two shades
// at least: the game draws the floor round a thing in the thing's palette (2c's pillars and 29's braziers
// stand on its cobble in their own cream and tan, and took the brown plates beside them; 12-22 round 20)
static uint8_t shade_at[DIORAMA_MAX_W * DIORAMA_MAX_H];
static bool card_ground(const DioramaScene *v, int x0, int x1, int z, int h, const uint8_t *bare, bool by_shade) {
  int cw = x1 - x0, W = v->w, TWc = cw / 8, THc = h / 8, found = 0;
  static int16_t at[(DIORAMA_MAX_W / 8) * 8][2];
  static int often[512];
  memset(often, 0, sizeof often);
  for (int ty = 0; ty < v->h / 8; ty++)
    for (int tx = 0; tx < W / 8; tx++)
      if (plain_ground(v, tx, ty) && tile_key(tx, ty) >= 0) often[tile_key(tx, ty)]++;
  for (int t = 0; t < TWc * THc; t++) {
    int tx = x0 / 8 + t % TWc, ty = (z - h) / 8 + t / TWc, px[64], n = 0, best = 0, common = 0, far_ = 0;
    at[t][0] = at[t][1] = -1;
    for (int i = 0; i < 64; i++)
      if (bare[(t / TWc * 8 + i / 8) * cw + t % TWc * 8 + i % 8]) px[n++] = i;
    if (n < 6) continue;
    int out = by_shade ? 20 : 12;   // (2e's brazier is 14 from the cobble it stands on)
    for (int ry = ty - out; ry <= ty + out; ry++)
      for (int rx = tx - out; rx <= tx + out; rx++) {
        if (!plain_ground(v, rx, ry)) continue;
        int m = 0, lit = 0, sh[4] = {0}, d = abs(rx - tx) + abs(ry - ty), o = tile_key(rx, ry) >= 0 ? often[tile_key(rx, ry)] : 0;
        for (int k = 0; k < n && (k - m) * 10 <= n; k++) {
          uint32_t c = v->rgba[(ty * 8 + px[k] / 8) * W + tx * 8 + px[k] % 8] & 0xffffffu;
          int own_ = (ty * 8 + px[k] / 8) * W + tx * 8 + px[k] % 8, at_ = (ry * 8 + px[k] / 8) * W + rx * 8 + px[k] % 8;
          if (by_shade ? shade_at[own_] != shade_at[at_] : (c ^ v->rgba[at_]) & 0xffffffu) continue;
          m++, sh[shade_at[at_] & 3]++, lit += lum8(c) > lum8(0x202020u);
        }
        // (a wall's foot has its dark line in the tile: only where no other floor fits nearly as well)
        if (m * 10 < n * 9) continue;
        if (by_shade && (sh[0] >= 2) + (sh[1] >= 2) + (sh[2] >= 2) + (sh[3] >= 2) < 2) continue;
        if (!plain_ground(v, rx, ry - 1)) m -= n / 10 + 1;
        if (lit >= 3 && (m > best || (m == best && (o > common || (o == common && d < far_)))))
          best = m, common = o, far_ = d, at[t][0] = (int16_t)(rx * 8), at[t][1] = (int16_t)(ry * 8);
      }
    found += at[t][0] >= 0;
  }
  if (!found) return false;
  for (int t = 0; t < TWc * THc; t++) {
    int near = -1, dn = 0;
    for (int q = 0; q < TWc * THc; q++) {
      int d = abs(q % TWc - t % TWc) + abs(q / TWc - t / TWc);
      if (at[q][0] >= 0 && (near < 0 || d < dn)) near = q, dn = d;
    }
    int ux = at[near][0] / 8, uy = at[near][1] / 8;
    int bx = (near % TWc - t % TWc) % 2 ? ux ^ 1 : ux, by = (near / TWc - t / TWc) % 2 ? uy ^ 1 : uy;
    // (not a wall's foot, its dark line drawn in the tile: 07's statues had it as a dash beside them)
    if (plain_ground(v, bx, by) && plain_ground(v, bx, by - 1)) ux = bx, uy = by;
    under_at[t][0] = (int16_t)(ux * 8), under_at[t][1] = (int16_t)(uy * 8);
  }
  return true;
}

// (floor labelled flat counts here: 4f's stone round its candelabra is)
static bool ground_or_flat(const DioramaScene *v, int tx, int ty) {
  return plain_ground(v, tx, ty) || (tx >= 0 && ty >= 0 && tx < v->w / 8 && ty < v->h / 8 && tile_mat(tx, ty) == DIORAMA_TM_FLAT);
}

// a room's card whose cut-away pixels match no floor tile (their palette lacks the floor's second
// colour): the commonest floor tile a quarter of which at least is the colour most of them are, its block's four tiles
// (10's planters stand in the brick floor's cream beside a blue carpet, and took the carpet's edge;
// 12-22 round 20)
static bool card_ground_colour(const DioramaScene *v, int x0, int x1, int z, int h, const uint8_t *bare) {
  int cw = x1 - x0, W = v->w, bn = 0, all = 0, best = -1, common = 0;
  uint32_t bc = 0;
  // (its bottom tile row's: higher up a wall shows behind it, 07's pots)
  for (int p = cw * (h - 8); p < cw * h; p++) {
    if (!bare[p]) continue;
    uint32_t c = v->rgba[(z - h + p / cw) * W + x0 + p % cw] & 0xffffffu;
    int n = 0;
    for (int q = cw * (h - 8); q < cw * h; q++) n += bare[q] && (v->rgba[(z - h + q / cw) * W + x0 + q % cw] & 0xffffffu) == c;
    all++;
    if (n > bn) bn = n, bc = c;
  }
  if (all < 8 || bn * 5 < all * 2 || lum8(bc) <= lum8(0x202020u)) return false;
  static int often[512];
  memset(often, 0, sizeof often);
  for (int pass = 0; pass < 2; pass++)
    for (int ty = 0; ty + 1 < v->h / 8; ty += 2)
      for (int tx = 0; tx + 1 < W / 8; tx += 2) {
        int key = tile_key(tx, ty);
        if (key < 0 || !ground_or_flat(v, tx, ty) || !ground_or_flat(v, tx + 1, ty) || !ground_or_flat(v, tx, ty + 1) || !ground_or_flat(v, tx + 1, ty + 1)) continue;
        if (!pass) { often[key]++; continue; }
        int n = 0, line[4] = {0};
        for (int i = 0; i < 256; i++) {
          uint32_t c = v->rgba[(ty * 8 + i / 16) * W + tx * 8 + i % 16] & 0xffffffu;
          n += c == bc;
          if (lum8(c) <= lum8(0x202020u)) line[0] += i % 16 == 0, line[1] += i % 16 == 15, line[2] += i / 16 == 0, line[3] += i / 16 == 15;
        }
        // (not one along a wall, its dark line down the block's side: 4d's and 49's braziers had it beside them)
        if (line[0] >= 14 || line[1] >= 14 || line[2] >= 14 || line[3] >= 14) continue;
        if (n >= 64 && often[key] > common) common = often[key], best = ty * (W / 8) + tx;
      }
  if (best < 0) return false;
  for (int t = 0; t < cw / 8 * h / 8; t++) {
    under_at[t][0] = (int16_t)((best % (W / 8) + (x0 / 8 + t % (cw / 8)) % 2) * 8);
    under_at[t][1] = (int16_t)((best / (W / 8) + ((z - h) / 8 + t / (cw / 8)) % 2) * 8);
  }
  return true;
}

// a room whose tileset names the floor under its cards (materials.txt ground=TILE): that tile, wherever it
// is on the map (37's demons stand in an alcove of the carpet drawn in its orange and cream mixed: neither
// its border nor the cobble by the door; 12-22 round 20)
static bool card_ground_label(const DioramaScene *v, int tiles) {
  for (size_t i = 0; i < sizeof diorama_card_grounds / sizeof diorama_card_grounds[0]; i++) {
    if (!cache.bank || diorama_card_grounds[i].bank != cache.bank || diorama_card_grounds[i].entry != cache.entry) continue;
    for (int q = 0; q < v->w / 8 * (v->h / 8); q++)
      if (tile_key(q % (v->w / 8), q / (v->w / 8)) == diorama_card_grounds[i].tile) {
        for (int t = 0; t < tiles; t++) under_at[t][0] = (int16_t)(q % (v->w / 8) * 8), under_at[t][1] = (int16_t)(q / (v->w / 8) * 8);
        return true;
      }
  }
  return false;
}

// is a tile round (tx, ty) water
static bool by_water(const DioramaScene *v, int tx, int ty) {
  for (int q = 0; q < 9; q++) {
    int x = tx - 1 + q % 3, y = ty - 1 + q / 3;
    if (x >= 0 && y >= 0 && x < v->w / 8 && y < v->h / 8 && kind[y * (v->w / 8) + x] == K_WATER) return true;
  }
  return false;
}

// cut card k's background in one way (mode 0 by the colours bg round it, 1 by the pattern beside it a
// pixel at a time, 2 by the one reference that fits its edge best, three by three, 4 by that one a
// pixel at a time): from its edge,
// through room two by two at least (the flood doesn't run in through the one-pixel gaps between
// leaves: 12-18 a pot of flowers came out full of holes), then a pixel's edge of it more. bare: 1
// or 2 where the room shows; returns the pixels kept
static int card_cut(const DioramaScene *v, int x0, int x1, int z, int h, int mode, const uint32_t *bg, int nbg,
                    const int *dx, const int *dy, const int *order, uint8_t *bare) {
  static uint8_t isbg[DIORAMA_MAX_W * 64], wide[DIORAMA_MAX_W * 64];
  static int stack[DIORAMA_MAX_W * 64];
  int cw = x1 - x0, W = v->w, top = 0, kept = 0;
  for (int p = 0; p < cw * h; p++) {
    int x = x0 + p % cw, y = z - h + p / cw;
    bare[p] = 0;
    if (mode == 0) isbg[p] = colour_in(v->rgba[y * W + x] & 0xffffffu, bg, nbg);
    else if (mode == 5) {
      // (each tile's own ground: card_under)
      int t = ((y - (z - h)) / 8) * (cw / 8) + (x - x0) / 8, ux = under_at[t][0], uy = under_at[t][1];
      isbg[p] = ux >= 0 && !((v->rgba[y * W + x] ^ v->rgba[(uy + y % 8) * W + ux + x % 8]) & 0xffffffu);
    } else if (mode == 2 || mode == 4) isbg[p] = card_pat(v, x0, x1, z - h, z, x, y, dx, dy, order, 0);
    else {
      isbg[p] = 0;
      for (int c = 0; c < 6 && !isbg[p]; c++) isbg[p] = card_ref(v, x0, x1, z, c, x, y) == 1;
    }
  }
#define BG_AT(x, y) ((x) < 0 || (x) >= cw || (y) < 0 || (y) >= h || isbg[(y) * cw + (x)])
  for (int p = 0; p < cw * h; p++) {
    int x = p % cw, y = p / cw;
    wide[p] = 0;
    for (int a = -1; a <= 0 && isbg[p]; a++)
      for (int b = -1; b <= 0; b++)
        if (BG_AT(x + a, y + b) && BG_AT(x + a + 1, y + b) && BG_AT(x + a, y + b + 1) && BG_AT(x + a + 1, y + b + 1)) wide[p] = 1;
    if (mode == 2 && wide[p]) wide[p] = card_pat(v, x0, x1, z - h, z, x0 + x, z - h + y, dx, dy, order, 1);
  }
#undef BG_AT
  for (int p = 0; p < cw * h; p++) {
    int x = p % cw, y = p / cw;
    if ((x == 0 || x == cw - 1 || y == 0 || y == h - 1) && wide[p]) bare[p] = 1, stack[top++] = p;
  }
  while (top) {
    int p = stack[--top], x = p % cw, y = p / cw;
    const int nb[4] = {x > 0 ? p - 1 : -1, x < cw - 1 ? p + 1 : -1, y > 0 ? p - cw : -1, y < h - 1 ? p + cw : -1};
    for (int q = 0; q < 4; q++)
      if (nb[q] >= 0 && !bare[nb[q]] && wide[nb[q]]) bare[nb[q]] = 1, stack[top++] = nb[q];
  }
  for (int p = 0; p < cw * h; p++) {
    int x = p % cw, y = p / cw;
    if (isbg[p] && !bare[p] &&
        ((x > 0 && bare[p - 1] == 1) || (x < cw - 1 && bare[p + 1] == 1) || (y > 0 && bare[p - cw] == 1) || (y < h - 1 && bare[p + cw] == 1)))
      bare[p] = 2;
    kept += !bare[p];
  }
  return kept;
}

// cut a card by its outline (materials.txt card.outline): the room is what the card's edge reaches
// through every colour but its darkest (the thing's outline), and of what that keeps only the biggest
// piece and what is enclosed by it stays (a crack in the floor beside it, drawn in black too, is not
// the thing). Returns the pixels kept
static int lum8(uint32_t c);
static int card_outline(const DioramaScene *v, int x0, int x1, int z, int h, uint8_t *bare) {
  static int stack[DIORAMA_MAX_W * 64];
  static int32_t comp[DIORAMA_MAX_W * 64];
  int cw = x1 - x0, W = v->w, top = 0, kept = 0;
  uint32_t dark = 0xffffffu;
  for (int p = 0; p < cw * h; p++) {
    uint32_t c = v->rgba[(z - h + p / cw) * W + x0 + p % cw] & 0xffffffu;
    if (lum8(c) < lum8(dark)) dark = c;
  }
  for (int p = 0; p < cw * h; p++) {
    int x = p % cw, y = p / cw;
    bool ink = (v->rgba[(z - h + y) * W + x0 + x] & 0xffffffu) == dark;
    bare[p] = 0;
    if (!ink && (x == 0 || x == cw - 1 || y == 0)) bare[p] = 1, stack[top++] = p;
  }
  while (top) {
    int p = stack[--top], x = p % cw, y = p / cw;
    const int nb[4] = {x > 0 ? p - 1 : -1, x < cw - 1 ? p + 1 : -1, y > 0 ? p - cw : -1, y < h - 1 ? p + cw : -1};
    for (int q = 0; q < 4; q++)
      if (nb[q] >= 0 && !bare[nb[q]] && (v->rgba[(z - h + nb[q] / cw) * W + x0 + nb[q] % cw] & 0xffffffu) != dark) bare[nb[q]] = 1, stack[top++] = nb[q];
  }
  // the biggest piece kept
  int best = -1, bestn = 0;
  for (int p = 0; p < cw * h; p++) comp[p] = -1;
  for (int s = 0; s < cw * h; s++) {
    if (bare[s] || comp[s] >= 0) continue;
    int n = 0;
    comp[s] = s, stack[top++] = s;
    while (top) {
      int p = stack[--top], x = p % cw, y = p / cw;
      n++;
      const int nb[4] = {x > 0 ? p - 1 : -1, x < cw - 1 ? p + 1 : -1, y > 0 ? p - cw : -1, y < h - 1 ? p + cw : -1};
      for (int q = 0; q < 4; q++)
        if (nb[q] >= 0 && !bare[nb[q]] && comp[nb[q]] < 0) comp[nb[q]] = s, stack[top++] = nb[q];
    }
    if (n > bestn) bestn = n, best = s;
  }
  for (int p = 0; p < cw * h; p++) {
    if (!bare[p] && comp[p] != best) bare[p] = 1;
    kept += !bare[p];
  }
  return kept;
}

// the room a cut lets show inside the things: cut pixels between two kept ones of the same piece in
// their row, and in their column (a cut that ran into the thing leaves it full of holes and slits;
// the room between the heads of a crowd is between two pieces). After card_pieces (piece_of)
static int32_t piece_of[DIORAMA_MAX_W * 64];
static int card_holes(const uint8_t *bare, int cw, int h) {
  int n = 0;
  for (int y = 0; y < h; y++)
    for (int x = 0, last = -1; x < cw; x++) {
      if (bare[y * cw + x]) continue;
      if (last >= 0 && piece_of[y * cw + last] == piece_of[y * cw + x]) n += x - last - 1;
      last = x;
    }
  for (int x = 0; x < cw; x++)
    for (int y = 0, last = -1; y < h; y++) {
      if (bare[y * cw + x]) continue;
      if (last >= 0 && piece_of[last * cw + x] == piece_of[y * cw + x]) n += y - last - 1;
      last = y;
    }
  return n / 2;
}

// how many bits a cut leaves: kept parts not joined side to side, of 3 pixels or more but small (a
// fortieth of the card, 12 pixels at least), not on the floor (a coffin's feet): a cut that ran
// into the thing leaves it in bits
static int card_pieces(const uint8_t *bare, int cw, int h, int *specks) {
  static uint8_t seen[DIORAMA_MAX_W * 64];
  static int stack[DIORAMA_MAX_W * 64];
  memset(seen, 0, (size_t)cw * h);
  int pieces = 0;
  *specks = 0;
  for (int s = 0; s < cw * h; s++) {
    if (bare[s] || seen[s]) continue;
    int top = 0, n = 0, foot = 0;
    seen[s] = 1, stack[top++] = s;
    while (top) {
      int p = stack[--top], x = p % cw, y = p / cw;
      n++, foot |= y >= h - 2, piece_of[p] = s;
      const int nb[4] = {x > 0 ? p - 1 : -1, x < cw - 1 ? p + 1 : -1, y > 0 ? p - cw : -1, y < h - 1 ? p + cw : -1};
      for (int q = 0; q < 4; q++)
        if (nb[q] >= 0 && !bare[nb[q]] && !seen[nb[q]]) seen[nb[q]] = 1, stack[top++] = nb[q];
    }
    pieces += n >= 3 && n < (cw * h / 40 > 12 ? cw * h / 40 : 12) && !foot;
    *specks += n < 3;
  }
  return pieces;
}

// is card k against a wall at column x: the cell over its top as tall as the card or taller
static bool card_back(const DioramaScene *v, int k, int x) {
  int z = v->card[k].z, h = v->card[k].h, y = z - h - 1;
  // (a room's walls stand upright at their foot (upright_walls): nothing to bring forward; 07's
  // statues stood in front of a block of bark, round 8)
  if (y < 0 || room_tileset()) return false;
  int hb = v->height[y * v->w + x];
  return hb != DIORAMA_VOID && hb + 2 >= h + v->card[k].rise;
}

// a hand mask's bit (cache.cmask, cache.cglow) at pixel (x, y) of the map, the tile there flipped as the map has it
static bool cmask_at(int key, int x, int y, const uint8_t (*mask)[8]) {
  int at = cache.s[(y / 8 / TH) * 4 + x / 8 / TW].attr[(y / 8) % TH][(x / 8) % TW];
  return (mask[key][at & 0x40 ? 7 - y % 8 : y % 8] >> (7 - (at & 0x20 ? 7 - x % 8 : x % 8))) & 1;
}

// is card k drawn over a room's front wall, its foot at the map's bottom edge (1f's stumps)
static bool card_over_wall(const DioramaScene *v, int k) {
  int side = v->card[k].side;
  return room_tileset() && v->card[k].z >= v->h && side >= 0 && kind[(v->h / 8 - 1) * (v->w / 8) + side / 8] == K_WALL &&
         tile_mat(side / 8, v->h / 8 - 1) == DIORAMA_TM_NONE;
}

static int far_of(void) {   // the tileset's strip in diorama_far, -1 none
  for (int k = 0; k < (int)(sizeof diorama_far / sizeof diorama_far[0]); k++)
    if (cache.table && diorama_far[k].bank == cache.bank && diorama_far[k].entry == cache.entry) return k;
  return -1;
}

static int inset_lid(int tx, int z, int ph) {
  // (not when that row is another thing, open sky or, outside the rooms, a tile of another palette:
  // 3a's plaques have the sky right over them; 12-22, round 19)
  int ty = (z - ph) / 8;
  if (ty > 0) {
    const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW], *o = &cache.s[((ty - 1) / TH) * 4 + tx / TW];
    if (tile_mat(tx, ty - 1) != DIORAMA_TM_SKY && (room_tileset() || !((s->attr[ty % TH][tx % TW] ^ o->attr[(ty - 1) % TH][tx % TW]) & 7))) return tx;
  }
  // (a wall's end has an outline down its side, a black line up the lid beside 3a's first plaque: over far
  // scenery first a tile that comes twice side by side; round 23)
  for (int run = far_of() >= 0; run >= 0; run--)
    for (int d = 1; d < 64; d++)
      for (int s = -1; s <= 1; s += 2) {
        int x = tx + s * d, r = (z - 1) / 8;
        if (x >= 0 && x < (int)(cache.w / 8) && tile_mat(x, r) != DIORAMA_TM_INSET && (!run || tile_key(x, r) == tile_key(x + s, r))) return x;
      }
  return -1;
}

// whether a card's tile and the one under it are two different things by their hand masks, one of them
// marked alone (3f: a fire over the foot of a tree stood up as one tall card with it; 12-22, round 19.
// Not any two masks: 47's and 2d's pillars have one for each of their pieces)
static bool other_mask(int tx, int ty) {
  int a = tile_key(tx, ty), b = tile_key(tx, ty + 1);
  return a >= 0 && b >= 0 && cache.has_cmask[a] && cache.has_cmask[b] && cache.cprop[a] != cache.cprop[b];
}

static uint8_t moss_from[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];   // build_heights: the tile row of the mossy wall that goes on behind furniture here (0: none)
// a tile of a wall's outer face over the open sky (materials.txt sky.face)
static bool outer_face(int tx, int ty) { return tile_mat(tx, ty) == DIORAMA_TM_SKY && tile_key(tx, ty) >= 0 && cache.cut[tile_key(tx, ty)] == 1; }

static void shape_heights(DioramaScene *v, GB *gb, uint8_t lcdc) {
  int W = v->w, TWm = W / 8, THm = v->h / 8;
  v->stands = 0;
  models = 0;
  v->props = 0, v->bare = false;
  v->props_version++;
  memset(model_cut, 0, (size_t)W * v->h);
  for (int by = 0; cache.table && by < THm / 2; by++)
    for (int bx = 0; bx < TWm / 2; bx++) {
      if (!block_mats(bx, by, DIORAMA_TM_LOW)) continue;
      for (int q = 0; q < 4; q++) {
        int tx = bx * 2 + q % 2, ty = by * 2 + q / 2;
        if (kind[ty * TWm + tx] != K_WALL) continue;
        for (int y = ty * 8; y < ty * 8 + 8; y++)
          for (int x = tx * 8; x < tx * 8 + 8; x++) {
            // (a low thing with a hand mask rises by its outline, the floor round it stays floor:
            // 06's and 0c's round tables lay on a square slab of floor; 12-22 round 19)
            int key = tile_key(tx, ty);
            v->height[y * W + x] = key >= 0 && cache.has_cmask[key] && !cmask_at(key, x, y, cache.cmask) ? 0 : LOW_H;
          }
      }
    }
#define STAND_MAT(tx, ty) (cache.table ? tile_mat(tx, ty) : DIORAMA_TM_NONE)
  for (int tx = 0; tx < TWm; tx++)
    for (int t0 = 0; t0 < THm;) {
      int sm = STAND_MAT(tx, t0);
      if (sm != DIORAMA_TM_STAND && sm != DIORAMA_TM_POST) { t0++; continue; }
      int t1 = t0;
      // (a column of the same furniture stacked, a fence of posts: each one stands alone, the run
      // ends where its first tile comes again)
      while (t1 + 1 < THm && STAND_MAT(tx, t1 + 1) == sm && tile_key(tx, t1 + 1) != tile_key(tx, t0)) t1++;
      int z = (t1 + 1) * 8, h = (t1 - t0 + 1) * 8;
      if (h > 64) h = 64;
      // its top: the picture's top two rows (a rim), a post's its top third (the cut face)
      int top = sm == DIORAMA_TM_POST ? h * 3 / 8 : 2, bh = h;
      // (in a room, tall furniture as the picture has it: its top tile row the lid, the rest its
      // front, h - 8 high: 12's bookcases showed
      // their orange frame on the lid and their cream top on the front, round 10)
      // (two tiles too, as a chest: its lid band and studs on the lid, the rest its front; the top two
      // rows drawn back over a full-height box made plain or striped lids, rounds 16-17)
      if (sm == DIORAMA_TM_STAND && h >= 16) top = 8, bh = h - 8;
      for (int y = z - h; y < z; y++)
        for (int x = tx * 8; x < tx * 8 + 8; x++) if (y >= z - 8 || !moss_from[(y / 8) * TWm + tx]) v->height[y * W + x] = (int16_t)(y < z - 8 ? 0 : bh);
      // one box with the column beside it when they are alike
      int n = v->stands, k = 0;
      while (k < n && !(v->stand[k].x1 == tx * 8 && v->stand[k].z == z && v->stand[k].h == h && !v->stand[k].inset && v->stand[k].top == top)) k++;
      if (k < n) v->stand[k].x1 = (int16_t)(tx * 8 + 8);
      else if (n < (int)(sizeof v->stand / sizeof v->stand[0])) {
        v->stand[n].x0 = (int16_t)(tx * 8), v->stand[n].x1 = (int16_t)(tx * 8 + 8);
        v->stand[n].z = (int16_t)z, v->stand[n].h = (int16_t)h, v->stand[n].inset = 0, v->stand[n].top = (int16_t)top;
        v->stands++;
      }
      t0 = t1 + 1;
    }
#undef STAND_MAT
  // small things stood up as cards: a column of card tiles (a stack of the same thing ends where its
  // first tile comes again), side by side ones of the same height one card; the ground under it
  // takes the height beside it (the tile column to its left, else its right), row by row
  v->cards = 0;
  for (int tx = 0; cache.table && tx < TWm; tx++)
    for (int t0 = 0; t0 < THm;) {
      if (tile_mat(tx, t0) != DIORAMA_TM_CARD) { t0++; continue; }
      int t1 = t0;
      // (or at a tile a hand mask puts in its prop's top row: 3b's audience, a row of people behind
      // another, stood up as one card lay on the floor, 12-19)
      while (t1 + 1 < THm && tile_mat(tx, t1 + 1) == DIORAMA_TM_CARD && tile_key(tx, t1 + 1) != tile_key(tx, t0) &&
             !(tile_key(tx, t1 + 1) >= 0 && cache.ctop[tile_key(tx, t1 + 1)]) && !other_mask(tx, t1))
        t1++;
      int z = (t1 + 1) * 8, h = (t1 - t0 + 1) * 8, n = v->cards, k = 0;
      t0 = t1 + 1;
      if (h > (v->oblique ? 112 : 64)) h = v->oblique ? 112 : 64;   // (04's beanstalk: 12 tiles; 12-23, round 23)
      while (k < n && !(v->card[k].x1 == tx * 8 && v->card[k].z == z && v->card[k].h == h)) k++;
      if (k < n) v->card[k].x1 = (int16_t)(tx * 8 + 8);
      else if (n < (int)(sizeof v->card / sizeof v->card[0])) {
        v->card[n].x0 = (int16_t)(tx * 8), v->card[n].x1 = (int16_t)(tx * 8 + 8), v->card[n].z = (int16_t)z, v->card[n].h = (int16_t)h;
        v->cards++;
      }
    }
  for (int k = 0; k < v->cards; k++) {
    int x0 = v->card[k].x0, x1 = v->card[k].x1, z = v->card[k].z, h = v->card[k].h;
    // (32: the ground its tileset names is under every one of them, flat: beyond the other mountains the
    // side was the town's wall, its stones and its height; round 20)
    int nx = !room_tileset() && card_ground_label(v, 0) ? CARD_OWN : card_side(v, k);
    v->card[k].rise = 0, v->card[k].side = (int16_t)nx;
    if (v->hangs && hedge_foot(v, x0 / 8, (z - 1) / 8)) { v->card[k].side = CARD_OWN; continue; }   // (hedge_hang)
    if (nx == -1) continue;
    // (row by row the height beside it, but where that is another card (47's pillar beside a
    // brazier, both still walls here) the height beside its foot: 12-19, the pillar's top stood on
    // a box)
    // (never higher than beside its foot: a wall's foot beside 07's statue stood a floor-coloured
    // box behind it once the cut took its background away, 12-19; a wall behind it as tall as it
    // comes forward below, card_back)
    for (int y = z - h; y < z; y++)
      for (int x = x0; x < x1; x++) {
        int sx = nx == CARD_OWN ? x : nx + (x - x0) % 8;
        int16_t hy = v->height[(tile_mat(sx / 8, y / 8) == DIORAMA_TM_CARD ? z - 1 : y) * W + sx], hf = v->height[(z - 1) * W + sx];
        v->height[y * W + x] = nx == CARD_OWN ? 0 : nx == CARD_FRONT ? v->height[(z + (y - (z - h)) % 8) * W + x]
                             : hy != DIORAMA_VOID && hf != DIORAMA_VOID && hy > hf ? hf : hy;
      }
    int rise = v->height[(z - 1) * W + x0];
    v->card[k].rise = (int16_t)(rise > 0 && rise != DIORAMA_VOID && !card_over_wall(v, k) ? rise : 0);
    // against a wall as tall as it (10's flower tubs along the back wall): the wall comes forward to
    // the card's foot row, the floor behind the thing showed over it as a strip of light squares
    for (int x = x0; x < x1; x++)
      if (card_back(v, k, x))
        for (int y = z - h; y < z - 1; y++) v->height[y * W + x] = v->height[(z - h - 1) * W + x];
  }
  // a column of inset tiles (a window, a door) at a wall's front: the picture goes on the front
  // the right way up (the wall's own front shows the rows above its edge upside down, which suits
  // bricks, not pictures); the wall keeps its shape
  for (int tx = 0; cache.table && tx < TWm; tx++)
    for (int t0 = 0; t0 < THm;) {
      if (tile_mat(tx, t0) != DIORAMA_TM_INSET) { t0++; continue; }
      int t1 = t0;
      while (t1 + 1 < THm && tile_mat(tx, t1 + 1) == DIORAMA_TM_INSET) t1++;
      int z = (t1 + 1) * 8, ph = (t1 - t0 + 1) * 8, h = v->height[(z - 1) * W + tx * 8];
      t0 = t1 + 1;
      // only where a wall's front is (taller than what is in front of it), with its row above or,
      // in the map's top rows (a sign over the casino's back wall: 12-18 its picture lay on the
      // top and again upside down on the front), the wall beside it
      int lid = inset_lid(tx, z, ph);
      if (h <= 0 || ph > 32 || lid < 0 || (z < v->h && v->height[z * W + tx * 8] >= h)) continue;
      // the wall's top there is the row above the picture (build_colours), its relief too
      for (int y = z - ph; y < z; y++)
        memcpy(&v->height[y * W + tx * 8], lid == tx ? &v->height[(z - ph - 8 + (y - (z - ph)) % 8) * W + tx * 8] : &v->height[y * W + lid * 8],
               8 * sizeof v->height[0]);
      int n = v->stands, k = 0;
      while (k < n && !(v->stand[k].x1 == tx * 8 && v->stand[k].z == z && v->stand[k].h == h && v->stand[k].inset == ph)) k++;
      if (k < n) v->stand[k].x1 = (int16_t)(tx * 8 + 8);
      else if (n < (int)(sizeof v->stand / sizeof v->stand[0])) {
        v->stand[n].x0 = (int16_t)(tx * 8), v->stand[n].x1 = (int16_t)(tx * 8 + 8);
        v->stand[n].z = (int16_t)z, v->stand[n].h = (int16_t)h, v->stand[n].inset = (int16_t)ph, v->stand[n].top = 2;
        v->stands++;
      }
    }
  shape_models(v, gb, lcdc);
  shape_props(v, gb, lcdc);
  // a wall's outer faces over the open sky (sky.face), each run of columns from its top edge down: 47's
  // windowed corners lay far below, flat, apart from the walls they are the faces of (12-23, round 23)
  for (int ty = 1; ty < THm; ty++)
    for (int tx = 0; tx < TWm; tx++) {
      if (!outer_face(tx, ty) || outer_face(tx, ty - 1) || kind[(ty - 1) * TWm + tx] == K_SKY || v->fronts >= 16) continue;
      int e = tx;
      while (e < TWm && outer_face(e, ty) && !outer_face(e, ty - 1) && kind[(ty - 1) * TWm + e] != K_SKY) e++;
      v->front[v->fronts].x0 = (int16_t)(tx * 8), v->front[v->fronts].x1 = (int16_t)(e * 8), v->front[v->fronts].z = (int16_t)(ty * 8), v->front[v->fronts++].out = true;
      tx = e;
    }
  // a table's front (build_heights) where furniture now stands or a model is shaped is that
  // furniture's own picture
  for (int f = 0; f < v->fronts;) {
    int fx0 = v->front[f].x0, fx1 = v->front[f].x1, fz0 = v->front[f].z - 16, fz1 = v->front[f].z + 16;
    bool over = false;
    for (int k = 0; k < v->stands && !over; k++)
      over = v->stand[k].x0 < fx1 && fx0 < v->stand[k].x1 && v->stand[k].z - v->stand[k].h < fz1 && fz0 < v->stand[k].z;
    for (int k = 0; k < models && !over; k++)
      over = model_at[k].x0 < fx1 && fx0 < model_at[k].x1 && model_at[k].y0 < fz1 && fz0 < model_at[k].y1;
    for (int k = 0; k < v->props && !over; k++)
      over = v->prop[k].x < fx1 && fx0 < v->prop[k].x + v->prop[k].w && v->prop[k].z < fz1 && fz0 < v->prop[k].z + v->prop[k].h;
    if (over && !v->front[f].out) v->front[f] = v->front[--v->fronts];
    else f++;
  }
}

// A room's walls (materials.txt "room", 12-19): the game draws a wall's front as the bottom rows of
// the wall seen from above, and they stood twice, flat on the box's lid and again upside down on its
// front (a doubled curtain, a cross, a trunk's foot). Read as the picture's projection (a point at
// height y on row z shows row z - y): the front at the wall's foot shows its bottom n rows the right
// way up (n the wall's height), the lid the rows above them n rows back, its first n rows the wall's
// top tile row over and over (a black top row alone filled 23's middle wall; stretched, 49's bricks
// streaked; all of it over and over, 47's cross stood three times, round 6). Plain wall
// tiles only (no material); the ground at its foot is floor. Each run: its column, top row, foot row and n.
typedef struct { int16_t x, a, a0, b, b0, donor, twin; uint8_t n, fwd, slab, bare, hid, rock, low, edge; int8_t side; } UprightRun;   // (a0: the top of the walls it was cut from; twin: the row its top row comes again, 0 not;
// hid: its rows from b0 on are under a card (wall_under), the last tile row over them goes on there;
// bare: a card stands before it, whose picture is where its front's would be; side: the same, and its front's picture is the column's that many pixels away)
static UprightRun upright[DIORAMA_MAX_W * 8];
static int uprights;
// a wall's column cut back at its start: a back wall's own rows behind it and the side walls' beyond it
// (n rows from a; how: 1 the outside's colour, 2 the wall's first tile row moved to where it starts now,
// 3 a wall one tile row deep, its front that row over the bricks in front of it, 4 DIORAMA_MAT_RAMP, 5 DIORAMA_MAT_LEDGE)
typedef struct { int16_t x, a; uint8_t n, how; } WallCut;
static WallCut wall_cut[DIORAMA_MAX_W * 4];
static int wall_cuts;
// a side wall's end raised to a back wall's top (n high, its foot at row z): the picture its front shows
// over the side wall, a side_pat's number, -1 none (its own top drawn down)
typedef struct { int16_t x, z, pat; uint8_t n; } WallCorner;
static WallCorner corner[DIORAMA_MAX_W];
static int corners;
// the upright wall in the column beside u's (d 1 or -1) with the same foot and height, -1 none (they
// are listed by column, each column's from the top down)
static int upright_beside(int u, int d) {
  for (int w = u + d; w >= 0 && w < uprights && (upright[w].x - upright[u].x) * d <= 1; w += d)
    if (upright[w].x == upright[u].x + d && upright[w].b == upright[u].b && upright[w].n == upright[u].n) return w;
  return -1;
}
// how far forward an inner wall n high stands: n rows, or the tileset's own (materials.txt forward=N)
static int wall_forward(int n) {
  for (size_t i = 0; i < sizeof diorama_forward_tilesets / sizeof diorama_forward_tilesets[0]; i++)
    if (diorama_forward_tilesets[i][0] == cache.bank && diorama_forward_tilesets[i][1] == cache.entry && cache.bank) return imin(n, diorama_forward_tilesets[i][2]);
  return n;
}
// a side wall whose corner is a two-tile back wall's (UprightRun.low), which stands 8 rows in front of its top row:
// the corner comes forward with it (09's stood past it as a horn; 12-23, round 23)
static bool low_corner(int u) {
  for (int w = 0; w < uprights; w++)
    if (upright[w].low == 1 && upright[w].a == upright[u].a && abs(upright[w].x - upright[u].x) <= 8) return true;
  return false;
}
static bool glowing_tileset(void) {
  for (size_t i = 0; i < sizeof diorama_glowing_tilesets / sizeof diorama_glowing_tilesets[0]; i++)
    if (diorama_glowing_tilesets[i][0] == cache.bank && diorama_glowing_tilesets[i][1] == cache.entry && cache.bank) return true;
  return false;
}
static bool climb_tileset(void) {
  for (size_t i = 0; i < sizeof diorama_climb_tilesets / sizeof diorama_climb_tilesets[0]; i++)
    if (diorama_climb_tilesets[i][0] == cache.bank && diorama_climb_tilesets[i][1] == cache.entry && cache.bank) return true;
  return false;
}
static bool short_tileset(void) {
  for (size_t i = 0; i < sizeof diorama_short_tilesets / sizeof diorama_short_tilesets[0]; i++)
    if (diorama_short_tilesets[i][0] == cache.bank && diorama_short_tilesets[i][1] == cache.entry && cache.bank) return true;
  return false;
}
// the column 16 px beside x whose tiles are the wall behind a prop hung on it (its "ground": "wall") at row y; x: none there
static int wall_behind(const DioramaScene *v, int x, int y) {
  for (int k = 0; k < v->props; k++) {
    int px = v->prop[k].x, pz = v->prop[k].z;
    if (!diorama_props[v->prop[k].id].wall || x < px || x >= px + v->prop[k].w || y < pz || y >= pz + v->prop[k].h || !prop_owns(&diorama_props[v->prop[k].id], (x - px) / 8, (y - pz) / 8)) continue;
    for (int s = x - 16; s >= 0; s -= 16)
      if ((s < px || !prop_owns(&diorama_props[v->prop[k].id], (s - px) / 8, (y - pz) / 8)) && tile_mat(s / 8, y / 8) == DIORAMA_TM_NONE) return s;
  }
  return x;
}
static bool room_tileset(void) {
  if (!cache.table) return false;
  for (size_t i = 0; i < sizeof diorama_room_tilesets / sizeof diorama_room_tilesets[0]; i++)
    if (diorama_room_tilesets[i][0] == cache.bank && diorama_room_tilesets[i][1] == cache.entry && cache.bank) return true;
  return false;
}
// is a tile a card's with the wall drawn behind it (materials.txt wall=)
static bool wall_under(int tx, int ty) {
  for (size_t i = 0; cache.bank && i < sizeof diorama_wall_tiles / sizeof diorama_wall_tiles[0]; i++)
    if (diorama_wall_tiles[i].bank == cache.bank && diorama_wall_tiles[i].entry == cache.entry && diorama_wall_tiles[i].tile == tile_key(tx, ty)) return true;
  return false;
}

// a tileset with walls low at the map's front (materials.txt front=N)
static bool low_front(void) {
  for (size_t i = 0; cache.table && cache.bank && i < sizeof diorama_front_tilesets / sizeof diorama_front_tilesets[0]; i++)
    if (diorama_front_tilesets[i][0] == cache.bank && diorama_front_tilesets[i][1] == cache.entry) return true;
  return false;
}
// the row a shaft's wall stands on (materials.txt shaft=N, raise_shaft), 0 none
static int shaft_row(void) {
  for (size_t k = 0; cache.table && cache.bank && k < sizeof diorama_shaft_tilesets / sizeof diorama_shaft_tilesets[0]; k++)
    if (diorama_shaft_tilesets[k][0] == cache.bank && diorama_shaft_tilesets[k][1] == cache.entry) return diorama_shaft_tilesets[k][2] * 8;
  return 0;
}
// An open doorway drawn in a wall (12-23, round 23: 03's with their doors open): the block under the wall's
// column x from row b on is floor the game walks on, half of it or more black, wall on both sides of it down to
// its foot. The wall goes on over it, the whole arch upright on its front: its columns ended over the
// opening, a niche a block deep with one post hidden, and the wall beside it lost its foot (upright_walls).
static bool doorway(GB *gb, uint8_t lcdc, int x, int b, int W, int H) {
  int TWm = W / 8, tx = x / 8, ty = b / 8;
  if (b % 16 || b + 16 >= H || kind[(ty + 2) * TWm + tx] != K_FLOOR) return false;
#define DOOR_TILE(X, Y) (kind[(Y) * TWm + (X)] == K_FLOOR && tile_mat(X, Y) == DIORAMA_TM_NONE)
  int x0 = tx, x1 = tx;
  while (x0 > 0 && DOOR_TILE(x0 - 1, ty) && DOOR_TILE(x0 - 1, ty + 1)) x0--;
  while (x1 + 1 < TWm && DOOR_TILE(x1 + 1, ty) && DOOR_TILE(x1 + 1, ty + 1)) x1++;
  if (!DOOR_TILE(tx, ty) || !DOOR_TILE(tx, ty + 1) || x1 - x0 + 1 > 4 || x0 == 0 || x1 + 1 >= TWm || kind[(ty + 1) * TWm + x0 - 1] != K_WALL || kind[(ty + 1) * TWm + x1 + 1] != K_WALL) return false;
#undef DOOR_TILE
  int black = 0;
  for (int c = x0; c <= x1; c++)
    for (int j = 0; j < 2; j++) {
      const Screen *s = &cache.s[((ty + j) / TH) * 4 + c / TW];
      if (!s->ok) return false;
      uint8_t px[64], at = s->attr[(ty + j) % TH][c % TW];
      tile_pixels(gb, lcdc, s->tile[(ty + j) % TH][c % TW], (at >> 3) & 1, px);
      for (int p = 0; p < 64; p++) black += lum5(s->pal[(at & 7) * 4 + px[p]]) < 30;
    }
  return black * 2 >= (x1 - x0 + 1) * 128;
}
// The open air between columns (materials.txt air=, 45's palace in the sky; 12-23, round 23): 1 where picture pixel
// (x, y) is sky or cloud, past the edges of the shaft drawn over it. The bare shaft's two halves say where those are:
// the pixels alike from the pair of tiles' outer edge in. px: the tiles' pixels by video memory bank.
static bool airy_room(void) {
  for (size_t k = 0; cache.table && cache.bank && k < sizeof diorama_air_tiles / sizeof diorama_air_tiles[0]; k++)
    if (diorama_air_tiles[k].bank == cache.bank && diorama_air_tiles[k].entry == cache.entry) return true;
  return false;
}
static bool air_at(int x, int y, uint8_t px[2][256][64]) {
  const size_t n = sizeof diorama_air_tiles / sizeof diorama_air_tiles[0];
  int key = tile_key(x / 8, y / 8);
  size_t a = 0, k;
  while (a < n && (diorama_air_tiles[a].bank != cache.bank || diorama_air_tiles[a].entry != cache.entry)) a++;
  for (k = a; k < n && (diorama_air_tiles[k].bank != cache.bank || diorama_air_tiles[k].entry != cache.entry || diorama_air_tiles[k].tile != key); k++) {}
  if (k >= n || key < 0) return false;
  int right = x / 8 % 2, bare = diorama_air_tiles[a + (size_t)right].tile, c = x % 8, d = right ? 1 : -1;
  const uint8_t *row = px[bare >> 8][bare & 255] + y % 8 * 8;
  for (int q = c; q >= 0 && q < 8; q += d)
    if (row[q] != row[right ? 7 : 0]) return false;
  return true;
}
// whether the wall over this column stands further back over the room's own floor, two blocks wide or more (the
// rows down to its neighbours' foot are floor tiles the room goes on with in front of it): an alcove, not a
// doorway painted in the wall. 06's had its floor standing upright as a cream panel (12-23, round 23)
static bool floor_alcove(const DioramaScene *v, int u, int foot) {
  int TWm = v->w / 8, n = 1, b = upright[u].b0;
  for (int d = -1; d <= 1; d += 2)
    for (int w = u + d, x = upright[u].x + d; w >= 0 && w < uprights && abs(upright[w].x - x) <= 1; w += d)
      if (upright[w].x == x && upright[w].b0 == b) n++, x += d;   // (a column has a run for each of its walls)
  for (int ty = b / 8; ty < foot / 8 && n >= 32; ty++) {
    int tx = upright[u].x / 8, key = tile_key(tx, ty);
    bool same = false;
    for (int y = foot / 8; y < foot / 8 + 4 && y < v->h / 8 && !same; y++)
      for (int x = tx - 4; x <= tx + 4 && !same; x++) same = x >= 0 && x < TWm && kind[y * TWm + x] == K_FLOOR && tile_key(x, y) == key;
    if (!same || kind[ty * TWm + tx] != K_FLOOR || tile_mat(tx, ty) != DIORAMA_TM_NONE) n = 0;
  }
  return n >= 32;
}

static void upright_walls(DioramaScene *v, GB *gb, uint8_t lcdc) {
  int W = v->w, H = v->h, TWm = W / 8;
  static uint8_t back_of[DIORAMA_MAX_W * 8];
  uprights = wall_cuts = corners = 0;
  if (v->oblique || !room_tileset()) return;
  // (leaves on a wall's tile too: 30's cave wall, moss on every other tile of its top row, stood in
  // spires, round 10)
#define PLAIN_WALL(x, y) (kind[((y) / 8) * TWm + (x) / 8] == K_WALL && (tile_mat((x) / 8, (y) / 8) == DIORAMA_TM_NONE || tile_mat((x) / 8, (y) / 8) == DIORAMA_TM_INSET || \
                          tile_mat((x) / 8, (y) / 8) == DIORAMA_TM_LEAVES) && \
                          v->height[(y) * W + (x)] > 0 && v->height[(y) * W + (x)] != DIORAMA_VOID)
  // The room's outside: the tile in the map's corner (2d's black); it counts as nothing in front of a wall
  // (only a tile of one colour: in most rooms the corner is wall, and 00's and 18's walls broke)
  // (by the tile's own picture and palette: v->rgba is built after the heights, so on entering a map
  // it held nothing yet or the last map's picture, and a brick in the corner counted as the outside:
  // 00's carved front wall and 07's row of stumps kept that tile's columns at full height, rounds
  // 17-18; found 12-22, round 19)
  int outside = tile_key(0, 0);
  if (outside >= 0) {
    uint8_t px[64], at = cache.s[0].attr[0][0];
    const uint16_t *pal = &cache.s[0].pal[(at & 7) * 4];
    tile_pixels(gb, lcdc, cache.s[0].tile[0][0], (at >> 3) & 1, px);
    for (int p = 1; p < 64 && outside >= 0; p++)
      if (pal[px[p]] != pal[px[0]]) outside = -1;
  }
#define OUTSIDE(y) (tile_key(x / 8, (y) / 8) == outside)
  static int16_t outside_top[DIORAMA_MAX_W];   // how far down the outside goes from the map's top in this column
  memset(outside_top, 0, sizeof outside_top);
  for (int x = 0; x < W; x++)
    for (int y = 0, a0 = 0; y < H;) {
      // (the open dark round a shaft is the outside too: 18's back wall; round 21)
      if (shaft_row() && outside_top[x] == y && kind[y / 8 * TWm + x / 8] == K_SKY) { outside_top[x] = (int16_t)(++y); continue; }
      if (!PLAIN_WALL(x, y)) { y++; continue; }
      // (a back wall starts under the outside: with the black over it 25's, 1f's, 2a's, 26's and 39's stood
      // as solid black blocks, twice as tall as the walls beside them; 12-22, round 20)
      if (OUTSIDE(y) && (y == 0 || v->height[(y - 1) * W + x] == DIORAMA_VOID || (outside_top[x] == y))) { outside_top[x] = (int16_t)(++y); continue; }
      int a = y;
      if (a == 0 || a == outside_top[x] || !PLAIN_WALL(x, a - 1)) a0 = a;
      // (a wall, the outside, a wall: two walls. 03's rim ran on through the black into the gate of the
      // room below and stood forward with it, out of line with the rim beside it, 12-22, round 19)
      while (y < H && PLAIN_WALL(x, y) && !(y > a && OUTSIDE(y) && !OUTSIDE(y - 1))) y++;
      int b = y, seen = y;
      // (a card drawn over its last rows: it goes on down to where it is no longer drawn behind the card.
      // 26's corner walls stood a block back behind their columns, 12-22, round 20)
      while (b > a && b < H && b - seen < 16 && wall_under(x / 8, b / 8)) b++;
      if (b > a && b == seen && b < H && doorway(gb, lcdc, x, b, W, H)) {
        for (int r = b; r < b + 16; r++) v->height[r * W + x] = 16;
        y = b = seen = b + 16;
      }
      // (its foot: floor, or a low piece of furniture standing on the floor at it: 06's gate had a
      // bench at one column's foot and that column stayed an old wall between new ones, round 8)
      int fm = b < H ? tile_mat(x / 8, b / 8) : DIORAMA_TM_NONE, fh = b < H ? v->height[b * W + x] : DIORAMA_VOID;
      // (or water: 2d's back wall stood upright over its warp and old beside it over the pool, round 9)
      bool foot = b < H && ((fh == 0 && kind[(b / 8) * TWm + x / 8] == K_FLOOR) || (fh <= 0 && fh != DIORAMA_VOID && (kind[(b / 8) * TWm + x / 8] == K_WATER || kind[(b / 8) * TWm + x / 8] == K_BANK)) ||
                            (fm != DIORAMA_TM_NONE && fm != DIORAMA_TM_INSET && fh > -16 && fh < 16 && fh != DIORAMA_VOID));
      // (or a modelled prop, its ground level: 00's curtains behind the throne stayed an old wall between
      // the new ones to its sides, a step in the back wall, 12-22, round 19)
      for (int k = 0; k < v->props && !foot && b < H && fh == 0; k++)
        foot = x >= v->prop[k].x && x < v->prop[k].x + v->prop[k].w && b >= v->prop[k].z && b < v->prop[k].z + v->prop[k].h;
      bool rock = foot && b - a == 16 && a >= 16 && a % 16 == 0 && kind[(a / 8 - 1) * TWm + x / 8] == K_LEAVES && tile_mat(x / 8, a / 8 - 1) == DIORAMA_TM_NONE &&
                  tile_mat(x / 8, a / 8 - 2) == DIORAMA_TM_LEAVES;
      // (and only a block on its own: 3c's goes on to the right with its face, half of it got the top's rows as stripes)
      for (int tx = x / 16 * 2 - 1; tx <= x / 16 * 2 + 2 && rock; tx += 3)
        if (tx >= 0 && tx < W / 8 && kind[(b / 8 - 1) * TWm + tx] != K_FLOOR && tile_mat(tx, b / 8 - 1) == DIORAMA_TM_NONE) rock = false;
      if (rock) a -= 16, a0 = a;
      if (!foot || b - a < 4 || uprights >= (int)(sizeof upright / sizeof upright[0])) continue;
      // (a back wall (from the map's top or the void): its front 16 to 32 rows; others 16: a dais's
      // frame or a counter grew into tall slabs and fins, round 6)
      // (or under the light top of the same rock: its face's first tile row is in the block of that top. 30's
      // piece at the right had its hatched face on its top too, 12-22, round 20)
      bool back = rock || a == 0 || a == outside_top[x] || v->height[(a - 1) * W + x] == DIORAMA_VOID;
      back_of[uprights] = back, upright[uprights].rock = rock;
      upright[uprights].x = (int16_t)x, upright[uprights].a = (int16_t)a, upright[uprights].a0 = (int16_t)a0, upright[uprights].b = (int16_t)b, upright[uprights].b0 = (int16_t)seen, upright[uprights].hid = b > seen;
      for (int r = seen; r < b; r++) v->height[r * W + x] = 16;
      upright[uprights].donor = -1, upright[uprights].n = 16, upright[uprights].fwd = 0, upright[uprights].slab = 0, upright[uprights].side = 0;
      uprights++;
    }
  // (a wall's foot one row along its length: a column whose wall ends higher, on floor (a doorway
  // painted in the wall) or behind a card (a pillar standing in front of it), comes down to its
  // neighbours' foot, the most common within 48 px; 06's gate stood its doorway's columns 16 rows
  // behind the rest, 23's wall a block further back behind each pillar, round 8. Rows that were a
  // card's take the wall's pixels from a column of the same stretch a whole number of tiles away)
  // (a throne's seat, inset.seat, has no say: 47's drew the wall beside it forward, red panels behind the
  // braziers; 12-22, round 21)
#define SEAT(w) (tile_mat(upright[w].x / 8, (upright[w].b0 - 1) / 8) == DIORAMA_TM_INSET && cache.cut[tile_key(upright[w].x / 8, (upright[w].b0 - 1) / 8)] == 2)
  static int16_t b_of[DIORAMA_MAX_W * 8];
  // (twice: furniture wider than the wall beside it made its foot the most common, and the drawers
  // beside 10's bookcases waited for theirs, round 11; four times: 2f has two bookcases and a hearth in a
  // row, and the wall stopped over the first; 12-23, round 23)
  for (int pass = 0; pass < 4; pass++) {
    for (int u = 0; u < uprights; u++) {
      b_of[u] = upright[u].b;
      int best = upright[u].b, bc = 0;
      // (the columns go by x: only those near, and each foot counted once; every column against every pair of them
      // took 800 ms on entering 57's maze; 12-23, round 23)
      int w0 = u, w1 = u;
      while (w0 > 0 && upright[w0 - 1].x >= upright[u].x - 48) w0--;
      while (w1 < uprights && upright[w1].x <= upright[u].x + 48) w1++;
      static uint16_t feet[DIORAMA_MAX_H + 1];
#define FEET(w2) (back_of[w2] == back_of[u] && upright[w2].a0 == upright[u].a0 && !SEAT(w2))
      for (int w2 = w0; w2 < w1; w2++) feet[upright[w2].b] = 0;
      for (int w2 = w0; w2 < w1; w2++) if (FEET(w2)) feet[upright[w2].b]++;
#undef FEET
      for (int w = w0; w < w1; w++) {
        if (back_of[w] != back_of[u] || abs(upright[w].x - upright[u].x) > 48 || upright[w].a0 != upright[u].a0) continue;
        int c = feet[upright[w].b];

        // (a tie keeps its own: at the edge of 48 px 03's wall had single columns standing forward)
        if (c > bc || (c == bc && upright[w].b == upright[u].b)) bc = c, best = upright[w].b;
      }
      int x = upright[u].x, b = upright[u].b;
      // (cards at the wall's foot hide it: with one block of wall between two of them, 2c's braziers and 2d's
      // pillars, their short foot was the most common and the floor ran up behind them. The block beside such
      // a column gives the foot, unless some bare wall near it ends as high as this one does: 2a's step in the
      // wall is real; and only with the card standing a block in front of it: 1c's crosses and 1e's barrels stand
      // level with that foot and the wall came down over them, 12-22, round 20)
      if (best <= b && back_of[u] && b < H && tile_mat(x / 8, b / 8) == DIORAMA_TM_CARD) {
        int foot = 0;
        for (int w = 0; w < uprights; w++) {
          if (!back_of[w] || abs(upright[w].x - x) > 48 || upright[w].a0 != upright[u].a0) continue;
          int wb = upright[w].b0;
          if (wb == b && tile_mat(upright[w].x / 8, wb / 8) != DIORAMA_TM_CARD) { foot = 0; break; }
          if (abs(upright[w].x - x) == 16 && wb > b && wb <= b + 16) foot = wb;
        }
        bool room = false;
        for (int k = 0; k < v->cards && foot; k++)
          room |= x >= v->card[k].x0 && x < v->card[k].x1 && v->card[k].z - v->card[k].h <= b && v->card[k].z > foot + 8;
        if (room) best = foot;
      }
      // (a prop at its foot likewise, the wall going on right beside it: over 1f's bed the wall was a slab 16 rows
      // further back than the curtains next to it, a lone pillar of bricks at its other end; 12-22, round 20)
      bool by_prop = false;
      for (int k = 0; k < v->props && best <= b && back_of[u] && b < H && !by_prop; k++) {
        if (x < v->prop[k].x || x >= v->prop[k].x + v->prop[k].w || b != v->prop[k].z) continue;
        for (int w = 0; w < uprights && !by_prop; w++)
          if (back_of[w] && upright[w].a0 == upright[u].a0 && (upright[w].x == v->prop[k].x - 1 || upright[w].x == v->prop[k].x + v->prop[k].w) &&
              upright[w].b0 > b && upright[w].b0 <= b + 24) best = upright[w].b0, by_prop = true;   // (24: 2f's hearth; round 23)
      }
      // (nor only by how wide each is: where the bare wall right beside the furniture goes on to its foot, it does behind
      // it too; 2f's drawers between a hearth and a passage had it a block further back, a slit beside it. A lone tile row over
      // them is a beam, below; 12-23, round 23)
      if (pass > 1 && best <= b && b - upright[u].a >= 16 && back_of[u] && b < H && tile_mat(x / 8, b / 8) == DIORAMA_TM_STAND)
        for (int d = -1; d <= 1 && best <= b; d += 2) {
          int e = x;
          while (e >= 0 && e < W && abs(e - x) <= 32 && tile_mat(e / 8, b / 8) == DIORAMA_TM_STAND) e += d;
          for (int w = 0; w < uprights; w++)
            if (upright[w].x == e && back_of[w] && upright[w].a0 == upright[u].a0 && upright[w].b0 > b && upright[w].b0 <= b + 24 && upright[w].donor < 0) best = upright[w].b0;
        }
      // (or through furniture standing against it, up to 24 rows: 0d's wall stopped over the drawers
      // and the bookcase, a loose piece and a hole where it went on behind them, round 11)
      bool by_stand = false;
      for (int r = b; r <= best && r < H && !by_stand; r++) by_stand = tile_mat(x / 8, r / 8) == DIORAMA_TM_STAND;
      // (the second pass only behind furniture: on its own it spread 03's foot along the wall, a
      // few columns standing out of the floor beside a window, round 12)
      if (best <= b || best - b > (by_stand || by_prop ? 24 : 16) || best >= H || (pass && !by_stand)) continue;
      if (floor_alcove(v, u, best)) continue;
#define OPEN_ROW(r) ((v->height[(r) * W + x] == 0 && kind[((r) / 8) * TWm + x / 8] == K_FLOOR) || tile_mat(x / 8, (r) / 8) == DIORAMA_TM_CARD || \
                       tile_mat(x / 8, (r) / 8) == DIORAMA_TM_STAND || tile_mat(x / 8, (r) / 8) == DIORAMA_TM_LOW)
      // (and a low counter's arm that meets it: 50's and 12's walls ended over theirs, 8 rows behind the
      // rest and lower, 12-22, round 20)
      // (a card in those rows must stand at a back wall's foot: 2e's alcove brazier stands 16 rows in
      // front of the wall beside it, and its flame showed again on the alcove's back wall, round 15;
      // 23's pillars before its inner wall are further out and need the wall behind them)
      // (up to 16 rows in front where the wall 16 columns beside it has a front to give, the bricks'
      // period: 24's pillar and the braziers of 26, 29, 2a and 2c stood before a gap in the wall, floor
      // running up behind the flame. The front shows that column's rows, its own are the card's picture:
      // 2e's flame was there twice, round 15; 12-22 round 20)
      int side = 0;
      for (int w = 0; w < uprights && back_of[u]; w++)
        if (upright[w].b0 == best && upright[w].a0 == upright[u].a0 && back_of[w] && (upright[w].x == x - 16 || (upright[w].x == x + 16 && !side))) side = upright[w].x - x;
      int donor = -1;
      for (int w = 0; w < uprights; w++)
        if (upright[w].b0 == best && upright[w].a0 == upright[u].a0 && back_of[w] == back_of[u] && (upright[w].x - x) % 8 == 0 &&
            (donor < 0 || abs(upright[w].x - x) < abs(donor - x)))
          donor = upright[w].x;
      bool flush = true;
      for (int k = 0; k < v->cards && flush && back_of[u]; k++)
        if (x >= v->card[k].x0 && x < v->card[k].x1 && v->card[k].z - v->card[k].h < best && v->card[k].z > b && v->card[k].z > best + 8) {
          if (side && v->card[k].z <= best + 16) upright[u].side = (int8_t)side;
          else flush = false;
        }
      for (int w = 0; w < uprights && by_prop; w++)   // (its own tile of a block-wide picture)
        if (upright[w].b0 == best && upright[w].a0 == upright[u].a0 && back_of[w] && (upright[w].x - x) % 16 == 0 && ((donor - x) % 16 || abs(upright[w].x - x) < abs(donor - x))) donor = upright[w].x;
      bool open = by_prop || (flush && OPEN_ROW(best));
      for (int r = b; r < best && open && !by_prop; r++) open = OPEN_ROW(r);
#undef OPEN_ROW
      if (!open) { upright[u].side = 0; continue; }
      b_of[u] = (int16_t)best, upright[u].donor = (int16_t)donor;
    }
    for (int u = 0; u < uprights; u++)
      if (b_of[u] != upright[u].b) {
        int x = upright[u].x;
        for (int r = upright[u].b; r < b_of[u]; r++) v->height[r * W + x] = 16;
        upright[u].b = b_of[u];
      }
  }
  // (a wall too thin for a lid stays as it was: 48's dais showed black squares, its top row stretched)
  // A short piece of a back wall beside taller ones (1b's throne crest over the seat between the
  // posts) stands as a slab of its own rows at its foot, nothing behind: as a 16-deep box it stood
  // apart from the posts beside it, round 9
  // (and all along such a piece: 25's and 2b's wall behind the dais was a slab for its first 40
  // columns, then nothing or an old box, 12-22, round 19)
  static uint8_t slab_of[DIORAMA_MAX_W * 8];
  for (int u = 0; u < uprights; u++) {
    int a = upright[u].a, b = upright[u].b;
    slab_of[u] = 0;
    if (back_of[u] && b - a >= 12 && b - a < 20)
      for (int w = 0; w < uprights && !slab_of[u]; w++)
        slab_of[u] = back_of[w] && upright[w].b - upright[w].a >= 20 && upright[w].b > b && abs(upright[w].x - upright[u].x) <= 32;
  }
  for (int k = 0; k < uprights * 2; k++) {   // to the right, then to the left
    int u = k < uprights ? k : uprights * 2 - 1 - k, d = k < uprights ? -1 : 1;
    if (slab_of[u] || !back_of[u]) continue;
    for (int w = u + d; w >= 0 && w < uprights && abs(upright[w].x - upright[u].x) <= 1 && !slab_of[u]; w += d)
      slab_of[u] = slab_of[w] && back_of[w] && upright[w].x == upright[u].x + d && upright[w].a == upright[u].a && upright[w].b == upright[u].b;
  }
  int kept = 0;
  for (int u = 0; u < uprights; u++) {
    int a = upright[u].a, b = upright[u].b;
    bool slab = slab_of[u];
    // (two tiles tall and that is all of it, 09's (short): both on its front, its top edge's row the lid, 8 deep;
    // it lay on the lid of a block and again down its front; 12-23, round 23)
    int x = upright[u].x, a1 = a;
    for (int r = a; r < b && short_tileset(); r++)
      if (OUTSIDE(r)) a1 = r + 1;   // (from under the black between it and the room above)
    int by = wall_behind(v, x, b - 8);   // (09's vine: a prop from over the wall down to its foot)
    if (by != x && b - a1 > 16)
      for (int r = a1; r < b - 16; r++) v->height[r * W + x] = v->height[r * W + by], a1 = r + 1;
    upright[u].low = !slab && b - a1 == 16 && a1 % 8 == 0 && short_tileset() && !(b < H && OUTSIDE(b)) && (a1 == 0 || a1 == outside_top[x] || OUTSIDE(a1 - 1) || by != x);
    // (a side wall too starts under that black, not in it: 09's corner was open, its top black for two tiles; round 23)
    if (upright[u].low || (!back_of[u] && !slab && a1 < b)) a = a1, upright[u].a = (int16_t)a1;
    if (upright[u].low) {
      upright[u].n = 16, upright[u].slab = 0, upright[u].twin = 0;
      back_of[kept] = back_of[u], upright[kept++] = upright[u];
    } else if (b - a >= 20 || slab) {
      // (the mazes 54-59, bank 37: every wall as high as its drawn face, 16. The walls that leave the back wall
      // stood 8 over the walls they meet, a step in the bricks at each such corner; 12-23, round 23)
      upright[u].n = (uint8_t)(slab ? b - a : !back_of[u] || cache.bank == 0x37 || b - a - 8 < 16 ? 16 : b - a - 8 > 40 ? 40 : b - a - 8);
      upright[u].slab = slab;
      // (a wall between two rooms drawn twice, the upper room's front and under it the lower room's back,
      // the same beam over each: one wall, the lower one, as tall as it is drawn, its beam the lid and the
      // upper room's floor up to it, a storey higher: raise_upper. 12's log wall lay in terraces, a beam on each, 12-22, round 20)
      upright[u].twin = 0;
      int tx = upright[u].x / 8, ta = a / 8, t = ta + 2;
      while (!back_of[u] && a % 8 == 0 && t * 8 + 24 <= b && tile_key(tx, t) != tile_key(tx, ta)) t++;
      if (!back_of[u] && a % 8 == 0 && t * 8 + 24 <= b && tile_key(tx, ta + 1) != tile_key(tx, ta) && tile_key(tx, t + 1) == tile_key(tx, ta + 1))
        upright[u].twin = (int16_t)(t * 8);
      back_of[kept] = back_of[u], upright[kept++] = upright[u];
    } else
      for (int r = upright[u].b0; r < upright[u].b; r++) v->height[r * W + upright[u].x] = 0;
  }
  uprights = kept;
  // (all along that wall: its logs' tiles vary, and some columns don't come again)
  for (int k = 0; k < uprights * 2; k++) {   // to the right, then to the left
    int u = k < uprights ? k : uprights * 2 - 1 - k, d = k < uprights ? -1 : 1;
    for (int w = u + d; w >= 0 && w < uprights && abs(upright[w].x - upright[u].x) <= 1 && !upright[u].twin && !back_of[u]; w += d)
      if (!back_of[w] && upright[w].x != upright[u].x && upright[w].a == upright[u].a && upright[w].b == upright[u].b) upright[u].twin = upright[w].twin;
    if (upright[u].twin) upright[u].n = (uint8_t)(upright[u].b - upright[u].twin - 8 > 40 ? 40 : upright[u].b - upright[u].twin - 8);
  }
  // DWM_UPRIGHT_TRACE=1: each upright wall's column, top, first foot, foot, height, back, slab, donor
  if (getenv("DWM_UPRIGHT_TRACE"))
    for (int u = 0; u < uprights; u++)
      fprintf(stderr, "upright x %d a %d b0 %d b %d n %d back %d slab %d donor %d\n", upright[u].x, upright[u].a, upright[u].b0, upright[u].b,
              upright[u].n, back_of[u], upright[u].slab, upright[u].donor);
  static int16_t beam_z[DIORAMA_MAX_W], beam_a[DIORAMA_MAX_W];   // where a back wall's top row goes over furniture (0: nowhere), and from where
  memset(beam_z, 0, sizeof beam_z);
  // (a stub of back wall, under 20 rows (31's over the fossil), over something standing at its foot (0d's bookcase) beside
  // back walls stood up: nothing there; it stood as a loose block over the wall's top, round 10)
  {
    static uint8_t upb[DIORAMA_MAX_W];
    memset(upb, 0, (size_t)W);
    for (int u = 0; u < uprights; u++)
      if (back_of[u]) upb[upright[u].x] = 1;
    for (int x = 0; x < W; x++) {
      if (upb[x]) continue;
      int a = outside_top[x];   // (under the dark over the room: 2f's stubs over its bookcases; round 23)
      while (a < H && (v->height[a * W + x] == DIORAMA_VOID || (shaft_row() && kind[a / 8 * TWm + x / 8] == K_SKY))) a++;
      int b = a;
      while (b < H && PLAIN_WALL(x, b)) b++;
      if (b == a || b - a >= 20 || b >= H || tile_mat(x / 8, b / 8) == DIORAMA_TM_NONE) continue;
      bool near = tile_mat(x / 8, b / 8) == DIORAMA_TM_STAND;
      for (int d = -32; d <= 32 && !near; d++) near = x + d >= 0 && x + d < W && upb[x + d];
      if (!near) continue;
      for (int r = a; r < b; r++) v->height[r * W + x] = DIORAMA_VOID;
      // (over a bookcase its top tile row is the wall's top all the same: right behind the furniture's lid,
      // as high; 0c's, 12's and 13's beam stopped where the bookcases began, 12-22, round 20)
      if (b - a >= 8 && a % 8 == 0)
        for (int f = 0; f < v->stands; f++) {
          if (v->stand[f].inset || x < v->stand[f].x0 || x >= v->stand[f].x1 || v->stand[f].z - v->stand[f].h != b || v->stand[f].h < 24) continue;
          beam_z[x] = (int16_t)(v->stand[f].z - 16), beam_a[x] = (int16_t)a;
        }
      // (and the floor behind furniture against it, under its lid: 12's bookcases stood apart from
      // the wall with a strip of floor behind them)
      for (int r = b; r < H && tile_mat(x / 8, r / 8) == DIORAMA_TM_STAND && v->height[r * W + x] == 0; r++) v->height[r * W + x] = DIORAMA_VOID;
      for (int r = beam_z[x]; beam_z[x] && r < beam_z[x] + 8; r++) v->height[r * W + x] = v->height[(beam_z[x] + 8) * W + x];
    }
  }
  // (a back wall one height along its length: the most common of its columns' within 24 px; 06's
  // rock-face gate, its foot uneven, stood in slabs of three heights, round 7)
  static uint8_t n_of[DIORAMA_MAX_W * 8];
  for (int u = 0; u < uprights; u++) {
    n_of[u] = upright[u].n;
    if (!back_of[u] || upright[u].slab) continue;
    int count[41] = {0}, best = upright[u].n;
    for (int w = 0; w < uprights; w++)
      if (back_of[w] && !upright[w].slab && abs(upright[w].x - upright[u].x) <= 24 && upright[w].a < upright[u].b && upright[u].a < upright[w].b) count[upright[w].n]++;
    for (int k = 16; k <= 40; k++)
      if (count[k] > count[best] || (count[k] == count[best] && k < best)) best = k;
    // (never more than its own: 1e's post beside the bar, 24 rows, stood 40 high, round 9)
    n_of[u] = (uint8_t)(best < upright[u].n ? best : upright[u].n);
  }
  // (one foot along a block or more: one height too, the taller. 1d's trunk by the right wall was half as
  // high as the back wall and half as its own length, a dark notch in its top; round 21)
  for (int u0 = 0; u0 < uprights; u0++) {
    if (!back_of[u0] || upright[u0].slab || upright_beside(u0, -1) >= 0) continue;
    int len = 0, most = 0;
    for (int u = u0; u >= 0; u = upright_beside(u, 1), len++) most = n_of[u] > most ? n_of[u] : most;
    for (int u = u0; u >= 0 && len >= 16; u = upright_beside(u, 1)) n_of[u] = (uint8_t)most;
  }
  // whether the picture of a wall's top runs on down its front (a tile of its top is in some wall's
  // front too), by most of the columns of a stretch
  static uint8_t in_front[512], through[DIORAMA_MAX_W * 8];
  memset(in_front, 0, sizeof in_front);
  for (int u = 0; u < uprights; u++) {
    upright[u].n = n_of[u];
    for (int r = upright[u].b - n_of[u]; r < upright[u].b; r++) {
      int key = r >= upright[u].a ? tile_key(upright[u].x / 8, r / 8) : -1;
      if (key >= 0) in_front[key] = 1;
    }
  }
  for (int u0 = 0; u0 < uprights; u0++) {
    if (upright_beside(u0, -1) >= 0) continue;   // (each stretch from its left end)
    int n = 0, all = 0;
    for (int u = u0; u >= 0; u = upright_beside(u, 1), all++) {
      int r = upright[u].b - n_of[u] - 1, key = r >= upright[u].a ? tile_key(upright[u].x / 8, r / 8) : -1;
      n += key >= 0 && in_front[key];
    }
    for (int u = u0; u >= 0; u = upright_beside(u, 1)) through[u] = n * 2 > all;
  }
  for (int u = 0; u < uprights; u++) {
    int x = upright[u].x, a = upright[u].a, b = upright[u].b, n = upright[u].n;
    bool back = back_of[u];
    if (upright[u].low) {
      int g = a == 0 ? DIORAMA_VOID : v->height[(a - 1) * W + x];
      for (int r = a; r < b; r++) v->height[r * W + x] = r < b - 8 ? (int16_t)(g > 0 ? 0 : g) : 16;
      upright[u].fwd = 0, v->step[(b - 1) * W + x] = 3;
      for (int f = 0; f < v->stands;)
        if (v->stand[f].inset && x >= v->stand[f].x0 && x < v->stand[f].x1 && v->stand[f].z > a && v->stand[f].z <= b) v->stand[f] = v->stand[--v->stands];
        else f++;
      continue;
    }
    // (the grooves of its top (16 + relief) go back n rows with its picture: left where they were they
    // lay across it as grey squiggles; none where the same picture runs on down the front, which has
    // none: 07's bark had a crease along its edge, 12-22, round 20)
    int16_t rel[DIORAMA_MAX_H];
    int cap = b - n - a < 8 ? b - n - a : 8;
    for (int r = a; r < b; r++) rel[r] = (int16_t)(v->height[r * W + x] - 16);
    for (int r = a; r < b; r++) v->height[r * W + x] = (int16_t)(n + (through[u] || upright[u].rock ? 0 : rel[r - n >= a ? r - n : cap > 0 ? a + (r - a) % cap : a]));
    // (its grooves go as far forward as its picture does: a dark line lay across 09's door posts; 12-23, round 23)
    for (int r = a + wall_forward(n), f = wall_forward(n); f < n && r < a + n + 8 && b - n - a >= 16 && !through[u] && !upright[u].rock; r++) v->height[r * W + x] = (int16_t)(n + rel[r - f]);
    // (a wall with ground behind it stands n rows further forward, as the picture's projection puts
    // it: its lid shows its own top rows, the ground behind goes on under where its top rows were
    // drawn, so what stands behind it (37's statues, a hatch behind a parapet) is seen as the game
    // shows it; round 6)
    int g = back ? 0 : v->height[(a - 1) * W + x];
    bool dark_top = !back && OUTSIDE(a) && b - a >= n + 4;   // (the outside behind it: down to the floor's level)
    for (int r = a; dark_top && r < a + n; r++) v->height[r * W + x] = 0;
    // (an edge a tile wide that runs back along the open sky stays joined to the one across its far end: 3e's stood
    // in loose horns, sky between them; 12-23, round 23)
    upright[u].edge = !back && kind[((a - 1) / 8) * TWm + x / 8] == K_SKY && b - a >= n + 4;
    for (int w = 0; w < uprights && upright[u].edge; w++) upright[u].edge = !(abs(upright[w].x - x) == 8 && upright[w].a == a && upright[w].b == b);
    bool fwd = !back && !dark_top && !upright[u].edge && g != DIORAMA_VOID && g < n && b - a >= n + 4 && !(short_tileset() && a > 0 && OUTSIDE(a - 1));
    if (!fwd) upright[u].twin = 0;
    if (fwd)
      for (int r = a; r < a + wall_forward(n); r++) v->height[r * W + x] = (int16_t)g;
    // (a back wall is as deep as the picture's lid rows, nothing behind them: its lid repeated the
    // top tile row up the whole depth, 1b's throne posts stood as towers of curls, round 8)
    // (only back to where a slab beside it stands: 2b's right wall began 9 rows in front of the back wall,
    // a black slit between them; there it is a little lower than the slab (hidden from the front), 12-22, round 20;
    // a long way back only for a side wall, 16 px wide: before 06's wide wall its top was a loose wedge of planks)
    for (int r = a; r < a + 8 && !back && !fwd && short_tileset() && b - a >= n + 24 && low_corner(u); r++) v->height[r * W + x] = 0;
    int behind = n, low = 0;
    bool wide[2] = {false, false};   // the same wall 16 px to the left, the right
    for (int w = 0; w < uprights && back; w++)
      if (upright[w].a == a && upright[w].b == b && !upright[w].slab && abs(upright[w].x - x) == 16) wide[upright[w].x > x] = true;
    for (int w = 0; w < uprights && back && !upright[u].slab; w++)
      if (upright[w].slab && upright[w].a == a && abs(upright[w].x - x) <= 8 && (n - (upright[w].b - 1 - a) <= 12 || !wide[upright[w].x < x]) && upright[w].b - 1 - a < behind) behind = upright[w].b - 1 - a, low = n - upright[w].n + 2;
    if (back && b - a >= n + 8)
      for (int r = a + behind; r < a + n && low > 0; r++) v->height[r * W + x] = (int16_t)(v->height[r * W + x] - low);
    if (back && !upright[u].rock && b - a >= n + 8)
      for (int r = a; r < a + behind; r++) v->height[r * W + x] = DIORAMA_VOID;
    // (behind it to the front of the wall next to it that stands further back, as high as that: 1d's trunks in
    // front had a slit of dark between them and it, and the sun came through as a streak on the floor; round 21)
    for (int d = -1; d <= 1 && back && !upright[u].slab && b - a >= n + 8; d += 2) {
      int e = u;
      for (int w = upright_beside(e, d); w >= 0; w = upright_beside(e, d)) e = w;
      for (int w = 0; w < uprights; w++)
        if (upright[w].x == upright[e].x + d && back_of[w] && !upright[w].slab && upright[w].b > a && upright[w].b >= a + n - 16)
          for (int r = upright[w].b; r < a + n; r++)
            if (v->height[r * W + x] == DIORAMA_VOID) v->height[r * W + x] = (int16_t)imin(upright[w].n, n);
    }
    if (upright[u].slab)
      for (int r = a; r < b - 1; r++) v->height[r * W + x] = DIORAMA_VOID;
    upright[u].fwd = (uint8_t)(fwd ? wall_forward(n) : 0);
    // diorama_gl.c: its front shows u_facade's rows over its foot (standing furniture's way); 4: 16 rows
    // further up, in the floor behind a wall stood forward, where a card's picture is at its foot; 5, 6: the rows 16 columns to the left, the right
    v->step[(b - 1) * W + x] = upright[u].side ? (upright[u].side < 0 ? 5 : 6) : upright[u].hid || (upright[u].donor >= 0 && fwd && n == 16) ? 4 : 3;
    // (an inset there (shape_heights) is plain wall now: 23's torches stood as old walls among new)
    for (int f = 0; f < v->stands;)
      if (v->stand[f].inset && x >= v->stand[f].x0 && x < v->stand[f].x1 && v->stand[f].z > a && v->stand[f].z <= b)
        v->stand[f] = v->stand[--v->stands];
      else f++;
  }
  // (the side walls end where the back wall between them now stands, a post's top moved there: they went
  // on up to its height further back, bare blades with a black gap beside them, 39, 2b, 50; and where the
  // outside is behind a back wall it goes on up to it at the floor's level: the room's edge there was
  // a dotted line over the wall; 12-22, round 20)
  static uint8_t gone[DIORAMA_MAX_W];
  static int16_t gone_a[DIORAMA_MAX_W], gone_h[DIORAMA_MAX_W], gone_x[DIORAMA_MAX_W];   // gone_h: the back wall's height; gone_x: its column as far along a tile
  memset(gone, 0, (size_t)W);
  static uint8_t cut_n[DIORAMA_MAX_W];   // a back wall's column: how far it stands in front of its top row
  static int16_t cut_a[DIORAMA_MAX_W], back_h[DIORAMA_MAX_W];
  memset(cut_n, 0, (size_t)W);
  for (int u = 0; u < uprights; u++) {
    int x = upright[u].x, a = upright[u].a, b = upright[u].b, n = upright[u].low ? 8 : upright[u].slab ? b - 1 - a : upright[u].n;
    if ((!back_of[u] && !upright[u].low) || (a != outside_top[x] && !upright[u].low) || b - a < n + (upright[u].slab ? 1 : 8)) continue;
    cut_n[x] = (uint8_t)n, cut_a[x] = (int16_t)a, back_h[x] = upright[u].slab ? 0 : upright[u].low ? 16 : (int16_t)n;
    if (a > 0 && wall_cuts < (int)(sizeof wall_cut / sizeof wall_cut[0])) wall_cut[wall_cuts++] = (WallCut){(int16_t)x, (int16_t)a, (uint8_t)n, 1};
    for (int r = a; r < a + n && a > 0; r++) v->height[r * W + x] = 0;
  }
  for (int x = 0; x < W; x++) {
    if (!beam_z[x] || beam_a[x] != outside_top[x] || wall_cuts >= (int)(sizeof wall_cut / sizeof wall_cut[0])) continue;
    cut_n[x] = (uint8_t)(beam_z[x] - beam_a[x]), cut_a[x] = beam_a[x], back_h[x] = v->height[beam_z[x] * W + x];
    wall_cut[wall_cuts++] = (WallCut){(int16_t)x, beam_a[x], cut_n[x], 2};
  }
  for (int x = 0; x < W; x++)
    for (int d = -1; d <= 1 && cut_n[x]; d += 2)
      for (int c = x + d, w = 0, a = cut_a[x], n = cut_n[x]; c >= 0 && c < W && w < 16; c += d, w++) {
        bool side = !cut_n[c] && outside_top[c] == a;
        for (int r = a; r < a + n + 8 && side; r++) side = PLAIN_WALL(c, r) && !v->step[r * W + c];
        if (!side) break;
        if (!gone[c] || n < gone[c]) gone[c] = (uint8_t)n, gone_a[c] = (int16_t)a, gone_h[c] = back_h[x], gone_x[c] = (int16_t)(c - d * ((abs(c - x) + 7) / 8 * 8));
      }
  for (int x = 0; x < W; x++) {
    if (!gone[x] || wall_cuts + 3 > (int)(sizeof wall_cut / sizeof wall_cut[0])) continue;
    wall_cut[wall_cuts++] = (WallCut){(int16_t)x, gone_a[x], gone[x], 2};
    if (gone_a[x] > 0) wall_cut[wall_cuts++] = (WallCut){(int16_t)x, gone_a[x], gone[x], 1};
    for (int r = gone_a[x]; r < gone_a[x] + gone[x]; r++) v->height[r * W + x] = gone_a[x] > 0 ? 0 : DIORAMA_VOID;
    // (its end beside the back wall's top is as high as that: one top across, corner to corner)
    int r0 = gone_a[x] + gone[x];
    for (int r = r0; r < r0 + 8 && r < H && gone_h[x] > 16; r++)
      if (v->height[r * W + x] > 0) v->height[r * W + x] = (int16_t)(v->height[r * W + x] + gone_h[x] - 16);
    // (and with its grooves, where its top is the same tile: a step a pixel high ran down between them; round 20)
    int nx = gone_x[x];
    if (gone_h[x] > 16 && nx >= 0 && nx < W && cut_n[nx] == gone[x] && tile_key(nx / 8, gone_a[x] / 8) == tile_key(x / 8, gone_a[x] / 8))
      for (int r = r0; r < r0 + 8 && r < H; r++)
        if (v->height[r * W + x] > 0 && v->height[r * W + nx] > 16) v->height[r * W + x] = v->height[r * W + nx];
    // (a wall that comes out of the back wall's middle, where the tileset says climb: it climbs to it over two tile
    // rows; its step up to it was a dark band across the top, 60 and 65-67; 12-22, round 20)
    bool mid[2] = {false, false};
    for (int d = 0; d < 2 && climb_tileset(); d++)
      for (int c = x, w = 0; c >= 0 && c < W && w < 40 && !mid[d]; c += d ? 1 : -1, w++) mid[d] = cut_n[c] != 0;
    int climb = r0 + 8;
    while (climb < r0 + 24 && climb < H && gone_h[x] > 16 && mid[0] && mid[1] && PLAIN_WALL(x, climb) && !v->step[climb * W + x]) climb++;
    if (climb == r0 + 24) {
      for (int r = r0 + 8; r < climb; r++) v->height[r * W + x] = (int16_t)(v->height[r * W + x] + (gone_h[x] - 16) * (climb - r) / 17);
      wall_cut[wall_cuts++] = (WallCut){(int16_t)x, (int16_t)(r0 + 7), 17, 4};
      continue;
    }
    if (gone_h[x] > 16 && r0 + 16 <= H && wall_cuts < (int)(sizeof wall_cut / sizeof wall_cut[0]) && PLAIN_WALL(x, r0 + 8) && !v->step[(r0 + 8) * W + x] && !v->step[(r0 + 15) * W + x])
      wall_cut[wall_cuts++] = (WallCut){(int16_t)x, (int16_t)(r0 + 8), 8, 5};
    if (gone_h[x] > 16 && r0 + 8 <= H && corners < DIORAMA_MAX_W) corner[corners++] = (WallCorner){(int16_t)x, (int16_t)(r0 + 8), -1, (uint8_t)gone_h[x]};
  }
  // (a room's back edge one tile row deep under the sky: its front is that row, and under it the bricks
  // go on; 3e's cornice had the sky's dither on its lower half, 12-22, round 20)
  for (int x = 0; x < W; x++)
    for (int a = 8; a + 16 <= H; a += 8) {
      if (kind[(a / 8 - 1) * TWm + x / 8] != K_SKY || !PLAIN_WALL(x, a) || kind[(a / 8 + 1) * TWm + x / 8] != K_FLOOR || v->step[(a + 7) * W + x]) continue;
      if (wall_cuts >= (int)(sizeof wall_cut / sizeof wall_cut[0])) break;
      wall_cut[wall_cuts++] = (WallCut){(int16_t)x, (int16_t)a, 8, 3};
      v->step[(a + 7) * W + x] = 3;
    }
  // A room's front wall (floor behind it, nothing in front: the bottom of the room) half as tall, cut
  // away so the floor behind shows as the game draws it: warps, pits, stairs and a table right behind
  // it were half hidden at 16 (13, 2d, 5a, 50, 40, 03; round 12)
  static uint8_t cut_from[DIORAMA_MAX_W * DIORAMA_MAX_H];   // a cut cell's height before (0: not cut)
  memset(cut_from, 0, (size_t)W * H);
  for (int x = 0; x < W; x++)
    for (int y = 1; y < H;) {
      if (!PLAIN_WALL(x, y) || v->step[y * W + x] || OUTSIDE(y)) { y++; continue; }
      int a = y;
      while (y < H && PLAIN_WALL(x, y) && !v->step[y * W + x] && !OUTSIDE(y)) y++;
      int b = y, g = v->height[(a - 1) * W + x];
      // (behind it anything low: floor, stairs, a table; 40's wall stood whole behind its table and
      // 03's rim over its stairs, round 13. A rim one tile deep a quarter as tall)
      // (or furniture against it: 5c's row of chests stood hidden behind it, 12-22, round 19)
      bool behind = g != DIORAMA_VOID && (g < 8 || (g == 8 && tile_mat(x / 8, (a - 1) / 8) == DIORAMA_TM_STAND)) && !PLAIN_WALL(x, a - 1);
      bool front = b >= H || v->height[b * W + x] == DIORAMA_VOID || OUTSIDE(b);
      if (!behind || !front || b - a > 24) continue;
      for (int r = a; r < b; r++) {
        int16_t h = v->height[r * W + x];
        if (h > 0 && h <= 16) cut_from[r * W + x] = (uint8_t)h;
      }
    }
  // (a piece up to a block wide that joins two walls left whole stays whole: 2e's wall beside the
  // brazier had a slanted notch where it turns, 12-22, round 19; not in front of a thing that lies flat, which
  // the player has to see: 24's warp was half hidden, 12-23, round 23)
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W;) {
      if (!cut_from[y * W + x]) { x++; continue; }
      int x0 = x;
      while (x < W && cut_from[y * W + x]) x++;
      if (x0 == 0 || x >= W || x - x0 > 16 || tile_mat((x0 - 1) / 8, y / 8) == DIORAMA_TM_CARD || tile_mat(x / 8, y / 8) == DIORAMA_TM_CARD) continue;
      if (kind[(y / 8) * TWm + (x0 - 1) / 8] != K_WALL || v->height[y * W + x0 - 1] <= 8 || kind[(y / 8) * TWm + x / 8] != K_WALL || v->height[y * W + x] <= 8) continue;
      int up = y;
      while (up > 0 && cut_from[up * W + x0]) up--;
      if (tile_mat(x0 / 8, up / 8) == DIORAMA_TM_FLAT && tile_mat((x - 1) / 8, up / 8) == DIORAMA_TM_FLAT) continue;
      for (int k = x0; k < x; k++) cut_from[y * W + k] = 0;
    }
  // Low as it was, its lid still lay over the last rows of what is right behind it, a third of 03's
  // hatches and the feet of 40's table (12-22, round 20): a rim one tile deep stands as many rows
  // further forward as it is tall, its lower rows upright on its front, as the walls inside (not where
  // a pool goes up to it, all along); a thicker wall, whose two rows of bricks both show on its lid, is a
  // quarter as tall all along where a thing is in the tile row behind it
  static uint8_t thing_by[DIORAMA_MAX_W];
  for (int x = 0; x < W; x++)
    for (int a = 1; a < H; a++) {
      if (!cut_from[a * W + x] || cut_from[(a - 1) * W + x]) continue;
      int b = a;
      while (b < H && cut_from[b * W + x]) b++;
      {
        if (x == 0 || !cut_from[a * W + x - 1] || cut_from[(a - 1) * W + x - 1]) {   // a stretch of it starts here
          int e = x;
          bool thing = false;
          for (; e < W && cut_from[a * W + e] && !cut_from[(a - 1) * W + e]; e++) {
            int m = tile_mat(e / 8, (a - 1) / 8);
            thing |= b - a <= 8 ? v->height[(a - 1) * W + e] < 0 : m == DIORAMA_TM_LOW || m == DIORAMA_TM_STAND || m == DIORAMA_TM_CARD || (m == DIORAMA_TM_FLAT && cache.cut[tile_key(e / 8, (a - 1) / 8)] == 4);   // (a warp's hole, flat.hole: 50's and 5a's were cut off flat, round 21)
          }
          memset(thing_by + x, thing, (size_t)(e - x));
        }
      }
      if (b - a > 8) {
        for (int r = a; r < b; r++) v->height[r * W + x] = (int16_t)(thing_by[x] ? (cut_from[r * W + x] + 3) / 4 : (cut_from[r * W + x] + 1) / 2);
        continue;
      }
      const int n = 4;
      if (thing_by[x] || b - a < n + 4 || uprights >= (int)(sizeof upright / sizeof upright[0])) {
        for (int r = a; r < b; r++) v->height[r * W + x] = (int16_t)((cut_from[r * W + x] + 3) / 4);
        continue;
      }
      upright[uprights++] = (UprightRun){.x = (int16_t)x, .a = (int16_t)a, .a0 = (int16_t)a, .b = (int16_t)b, .b0 = (int16_t)b, .donor = -1, .n = (uint8_t)n, .fwd = (uint8_t)n};
      for (int r = a; r < b; r++) v->height[r * W + x] = r < a + n ? 0 : (int16_t)(n + cut_from[(r - n) * W + x] - 16);
      v->step[(b - 1) * W + x] = 3;
    }
  // (short: a side wall's end over the outside shows the pillars of the back wall; its corner's edges were on it
  // upside down, 09's front corners; 12-23, round 23)
  for (int u = 0, n = uprights; u < n; u++) {
    if (upright[u].low != 1) continue;
    for (int x = 0; x < W; x++)
      for (int b = 8; b <= H && (x + 3 - upright[u].x) % 16 == 0; b += 8) {
        if (!PLAIN_WALL(x, b - 1) || OUTSIDE(b - 1) || (b < H && !OUTSIDE(b)) || v->height[(b - 1) * W + x] < 13 || v->step[(b - 1) * W + x] || uprights >= (int)(sizeof upright / sizeof upright[0])) continue;
        upright[uprights++] = (UprightRun){.x = (int16_t)x, .a = (int16_t)(b - 16), .b = (int16_t)b, .donor = (int16_t)u, .n = 16, .low = 2};
        for (int r = b - 8; r < b && b >= 16; r++) v->height[r * W + x] = v->height[(b - 9) * W + x];
        v->step[(b - 1) * W + x] = 3;
      }
  }
  // (a thing drawn over it at the map's bottom stands in front of it, the wall going on behind: 1f's
  // bear on its stump, painted over the wall; 12-22, round 20)
  for (int k = 0; k < v->cards; k++) {
    if (!card_over_wall(v, k)) continue;
    int src = -1;
    for (int u = 0; u < uprights && src < 0; u++)
      if (upright[u].x == v->card[k].side && upright[u].b == v->card[k].z) src = u;
    for (int x = v->card[k].x0; x < v->card[k].x1; x++) {
      for (int r = v->card[k].z - v->card[k].h; r < v->card[k].z; r++) v->height[r * W + x] = v->height[r * W + v->card[k].side + (x - v->card[k].x0) % 8];
      if (src < 0 || uprights >= (int)(sizeof upright / sizeof upright[0])) continue;
      upright[uprights] = upright[src], upright[uprights].x = (int16_t)x, upright[uprights++].bare = 1;
    }
  }
  // (the outside itself lies at the floor's level: as tall as a wall it hid the low walls it is in
  // front of, 03's rim, 12-22, round 19)
  if (outside >= 0)
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++)
        if (OUTSIDE(y) && !v->step[y * W + x] && PLAIN_WALL(x, y)) {
          // (two tile rows in front of a wall drawn with fewer rows than it is tall come up to what the
          // picture has of the wall's front: the floor behind showed on it)
          int r = y - 1, h = 0, n = 0;
          while (r >= 0 && y - r <= 16 && OUTSIDE(r)) r--;
          if (r >= 0 && y - r <= 16 && !v->step[r * W + x] && PLAIN_WALL(x, r)) h = v->height[r * W + x];
          while (n < h && r - n >= 0 && PLAIN_WALL(x, r - n) && !OUTSIDE(r - n)) n++;
          v->height[y * W + x] = (int16_t)(h > n ? h - n + 1 : 0);
        }
  // (and as high under the wall's corners, up to a block wide, where its side goes on up the picture: 24's and 2e's
  // short front walls stood on two legs, their corners' fronts longer than the bricks between; 12-23, round 23)
  static int16_t legs[DIORAMA_MAX_W];
  for (int y = 1; y < H && outside >= 0; y++) {
    memset(legs, 0, sizeof legs[0] * (size_t)W);
    for (int x = 0; x < W; x++) {
      int r = y - 1;
      if (!OUTSIDE(y) || v->step[y * W + x] || v->height[y * W + x] != 0) continue;
      while (r >= 0 && y - r <= 16 && OUTSIDE(r)) r--;
      if (r < 0 || y - r > 16 || v->step[r * W + x] || !PLAIN_WALL(x, r)) continue;
      int h = v->height[r * W + x];
      for (int d = -1; d <= 1 && !legs[x]; d += 2)
        for (int c = x + d; c >= 0 && c < W && abs(c - x) <= 16; c += d) {
          if (tile_key(c / 8, y / 8) != outside || abs(v->height[r * W + c] - h) > 3) break;   // (its bricks' relief)
          if (v->height[y * W + c] > 0) { legs[x] = (int16_t)imin(v->height[y * W + c], h); break; }
        }
    }
    for (int x = 0; x < W; x++)
      if (legs[x]) v->height[y * W + x] = legs[x];
  }
#undef OUTSIDE
#undef PLAIN_WALL
}

// A counter (materials.txt "low.counter", 12-22 round 20): a run of such tiles down a column, its bottom
// tile row its front standing upright on its foot, a little stretched (at 8 high the front was half as
// tall from the camera as the game draws it), its top the rows above a tile row further forward (the
// picture's own projection, upright_walls), the floor behind it going on where its first rows were:
// 3 high with its front lying on its lid, 0f's looked painted on the floor.
enum { COUNTER_H = 12, COUNTER_F = 8 };   // its height, its front's rows in the picture
static bool counter_tile(int tx, int ty) {
  return tile_mat(tx, ty) == DIORAMA_TM_LOW && tile_key(tx, ty) >= 0 && cache.cut[tile_key(tx, ty)] == 1;
}
typedef struct { int16_t x, a, b; bool behind; } Counter;   // a map column's run of rows; behind: floor over its first rows
static Counter counter[DIORAMA_MAX_W * 4];
static int counters;
static void raise_counters(DioramaScene *v) {
  int W = v->w, THm = v->h / 8;
  counters = 0;
  if (v->oblique || !cache.table) return;
  for (int tx = 0; tx < W / 8; tx++)
    for (int ty = 0; ty < THm; ty++) {
      if (!counter_tile(tx, ty)) continue;
      int t0 = ty;
      while (ty + 1 < THm && counter_tile(tx, ty + 1)) ty++;
      int a = t0 * 8, b = ty * 8 + 8;
      if (b - a < COUNTER_F * 2) continue;
      for (int x = tx * 8; x < tx * 8 + 8 && counters < (int)(sizeof counter / sizeof counter[0]); x++) {
        bool behind = a > 0 && kind[(a / 8 - 1) * (W / 8) + tx] == K_FLOOR && v->height[(a - 1) * W + x] == 0;
        counter[counters++] = (Counter){(int16_t)x, (int16_t)a, (int16_t)b, behind};
        for (int z = a; z < b; z++) v->height[z * W + x] = (int16_t)(behind && z < a + COUNTER_F ? 0 : COUNTER_H);
        v->step[(b - 1) * W + x] = 3;
      }
    }
}

// A flight of steps drawn on the floor (materials.txt "flat.steps", 00's and 03's way up, 12-22 round 20): a
// prop (make_furniture.py) the game walks on; figures go up it on a slope (dais_rise), not from top to top
typedef struct { int16_t x, z; } Steps;   // the block's corner
static Steps steps_at[8];
static int nsteps;
static bool steps_tile(int tx, int ty) { return tile_mat(tx, ty) == DIORAMA_TM_FLAT && tile_key(tx, ty) >= 0 && cache.cut[tile_key(tx, ty)] == 1; }
// a floor lower than the room's (materials.txt "flat.sunk", 4d's ground round its terraces), and what a
// prop paves with it: SUNK_H down (12-22, round 20)
enum { SUNK_H = 6 };
static bool sunk_tile(int tx, int ty) { return tile_mat(tx, ty) == DIORAMA_TM_FLAT && tile_key(tx, ty) >= 0 && cache.cut[tile_key(tx, ty)] == 2; }
static void sink_floor(DioramaScene *v) {
  int W = v->w, TWm = W / 8, THm = v->h / 8;
  if (v->oblique || !cache.table) return;
  for (int ty = 0; ty < THm; ty++)
    for (int tx = 0; tx < TWm; tx++) {
      bool sunk = sunk_tile(tx, ty) && kind[ty * TWm + tx] == K_FLOOR;
      for (int k = 0; k < v->props && !sunk; k++) {
        const DioramaProp *pd = &diorama_props[v->prop[k].id];
        int px = v->prop[k].x / 8, pz = v->prop[k].z / 8;
        if (pd->pave != 1 || tx < px || tx >= px + pd->w || ty < pz || ty >= pz + pd->h || pz + pd->h >= THm || !prop_owns(pd, tx - px, ty - pz)) continue;
        for (int c = 0; c < pd->w && !sunk; c++) sunk = prop_owns(pd, c, pd->h - 1) && sunk_tile(px + c, pz + pd->h);
      }
      if (!sunk) continue;
      v->sunk = -SUNK_H;
      for (int p = 0; p < 64; p++) v->height[(ty * 8 + p / 8) * W + tx * 8 + p % 8] = -SUNK_H;
    }
}
static void find_steps(const DioramaScene *v) {
  nsteps = 0;
  if (v->oblique || !cache.table) return;
  for (int ty = 0; ty + 1 < v->h / 8; ty += 2)
    for (int tx = 0; tx + 1 < v->w / 8; tx += 2)
      if (steps_tile(tx, ty) && steps_tile(tx + 1, ty + 1) && nsteps < (int)(sizeof steps_at / sizeof steps_at[0])) steps_at[nsteps++] = (Steps){(int16_t)(tx * 8), (int16_t)(ty * 8)};
}
// What a room's side walls show (DioramaScene.side; 12-22, round 20). The game never draws a wall's side:
// their faces drew the last pixel of the wall's top down, the black line round it (black strips in
// every stone room), 07's stumps' edges as rails, a hedge's as a comb. They show a piece of the same
// wall's front instead: of every piece of front, 16 pixels wide on the 16-pixel grid, the one seen
// most in the walls joined to it, the nearer the more, in the palette of the wall's own top; one piece
// for a stretch of wall from end to end. A wall joined to no front shows its own top's picture.
enum { SIDE_MIN = 4 };   // (diorama_gl.c too: lower steps are a wall's own relief)
typedef struct { int16_t x, z, h; bool facade; int comp; uint8_t pal; bool part; uint64_t key; } FrontPiece;
static int wall_comp[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];
static uint8_t tile_pal(int tx, int ty) { return cache.s[(ty / TH) * 4 + tx / TW].attr[ty % TH][tx % TW] & 7; }
static bool side_wall_tile(int TWm, int tx, int ty) {
  int m = tile_mat(tx, ty);
  int k = kind[ty * TWm + tx];
  return (k == K_WALL && (m == DIORAMA_TM_NONE || m == DIORAMA_TM_INSET || m == DIORAMA_TM_LEAVES)) || (k == K_LEAVES && m == DIORAMA_TM_LEAVES);   // (05's hedges)
}
// whether the wall's tile has a face to the right (d 0) or left (1)
static bool side_faces(const DioramaScene *v, int tx, int ty, int d) {
  int W = v->w;
  for (int y = ty * 8; y < ty * 8 + 8; y++)
    for (int x = tx * 8; x < tx * 8 + 8; x++) {
      int n = d ? x - 1 : x + 1, h = v->height[y * W + x], b = n < 0 || n >= W ? DIORAMA_VOID : v->height[y * W + n];
      if (h != DIORAMA_VOID && h - (b == DIORAMA_VOID ? 0 : b) >= SIDE_MIN) return true;
    }
  return false;
}
// a map tile's mean brightness (lum5, 0 to 310)
static int tile_lum(GB *gb, uint8_t lcdc, int tx, int ty) {
  const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
  uint8_t px[64], at = s->attr[ty % TH][tx % TW];
  int n = 0;
  tile_pixels(gb, lcdc, s->tile[ty % TH][tx % TW], (at >> 3) & 1, px);
  for (int k = 0; k < 64; k++) n += lum5(s->pal[(at & 7) * 4 + px[k]]);
  return n / 64;
}
// the tile row whose picture the wall's top shows there (build_colours: an upright wall's, n rows back)
static int lid_row(int tx, int ty) {
  int x = tx * 8 + 4, r = ty * 8 + 4;
  for (int u = 0; u < uprights; u++) {
    int a = upright[u].a, b = upright[u].b, n = upright[u].n, cap = b - n - a < 8 ? b - n - a : 8;
    if (upright[u].x == x && r >= a && r < b) return (r - n >= a ? r - n : cap > 0 ? a + (r - a) % cap : a) / 8;
  }
  return ty;
}
// A shaft going up out of a room (materials.txt shaft=N, map 18's well: the game draws it from the room's
// back wall to the top of the screen above, a rope down its middle that the party climbs). Its wall
// stands upright where it meets the floor, a pixel of the picture to one of height, its two edges
// stand a tile block further forward, flush with the room's back wall; behind it is nothing. It lay on
// the ground as a long hall (12-22, round 20)
enum { SHAFT_D = 8 };   // how thick its wall is
static int shaft_x0, shaft_x1;   // its floor's columns
static void raise_shaft(DioramaScene *v) {
  int W = v->w, H = v->h, z0 = shaft_row();
  v->shaft = 0;
  if (v->oblique || !z0 || z0 + 16 > H || z0 > 160) return;
  int x0 = 0, x1;
  while (x0 < W && kind[x0 / 8] != K_FLOOR) x0 += 8;
  if (x0 >= W) return;
  for (x1 = x0; x1 < W && v->height[x1] == 0; x1 += 8) {}
  while (x0 >= 8 && v->height[x0 - 8] == 0) x0 -= 8;
  if (x0 < 8 || x1 + 8 > W) return;
  v->shaft = z0, shaft_x0 = x0, shaft_x1 = x1;
  int out = v->height[0];   // (the room's outside)
  for (int x = x0 - 8; x < x1 + 8; x++) {
    bool rim = x < x0 || x >= x1;
    int foot = rim ? z0 + 16 : z0;
    for (int z = 0; z < foot; z++) v->height[z * W + x] = (int16_t)(z < z0 - SHAFT_D ? out : foot), v->step[z * W + x] = 0;
    v->step[(foot - 1) * W + x] = 3;
  }
}
// A room whose upper half is a storey higher (map 12's library: the game draws the wall between the two
// rooms twice, UprightRun.twin, once as the library's front rail and once as the lower room's back wall,
// with a stair at each end of it). The upper floor goes on to a rail over the wall's face, which stands
// upright a block in front of where the lower room's floor begins in the picture (its door's own block is
// floor the game walks on), the logs of both pictures under each other on it; the stairs go down from
// their first row to their last, a step every four rows as drawn. Everything is built on one level;
// v->lift holds how high each cell's floor is, added as it is drawn (12-22, round 21)
// (12 high since round 23: at 4 the library's floor just ended in a ledge)
enum { UPPER_RAIL = 12, UPPER_STEP = 4 };
static int upper_wa, upper_wb;   // the wall's first row and its last in the picture
static uint8_t upper_wall[DIORAMA_MAX_W];   // its columns
static void raise_upper(DioramaScene *v) {
  int W = v->w, H = v->h, TWm = W / 8, twin = 0;
  v->upper = 0;
  memset(upper_wall, 0, sizeof upper_wall);
  memset(v->upper_stair, 0, sizeof v->upper_stair);
  if (v->oblique || !cache.table) return;
  for (int u = 0; u < uprights; u++)
    if (upright[u].twin) twin = upright[u].twin, upper_wa = upright[u].a, upper_wb = upright[u].b, upper_wall[upright[u].x] = 1;
  if (!twin || upper_wb + 32 > H || upper_wa < 32) return;
  // its stairs: beside it, floor whose picture changes at the wall's second beam, down to where the floor
  // above them comes again
  int foot = 0;
  for (int tx = 0; tx < TWm; tx++) {
    if (upper_wall[tx * 8] || kind[twin / 8 * TWm + tx] != K_FLOOR) continue;
#define ABOVE(ty) (tile_key(tx, ty) == tile_key(tx, twin / 8 - 1) || tile_key(tx, ty) == tile_key(tx, twin / 8 - 2))
    int ty = twin / 8;
    while (ty < H / 8 && kind[ty * TWm + tx] == K_FLOOR && !ABOVE(ty)) ty++;
#undef ABOVE
    if (ty * 8 < twin + 24 || ty * 8 >= H) continue;
    v->upper_stair[tx] = 1, foot = ty * 8;
  }
  if (!foot) return;
  // (as high as its logs: those of the lower picture under its beam, and those of the upper one)
  v->upper = upper_wb - twin - 8 + twin - upper_wa - 8, v->upper_z = upper_wb - 16, v->upper_a = twin, v->upper_b = foot;
  int steps = (foot - twin) / UPPER_STEP;
  for (int z = 0; z < H; z++)
    for (int x = 0; x < W; x++) {
      int i = z * W + x, k = (z - twin) / UPPER_STEP;
      v->lift[i] = (int16_t)(z < v->upper_z ? v->upper : 0);
      if (v->upper_stair[x / 8] && z >= twin) {
        v->lift[i] = (int16_t)(z >= foot ? 0 : (v->upper * (steps - k) * 2 / (steps + 1) + 1) / 2);
        if (z < foot && z % UPPER_STEP == UPPER_STEP - 1) v->step[i] = 3;
      } else if (upper_wall[x] && z >= upper_wa && z < upper_wb) {
        v->height[i] = z >= v->upper_z ? v->height[upper_wb * W + x] : z >= v->upper_z - 8 ? UPPER_RAIL : 0;
        v->step[i] = z == v->upper_z - 1 ? 3 : 0;
      } else if (z == v->upper_z - 1) v->step[i] = 3;   // (the outer walls end there too, their logs' ends to the front)
    }
  // (their tops' relief moves with their picture, upper_colours)
  for (int x = 0; x < W; x++) {
    int16_t rel[24];
    if (upper_wall[x] || v->upper_stair[x / 8] || kind[v->upper_z / 8 * TWm + x / 8] != K_WALL) continue;
    for (int r = 0; r < 24; r++) rel[r] = v->height[(twin - 32 + r) * W + x];
    for (int r = twin - 16; r < v->upper_z; r++) v->height[r * W + x] = rel[r >= v->upper_z - 8 ? 16 + r - (v->upper_z - 8) : (r - (twin - 16)) % 16];
  }
}
// its picture: the floors on under the rail and before the wall, the wall's face, the steps' fronts
static void upper_colours(DioramaScene *v, const uint32_t *px) {
  int W = v->w, z1 = v->upper_z, L = v->upper;
#define FRONT(z, y, x) v->foliage_rgba[((z) - 1 - (y)) * W + (x)]
  for (int x = 0; x < W; x++) {
    if (v->upper_stair[x / 8]) {
      for (int z = v->upper_a; z < v->upper_b; z += UPPER_STEP) {
        int h = v->lift[z * W + x], lo = v->lift[(z + UPPER_STEP) * W + x];
        // (drawn from above: a light tread, a line under it, two dark ones: the front)
        for (int y = lo; y < h; y++) FRONT(z + UPPER_STEP, y, x) = (px[(z + (y == h - 1 ? 1 : y == lo ? 3 : 2)) * W + x] & 0xffffffu) | 0xfe000000u;
        for (int r = 3; r > 0; r--) v->rgba[(z + r) * W + x] = (px[(z + (r > 1)) * W + x] & 0xffffffu) | (v->rgba[(z + r) * W + x] & 0xff000000u);
      }
      continue;
    }
    if (upper_wall[x]) {
      uint32_t col[DIORAMA_MAX_H];
      for (int r = upper_wa; r < upper_wb; r++) col[r] = v->foliage_rgba[r * W + x];
      int low = upper_wb - v->upper_a - 8;   // (the lower picture's logs)
      for (int y = 0; y < L + UPPER_RAIL; y++)
        FRONT(z1, y, x) = (col[y < low ? upper_wb - 1 - y : y < L ? v->upper_a - 1 - (y - low) : L > low ? v->upper_a - 1 - (y - L) % (L - low) : upper_wa + 7] & 0xffffffu) | 0xfe000000u;
      for (int r = upper_wa; r < upper_wb; r++)
        v->rgba[r * W + x] = r >= z1 ? px[(upper_wb + (r - z1) % 16) * W + x] : r >= z1 - 8 ? px[(upper_wa + r - (z1 - 8)) * W + x] : px[(upper_wa - 16 + (r - upper_wa) % 16) * W + x];
      continue;
    }
    // the outer walls: on as they were to the face's plane, there a log's end and logs under it
    if (kind[z1 / 8 * (W / 8) + x / 8] != K_WALL) continue;
    int end = v->upper_a - 16;
    for (int y = 0; y < L; y++) FRONT(z1, y + v->height[z1 * W + x], x) = (px[(v->upper_a - 1 - y % 8) * W + x] & 0xffffffu) | 0xfe000000u;
    for (int r = end; r < z1; r++) v->rgba[r * W + x] = r >= z1 - 8 ? px[(end + r - (z1 - 8)) * W + x] : px[(end - 16 + (r - end) % 16) * W + x];
  }
#undef FRONT
}
static void side_walls(DioramaScene *v, GB *gb, uint8_t lcdc) {
  int W = v->w, H = v->h, TWm = W / 8, THm = H / 8;
  static FrontPiece piece[2048];
  static int16_t stack[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];
  int pieces = 0, comps = 0;
  v->side_pats = 0;
  memset(v->side, 0, sizeof v->side);
  if (!v->room && !low_front()) return;   // (33 and 35 too, walls round a floor: 33's sides were striped, 35's black; round 20)
  // the walls joined to each other (not the dark outside, a tile all black)
  for (int t = 0; t < TWm * THm; t++) wall_comp[t] = side_wall_tile(TWm, t % TWm, t / TWm) && tile_lum(gb, lcdc, t % TWm, t / TWm) >= 12 ? 0 : -1;
  for (int t = 0; t < TWm * THm; t++) {
    if (wall_comp[t]) continue;
    int n = 0;
    stack[n++] = (int16_t)t, wall_comp[t] = ++comps;
    while (n > 0) {
      int c = stack[--n], x = c % TWm, y = c / TWm;
      const int nb[4] = {x > 0 ? c - 1 : -1, x + 1 < TWm ? c + 1 : -1, y > 0 ? c - TWm : -1, y + 1 < THm ? c + TWm : -1};
      for (int k = 0; k < 4; k++)
        if (nb[k] >= 0 && !wall_comp[nb[k]] && kind[nb[k]] == kind[c]) wall_comp[nb[k]] = comps, stack[n++] = (int16_t)nb[k];
    }
  }
  // (and its rows under a card: 26's corners were black on their inner sides; round 20)
  for (int t = TWm; t < TWm * THm; t++)
    if (wall_comp[t] < 0 && wall_comp[t - TWm] > 0 && wall_under(t % TWm, t / TWm)) wall_comp[t] = wall_comp[t - TWm];
  // the tiles with two more of the wall below them somewhere: not only at a front
  static uint8_t deep[512];
  memset(deep, 0, sizeof deep);
  for (int t = 0; t + 2 * TWm < TWm * THm; t++)
    if (wall_comp[t] > 0 && wall_comp[t + TWm] > 0 && wall_comp[t + 2 * TWm] > 0 && tile_key(t % TWm, t / TWm) >= 0) deep[tile_key(t % TWm, t / TWm)] = 1;
#define DEEP(tx, ty) (deep[tile_key(tx, ty)] && deep[tile_key((tx) + 1, ty)])
  // the pieces of front: an upright wall's (upright_walls), any other's last two tile rows
  static int16_t up_at[DIORAMA_MAX_W];
  for (int ty = 1; ty < THm; ty++) {
    int z = (ty + 1) * 8;
    for (int x = 0; x < W; x++) up_at[x] = -1;
    for (int u = 0; u < uprights; u++)
      if (upright[u].b == z) up_at[upright[u].x] = (int16_t)u;
    for (int tx = 0; tx + 1 < TWm && pieces < (int)(sizeof piece / sizeof piece[0]); tx += 2) {
      bool ok = true;
      for (int q = 0; q < 4 && ok; q++) ok = wall_comp[(ty - q / 2) * TWm + tx + q % 2] > 0 && tile_mat(tx + q % 2, ty - q / 2) != DIORAMA_TM_INSET && !wall_under(tx + q % 2, ty - q / 2);
      if (!ok) continue;
      int up = 0;
      for (int x = tx * 8; x < tx * 8 + 16; x++) up += up_at[x] >= 0 && upright[up_at[x]].donor < 0 && upright[up_at[x]].n >= 16;
      if (up != 0 && up != 16) continue;
      // (a drop of a pixel is the bricks' own relief: 06's right-hand block took its black lid for a front
      // half way up it, and its side was black; 12-22, round 20)
      if (!up)
        for (int x = tx * 8; x < tx * 8 + 16 && ok; x++) ok = !v->step[(z - 1) * W + x] && v->height[(z - 1) * W + x] > (kind[ty * TWm + tx] == K_LEAVES ? 1 : 4) && (z >= H || v->height[(z - 1) * W + x] - (v->height[z * W + x] == DIORAMA_VOID ? 0 : v->height[z * W + x]) >= (kind[ty * TWm + tx] == K_LEAVES ? 1 : SIDE_MIN));
      if (!ok) continue;
      // (a tall wall's foot, 07's bark rounded off on the floor: the two rows over it, or its foot came
      // again half way up)
      int fy = ty;
      if (up && upright[up_at[tx * 8]].n >= 24 && ty >= 2 && wall_comp[(ty - 2) * TWm + tx] > 0 && wall_comp[(ty - 2) * TWm + tx + 1] > 0 &&
          !DEEP(tx, ty) && DEEP(tx, ty - 1) && DEEP(tx, ty - 2))
        fy = ty - 1;
      FrontPiece *p = &piece[pieces++];
      // (part: the row over a front one tile high is the wall's top: 42's grass over its rock)
      *p = (FrontPiece){(int16_t)(tx * 8), (int16_t)((fy + 1) * 8), 16, up == 16, wall_comp[ty * TWm + tx], tile_pal(tx, fy), DEEP(tx, fy - 1) && !DEEP(tx, fy), 0};
      // (07's stumps: the row over their bark is their cut tops, far lighter: the bark alone)
      int top = tile_lum(gb, lcdc, tx, fy - 1) + tile_lum(gb, lcdc, tx + 1, fy - 1), low = tile_lum(gb, lcdc, tx, fy) + tile_lum(gb, lcdc, tx + 1, fy);
      if (!p->part && kind[fy * TWm + tx] == K_WALL && top * 10 > low * 13) p->h = 8;
      for (int q = 0; q < 4; q++) p->key = p->key << 16 | (uint64_t)(tile_key(tx + q % 2, fy - q / 2) << 3 | tile_pal(tx + q % 2, fy - q / 2));
    }
  }
  // each stretch of wall with a face to that side
  for (int d = 0; d < 2; d++)
    for (int tx = 0; tx < TWm; tx++)
      for (int t0 = 0; t0 < THm;) {
        // (nor where the wall's top is the dark outside, black all round: its sides stood in 03, 1f and
        // 39 as blades of brick in the dark)
#define FACES(ty) (wall_comp[(ty) * TWm + tx] > 0 && side_faces(v, tx, ty, d) && tile_lum(gb, lcdc, tx, lid_row(tx, ty)) >= 12)
        if (!FACES(t0)) { t0++; continue; }
        int t1 = t0 + 1, best = -1;
        while (t1 < THm && FACES(t1)) t1++;
#undef FACES
#undef DEEP
        float most = 0;
        for (int i = 0; i < pieces; i++) {
          bool seen = false;
          for (int j = 0; j < i && !seen; j++) seen = piece[j].key == piece[i].key && piece[j].comp == piece[i].comp;
          if (seen || kind[(piece[i].z / 8 - 1) * TWm + piece[i].x / 8] != kind[t0 * TWm + tx]) continue;
          float score = 0;
          int same = 0;
          for (int t = t0; t < t1; t++) same += tile_pal(tx, lid_row(tx, t)) == piece[i].pal;
          for (int j = i; j < pieces; j++) {
            if (piece[j].key != piece[i].key || piece[j].comp != piece[i].comp) continue;
            int dz = piece[j].z < t0 * 8 ? t0 * 8 - piece[j].z : piece[j].z > t1 * 8 ? piece[j].z - t1 * 8 : 0;
            score += 64.0f / (float)(64 + abs(piece[j].x + 8 - tx * 8 - 4) + dz);
          }
          score *= 0.02f + (float)same / (float)(t1 - t0);
          // (another wall's front, or one with the wall's top in it, only where there is no better)
          if (piece[i].comp != wall_comp[t0 * TWm + tx]) score *= 0.2f;
          if (piece[i].part) score *= 0.1f;
          if (score > most) most = score, best = i;
        }
        int x = -1, z = 0, h = best >= 0 ? piece[best].h : 16;
        bool facade = false;
        if (best >= 0) x = piece[best].x, z = piece[best].z, facade = piece[best].facade;
        else if (t1 - t0 >= 2 && wall_comp[t0 * TWm + (tx & ~1)] > 0 && wall_comp[(t0 + 1) * TWm + (tx & ~1)] > 0 && (tx | 1) < TWm &&
                 wall_comp[t0 * TWm + (tx | 1)] > 0 && wall_comp[(t0 + 1) * TWm + (tx | 1)] > 0)
          x = (tx & ~1) * 8, z = (t0 + 2) * 8;
        int k = 0;
        while (k < v->side_pats && !(v->side_pat[k].x == x && v->side_pat[k].z == z)) k++;
        if (getenv("DWM_SIDE_TRACE"))
          fprintf(stderr, "side %s x %d z %d-%d: %s %d,%d%s (%.2f)\n", d ? "left" : "right", tx * 8, t0 * 8, t1 * 8, x < 0 ? "none" : best < 0 ? "its top" : "front", x, z, facade ? " facade" : "", most);
        if (x >= 0 && k < DIORAMA_SIDE_PATS) {
          if (k == v->side_pats) {
            v->side_pat[k].x = (int16_t)x, v->side_pat[k].z = (int16_t)z, v->side_pat[k].w = 16, v->side_pat[k].h = (int16_t)h, v->side_pat[k].facade = facade;
            v->side_pats++;
          }
          for (int t = t0; t < t1; t++) v->side[d][t * TWm + tx] = (uint8_t)(k + 1);
        }
        t0 = t1;
      }
}

// A dais (materials.txt "dais": the stepped sides, front and stairs of a low platform, maps 25, 28, 2b
// and 2e, and a frame all round, 4f and 3e): a box of map pixels, a run of tiles from one stepped side
// to the other, row under row (over a low thing standing on it: 3e's altar cut its front border in
// two). Its top is flat, its steps go down to the floor at its sides and front, a pixel's step its
// distance to the nearest of the three edges, so the corners mitre as drawn. The stepped ones: six
// steps, a dark line and a light one each; a frame: two mouldings eight pixels wide. The top keeps its
// rows; the steps' fronts take the dark lines and their treads the light ones (dais_colours: 6 high,
// all of it lying on the treads, it read as a rug from the game's camera, rounds 19-20).
// (12-22, round 19: painted flat in three rooms, half of it a wall in 2b)
enum { DAIS_H = 12, FRAME_H = 10 };
typedef struct { int16_t x0, x1, z0, z1, base; bool frame, down;   int16_t cut_x, cut_z; } Dais;   // (base: the top it stands on, 48's upper terrace on the lower; down: below)
static Dais dais[8];
static int daises;
// "dais.down", 3b's stage: its top is the room's floor, the floor in front of it (the audience) DAIS_H
// lower. Its steps go in and out along its front: a piece a row of tiles, a pixel's step its distance to
// the edge of them all together, off the picture's sides on along the first piece's first row
static int stage_n(int x, int z) {
  int n = -DAIS_H;
  for (int k = 0; k < daises; k++) {
    const Dais *d = &dais[k];
    if (!d->down) continue;
    int m = imin(imin(x - d->x0, d->x1 - 1 - x), d->z1 - 1 - z), off = d->x0 == 0 && d->x1 == cache.w ? d->z0 + 15 - z : m;
    if (m > n) n = m;
    if (off > n) n = off;
  }
  return n;
}
// where the game walks on a dais's front is a stair, its steps on their own lines
static bool dais_stair(const Dais *d, int x, int z) {
  const Screen *s = &cache.s[((z / 8 | 1) / TH) * 4 + (x / 8 | 1) / TW];
  return !d->down && d->z1 - z <= 16 && imin(x - d->x0, d->x1 - 1 - x) >= 16 && s->ok && s->tile[(z / 8 | 1) % TH][(x / 8 | 1) % TW] >= cache.threshold;
}
// how high it is at (x, z) over its base; -1 off it
static int dais_h(const Dais *d, int x, int z) {
  if (x < d->x0 || x >= d->x1 || z < d->z0 || z >= d->z1) return -1;
  if (d->cut_x && x >= d->cut_x && z >= d->cut_z) return -1;
  int side = imin(x - d->x0, d->x1 - 1 - x), front = d->z1 - 1 - z, n = imin(side, front);
  if (d->down) return (n = stage_n(x, z)) >= 11 ? DAIS_H : n < 0 ? 0 : (n + 1) / 2 * 2;
  bool stair = dais_stair(d, x, z);
  if (d->frame) return stair ? (front / 4 * FRAME_H + FRAME_H + 2) / 4 : n < 8 ? FRAME_H / 2 : FRAME_H;
  // (its back corners are cut off at 45 degrees: the wall's foot or the floor shows there)
  if (side + z - d->z0 < 11) return -1;
  if (stair) return front < 1 ? 0 : front < 3 ? 2 : front < 6 ? 5 : front < 9 ? 7 : front < 12 ? 10 : DAIS_H;
  return n >= 11 ? DAIS_H : (n + 1) / 2 * 2;
}
static void find_daises(int TWm, int tx0, int tx1, int ty0, int ty1, int base) {
  for (int ty = ty0; ty < ty1; ty++)
    for (int tx = tx0; tx < tx1; tx++) {
      if (tile_mat(tx, ty) != DIORAMA_TM_DAIS) continue;
      int e = tx;   // the last stepped tile of the run; its top (floor, a swirl, things on it) goes between
      for (int x = tx; x < tx1 && (kind[ty * TWm + x] == K_FLOOR || tile_mat(x, ty) == DIORAMA_TM_LOW || tile_mat(x, ty) == DIORAMA_TM_CARD); x++)
        if (tile_mat(x, ty) == DIORAMA_TM_DAIS) e = x;
      int x0 = tx * 8, x1 = e * 8 + 8, k = 0;
      bool down = cache.cut[tile_key(tx, ty)] == 1;
      bool frame = tx < e && tile_key(tx, ty) == tile_key(tx + 1, ty);   // (the same moulding twice)
      tx = e;
      while (k < daises && !(dais[k].x0 == x0 && dais[k].x1 == x1 && dais[k].z1 == ty * 8 && (down || dais[k].base == base))) k++;
      // (a card over the end of its front: 43's guillotine, 12-22, round 19. It ends there: the game draws
      // the floor in the frame's opening, and its steps' fronts were drawn over the card's own picture,
      // which is in the same place of foliage_rgba; round 20)
      for (int j = 0; k == daises && j < daises; j++)
        if (dais[j].x0 == x0 && dais[j].x1 > x1 && dais[j].z1 == ty * 8 && tile_mat(e + 1, ty) == DIORAMA_TM_CARD) {
          k = j;
          if (!dais[j].cut_x) dais[j].cut_x = (int16_t)x1, dais[j].cut_z = (int16_t)(ty * 8);
        }
      if (k < daises) dais[k].z1 = (int16_t)(ty * 8 + 8), dais[k].frame |= frame && !down;
      else if (daises < (int)(sizeof dais / sizeof dais[0])) dais[daises++] = (Dais){(int16_t)x0, (int16_t)x1, (int16_t)(ty * 8), (int16_t)(ty * 8 + 8), (int16_t)(down ? -DAIS_H : base), frame && !down, down, 0, 0};
    }
}
static void raise_daises(DioramaScene *v) {
  int W = v->w;
  daises = 0, v->sunk = 0;
  if (v->oblique || !cache.table) return;
  find_daises(W / 8, 0, W / 8, 0, v->h / 8, 0);
  for (int k = 0; k < daises; k++) {
    const Dais *d = &dais[k];
    if (d->x1 - d->x0 < 48 || (d->z1 - d->z0 < 24 && !d->down)) { dais[k--] = dais[--daises]; continue; }   // (not a whole one)
    // (a second one on its top)
    if (d->frame && !d->base) find_daises(W / 8, d->x0 / 8 + 2, d->x1 / 8 - 2, d->z0 / 8, d->z1 / 8 - 2, FRAME_H);
    for (int z = d->z0; z < d->z1; z++)
      for (int x = d->x0; x < d->x1; x++) {
        int h = dais_h(d, x, z);
        if (h < 0) continue;
        v->height[z * W + x] = (int16_t)(d->base + h + (tile_mat(x / 8, z / 8) == DIORAMA_TM_LOW ? LOW_H : 0));
        v->step[z * W + x] = h > dais_h(d, x, z + 1) ? d->down ? 4 : 3 : 0;   // (its front: dais_colours' rows; 4: 16 further up)
      }
    for (int c = 0; c < v->cards; c++)
      if (dais_h(d, v->card[c].x0, v->card[c].z - 1) >= 0) v->card[c].rise = (int16_t)(d->base + dais_h(d, v->card[c].x0, v->card[c].z - 1));
  }
  // (a stage: the floor and the cards in front of it)
  for (int k = 0; k < daises; k++) if (dais[k].down) v->sunk = -DAIS_H;
  for (int x = 0; x < W; x++) {
    int b = 0;
    for (int k = 0; k < daises; k++)
      if (dais[k].down && x >= dais[k].x0 && x < dais[k].x1 && dais[k].z1 > b) b = dais[k].z1;
    for (int z = b; b && z < v->h; z++)
      if (v->height[z * W + x] != DIORAMA_VOID) v->height[z * W + x] -= DAIS_H;
    for (int c = 0; c < v->cards && b; c++)
      if (v->card[c].x0 == x && v->card[c].z > b) v->card[c].rise -= DAIS_H;
  }
}

// a dais's steps in colour: each step's front (foliage_rgba, drawn over its foot as an upright wall's)
// and its tread
static void dais_colours(DioramaScene *v) {
  int W = v->w;
  for (int k = 0; k < daises; k++) {
    const Dais *d = &dais[k];
    for (int x = d->x0; x < d->x1; x++) {
      uint32_t col[32];   // the drawn column, from the front edge back
      uint32_t rail = 0;  // a flight's rail: a column of one colour (three rows of four), down its fronts too
      int side = imin(x - d->x0, d->x1 - 1 - x), n1 = imin(32, d->z1 - d->z0), base = d->base;
      for (int n = 0; n < n1; n++) col[n] = v->rgba[(d->z1 - 1 - n) * W + x] & 0xffffffu;
      // (each step's front took the darkest colour near it, the rails' too: black lines ran right across 4f's
      // flight and its olive edge was broken up, as if another lay over it; 12-22, round 21)
      for (int n = 0; n < imin(16, n1) && !rail && dais_stair(d, x, d->z1 - 1); n++) {
        int same = 0;
        for (int q = 0; q < imin(16, n1); q++) same += col[q] == col[n];
        if (same >= 12) rail = col[n] | 1u << 24;
      }
      for (int n = 0; n < n1; n++) {
        int z = d->z1 - 1 - n, i = z * W + x, h = dais_h(d, x, z), top = d->frame ? FRAME_H : DAIS_H;
        if (h < 0 || tile_mat(x / 8, z / 8) == DIORAMA_TM_LOW) continue;
        bool stair = dais_stair(d, x, z), front = stair || (d->down ? n == stage_n(x, z) && n < 14 : n <= side);
        int in = dais_h(d, x, z + 1), lo = in >= 0 ? in : z + 1 >= v->h ? 0 : v->height[i + W] > -4 ? v->height[i + W] - base : -4;
        if (h > 0 && h < top) v->rgba[i] = (v->rgba[i] & 0xffffffu) | (uint32_t)DIORAMA_MAT_STEP << 24;
        if (h <= lo && !front) continue;
        // (its side's end at a card: each line of the side down it, darker)
        if (d->cut_x && x >= d->cut_x) {
          for (int y = lo; y < h && z == d->cut_z - 1; y++)
            if (z - y - base >= 0) v->foliage_rgba[(z - y - base) * W + x] = ((col[n] >> 1) & 0x7f7f7fu) | 0xfe000000u;
          continue;
        }
        int s = n;   // the step's first row
        while (s > 0 && dais_h(d, x, d->z1 - s) == h) s--;
        int e = n;   // its last
        while (e + 1 < n1 && e < s + 7 && dais_h(d, x, d->z1 - 2 - e) == h) e++;
        if (n == s)
          // (a flight's: a row more at each end, a hairline of what is there showed along every edge)
          for (int y = lo - stair; y < h + stair; y++) {
            int r = z - y - base - (d->down ? 16 : 0);
            if (r < 0 || r >= v->h) continue;
            // a frame's front is its drawn rows from the foot up; a step's its darkest line
            uint32_t c = col[s];
            if (d->frame) c = col[imin(stair ? s + 3 : s + y - lo, n1 - 1)];   // (its stairs: a light line, a dithered one, grey, black)
            else
              for (int q = s; q <= imin(!stair && s == 1 ? 3 : s + 2, e + (s == 1) * 2); q++)
                if (lum8(col[q]) < lum8(c)) c = col[q];
            v->foliage_rgba[r * W + x] = (rail ? rail & 0xffffffu : c) | 0xfe000000u;
          }
        if (rail && stair) { v->rgba[i] = (rail & 0xffffffu) | (v->rgba[i] & 0xff000000u); continue; }
        if (!front || (h == top && n > s + 7)) continue;
        uint32_t c = col[n];
        if (d->frame && !stair) { if (n < 16) c = col[s + 4 + (n - s) % 4]; }
        else if (stair && d->frame) c = col[n < s + 2 ? s : imin(s + 2, n1 - 1)];
        else if (stair && n == s) c = col[imin(s + 1, n1 - 1)];
        else if (!stair && n <= 11) c = lum8(col[s]) > lum8(col[e]) || n == 11 ? col[n == 11 ? 12 : s] : col[e];
        v->rgba[i] = c | (v->rgba[i] & 0xff000000u);
      }
    }
  }
}

// how far a figure with its feet at (x, z) is on a flight of steps: 0 beside it, 1 on its middle step
static float steps_on(float x, float z) {
  float on = 0;
  for (int k = 0; k < nsteps; k++)
    on = fmaxf(on, fminf(1, fmaxf(0, 1.25f - fabsf(x - (steps_at[k].x + 8)) / 12)) * fminf(1, fmaxf(0, 1.25f - fabsf(z - (steps_at[k].z + 13)) / 12)));
  return on;
}

// how high a figure stands at (x, z) of a dais: its steps as one slope, so a walk up them is smooth
static float dais_rise(float x, float z) {
  float h = 0;
  for (int k = 0; k < daises; k++) {
    const Dais *d = &dais[k];
    if (z < d->z0 && !d->down) continue;
    float n = fminf(fminf(x - d->x0, d->x1 - x), d->z1 - z);
    if (d->down) return DAIS_H * (fmaxf(0, fminf((stage_n((int)x, (int)z) + 2) / 13.0f, 1)) - 1);
    h = fmaxf(h, d->base + (d->frame ? FRAME_H : DAIS_H) * fminf((n + 2) / 13, 1));
  }
  return fmaxf(h, 9 * steps_on(x, z));   // (onto a flight of steps from any side: up to its middle step)
}

// the pixels of a hedge's tiles the game drew as the ground beside it (build_heights, leaf_ground)
static uint8_t leaf_bare[DIORAMA_MAX_W * DIORAMA_MAX_H];
static uint8_t leaf_slit[DIORAMA_MAX_W * DIORAMA_MAX_H];   // (a line of it between two trees that touch: leaves after all, build_colours takes the leaf's colour beside it)

// The ground in a hedge's own tiles (the light between two rounded tops, a light column down the
// side of 23:18's hedges) is ground, not leaves: raised with them it stood as a thin white pole, a
// grey side and pale caps. Flooded in from the floor, only in the colour of the floor pixel it
// touches, the lightest of its palette (pix: each pixel's colour, bit 15 set on those). 12-22, round 20
static void leaf_ground(int W, int H, const uint16_t *pix) {
  static int stack[DIORAMA_MAX_W * DIORAMA_MAX_H];
  int TWm = W / 8, n = 0;
  memset(leaf_bare, 0, (size_t)W * H);
  memset(leaf_slit, 0, (size_t)W * H);
  if (!cache.table || room_tileset()) return;
  bool any = false;
  for (int t = 0; t < TWm * (H / 8) && !any; t++) any = kind[t] == K_LEAVES;
  if (!any) return;
  static uint8_t leaf_tile[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];
  for (int t = 0; t < TWm * (H / 8); t++) leaf_tile[t] = kind[t] == K_LEAVES && tile_mat(t % TWm, t / TWm) == DIORAMA_TM_LEAVES;
#define LEAF(X, Y) leaf_tile[((Y) / 8) * TWm + (X) / 8]
  static const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
  // (the floor beside a leaf only: the flood goes on into leaves alone)
  for (int t = 0; t < TWm * (H / 8); t++) {
    int tx = t % TWm, ty = t / TWm;
    if (kind[t] != K_FLOOR || !((tx > 0 && kind[t - 1] == K_LEAVES) || (tx < TWm - 1 && kind[t + 1] == K_LEAVES) || (ty > 0 && kind[t - TWm] == K_LEAVES) || (ty < H / 8 - 1 && kind[t + TWm] == K_LEAVES))) continue;
    for (int p = 0; p < 64; p++) {
      int i = (ty * 8 + p / 8) * W + tx * 8 + p % 8;
      if (pix[i] & 0x8000) stack[n++] = i;
    }
  }
  while (n) {
    int i = stack[--n], x = i % W, y = i / W;
    for (int q = 0; q < 4; q++) {
      int x2 = x + dx[q], y2 = y + dy[q], j = y2 * W + x2;
      if (x2 < 0 || y2 < 0 || x2 >= W || y2 >= H || leaf_bare[j] || pix[j] != pix[i] || !LEAF(x2, y2)) continue;
      leaf_bare[j] = 1, stack[n++] = j;
    }
  }
  // and the ground's specks in it (a tuft of grass all round in ground: a post at the hedge's side)
  static uint8_t seen[DIORAMA_MAX_W * DIORAMA_MAX_H];
  memset(seen, 0, (size_t)W * H);
  for (int i0 = 0; i0 < W * H; i0++) {
    if (i0 % 8 == 0) {   // (eight at a time where nothing starts: no leaves, or leaves over leaves)
      int x = i0 % W, y = i0 / W;
      if (!LEAF(x, y) || (y > 0 && LEAF(x, y - 1) && !memcmp(&leaf_bare[i0 - W], "\0\0\0\0\0\0\0", 8))) { i0 += 7; continue; }
    }
    if (seen[i0] || leaf_bare[i0] || !LEAF(i0 % W, i0 / W)) continue;
    // (a speck's first pixel has none of it over it; and one that comes to more than 24, or to a part of
    // one looked at already, is none: a wood was walked through whole, 12-23)
    if (i0 >= W && !leaf_bare[i0 - W] && LEAF(i0 % W, i0 / W - 1)) continue;
    int m = 0;
    bool whole = true;
    n = 1, stack[0] = i0, seen[i0] = 1;
    while (m < n && n <= 24 && whole) {
      int i = stack[m++], x = i % W, y = i / W;
      for (int q = 0; q < 4; q++) {
        int x2 = x + dx[q], y2 = y + dy[q], j = y2 * W + x2;
        if (x2 < 0 || y2 < 0 || x2 >= W || y2 >= H || seen[j] == 2) { whole = false; continue; }
        if (leaf_bare[j] || seen[j] || kind[(y2 / 8) * TWm + x2 / 8] == K_FLOOR) continue;
        if (!LEAF(x2, y2)) { whole = false; continue; }
        seen[j] = 1, stack[n++] = j;
      }
    }
    for (int k = 0; k < n; k++) seen[stack[k]] = 2;
    for (int k = 0; whole && n <= 24 && k < n; k++) leaf_bare[stack[k]] = 1;
  }
  // a light line a pixel or two wide down between two trees that touch is no ground one sees: it was a white
  // pole in the dark (floor 09; 12-23, round 23). Eight rows of it at least: the notches between crowns stay
  static uint8_t narrow[DIORAMA_MAX_W * DIORAMA_MAX_H];
  memset(narrow, 0, (size_t)W * H);
  static bool column[DIORAMA_MAX_W];
  memset(column, 0, sizeof column);
  bool trunks = false;   // (gate floors only, the forests 53 and 61-64 are approved as they are; hedges with trunks at their foot only, hedge_foot: in a leafy wall it is a light leaf)
  for (int t = 0; cache.bank == 0x28 && t < TWm * (H / 8) && !trunks; t++) trunks = kind[t] == K_LEAVES && tile_mat(t % TWm, t / TWm) == DIORAMA_TM_CARD;
  for (int i = 0; i < W * H && trunks; i++) {
    int x = i % W, y = i / W;
    if (x % 8 == 0 && kind[(y / 8) * TWm + x / 8] != K_LEAVES) { i += 7; continue; }
#define LIGHT(D) (leaf_bare[i + (D)] || (pix[i + (D)] & 0x8000))
#define INNER(D) (kind[(y / 8) * TWm + (x + (D)) / 8] == K_LEAVES && !LIGHT(D))
    if (!LIGHT(0) || x < 2 || x >= W - 2 || kind[(y / 8) * TWm + x / 8] != K_LEAVES) continue;
    if ((INNER(-1) && (INNER(1) || (LIGHT(1) && INNER(2)))) || (INNER(1) && LIGHT(-1) && INNER(-2))) narrow[i] = 1, column[x] = true;
#undef INNER
#undef LIGHT
  }
  for (int x = 0; x < W; x++)
    for (int y = 0; y < H && column[x]; y++) {
      int y1 = y;
      while (y1 < H && narrow[y1 * W + x]) y1++;
      for (int q = y; q < y1 && y1 - y >= 8; q++) leaf_bare[q * W + x] = 0, leaf_slit[q * W + x] = 1;
      y = y1;
    }
#undef LEAF
}

// A hedge drawn with trunks at its foot (23:18's: card tiles in leaves) hangs over them: its edge
// follows its round crowns (leaf_bare 2: cut away, the floor's picture there), and for HANG_IN pixels
// in from the open ground its underside is HANG_H up, dark behind. Solid to the ground it read as a
// block with a tree drawn on it (the user, 12-22, round 20)
enum { HANG_IN = 6, HANG_H = 10 };
// how far each hedge pixel is from the open ground, squared, HANG_IN * HANG_IN + 1 past HANG_IN: along the rows
// first, then across them (a gate floor's hedges are 40 screens' worth; 12-23, round 23)
static uint8_t hang_far[DIORAMA_MAX_W * DIORAMA_MAX_H];
static uint8_t near_open[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];   // the tiles with open ground in them or in a tile beside them
static void find_near_open(int W, int H, const uint8_t *open) {
  int TWm = W / 8, THm = H / 8;
  static uint8_t has[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];
  memset(has, 0, (size_t)(TWm * THm));
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x += 8) {
      uint64_t a, b;
      memcpy(&a, &open[y * W + x], 8), memcpy(&b, &leaf_bare[y * W + x], 8);
      if (a | b) has[(y / 8) * TWm + x / 8] = 1;
    }
  for (int t = 0; t < TWm * THm; t++) {
    near_open[t] = 0;
    for (int b = -1; b <= 1; b++)
      for (int a = -1; a <= 1; a++) {
        int x = t % TWm + a, y = t / TWm + b;
        if (x >= 0 && y >= 0 && x < TWm && y < THm) near_open[t] |= has[y * TWm + x];
      }
  }
}
static void hedge_far(int W, int H, const uint8_t *open) {
  static uint8_t run[DIORAMA_MAX_W * DIORAMA_MAX_H];
  enum { FAR = HANG_IN + 1 };
  for (int z = 0; z < H; z++) {
    for (int x = 0, d = FAR; x < W; x++) d = open[z * W + x] || leaf_bare[z * W + x] ? 0 : imin(d + 1, FAR), run[z * W + x] = (uint8_t)d;
    for (int x = W - 1, d = FAR; x >= 0; x--) d = imin(run[z * W + x], imin(d + 1, FAR)), run[z * W + x] = (uint8_t)d;
  }
  // (only leaves are asked for: hedge_hang, hedge_dusk_under)
  memset(hang_far, HANG_IN * HANG_IN + 1, (size_t)W * H);
  for (int z = 0; z < H; z++)
    for (int x = 0; x < W; x++) {
      int best = HANG_IN * HANG_IN + 1;
      if (x % 8 == 0 && (!near_open[(z / 8) * (W / 8) + x / 8] || kind[(z / 8) * (W / 8) + x / 8] != K_LEAVES)) { x += 7; continue; }
      for (int b = z < HANG_IN ? -z : -HANG_IN; b <= HANG_IN && z + b < H; b++) {
        int d = run[(z + b) * W + x];
        if (d < FAR) best = imin(best, b * b + d * d);
      }
      hang_far[z * W + x] = (uint8_t)best;
    }
}
static bool hedge_foot(const DioramaScene *v, int tx, int ty) { return kind[ty * (v->w / 8) + tx] == K_LEAVES && tile_mat(tx, ty) == DIORAMA_TM_CARD; }
static void hedge_hang(DioramaScene *v) {
  int W = v->w, H = v->h, TWm = W / 8, THm = H / 8;
  v->hangs = false;
  memset(v->hang, 0, sizeof v->hang);
  if (!cache.table || room_tileset()) return;
  for (int t = 0; t < TWm * THm && !v->hangs; t++) v->hangs = hedge_foot(v, t % TWm, t / TWm);
  if (!v->hangs) return;
  static uint8_t open[DIORAMA_MAX_W * DIORAMA_MAX_H];
  for (int i = 0; i < W * H; i += 8) {
    if (kind[(i / W / 8) * TWm + i % W / 8] == K_FLOOR) memset(&open[i], 1, 8);
    else memcpy(&open[i], &leaf_bare[i], 8);
  }
  find_near_open(W, H, open);
  int round[16];
  for (int q = 0; q < 16; q++) round[q] = (int)((8.4f - sqrtf(64 - (q + 0.5f - 8) * (q + 0.5f - 8))) * 1024);
  for (int z = 0; z < H; z++)
    for (int x = 0; x < W; x++) {
      if (x % 8 == 0 && (!near_open[(z / 8) * TWm + x / 8] || kind[(z / 8) * TWm + x / 8] != K_LEAVES)) { x += 7; continue; }
      if (open[z * W + x]) continue;
      // (a crown is a block wide; down a hedge's side they overlap, the widest row the 12th)
      int front = round[x % 16] >> 10, side = round[(z + 4) % 16] >> 11;
      bool cut = false;
      for (int k = 1; k <= front && !cut && hedge_foot(v, x / 8, z / 8); k++) cut = z + k < H && open[(z + k) * W + x];
      for (int k = 1; k <= side && !cut; k++) cut = (x + k < W && open[z * W + x + k]) || (x >= k && open[z * W + x - k]);
      if (cut) leaf_bare[z * W + x] = 2;
    }
  find_near_open(W, H, open);
  hedge_far(W, H, open);
  for (int i = 0; i < W * H; i++)
    if (hang_far[i] <= HANG_IN * HANG_IN && !leaf_bare[i]) v->hang[i] = HANG_H;   // (leaves only: hedge_far)
}

// A gate floor's walls (materials.txt gate=, tilesets 28:XX; 12-23, round 23). All sixteen are drawn with
// the same 16 x 16 blocks by the same tile numbers: a wall's first row, its front (a block high, the
// row at its foot) and what is between. The front lay on the wall's lid and came again upside down on
// its side. Read as the picture's projection (a point y high on row z shows row z - y): the wall is 16
// high, its front the bottom block standing up, its lid the rows a block further up, and the first
// row's own ground is open behind it, where the wall is seen over it (so it never hides who walks
// there; the game doesn't let one step on it). Columns and mountains are single things in rows
// (DioramaScene.heap), not a box with their tops painted on its lid.
enum { GATE_FACE = 1, GATE_TOP = 1, GATE_MID, GATE_FRONT };
static uint8_t gate_part[(DIORAMA_MAX_H / 16) * (DIORAMA_MAX_W / 16)];
static uint32_t gate_ground[256], gate_pic[64][256];   // (and each block's picture as the map has it)
static bool gate_ground_ok;
static int gate_form(void) {
  for (size_t k = 0; cache.table && cache.bank && k < sizeof diorama_gate_tilesets / sizeof diorama_gate_tilesets[0]; k++)
    if (diorama_gate_tilesets[k][0] == cache.bank && diorama_gate_tilesets[k][1] == cache.entry) return diorama_gate_tilesets[k][2];
  return 0;
}
static int gate_part_of(int bx, int by) {
  switch (tile_key(bx * 2, by * 2)) {
  case 0x00: case 0x02: case 0x04: case 0x0c: return GATE_TOP;
  case 0x06: case 0x08: case 0x0a: case 0x20: return GATE_FRONT;
  case 0x0e: case 0x24: case 0x28: case 0x2c: return GATE_MID;
  }
  return 0;
}
// The block whose picture a wall's lid shows (GATE_FACE): one with edge lines where the blocks beside and behind
// it aren't raised, by the wall as it stands. (The block a row up in the picture: its edge line went on into the
// wall where that is wider a row further down, 07; round 23)
static int gate_first[64];   // (the first block of each number, -1 none)
static int gate_lid(int i, int BW) {
  static const uint8_t want[2][4] = {{0x24, 0x28, 0x2c, 0x0e}, {0x00, 0x02, 0x04, 0x0c}};   // (left, middle, right, both)
#define UP(I) (gate_part[I] == GATE_MID || gate_part[I] == GATE_FRONT)
  bool back = i >= BW && !UP(i - BW), l = i % BW && !UP(i - 1), r = i % BW + 1 < BW && !UP(i + 1);
#undef UP
  int k = gate_first[want[back][l && r ? 3 : l ? 0 : r ? 2 : 1]];
  return k >= 0 ? k : i;
}
static void gate_walls(DioramaScene *v) {
  int W = v->w, BW = W / 16, BH = v->h / 16, form = gate_form(), front = -1;
  v->heaps = 0;
  memset(gate_part, 0, sizeof gate_part);
  if (!form) return;
  memset(gate_first, 0xff, sizeof gate_first);
  for (int i = 0; i < BW * BH; i++) {
    int key = tile_key(i % BW * 2, i / BW * 2);
    if (key >= 0 && key < 64 && gate_first[key] < 0) gate_first[key] = i;
    gate_part[i] = (uint8_t)gate_part_of(i % BW, i / BW);
    if (gate_part[i] == GATE_FRONT && (front < 0 || tile_key(front % BW * 2, front / BW * 2) != 0x08)) front = i;
  }
  // (a floor's screens are made one by one: a wall's first row, or its middle, can end at the next screen's open
  // ground with no front under it. The first row alone was open floor nobody could step on: it is a low wall in its
  // own block, half as high, so it doesn't hide who walks behind it; the middle gets a front; 12-23, round 23)
  static uint8_t low[sizeof gate_part];
  for (int i = 0; i < BW * BH; i++) {
    bool ends = i + BW < BW * BH && !gate_part[i + BW] && cache.s[((i / BW + 1) * 2 / TH) * 4 + i % BW * 2 / TW].ok;
    low[i] = ends && gate_part[i] == GATE_TOP;
    if (ends && gate_part[i] && form != DIORAMA_HEAP_PEAK && (low[i] || form == GATE_FACE)) gate_part[i] = GATE_FRONT;
  }
  for (int i = 0; i < BW * BH; i++) {
    int bx = i % BW * 16, bz = i / BW * 16, part = gate_part[i], up = i >= BW && gate_part[i - BW] ? 16 : 0;
    if (!part) continue;
    if (form != GATE_FACE) {
      for (int y = bz; y < bz + 16; y++) memset(&v->height[y * W + bx], 0, 16 * sizeof v->height[0]);
      // (as the walls: open behind the columns; in the map's last row the columns stand past its edge)
      bool last = form == DIORAMA_HEAP_DRUM && part == GATE_TOP && i + BW >= BW * BH;
      if (form == DIORAMA_HEAP_DRUM && part == GATE_TOP && !last) continue;
      // (none so far from any floor that it is never in the picture)
      bool near = false;
      for (int b = i / BW - 11; b <= i / BW + 11 && !near; b++)
        for (int a = i % BW - 13; a <= i % BW + 13 && !near; a++) near = a >= 0 && b >= 0 && a < BW && b < BH && !gate_part[b * BW + a];
      if (!near || v->heaps == DIORAMA_HEAPS_MAX) continue;
      int k = v->heaps++;
      v->heap[k].form = (uint8_t)form, v->heap[k].x = (int16_t)bx, v->heap[k].z = (int16_t)bz;
      v->heap[k].tx = (int16_t)bx, v->heap[k].tz = (int16_t)(bz - (low[i] ? 0 : up)), v->heap[k].tall = low[i];
      if (form == DIORAMA_HEAP_PEAK) {
        // (inside a range its picture is one of the front's, where each peak is drawn whole; and the further
        // in, the higher: never so near a path that one would hide it)
        static const uint8_t whole[4] = {0x08, 0x06, 0x08, 0x08};
        int key = tile_key(i % BW * 2, i / BW * 2), far = 1;
        if (key == 0x28 || key == 0x0e) key = whole[(i % BW * 7 + i / BW * 13) & 3];
        v->heap[k].tz = (int16_t)bz, v->heap[k].kind = (uint8_t)key;
        if (key != tile_key(i % BW * 2, i / BW * 2)) {
          int at = -1;
          for (int j = 0; j < BW * BH && at < 0; j++) if (tile_key(j % BW * 2, j / BW * 2) == key && cache.s[(j / BW * 2 / TH) * 4 + j % BW * 2 / TW].ok) at = j;
          if (at >= 0) v->heap[k].tx = (int16_t)(at % BW * 16), v->heap[k].tz = (int16_t)(at / BW * 16);
        }
        for (; far < 4; far++) {
          bool open = false;
          for (int b = i / BW - far; b <= i / BW + far && !open; b++)
            for (int a = i % BW - far; a <= i % BW + far && !open; a++) open = a >= 0 && b >= 0 && a < BW && b < BH && !gate_part[b * BW + a];
          if (open) break;
        }
        v->heap[k].tall = (uint8_t)(far - 1);
      }
      bool own = front < 0 || (part == GATE_FRONT && !low[i]);
      v->heap[k].fx = (int16_t)(own ? bx : front % BW * 16), v->heap[k].fz = (int16_t)(own ? bz : front / BW * 16);
#define SAME(I, OK) (!(OK) || gate_part[I] > GATE_TOP)
      v->heap[k].inner = SAME(i + BW, i + BW < BW * BH) && SAME(i - 1, i % BW) && SAME(i + 1, i % BW + 1 < BW);
#undef SAME
      if (last) v->heap[k].z = (int16_t)(bz + 16), v->heap[k].tz = (int16_t)bz, v->heap[k].inner = false;
      else if (form == DIORAMA_HEAP_DRUM && part == GATE_MID && i + BW >= BW * BH && v->heaps < DIORAMA_HEAPS_MAX)
        v->heap[k + 1] = v->heap[k], v->heaps++, v->heap[k + 1].z = (int16_t)(bz + 16), v->heap[k + 1].tz = (int16_t)bz, v->heap[k + 1].inner = false;
      if (form == DIORAMA_HEAP_PEAK) v->heap[k].inner = i % BW + 1 < BW && gate_part[i + 1];   // (room for a third one, at its right)
      continue;
    }
    // (a flat lid: sunk where its picture is dark, the edges were toothed and 07's rim a dashed line)
    for (int y = 0; y < 16; y++)
      for (int x = 0; x < 16; x++) v->height[(bz + y) * W + bx + x] = (int16_t)(part == GATE_TOP ? 0 : low[i] ? 8 : 16);
    for (int q = 0; q < 4; q++) {
      int t = (bz / 8 + q / 2) * (W / 8) + bx / 8 + q % 2;
      if (part == GATE_TOP) kind[t] = K_FLOOR;
      else v->side[0][t] = v->side[1][t] = front >= 0;
    }
    if (part == GATE_FRONT) memset(&v->step[(bz + 15) * W + bx], 3, 16);
  }
  if (form == GATE_FACE && front >= 0) {
    v->side_pats = 1;
    v->side_pat[0].x = (int16_t)(front % BW * 16), v->side_pat[0].z = (int16_t)(front / BW * 16 + 16);
    v->side_pat[0].w = v->side_pat[0].h = 16, v->side_pat[0].facade = true;
  }
}

// its colours (from build_colours, the map's own just laid): the fronts and the things' pictures to
// foliage_rgba, the lids a block further down, floor where the ground is open now
static void gate_colours(DioramaScene *v) {
  int W = v->w, BW = W / 16, BH = v->h / 16, form = gate_form();
  gate_ground_ok = false;
  v->glow = 1, v->crowded = false;
  if (!form) return;
  memset(v->foliage_rgba, 0, sizeof v->foliage_rgba[0] * (size_t)W * v->h);
  for (int i = 0; i < BW * BH && !gate_ground_ok; i++)
    if (tile_key(i % BW * 2, i / BW * 2) == 0x30) {
      gate_ground_ok = true;
      for (int p = 0; p < 256; p++) gate_ground[p] = v->rgba[(i / BW * 16 + p / 16) * W + i % BW * 16 + p % 16];
    }
  // a mountain's foot: the light blue it is drawn on (0f: on the sand itself) and the palette's darker blue
  uint32_t gate_foot = 0, gate_deep = 0x302018u;
  for (int i = 0; i < BW * BH && form == DIORAMA_HEAP_PEAK; i++) {
    if (tile_key(i % BW * 2, i / BW * 2) != 0x02) continue;
    uint32_t first = v->rgba[(i / BW * 16) * W + i % BW * 16] & 0xffffffu, dark = 0;
    for (int p = 0; p < 256; p++) {
      uint32_t c = v->rgba[(i / BW * 16 + p / 16) * W + i % BW * 16 + p % 16] & 0xffffffu;
      if ((c >> 16 & 255) > (c & 255) + 40 && (!dark || lum8(c) < lum8(dark))) dark = c;
    }
    if (dark) gate_deep = (dark >> 1 & 0x7f7f7fu) + (dark >> 3 & 0x1f1f1fu);
    if ((first >> 16 & 255) > (first & 255) + 40) gate_foot = first;
    else v->glow = 0.4f;   // (0f, all bright sand: the glow washed the figures out)
    break;
  }
  for (int k = 0; k < 64 && form == GATE_FACE; k++)   // (before any is laid elsewhere)
    for (int p = 0; p < 256 && gate_first[k] >= 0; p++) gate_pic[k][p] = v->rgba[(gate_first[k] / BW * 16 + p / 16) * W + gate_first[k] % BW * 16 + p % 16];
  for (int i = BW * BH - 1; i >= 0; i--) {
    int part = gate_part[i], bx = i % BW * 16, bz = i / BW * 16;
    if (!part) continue;
    int lid = form == GATE_FACE ? gate_lid(i, BW) : i, lkey = tile_key(lid % BW * 2, lid / BW * 2);
    // a mountain's picture without the air over it: the palette's lightest blue, or the ground's own colour
    // (0f), from an edge with no other mountain beyond it
    bool air[256] = {false};
    if (form == DIORAMA_HEAP_PEAK) {
      int stack[256], n = 0;
      uint32_t c[256], light = 0;
      for (int p = 0; p < 256; p++) {
        c[p] = v->rgba[(bz + p / 16) * W + bx + p % 16] & 0xffffffu;
        if ((c[p] >> 16 & 255) > (c[p] & 255) + 40 && lum8(c[p]) > lum8(light)) light = c[p];
      }
#define AIR(P) (!air[P] && (c[P] == light || (gate_ground_ok && c[P] == (gate_ground[0] & 0xffffffu))))
      for (int p = 0; p < 256; p++) {
        bool open = (part == GATE_TOP && p < 16) || (p % 16 == 0 && bx > 0 && !gate_part[i - 1]) || (p % 16 == 15 && bx + 16 < W && !gate_part[i + 1]);
        if (open && AIR(p)) air[p] = true, stack[n++] = p;
      }
      while (n) {
        int p = stack[--n], x = p % 16, y = p / 16;
        const int nb[4] = {x > 0 ? p - 1 : -1, x < 15 ? p + 1 : -1, y > 0 ? p - 16 : -1, y < 15 ? p + 16 : -1};
        for (int k = 0; k < 4; k++)
          if (nb[k] >= 0 && AIR(nb[k])) air[nb[k]] = true, stack[n++] = nb[k];
      }
#undef AIR
      // (and the specks in it)
      for (int p = 0; p < 256; p++) {
        int x = p % 16, y = p / 16, all = 0;
        for (int b = -1; b <= 1; b++)
          for (int a = -1; a <= 1; a++) all += x + a < 0 || x + a > 15 || y + b < 0 || y + b > 15 || air[(y + b) * 16 + x + a];
        if (!air[p] && all >= 7) air[p] = true;
      }
    }
    bool side[4] = {i % BW > 0 && !gate_part[i - 1], i % BW < BW - 1 && !gate_part[i + 1], i >= BW && !gate_part[i - BW], i + BW < BW * BH && !gate_part[i + BW]};
    bool corner[4];
    for (int q = 0; q < 4; q++) {
      int a = i % BW + (q & 1 ? 1 : -1), b = i / BW + (q & 2 ? 1 : -1);
      corner[q] = a >= 0 && b >= 0 && a < BW && b < BH && !gate_part[b * BW + a];
    }
    for (int p = 0; p < 256; p++) {
      int d = (bz + p / 16) * W + bx + p % 16;
      uint32_t c = v->rgba[d];
      if (form != GATE_FACE) {
        // the ground between columns or peaks: the floor's own at their edge (a mountain's the light blue
        // drawn there), dark further in
        int in = 16, x = p % 16, y = p / 16;
        if (side[0]) in = imin(in, x);
        if (side[1]) in = imin(in, 15 - x);
        if (side[2]) in = imin(in, y);
        if (side[3]) in = imin(in, 15 - y);
        // (and by a corner: a whole dark block stood in a range's inner corners, 08; 12-23)
        for (int q = 0; q < 4 && form != DIORAMA_HEAP_PEAK; q++) if (corner[q]) in = imin(in, 15 - imin(q & 1 ? x : 15 - x, q & 2 ? y : 15 - y));
        float t = in >= 10 ? 1 : in <= 1 ? 0 : (in - 1) / 9.0f;
        uint32_t edge = form == DIORAMA_HEAP_PEAK && gate_foot ? gate_foot : gate_ground_ok ? gate_ground[p] : c, deep = form == DIORAMA_HEAP_PEAK ? gate_deep : 0x141c1cu, out = 0;
        for (int q = 0; q < 24; q += 8) out |= (uint32_t)((float)(edge >> q & 255) * (1 - t) + (float)(deep >> q & 255) * t + 0.5f) << q;
        v->foliage_rgba[d] = air[p] ? 0 : (c & 0xffffffu) | 0xfe000000u;
        v->rgba[d] = out | (uint32_t)DIORAMA_MAT_PLAIN << 24;
        continue;
      }
      if (part == GATE_FRONT) {
        int own = gate_part_of(i % BW, i / BW);   // (a front of its own, or the plain one)
        v->foliage_rgba[d] = ((own != GATE_FRONT && gate_first[0x08] >= 0 ? gate_pic[0x08][p] : c) & 0xffffffu) | 0xfe000000u;
      }
      if (part == GATE_TOP) v->rgba[d] = gate_ground_ok ? gate_ground[p] : c;
      else v->rgba[d] = lkey >= 0 && lkey < 64 ? gate_pic[lkey][p] : c;
    }
  }
}

static void build_heights(DioramaScene *v, GB *gb, uint8_t lcdc) {
  int W = v->w, H = v->h, TWm = W / 8, THm = H / 8, far_k = far_of();
  v->far_w = far_k < 0 ? 0 : diorama_far[far_k].w * 8;
  if (far_k >= 0) v->far_h = diorama_far[far_k].h * 8, v->far_top = diorama_far[far_k].top * 8, v->far_loop = diorama_far[far_k].loop * 8;
  static uint8_t px[64];
  static int8_t relief[DIORAMA_MAX_W * DIORAMA_MAX_H];
  static int sum[(DIORAMA_MAX_H / 8) * (DIORAMA_MAX_W / 8)][3];
  static uint8_t dark[DIORAMA_MAX_W * DIORAMA_MAX_H];     // the darker pixels of their tile: mortar, gaps between leaves
  static uint8_t wood[DIORAMA_MAX_W * DIORAMA_MAX_H];     // the pixels in one of their palette's two lightest colours
  static uint16_t pix[DIORAMA_MAX_W * DIORAMA_MAX_H];     // its colour, bit 15 the lightest of its palette (leaf_ground)
  memset(pix, 0, sizeof pix[0] * (size_t)W * H);
  memset(relief, 0, (size_t)W * H);
  memset(dark, 0, (size_t)W * H);
  memset(wood, 0, (size_t)W * H);
  // the open sky's colour: a plain sky tile's, by its palette
  memset(airy, 0, (size_t)W * H);
  int8_t sky_of[8];
  int sky_px = -1;   // (airy 2: the same colour number in another palette)
  memset(sky_of, -1, sizeof sky_of);
  for (int i = 0; i < TWm * THm && cache.table; i++) {
    const Screen *s = &cache.s[(i / TWm / TH) * 4 + i % TWm / TW];
    if (!s->ok || tile_mat(i % TWm, i / TWm) != DIORAMA_TM_SKY) continue;
    uint8_t t = s->tile[i / TWm % TH][i % TWm % TW], a = s->attr[i / TWm % TH][i % TWm % TW];
    if (sky_of[a & 7] >= 0) continue;
    tile_pixels(gb, lcdc, t, (a >> 3) & 1, px);
    bool plain = true;
    for (int q = 1; q < 64; q++) plain &= px[q] == px[0];
    if (plain) sky_of[a & 7] = (int8_t)px[0], sky_px = px[0];
  }
  // each tile's colour (5-bit channels times 64) and its darker pixels
  for (int ty = 0; ty < THm; ty++)
    for (int tx = 0; tx < TWm; tx++) {
      const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
      int *c = sum[ty * TWm + tx];
      c[0] = c[1] = c[2] = 0;
      if (!s->ok) continue;
      uint8_t t = s->tile[ty % TH][tx % TW], a = s->attr[ty % TH][tx % TW];
      tile_pixels(gb, lcdc, t, (a >> 3) & 1, px);
      const uint16_t *pal = &s->pal[(a & 7) * 4];
      int L = 0;
      for (int i = 0; i < 64; i++) {
        int r, g, b;
        raw_rgb(pal[px[i]], &r, &g, &b);
        c[0] += r, c[1] += g, c[2] += b, L += lum5(pal[px[i]]);
      }
      L /= 64;
      for (int i = 0; i < 64; i++) {
        if (sky_px >= 0 && px[i] == sky_px) airy[(ty * 8 + i / 8) * W + tx * 8 + i % 8] = sky_of[a & 7] >= 0 ? 1 : 2;
        pixno[(ty * 8 + i / 8) * W + tx * 8 + i % 8] = px[i];
        if (lum5(pal[px[i]]) * 10 < L * 7) dark[(ty * 8 + i / 8) * W + tx * 8 + i % 8] = 1;
        int brighter = 0;
        for (int q = 0; q < 4; q++) brighter += lum5(pal[q]) > lum5(pal[px[i]]);
        if (brighter < 2) wood[(ty * 8 + i / 8) * W + tx * 8 + i % 8] = 1;
        pix[(ty * 8 + i / 8) * W + tx * 8 + i % 8] = (uint16_t)((pal[px[i]] & 0x7fff) | (brighter ? 0 : 0x8000));
      }
    }
  // The kind of each 16 x 16 block, as the game decides it: the player tests a block's centre,
  // which lies in its lower-right tile, so that tile alone says whether the block is solid. What
  // kind of solid comes from the material table (materials.h: all four tiles water is water, some
  // a shore, two leaves a tree), or for a tileset not in it from the colours of all four tiles.
#define WET(i) (cache.table ? tile_mat((i) % TWm, (i) / TWm) == DIORAMA_TM_WATER : watery(sum[i]))
  for (int by = 0; by < THm / 2; by++)
    for (int bx = 0; bx < TWm / 2; bx++) {
      int tx = bx * 2 + 1, ty = by * 2 + 1;
      const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
      uint8_t k;
      if (!s->ok) k = K_VOID;
      // (a room's door the game lets one walk into, its picture and the wall over it labelled inset, is
      // in the wall: 40's three gates lay on the floor; 12-22, round 20)
      else if (s->tile[ty % TH][tx % TW] >= cache.threshold) k = block_mats(bx, by, DIORAMA_TM_INSET) == 4 && room_tileset() ? K_WALL : K_FLOOR;
      else {
        int R = 0, G = 0, B = 0;
        for (int q = 0; q < 4; q++) {
          const int *c = sum[(by * 2 + q / 2) * TWm + bx * 2 + q % 2];
          R += c[0], G += c[1], B += c[2];
        }
        R /= 4, G /= 4, B /= 4;
        // (all four flat: a picture on the floor the player may not cross, 4f's ring of runes)
        if (cache.table) k = block_mats(bx, by, DIORAMA_TM_SKY) == 4 ? K_SKY : block_mats(bx, by, DIORAMA_TM_WATER) == 4 ? K_WATER
                           : block_mats(bx, by, DIORAMA_TM_LEAVES) >= 2 ? K_LEAVES : block_mats(bx, by, DIORAMA_TM_FLAT) == 4 || (block_mats(bx, by, DIORAMA_TM_DAIS) && block_mats(bx, by, DIORAMA_TM_DAIS) + block_mats(bx, by, DIORAMA_TM_FLAT) == 4) ? K_FLOOR : K_WALL;
        else if (watery((const int[3]){R, G, B})) k = K_WATER;
        else if (G > R + 2 * 64 && G > B + 2 * 64) k = K_LEAVES;
        else k = K_WALL;
      }
      for (int q = 0; q < 4; q++) kind[(by * 2 + q / 2) * TWm + bx * 2 + q % 2] = k;
      // a solid block that is part water (a shore: a bank over the water, as the game draws it
      // from above): its water tiles are water, the rest a bank down to it, not a wall
      if (k == K_WALL) {
        int wet = 0;
        for (int q = 0; q < 4; q++) wet += WET((by * 2 + q / 2) * TWm + bx * 2 + q % 2);
        if (wet > 0 && wet < 4) {
          for (int q = 0; q < 4; q++) {
            int i = (by * 2 + q / 2) * TWm + bx * 2 + q % 2;
            kind[i] = WET(i) ? K_WATER : K_BANK;
          }
          continue;
        }
      }
      // a solid block at the edge of the open air (the farm island's rim): its sky tiles fall away,
      // the rest ground at the edge
      if ((k == K_WALL || k == K_LEAVES) && cache.table) {
        int sky = block_mats(bx, by, DIORAMA_TM_SKY);
        if (sky > 0 && sky < 4) {
          for (int q = 0; q < 4; q++) {
            int tx2 = bx * 2 + q % 2, ty2 = by * 2 + q / 2, i = ty2 * TWm + tx2;
            if (tile_mat(tx2, ty2) == DIORAMA_TM_SKY) kind[i] = K_SKY;
          }
        }
      }
      if (k == K_WALL || k == K_LEAVES)
        for (int y = by * 16; y < by * 16 + 16; y++)
          for (int x = bx * 16; x < bx * 16 + 16; x++)
            if (dark[y * W + x]) relief[y * W + x] = (int8_t)(k == K_LEAVES ? -2 : -1);
    }
#undef WET
  // a block solid because its lower-right tile is a small thing stood up (a card: 3b's crowd, a
  // brazier half a block down): its floor tiles are floor, not a wall's top behind the thing
  for (int by = 0; cache.table && by < THm / 2; by++)
    for (int bx = 0; bx < TWm / 2; bx++) {
      int tx = bx * 2 + 1, ty = by * 2 + 1;
      if (kind[ty * TWm + tx] != K_WALL || tile_mat(tx, ty) != DIORAMA_TM_CARD) continue;
      for (int q = 0; q < 3; q++) {
        int tx2 = bx * 2 + q % 2, ty2 = by * 2 + q / 2;
        const Screen *s = &cache.s[(ty2 / TH) * 4 + tx2 / TW];
        if (s->ok && tile_mat(tx2, ty2) != DIORAMA_TM_CARD && s->tile[ty2 % TH][tx2 % TW] >= cache.threshold) kind[ty2 * TWm + tx2] = K_FLOOR;
      }
    }
  // walkable bushes: with the material table a floor block with two bush tiles or more; without it
  // a floor block all leaf green and leafy, standing among other ground (a leafy field, green all
  // round, stays flat). They stand up as cards you walk through (splice_bushes)
  v->foliage = 0;
  if (cache.table) {
    for (int by = 0; by < THm / 2; by++)
      for (int bx = 0; bx < TWm / 2; bx++) {
        if (kind[(by * 2 + 1) * TWm + bx * 2 + 1] != K_FLOOR || block_mats(bx, by, DIORAMA_TM_BUSH) < 2) continue;
        for (int q = 0; q < 4; q++) kind[(by * 2 + q / 2) * TWm + bx * 2 + q % 2] = K_BUSH;
        if (v->foliage < DIORAMA_FOLIAGE_MAX)
          v->foliage_at[v->foliage].x = (int16_t)(bx * 16), v->foliage_at[v->foliage].z = (int16_t)(by * 16), v->foliage++;
      }
  } else {
    int BW = TWm / 2, BH = THm / 2;
    static uint8_t green[(DIORAMA_MAX_H / 16) * (DIORAMA_MAX_W / 16)];
    for (int by = 0; by < BH; by++)
      for (int bx = 0; bx < BW; bx++) {
        bool g = kind[(by * 2) * TWm + bx * 2] == K_FLOOR;
        for (int q = 0; q < 4 && g; q++) g = bushy(sum[(by * 2 + q / 2) * TWm + bx * 2 + q % 2]);
        // and leafy: a clump's picture is mostly its dark outline and the gaps between its leaves
        // (114 to 123 of 256 pixels on the levels seen); grass is bright with a few specks (36). A
        // strip of grass one or two blocks wide (islands on a water floor) would pass the
        // neighbour test below
        int nd = 0;
        for (int y = by * 16; y < by * 16 + 16 && g; y++)
          for (int x = bx * 16; x < bx * 16 + 16; x++) nd += dark[y * W + x];
        green[by * BW + bx] = g && nd >= 64;
      }
    // a bush is a green block with fewer than 5 green blocks round it; then any green block drawn
    // with the same tiles as one of those is a bush too (one in the middle of a thick clump)
    static uint8_t bush[(DIORAMA_MAX_H / 16) * (DIORAMA_MAX_W / 16)];
    uint64_t sigs[32];
    int nsigs = 0;
    for (int pass = 0; pass < 2; pass++)
      for (int by = 0; by < BH; by++)
        for (int bx = 0; bx < BW; bx++) {
          if (!pass) bush[by * BW + bx] = 0;
          if (!green[by * BW + bx] || bush[by * BW + bx]) continue;
          uint64_t sig = block_tiles(bx, by);
          if (pass) {
            for (int k = 0; k < nsigs && !bush[by * BW + bx]; k++) bush[by * BW + bx] = sigs[k] == sig;
            continue;
          }
          int n = 0;
          for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
              int x = bx + dx, y = by + dy;
              if ((dx || dy) && x >= 0 && y >= 0 && x < BW && y < BH && green[y * BW + x]) n++;
            }
          if (n >= 5) continue;
          bush[by * BW + bx] = 1;
          int k = 0;
          while (k < nsigs && sigs[k] != sig) k++;
          if (k == nsigs && nsigs < 32) sigs[nsigs++] = sig;
        }
    for (int by = 0; by < BH; by++)
      for (int bx = 0; bx < BW; bx++) {
        if (!bush[by * BW + bx]) continue;
        for (int q = 0; q < 4; q++) {
          int i = (by * 2 + q / 2) * TWm + bx * 2 + q % 2;
          kind[i] = K_BUSH;
        }
        if (v->foliage < DIORAMA_FOLIAGE_MAX)
          v->foliage_at[v->foliage].x = (int16_t)(bx * 16), v->foliage_at[v->foliage].z = (int16_t)(by * 16), v->foliage++;
      }
  }
  // furniture fronts: in a row, a solid post with no solid beside it, two to four walkable blocks
  // drawn unlike the ground in front of them, another lone post, solid all along the row behind
  // and walkable in front of the posts. The game draws such a table's front in that row (the
  // player steps onto it to stand at the table); it becomes the front face of the row behind.
  v->fronts = 0;
  {
    int BW = TWm / 2, BH = THm / 2;
#define BK(bx, by) kind[((by) * 2) * TWm + (bx) * 2]
    for (int by = 1; by + 1 < BH; by++)
      for (int x0 = 0; x0 < BW; x0++) {
        if (!front_post(TWm, BW, x0, by)) continue;
        int x1 = x0 + 1;
        while (x1 < BW && x1 <= x0 + 5 && BK(x1, by) == K_FLOOR && BK(x1, by - 1) == K_WALL &&
               BK(x1, by + 1) == K_FLOOR && block_unlike(sum, TWm, x1, by, x1, by + 1))
          x1++;
        if (x1 < x0 + 3 || x1 >= BW || !front_post(TWm, BW, x1, by)) continue;   // two walkable or more (a door is one)
        // the table behind stands free (a doorway's wall goes on to the sides)
        if ((x0 > 0 && BK(x0 - 1, by - 1) == K_WALL) || (x1 + 1 < BW && BK(x1 + 1, by - 1) == K_WALL)) continue;
        if (v->fronts < 16) {
          v->front[v->fronts].x0 = (int16_t)(x0 * 16), v->front[v->fronts].x1 = (int16_t)(x1 * 16 + 16);
          v->front[v->fronts].z = (int16_t)(by * 16), v->front[v->fronts].out = false;
          v->fronts++;
          for (int bx = x0; bx <= x1; bx++)
            for (int q = 0; q < 4; q++) kind[(by * 2 + q / 2) * TWm + bx * 2 + q % 2] = K_FLOOR;
        }
        x0 = x1;
      }
#undef BK
  }
  // a mossy wall (leaves) right behind tall furniture goes on behind it, up to under its lid
  // (shape_heights, build_colours): 18's wall ended a bookcase's height behind the bookcases, a strip
  // of floor and a black hole there, 12-22, round 19
  memset(moss_from, 0, sizeof moss_from);
  for (int tx = 0; cache.table && room_tileset() && tx < TWm; tx++)
    for (int t0 = 1; t0 < THm; t0++) {
      if (tile_mat(tx, t0) != DIORAMA_TM_STAND || tile_mat(tx, t0 - 1) != DIORAMA_TM_LEAVES || kind[(t0 - 1) * TWm + tx] != K_LEAVES) continue;
      int t1 = t0;
      while (t1 + 1 < THm && tile_mat(tx, t1 + 1) == DIORAMA_TM_STAND && tile_key(tx, t1 + 1) != tile_key(tx, t0)) t1++;
      for (int t = t0; t < t1; t++) kind[t * TWm + tx] = K_LEAVES, moss_from[t * TWm + tx] = (uint8_t)(t0 - 1);
    }
  leaf_ground(W, H, pix);
  hedge_hang(v);
  // leaves: a dome over every clump, higher the further from its edge (two-pass distance)
  static uint8_t dist[DIORAMA_MAX_W * DIORAMA_MAX_H];
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int i = y * W + x;
      if (kind[(y / 8) * TWm + x / 8] != K_LEAVES || leaf_bare[i]) { dist[i] = 0; continue; }
      int d = 255;
      if (x > 0) d = imin(d, dist[i - 1] + 1);
      if (y > 0) d = imin(d, dist[i - W] + 1);
      if (x == 0 || y == 0) d = 1;
      dist[i] = (uint8_t)(d > 255 ? 255 : d);
    }
  for (int y = H - 1; y >= 0; y--)
    for (int x = W - 1; x >= 0; x--) {
      int i = y * W + x;
      if (!dist[i]) continue;
      int d = dist[i];
      if (x < W - 1) d = imin(d, dist[i + 1] + 1);
      if (y < H - 1) d = imin(d, dist[i + W] + 1);
      // (the map's bottom row is where the picture ends, not the clump: stepped down there the last
      // rows were drawn over and over, stripes along the frame's bottom; 12-22, round 20)
      if (x == W - 1 || (y == H - 1 && (!cache.table || room_tileset()))) d = imin(d, 1);
      dist[i] = (uint8_t)d;
    }
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int i = y * W + x, h = 0;
      switch (kind[(y / 8) * TWm + x / 8]) {
      case K_VOID: h = DIORAMA_VOID; break;
      case K_FLOOR: h = 0; break;
      case K_WATER: h = -3; break;
      case K_SKY: h = v->far_w ? DIORAMA_VOID : -48; break;       // open air: the clouds far below the island
      case K_WALL: h = 16 + relief[i]; break;
      case K_LEAVES: {
        if (leaf_bare[i]) break;
        float d = dist[i] > 8 ? 8.0f : (float)dist[i];
        h = (int)(4.0f + 14.0f * sqrtf(d / 8.0f)) + relief[i];
        if (v->hang[i] && h < v->hang[i] + 3 + relief[i] / 2) h = v->hang[i] + 3 + relief[i] / 2;   // (over its underside)
        break;
      }
      case K_BUSH: h = 0; break;      // the bush stands up as a card (splice_bushes)
      case K_BANK: {
        // down towards the water beside it: from the ground's level to the water's
        int tx = x / 8, ty = y / 8, fx = x % 8, fy = y % 8;
        float t = 0;
#define WET(X, Y) ((X) >= 0 && (Y) >= 0 && (X) < TWm && (Y) < THm && kind[(Y) * TWm + (X)] == K_WATER)
        if (WET(tx, ty + 1)) t = fmaxf(t, (fy + 1) / 8.0f);
        if (WET(tx, ty - 1)) t = fmaxf(t, (8 - fy) / 8.0f);
        if (WET(tx + 1, ty)) t = fmaxf(t, (fx + 1) / 8.0f);
        if (WET(tx - 1, ty)) t = fmaxf(t, (8 - fx) / 8.0f);
#undef WET
        h = (int)lroundf(-3.0f * t * t);
        break;
      }
      }
      v->height[i] = (int16_t)h;
    }
  memset(v->step, 0, (size_t)W * H);
  memset(edge_trunk, 0, sizeof edge_trunk);   // (only an oblique map's build sets any: diorama_gl.c reads it on every map)
  // a wall's end with a hand mask (35's broken walls): a low stump by its outline, the floor drawn in
  // the break is floor (its cobbles lay on the wall's top; not in a room, 1f's stump stands before a whole wall; round 20)
  for (int ty = 0; cache.table && !room_tileset() && ty < THm; ty++)
    for (int tx = 0; tx < TWm; tx++) {
      int key = tile_key(tx, ty);
      if (kind[ty * TWm + tx] != K_WALL || tile_mat(tx, ty) != DIORAMA_TM_NONE || key < 0 || !cache.has_cmask[key]) continue;
      for (int y = ty * 8; y < (ty | 1) * 8 + 8; y++)
        for (int x = tx * 8; x < tx * 8 + 8; x++) v->height[y * W + x] = y / 8 == ty && !cmask_at(key, x, y, cache.cmask) ? 0 : 8;
    }
  // (materials.txt front=N: the walls at the map's front are low, so what lies behind them shows)
  for (size_t k = 0; cache.table && k < sizeof diorama_front_tilesets / sizeof diorama_front_tilesets[0]; k++)
    if (diorama_front_tilesets[k][0] == cache.bank && diorama_front_tilesets[k][1] == cache.entry && cache.bank)
      for (int i = diorama_front_tilesets[k][2] * 8 * W; i < W * H; i++)
        if (kind[(i / W / 8) * TWm + i % W / 8] == K_WALL && v->height[i] > 8) v->height[i] = 8;
  shape_heights(v, gb, lcdc);
  build_oblique(v, rd(gb, W_CUR_MAP_IS_FLOOR) ? -1 : rd(gb, W_CUR_MAP), dark, wood);
  upright_walls(v, gb, lcdc);
  raise_counters(v);
  find_steps(v);
  raise_daises(v);
  sink_floor(v);
  raise_upper(v);
  v->room = !v->oblique && room_tileset();
  v->lobed = v->leaf_x >= 0 && lobed;
  v->head = 0;
  for (size_t k = 0; cache.table && cache.bank && k < sizeof diorama_head_tilesets / sizeof diorama_head_tilesets[0]; k++)
    if (diorama_head_tilesets[k][0] == cache.bank && diorama_head_tilesets[k][1] == cache.entry) v->head = diorama_head_tilesets[k][2];
  v->plain = false;
  for (size_t k = 0; cache.table && cache.bank && k < sizeof diorama_plain_tilesets / sizeof diorama_plain_tilesets[0]; k++)
    v->plain |= diorama_plain_tilesets[k][0] == cache.bank && diorama_plain_tilesets[k][1] == cache.entry;
  v->warm = false;
  raise_shaft(v);
  for (size_t k = 0; cache.table && cache.bank && k < sizeof diorama_warm_tilesets / sizeof diorama_warm_tilesets[0]; k++)
    v->warm |= diorama_warm_tilesets[k][0] == cache.bank && diorama_warm_tilesets[k][1] == cache.entry;
  v->endless = true;
  for (int t = 0; t < TWm * THm && v->endless; t++) v->endless = kind[t] == K_FLOOR && tile_key(t % TWm, t / TWm) == tile_key(0, 0);
  v->sea = false;
  for (size_t k = 0; cache.table && cache.bank && k < sizeof diorama_sea_tilesets / sizeof diorama_sea_tilesets[0]; k++)
    v->sea |= diorama_sea_tilesets[k][0] == cache.bank && diorama_sea_tilesets[k][1] == cache.entry;
  side_walls(v, gb, lcdc);
  gate_walls(v);
  // (a card right behind a wall that stands whole: in the middle of its block, not at its front edge; the wall
  // hid 2e's brazier up to its bowl, 12-22, round 20)
  for (int k = 0; k < v->cards; k++) {
    int z = v->card[k].z, hid = 0;
    for (int x = v->card[k].x0; x < v->card[k].x1 && z < H; x++)
      hid += kind[(z / 8) * TWm + x / 8] == K_WALL && v->height[z * W + x] > 8 && v->height[(z - 1) * W + x] == 0 && v->height[(z - 12) * W + x] == 0;
    v->card[k].back = v->room && z >= 12 && v->card[k].rise == 0 && hid >= 4 ? 8 : 0;
    if (v->card[k].back && getenv("DWM_UPRIGHT_TRACE")) fprintf(stderr, "card back x %d..%d z %d h %d\n", v->card[k].x0, v->card[k].x1, z, v->card[k].h);
  }
  // (a shaft's edges: their sides a piece of their front, all the way up)
  if (v->shaft && v->side_pats + 2 <= DIORAMA_SIDE_PATS)
    for (int e = 0; e < 2; e++) {
      int k = v->side_pats++, x = e ? shaft_x1 : shaft_x0 - 8;
      v->side_pat[k].x = (int16_t)x, v->side_pat[k].z = (int16_t)(v->shaft - 16), v->side_pat[k].w = 8, v->side_pat[k].h = 16, v->side_pat[k].facade = true;
      for (int ty = (v->shaft - SHAFT_D) / 8; ty < v->shaft / 8 + 2; ty++) v->side[0][ty * (v->w / 8) + x / 8] = v->side[1][ty * (v->w / 8) + x / 8] = (uint8_t)(k + 1);
    }
  // (a raised corner's front: the piece of front the wall's side shows; round 20)
  for (int k = 0; k < corners; k++)
    for (int t = 0; t < 4 && corner[k].pat < 0; t++) {
      int ty = corner[k].z / 8 - 1 + t / 2, i = ty * (v->w / 8) + corner[k].x / 8;
      int s = ty < v->h / 8 ? v->side[t % 2][i] ? v->side[t % 2][i] : v->side[t % 2][i ^ 1] : 0;
      if (s) corner[k].pat = (int16_t)(s - 1), v->step[(corner[k].z - 1) * v->w + corner[k].x] = 3;
    }
  // DWM_DIORAMA_HEIGHT_DUMP=FILE: w, h (16 bits), the height field (16 bits a cell), step, and the tile
  // kinds (a byte a tile), any map: for looking at a room's build
  const char *hdump = getenv("DWM_DIORAMA_HEIGHT_DUMP");
  if (hdump) {
    FILE *f = fopen(hdump, "wb");
    if (f) {
      uint16_t hdr[2] = {(uint16_t)W, (uint16_t)H};
      fwrite(hdr, 2, 2, f);
      fwrite(v->height, 2, (size_t)W * H, f);
      fwrite(v->step, 1, (size_t)W * H, f);
      fwrite(kind, 1, (size_t)TWm * THm, f);
      fclose(f);
    }
  }
  v->heights_version++;
}

// The plainest common floor tile with its middle in x0..x1, z0..z1 (by its pixels: mostly one
// colour, and often there), as a tile index of the map, or -1: neither a marking on the floor nor
// walkable grass. For paving where something is taken away (a battle's lines, a bush stood up). card:
// under a room's card, only floor without a material, not stairs or a pool's rim (12-22 round 19).
static int plain_floor_tile(const DioramaScene *v, int x0, int z0, int x1, int z1, bool card) {
  int W = v->w, TWm = W / 8, THm = v->h / 8;
  enum { CAND = 64 };
  uint32_t hash[CAND];
  int count[CAND], where[CAND], plain[CAND], kinds = 0;
  for (int ty = 0; ty < THm; ty++)
    for (int tx = 0; tx < TWm; tx++) {
      int x = tx * 8 + 4, z = ty * 8 + 4;
      if (kind[ty * TWm + tx] != K_FLOOR || x < x0 || x > x1 || z < z0 || z > z1) continue;
      if (tile_mat(tx, ty) != DIORAMA_TM_NONE && card) continue;   // (a dais's gold, a swirl: 28's pillars stood on gold; 12-22 round 19)
      if (by_water(v, tx, ty) && card) continue;   // (nor a pool's rim, its edge drawn in the tile)
      // (nor stairs, stripes across: four or more of its rows of another colour than the one above)
      int steps = 0;
      for (int y = 1; y < 8 && card; y++) {
        int n = 0;
        for (int xx = 0; xx < 8; xx++) n += ((v->rgba[(ty * 8 + y) * W + tx * 8 + xx] ^ v->rgba[(ty * 8 + y - 1) * W + tx * 8 + xx]) & 0xffffffu) != 0;
        steps += n >= 5;
      }
      if (steps >= 4) continue;
      // flat, plain ground only
      uint32_t hsh = 2166136261u;
      bool flat = true;
      for (int y = 0; y < 8; y++)
        for (int xx = 0; xx < 8; xx++) {
          int i = (ty * 8 + y) * W + tx * 8 + xx;
          hsh = (hsh ^ (v->rgba[i] & 0xffffffu)) * 16777619u;
          // (an oblique map's floor is planks to the shader; its sky is no floor)
          uint32_t m = v->rgba[i] >> 24;
          if ((m != DIORAMA_MAT_PLAIN && !(v->oblique && (m == DIORAMA_MAT_DECK || m == DIORAMA_MAT_DECK_LIT))) || v->height[i] > 1) flat = false;
        }
      if (!flat) continue;
      int dom = 0;
      for (int a = 0; a < 64; a += 3) {
        uint32_t c = v->rgba[(ty * 8 + a / 8) * W + tx * 8 + a % 8] & 0xffffffu;
        int n = 0;
        for (int b = 0; b < 64; b++) n += (v->rgba[(ty * 8 + b / 8) * W + tx * 8 + b % 8] & 0xffffffu) == c;
        if (n > dom) dom = n;
      }
      int k = 0;
      while (k < kinds && hash[k] != hsh) k++;
      if (k == kinds) {
        if (kinds == CAND) continue;
        hash[k] = hsh, count[k] = 0, where[k] = ty * TWm + tx, plain[k] = dom, kinds++;
      }
      count[k]++;
    }
  int src = -1, best = 0;
  for (int k = 0; k < kinds; k++)
    if (count[k] * plain[k] * plain[k] > best) best = count[k] * plain[k] * plain[k], src = where[k];
  return src;
}

// Walkable bushes stand up: each bush block's picture goes to foliage_rgba (the ground's own colours
// in it see-through), and the ground under it is paved with the map's plainest floor tile.
static void splice_bushes(DioramaScene *v) {
  int W = v->w, TWm = W / 8;
  if (!gate_form()) memset(v->foliage_rgba, 0, sizeof v->foliage_rgba[0] * (size_t)W * v->h);   // (else gate_colours did)
  v->foliage_version++;
  if (!v->foliage) return;
  int src = plain_floor_tile(v, 0, 0, W, v->h, false);
  if (src < 0) {
    v->foliage = 0;
    return;
  }
  int sx = (src % TWm) * 8, sy = (src / TWm) * 8;
  uint32_t ground[64];
  for (int i = 0; i < 64; i++) ground[i] = v->rgba[(sy + i / 8) * W + sx + i % 8] & 0xffffffu;
  for (int f = 0; f < v->foliage; f++) {
    int bx = v->foliage_at[f].x, bz = v->foliage_at[f].z;
    // the ground showing round the bush: the ground's colours reached from the block's edge (the
    // leaves inside the bush's outline can share a colour with the ground's specks)
    bool ground_c[256], bare[256] = {false};
    for (int p = 0; p < 256; p++) {
      uint32_t c = v->rgba[(bz + p / 16) * W + bx + p % 16] & 0xffffffu;
      ground_c[p] = false;
      for (int k = 0; k < 64 && !ground_c[p]; k++) ground_c[p] = ground[k] == c;
    }
    int stack[256], top = 0, own = 0;
    // (0b, 0c: grass as green as the bush, so all of it was ground and none stood there; 0d's is the same drawing
    // on cream, and this its outline, a column to a column for each half of the block; 12-23, round 23)
    for (int p = 0; p < 256; p++) own += !ground_c[p];
    if (own < 24 && cache.bank == 0x28) {
      static const uint8_t from[16] = {8, 3, 2, 1, 1, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2}, to[16] = {0, 4, 5, 6, 6, 6, 7, 7, 7, 7, 7, 7, 6, 5, 5, 5};
      for (int p = 0; p < 256; p++) bare[p] = p % 8 < from[p / 16] || p % 8 > to[p / 16], ground_c[p] = false;
    }
    for (int p = 0; p < 256; p++)
      if ((p / 16 == 0 || p / 16 == 15 || p % 16 == 0 || p % 16 == 15) && ground_c[p]) bare[p] = true, stack[top++] = p;
    while (top) {
      int p = stack[--top], x = p % 16, y = p / 16;
      const int nb[4] = {x > 0 ? p - 1 : -1, x < 15 ? p + 1 : -1, y > 0 ? p - 16 : -1, y < 15 ? p + 16 : -1};
      for (int k = 0; k < 4; k++)
        if (nb[k] >= 0 && ground_c[nb[k]] && !bare[nb[k]]) bare[nb[k]] = true, stack[top++] = nb[k];
    }
    // a bush at the water's edge: the shore's black line at that side, and what is past it, is the
    // ground's, not the bush's (3d: it stood up on the cards with a sliver of cream; round 20)
    bool shore[256] = {false};
    for (int s = 0; s < 2; s++) {
      int nx = s ? bx + 16 : bx - 1;
      if (nx < 0 || nx >= W || kind[(bz / 8) * TWm + nx / 8] != K_WATER) continue;
      for (int y = 0; y < 16; y++)
        for (int d = 3; d >= 0; d--)
          if (lum8(v->rgba[(bz + y) * W + bx + (s ? 15 - d : d)]) <= lum8(0x202020u)) {
            for (int q = 0; q <= d; q++) shore[y * 16 + (s ? 15 - q : q)] = true;
            break;
          }
    }
    // (and the shore's line along its top: a flat top on the card, sticking out over the water; 12-23, round 23)
    for (int x = 0; x < 16 && bz >= 8 && kind[(bz / 8 - 1) * TWm + bx / 8] == K_WATER; x++)
      shore[x] = shore[16 + x] = true, bare[32 + x] |= ground_c[32 + x];
    for (int y = 0; y < 16; y++)
      for (int x = 0; x < 16; x++) {
        int i = (bz + y) * W + bx + x;
        if (shore[y * 16 + x]) {
          v->foliage_rgba[i] = 0, v->rgba[i] = (v->rgba[i] & 0xffffffu) | (uint32_t)DIORAMA_MAT_PLAIN << 24;
          continue;
        }
        v->foliage_rgba[i] = bare[y * 16 + x] ? 0 : (v->rgba[i] & 0xffffffu) | 0xff000000u;
        v->rgba[i] = ground[(y % 8) * 8 + x % 8] | (uint32_t)DIORAMA_MAT_PLAIN << 24;
      }
  }
}

// Dirt mounds rise: a walkable block (with the material table, only one with a mound tile) with a
// warm blob in its middle (orange and brown: red well
// above blue, which sand, grass and stone never are) and the ground round it becomes a dome over
// the blob, highest where it is furthest from the blob's edge. A path or a wooden floor is warm to
// the block's edge, so it stays flat. The blob's picture goes to foliage_rgba as well (a figure
// standing in the mound has its feet in it).
static bool warm(uint32_t c) {
  int r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255;
  return r - b > 90 && r >= g && r > 60;
}
static void splice_mounds(DioramaScene *v) {
  int W = v->w, TWm = W / 8;
  uint64_t was = fnv(fnv(14695981039346656037ull, &v->mounds, sizeof v->mounds), v->mound_at, sizeof v->mound_at[0] * (size_t)v->mounds);
  was = fnv(was, v->mound_h, sizeof v->mound_h[0] * (size_t)v->mounds);
  v->mounds = 0;
  for (int bz = 0; bz + 16 <= v->h; bz += 16)
    for (int bx = 0; bx + 16 <= W; bx += 16) {
      if (v->mounds >= DIORAMA_FOLIAGE_MAX) break;
      bool floor = true;
      for (int q = 0; q < 4; q++) floor = floor && kind[(bz / 8 + q / 2) * TWm + bx / 8 + q % 2] == K_FLOOR;
      if (!floor || (cache.table && !block_mats(bx / 16, bz / 16, DIORAMA_TM_MOUND))) continue;
      bool in[256];
      int count = 0, ring = 0, lum = 0, rows = 0;
      for (int p = 0; p < 256; p++) {
        uint32_t c = v->rgba[(bz + p / 16) * W + bx + p % 16];
        in[p] = warm(c);
        if (!in[p]) continue;
        count++, rows += p / 16;
        lum += (c & 255) + ((c >> 8) & 255);
        if (p / 16 == 0 || p / 16 == 15 || p % 16 == 0 || p % 16 == 15) ring++;
      }
      // (0b: the heap on earth of its own colour, a flat orange square; its outline from 0d, the same drawing on
      // cream; 12-23, round 23)
      bool drawn = cache.bank == 0x28 && ring > 30;
      if (drawn) {
        static const uint8_t from[16] = {16, 16, 16, 16, 4, 2, 1, 1, 0, 0, 0, 0, 0, 2, 16, 16}, to[16] = {0, 0, 0, 0, 10, 11, 11, 13, 14, 14, 15, 15, 13, 11, 0, 0};
        for (int p = 0; p < 256; p++) in[p] = p % 16 >= from[p / 16] && p % 16 <= to[p / 16];
      } else if (count < 48 || count > 224 || ring > 30 || lum / count < 140) continue;
      // the heap: the biggest blob of warm pixels (not the specks of dirt round it), with the
      // light patches inside it (its highlights) filled in
      {
        int8_t comp[256];
        int stack[256], best = -1, best_n = 0;
        memset(comp, -1, sizeof comp);
        for (int p0 = 0, nc = 0; p0 < 256; p0++) {
          if (!in[p0] || comp[p0] >= 0) continue;
          int sp = 0, nn = 0;
          stack[sp++] = p0, comp[p0] = (int8_t)nc;
          while (sp) {
            int p = stack[--sp], x = p % 16, y = p / 16;
            nn++;
            for (int dy = -1; dy <= 1; dy++)
              for (int dx = -1; dx <= 1; dx++) {
                int qx = x + dx, qy = y + dy, q = qy * 16 + qx;
                if (qx < 0 || qy < 0 || qx > 15 || qy > 15 || !in[q] || comp[q] >= 0) continue;
                comp[q] = (int8_t)nc, stack[sp++] = q;
              }
          }
          if (nn > best_n) best_n = nn, best = nc;
          if (nc < 126) nc++;
        }
        bool out[256] = {false};
        int sp = 0;
        for (int p = 0; p < 256; p++) {
          in[p] = comp[p] == best;
          if ((p / 16 == 0 || p / 16 == 15 || p % 16 == 0 || p % 16 == 15) && !in[p]) out[p] = true, stack[sp++] = p;
        }
        while (sp) {
          int p = stack[--sp], x = p % 16, y = p / 16;
          const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
          for (int k = 0; k < 4; k++) {
            int qx = x + nb[k][0], qy = y + nb[k][1], q = qy * 16 + qx;
            if (qx < 0 || qy < 0 || qx > 15 || qy > 15 || in[q] || out[q]) continue;
            out[q] = true, stack[sp++] = q;
          }
        }
        for (int p = 0; p < 256; p++) in[p] = !out[p];
      }
      // each pixel's distance to the blob's edge (chamfer 3-4, in thirds of a pixel)
      int d[256];
      for (int p = 0; p < 256; p++) d[p] = in[p] ? 1000 : 0;
      for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < 256; k++) {
          int p = pass ? 255 - k : k, x = p % 16, y = p / 16, s = pass ? 1 : -1;
          if (!d[p]) continue;
          int best = d[p];
          int nx = x + s, ny = y + s;
          int c1 = nx >= 0 && nx < 16 ? d[y * 16 + nx] + 3 : 3, c2 = ny >= 0 && ny < 16 ? d[ny * 16 + x] + 3 : 3;
          int c3 = nx >= 0 && nx < 16 && ny >= 0 && ny < 16 ? d[ny * 16 + nx] + 4 : 4;
          int c4 = ny >= 0 && ny < 16 && x - s >= 0 && x - s < 16 ? d[ny * 16 + x - s] + 4 : 4;
          if (c1 < best) best = c1;
          if (c2 < best) best = c2;
          if (c3 < best) best = c3;
          if (c4 < best) best = c4;
          d[p] = best;
        }
      int dmax = 1;
      for (int p = 0; p < 256; p++) if (d[p] > dmax) dmax = d[p];
      float top = fminf(dmax / 3.0f, 6.0f);     // pixels: as high as the blob is wide, at most 6
      int m = v->mounds++;
      v->mound_at[m].x = (int16_t)bx, v->mound_at[m].z = (int16_t)bz;
      // a dome over the distances, smoothed twice (a heap of earth, not terraces), the blob's
      // edge brought down to the ground
      float hh[256], tmp[256], hmax = 0;
      for (int p = 0; p < 256; p++) {
        float t = d[p] ? (d[p] - 1.5f) / (dmax - 1.5f) : 0;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        hh[p] = 1 - (1 - t) * (1 - t);
      }
      for (int it = 0; it < 2; it++) {
        for (int p = 0; p < 256; p++) {
          float s = 0;
          for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
              int qx = p % 16 + dx, qy = p / 16 + dy;
              if (qx >= 0 && qy >= 0 && qx < 16 && qy < 16) s += hh[qy * 16 + qx];
            }
          tmp[p] = in[p] ? s / 9 : 0;
        }
        memcpy(hh, tmp, sizeof hh);
      }
      for (int p = 0; p < 256; p++) hmax = fmaxf(hmax, hh[p]);
      for (int p = 0; p < 256; p++) {
        v->mound_h[m][p] = (uint8_t)(in[p] && hmax > 0 ? fmaxf(top * 16 * hh[p] / hmax, 1.0f) + 0.5f : 0);
        if (in[p]) {
          int i = (bz + p / 16) * W + bx + p % 16;
          v->foliage_rgba[i] = (v->rgba[i] & 0xffffffu) | 0xff000000u;
        }
      }
    }
  uint64_t now = fnv(fnv(14695981039346656037ull, &v->mounds, sizeof v->mounds), v->mound_at, sizeof v->mound_at[0] * (size_t)v->mounds);
  now = fnv(now, v->mound_h, sizeof v->mound_h[0] * (size_t)v->mounds);
  if (now != was) v->mounds_version++;
}

// The shade between a hedge's trees (12-22, round 20, the user: the drawing's brownish tan there says
// how dense the wood is): what the foot tiles draw darker than their ground (its tan dots too), the
// dots thinning out towards the clearing, softened and laid on the ground twice as deep as drawn
static void hedge_dusk(DioramaScene *v, int x0, int x1, int z, int h, uint32_t ground) {
  int cw = x1 - x0;
  // (each column's dots in rows y / 2 - 2 ... + 2, the rows over the card all shade)
  static uint8_t col[DIORAMA_MAX_W];
  for (int y = 0; y < h * 2 && z - h + y < v->h; y++)
    for (int x = x0 - 3; x < x1 + 3; x++) {
      if (x == x0 - 3 && y % 2 == 0)
        for (int px = 0; px < cw; px++) {
          col[px] = 0;
          for (int py = y / 2 - 2; py <= y / 2 + 2 && py < h; py++) col[px] += py < 0 || v->rgba[(z - h + py) * v->w + x0 + px] != ground;
        }
      if (x < 0 || x >= v->w) continue;
      int n = 35, sum = 0;
      for (int px = x - x0 - 3; px <= x - x0 + 3; px++) if (px >= 0 && px < cw) sum += col[px];
      // (nothing left at the end of it, whatever the last row has)
      // (half dots is full shade: the drawing has only those between the trunks)
      int s = (sum * 2 > n ? 255 : sum * 510 / n) * (h * 2 - y) / (h + 5);
      uint8_t *d = &v->dusk[(z - h + y) * v->w + x];
      if (s > 190) s = 190;   // (the darkest is the wood behind, hedge_dusk_under)
      // (beside the hedge's end it starts softly too)
      if (y < 5 && kind[(z - h + y) / 8 * (v->w / 8) + x / 8] != K_LEAVES) s = s * (y + 1) / 6;
      if (s > *d) *d = (uint8_t)s;
    }
}

// and under its leaves: dim at their edge, the depth of the wood further in
static void hedge_dusk_under(DioramaScene *v) {
  int W = v->w, H = v->h;
  memset(v->dusk, 0, sizeof v->dusk);
  for (int i = 0; i < W * H && v->hangs; i++) {
    if (!v->hang[i]) continue;
    int best = imin(hang_far[i], HANG_IN * HANG_IN);
    v->dusk[i] = (uint8_t)fminf(255, 150 + 40 * (sqrtf((float)best) - 1));
  }
}

static int lum8(uint32_t c) { return (int)(c & 255) * 3 + (int)((c >> 8) & 255) * 6 + (int)((c >> 16) & 255); }

// The cave behind it all (4e, DioramaScene.wall_rows), in foliage_rgba, W by H and again past it (diorama_gl.c):
// the picture's own shards and dither clouds on its plain brown. What the rock or the picture's edge cuts
// ends raggedly (a cloud) or is left out (a shard), and whole ones stand where the rock is drawn: seen
// round the pillar's edge they were squares of lighter and darker brown (12-22, round 20)
static int cave_rag(int k, int seed) {
  float a = (float)k * 0.42f + (float)seed;
  return (int)(6 + 3 * sinf(a) + 2 * sinf(a * 2.7f));
}
// The rock where one screen's picture ends and the next one's begins (4e, 12-23, round 23): the lower one starts
// its shards again along a ruled line, square topped and wider than the rock over it. The lights at the line come to a
// point on both sides of it, cave shut in between two rocks right over it is rock, and what stands out past the rock
// over it slopes away from it.
static void mend_seams(DioramaScene *v) {
  int W = v->w, SH = TH * 8;
#define ROCK(x, y) (role_at((x) / 8, (y) / 8) == 'f')
#define PX(x, y) v->rgba[(y) * W + (x)]
#define SOLID(x, y) (ROCK(x, y) && (PX(x, y) >> 24) != DIORAMA_MAT_OPEN)
  for (int s = SH; s + 24 < v->h; s += SH) {
    uint32_t dark = 0xffffffffu;
    int x0 = W, x1 = -1, top0 = W, top1 = -1;
    for (int x = 0; x < W; x++) {
      if (!SOLID(x, s)) continue;
      if (lum8(PX(x, s) & 0xffffffu) < lum8(dark & 0xffffffu)) dark = PX(x, s);
      if (x < x0) x0 = x;
      x1 = x;
    }
    if (x1 < 0) continue;
    for (int x = x0; x <= x1; x++) if (SOLID(x, s - 1)) { if (x < top0) top0 = x; top1 = x; }
    if (top1 < 0) continue;   // (the lower rock stands on its own)
    for (int y = s - 16; y < s; y++) {
      int a = top0, b = top1;
      while (a < b && !SOLID(a, y)) a++;
      while (b > a && !SOLID(b, y)) b--;
      for (int x = a; x <= b; x++) if (ROCK(x, y) && !SOLID(x, y)) PX(x, y) = dark;
    }
    for (int side = 0; side < 2; side++) {
      static uint8_t light[DIORAMA_MAX_W];
      int row = side ? s : s - 1, dir = side ? 1 : -1;
      for (int x = 0; x < W; x++) {
        light[x] = 0;   // (over its first five rows: the top row alone is dithered)
        for (int d = 0; d < 5; d++) light[x] |= SOLID(x, row + dir * d) && lum8(PX(x, row + dir * d) & 0xffffffu) > lum8(dark & 0xffffffu) + 200;
      }
      for (int a = 0; a < W; a++) {
        if (!light[a]) continue;
        int e = a;
        while (e < W && light[e]) e++;
        // (12 rows to its full width; the tip a little off its middle)
        for (int d = 0; d < 12; d++)
          for (int x = a; x < e; x++)
            if (abs(2 * x - (a + e - 1) + (a / 8) % 3 - 1) * 12 > (e - a) * d + 6 && SOLID(x, row + dir * d)) PX(x, row + dir * d) = dark;
        a = e;
      }
    }
    for (int d = 0; d < 20; d++)
      for (int x = x0; x <= x1; x++) {
        int out = x < top0 ? top0 - x : x > top1 ? x - top1 : 0;
        if (out > d * 2 / 3 + (d / 2) % 2 + 1 && ROCK(x, s + d)) PX(x, s + d) = (PX(x, s + d) & 0xffffffu) | (uint32_t)DIORAMA_MAT_OPEN << 24;
      }
  }
#undef ROCK
#undef PX
#undef SOLID
}
static void cave_wall(DioramaScene *v) {
  int W = v->w, H = v->h, n = W * H, parts = 0, sp = 0;
  typedef struct { int16_t x0, y0, x1, y1; bool cut, shard; } CavePart;
  static CavePart part[512];
  static int16_t id[DIORAMA_MAX_W * DIORAMA_MAX_H];
  static int st[DIORAMA_MAX_W * DIORAMA_MAX_H];
#define CAVE(x, y) ((x) >= 0 && (x) < W && (y) >= 0 && (y) < H && role_at((x) / 8, (y) / 8) == 'w')
#define RGB(i) (v->rgba[i] & 0xffffffu)
  // its plain colour, the commonest of the rows that are all cave, and the clouds' dots
  uint32_t col[16], bg = 0, dot = 0xffffffu;
  int count[16], cols = 0;
  for (int i = 0; i < W * v->wall_rows; i++) {
    int k = 0;
    while (k < cols && col[k] != RGB(i)) k++;
    if (k == 16) continue;
    if (k == cols) col[cols] = RGB(i), count[cols++] = 0;
    count[k]++;
  }
  for (int k = 0, best = 0; k < cols; k++) {
    if (count[k] > best) best = count[k], bg = col[k];
    if (lum8(col[k]) < lum8(dot)) dot = col[k];
  }
  // (a cloud is a checker, no two of its dots side by side; a shard is a blob, with the dots at its corners)
  memset(id, 0, sizeof id[0] * (size_t)n);
  for (int pass = 0; pass < 2; pass++)
    for (int i0 = 0; i0 < n && parts < 511; i0++) {
      if (id[i0] || !CAVE(i0 % W, i0 / W) || RGB(i0) == bg) continue;
      CavePart *p = &part[parts + 1];
      *p = (CavePart){(int16_t)W, (int16_t)H, -1, -1, false, pass == 0};
      int size = 0, by = 0;
      st[0] = i0, sp = 1, id[i0] = (int16_t)(parts + 1);
      while (size < sp) {
        int i = st[size++], x = i % W, y = i / W;
        if (x < p->x0) p->x0 = (int16_t)x;
        if (x > p->x1) p->x1 = (int16_t)x;
        if (y < p->y0) p->y0 = (int16_t)y;
        if (y > p->y1) p->y1 = (int16_t)y;
        for (int q = 0; q < 9; q++) {
          int nx = x + q % 3 - 1, ny = y + q / 3 - 1, j = ny * W + nx;
          if (!CAVE(nx, ny)) p->cut = true;
          else if (!id[j] && RGB(j) != bg && (pass || q % 2)) id[j] = (int16_t)(parts + 1), st[sp++] = j;
          else if (pass && id[j] > 0 && id[j] <= parts && part[id[j]].shard) by = id[j];
        }
      }
      if (size >= (pass ? 12 : 8)) { parts++; continue; }
      for (int k = 0; k < size; k++) id[st[k]] = (int16_t)(pass ? by : 0);
    }
  for (int i = 0; i < n; i++) {
    int x = i % W, y = i / W, p = CAVE(x, y) ? id[i] : 0;
    bool keep = p > 0 && !(part[p].shard && part[p].cut);
    for (int d = 1; keep && part[p].cut && d < 12; d++) {
      keep = !(d <= cave_rag(y, p) && (!CAVE(x - d, y) || !CAVE(x + d, y))) && !(d <= cave_rag(x, p + 3) && (!CAVE(x, y - d) || !CAVE(x, y + d)));
    }
    v->foliage_rgba[i] = (keep ? RGB(i) : bg) | (uint32_t)DIORAMA_MAT_PLAIN << 24;
  }
  // (a dot left alone where a cloud was cut)
  for (int i = 0; i < n; i++) {
    int x = i % W, y = i / W, near = 0;
    if ((v->foliage_rgba[i] & 0xffffffu) != dot) continue;
    for (int q = 0; q < 9; q++) {
      int nx = x + q % 3 - 1, ny = y + q / 3 - 1;
      near += q != 4 && nx >= 0 && nx < W && ny >= 0 && ny < H && (v->foliage_rgba[ny * W + nx] & 0xffffffu) != bg;
    }
    if (!near) v->foliage_rgba[i] = bg | (uint32_t)DIORAMA_MAT_PLAIN << 24;
  }
  // more where the rock is: the clouds first, then whole shards among them
  static uint32_t drawn[DIORAMA_MAX_W * DIORAMA_MAX_H];
  memcpy(drawn, v->foliage_rgba, (size_t)n * sizeof *drawn);
  uint32_t seed = 4;
  for (int t = 0; t < 4000 && parts > 0; t++) {
    seed = seed * 1103515245u + 12345u;
    const CavePart *p = &part[1 + (seed >> 16) % (uint32_t)parts];
    seed = seed * 1103515245u + 12345u;
    int w = p->x1 - p->x0 + 1, h = p->y1 - p->y0 + 1, gap = p->shard ? 12 : 4;
    if ((p->shard && p->cut) || p->shard != (t >= 3000) || w + 4 >= W || h + 4 >= H) continue;
    int x0 = 2 + (int)((seed >> 16) % (uint32_t)(W - w - 4));
    seed = seed * 1103515245u + 12345u;
    int y0 = 2 + (int)((seed >> 16) % (uint32_t)(H - h - 4));
    if (CAVE(x0 + w / 2, y0 + h / 2)) continue;
    bool clear = true;
    for (int y = y0 - gap; y < y0 + h + gap && clear; y++)
      for (int x = x0 - gap; x < x0 + w + gap && clear; x++)
        if (x >= 0 && x < W && y >= 0 && y < H) clear = (v->foliage_rgba[y * W + x] & 0xffffffu) == bg;
    if (!clear) continue;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++)
        if (id[(p->y0 + y) * W + p->x0 + x] == p - part) v->foliage_rgba[(y0 + y) * W + x0 + x] = drawn[(p->y0 + y) * W + p->x0 + x];
  }
#undef CAVE
#undef RGB
  v->foliage_version++;
}

// a room's cream floor (12, 13, 1a): how warm its shade is, in v->dusk (rooms have no hedge; diorama_gl.c), from the
// floor's colours within 12 px. Its bricks went neutral grey in the shade between lines that stayed bright, and half
// the room read as grey stone. Orange or brown lines the most (round 21); bright cream with grey or black ones (0f,
// 40-42, 60: a cold hard grey on it) less (12-23, round 23). Stone in grey or blue (25's and 2b's passages), green
// lines and dark floors stay as they were
static void cream_floor(DioramaScene *v) {
  enum { R = 12 };
  static int sum[4][DIORAMA_MAX_W + 1], col[4][DIORAMA_MAX_W];
  int W = v->w, H = v->h, warm = 0, all = 0, bare = 0;
  memset(col, 0, sizeof col);
  // (a bright blue thing lying on it, 13's swirl, doesn't make the floor round it stone)
#define FLOOR_AT(x, y) (kind[(y) / 8 * (W / 8) + (x) / 8] == K_FLOOR && !((v->rgba[(y) * W + (x)] >> 16 & 255) > 180 && (v->rgba[(y) * W + (x)] & 255) < 128))
  for (int y = -R; y < H; y++) {
    for (int x = 0; x < W; x++) {
      if (y + R < H && FLOOR_AT(x, y + R)) for (int c = 0; c < 4; c++) col[c][x] += c < 3 ? v->rgba[(y + R) * W + x] >> c * 8 & 255 : 1;
      if (y - R - 1 >= 0 && FLOOR_AT(x, y - R - 1)) for (int c = 0; c < 4; c++) col[c][x] -= c < 3 ? v->rgba[(y - R - 1) * W + x] >> c * 8 & 255 : 1;
    }
    if (y < 0) continue;
    for (int c = 0; c < 4; c++) for (int x = 0; x < W; x++) sum[c][x + 1] = sum[c][x] + col[c][x];
    for (int x = 0; x < W; x++) {
      int a = x > R ? x - R : 0, b = imin(x + R + 1, W);
      float s[4];
      for (int c = 0; c < 4; c++) s[c] = (float)(sum[c][b] - sum[c][a]);
      float t = s[0] > 0 ? ((s[0] - s[1]) / s[0] - 0.05f) / 0.05f : 0;
      float light = s[3] > 0 ? (s[0] / s[3] - 185) / 20 : 0, pale = s[0] > 0 ? ((s[0] - s[2]) / s[0] - 0.19f) / 0.04f : 0, red = s[0] > 0 ? ((s[0] - s[1]) / s[0] + 0.02f) / 0.03f : 0;
#define UNIT(q) ((q) < 0 ? 0 : (q) > 1 ? 1 : (q))
      v->dusk[y * W + x] = (uint8_t)fmaxf(166 * UNIT(t), 140 * UNIT(light) * UNIT(pale) * UNIT(red));
#undef UNIT
      if (FLOOR_AT(x, y)) all++, warm += v->dusk[y * W + x];
      if (s[3] < 32) v->dusk[y * W + x] = 1, bare++;   // (no floor near it: filled in below)
    }
  }
#undef FLOOR_AT
  // (the ground under a crowd of props, 3c's eggs: as warm as the room's floor. It was a blue grey between them)
  if (all && bare)
    for (int i = 0; i < W * H; i++) if (v->dusk[i] == 1) v->dusk[i] = (uint8_t)(warm / all);
  if (getenv("DWM_CARD_TRACE")) fprintf(stderr, "cream %.2f\n", all ? (float)warm / (float)all / 255 : 0);
}

// The stands of the arenas (52, 5d; a prop's KEY_CROWD tiles; 12-23, round 23). Each 16 x 16 block is a
// seat: someone drawn in a black outline on a red and cream pattern, or the pattern alone. The pattern
// round them is cut away in foliage_rgba (from the block's edges in as far as the outline), read from the
// tile pictures of the moment, as the crowd moves: the mesh's sheets show the people alone, an empty seat
// nothing. The pattern itself goes to rgba, whole, where the mesh's tiers read it (DIORAMA_PROP_CLOTH): from
// the tileset's own tiles of it (materials.txt ground=, four of them), else put together from what shows
// round the people (it comes again every 16 pixels; what is always behind one, from half a block away).
// people: they alone, from the tile pictures of the moment (crowd_moves).
static void crowd_colours(DioramaScene *v, GB *gb, uint8_t lcdc, DioramaColour colour, const DioramaProp *pd, int x0, int y0, bool people) {
  int W = v->w, nseat = 0, label = -1;
  uint32_t cloth[256];
  static int16_t seat[256][2];
  if (!pd->keys) return;
  for (int j = 0; j + 1 < pd->h; j += 2)
    for (int i = 0; i + 1 < pd->w; i += 2)
      if (pd->keys[j * pd->w + i] == KEY_CROWD && nseat < 256) seat[nseat][0] = (int16_t)(x0 + i * 8), seat[nseat][1] = (int16_t)(y0 + j * 8), nseat++;
  if (!nseat) return;
  v->crowded = true;
  memset(cloth, 0, sizeof cloth);
  for (size_t i = 0; i < sizeof diorama_card_grounds / sizeof diorama_card_grounds[0]; i++)
    if (cache.bank && diorama_card_grounds[i].bank == cache.bank && diorama_card_grounds[i].entry == cache.entry) label = diorama_card_grounds[i].tile;
  for (int q = 0; q < 4 && label >= 0 && !people; q++) {
    const Screen *s = &cache.s[(seat[0][1] / 8 / TH) * 4 + seat[0][0] / 8 / TW];
    const uint16_t *pal = &s->pal[(s->attr[seat[0][1] / 8 % TH][seat[0][0] / 8 % TW] & 7) * 4];
    uint8_t px[64], c[3];
    tile_pixels(gb, lcdc, (uint8_t)(label + q), label >> 8, px);
    for (int i = 0; i < 64; i++) {
      colour(pal[px[i]], c);
      cloth[(q / 2 * 8 + i / 8) * 16 + q % 2 * 8 + i % 8] = 0xff000000u | (uint32_t)c[2] << 16 | (uint32_t)c[1] << 8 | c[0];
    }
  }
  for (int n = 0; n < nseat; n++) {
    bool line[16][16], out[16][16] = {{false}};
    uint8_t todo[256 * 4 + 64], px[64];
    int top = 0;
    for (int q = 0; q < 4; q++) {
      int tx = seat[n][0] / 8 + q % 2, ty = seat[n][1] / 8 + q / 2;
      const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
      uint8_t a = s->attr[ty % TH][tx % TW];
      tile_pixels(gb, lcdc, s->tile[ty % TH][tx % TW], (a >> 3) & 1, px);
      uint32_t shade[4];
      for (int i = 0; i < 4 && people; i++) {
        uint8_t c[3];
        colour(s->pal[(a & 7) * 4 + i], c);
        shade[i] = 0xfe000000u | (uint32_t)c[2] << 16 | (uint32_t)c[1] << 8 | c[0];
      }
      for (int i = 0; i < 64; i++) {
        int x = q % 2 * 8 + (a & 0x20 ? 7 - i % 8 : i % 8), y = q / 2 * 8 + (a & 0x40 ? 7 - i / 8 : i / 8);
        line[y][x] = px[i] == 3;
        if (people) v->foliage_rgba[(seat[n][1] + y) * W + seat[n][0] + x] = shade[px[i]];
      }
    }
    for (int i = 0; i < 16; i++) todo[top++] = (uint8_t)i, todo[top++] = (uint8_t)(240 + i), todo[top++] = (uint8_t)(i * 16), todo[top++] = (uint8_t)(i * 16 + 15);
    while (top) {
      int p = todo[--top], x = p % 16, y = p / 16;
      if (out[y][x] || line[y][x]) continue;
      out[y][x] = true;
      if (x > 0) todo[top++] = (uint8_t)(p - 1);
      if (x < 15) todo[top++] = (uint8_t)(p + 1);
      if (y > 0) todo[top++] = (uint8_t)(p - 16);
      if (y < 15) todo[top++] = (uint8_t)(p + 16);
    }
    for (int y = 0; y < 16; y++)
      for (int x = 0; x < 16; x++) {
        if (!out[y][x]) continue;
        int i = (seat[n][1] + y) * W + seat[n][0] + x;
        // (a hand held up whose outline has a gap, one of 5d's in one of its two pictures: outline close by on all sides)
        bool l = false, r = false, u = false, d = false;
        for (int k = 1; k <= 4; k++) l |= x >= k && line[y][x - k], r |= x + k < 16 && line[y][x + k], u |= y >= k && line[y - k][x], d |= y + k < 16 && line[y + k][x];
        if (l && r && u && d) continue;
        if (label < 0 && !people) cloth[(seat[n][1] + y) % 16 * 16 + (seat[n][0] + x) % 16] = v->foliage_rgba[i] | 0xff000000u;
        v->foliage_rgba[i] = 0;
      }
  }
  if (people) return;
  for (int again = 0; again < 4; again++)
    for (int i = 0; i < 256; i++) {
      int y = i / 16, x = i % 16;
      if (cloth[i]) continue;
      cloth[i] = cloth[y * 16 + (x + 8) % 16];
      if (!cloth[i]) cloth[i] = cloth[(y + 8) % 16 * 16 + x];
      if (!cloth[i]) cloth[i] = cloth[(y + 8) % 16 * 16 + (x + 5) % 16];
    }
  for (int n = 0; n < nseat; n++)
    for (int i = 0; i < 256; i++) {
      int x = seat[n][0] + i % 16, z = seat[n][1] + i / 16;
      v->rgba[z * W + x] = (cloth[z % 16 * 16 + x % 16] & 0xffffffu) | (uint32_t)DIORAMA_MAT_PLAIN << 24;
    }
  // its second and third rows of seats: a step's top (from its edge back) and its front (from its edge down),
  // for stands built as steps (make_arena.py TIERED): the edge the pattern's lightest colour, behind it the
  // pattern calmer (a top towards that colour, a front towards its red) and in a soft warm shade where the next row rises
  float mid[3] = {0};
  uint32_t light = 0, strong = 0;      // (the lightest, and the most colourful: its red)
  int most = -1;
  for (int i = 0; i < 256; i++) {
    for (int c = 0; c < 3; c++) mid[c] += (float)(cloth[i] >> c * 8 & 255) / 256;
    if ((cloth[i] >> 8 & 255) >= (light >> 8 & 255)) light = cloth[i];
    int s = (int)(cloth[i] & 255) - (int)(cloth[i] >> 8 & 255);
    if (s > most) most = s, strong = cloth[i];
  }
  for (int z = 16; z < 48 && z < pd->h * 8; z++)
    for (int x = 0; x < pd->w * 8; x++) {
      if (pd->keys[z / 8 * pd->w + x / 8] != KEY_CROWD) continue;
      bool top = z < 32;
      int r = z % 16;
      uint32_t p = cloth[(z & 15) * 16 + (x0 + x) % 16], out = 0;
      float t = top ? (float)(r - 4) / 8 : 1 - (float)(r - 1) / 14, dark = t < 0 ? 0 : t > 1 ? 1 : t;
      static const float warm[3] = {0.20f, 0.33f, 0.36f};
      for (int c = 0; c < 3; c++) {
        float f = r < (top ? 2 : 1) ? (float)(light >> c * 8 & 255) : mid[c] * (top ? 0.8f : 0.5f) + (float)((top ? light : strong) >> c * 8 & 255) * (top ? 0.2f : 0.5f) + ((float)(p >> c * 8 & 255) - mid[c]) * 0.5f;
        if (r >= (top ? 2 : 1)) f *= 1 - warm[c] * dark;
        out |= (uint32_t)(f + 0.5f) << c * 8;
      }
      v->rgba[(y0 + z) * W + x0 + x] = out | (uint32_t)DIORAMA_MAT_PLAIN << 24;
    }
}

// the strip's picture, from the tiles in video memory in the map's palettes (DioramaScene.far_rgba)
static void far_scenery(DioramaScene *v, uint8_t px[2][256][64], DioramaColour colour) {
  int k = far_of();
  if (k < 0) return;
  const Screen *s = &cache.s[0];
  for (int t = 0; t < diorama_far[k].w * diorama_far[k].h; t++) {
    int d = diorama_far_tiles[diorama_far[k].first + t], x0 = t % diorama_far[k].w * 8, y0 = t / diorama_far[k].w * 8;
    for (int q = 0; q < 64; q++) {
      uint8_t c[3];
      colour(s->pal[(d >> 9) * 4 + px[(d >> 8) & 1][d & 255][q]], c);
      for (int i = 0; i < 3; i++) c[i] = (uint8_t)((float)c[i] * diorama_far[k].tone);
      v->far_rgba[(y0 + q / 8) * v->far_w + x0 + q % 8] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | 0xff000000u;
    }
  }
  v->far_version++;
}

// A message up keeps the colours from before it (its font may lie over the map's tiles), but an arena's crowd goes
// on moving behind it as in the game, whose font is never over them: 52 and 5d have a message up most of the time
static void crowd_moves(DioramaScene *v, GB *gb, uint8_t lcdc, DioramaColour colour) {
  if (!v->bare) return;
  for (int k = 0; k < v->props; k++) crowd_colours(v, gb, lcdc, colour, &diorama_props[v->prop[k].id], v->prop[k].x, v->prop[k].z, true);
  v->foliage_version++;
}

// A light in the picture, not a fade (08's throne pulses): the palettes brighter, but the colours that are black
// still are (each step of a fade to white lifts black with the rest). 12-23, round 23
static bool light_on(GB *gb) {
  int black = 0, lifted = 0, more = 0;
  for (int i = 0; i < 32; i++) {
    uint16_t want = (uint16_t)(rd16(gb, (uint16_t)(W_BG_PALS + i * 2)) & 0x7fff), hw = (uint16_t)((gb->bg_pal[i * 2] | gb->bg_pal[i * 2 + 1] << 8) & 0x7fff);
    int r, g, b, r1, g1, b1;
    raw_rgb(want, &r, &g, &b), raw_rgb(hw, &r1, &g1, &b1);
    if (!want) black++, lifted += hw != 0;
    more += r1 + g1 + b1 - r - g - b;
  }
  return black && !lifted && more > 0;
}

// A glow far behind, drawn in dither (materials.txt haze=TILES: the dome behind 4c's statue; 12-23, round 23): on the
// flat picture its dots read as light, up close as a torn net. Each pixel is the mean of those round it, twice, of its own
// tiles and the sky's black round them only, so what stands before it keeps its edge.
static void soften_haze(DioramaScene *v) {
  int W = v->w, H = v->h;
  bool any = false;
  static uint8_t in[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];   // 1: the glow, 2: the black round it
  for (int t = 0; t < (W / 8) * (H / 8); t++) {
    int tx = t % (W / 8), ty = t / (W / 8);
    in[t] = tile_mat(tx, ty) == DIORAMA_TM_SKY ? 2 : 0;
    for (size_t i = 0; cache.table && cache.bank && i < sizeof diorama_haze_tiles / sizeof diorama_haze_tiles[0]; i++)
      if (diorama_haze_tiles[i].bank == cache.bank && diorama_haze_tiles[i].entry == cache.entry && diorama_haze_tiles[i].tile == tile_key(tx, ty)) in[t] = 1, any = true;
  }
  if (!any) return;
  static uint32_t was[DIORAMA_MAX_W * DIORAMA_MAX_H];
  for (int pass = 0; pass < 2; pass++) {
    memcpy(was, v->rgba, sizeof was[0] * (size_t)(W * H));
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
        if (in[(y / 8) * (W / 8) + x / 8] != 1) continue;
        unsigned n = 0, s[3] = {0};
        for (int r = y - 4; r <= y + 4; r++)
          for (int c = x - 4; c <= x + 4; c++) {
            int k = r >= 0 && c >= 0 && r < H && c < W ? in[(r / 8) * (W / 8) + c / 8] : 2;
            if (!k) continue;
            n++;
            if (k == 1) for (int j = 0; j < 3; j++) s[j] += was[r * W + c] >> (8 * j) & 255;
          }
        v->rgba[y * W + x] = (was[y * W + x] & 0xff000000u) | s[0] / n | (s[1] / n) << 8 | (s[2] / n) << 16;
      }
  }
}

static void chest_colours(DioramaScene *v, DioramaColour colour);
static void build_colours(DioramaScene *v, GB *gb, uint8_t lcdc, DioramaColour colour) {
  chest_colours(v, colour);
  bool light = light_on(gb);     // (then the map in the palettes the registers have)
  int W = v->w, H = v->h, TWm = W / 8, THm = H / 8;
  static uint8_t px[2][256][64];
  for (int b = 0; b < 2; b++)
    for (int t = 0; t < 256; t++) tile_pixels(gb, lcdc, (uint8_t)t, b, px[b][t]);
  static const uint8_t mat[] = {[K_VOID] = DIORAMA_MAT_PLAIN, [K_FLOOR] = DIORAMA_MAT_PLAIN, [K_WALL] = DIORAMA_MAT_PLAIN,
                                [K_WATER] = DIORAMA_MAT_WATER, [K_LEAVES] = DIORAMA_MAT_LEAVES,
                                [K_BANK] = DIORAMA_MAT_PLAIN, [K_BUSH] = DIORAMA_MAT_LEAVES,
                                [K_SKY] = DIORAMA_MAT_SKY};
  long wood_sum[4] = {0, 0, 0, 0}, rung_sum[4] = {0, 0, 0, 0};
  for (int si = 0; si < 16; si++) {
    const Screen *s = &cache.s[si];
    int sx = si % 4, sy = si / 4;
    if (sx >= cache.sw || sy >= cache.sh) continue;
    uint32_t rgb[32];
    for (int i = 0; i < 32; i++) {
      uint8_t c[3];
      bool lit = light && s->pal[i] == rd16(gb, (uint16_t)(W_BG_PALS + i * 2));
      colour(lit ? (uint16_t)(gb->bg_pal[i * 2] | gb->bg_pal[i * 2 + 1] << 8) : s->pal[i], c);
      rgb[i] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16;
    }
    for (int ty = 0; ty < TH; ty++)
      for (int tx = 0; tx < TW; tx++) {
        int mx = sx * TW + tx, my = sy * TH + ty;
        if (mx >= TWm || my >= THm) continue;
        uint32_t m = (uint32_t)mat[kind[my * TWm + mx]] << 24;
        if (role_at(mx, my) == 'r') m = (uint32_t)DIORAMA_MAT_LEAVES << 24;
        if (!s->ok) {
          for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++) v->rgba[(my * 8 + y) * W + mx * 8 + x] = 0;
          continue;
        }
        uint8_t a = s->attr[ty][tx];
        const uint8_t *p = px[(a >> 3) & 1][s->tile[ty][tx]];
        const uint32_t *pal = &rgb[(a & 7) * 4];
        uint32_t cpal[4];
        if (v->oblique && cache.table && ladder_tile(mx, my)) {
          // a ladder (drawn in 3D: DioramaScene.lbox): its rails the wood of every ladder on the map
          // (the mean of their pictures' second lightest colour), its rungs their lightest, and the
          // face behind it the bark beside it
          for (int q = 0; q < 64; q++) {
            int brighter = 0;
            for (int k = 0; k < 4; k++) brighter += lum8(pal[k]) > lum8(pal[p[q]]);
            if (brighter > 1) continue;
            // the rails: the wood's own colour (second lightest); the rungs: the lightest
            long *ws = brighter == 1 ? wood_sum : rung_sum;
            ws[0] += (int)(pal[p[q]] & 255), ws[1] += (int)((pal[p[q]] >> 8) & 255), ws[2] += (int)((pal[p[q]] >> 16) & 255), ws[3]++;
          }
          for (int d = 2; d <= 16; d += 2) {
            int bx = mx - d;
            if (bx < 0 || tile_key(bx, my) < 0 || ladder_tile(bx, my) || tile_mat(bx, my) == DIORAMA_TM_CLOUD) {
              bx = mx + d;
              if (bx >= TWm || tile_key(bx, my) < 0 || ladder_tile(bx, my) || tile_mat(bx, my) == DIORAMA_TM_CLOUD) continue;
            }
            const Screen *bs = &cache.s[(my / TH) * 4 + bx / TW];
            if (!bs->ok) continue;
            a = bs->attr[my % TH][bx % TW];
            p = px[(a >> 3) & 1][bs->tile[my % TH][bx % TW]];
            for (int q = 0; q < 4; q++) {
              uint8_t c[3];
              colour(bs->pal[(a & 7) * 4 + q], c);
              cpal[q] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16;
            }
            pal = cpal;
            break;
          }
        }
        uint8_t mist[64];
        bool misty = v->oblique && role_at(mx, my) == 'm';
        if (misty)
          // mist on the bark: how light the game drew each pixel (the shader drifts soft mist there)
          for (int q = 0; q < 64; q++) {
            uint32_t c = pal[p[q]];
            int l = (int)(c & 255) + (int)((c >> 8) & 255) + (int)((c >> 16) & 255);
            mist[q] = (uint8_t)(l > 560 ? 15 : l > 420 ? 8 : 0);
            // (faded before a corner of the bark: build_oblique mist_fade)
            int fade = mist_fade[(my * 8 + q / 8) * W + mx * 8 + q % 8];
            mist[q] = (uint8_t)(mist[q] * fade * fade / (MIST_FADE * MIST_FADE));
          }
        if (cache.table && tile_mat(mx, my) == DIORAMA_TM_CLOUD) {
          // a cloud: the picture behind it (cloud_base); the drawing floats its own clouds
          int bx = mx, by = my;
          cloud_base(&bx, &by);
          const Screen *bs = &cache.s[(by / TH) * 4 + bx / TW];
          if (bs->ok && (bx != mx || by != my)) {
            a = bs->attr[by % TH][bx % TW];
            p = px[(a >> 3) & 1][bs->tile[by % TH][bx % TW]];
            for (int q = 0; q < 4; q++) {
              uint8_t c[3];
              colour(bs->pal[(a & 7) * 4 + q], c);
              cpal[q] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16;
            }
            pal = cpal;
            m = (uint32_t)mat[kind[by * TWm + bx]] << 24;
            if (tile_mat(bx, by) == DIORAMA_TM_SKY) m = (uint32_t)DIORAMA_MAT_SKY << 24;
          }
        }
        char rl = v->oblique ? role_at(mx, my) : 0;
        if (m == (uint32_t)DIORAMA_MAT_PLAIN << 24 && rl && strchr("ghkdlsj", rl)) m = (uint32_t)DIORAMA_MAT_DECK << 24;
        // (a lip tile the game walks on is planks, all of it: lit as the deck, round 12)
        if (m == (uint32_t)DIORAMA_MAT_DECK << 24 && rl == 'k' && kind[my * TWm + mx] == K_FLOOR) m = (uint32_t)DIORAMA_MAT_DECK_LIT << 24;
        for (int y = 0; y < 8; y++)
          for (int x = 0; x < 8; x++) {
            uint32_t c = pal[p[y * 8 + x]], mm = m;
            if (v->oblique && v->wall_rows && (rl == 'w' || open_px[(my * 8 + y) * W + mx * 8 + x])) mm = (uint32_t)DIORAMA_MAT_OPEN << 24;
            shade_at[(my * 8 + y) * W + mx * 8 + x] = p[y * 8 + x];
            // (an oblique map's leaves are only their green: the bark the game drew between the
            // crown's lowest tufts is bark, lit as the wall under it; 12-19, a bright orange strip
            // ending in a straight line at the tile's edge)
            if (v->oblique && m == (uint32_t)DIORAMA_MAT_LEAVES << 24 && (c & 255) > ((c >> 8) & 255)) mm = (uint32_t)DIORAMA_MAT_PLAIN << 24;
            v->rgba[(my * 8 + y) * W + mx * 8 + x] = c | (misty ? (uint32_t)(DIORAMA_MAT_MIST + mist[y * 8 + x]) << 24 : mm);
          }
      }
  }
  if (v->oblique && v->wall_rows) mend_seams(v);
  if (v->oblique) soften_haze(v);
  // a lip tile the game walks on is lit as the deck down to its planks' scalloped edge (each column's
  // lowest light pixel in the run of lip tiles, and the dark one under it); the bark under that, still
  // in the lip's tiles, is bark (12-19: lit as the deck it was a bright orange smear under the tab)
  if (v->oblique)
    for (int x = 0; x < W; x++)
      for (int r = 0; r < H;) {
        if ((v->rgba[r * W + x] >> 24) != DIORAMA_MAT_DECK_LIT) { r++; continue; }
        int e = r, last = -1;
        while (e < H && (v->rgba[e * W + x] >> 24) == DIORAMA_MAT_DECK_LIT) {
          if (lum8(v->rgba[e * W + x] & 0xffffffu) >= 2200) last = e;
          e++;
        }
        for (int q = last + 2 > r ? last + 2 : r; q < e; q++) v->rgba[q * W + x] = (v->rgba[q * W + x] & 0xffffffu) | (uint32_t)DIORAMA_MAT_DECK << 24;
        r = e;
      }
  // the mist's amounts softened here, once, over 9 x 9 pixels (the shader reads one): its dithered
  // rows sampled every other pixel in the shader made combs along a puff's edge (round 12)
  if (v->oblique) {
    static uint8_t raw[DIORAMA_MAX_W * DIORAMA_MAX_H];
    static uint16_t col[DIORAMA_MAX_W * DIORAMA_MAX_H];
    for (int i = 0; i < W * H; i++) {
      int a = (int)(v->rgba[i] >> 24) - DIORAMA_MAT_MIST;
      raw[i] = a >= 0 && a < 16 ? (uint8_t)a : 0;
    }
    for (int x = 0; x < W; x++)
      for (int r = 0; r < H; r++) {
        int sum = 0;
        for (int d = -4; d <= 4; d++) if (r + d >= 0 && r + d < H) sum += raw[(r + d) * W + x];
        col[r * W + x] = (uint16_t)sum;
      }
    for (int i = 0; i < W * H; i++) {
      int a = (int)(v->rgba[i] >> 24) - DIORAMA_MAT_MIST, x = i % W, sum = 0;
      if (a < 0 || a >= 16) continue;
      for (int d = -4; d <= 4; d++) if (x + d >= 0 && x + d < W) sum += col[i + d];
      int m = (sum + 40) / 81;
      v->rgba[i] = (v->rgba[i] & 0xffffff) | (uint32_t)(DIORAMA_MAT_MIST + (m > 15 ? 15 : m)) << 24;
    }
  }
  if (getenv("DWM_OBL_TRACE")) fprintf(stderr, "ladder wood: %ld pixels, %d boxes\n", wood_sum[3], v->lboxes);
  if (wood_sum[3]) {
    for (int b = 0; b < v->lboxes; b++) {
      const long *ws = DIORAMA_LBOX_RUNG(&v->lbox[b]) && rung_sum[3] ? rung_sum : wood_sum;
      // wood: the tree's ladder is pale grey and cream, read as warm timber (rails darker than rungs);
      // elsewhere its own colours (4e's, cream on olive, came out orange: 12-22, round 19)
      float k = DIORAMA_LBOX_RUNG(&v->lbox[b]) ? 0.92f : 0.5f;
      uint32_t r = (uint32_t)(ws[0] / ws[3] * k), g = (uint32_t)(ws[1] / ws[3] * (cur_levels && cur_levels->tree ? 0.78f : 1.0f) * k), bl = (uint32_t)(ws[2] / ws[3] * (cur_levels && cur_levels->tree ? 0.5f : 1.0f) * k);
      v->lbox[b].rgb = (r > 255 ? 255 : r) << 16 | g << 8 | bl;
    }
    v->props_version++;   // the ladders' colours are in the props' vertices
  }
  (void)H;
  // the clouds: each run of cloud tiles (touching, corners too) as its box
  v->clouds = 0;
  if (cache.table) {
    static uint8_t seen[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];
    static int st[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];
    memset(seen, 0, sizeof seen);
    for (int t0 = 0; t0 < TWm * THm && v->clouds < 64; t0++) {
      if (seen[t0] || tile_mat(t0 % TWm, t0 / TWm) != DIORAMA_TM_CLOUD || role_at(t0 % TWm, t0 / TWm) == 'm') continue;
      int sp = 0, x0 = 1 << 20, z0 = 1 << 20, x1 = -1, z1 = -1;
      st[sp++] = t0, seen[t0] = 1;
      while (sp > 0) {
        int t = st[--sp], tx = t % TWm, ty = t / TWm;
        x0 = tx * 8 < x0 ? tx * 8 : x0, z0 = ty * 8 < z0 ? ty * 8 : z0;
        x1 = tx * 8 + 8 > x1 ? tx * 8 + 8 : x1, z1 = ty * 8 + 8 > z1 ? ty * 8 + 8 : z1;
        for (int dy = -1; dy <= 1; dy++)
          for (int dx = -1; dx <= 1; dx++) {
            int nx = tx + dx, ny = ty + dy;
            if (nx < 0 || ny < 0 || nx >= TWm || ny >= THm) continue;
            int n = ny * TWm + nx;
            if (!seen[n] && tile_mat(nx, ny) == DIORAMA_TM_CLOUD && role_at(nx, ny) != 'm') seen[n] = 1, st[sp++] = n;
          }
      }
      // (a whole bank of cloud, 04's under the farm: a piece every 8 x 4 tiles that is half cloud)
      if (v->leaf_x >= 0 && z1 - z0 > 48) {
        for (int cz = z0 / 8; cz < z1 / 8; cz += 4)
          for (int cx = x0 / 8 + (cz / 4 % 2) * 4; cx < x1 / 8 && v->clouds < 64; cx += 8) {
            int n = 0, a = 8, b = -1;
            for (int q = 0; q < 32; q++)
              if (cx + q % 8 < TWm && cz + q / 8 < THm && tile_mat(cx + q % 8, cz + q / 8) == DIORAMA_TM_CLOUD) n++, a = imin(a, q % 8), b = q % 8 > b ? q % 8 : b;
            if (n < 14) continue;
            v->cloud[v->clouds].x0 = (int16_t)((cx + a) * 8), v->cloud[v->clouds].z0 = (int16_t)(cz * 8 + 4);
            v->cloud[v->clouds].x1 = (int16_t)((cx + b + 1) * 8), v->cloud[v->clouds].z1 = (int16_t)(cz * 8 + 28);
            v->clouds++;
          }
        continue;
      }
      v->cloud[v->clouds].x0 = (int16_t)x0, v->cloud[v->clouds].z0 = (int16_t)z0;
      v->cloud[v->clouds].x1 = (int16_t)x1, v->cloud[v->clouds].z1 = (int16_t)z1;
      v->clouds++;
    }
  }
  // the floor's jagged edge drawn into the tiles of a room's mossy walls is the floor's, not the wall's:
  // its light pixels there (cream and tan, joined to the floor's) take the wall's nearest darker one.
  // They stood on the walls' faces as white dashes half way up, 3c (12-22, round 20)
  if (v->room && cache.table) {
    static uint8_t near_floor[DIORAMA_MAX_W * DIORAMA_MAX_H];
    memset(near_floor, 0, (size_t)W * H);
    // (its tiles: the ones labelled leaves, and in a room with those the unlabelled dark wall under them)
    static uint8_t moss_tile[(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];
    bool mossy = false;
    for (int t = 0; t < TWm * (H / 8); t++) {
      int m = tile_mat(t % TWm, t / TWm), pale = 0;
      for (int q = 0; q < 64; q++) pale += lum8(v->rgba[(t / TWm * 8 + q / 8) * W + t % TWm * 8 + q % 8]) > 1300;
      bool solid = kind[t] == K_WALL || kind[t] == K_LEAVES;
      moss_tile[t] = solid && !moss_from[t] ? m == DIORAMA_TM_LEAVES ? 1 : m == DIORAMA_TM_NONE && pale <= 16 ? 2 : 0 : 0;
      mossy |= moss_tile[t] == 1;
    }
    if (!mossy) memset(moss_tile, 0, sizeof moss_tile);
#define MOSS(x, y) moss_tile[((y) / 8) * TWm + (x) / 8]
#define PALE(p) (lum8(p) > 1300 && ((p) & 255) >= (((p) >> 8) & 255))
    for (int d = 1; d <= 6; d++)
      for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
          int i = y * W + x;
          if (near_floor[i] || !MOSS(x, y) || !PALE(v->rgba[i])) continue;
          const int nx[4] = {x - 1, x + 1, x, x}, ny[4] = {y, y, y - 1, y + 1};
          for (int q = 0; q < 4 && !near_floor[i]; q++) {
            if (nx[q] < 0 || ny[q] < 0 || nx[q] >= W || ny[q] >= H) continue;
            int o = ny[q] * W + nx[q];
            if (d == 1 ? !MOSS(nx[q], ny[q]) && v->height[o] == 0 : near_floor[o] == d - 1) near_floor[i] = (uint8_t)d;
          }
        }
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
        if (!near_floor[y * W + x]) continue;
        for (int d = 1, got = 0; d < 12 && !got; d++) {
          const int nx[4] = {x, x - d, x + d, x}, ny[4] = {y - d, y, y, y + d};
          for (int q = 0; q < 4 && !got; q++) {
            if (nx[q] < 0 || ny[q] < 0 || nx[q] >= W || ny[q] >= H || !MOSS(nx[q], ny[q])) continue;
            int o = ny[q] * W + nx[q];
            if (!near_floor[o] && !PALE(v->rgba[o])) v->rgba[y * W + x] = v->rgba[o], got = 1;
          }
        }
      }
#undef PALE
#undef MOSS
  }
  // how red or orange a room's floor is (DioramaScene.red_floor)
  v->red_floor = 0;
  if (v->room || v->sea) {
    long r = 0, b = 0;
    for (int i = 0; i < W * H; i++)
      if (kind[(i / W / 8) * TWm + i % W / 8] == K_FLOOR) r += v->rgba[i] & 255, b += (v->rgba[i] >> 16) & 255;
    float t = r > 0 ? ((float)(r - b) / (float)r - 0.5f) / 0.15f : 0;
    v->red_floor = t < 0 ? 0 : t > 1 ? 1 : t;
    if (getenv("DWM_CARD_TRACE")) fprintf(stderr, "warm %.2f (%.2f)\n", v->red_floor, r > 0 ? (float)(r - b) / (float)r : 0);
  }
  // a sea round the map (materials.txt place=sea): the mean colour of the water the picture has
  if (v->sea) {
    float sum[3] = {0};
    int n = 0;
    for (int i = 0; i < W * H; i++)
      if (v->rgba[i] >> 24 == DIORAMA_MAT_WATER) {
        n++;
        for (int k = 0; k < 3; k++) sum[k] += (float)(v->rgba[i] >> (8 * k) & 0xff);
      }
    for (int k = 0; k < 3 && n; k++) v->sea_rgb[k] = sum[k] / (float)n / 255.0f;
  }
  far_scenery(v, px, colour);
  // open sky: its commonest colour is the colour past the map's edges
  v->has_sky = false, v->sky_x = -1, v->sky_h = 0;
  {
    enum { N = 8 };
    uint32_t col[N];
    int cnt[N], nc = 0;
    for (int i = 0; i < W * H; i++)
      if (v->rgba[i] >> 24 == DIORAMA_MAT_SKY) {
        uint32_t c = v->rgba[i] & 0xffffff;
        int k = 0;
        while (k < nc && col[k] != c) k++;
        if (k == nc) {
          if (nc == N) continue;
          col[nc] = c, cnt[nc++] = 0;
        }
        cnt[k]++;
      }
    int best = -1;
    for (int k = 0; k < nc; k++)
      if (best < 0 || cnt[k] > cnt[best]) best = k;
    if (best >= 0) {
      v->has_sky = true;
      // (two colours pixel about, a checker the eye mixes: the colour between them; 46's corners, 12-22, round 20)
      int two = best;
      for (int k = 0; k < nc; k++)
        if (k != best && nc == 2 && cnt[k] * 3 >= cnt[best] * 2) two = k;
      for (int k = 0; k < 3; k++) v->sky[k] = ((col[best] >> (8 * k) & 0xff) + (col[two] >> (8 * k) & 0xff)) / 510.0f;
      // (a pattern, one 16 x 16 block most of it repeats, goes on all round a room: 47's stripes, which
      // showed as cut squares at its corners or not at all; 12-22, round 20)
      int bx0 = -1, bz0 = 0, alike = 0, blocks = 0;
      for (int bz = 0; bz + 16 <= H && nc > 1 && v->room; bz += 16)
        for (int bx = 0; bx + 16 <= W; bx += 16) {
          int sky = 0, y = 0;
          for (int q = 0; q < 4; q++) sky += kind[(bz / 8 + q / 2) * TWm + bx / 8 + q % 2] == K_SKY;
          if (sky < 4) continue;
          if (bx0 < 0) bx0 = bx, bz0 = bz;
          while (y < 16 && !memcmp(&v->rgba[(bz + y) * W + bx], &v->rgba[(bz0 + y) * W + bx0], 16 * sizeof v->rgba[0])) y++;
          blocks++, alike += y == 16;
        }
      if (alike >= 4 && alike * 2 > blocks) v->sky_x = (int16_t)bx0, v->sky_z = (int16_t)bz0;
      // (else one that changes from the picture's top down to a tile row all of that colour, 3e's
      // sunset: a block column of it that is sky all the way)
      for (int bx = 0; bx + 16 <= W && nc > 1 && v->room && v->sky_x < 0; bx += 16)
        for (int ty = 0; ty < H / 8; ty++) {
          if (kind[ty * TWm + bx / 8] != K_SKY || kind[ty * TWm + bx / 8 + 1] != K_SKY) break;
          int plain = 0;
          for (int q = 0; q < 128; q++) plain += (v->rgba[(ty * 8 + q / 16) * W + bx + q % 16] & 0xffffffu) == col[best];
          if (plain < 128) continue;
          if (ty >= 2) v->sky_x = (int16_t)bx, v->sky_z = 0, v->sky_h = (int16_t)(ty * 8);
          break;
        }
    }
  }
  // an island's sky, row by row (diorama_gl.c draws the air behind it in bands): the mean of the game's own
  // sky tiles over seven rows, hazed with its cloud tiles' where most of the air there is cloud
  bool airy = v->has_sky && v->room && airy_room();   // (45's: the air in the gaps between its columns)
  if (airy) v->sky_x = -1, v->sky_h = 0;
  v->sky_rows = v->has_sky && (v->leaf_x >= 0 || airy);
  if (v->sky_rows) {
    static float sum[DIORAMA_MAX_H / 8][2][4];   // sky, cloud: r, g, b, pixels
    memset(sum, 0, sizeof sum);
    float air[3] = {v->sky[0], v->sky[1], v->sky[2]};
    for (int t = 0; t < TWm * THm; t++) {
      int tx = t % TWm, ty = t / TWm, tm = tile_mat(tx, ty);
      const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
      if (!s->ok || (tm != DIORAMA_TM_SKY && tm != DIORAMA_TM_CLOUD)) continue;
      uint8_t a = s->attr[ty % TH][tx % TW], c[4][3];
      const uint8_t *p = px[(a >> 3) & 1][s->tile[ty % TH][tx % TW]];
      for (int q = 0; q < 4; q++) colour(s->pal[(a & 7) * 4 + q], c[q]);
      float *o = sum[ty][tm == DIORAMA_TM_CLOUD];
      if (airy) {
        for (int i = 0; i < 64; i++)
          if (air_at(tx * 8 + i % 8, ty * 8 + i / 8, px)) {
            o = sum[ty][c[p[i]][0] >= 160];
            for (int q = 0; q < 3; q++) o[q] += c[p[i]][q];
            o[3] += 1;
          }
        continue;
      }
      for (int i = 0; i < 64; i++) o[0] += c[p[i]][0], o[1] += c[p[i]][1], o[2] += c[p[i]][2], o[3] += 1;
    }
    if (airy) {
      float s[4] = {0};
      for (int r = 0; r < THm; r++)
        for (int k = 0; k < 4; k++) s[k] += sum[r][0][k];
      for (int k = 0; k < 3 && s[3] > 0; k++) v->sky[k] = air[k] = s[k] / s[3] / 255.0f;
    }
    for (int r = 0; r < THm; r++) {
      float m[2][4] = {{0}};
      for (int d = -3; d <= 3; d++)
        for (int k = 0; k < 8 && r + d >= 0 && r + d < THm; k++) m[k / 4][k % 4] += sum[r + d][k / 4][k % 4] * (float)(4 - abs(d));
      float all = m[0][3] + m[1][3], share = all > 0 ? m[1][3] / all : 0, w = share < 0.4f ? 0 : share > 0.8f ? 1 : (share - 0.4f) / 0.4f;
      // (a haze of the cloud's colour, a third: all of it was a white screen whose glow washed the
      // farm out; the puffs over it are the cloud)
      for (int k = 0; k < 3; k++) {
        if (m[0][3] > 0) air[k] = m[0][k] / m[0][3] / 255.0f;
        v->sky_row[r][k] = m[1][3] > 0 ? air[k] + (m[1][k] / m[1][3] / 255.0f - air[k]) * w * 0.33f : air[k];
      }
    }
  }
  if (v->sky_rows) {
    // the clouds' pixels (the lighter colours of the sky's and clouds' tiles) as a soft field: the mean
    // over the air round each pixel, wide and low as the streaks are; where the island covers it all,
    // the row's
    static float d[2][DIORAMA_MAX_W * DIORAMA_MAX_H], a_[2][DIORAMA_MAX_W * DIORAMA_MAX_H];
    float rgb[4] = {0};
    for (int i = 0; i < W * H; i++) {
      int x = i % W, y = i / W, tx = x / 8, ty = y / 8, tm = tile_mat(tx, ty);
      const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
      d[0][i] = a_[0][i] = 0;
      if (!s->ok || (tm != DIORAMA_TM_SKY && tm != DIORAMA_TM_CLOUD)) continue;
      uint8_t at = s->attr[ty % TH][tx % TW], c[3];
      const uint8_t *p = px[(at >> 3) & 1][s->tile[ty % TH][tx % TW]];
      colour(s->pal[(at & 7) * 4 + p[y % 8 * 8 + x % 8]], c);
      if (airy && !air_at(x, y, px)) continue;
      a_[0][i] = 1;
      if ((tm != DIORAMA_TM_CLOUD && !airy) || c[0] < 160) continue;   // (the sky's blues have little red)
      d[0][i] = 1, rgb[3] += 1;
      for (int k = 0; k < 3; k++) rgb[k] += c[k];
    }
    static float row[DIORAMA_MAX_H];
    for (int y = 0; y < H; y++) {
      float n = 0, m = 0;
      for (int q = -4; q <= 4; q++)
        for (int x = 0; x < W && y + q >= 0 && y + q < H; x++) n += d[0][(y + q) * W + x], m += a_[0][(y + q) * W + x];
      row[y] = m > 0 ? n / m : y > 0 ? row[y - 1] : 0;
    }
    // (scattered clouds, 02's, nearly as light as the game's; a bank that fills the screen, 04's, a pale
    // cream just past the bloom's threshold (diorama_gl.c, luminance 0.82): lighter washes the farm out, darker is an overcast grey)
    float most = 0;   // the fullest row's cloud
    for (int y = 0; y < H; y++) most = fmaxf(most, row[y]);
    float full = (most - 0.55f) / 0.2f;
    full = full < 0 ? 0 : full > 1 ? 1 : full;
    const float light[3] = {0.95f, 0.95f, 1.02f}, bank_[3] = {0.880f, 0.880f, 0.960f};
    if (getenv("DWM_CARD_TRACE")) fprintf(stderr, "clouds: %.2f of the fullest row\n", most);
    for (int k = 0; k < 3; k++) v->bank_rgb[k] = (rgb[3] > 0 ? rgb[k] / rgb[3] / 255.0f : 1) * (light[k] + (bank_[k] - light[k]) * full);
    for (int pass = 0; pass < 4; pass++) {
      int s = pass % 2, r = pass < 2 ? 4 : 1, step = pass < 2 ? 1 : W;
      for (int i = 0; i < W * H; i++) {
        float n = 0, m = 0;
        for (int q = -r; q <= r; q++) {
          int o = pass < 2 ? i % W + q : i / W + q;
          if (o >= 0 && o < (pass < 2 ? W : H)) n += d[s][i + q * step], m += a_[s][i + q * step];
        }
        d[!s][i] = n / (float)(2 * r + 1), a_[!s][i] = m / (float)(2 * r + 1);
      }
    }
    // (between columns a cloud is a few pixels of each gap: thicker, or softened it was a mist; 45)
    for (int i = 0; i < W * H; i++) v->bank[i] = (uint8_t)(255.0f * fminf(1, (airy ? 1.6f : 1) * (d[0][i] + 0.02f * row[i / W]) / (a_[0][i] + 0.02f)) + 0.5f);
    v->bank_version++;
  }
  gate_colours(v);
  splice_bushes(v);
  splice_mounds(v);
  // furniture fronts (build_heights): the row's picture becomes the face (in foliage_rgba, solid),
  // the ground there the ground in front of it
  for (int f = 0; f < v->fronts; f++) {
    if (v->front[f].out) {
      // (a wall's outer face: its rows, the last tile row on down; where they were the sky goes on)
      for (int x = v->front[f].x0; x < v->front[f].x1; x++) {
        int y = v->front[f].z, i = 0;
        for (; y < v->h && outer_face(x / 8, y / 8); y++) i = y * W + x, v->foliage_rgba[i] = (v->rgba[i] & 0xffffffu) | 0xfe000000u;
        for (int e = y; y < v->h; y++) v->foliage_rgba[y * W + x] = v->foliage_rgba[(e - 8 + (y - e) % 8) * W + x];
        for (y = v->front[f].z; y < v->h && v->sky_x >= 0 && outer_face(x / 8, y / 8); y++) v->rgba[y * W + x] = v->rgba[(v->sky_z + y % 16) * W + v->sky_x + x % 16];
      }
      continue;
    }
    for (int y = v->front[f].z; y < v->front[f].z + 16 && y + 16 < v->h; y++)
      for (int x = v->front[f].x0; x < v->front[f].x1; x++) {
        int i = y * W + x;
        // alpha 254: solid, and not a bush's leaves (those are 255: the sprite shader looks)
        v->foliage_rgba[i] = (v->rgba[i] & 0xffffffu) | 0xfe000000u;
        v->rgba[i] = v->rgba[i + 16 * W];
      }
  }
  // standing furniture (shape_heights): the picture becomes the front (foliage_rgba, solid as the
  // fronts), the box's top its top two rows (its rim), the ground behind it the ground in front
  for (int f = 0; f < v->stands; f++) {
    int z = v->stand[f].z, h = v->stand[f].h, ph = v->stand[f].inset;
    if (ph) {
      // a picture in a wall: it goes on the front, the wall's top gets the row above it
      for (int x = v->stand[f].x0; x < v->stand[f].x1; x++) {
        int lid = inset_lid(x / 8, z, ph);
        for (int y = z - ph; y < z; y++) v->foliage_rgba[y * W + x] = (v->rgba[y * W + x] & 0xffffffu) | (cache.cut[tile_key(x / 8, y / 8)] == 1 ? 0xfd000000u : 0xfe000000u);   // (inset.glow, a lit sign: terrain_fs)
        for (int y = z - ph; y < z; y++)
          v->rgba[y * W + x] = lid == x / 8 ? v->rgba[(z - ph - 8 + (y - (z - ph)) % 8) * W + x] : v->rgba[y * W + lid * 8 + x % 8];
      }
      continue;
    }
    if (z + 8 > v->h) continue;
    for (int x = v->stand[f].x0; x < v->stand[f].x1; x++) {
      // (the floor behind it where a room's front wall is in front: 5c's chests had bricks behind them, 12-22, round 19)
      int ground = v->room && z - h >= 8 && kind[(z / 8) * (W / 8) + x / 8] == K_WALL && kind[((z - h) / 8 - 1) * (W / 8) + x / 8] == K_FLOOR ? z - h - 8 : z;
      for (int y = z - h; y < z; y++) v->foliage_rgba[y * W + x] = (v->rgba[y * W + x] & 0xffffffu) | 0xfe000000u;
      for (int y = z - h; y < z; y++) {
        int i = y * W + x;
        // (a lid row that is the picture's dark outline or seam takes the nearest light one of the
        // top rows: half of 5a's chests' lids and 36's slot machines' were black, rounds 11-12)
        int top = v->stand[f].top;
        if (y >= z - 8) {
          int r0 = z - h, src = r0 + (y - (z - 8)) * top / 8;
          // (nor the room's colour round it: 36's slot machines' lids took the carpet's orange from
          // round their outline and stood as empty frames. But only a colour both
          // behind it and in front, or either in the picture's first row (12's bookcases have a floor line
          // there): the cream tops of 00's and 18's bookcases are the cream of the floor in front alone, and
          // took the orange of their frame; rooms only: 04's jar got stripes, 12-22, round 19)
          uint32_t bk = z - h > 0 && tile_mat(x / 8, (z - h - 1) / 8) != DIORAMA_TM_STAND ? v->rgba[(z - h - 1) * W + x] & 0xffffffu : 0x1000000u, fr = z < v->h && tile_mat(x / 8, z / 8) != DIORAMA_TM_STAND ? v->rgba[z * W + x] & 0xffffffu : 0x1000000u;
#define ROOM_PX(r, p) ((r) == r0 || !v->room ? ((p) & 0xffffffu) == bk || ((p) & 0xffffffu) == fr : ((p) & 0xffffffu) == bk && bk == fr)
#define DARK_PX(p) (((p) & 0xff) < 0x50 && (((p) >> 8) & 0xff) < 0x50 && (((p) >> 16) & 0xff) < 0x50)
          // (a lid that is the picture's own top tile row keeps its black, row for row: 00's open chests,
          // black inside, showed the orange line and white band drawn over it, as if seen through; and the room's
          // colour inside the thing's outline is its own: the slot machines' orange panel; 12-22 round 20)
          // (an outline all along the tile's first row is the thing's own, though the wall behind is as black in
          // places: 10's and 0d's shelves kept two or three bits of it)
          bool in = false, line = top == 8;
          for (int c = x & ~7; c <= (x | 7) && line; c++) line = DARK_PX(v->foliage_rgba[r0 * W + c]);
#define LID_PX(r) ((line && (r) == r0) || ((top == 8 || !DARK_PX(v->foliage_rgba[(r) * W + x])) && !ROOM_PX(r, v->foliage_rgba[(r) * W + x])))
          for (int r = r0; top == 8 && r < src && !in; r++) in = LID_PX(r);
          if (!in && !LID_PX(src))
            for (int d = 1; d <= top + 1; d++) {
              if (src - d >= r0 && LID_PX(src - d)) { src -= d; break; }
              if (src + d < r0 + top + 2 && src + d < z && LID_PX(src + d)) { src += d; break; }
            }
#undef LID_PX
#undef ROOM_PX
#undef DARK_PX
          v->rgba[i] = (v->foliage_rgba[src * W + x] & 0xffffffu) | (uint32_t)DIORAMA_MAT_PLAIN << 24;
        }
        else if (moss_from[(y / 8) * TWm + x / 8]) v->rgba[i] = v->rgba[(moss_from[(y / 8) * TWm + x / 8] * 8 + y % 8) * W + x];
        else v->rgba[i] = v->rgba[(ground + (y - (z - h)) % 8) * W + x];
      }
    }
  }
  hedge_dusk_under(v);
  if ((v->room || v->sea) && !v->moat) cream_floor(v);   // (46, a throne room in the sea: its shade was grey and brown; 12-23, round 23)
  // cards (shape_heights): the picture goes to foliage_rgba (solid as the fronts), clear where the
  // room shows round the thing: from the card's edge, the colours of the tiles beside it and above
  // it; the ground there becomes the ground beside it
  for (int k = 0; k < v->cards; k++) {
    int x0 = v->card[k].x0, x1 = v->card[k].x1, z = v->card[k].z, h = v->card[k].h, cw = x1 - x0;
    int nx = v->card[k].side;
    if (nx == -1) continue;
    // (a hedge's foot is cut by its own rule below: none of the ways are tried; 12-23, a gate floor has
    // forty of them, a tenth of a second. Round 23)
    bool foot = v->hangs && hedge_foot(v, x0 / 8, (z - 1) / 8);
    int tried = foot ? 0 : cw * h;
    enum { NC = 48 };
    uint32_t bg[NC];
    int nbg = 0;
    // (the two pixels beside it on both sides, not other cards: a brazier by the carpet's border
    // has the wall's bricks round it. Not what is over it: a pillar's foot over a brazier, or a
    // throne's corner, is another thing (12-18: their black and orange took the bowl and the
    // flame), and the floor over a door across a passage is the colour of the door's frame. A
    // thing walled in by cards (a bank of flower pots) looks further, a tile round it)
    for (int ring = 2; ring <= 8 && nbg == 0 && !foot; ring += 6)
      for (int y = z - h - ring < 0 ? 0 : z - h - ring; y < z; y++)
        for (int x = x0 - ring; x < x1 + ring; x++) {
          bool side = x < x0 || x >= x1, over = y < z - h;
          if (x < 0 || x >= W || (over && ring == 2) || (!side && !over)) continue;
          if (tile_mat(x / 8, y / 8) == DIORAMA_TM_CARD) continue;
          uint32_t c = v->rgba[y * W + x] & 0xffffffu;
          if (!colour_in(c, bg, nbg) && nbg < NC) bg[nbg++] = c;
        }
    static uint8_t bare[DIORAMA_MAX_W * 64];
    // (by pattern when one reference, the picture at its side or in front of it, explains two in
    // five of its edge's pixels: the floor goes on behind it; else by the colours round it: a
    // brazier on a floor laid by hand, or bricks of another pattern by the room's edge)
    int edge = 0;
    const int rdx[6] = {0}, rdy[6] = {0};   // (card_ref's references are by number)
    int score[6] = {0}, order[6] = {0, 1, 2, 3, 4, 5};
    for (int p = 0; p < tried; p++)
      if (p % cw == 0 || p % cw == cw - 1 || p / cw == 0) {
        edge++;
        for (int c = 0; c < 6; c++) score[c] += card_ref(v, x0, x1, z, c, x0 + p % cw, z - h + p / cw) == 1;
      }
    for (int i = 1; i < 6; i++)
      for (int j = i; j > 0 && score[order[j]] > score[order[j - 1]]; j--) {
        int t = order[j];
        order[j] = order[j - 1], order[j - 1] = t;
      }
    int fits = score[order[0]];
    // (the colours round it, and the colour most of its edge is when that is most of it and the
    // colours round it explain little: a thing with a palette of its own, its paper not the floor's)
    int cfit = 0, most = 0;
    uint32_t bc = 0;
    for (int p = 0; p < tried; p++)
      if (p % cw == 0 || p % cw == cw - 1 || p / cw == 0) {
        uint32_t c = v->rgba[(z - h + p / cw) * W + x0 + p % cw] & 0xffffffu;
        cfit += colour_in(c, bg, nbg);
        int n = 0;
        for (int p2 = 0; p2 < cw * h; p2++)
          if ((p2 % cw == 0 || p2 % cw == cw - 1 || p2 / cw == 0) && (v->rgba[(z - h + p2 / cw) * W + x0 + p2 % cw] & 0xffffffu) == c) n++;
        if (n > most) most = n, bc = c;
      }
    if (cfit * 4 < edge && most * 5 >= edge * 2 && nbg < NC) bg[nbg++] = bc;
    // (and its own edge's colours, each a fifth of the edge or more and a quarter of its top row
    // (the room shows over it; a door's planks reach its sides): 1c's coffins stand on a cream and
    // orange cloth that the crosses beside them don't have)
    uint32_t ebg[8];
    int nebg = 0;
    for (int p = 0; p < tried; p++)
      if (p % cw == 0 || p % cw == cw - 1 || p / cw == 0) {
        uint32_t c = v->rgba[(z - h + p / cw) * W + x0 + p % cw] & 0xffffffu;
        if (colour_in(c, ebg, nebg)) continue;
        int n = 0, ntop = 0;
        for (int p2 = 0; p2 < cw * h; p2++)
          if ((p2 % cw == 0 || p2 % cw == cw - 1 || p2 / cw == 0) && (v->rgba[(z - h + p2 / cw) * W + x0 + p2 % cw] & 0xffffffu) == c) n++, ntop += p2 < cw;
        if (n * 5 >= edge && ntop * 4 >= cw && nebg < 8) ebg[nebg++] = c;
      }
    // five ways to cut it (card_cut): by the colours round it, by the pattern beside it a pixel at
    // a time, by the one reference that fits best three by three or a pixel at a time, by its edge's
    // colours. The one taken
    // cuts most, an eighth of the card (64 pixels at most: a crowd of heads) counted against it for each bit it leaves (card_pieces),
    // keeping a fifth of it at least and something in its bottom four rows (it stands on the floor:
    // 12-18, 26's braziers' bowls went with the bricks and the flames floated on the wall); a cut
    // by colours only when under seven tenths of the card has those colours (0f's barrels are the
    // floor's cream, tan and black: the colours tore them into strips)
    static uint8_t cut[7][DIORAMA_MAX_W * 64];
    if (!foot) card_under(v, x0, x1, z, h);
    int pattern = foot ? 0 : -1, pieces = 0, kept = 0, by_colour = 0, best = 0;
    for (int mode = 0; mode < 6 && !foot; mode++) {
      int n = mode != 3 ? card_cut(v, x0, x1, z, h, mode, bg, nbg, rdx, rdy, order, cut[mode])
                        : card_cut(v, x0, x1, z, h, 0, ebg, nebg, rdx, rdy, order, cut[mode]);
      int specks, pc = card_pieces(cut[mode], cw, h, &specks), holes = card_holes(cut[mode], cw, h);
      int inset = 0;
      for (int p = 0; p < cw * h && (mode == 0 || mode == 3); p++)
        inset += colour_in(v->rgba[(z - h + p / cw) * W + x0 + p % cw] & 0xffffffu, mode ? ebg : bg, mode ? nebg : nbg);
      int foot = 0;
      for (int p = cw * (h - 4); p < cw * h; p++) foot += !cut[mode][p];
      bool ok = n * 5 >= cw * h && foot > 0 && inset * 10 < cw * h * 7;
      if (!ok) pc += 1000;
      if (mode == 0) by_colour = n;
      // (12-18, work in progress: the cut by the ground under each tile (5), and the holes and specks
      // a cut leaves, are traced only; weighing them in mended some things and broke others)
      int fine = cw * h / 8 < 64 ? cw * h / 8 : 64, cost = n + pc * fine;
      if (getenv("DWM_CARD_TRACE"))
        fprintf(stderr, "  card %d mode %d: %d kept, %d bits, %d specks, %d holes, %d%% in the colours, cost %d\n", k, mode, n, pc, specks, holes, inset * 100 / (cw * h), cost);
      if (mode < 5 && (pattern < 0 || cost < best)) pattern = mode, pieces = pc, kept = n, best = cost;
    }
    if (!foot) card_outline(v, x0, x1, z, h, cut[6]);
    // (a cut the catalog names for the thing's tiles, materials.txt card.WAY: 12-19, one rule for all
    // props tore some apart; the first of its tiles that names one)
    int forced = 0;
    for (int ty = (z - h) / 8; ty < z / 8 && !forced; ty++)
      for (int tx = x0 / 8; tx < x1 / 8 && !forced; tx++) {
        int key = tile_key(tx, ty);
        if (key >= 0) forced = cache.cut[key];
      }
    if (forced) pattern = forced == 5 ? 7 : forced == 7 ? 6 : forced == 6 ? 5 : forced - 1;
    if (pattern == 7) memset(bare, 0, (size_t)cw * h);
    else memcpy(bare, cut[pattern], (size_t)cw * h);
    // (masks drawn by hand for every one of its tiles: tools/tiles/cutmasks)
    bool masked = true;
    for (int ty = (z - h) / 8; ty < z / 8 && masked; ty++)
      for (int tx = x0 / 8; tx < x1 / 8 && masked; tx++) masked = tile_key(tx, ty) >= 0 && cache.has_cmask[tile_key(tx, ty)];
    static uint8_t glow[DIORAMA_MAX_W * 64];
    memset(glow, 0, (size_t)cw * h);
    if (masked) {
      for (int p = 0; p < cw * h; p++) {
        int x = x0 + p % cw, y = z - h + p / cw;
        bare[p] = !cmask_at(tile_key(x / 8, y / 8), x, y, cache.cmask);
        glow[p] = cmask_at(tile_key(x / 8, y / 8), x, y, cache.cglow);
      }
      pattern = 9, forced = 8;
    }
    if (getenv("DWM_CARD_CUTS")) {
      // every way's cut, for tools/tiles/cuts.py: "CARD" x0 x1 z h chosen, the picture, then 7 masks
      static FILE *cf;
      static const void *cf_scene;
      if (!cf || cf_scene != (const void *)v || k == 0) {
        if (cf) fclose(cf);
        cf = fopen(getenv("DWM_CARD_CUTS"), k == 0 ? "wb" : "ab");
        cf_scene = v;
      }
      if (cf) {
        int16_t hd[6] = {(int16_t)x0, (int16_t)x1, (int16_t)z, (int16_t)h, (int16_t)pattern, (int16_t)forced};
        fwrite("CARD", 1, 4, cf), fwrite(hd, 2, 6, cf);
        for (int y = z - h; y < z; y++) fwrite(&v->rgba[y * W + x0], 4, (size_t)cw, cf);
        for (int q = 0; q < 7; q++) fwrite(cut[q], 1, (size_t)cw * h, cf);
        fflush(cf);
      }
    }
    // (neither the colours round it nor the picture beside it explain its edge, and they leave most
    // of it (3f's fires, on burning ground drawn in their own colours): its brightest colour and a
    // pixel round it, the flame. 12-18: not a row of trees, whose front rows fit two fifths)
    if (!forced && cfit * 4 < edge && fits * 4 < edge && by_colour * 100 > cw * h * 85) {
      uint32_t hi = 0;
      for (int p = 0; p < cw * h; p++) {
        uint32_t c = v->rgba[(z - h + p / cw) * W + x0 + p % cw] & 0xffffffu;
        if (lum8(c) > lum8(hi)) hi = c;
      }
      for (int p = 0; p < cw * h; p++) bare[p] = 1;
      for (int p = 0; p < cw * h; p++) {
        if ((v->rgba[(z - h + p / cw) * W + x0 + p % cw] & 0xffffffu) != hi) continue;
        for (int b = -1; b <= 1; b++)
          for (int a = -1; a <= 1; a++) {
            int x = p % cw + a, y = p / cw + b;
            if (x >= 0 && x < cw && y >= 0 && y < h) bare[y * cw + x] = 0;
          }
      }
      pattern = 8;
    }
    // (a hedge's foot, hedge_hang: its trunks alone, the ground and the shadow the game drew on it cut
    // away: carried up the front with them they were a pale band like a stone kerb; 12-22, round 20)
    if (foot) {
      // (the ground is its lightest colour, the shadow on it dots of the next: cut in from the ground up
      // to the trunk's dark outline)
      uint32_t c1 = 0, c2 = 0;
#define FOOT(P) v->rgba[(z - h + (P) / cw) * W + x0 + (P) % cw]
      for (int p = 0; p < cw * h; p++) if (lum8(FOOT(p)) > lum8(c1)) c1 = FOOT(p);
      for (int p = 0; p < cw * h; p++) if (FOOT(p) != c1 && lum8(FOOT(p)) > lum8(c2)) c2 = FOOT(p);
      for (int p = 0; p < cw * h; p++) bare[p] = FOOT(p) == c1;
      hedge_dusk(v, x0, x1, z, h, c1);
      for (bool more = true; more;) {
        more = false;
        for (int p = 0; p < cw * h; p++)
          if (!bare[p] && FOOT(p) == c2 && ((p % cw > 0 && bare[p - 1]) || (p % cw < cw - 1 && bare[p + 1]) || (p >= cw && bare[p - cw]) || (p < cw * (h - 1) && bare[p + cw])))
            bare[p] = 1, more = true;
      }
#undef FOOT
      pattern = 7;
    }
    if (getenv("DWM_CARD_TRACE")) {
      int kept = 0;
      for (int p = 0; p < cw * h; p++) kept += !bare[p];
      fprintf(stderr, "card %d: x %d-%d z %d h %d, ground from x %d, %d background colours, by %s (fits %d, colours %d of %d edge), %d of %d pixels kept, %d pieces\n",
              k, x0, x1, z, h, nx, nbg, (const char *[]){"colour", "pattern", "reference", "edge", "one reference", "under", "outline", "whole", "flame", "mask"}[pattern], fits, cfit, edge, kept, cw * h, pieces);
      for (int q = 0; q < nbg; q++) fprintf(stderr, " %06x", bg[q]);
      fprintf(stderr, " | own:");
      uint32_t own[64];
      int nown = 0;
      for (int p = 0; p < cw * h; p++) {
        uint32_t c = v->rgba[(z - h + p / cw) * W + x0 + p % cw] & 0xffffffu;
        if (!colour_in(c, own, nown) && nown < 64) own[nown++] = c, fprintf(stderr, " %06x", c);
      }
      fprintf(stderr, "\n");
      if (getenv("DWM_CARD_TRACE")[0] == '2')
        for (int y = 0; y < h; y++) {
          for (int x = 0; x < cw; x++) {
            uint32_t c = v->rgba[(z - h + y) * W + x0 + x] & 0xffffffu;
            int q = 0;
            while (q < nown && own[q] != c) q++;
            fputc(bare[y * cw + x] ? '.' : "0123456789abcdefghij"[q % 20], stderr);
          }
          fputc('\n', stderr);
        }
    }
    // (a tile card_under found that is no plain floor (a warp, a grille, water) is not taken: in
    // 2d they lay on the floor beside each pillar as white bars and blue chips, round 16 (its stair
    // rail is labelled). Then the
    // floor beside it, or the plainest floor near it when the side is no floor either; the plainest
    // floor for every card laid carpet under 3b's seats and 0c's planters, round 17)
    // (its cut-away pixels say which floor first: card_ground, 12-22 round 19)
    // (a thing on the floor only: 3f's fires on the roofs keep the roof beside them)
    // (outdoors a thing with a hand mask too: 32's mountains stood on the town wall's stones; round 20)
    bool masked_out = masked && !v->room && !v->oblique && v->card[k].rise == 0;
    bool over_wall = card_over_wall(v, k), on_floor = v->room && !over_wall && (v->card[k].rise == 0 || daises);
    // (32's grass, all of its block: the plainest near its mountains was the town wall's stones; round 20)
    bool named = masked_out && card_ground_label(v, cw / 8 * h / 8);
    for (int t = 0; t < cw / 8 * h / 8 && named; t++) under_at[t][0] = (int16_t)((under_at[t][0] & ~15) + (x0 / 8 + t % (cw / 8)) % 2 * 8), under_at[t][1] = (int16_t)((under_at[t][1] & ~15) + ((z - h) / 8 + t / (cw / 8)) % 2 * 8);
    int ground = !on_floor ? 0 : card_ground_label(v, cw / 8 * h / 8) ? 4 : card_ground(v, x0, x1, z, h, bare, false) ? 1 : card_ground(v, x0, x1, z, h, bare, true) ? 2
               : card_ground_colour(v, x0, x1, z, h, bare) ? 3 : 0;
    if (getenv("DWM_CARD_TRACE") && v->room) {
      fprintf(stderr, "  card %d ground %s:", k, (const char *[]){"by its picture", "by its cut", "by its shades", "by its colour", "by its label"}[ground]);
      for (int t = 0; t < cw / 8 * h / 8; t++) fprintf(stderr, " %d,%d", under_at[t][0] / 8, under_at[t][1] / 8);
      fprintf(stderr, "\n");
    }
    int pf = -2;
    bool glowing = v->room && masked && glowing_tileset();
    uint32_t glow_row[DIORAMA_MAX_W];   // (the row as drawn)
    for (int y = z - h; y < z; y++)
      for (int x = x0; x < x1; x++) {
        int i = y * W + x;
        if (x == x0) memcpy(glow_row, &v->rgba[y * W + x0], (size_t)cw * sizeof *glow_row);
        // (a flame glows: alpha 0xfc, diorama_gl.c draws it bright whatever the light)
        v->foliage_rgba[i] = bare[(y - (z - h)) * cw + x - x0] ? 0 : (v->rgba[i] & 0xffffffu) | (glow[(y - (z - h)) * cw + x - x0] ? 0xfc000000u : 0xfe000000u);
        // (a hedge over its trunks: its leaves go on, the rows behind them again)
        if (foot) {
          v->rgba[i] = y < h ? v->rgba[i] : !leaf_bare[i - h * W] ? v->rgba[i - h * W] : (uint32_t)DIORAMA_MAT_LEAVES << 24;
          continue;
        }
        // (against a wall: the wall come forward, its own picture h rows up; its last row drawn down
        // the box made brown planks behind 4d's braziers, 12-19)
        // (the ground the game draws round the thing, each tile's own (card_under), where one is
        // found: the picture beside it was another card's, or a carpet's border; 12-19)
        // (the floor lit by its flame, as the game draws it round it: materials.txt glowing; under the flame
        // itself the nearest of that; 12-22, round 21)
        if (glowing) {
          const uint8_t *b = bare + (y - (z - h)) * cw, *g = glow + (y - (z - h)) / 8 * 8 * cw;
          int lit = 0, at = -1;
          for (int q = 0; q < 8 * cw; q++) lit += g[q];
          for (int q = 0; q < cw; q++) if (b[q] && (at < 0 || abs(q - x + x0) < abs(at - x + x0))) at = q;
          if (lit >= 8 && at >= 0) { v->rgba[i] = (glow_row[at] & 0xffffffu) | (uint32_t)DIORAMA_MAT_PLAIN << 24; continue; }
        }
        int t = ((y - (z - h)) / 8) * (cw / 8) + (x - x0) / 8, ux = under_at[t][0], uy = under_at[t][1];
        // (nor, in a room, a side that is no floor where none was found: 2a's pillars stood on
        // bricks; 12-22 round 19)
        bool junk = v->room && (ux < 0 ? on_floor : ground < 3 && !plain_ground(v, ux / 8, uy / 8));
        // (on an island in the sky a thing with a hand mask: 04's sign stood on the fence posts' brown ground, a square
        // of it in the grass; 12-22 round 19)
        if (masked_out || (v->leaf_x >= 0 && masked && v->card[k].rise == 0)) junk = (ux < 0 && !masked_out) || (ux >= 0 && !plain_ground(v, ux / 8, uy / 8));
        int sx = nx == CARD_FRONT || nx == CARD_OWN ? x : nx + (x - x0) % 8, sy = nx == CARD_FRONT ? z + (y - (z - h)) % 8 : y;
        // (the floor's pattern is 16 wide: in a room the whole block at the side or in front, where
        // it is all floor; 12-22 round 19)
        if (on_floor && nx != CARD_OWN && x0 % 16 == 0) {
          int fx = nx == CARD_FRONT ? x : (nx & ~15) + x % 16, fy = nx == CARD_FRONT ? (z & ~15) + 16 * (z % 16 != 0) + y % 16 : y;
          if (plain_ground(v, fx / 8, fy / 8) && plain_ground(v, (fx / 8) ^ 1, fy / 8) && plain_ground(v, fx / 8, (fy / 8) ^ 1)) sx = fx, sy = fy;
        }
        bool side_ok = nx != CARD_OWN && sy < v->h && tile_mat(sx / 8, sy / 8) == DIORAMA_TM_NONE && kind[(sy / 8) * (W / 8) + sx / 8] == K_FLOOR;
        if ((junk || (nx == CARD_OWN && ux < 0)) && !side_ok && pf == -2) {
          pf = plain_floor_tile(v, x0 - 48, z - h - 48, x1 + 48, z + 48, true);
          if (pf < 0) pf = plain_floor_tile(v, 0, 0, W, v->h, true);
          if (getenv("DWM_CARD_TRACE")) fprintf(stderr, "  card %d ground: plain floor %d,%d\n", k, pf % (W / 8), pf / (W / 8));
        }
        // (its block's tile at the same place)
        int px_ = pf >= 0 ? pf % (W / 8) : 0, py_ = pf >= 0 ? pf / (W / 8) : 0;
        if (pf >= 0 && plain_ground(v, px_ ^ 1, py_) && !by_water(v, px_ ^ 1, py_)) px_ = (px_ & ~1) + x / 8 % 2;
        if (pf >= 0 && plain_ground(v, px_, py_ ^ 1) && !by_water(v, px_, py_ ^ 1)) py_ = (py_ & ~1) + y / 8 % 2;
        v->rgba[i] = over_wall ? v->rgba[y * W + nx + (x - x0) % 8] : card_back(v, k, x) && y < z - 1 ? v->rgba[(y - h >= 0 ? y - h : z - h - 1) * W + x]
                   : ux >= 0 && !junk ? (v->rgba[(uy + y % 8) * W + ux + x % 8] & 0xffffffu) | (v->rgba[i] & 0xff000000u)
                   : (junk || nx == CARD_OWN) && !side_ok && pf >= 0 ? (v->rgba[(py_ * 8 + y % 8) * W + px_ * 8 + x % 8] & 0xffffffu) | (uint32_t)DIORAMA_MAT_PLAIN << 24
                   : v->rgba[sy * W + sx];
      }
    // (on a room's floor drawn two fifths black or more a shadow shows on its few light pixels alone, as broken
    // dashes: 4f's candelabra cast none; 12-22 round 20)
    long light = 0;   // pixels not black
    for (int p = 0; p < cw * h; p++) light += lum8(v->rgba[(z - h + p / cw) * W + x0 + p % cw]) > lum8(0x202020u);
    v->card[k].no_shadow = v->room && light * 5 < cw * h * 3;
    if (getenv("DWM_CARD_TRACE")) fprintf(stderr, "  card %d ground: %ld%% not black\n", k, light * 100 / (cw * h));
  }
  if (v->cards) v->foliage_version++;
  // a hedge's own ground (leaf_ground, hedge_hang): where its edge was cut round, and under it, the
  // plainest floor block
  if (v->hangs) {
    int pf = plain_floor_tile(v, 0, 0, W, H, false);
    v->hang_x = pf < 0 ? 0 : pf % TWm * 8 & ~15, v->hang_z = pf < 0 ? 0 : pf / TWm * 8 & ~15;
    for (int i = 0; i < W * H && pf >= 0; i++)
      if (leaf_slit[i]) v->rgba[i] = v->rgba[leaf_slit[i - 1] ? i - 2 : i - 1];
      else if (leaf_bare[i] == 2) v->rgba[i] = v->rgba[(v->hang_z + i / W % 16) * W + v->hang_x + i % W % 16];
      else if (leaf_bare[i]) v->rgba[i] = (v->rgba[i] & 0xffffffu) | (uint32_t)DIORAMA_MAT_PLAIN << 24;
  }

  // models (shape_models): where the background was cut away, the ground in front of the model
  for (int k = 0; k < models; k++)
    for (int y = model_at[k].y0; y < model_at[k].y1 && model_at[k].y1 + 8 <= v->h; y++)
      for (int x = model_at[k].x0; x < model_at[k].x1; x++)
        if (model_cut[y * W + x]) v->rgba[y * W + x] = v->rgba[(model_at[k].y1 + (y - model_at[k].y0) % 8) * W + x];
  // props (shape_props): the picture goes to foliage_rgba for the mesh to show (solid as the
  // fronts; clear where its background is cut away), the ground under it becomes the ground in
  // front of it (pave), or keeps the picture lying flat
  for (int k = 0; k < v->props; k++) {
    int x0 = v->prop[k].x, y0 = v->prop[k].z, x1 = x0 + v->prop[k].w, y1 = y0 + v->prop[k].h;
    for (int y = y0; y < y1; y++)
      for (int x = x0; x < x1; x++) {
        int i = y * W + x;
        if (!prop_owns(&diorama_props[v->prop[k].id], (x - x0) / 8, (y - y0) / 8)) continue;
        v->foliage_rgba[i] = model_cut[i] || prop_bare(x, y) ? 0 : (v->rgba[i] & 0xffffffu) | (prop_flame(x, y) ? 0xfc000000u : 0xfe000000u);
      }
    crowd_colours(v, gb, lcdc, colour, &diorama_props[v->prop[k].id], x0, y0, false);
    if (!diorama_props[v->prop[k].id].pave || diorama_props[v->prop[k].id].pave == 3) continue;
    // (beside: the ground to its left, past the other props: 2f's table and stools on their rug; 12-23, round 23)
    if (diorama_props[v->prop[k].id].pave == 4) {
      int xs = x0 - 8;
      for (int j = 0; j < v->props; j++)
        if (xs >= v->prop[j].x && xs < v->prop[j].x + v->prop[j].w && y0 >= v->prop[j].z && y0 < v->prop[j].z + v->prop[j].h) xs = v->prop[j].x - 8, j = -1;
      for (int y = y0; y < y1 && xs >= 0; y++)
        for (int x = x0; x < x1; x++)
          if (prop_owns(&diorama_props[v->prop[k].id], (x - x0) / 8, (y - y0) / 8)) v->rgba[y * W + x] = v->rgba[y * W + xs + (x - x0) % 8];
      continue;
    }
    // the ground in front, unless that is not floor (another post of a fence, the island's edge):
    // then the plainest floor near it
    bool plain = diorama_props[v->prop[k].id].pave == 2;   // (plain floor always: 33's boulders behind a mat)
    bool front = y1 + 8 <= v->h && !plain;
    // (under the tiles of its last row it has: 4d's columns, a brazier in front of the rest; 12-22, round 20)
    for (int x = x0; x < x1 && front; x += 8) front = !prop_owns(&diorama_props[v->prop[k].id], (x - x0) / 8, (y1 - y0) / 8 - 1) || (kind[(y1 / 8) * (W / 8) + x / 8] == K_FLOOR && (v->leaf_x < 0 || role_at(x / 8, y1 / 8) == 'g'));   // (leaves or sky in front: 04)
#define OWN(x, y) prop_owns(&diorama_props[v->prop[k].id], ((x) - x0) / 8, ((y) - y0) / 8)
    int pt = front ? -1 : plain_floor_tile(v, x0 - 48, y0 - 48, x1 + 48, y1 + 48, false);
    if (front) {
      for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
          if (OWN(x, y)) {
            int xs = x;
            for (int d = 8; !OWN(xs, y1 - 1) && d < x1 - x0; d += 8) xs = x - d >= x0 && OWN(x - d, y1 - 1) ? x - d : x + d < x1 && OWN(x + d, y1 - 1) ? x + d : x;
            v->rgba[y * W + x] = v->rgba[(y1 + (y - y0) % 8) * W + xs];
          }
    } else if (pt >= 0) {
      for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
          int tx = pt % (W / 8), ty = pt / (W / 8);
          // (the floor's pattern is a 16 pixel block: its tile at the same place)
          if (plain && plain_ground(v, tx ^ 1, ty)) tx = (tx & ~1) + x / 8 % 2;
          if (plain && plain_ground(v, tx, ty ^ 1)) ty = (ty & ~1) + y / 8 % 2;
          if (OWN(x, y)) v->rgba[y * W + x] = (v->rgba[(ty * 8 + (y - y0) % 8) * W + tx * 8 + (x - x0) % 8] & 0xffffffu) | (uint32_t)DIORAMA_MAT_PLAIN << 24;
        }
      // the wall beside it: the floor's own colour drawn along its edge goes (it stood up as a white
      // strip on the wall's corner; 12-22, round 19)
      uint32_t floor = 0;
      int most = 0;
      for (int a = 0; a < 64 && plain; a++) {
        const uint32_t *t = v->rgba + (pt / (W / 8) * 8) * W + pt % (W / 8) * 8;
        int n = 0;
        for (int b = 0; b < 64; b++) n += ((t[b / 8 * W + b % 8] ^ t[a / 8 * W + a % 8]) & 0xffffffu) == 0;
        if (n > most) most = n, floor = t[a / 8 * W + a % 8] & 0xffffffu;
      }
      for (int y = y0; y < y1 && plain; y++)
        for (int s = -1; s <= 1; s += 2) {
          int x = s < 0 ? x0 - 1 : x1, n = 0;
          if (x < 8 || x >= W - 8 || kind[(y / 8) * (W / 8) + x / 8] != K_WALL) continue;
          while (n < 7 && (v->rgba[y * W + x + s * n] & 0xffffffu) == floor) n++;
          for (int j = 0; j < n; j++) v->rgba[y * W + x + s * j] = v->rgba[y * W + x + s * n];
        }
    }
#undef OWN
  }
  // (with no card on the map nothing said so: 52's crowd stood still; 12-23, round 23)
  if (v->props) v->foliage_version++;
  // a room's walls (upright_walls): the front's rows in foliage_rgba where the picture has them,
  // over the foot (diorama_gl.c draws it as standing furniture: row z - y), the lid the rest n rows
  // back (the rows under the foot were tried first: a card or stand there showed on the wall's
  // front too, 1f's crate twice, round 8)
  // (from the picture as it was: a donor column to the left had its lid's rows there already, light
  // bricks at the foot of 50's wall, 12-22, round 20)
  static uint32_t wall_px[DIORAMA_MAX_W * DIORAMA_MAX_H];
  if (uprights) memcpy(wall_px, v->rgba, (size_t)W * H * sizeof *wall_px);
  for (int u = 0; u < uprights; u++) {
    int x = upright[u].x, a = upright[u].a, b = upright[u].b, n = upright[u].n;
    uint32_t col[DIORAMA_MAX_H];
    for (int r = a; r < b; r++) col[r] = wall_px[(r >= upright[u].b0 && upright[u].donor >= 0 && (tile_mat(x / 8, r / 8) == DIORAMA_TM_CARD || tile_mat(x / 8, r / 8) == DIORAMA_TM_STAND || tile_mat(x / 8, r / 8) == DIORAMA_TM_LOW) ? r * W + upright[u].donor : r * W + x)];
    if (upright[u].low == 2) {
      int x1 = upright[upright[u].donor].x, a1 = upright[upright[u].donor].a;
      if (tile_mat(x1 / 8, a1 / 8) != DIORAMA_TM_NONE || wall_behind(v, x1, a1 + 8) != x1) x1 = x1 >= 16 ? x1 - 16 : x1 + 16;
      for (int r = a < 0 ? 0 : a; r < b; r++) v->foliage_rgba[r * W + x] = (wall_px[(a1 + (r - a < 6 ? r - a + 8 : r - a)) * W + x1] & 0xffffffu) | 0xfe000000u;
      // (its top is the side wall's, on to its front: the corner tile's own turn and the pillars' tops under it stood
      // there as a second, smaller post)
      for (int r = b - 8; r < b && b >= 16; r++) v->rgba[r * W + x] = wall_px[(b - 9) * W + x];
      continue;
    }
    if (upright[u].low) {
      // (its edge, five rows, is on the lid: the pillars go on up in their place. A banner hung on it keeps its
      // picture, the lid behind it the wall's beside it; behind a prop the wall's beside it all over)
      int by = wall_behind(v, x, b - 8), lid = by;
      // (of the same wall: 09's right banner had the corner of the passage on its lid)
      if (by == x && tile_mat(x / 8, a / 8) != DIORAMA_TM_NONE)
        for (int w = 0; w < uprights; w++)
          if (upright[w].low == 1 && upright[w].a == a && (upright[w].x - x) % 8 == 0 && tile_mat(upright[w].x / 8, a / 8) == DIORAMA_TM_NONE &&
              (lid == x || abs(upright[w].x - x) < abs(lid - x))) lid = upright[w].x;
      for (int r = a - 16; r < a && r >= 0 && by != x; r++) v->rgba[r * W + x] = wall_px[r * W + by];
      for (int r = a; r < b; r++) {
        int top = r - (b - 8);
        col[r] = wall_px[(r < a + 6 && (by != x || lid == x) ? r + 8 : r) * W + by];
        v->rgba[r * W + x] = top < 0 ? a > 0 ? v->rgba[(a - 1) * W + x] : 0 : wall_px[(top == 0 ? a : top < 5 ? a + 1 : a + top - 2) * W + lid];
        if (by == x) v->foliage_rgba[r * W + x] = (col[r] & 0xffffffu) | 0xfe000000u;   // (else the prop's picture: it lays the wall itself)
      }
      continue;
    }
    for (int r = upright[u].b0; r < b && upright[u].hid; r++) col[r] = wall_px[(upright[u].b0 - 8 + r % 8) * W + x];
    if (upright[u].bare || upright[u].side) {
      // (its own rows are the card's picture, cut-away pixels and all)
    } else if (v->step[(b - 1) * W + x] == 4)
      for (int r = b - n > 16 ? b - n : 16; r < b; r++) v->foliage_rgba[(r - 16) * W + x] = (col[r] & 0xffffffu) | 0xfe000000u;
    else
      for (int r = a; r < b; r++)
        if (r < upright[u].b0 || !(v->foliage_rgba[r * W + x] >> 24))   // (a torch's flame there stays one)
          v->foliage_rgba[r * W + x] = (col[r] & 0xffffffu) | (v->foliage_rgba[r * W + x] >> 24 == 0xfc && prop_flame(x, r) ? 0xfc000000u : 0xfe000000u);
    int cap = b - n - a < 8 ? b - n - a : 8;
    // (its corner once, where it is: 09's under the black over it; 12-23, round 23)
    bool corner_top = short_tileset() && a > 0 && !upright[u].fwd && b - a >= n + 24;
    int in = corner_top && low_corner(u) ? 8 : 0;
    for (int r = a; r < b; r++) v->rgba[r * W + x] = r < a + in ? v->rgba[(a - 1) * W + x] : col[upright[u].edge ? r : corner_top && r < a + n + 8 ? r - in : r - n >= a ? r - n : cap > 0 ? a + (r - a) % cap : a];
    // (not its whole height forward: its top tile row, the edge drawn in it, then the next one twice)
    int fw = upright[u].fwd;
    for (int r = a + fw; fw && fw < n && r < a + n + 8 && b - n - a >= 16; r++) v->rgba[r * W + x] = col[r - fw];
    // (stood forward: the ground behind it, its last tile row again, where its top rows were)
    // (from the nearest column whose tile there is plain floor: 03's stairs, just above a parapet,
    // were repeated twice down the floor, round 9)
    if (upright[u].fwd) {
      int xs = x;
      // (a card stood on that floor: its own ground, laid already. 37's alcoves had pieces of the carpet's border)
      bool own = a >= 8 && tile_mat(x / 8, (a - 1) / 8) == DIORAMA_TM_CARD;
      for (int d = 0; d <= 64 && a >= 8 && !own; d = d > 0 ? -d : 8 - d) {
        int c = x + d;
        if (c >= 0 && c < W && tile_mat(c / 8, (a - 1) / 8) == DIORAMA_TM_NONE && kind[((a - 1) / 8) * (W / 8) + c / 8] == K_FLOOR) { xs = c; break; }
      }
      for (int r = a; r < a + upright[u].fwd; r++) v->rgba[r * W + x] = v->rgba[(a >= 8 ? a - 8 + (r - a) % 8 : (r - a) % a) * W + xs];
    }
  }
  if (v->upper) upper_colours(v, wall_px);
  for (int k = 0; k < wall_cuts; k++) {
    int x = wall_cut[k].x, a = wall_cut[k].a, n = wall_cut[k].n;
    for (int r = 0; r < 8 && wall_cut[k].how == 2; r++) v->rgba[(a + n + r) * W + x] = v->rgba[(a + r) * W + x];
    for (int r = a; r < a + 8 && wall_cut[k].how == 3; r++) {
      v->foliage_rgba[(r - 8) * W + x] = (v->rgba[r * W + x] & 0xffffffu) | 0xfe000000u;
      // (a warp's swirl before it is no brick of its front: the block's beside it. 3e's swirl stood up the
      // wall again; 12-23, round 23)
      int xs = x;
      for (int d = -16; d <= 16 && r + 8 < v->h && xs == x && block_mats(x / 16, (r + 8) / 16, DIORAMA_TM_FLAT) == 4; d += 32)
        if (x + d >= 0 && x + d < W && kind[(r + 8) / 8 * (W / 8) + (x + d) / 8] == K_FLOOR && tile_mat((x + d) / 8, (r + 8) / 8) == DIORAMA_TM_NONE) xs = x + d;
      v->foliage_rgba[r * W + x] = (v->rgba[(r + 8) * W + xs] & 0xffffffu) | 0xfe000000u;
    }
    for (int r = a; r < a + n && wall_cut[k].how == 4; r++) v->rgba[r * W + x] = (v->rgba[r * W + x] & 0xffffffu) | (uint32_t)DIORAMA_MAT_RAMP << 24;
    for (int r = a; r < a + n && wall_cut[k].how == 1; r++) v->rgba[r * W + x] = v->rgba[(a - 1) * W + x];
    for (int r = a; r < a + n && wall_cut[k].how == 5; r++) v->rgba[r * W + x] = (v->rgba[r * W + x] & 0xffffffu) | (uint32_t)DIORAMA_MAT_LEDGE << 24;
  }
  // (a front's free end: the floor's light colour the game drew round its corner, up to 4 pixels, takes
  // the wall 8 pixels further in: 42's rocks had a white sliver down each end; not where that colour is
  // in the front's middle or along its foot, 07's rounded bark; 12-22, round 20)
  for (int u0 = 0; u0 < uprights; u0++) {
    int b = upright[u0].b, n = upright[u0].n, x0 = upright[u0].x, x1 = x0;
    if (upright_beside(u0, -1) >= 0) continue;
    for (int u = u0; u >= 0; u = upright_beside(u, 1)) x1 = upright[u].x + 1;
    if (x1 - x0 < 24 || b >= v->h || v->step[(b - 1) * W + x0] != 3) continue;
    uint32_t light = 0;
    for (int y = b; y < b + 8 && y < v->h; y++)
      for (int x = x0; x < x1; x++)
        if (kind[(y / 8) * (W / 8) + x / 8] == K_FLOOR && lum8(v->rgba[y * W + x] & 0xffffffu) > lum8(light)) light = v->rgba[y * W + x] & 0xffffffu;
    // (its own palette's cream may be another shade)
#define LIGHT(y, x) (lum8(v->foliage_rgba[(y) * W + (x)] & 0xffffffu) * 10 > lum8(light) * 8)
    int in = 0;
    for (int y = b - n; y < b; y++)
      for (int x = x0 + 4; x < x1 - 4; x++) in += v->step[(b - 1) * W + x] == 3 && LIGHT(y, x);
    if (!light || in * 50 > n * (x1 - x0 - 8)) continue;
    for (int e = 0; e < 2; e++) {
      int xe = e ? x1 - 1 : x0, d = e ? -1 : 1, xo = xe - d;
      if (xo >= 0 && xo < W && v->height[(b - 1) * W + xo] >= n) continue;
      bool own = true;   // (not where a card's picture is in those rows)
      for (int k = 0; k < 12 && own; k++) own = v->step[(b - 1) * W + xe + d * k] == 3;
      if (!own) continue;
      for (int y = b - n; y < b; y++) {
        int w = 0;
        for (int k = 0; k < 4; k++)
          if (LIGHT(y, xe + d * k)) w = k + 1;
        for (int k = 0; k < w; k++) v->foliage_rgba[y * W + xe + d * k] = v->foliage_rgba[y * W + xe + d * (k + 8)];
      }
    }
  }
#undef LIGHT
  for (int k = 0; k < corners; k++) {
    if (corner[k].pat < 0) continue;
    int x = corner[k].x, z = corner[k].z, px = v->side_pat[corner[k].pat].x + x % 16, pz = v->side_pat[corner[k].pat].z, ph = v->side_pat[corner[k].pat].h;
    // (the half of that piece in the palette of the wall's top: 0f's log ended on a patch of pale stone)
    int own = tile_pal(x / 8, (z - 1) / 8);
    if (tile_pal(px / 8, pz / 8 - 1) != own && tile_pal(px / 8 ^ 1, pz / 8 - 1) == own) px ^= 8;
    const uint32_t *from = v->side_pat[corner[k].pat].facade ? v->foliage_rgba : v->rgba;
    for (int y = 0; y < corner[k].n && z - 1 - y >= 0; y++) v->foliage_rgba[(z - 1 - y) * W + x] = (from[(pz - 1 - y % ph) * W + px] & 0xffffffu) | 0xfe000000u;
  }
  if (uprights || wall_cuts) v->foliage_version++;
  // (flat.glow: a swirl's dashed outline, a pixel of it black, a pixel blue, was a ragged fringe beside the
  // water: the blue all round; 2d, 12-22, round 20)
  for (int by = 0; by + 16 <= v->h && v->room; by += 16)
    for (int bx = 0; bx + 16 <= W; bx += 16) {
      bool glow = true;
      for (int q = 0; q < 4 && glow; q++) glow = tile_mat(bx / 8 + q % 2, by / 8 + q / 2) == DIORAMA_TM_FLAT && tile_key(bx / 8 + q % 2, by / 8 + q / 2) >= 0 && cache.cut[tile_key(bx / 8 + q % 2, by / 8 + q / 2)] == 3;
      if (!glow) continue;
      uint32_t line = 0;
      int most = 0;
#define RIM(q) v->rgba[(by + ((q) < 16 ? 0 : (q) < 32 ? 15 : (q) & 15)) * W + bx + ((q) < 32 ? (q) & 15 : (q) < 48 ? 0 : 15)]
      for (int q = 0; q < 64; q++) {
        uint32_t c = RIM(q) & 0xffffffu;
        int n = 0;
        for (int k = 0; k < 64; k++) n += (RIM(k) & 0xffffffu) == c;
        if (n > most && lum8(c) > 24) most = n, line = c;
      }
      for (int q = 0; q < 64 && most; q++) RIM(q) = line;
#undef RIM
      for (int y = by; y < by + 16; y++)
        for (int x = bx; x < bx + 16; x++) v->rgba[y * W + x] = (v->rgba[y * W + x] & 0xffffffu) | (uint32_t)DIORAMA_MAT_GLOW << 24;
    }
  // (a pillar right in front of a warp: upright it hid half the swirl and who stands on it, where the drawing's
  // top only touches it. It stands four rows further forward and is four rows of its shaft shorter, those
  // that come again under them; 2c, 12-22, round 20)
  for (int k = 0; k < v->cards && v->room; k++) {
    int x0 = v->card[k].x0, x1 = v->card[k].x1, z = v->card[k].z, h = v->card[k].h, top = z - h;
    v->card[k].cut_n = 0;
    if (v->card[k].back < 0) v->card[k].back = 0;
    if ((h != 32 && h != 16) || x1 - x0 != 16 || top < 16 || x0 % 16 || top % 16 || z + 6 > v->h || block_mats(x0 / 16, top / 16 - 1, DIORAMA_TM_FLAT) != 4) continue;
    bool room = true;
    // (a small one, 34's fir, has no rows to spare: only further forward; 12-23, round 23)
    if (h == 16) {
      // (a swirl's four tiles come one after another; not 4d's ground behind its braziers)
      int t0 = tile_key(x0 / 8, top / 8 - 2);
      if (tile_key(x0 / 8 + 1, top / 8 - 2) != t0 + 1 || tile_key(x0 / 8, top / 8 - 1) != t0 + 2 || tile_key(x0 / 8 + 1, top / 8 - 1) != t0 + 3) continue;
      for (int x = x0; x < x1 && room; x++) room = v->height[(z + 5) * W + x] == 0 && v->height[(top - 1) * W + x] == 0;
      if (room) v->card[k].back = -6;
      continue;
    }
    for (int x = x0; x < x1 && room; x++) room = v->height[(z + 3) * W + x] == 0 && v->height[(top - 1) * W + x] == 0;
    if (!room) continue;
    long best = -1;
    for (int y = 8; y + 8 <= h - 8; y++) {
      long d = 0;
      for (int i = 0; i < 4 * 16; i++) {
        uint32_t p = v->foliage_rgba[(top + y + i / 16) * W + x0 + i % 16], q = v->foliage_rgba[(top + y + 4 + i / 16) * W + x0 + i % 16];
        d += (p >> 24 != 0) != (q >> 24 != 0) ? 255 : p >> 24 ? labs((long)lum8(p & 0xffffffu) - (long)lum8(q & 0xffffffu)) : 0;
      }
      if (best < 0 || d < best) best = d, v->card[k].cut_y = (int8_t)y;
    }
    v->card[k].cut_n = 4, v->card[k].back = -4;
    if (getenv("DWM_UPRIGHT_TRACE")) fprintf(stderr, "card before a warp x %d z %d: rows %d-%d out (%ld)\n", x0, z, v->card[k].cut_y, v->card[k].cut_y + 3, best);
  }
  // (a thing over the front wall, 1f's perches, stands clear of it, four rows in front, in the light; on the wall
  // close round it, as the camera sees them, a dark line of shade: flush with the wall, its foot in the
  // wall's shadow, each looked painted across its top and front; round 21)
  for (int k = 0; k < v->cards; k++) {
    if (!card_over_wall(v, k)) continue;
    enum { CLEAR = 4 };
    int x0 = v->card[k].x0, x1 = v->card[k].x1, z = v->card[k].z, h = v->card[k].h, ty = z / 8 - 1;
    v->card[k].back = -CLEAR;
    while (ty > 0 && kind[(ty - 1) * (W / 8) + v->card[k].side / 8] == K_WALL) ty--;
    for (int r = ty * 8; r < z; r++)
      for (int x = x0 > 3 ? x0 - 3 : 0; x < x1 + 3 && x < W; x++) {
        // (the row of its picture in front of the wall's top there: the camera looks down at 56 degrees)
        float up = 0.829f * (float)(z - 2 + CLEAR - r) + 0.559f * v->height[r * W + x], best = 99;
        for (int dy = -3; dy <= 3; dy++)
          for (int dx = -3; dx <= 3; dx++) {
            int cx = x + dx, cy = z - 1 - (int)up + dy;
            if (cx < x0 || cx >= x1 || cy < z - h || cy >= z || !(v->foliage_rgba[cy * W + cx] >> 24)) continue;
            best = fminf(best, sqrtf((float)(dx * dx + dy * dy)));
          }
        float d = 0.45f + 0.55f * fminf(best / 3.2f, 1);
        uint32_t c = v->rgba[r * W + x], o = c & 0xff000000u;
        for (int b = 0; b < 24; b += 8) o |= (uint32_t)((float)(c >> b & 255) * d) << b;
        v->rgba[r * W + x] = o;
      }
  }
  // a counter (raise_counters): its front, its top further forward, the floor behind it
  for (int k = 0; k < counters; k++) {
    int x = counter[k].x, a = counter[k].a, b = counter[k].b;
    for (int y = 0; y < COUNTER_H; y++) v->foliage_rgba[(b - 1 - y) * W + x] = (v->rgba[(b - 1 - y * COUNTER_F / COUNTER_H) * W + x] & 0xffffffu) | 0xfe000000u;
    for (int z = b - 1; z >= a + COUNTER_F; z--) v->rgba[z * W + x] = v->rgba[(z - COUNTER_F) * W + x];
    if (counter[k].behind)
      for (int z = a; z < a + COUNTER_F; z++) v->rgba[z * W + x] = v->rgba[(a >= 16 ? z - 16 : z - 8) * W + x];
  }
  // (behind a card over a dais's steps they go on as beside it)
  for (int k = 0; k < daises; k++)
    for (int z = dais[k].z0; z < dais[k].z1; z++)
      for (int x = dais[k].x0; x < dais[k].x1; x++) {
        // (its steps only, not its flat top: 48's braziers on the upper terrace's floor stood on
        // the steps beside them; 12-22, round 20)
        int xs = x;
        if (dais[k].cut_x && x >= dais[k].cut_x && z >= dais[k].cut_z) continue;   // (it ends there: the floor)
        if (!dais[k].down && x - dais[k].x0 >= 16 && dais[k].x1 - x > 16 && dais[k].z1 - z > 16) continue;
        while (tile_mat(x / 8, z / 8) == DIORAMA_TM_CARD && xs >= dais[k].x0 && tile_mat(xs / 8, z / 8) != DIORAMA_TM_DAIS) xs -= 8;
        if (xs >= dais[k].x0) v->rgba[z * W + x] = v->rgba[z * W + xs];
      }
  if (counters) v->foliage_version++;
  dais_colours(v);
  // a shaft's wall (raise_shaft): its rows upright on its front, dark on top
  if (v->shaft) {
    for (int x = shaft_x0 - 8; x < shaft_x1 + 8; x++) {
      bool rim = x < shaft_x0 || x >= shaft_x1;
      for (int z = 0; z < v->shaft + (rim ? 16 : 0); z++) {
        // (its top fades into the dark: it goes on up)
        uint32_t c = v->rgba[z * W + x], f = 0;
        for (int b = 0; b < 24; b += 8) f |= ((c >> b & 255) * (uint32_t)(z < 16 ? z : 16) / 16) << b;
        v->foliage_rgba[z * W + x] = f | 0xfe000000u;
        if (z < v->shaft - SHAFT_D) v->rgba[z * W + x] = v->rgba[0];
        else if (z < v->shaft || rim) v->rgba[z * W + x] = (uint32_t)DIORAMA_MAT_PLAIN << 24;
      }
    }
    v->foliage_version++;
  }
  if (v->oblique && v->wall_rows) cave_wall(v);
  v->colours_version++;
  // DWM_DIORAMA_RGBA_DUMP=FILE: w, h (16 bits), the ground's picture and foliage_rgba (32 bits a pixel)
  const char *cdump = getenv("DWM_DIORAMA_RGBA_DUMP");
  if (cdump) {
    FILE *f = fopen(cdump, "wb");
    if (f) {
      uint16_t hdr[2] = {(uint16_t)W, (uint16_t)v->h};
      fwrite(hdr, 2, 2, f);
      fwrite(v->rgba, 4, (size_t)W * v->h, f);
      fwrite(v->foliage_rgba, 4, (size_t)W * v->h, f);
      fclose(f);
    }
  }
}

// --- sprites ----------------------------------------------------------------------------------------

// sx, sy: on the map; fx, fy: the fraction of a pixel the figure is further on (the game keeps
// positions in 256ths and draws them rounded down)
// vram, pal: another screen's people (diorama/world.h) are drawn with that screen's sprite tiles and
// palettes; NULL: the machine's own
static float member_x[4], member_z[4];   // where the party stands (fraction_of)
typedef struct { int sx, sy, h; uint8_t tile, attr; float fx, fy; int list, member; const uint8_t *vram[2]; const uint16_t *pal; } RawSprite;

static int find_root(int *p, int a) {
  while (p[a] != a) a = p[a] = p[p[a]];
  return a;
}

static bool ui_at(const DioramaScene *v, int x, int y) {
  if (x < 0 || y < 0 || x >= 160 || y >= 144) return false;
  return v->ui_mask[y * 160 + x] != 0;
}

// A list of sprites in OAM's format and the view they were placed in. `screen`: it is what the
// screen shows (the status bar's and a window's sprites are left out).
// member: which figure each piece belongs to, when that is known (the party); else NULL and the
// pieces are grouped by where they are
typedef struct { const uint8_t *oam; int count, cam_x, cam_y; bool screen; const float *fx, *fy; const int8_t *member; } SpriteList;

static bool walls_at(const DioramaScene *v, int x, int z) {
  return v->w > 0 && x >= 0 && x < v->w && z >= 0 && z < v->h &&
         (kind[(z / 8) * (v->w / 8) + x / 8] == K_WALL || tile_mat(x / 8, z / 8) == DIORAMA_TM_CARD || prop_own[z * v->w + x] || v->height[z * v->w + x] > 4);
}
static bool script_leap;        // a script walks the player straight over a room's walls (scene_build); a hop from the tables: script_hops

// Whoever hops, leaps away or flies in for a script (12-23, round 23). The game moves their Y up the picture; taken
// as a place on the ground that put them back into whatever stands behind them (a farm girl's hop, in the fence).
// Each of the script's movement slots ($d8e9: active, step, type, object; slot 0 the player) adds a table's entry a
// frame (04:4745, types: scripts_events.md), so how high they are is what of the table is done (a hop, a leap away),
// or what is left of it (flying in, it ends on the ground). A leap away is held where it ended until they are hidden.
typedef struct { int x, y, up; } Hop;   // where on the ground, how high over it
static Hop hop[8];
static int hops;
static void script_hops(GB *gb) {
  static struct { int y, up; } held[8];
  static const uint16_t in[4] = {0x4df3, 0x4e95, 0x4f37, 0x4fd9};
  static const uint16_t away[10] = {0x5144, 0x5156, 0x5178, 0x51aa, 0x51ec, 0x523e, 0x52a0, 0x5312, 0x5394, 0x5426};
  hops = 0;
  if (!rd(gb, 0xd8d7) || gb->rom_size < 0x14000) { memset(held, 0, sizeof held); return; }
  for (int k = 0; k < 8; k++) {
    uint16_t s = (uint16_t)(0xd8e9 + 8 * k), at = 0;
    int step = rd(gb, (uint16_t)(s + 1)), type = rd(gb, (uint16_t)(s + 2)), obj = k ? rd(gb, (uint16_t)(s + 3)) : 0;
    if (k && (obj < 1 || obj > 8)) { held[k].up = 0; continue; }
    uint16_t o = (uint16_t)(0xd7d2 + (obj - 1) * 32 + 0x18);
    int x = k ? rd16(gb, o) : rd16(gb, H_PLAYER_X), y = k ? rd16(gb, (uint16_t)(o + 2)) : rd16(gb, H_PLAYER_Y), up = 0;
    if (rd(gb, s)) {
      int a = rd(gb, 0xd8e3), b = rd(gb, 0xd8e4);
      bool left_over = type == 0x15 || type == 0x16, off = type == 0x17 || type == 0x18;
      if (left_over) at = in[b >= 1 && b <= 3 ? b - 1 : 3], step = step ? step : (10 - a) * 8 + 1;
      else if (off) at = away[a >= 1 && a <= 9 ? a - 1 : 9];
      else if (k) at = type == 1 ? 0x4770 : type == 4 ? 0x485d : type == 9 ? 0x4a0a : 0;
      else at = type == 1 ? 0x4770 : type == 4 ? 0x485d : type == 7 ? 0x494c : type == 0x1a ? 0x55ca : 0;
      const uint8_t *t = &gb->rom[0x10000 + at - 0x4000];
      for (int i = 0; at && i < 128 && t[i * 2] != 0x80; i++) {
        int d = (int16_t)(t[i * 2] | t[i * 2 + 1] << 8);
        if (left_over ? i >= step : i < step) up += left_over || off ? d : -d;
      }
      held[k].y = y, held[k].up = off ? up : 0;
    } else if (held[k].up && held[k].y == y) up = held[k].up;
    else held[k].up = 0;
    if (up > 0) hop[hops++] = (Hop){x, y + up, up};
  }
}

// A scene's people on their way over the edge of the game's screen (the climb up the tree): the game has no sprites
// for what is outside it, so they lost their heads and then went, in the middle of a picture that shows the ladder
// going on. Each keeps its last whole figure there. Positions: the player's, and the object records' ($d7d2).
// 12-23, round 23
static int whole_at_edge(GB *gb, RawSprite *raw, int n, int cam_x, int cam_y) {
  static struct { int n, map, who; RawSprite p[4]; } kept[9];
  if (!rd(gb, 0xd8d7) || rd(gb, 0xc969) || script_leap) return n;     // (a floor's belts are scripts too)
  // (whoever is whole first: the kidnapped sister waits a step off the screen, and took half the creature's pieces)
  bool taken[DIORAMA_SPRITES_MAX] = {false}, all[9] = {false};
  for (int pass = 0; pass < 2; pass++)
  for (int k = 0; k < 9; k++) {
    uint16_t o = (uint16_t)(0xd7d2 + (k - 1) * 32);
    if (k && rd(gb, o) == 0xff) break;     // (the list's end)
    if (pass && all[k]) continue;
    if (k && (rd(gb, o) & 0x40)) { kept[k].n = 0; continue; }
    int x = k ? rd16(gb, (uint16_t)(o + 0x18)) : rd16(gb, H_PLAYER_X), y = k ? rd16(gb, (uint16_t)(o + 0x1a)) : rd16(gb, H_PLAYER_Y);
    int in[DIORAMA_SPRITES_MAX], m = 0, area = 0;
    for (int i = 0; i < n; i++) {
      int foot = raw[i].sy + raw[i].h;
      if (!taken[i] && raw[i].list == 0 && raw[i].member <= (k ? -1 : 0) && abs(raw[i].sx + 4 - x) <= 7 && foot > y - 5 && foot <= y + 11) in[m++] = i, area += raw[i].h;
    }
    int who = k ? rd(gb, (uint16_t)(o + 1)) : 0;
    if (!pass && area < 32) continue;
    if (!pass) for (int i = 0; i < m; i++) taken[in[i]] = true;
    all[k] = !pass;
    int l = x - 8 - cam_x, r = x + 8 - cam_x, t = y - 8 - cam_y, b = y + 8 - cam_y;
    if (l >= 0 && r <= 160 && t >= 0 && b <= 128) {
      if (area == 32 && m <= 4) {
        kept[k].n = m, kept[k].map = rd(gb, 0xc968), kept[k].who = who;
        for (int i = 0; i < m; i++) kept[k].p[i] = raw[in[i]], kept[k].p[i].sx -= x, kept[k].p[i].sy -= y;
      }
      continue;
    }
    if (r < -16 || l > 176 || b < -16 || t > 144 || area >= 32) continue;
    // (coming in, never seen whole yet: not a strip of it in the middle of the room, nothing until it is whole)
    bool known = kept[k].n && kept[k].map == rd(gb, 0xc968) && kept[k].who == who;
    if (!known) kept[k].n = 0;
    // (in the same place in the list: the order of figures on one spot)
    int at = m ? in[0] : n, add = kept[k].n;
    for (int i = m - 1; i >= 0; i--) n--, memmove(&raw[in[i]], &raw[in[i] + 1], (size_t)(n - in[i]) * sizeof *raw), memmove(&taken[in[i]], &taken[in[i] + 1], (size_t)(n - in[i]));
    if (n + add > DIORAMA_SPRITES_MAX) return n;
    memmove(&raw[at + add], &raw[at], (size_t)(n - at) * sizeof *raw), memmove(&taken[at + add], &taken[at], (size_t)(n - at)), n += add;
    for (int i = 0; i < add; i++) taken[at + i] = true;
    for (int i = 0; i < add; i++) raw[at + i] = kept[k].p[i], raw[at + i].sx += x, raw[at + i].sy += y;
  }
  return n;
}

// A gate floor's treasure boxes (12-24): the game draws them as sprites, tiles $18-$1f in palette 0, whose shut
// picture reads as half open. Both HD displays draw the red chest there from the game's own list (four bytes a
// box: flags, contents or the frames an opened one has left, column, row): shut, open while its lid is up (the
// message, or a full bag), then blinking out, slower than the game's every other frame.
enum { W_TREASURES = 0xd793, TREASURE_BOX = 0x78, TREASURE_OPENED = 0x80, TREASURE_LID_UP = 0x20 };
static bool chest_sprite(GB *gb, uint8_t tile, uint8_t attr) { return tile >= 0x18 && tile < 0x20 && !(attr & 7) && rd(gb, W_CUR_MAP_IS_FLOOR); }
static void floor_chests(DioramaScene *v, GB *gb) {
  typeof(v->chest[0]) now[8];
  memset(now, 0, sizeof now);
  int n = 0;
  for (int i = 0; i < 8 && rd(gb, W_CUR_MAP_IS_FLOOR); i++) {
    uint16_t e = (uint16_t)(W_TREASURES + i * 4);
    uint8_t f = rd(gb, e), left = rd(gb, (uint16_t)(e + 1));
    if (f == 0xff) break;
    if (!(f & TREASURE_BOX) || ((f & TREASURE_OPENED) && (!left || (left <= 16 && !(left & 4))))) continue;
    int x = rd(gb, (uint16_t)(e + 2)) * 16, z = rd(gb, (uint16_t)(e + 3)) * 16;
    if (x + 16 > v->w || z + 16 > v->h) continue;
    now[n].x = (int16_t)x, now[n].z = (int16_t)z, now[n++].open = (f & (TREASURE_OPENED | TREASURE_LID_UP)) != 0;
  }
  if (n == v->chests && !memcmp(now, v->chest, sizeof now)) return;
  memcpy(v->chest, now, sizeof now);
  v->chests = n;
  v->chest_version++;
}
static void chest_colours(DioramaScene *v, DioramaColour colour) {
  uint32_t rgb[CHEST_COLOURS];
  for (int i = 0; i < CHEST_COLOURS; i++) {
    uint8_t c[3];
    colour(chest_colour[i], c);
    rgb[i] = (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
  }
  if (!memcmp(rgb, v->chest_rgb, sizeof rgb)) return;
  memcpy(v->chest_rgb, rgb, sizeof rgb);
  v->props_version++, v->chest_version++;
}

static void build_sprites(DioramaScene *v, GB *gb, uint8_t lcdc, const SpriteList *lists, int nlists, DioramaColour colour) {
  v->sprites = 0;
  floor_chests(v, gb);
  memset(v->atlas, 0, sizeof v->atlas);
  script_hops(gb);
  // sprites are switched off mid-frame for the status bar, so LCDC after the frame says off
  int h = (lcdc & 0x04) ? 16 : 8;
  static RawSprite raw[DIORAMA_SPRITES_MAX];
  int n = 0;
  for (int l = 0; l < nlists; l++)
    for (int i = 0; i < lists[l].count && n < DIORAMA_SPRITES_MAX; i++) {
      const uint8_t *e = &lists[l].oam[i * 4];
      if (e[0] == 0 || e[0] >= 160 || e[1] == 0 || e[1] >= 168) continue;
      if (chest_sprite(gb, e[2], e[3])) continue;
      int sx = e[1] - 8, sy = e[0] - 16;
      if (lists[l].screen) {
        if (sy >= SCREEN_H) continue;                          // the status bar's
        if (ui_at(v, sx + 4, sy + h / 2)) continue;            // a window's (a cursor)
        // (a scene's leap up off the screen, Terry's into the drawer: his boots hung over the wall; 12-23)
        if ((script_leap || hops) && sy + h <= 0) continue;
      }
      raw[n++] = (RawSprite){lists[l].cam_x + sx, lists[l].cam_y + sy, h, e[2], e[3],
                             lists[l].fx ? lists[l].fx[i] : 0, lists[l].fy ? lists[l].fy[i] : 0, l,
                             lists[l].member ? lists[l].member[i] : -1, {NULL, NULL}, NULL};
    }
  if (!v->flat && nlists > 0 && lists[0].screen && n) n = whole_at_edge(gb, raw, n, lists[0].cam_x, lists[0].cam_y);
  // the other screens' people, each screen's in its own list after the game's
  const WorldGhost *wg = NULL;
  world_actors_once = !v->flat;
  int ng = world_current(gb) ? world_ghosts(&wg) : 0;
  for (int k = 0; k < ng; k++)
    for (int i = 0; i < wg[k].n && n < DIORAMA_SPRITES_MAX; i++) {
      const WorldSprite *e = &wg[k].spr[i];
      raw[n++] = (RawSprite){e->x, e->y, wg[k].tall ? 16 : 8, e->tile, e->attr, 0, 0, 2 + k, -1,
                             {wg[k].vram[0], wg[k].vram[1]}, wg[k].ob_pal};
    }
  // (DWM_NO_PEOPLE=1: the party alone, for a picture of a throne whole)
  static int alone = -1;
  if (alone < 0) alone = getenv("DWM_NO_PEOPLE") != NULL;
  if (alone) {
    int m = 0;
    for (int i = 0; i < n; i++) if (raw[i].member >= 0) raw[m++] = raw[i];
    n = m;
  }
  // A figure's sprites follow each other in OAM and fit in about 16 x 16 (the player, a follower,
  // a person). The party's are known by member (fraction_of). Anyone else's: each sprite joins the
  // figure before it when it touches it and the figure stays that small, otherwise it starts the
  // next (people walking in a line touch too, so touching alone would stack them into one tower).
  static int parent[DIORAMA_SPRITES_MAX], foot[DIORAMA_SPRITES_MAX];
  int g = -1, gx0 = 0, gy0 = 0, gx1 = 0, gy1 = 0, member_root[2][4];
  memset(member_root, 0xff, sizeof member_root);
  for (int i = 0; i < n; i++) {
    const RawSprite *r = &raw[i];
    int x0 = r->sx, y0 = r->sy, x1 = r->sx + 8, y1 = r->sy + r->h;
    // a party member's pieces are known: they all make one figure
    if (r->member >= 0 && r->list < 2) {
      int *m = &member_root[r->list][r->member & 3];
      parent[i] = *m >= 0 ? *m : (*m = i);
      g = -1;
      continue;
    }
    // others: touching, and the figure stays about 16 x 16 (some are drawn a pixel wider)
    bool join = g >= 0 && x0 <= gx1 && gx0 <= x1 && y0 <= gy1 && gy0 <= y1 &&
                (x1 > gx1 ? x1 : gx1) - (x0 < gx0 ? x0 : gx0) <= 18 && (y1 > gy1 ? y1 : gy1) - (y0 < gy0 ? y0 : gy0) <= 18;
    if (join) {
      parent[i] = g;
      if (x0 < gx0) gx0 = x0;
      if (y0 < gy0) gy0 = y0;
      if (x1 > gx1) gx1 = x1;
      if (y1 > gy1) gy1 = y1;
    } else {
      parent[i] = g = i;
      gx0 = x0, gy0 = y0, gx1 = x1, gy1 = y1;
    }
  }
  // A big monster on a prop (1b's on its throne) is several figures of 16 x 16 by the rule above: one
  // whose feet are at the head of a figure standing on a prop (or a little off it: its crown bounces)
  // is the rest of it, on the same feet. Its feet stay planted (big, below) as it squashes and stretches:
  // moving to and fro by those pixels took it in and out of the wall's shade
  // (each stood on the prop's top at its own feet, the head on the throne's back; round 19, 12-22)
  static bool big[DIORAMA_SPRITES_MAX], walled[DIORAMA_SPRITES_MAX];   // (walled: its seat is a wall's picture)
  memset(big, 0, sizeof big[0] * (size_t)n), memset(walled, 0, sizeof walled[0] * (size_t)n);
  // (and any drawn as one picture, three tiles or more in a row, which nobody of 16 x 16 is: all that touches it in its
  // colours is one figure. In pieces, 43's demon and 3c's dragon were squashed into the ground, 46's king had his hat
  // behind the throne's cushion and 4b's a horn off the map's edge; round 23)
  for (int i = 0; i + 2 < n; i++) {
#define NEXT(a, b) (raw[b].list == raw[a].list && raw[b].member < 0 && raw[b].sy == raw[a].sy && raw[b].attr == raw[a].attr && \
                    abs(raw[b].sx - raw[a].sx) == 8 && raw[b].tile == raw[a].tile + (raw[a].h == 16 ? 2 : 1))
    if (raw[i].member >= 0 || !NEXT(i, i + 1) || !NEXT(i + 1, i + 2) || raw[i].sx == raw[i + 2].sx || big[find_root(parent, i)]) continue;
#undef NEXT
    static bool in[DIORAMA_SPRITES_MAX];
    memset(in, 0, sizeof in[0] * (size_t)n);
    in[i] = true;
    for (int more = 1; more;) {
      more = 0;
      for (int j = 0; j < n; j++) {
        if (in[j] || raw[j].member >= 0 || raw[j].list != raw[i].list || (raw[j].attr & 7) != (raw[i].attr & 7)) continue;
        for (int k = 0; k < n && !in[j]; k++)
          if (in[k] && raw[j].sx <= raw[k].sx + 9 && raw[k].sx <= raw[j].sx + 9 && raw[j].sy <= raw[k].sy + raw[k].h + 1 && raw[k].sy <= raw[j].sy + raw[j].h + 1) in[j] = true, more = 1;
      }
    }
    for (int j = 0; j < n; j++) if (in[j]) parent[j] = i;
    big[i] = true;
  }
  for (int pass = 0, again = v->props > 0 || (v->room && !v->oblique); again && pass < 16; pass++) {
    again = 0;
    static int bx0[DIORAMA_SPRITES_MAX], by0[DIORAMA_SPRITES_MAX], bx1[DIORAMA_SPRITES_MAX], by1[DIORAMA_SPRITES_MAX];
    for (int j = 0; j < n; j++) bx0[j] = by0[j] = 1 << 20, bx1[j] = by1[j] = -(1 << 20);
    for (int j = 0; j < n; j++) {
      int r = find_root(parent, j);
      if (raw[j].sx < bx0[r]) bx0[r] = raw[j].sx;
      if (raw[j].sy < by0[r]) by0[r] = raw[j].sy;
      if (raw[j].sx + 8 > bx1[r]) bx1[r] = raw[j].sx + 8;
      if (raw[j].sy + raw[j].h > by1[r]) by1[r] = raw[j].sy + raw[j].h;
    }
    for (int a = 0; a < n && !again; a++) {
      int x = (bx0[a] + bx1[a]) / 2, z = by1[a] - 3;
      if (parent[a] != a || raw[a].member >= 0 || x < 0 || x >= v->w || z < 0 || z >= v->h) continue;
      // (or its feet are on a throne drawn as a room's wall, 47, 49, 4d: its head stayed where its own
      // feet are as the rest came forward, and a line of the throne showed through it; 12-22, round 21)
      int m = tile_mat(x / 8, z / 8);
      if (!prop_own[z * v->w + x] && !(v->room && !v->oblique && kind[(z / 8) * (v->w / 8) + x / 8] == K_WALL && (m == DIORAMA_TM_NONE || m == DIORAMA_TM_INSET))) continue;
      for (int b = 0; b < n && !again; b++) {
        if (b == a || parent[b] != b || raw[b].member >= 0 || raw[b].list != raw[a].list) continue;
        bool head = by1[b] >= by0[a] - 6 && by1[b] <= by1[a] - 6 && bx0[b] <= bx1[a] - 4 && bx1[b] >= bx0[a] + 4;
        // (its feet are several figures side by side)
        bool beside = big[a] && by1[b] > by1[a] - 6 && by1[b] < by1[a] + 6 && bx0[b] <= bx1[a] && bx1[b] >= bx0[a];
        if (!head && !beside) continue;
        parent[b] = a;
        big[a] = true, walled[a] |= !prop_own[z * v->w + x];
        again = 1;
      }
    }
  }
  if (getenv("DWM_FIG_TRACE")) for (int i = 0; i < n; i++) fprintf(stderr, "raw %d x %d y %d h %d tile %02x attr %02x list %d member %d parent %d\n", i, raw[i].sx, raw[i].sy, raw[i].h, raw[i].tile, raw[i].attr, raw[i].list, raw[i].member, find_root(parent, i));
  // the figures' order in their list: the first in OAM on top where they overlap (a follower
  // walking through the player, the party a little closer than 16 pixels walking sideways). The
  // depth from the feet alone swaps with their fractions of a pixel from frame to frame: flicker.
  static int later[DIORAMA_SPRITES_MAX];
  for (int i = 0; i < n; i++) {
    later[i] = 0;
    if (parent[i] != i) continue;
    for (int j = i + 1; j < n; j++) later[i] += parent[j] == j && raw[j].list == raw[i].list;
  }
  static int left[DIORAMA_SPRITES_MAX], right[DIORAMA_SPRITES_MAX], leaf[DIORAMA_SPRITES_MAX], water_z[DIORAMA_SPRITES_MAX];
  for (int i = 0; i < n; i++) foot[i] = -10000, left[i] = 1 << 20, right[i] = -(1 << 20);
  for (int i = 0; i < n; i++) {
    int r = find_root(parent, i), f = raw[i].sy + raw[i].h;
    if (f > foot[r]) foot[r] = f;
    if (raw[i].sx < left[r]) left[r] = raw[i].sx;
    if (raw[i].sx + 8 > right[r]) right[r] = raw[i].sx + 8;
  }
  // one in the air for a script: its foot is the ground under it (8 below its place, as everyone's), its height its lift
  static bool hopped[DIORAMA_SPRITES_MAX];
  memset(hopped, 0, sizeof hopped);
  for (int i = 0; i < n && hops; i++) {
    if (parent[i] != i || foot[i] <= 0) continue;
    for (int k = 0; k < hops; k++)
      if (abs((left[i] + right[i]) / 2 - hop[k].x) < 6 && abs(foot[i] + hop[k].up - hop[k].y - 8) < 5) { foot[i] = hop[k].y + 8, hopped[i] = true; break; }
  }
  // the bush or mound each figure stands in: the block under the middle of its feet
  // (DioramaSprite.leaf_x; a mound is DIORAMA_FOLIAGE_MAX + its number)
  for (int i = 0; i < n; i++) {
    leaf[i] = -1;
    if (parent[i] != i || foot[i] <= 0) continue;
    int bx = ((left[i] + right[i]) / 2) & ~15, bz = (foot[i] - 1) & ~15;
    for (int b = 0; b < v->foliage && leaf[i] < 0; b++)
      if (v->foliage_at[b].x == bx && v->foliage_at[b].z == bz) leaf[i] = b;
    for (int b = 0; b < v->mounds && leaf[i] < 0; b++)
      if (v->mound_at[b].x == bx && v->mound_at[b].z == bz) leaf[i] = DIORAMA_FOLIAGE_MAX + b;
  }
  // the water in front of each figure (the first row of it within REFL_REACH of its feet, under its
  // middle or either side of it: at a bank's edge, not a tile back), where its reflection starts.
  // Whoever stands behind a pool's rim or a bank, a tile deep, is mirrored over it; its feet go up and down a pixel
  // or two as it moves on the spot, so the reach is well clear of a whole tile either way (12-24: it was 16, and the
  // party behind 14's pool were mirrored on one step of their animation and not on the next, one and then another)
  enum { REFL_REACH = 20, REFL_OPEN = 12 };   // (over a rim or a bank; over open floor)
  for (int i = 0; i < n; i++) {
    water_z[i] = -1;
    if (parent[i] != i || foot[i] <= 0) continue;
    int mid = (left[i] + right[i]) / 2;
    for (int z = foot[i]; z < foot[i] + REFL_REACH && z < v->h && water_z[i] < 0; z++)
      for (int dx = -3; dx <= 3; dx += 3) {
        int x = mid + dx;
        if (x >= 0 && x < v->w && v->rgba[z * v->w + x] >> 24 == DIORAMA_MAT_WATER) { water_z[i] = z; break; }
      }
    if (water_z[i] >= foot[i] + REFL_OPEN && kind[((water_z[i] - 4) / 8) * (v->w / 8) + (mid < 0 ? 0 : mid >= v->w ? v->w - 1 : mid) / 8] == K_FLOOR) water_z[i] = -1;
  }
  // a figure on a prop (a throne's seat) stands on its top (prop_tops), under the middle of its feet
  static int rise[DIORAMA_SPRITES_MAX];
  static bool seated[DIORAMA_SPRITES_MAX];
  static int fore[DIORAMA_SPRITES_MAX];
  for (int i = 0; i < n; i++) {
    rise[i] = 0, seated[i] = false;
    if (parent[i] != i || foot[i] <= 0 || !v->props) continue;
    int x = (left[i] + right[i]) / 2, z = (big[i] && !walled[i] ? (foot[i] & ~7) + 4 : foot[i]) - 3;
    if (x < 0 || z < 0 || x >= v->w || z >= v->h) continue;
    bool steps = false;   // (a flight of steps: dais_rise)
    for (int k = 0; k < nsteps; k++) steps |= abs(x - steps_at[k].x - 8) < 16 && abs(z - steps_at[k].z - 8) < 16;
    for (int k = 0; k < v->props && !steps; k++)
      if (x >= v->prop[k].x - 8 && x < v->prop[k].x + v->prop[k].w + 8 && z >= v->prop[k].z - 8 && z < v->prop[k].z + v->prop[k].h + 8) {
        rise[i] = prop_top[z * v->w + x];
        // (a seat before a back, 08's throne: raised straight up onto it. Slid up the picture as the
        // others are, the figures were as far up as the top of its back; 12-22, round 19)
        // (every seat so since round 23: 00's king sat a tile above his; and forward on it, not past its edge, by what the
        // rise takes him up the picture: he is where the game draws him, 08's two half a head too high)
        seated[i] = true, fore[i] = 0;
        while (rise[i] > 0 && fore[i] < rise[i] * 2 / 3 && z + fore[i] + 4 < v->h && prop_own[(z + fore[i] + 4) * v->w + x] == rise[i]) fore[i]++;
        break;
      }
  }
  // A figure that is exactly a 16 x 16 block of tiles of material flat (a warp's swirl: the game
  // spins the floor's swirl by drawing other frames of it over it) lies on that block, 1 + the
  // ground's height; 0 stands up. The party never does (they walk onto the swirl).
  static int lies[DIORAMA_SPRITES_MAX], top_of[DIORAMA_SPRITES_MAX];
  for (int i = 0; i < n; i++) top_of[i] = 1 << 20;
  for (int i = 0; i < n; i++) {
    int r = find_root(parent, i);
    if (raw[i].sy < top_of[r]) top_of[r] = raw[i].sy;
  }
  for (int i = 0; i < n; i++) {
    lies[i] = 0;
    if (parent[i] != i || !cache.table || (raw[i].member >= 0 && raw[i].list < 2)) continue;
    int x0 = left[i], y0 = top_of[i];
    if (right[i] - x0 != 16 || foot[i] - y0 != 16 || x0 < 0 || y0 < 0 || x0 % 16 || y0 % 16 || x0 + 16 > v->w || y0 + 16 > v->h)
      continue;
    // (the swirl's own picture only: a person standing on the block lay down on it, 00's guard inside
    // the steps, 30's keeper on the swirl; 12-23, round 23)
    int sw = raw[i].list < 2 ? world_swirl(gb) : wg[raw[i].list - 2].swirl;
    // (whatever its block is labelled: 02's and 07's stood upright in the floor)
    if (sw >= 0 && raw[i].tile >= sw && raw[i].tile < sw + 16) lies[i] = 1 + v->height[(y0 + 8) * v->w + x0 + 8];
    // (or in a bed, a prop whose tops has 64 added: 2f's sleeper stood up behind the headboard; 12-23, round 23)
    for (int k = 0; k < v->props; k++)
      if (diorama_props[v->prop[k].id].tops > 63 && x0 >= v->prop[k].x && x0 + 16 <= v->prop[k].x + v->prop[k].w && y0 >= v->prop[k].z && y0 + 16 <= v->prop[k].z + v->prop[k].h)
        lies[i] = 1 + prop_top[(y0 + 8) * v->w + x0 + 8], seated[i] = false, rise[i] = 0;
  }
  // Right behind a wall the legs are behind it (the owner's choice, 12-23, "3B"): a wall's own top within two tiles
  // in front of the feet. Whoever sits or stands up on something, a big monster, and anyone behind furniture, a low
  // counter or the forest's trees is drawn whole. Figures over each other go together: their depths are compared with
  // each other too, and one by itself nearer than the rest was drawn over whoever stands in front of it.
  static bool behind[DIORAMA_SPRITES_MAX], can[DIORAMA_SPRITES_MAX];
  for (int i = 0; i < n; i++) {
    behind[i] = false, can[i] = parent[i] == i && !v->oblique && !v->hangs && !big[i] && !seated[i] && !lies[i] && rise[i] <= 0;
    // (at a piece of furniture, a card with a depth of its own: 1b's stools were drawn over whoever stood on them)
    for (int k = 0; can[i] && k < v->cards; k++)
      can[i] = v->card[k].x0 >= right[i] + 2 || v->card[k].x1 <= left[i] - 2 || v->card[k].z - v->card[k].h >= foot[i] + 8 || v->card[k].z < foot[i] - 13;
    for (int z = foot[i] - 3 < 0 ? 0 : foot[i] - 3; can[i] && z < foot[i] + 16 && z < v->h && !behind[i]; z++)
      for (int x = left[i] < 0 ? 0 : left[i]; x < right[i] && x < v->w && !behind[i]; x++) {
        int k = kind[(z / 8) * (v->w / 8) + x / 8];
        behind[i] = (k == K_WALL || k == K_LEAVES) && tile_mat(x / 8, z / 8) != DIORAMA_TM_CARD && !prop_own[z * v->w + x] &&
                    (v->height[z * v->w + x] > 8 || rd(gb, W_CUR_MAP_IS_FLOOR));
      }
  }
  // (0: all of it that can; 1: with one among them that is drawn whole, none; 1b's party round a stool)
  for (int whole = 0; whole < 2; whole++)
    for (bool more = true; more;) {
      more = false;
      for (int i = 0; i < n; i++)
        for (int j = 0; j < n && parent[i] == i && behind[i]; j++) {
          if (parent[j] != j || lies[j] || behind[j] || left[j] >= right[i] + 4 || left[i] >= right[j] + 4 || top_of[j] >= foot[i] + 4 || top_of[i] >= foot[j] + 4) continue;
          if (whole) behind[i] = false, more = true;
          else if (can[j]) behind[j] = more = true;
        }
    }
  for (int i = 0; i < n; i++) {
    const RawSprite *r = &raw[i];
    int cell_x = (i % 32) * 8, cell_y = (i / 32) * 16;
    uint8_t tile = r->h == 16 ? r->tile & 0xfe : r->tile;
    const uint8_t *td = (r->vram[0] ? r->vram[(r->attr >> 3) & 1] : gb_vram_bank(gb, (r->attr >> 3) & 1)) + tile * 16;
    for (int y = 0; y < r->h; y++) {
      int row = (r->attr & 0x40) ? r->h - 1 - y : y;
      for (int x = 0; x < 8; x++) {
        int bit = (r->attr & 0x20) ? x : 7 - x, ci = (((td[row * 2 + 1] >> bit) & 1) << 1) | ((td[row * 2] >> bit) & 1);
        if (!ci) continue;
        int p = (r->attr & 7) * 8 + ci * 2;
        uint8_t c[3];
        colour(r->pal ? r->pal[p / 2] : (uint16_t)(rd(gb, (uint16_t)(W_OB_PALS + p)) | rd(gb, (uint16_t)(W_OB_PALS + p + 1)) << 8), c);
        v->atlas[(cell_y + y) * DIORAMA_ATLAS_W + cell_x + x] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | 0xffu << 24;
      }
    }
    int f = foot[find_root(parent, i)], stand = big[find_root(parent, i)] && !walled[find_root(parent, i)] ? (f & ~7) + 4 : f;
    DioramaSprite *o = &v->sprite[v->sprites++];
    o->rise = 0;
    o->x = (float)r->sx + r->fx;
    o->z = (float)(stand - 3) + r->fy;                        // a little inside the block it stands on
    o->lift = (float)(f - (r->sy + r->h) + rise[find_root(parent, i)]);
    if (v->oblique) {
      // on its ledge: lifted by its ground's height, and as far on (the picture row is z - y)
      int up = (int)diorama_lift_at(v, (float)(left[find_root(parent, i)] + right[find_root(parent, i)]) / 2, (float)f - 1);
      o->z += (float)up, o->rise = (float)up;
      if (getenv("DWM_OBL_TRACE")) {
        int cx = (left[find_root(parent, i)] + right[find_root(parent, i)]) / 2, zz = (int)o->z;
        fprintf(stderr, "spr x %.0f foot %d up %d z %.1f lift %.1f h@(%d,%d)=%d h@z+3=%d\n", o->x, f, up, o->z, o->lift, cx, zz,
                zz >= 0 && zz < v->h ? v->height[zz * v->w + cx] : -999, zz + 3 < v->h ? v->height[(zz + 3) * v->w + cx] : -999);
      }
    }
    else if (seated[find_root(parent, i)]) o->rise = (float)rise[find_root(parent, i)], o->lift -= o->rise, o->z += (float)fore[find_root(parent, i)];
    // (its feet: the figure's middle, with the fractions of a pixel it moves by)
    // The party's own places (fraction_of): a monster's picture hops up and down a pixel or two where it
    // stands, and on a stair its height hopped with it (12-22, round 20)
    else if (daises || nsteps) {
      int m = raw[find_root(parent, i)].list == 0 ? raw[find_root(parent, i)].member : -1;
      float x = (float)(left[find_root(parent, i)] + right[find_root(parent, i)]) / 2 + r->fx;
      // (as a warp starts the pieces come from OAM, whose they are not known: the one standing there)
      for (int k = 0; k < 4 && m < 0; k++)
        if (fabsf(x - member_x[k]) < 2.5f && fabsf(o->z - member_z[k]) < 2.5f) m = k;
      float z = o->z;
      if (m >= 0 && m < 4 && fabsf(x - member_x[m]) < 6 && fabsf(z - member_z[m]) < 6) x = member_x[m], z = member_z[m];
      o->rise = dais_rise(x, z);
      // (its feet on the middle of the step, not in the air before the flight, its shadow on the floor
      // further on; depth_z keeps it in front of the steps; 12-23, round 23)
      o->z -= 6 * steps_on(x, z);
    }
    // (the upper floor and its stairs: by the party's own places too)
    if (v->upper) {
      int m = raw[find_root(parent, i)].list == 0 ? raw[find_root(parent, i)].member : -1;
      float x = (float)(left[find_root(parent, i)] + right[find_root(parent, i)]) / 2 + r->fx, z = o->z;
      if (m >= 0 && m < 4 && fabsf(x - member_x[m]) < 6 && fabsf(z - member_z[m]) < 6) x = member_x[m], z = member_z[m];
      o->rise += diorama_floor_at(v, x, z);
    }
    if (getenv("DWM_RISE_TRACE") && !i) for (int k = 0; k < 4; k++) fprintf(stderr, "member %d %.2f %.2f\n", k, member_x[k], member_z[k]);
    if (getenv("DWM_RISE_TRACE")) {   // each figure's feet against the ground under them
      int cx = (left[find_root(parent, i)] + right[find_root(parent, i)]) / 2, zz = (int)(o->z + 0.5f);
      if (!i) fprintf(stderr, "rise frame\n");
      if (parent[i] == i) fprintf(stderr, "rise fig x %.2f foot %d z %.2f lift %.1f rise %.2f ground %d\n", cx + r->fx, f, o->z, o->lift, o->rise, cx >= 0 && cx < v->w && zz >= 0 && zz < v->h ? v->height[zz * v->w + cx] : -999);
    }
    o->w = 8;
    o->h = (float)r->h;
    o->u0 = cell_x / (float)DIORAMA_ATLAS_W;
    o->v0 = cell_y / (float)DIORAMA_ATLAS_H;
    o->u1 = (cell_x + 8) / (float)DIORAMA_ATLAS_W;
    o->v1 = (cell_y + r->h) / (float)DIORAMA_ATLAS_H;
    o->flash = 0, o->alpha = 1;
    int k = later[find_root(parent, i)];
    // never nearer than its whole-pixel feet: a figure in a bush stays behind its leaves (the bush's
    // card stands where the feet of one in that block are)
    o->depth_z = (float)(stand - 3) - o->z - 0.05f - 0.1f * (float)(3 - (k > 3 ? 3 : k));
    // (the party by the places they stand on, not their pictures' feet: a monster whose picture hops a pixel
    // lower stood before the player wherever a door had put them all on one spot; the game draws the player
    // over them; 12-23, round 23)
    int me = raw[find_root(parent, i)].list == 0 ? raw[find_root(parent, i)].member : -1;
    if (me >= 0 && me < 4 && fabsf(member_z[me] - (float)(stand - 3)) < 4)
    {
      // (1.23: a picture drawn a row lower has, where both are seen, a higher and so nearer part of itself)
      float at = floorf(member_z[me]);
      o->depth_z = at - 1.23f * ((float)(stand - 3) - at) - o->z - 0.05f - 0.25f * (float)me;
    }
    // (figures drawn on one spot and not known apart, the party while a script runs, 32's: the game's order,
    // the first piece in front; 12-23, round 23)
    if (me < 0) {
      int under = 0, dy = 0;
      for (int j = 0; j < i; j++)
        if (find_root(parent, j) == find_root(parent, i) && abs(raw[j].sx - r->sx) < 8 && abs(raw[j].sy - r->sy) < r->h) {
          if (!under++) dy = r->sy - raw[j].sy;
        }
      if (under) o->depth_z -= 0.25f * (float)(under > 6 ? 6 : under) + 1.23f * (float)(dy > 3 ? 3 : dy < -3 ? -3 : dy);
    }
    // (in a script or with a message up they are known apart too, and a maze's belt or a warp draws them together:
    // the first of them on top, twice as far back, for a lower picture is seen that much higher up; 12-23, round 23)
    if (me > 0 && (rd(gb, 0xd8d7) || (rd(gb, W_FIELD_FLAGS) & (FLAG_MESSAGE | FLAG_WARP)))) {
      int q = find_root(parent, i), near = stand;
      for (int j = 0; j < n; j++)
        if (parent[j] == j && raw[j].list == 0 && raw[j].member >= 0 && raw[j].member < me && abs(foot[j] - foot[q]) < 5 &&
            abs(left[j] - left[q]) < 12 && 3 * foot[j] - 2 * foot[q] < near) near = 3 * foot[j] - 2 * foot[q];
      float back = (float)(near - 3) - o->z - 0.05f - 0.1f * (float)(3 - (k > 3 ? 3 : k));
      if (near < stand && back < o->depth_z) o->depth_z = back;
    }
    // (up on an arena's stands, 5d: the last arena's end carries two off over the crowd, in front of whoever sits there)
    if (rise[find_root(parent, i)] > 1 && v->bare && v->prop[0].w > 128) o->depth_z += 16;
    // up a shaft's rope: against its wall, as high as the row its feet are in (diorama_lift_at)
    if (v->shaft && o->z < v->shaft + 1 && o->x + 4 > shaft_x0 && o->x + 4 < shaft_x1)
      o->rise = v->shaft + 1 - o->z, o->z = (float)(v->shaft + 1), o->depth_z = -0.05f - 0.1f * (float)(3 - (k > 3 ? 3 : k));
    // in a room, a figure whose feet are in something standing (a throne's seat: not floor) is in
    // front of it, as high as its picture puts it: behind the throne's card or wall it showed as a
    // see-through smudge (1b, 47, 49; round 14). Figures on the floor behind a pillar stay behind it
    if (v->room && !v->oblique) {
      int cx = (left[find_root(parent, i)] + right[find_root(parent, i)]) / 2, fz = f - 1, to = -1;
      if (getenv("DWM_FIG_TRACE") && cx >= 0 && cx < v->w && fz >= 0 && fz < v->h)
        fprintf(stderr, "fig x %d foot %d kind %d mat %d\n", cx, f, kind[(fz / 8) * (v->w / 8) + cx / 8], tile_mat(cx / 8, fz / 8));
      if (cx >= 0 && cx < v->w && fz >= 0 && fz < v->h &&
          (kind[(fz / 8) * (v->w / 8) + cx / 8] == K_WALL || tile_mat(cx / 8, fz / 8) == DIORAMA_TM_CARD)) {
        for (int k = 0; k < v->cards; k++)
          if (cx >= v->card[k].x0 && cx < v->card[k].x1 && fz >= v->card[k].z - v->card[k].h && fz < v->card[k].z && v->card[k].z > to) {
            // (feet over its first few rows stand behind it: behind 1b's stool the player's shadow fell on the
            // floor a tile and a half away; 12-22, round 20)
            int top = v->card[k].z - v->card[k].h;
            while (top < fz && !(v->foliage_rgba[top * v->w + cx] >> 24)) top++;
            if (fz - top >= 4) to = v->card[k].z;
          }
        // (over its first rows: behind it, as a card. A monster hopping a pixel into 12's rail was thrown in front
        // of the lower room's wall, a blur; round 21)
        for (int u = 0; u < uprights; u++)
          if (upright[u].x == cx && fz >= upright[u].a + 4 && fz < upright[u].b && upright[u].b > to) to = upright[u].b;
      }
      // a leap over furniture or the wall (Terry's into the drawer: a script's plain walk up the picture, or a hop
      // from it): in the air in front of what stands there, over the first floor below. 12-23, round 23
      bool leaps = script_leap && r->list == 0 && fabsf((float)cx - v->player_x) < 6 && fabsf((float)f - 1 - v->player_z) < 16;
      int down = f - lists[0].cam_y;     // (its feet on the game's screen)
      bool drawer = leaps || (r->list == 0 && rd(gb, W_CUR_MAP) == 0x2f && !rd(gb, W_CUR_MAP_IS_FLOOR) && rd(gb, 0xd8d7) && down <= 48);
      if ((leaps || hopped[find_root(parent, i)]) && cx >= 0 && cx < v->w) {
        int z = fz < 0 ? 0 : fz;
        while (z < v->h && z - fz < 80 && walls_at(v, cx, z)) z += 8 - z % 8;
        if (z + 3 < v->h && z - fz < 80 && z + 3 > to) to = z + 3;
      }
      // (and with its feet on the thing's own bottom row, the row of its foot: 05's monsters on the hay hopped in
      // and out of it; 12-23, round 23)
      if (to > f || (to == f && (walled[find_root(parent, i)] || tile_mat(cx / 8, fz / 8) == DIORAMA_TM_CARD))) {
        float d = (float)to + 1 - o->z;   // just in front of it
        o->z += d;
        o->lift += drawer ? fminf(0.55f * d, 7) : d;
      }
      // a leap by the drawer, Terry's and in his house the two monsters': the wall behind stands about half as tall in
      // the view as in the game's picture, and past it is only the dark. So half the rise, no higher than the wall;
      // whoever the game has half over the screen's top is gone, at the drawer
      if (drawer && down < 14) o->alpha = 0;
    }
    // on 45's parapet (a scene: Durran before the fight, TERRY? leaping away): in front of the columns there, as
    // the game draws them, not a ghost behind them (12-23, round 23)
    if (rd(gb, W_CUR_MAP) == 0x45 && !rd(gb, W_CUR_MAP_IS_FLOOR) && rd(gb, 0xd8d7)) {
      int cx = (left[find_root(parent, i)] + right[find_root(parent, i)]) / 2;
      if (f < 56 && cx >= 40 && cx < 120) o->depth_z += 90;
    }
    // up 09's vine (a prop on the wall, make_halls.py; out to the farm in a scene): before its leaves, and on up
    // past its top in the same plane, not back over the dark behind the wall (12-23, round 23)
    if (rd(gb, W_CUR_MAP) == 9 && !rd(gb, W_CUR_MAP_IS_FLOOR) && (left[find_root(parent, i)] + right[find_root(parent, i)]) / 2 >= 288 && (left[find_root(parent, i)] + right[find_root(parent, i)]) / 2 < 304 && f <= 160 &&
        f > (rd(gb, 0xd8d7) ? 64 : 128)) {
      float d = 164 - o->z;
      if (d > 0) o->z += d, o->lift += d;
    }
    // up 04's beanstalk (a scene): against its front, as high as the row the feet are in (12-23, round 23)
    if (v->oblique && rd(gb, 0xd8d7) && r->member >= 0) {
      int cx = (left[find_root(parent, i)] + right[find_root(parent, i)]) / 2, fz = f - 4;
      for (int k = 0; k < v->cards && fz >= 0; k++)
        if (v->card[k].h > 64 && cx >= v->card[k].x0 && cx < v->card[k].x1 && fz >= v->card[k].z - v->card[k].h && f <= v->card[k].z + 8) {
          float d = (float)v->card[k].z + 1 - o->z;
          if (d > 0) o->z += d, o->lift += d, o->depth_z += 16;
          break;
        }
    }
    // a bush covers the legs (6 pixels, from its picture's bottom row); a mound the feet (3, from
    // the middle of its blob, the dirt rather than its outline)
    int b = leaf[find_root(parent, i)];
    o->leaf_x = o->leaf_z = -1;
    if (b >= 0 && b < DIORAMA_FOLIAGE_MAX) {
      o->leaf_x = v->foliage_at[b].x, o->leaf_z = v->foliage_at[b].z;
      o->leaf_h = 6, o->leaf_row = o->leaf_z + 15;
    } else if (b >= DIORAMA_FOLIAGE_MAX) {
      o->leaf_x = v->mound_at[b - DIORAMA_FOLIAGE_MAX].x, o->leaf_z = v->mound_at[b - DIORAMA_FOLIAGE_MAX].z;
      o->leaf_h = 3, o->leaf_row = o->leaf_z + 11;
    }
    int wz = water_z[find_root(parent, i)];
    o->refl_dz = wz >= 0 ? fmaxf(wz - o->z, 0.01f) : 0;
    // (12-27: gate floors 0d and 0e, the first gate's, had none behind their banks; the user missed them)
    o->flat = 0;
    o->behind = behind[find_root(parent, i)];
    if (lies[find_root(parent, i)]) {
      // lying on its block, the picture as the game draws it (no reflection, no leaves)
      o->x = (float)r->sx, o->z = (float)(r->sy + r->h), o->lift = 0, o->rise = diorama_floor_at(v, o->x, o->z - 1);
      o->depth_z = 0, o->leaf_x = o->leaf_z = -1, o->refl_dz = 0;
      o->flat = (float)lies[find_root(parent, i)];
    }
    // DWM_FIG_SEEN=1: each piece of a figure, its figure and what is under its feet; diorama_gl.c adds how
    // much of it the scenery hides (tools/tiles/figures.py; 12-23, round 23)
    static int seen_trace = -1;
    if (seen_trace < 0) seen_trace = getenv("DWM_FIG_SEEN") != NULL;
    if (seen_trace) {
      int q = find_root(parent, i), cx = (left[q] + right[q]) / 2, cz = foot[q] - 4, zz = (int)(o->z + 0.5f);
      bool in = cx >= 0 && cx < v->w && cz >= 0 && cz < v->h, on = cx >= 0 && cx < v->w && zz >= 0 && zz < v->h;
      fprintf(stderr, "figp %d %d member %d list %d box %d %d %d %d z %.1f lift %.1f rise %.1f flat %.1f ground %d kind %d mat %d\n", v->sprites - 1, q, raw[q].member, raw[q].list,
              left[q], top_of[q], right[q], foot[q], o->z, o->lift, o->rise, o->flat, on ? v->height[zz * v->w + cx] : -999, in ? kind[(cz / 8) * (v->w / 8) + cx / 8] : -1, in ? tile_mat(cx / 8, cz / 8) : -1);
    }
  }
}

// --- HD Enhanced: the map and its figures flat ----------------------------------------------------------

// The colours the screen shows now: the palette registers (hw, 64 bytes) for a colour of the game's
// palette buffer (want); a colour it doesn't have (another screen's) the same fade by its amount f.
static float fade_amount(const uint8_t *hw, const uint16_t *want) {
  long h = 0, n = 0;
  for (int i = 0; i < 32; i++) {
    int r, g, b;
    raw_rgb((uint16_t)(hw[i * 2] | hw[i * 2 + 1] << 8), &r, &g, &b);
    h += r + g + b;
    raw_rgb(want[i], &r, &g, &b);
    n += r + g + b;
  }
  long top = 32 * 93;
  float f = h < n ? -(float)(n - h) / (float)(n ? n : 1) : h > n ? (float)(h - n) / (float)(top - n > 0 ? top - n : 1) : 0;
  return f < -1 ? -1 : f > 1 ? 1 : f;
}
static float fade_now(GB *gb) {
  uint16_t want[32];
  for (int i = 0; i < 32; i++) want[i] = (uint16_t)rd16(gb, (uint16_t)(W_BG_PALS + i * 2));
  return fade_amount(gb->bg_pal, want);
}
static uint16_t shown_colour(uint16_t c, int i, const uint8_t *hw, const uint16_t *want, float f) {
  if (want[i] == c) return (uint16_t)(hw[i * 2] | hw[i * 2 + 1] << 8);
  int ch[3];
  raw_rgb(c, &ch[0], &ch[1], &ch[2]);
  for (int k = 0; k < 3; k++) ch[k] = (int)lroundf(f > 0 ? ch[k] + (31 - ch[k]) * f : ch[k] * (1 + f));
  return (uint16_t)(ch[0] | ch[1] << 5 | ch[2] << 10);
}
static uint8_t flat_built_hw[64];       // the palette registers the flat colours were built with
// per map pixel: screen << 5 | palette << 2 | colour, $ffff where the screen isn't known (black):
// the colours again for other palette registers without the tiles (flat_recolour)
static uint16_t flat_index[DIORAMA_MAX_W * DIORAMA_MAX_H];

// (or a colour of the chest: FLAT_CHEST | its number, for the maps' own chests; 12-24)
enum { FLAT_CHEST = 0x8000 };
static void flat_chest_rgb(const uint8_t *hw, const uint16_t *want, float f, DioramaColour colour, uint32_t rgb[CHEST_COLOURS]) {
  for (int i = 0; i < CHEST_COLOURS; i++) {
    uint8_t c[3];
    colour(shown_colour(chest_colour[i], 0, hw, want, f), c);
    rgb[i] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | 0xffu << 24;
  }
}

static uint32_t flat_chest[CHEST_COLOURS];
// each screen's 32 colours as the screen shows them now
static void flat_tables(GB *gb, DioramaColour colour, uint32_t rgb[16][32]) {
  uint16_t want[32];
  for (int i = 0; i < 32; i++) want[i] = (uint16_t)rd16(gb, (uint16_t)(W_BG_PALS + i * 2));
  float f = fade_amount(gb->bg_pal, want);
  memcpy(flat_built_hw, gb->bg_pal, 64);
  flat_chest_rgb(gb->bg_pal, want, f, colour, flat_chest);
  for (int si = 0; si < 16; si++)
    for (int i = 0; i < 32; i++) {
      uint8_t c[3];
      colour(shown_colour(cache.s[si].pal[i], i, gb->bg_pal, want, f), c);
      rgb[si][i] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | 0xffu << 24;
    }
}

// The palette registers changed (a fade, a flash) and the tiles can't be read again (a message's
// font is over them): the same pixels in the new colours.
static void flat_recolour(DioramaScene *v, GB *gb, DioramaColour colour) {
  static uint32_t rgb[16][32];
  flat_tables(gb, colour, rgb);
  for (int i = 0; i < v->w * v->h; i++) {
    uint16_t k = flat_index[i];
    v->rgba[i] = k == 0xffff ? 0xff000000u : k & FLAT_CHEST ? flat_chest[k & 15] : rgb[k >> 5][k & 31];
  }
  v->colours_version++;
}

// The chests among a map's tiles (chest_tiles) as the red one's picture. What shows round it is the nearest
// ground the game lets you walk on, its commonest colour: to a side, below, up to three blocks off; else the
// game's own pixels.
static int chest_at(int tx, int ty) {
  for (int k = 0; k < (int)(sizeof chest_tiles / sizeof chest_tiles[0]); k++)
    if (chest_tiles[k].bank == cache.bank && chest_tiles[k].entry == cache.entry && keys_at(tx, ty, 2, 2, chest_tiles[k].key)) return k;
  return -1;
}
static void flat_map_chests(DioramaScene *v) {
  int W = v->w, TWm = W / 8, THm = v->h / 8;
  for (int ty = 0; ty + 2 <= THm; ty += 2)
    for (int tx = 0; tx + 2 <= TWm; tx += 2) {
      int k = chest_at(tx, ty);
      if (k < 0) continue;
      static const int8_t side[9][2] = {{0, 2}, {2, 0}, {-2, 0}, {4, 0}, {-4, 0}, {0, 4}, {6, 0}, {-6, 0}, {0, 6}};
      int from = 0;
      for (int s = 0; s < 9 && !from; s++) {
        int bx = tx + side[s][0], by = ty + side[s][1];
        if (bx < 0 || bx + 2 > TWm || by + 2 > THm || chest_at(bx, by) >= 0) continue;
        const Screen *f = &cache.s[(by / TH) * 4 + bx / TW];
        if (!f->ok || f->tile[by % TH + 1][bx % TW + 1] < cache.threshold) continue;
        from = (side[s][1] * W + side[s][0]) * 8;
      }
      int at = 0, most = 0;
      for (int a = 0; a < 256 && from; a++) {
        int i = (ty * 8 + a / 16) * W + tx * 8 + a % 16 + from, n = 0;
        for (int b = 0; b < 256; b++) n += flat_index[(ty * 8 + b / 16) * W + tx * 8 + b % 16 + from] == flat_index[i];
        if (n > most) most = n, at = i;
      }
      for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
          int i = (ty * 8 + y) * W + tx * 8 + x, c = chest_art[chest_tiles[k].open][y][x];
          if (c) v->rgba[i] = flat_chest[c - 1], flat_index[i] = (uint16_t)(FLAT_CHEST | (c - 1)), v->flat_flag[i] = (uint8_t)((v->flat_flag[i] & 2) | 1);
          else if (from) v->rgba[i] = v->rgba[at], flat_index[i] = flat_index[at], v->flat_flag[i] = v->flat_flag[at];
        }
    }
}

// the map's own colours, every screen, and per pixel whether it is colour 0 and over sprites
static void build_flat_colours(DioramaScene *v, GB *gb, uint8_t lcdc, DioramaColour colour) {
  int W = v->w, TWm = W / 8, THm = v->h / 8;
  static uint32_t tables[16][32];
  flat_tables(gb, colour, tables);
  static uint8_t px[2][256][64];
  for (int b = 0; b < 2; b++)
    for (int t = 0; t < 256; t++) tile_pixels(gb, lcdc, (uint8_t)t, b, px[b][t]);
  for (int si = 0; si < 16; si++) {
    const Screen *s = &cache.s[si];
    int sx = si % 4, sy = si / 4;
    if (sx >= cache.sw || sy >= cache.sh) continue;
    const uint32_t *rgb = tables[si];
    for (int ty = 0; ty < TH; ty++)
      for (int tx = 0; tx < TW; tx++) {
        int mx = sx * TW + tx, my = sy * TH + ty;
        if (mx >= TWm || my >= THm) continue;
        uint8_t a = s->ok ? s->attr[ty][tx] : 0;
        const uint8_t *p = px[(a >> 3) & 1][s->ok ? s->tile[ty][tx] : 0];
        const uint32_t *pal = &rgb[(a & 7) * 4];
        for (int y = 0; y < 8; y++)
          for (int x = 0; x < 8; x++) {
            int i = (my * 8 + y) * W + mx * 8 + x, ci = p[y * 8 + x];
            v->rgba[i] = s->ok ? pal[ci] : 0xff000000u;
            flat_index[i] = s->ok ? (uint16_t)(si << 5 | (a & 7) << 2 | ci) : 0xffff;
            v->flat_flag[i] = (uint8_t)((ci != 0) | ((a & 0x80) && ci ? 2 : 0));
          }
      }
  }
  flat_map_chests(v);
  v->colours_version++;
}

// one sprite into the flat atlas: its picture from tiles (4 KB of sprite tiles a bank, $8000 up)
// and object palettes (the game's buffer)
static void flat_sprite(DioramaScene *v, float x, float y, int h, uint8_t tile, uint8_t attr, int member,
                        const uint8_t *vram0, const uint8_t *vram1, const uint16_t *ob_pal, DioramaColour colour) {
  if (v->flat_sprites >= DIORAMA_FLAT_SPRITES_MAX) return;
  int k = v->flat_sprites, cx = (k % 32) * 8, cy = (k / 32) * 16;
  if (h == 16) tile &= 0xfe;
  const uint8_t *td = ((attr & 8) ? vram1 : vram0) + tile * 16;
  for (int yy = 0; yy < 16; yy++)
    for (int xx = 0; xx < 8; xx++) v->flat_atlas[(cy + yy) * DIORAMA_FLAT_ATLAS_W + cx + xx] = 0;
  for (int yy = 0; yy < h; yy++) {
    int row = (attr & 0x40) ? h - 1 - yy : yy;
    for (int xx = 0; xx < 8; xx++) {
      int bit = (attr & 0x20) ? xx : 7 - xx, ci = (((td[row * 2 + 1] >> bit) & 1) << 1) | ((td[row * 2] >> bit) & 1);
      if (!ci) continue;
      uint8_t c[3];
      colour(ob_pal[(attr & 7) * 4 + ci], c);
      v->flat_atlas[(cy + yy) * DIORAMA_FLAT_ATLAS_W + cx + xx] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | 0xffu << 24;
    }
  }
  v->flat_sprite[v->flat_sprites++] = (DioramaFlatSprite){x, y, (uint8_t)h, (uint8_t)((attr & 0x80) != 0), (int8_t)member,
                                                       (uint16_t)cx, (uint16_t)cy};
}

// The figures, drawn in order with the last on top (OAM's first sprite is on top: each list goes
// in backwards): the ghost screens' people, then the field's own lists.
static void build_flat_sprites(DioramaScene *v, GB *gb, uint8_t lcdc, const SpriteList *lists, int nlists, DioramaColour colour) {
  v->flat_sprites = 0;
  int h = (lcdc & 0x04) ? 16 : 8;
  const WorldGhost *g;
  world_actors_once = false;
  int ng = world_current(gb) ? world_ghosts(&g) : 0;
  // the object palettes as the screen shows them now (shown_colour)
  uint16_t want[32], pal[32];
  for (int i = 0; i < 32; i++) want[i] = (uint16_t)rd16(gb, (uint16_t)(W_OB_PALS + i * 2));
  float f = fade_amount(gb->ob_pal, want);
  for (int i = 0; i < 32; i++) pal[i] = (uint16_t)(gb->ob_pal[i * 2] | gb->ob_pal[i * 2 + 1] << 8);
  // a floor's chests, under everybody (they are never walked on)
  floor_chests(v, gb);
  uint32_t red[CHEST_COLOURS];
  flat_chest_rgb(gb->ob_pal, want, f, colour, red);
  for (int k = 0; k < v->chests; k++)
    for (int half = 0; half < 2 && v->flat_sprites < DIORAMA_FLAT_SPRITES_MAX; half++) {
      int cell = v->flat_sprites, cx = (cell % 32) * 8, cy = (cell / 32) * 16;
      for (int y = 0; y < 16; y++)
        for (int x = 0; x < 8; x++) {
          int c = chest_art[v->chest[k].open][y][half * 8 + x];
          v->flat_atlas[(cy + y) * DIORAMA_FLAT_ATLAS_W + cx + x] = c ? red[c - 1] : 0;
        }
      v->flat_sprite[v->flat_sprites++] = (DioramaFlatSprite){(float)(v->chest[k].x + half * 8), (float)v->chest[k].z, 16, 0, -1, (uint16_t)cx, (uint16_t)cy};
    }
  for (int k = 0; k < ng; k++) {
    uint16_t gp[32];
    for (int i = 0; i < 32; i++) gp[i] = shown_colour(g[k].ob_pal[i], i, gb->ob_pal, want, f);
    for (int i = g[k].n - 1; i >= 0; i--) {
      const WorldSprite *e = &g[k].spr[i];
      flat_sprite(v, e->x, e->y, g[k].tall ? 16 : 8, e->tile, e->attr, -1, g[k].vram[0], g[k].vram[1], gp, colour);
    }
  }
  for (int l = nlists - 1; l >= 0; l--)
    for (int i = lists[l].count - 1; i >= 0; i--) {
      const uint8_t *e = &lists[l].oam[i * 4];
      if (e[0] == 0 || e[0] >= 160 || e[1] == 0 || e[1] >= 168) continue;
      if (chest_sprite(gb, e[2], e[3])) continue;
      int sx = e[1] - 8, sy = e[0] - 16;
      if (lists[l].screen) {
        if (sy >= SCREEN_H) continue;                          // the status bar's
        if (ui_at(v, sx + 4, sy + h / 2)) continue;            // a window's (a cursor)
      }
      float fx = lists[l].fx ? lists[l].fx[i] : 0, fy = lists[l].fy ? lists[l].fy[i] : 0;
      flat_sprite(v, lists[l].cam_x + sx + fx, lists[l].cam_y + sy + fy, h, e[2], e[3], lists[l].member ? lists[l].member[i] : -1,
                  gb_vram_bank(gb, 0), gb_vram_bank(gb, 1), pal, colour);
    }
}

// --- what the game draws over the field --------------------------------------------------------------

// The status bar is the background's two tile rows under the field (the game keeps a copy of them
// at the top of the window map). A window opening over them (the message window grows open over
// about 25 frames and reaches them last) draws its own rows there: a row of it runs from a left
// border tile ($fa, $fc, $fe) to a right one ($fb, $fd, $ff), tiles the status bar doesn't have
// where it is. keep: per status row and tile column, whether a window is there.
static void status_window(GB *gb, uint8_t lcdc, const uint8_t *map, bool keep[2][20]) {
  const uint8_t *copy = gb_vram_bank(gb, 0) + ((lcdc & 0x40) ? 0x1c00 : 0x1800);
  uint8_t scx = gb->mem[0xff43], scy = gb->mem[0xff42];
  for (int r = 0; r < 2; r++) {
    uint8_t cell[20];
    int l = -1, rt = -1;
    for (int x = 0; x < 20; x++) {
      cell[x] = map[((scy / 8 + 16 + r) & 31) * 32 + ((scx / 8 + x) & 31)];
      keep[r][x] = false;
    }
    for (int x = 0; x < 20 && l < 0; x++)
      if ((cell[x] == 0xfa || cell[x] == 0xfc || cell[x] == 0xfe) && cell[x] != copy[r * 32 + x]) l = x;
    for (int x = 19; x > l && l >= 0 && rt < 0; x--)
      if ((cell[x] == 0xfb || cell[x] == 0xfd || cell[x] == 0xff) && cell[x] != copy[r * 32 + x]) rt = x;
    for (int x = l; rt >= 0 && x <= rt; x++) keep[r][x] = true;
  }
}

// What the screen shows at tile cell (cx, cy) of 20 x 18: the window's or the background's tile and
// its attributes, as LCDC, the scroll and the window's place are after the frame.
static void shown_tile(GB *gb, uint8_t lcdc, int cx, int cy, uint8_t *tile, uint8_t *attr, bool *in_window) {
  uint8_t scx = gb->mem[0xff43], scy = gb->mem[0xff42], wy = gb->mem[0xff4a], wx = gb->mem[0xff4b];
  int x = cx * 8, y = cy * 8, off;
  bool win = (lcdc & 0x20) && y >= wy && x + 7 >= wx && wx < 167 && wy < 144;
  if (win) off = ((lcdc & 0x40) ? 0x1c00 : 0x1800) + ((y - wy) / 8) * 32 + (x + 7 - wx) / 8;
  else off = ((lcdc & 0x08) ? 0x1c00 : 0x1800) + (((scy + y) & 255) / 8) * 32 + ((scx + x) & 255) / 8;
  *tile = gb_vram_bank(gb, 0)[off];
  *attr = gb_vram_bank(gb, 1)[off];
  *in_window = win;
}

// --- HD menus ---------------------------------------------------------------------------------------

enum { UI_BLANK = 0xe0 };               // the menus' cream space
// a window's frame: corners $fa $fb $fc $fd, edges $ef $ee $fe $ff, a divider $ec $eb $ed
static bool ui_border(uint8_t t) { return (t >= 0xeb && t <= 0xef) || (t >= 0xfa && t <= 0xff); }

// The game's menus taken apart: each window (its corner tiles $fa $fb / $fc $fd) a panel, each run of
// loose text (letters in the blank's palette, outside the windows) a panel of its own, and over
// them only what is drawn: the letters light, pictures and sprites in their colours. The cream
// space between is clear, so the field shows through.
int diorama_ui_style = 1;
int diorama_ui_light = 0;     // the letters light (dark panels), else in the game's own colours (its cream ones)

// DWM_UI_CHECK=1: each frame a window's frame is on the screen but no window was made of it (its
// lines would stand loose over the field), with the screen's tiles: `*` seen as the game's own
// drawing, `#` in a window
static void ui_check(GB *gb, const uint8_t *tile, const bool *ui, const bool *inwin, const uint8_t *attr) {
  static int on = -1;
  static uint64_t last;
  if (on < 0) on = getenv("DWM_UI_CHECK") != NULL;
  if (!on) return;
  int bad = 0;
  for (int i = 0; i < 20 * 18; i++) bad += ui[i] && !inwin[i] && (tile[i] >= 0xfa && tile[i] <= 0xff);
  if (!bad) return;
  uint64_t h = fnv(0xcbf29ce484222325ull, tile, 20 * 18);
  if (h == last) return;
  last = h;
  fprintf(stderr, "uicheck frame %ld bad %d map %02x floor %d flags %02x mode %02x\n", (long)gb->frame_count, bad, rd(gb, W_CUR_MAP),
          rd(gb, W_CUR_MAP_IS_FLOOR), rd(gb, W_FIELD_FLAGS), rd(gb, W_GAME_MODE));
  if (getenv("DWM_UI_CHECK")[0] != '2') return;
  for (int y = 0; y < 18; y++) {
    for (int x = 0; x < 20; x++)
      fprintf(stderr, "%02x%d%c", tile[y * 20 + x], attr[y * 20 + x] & 7, inwin[y * 20 + x] ? '#' : ui[y * 20 + x] ? '*' : ' ');
    fprintf(stderr, "\n");
  }
}

// The windows, each whole: a rectangle whose border tiles are all there, or lie under a window already
// found (the shop's how-many box over its list, the farm's INFO / OK over its commands), or are a
// number or an arrow set into the top or bottom edge. The one that explains the most border tiles
// first; one found later is under the ones that cover it, so it goes before them in the list.
static void ui_windows(DioramaScene *v, const uint8_t *tile, const bool *ui, bool *inwin) {
  enum { CW = 20, CH = 18, SET_IN = 6 };
#define AT(y, x) tile[(y) * CW + (x)]
#define OPEN(y, x) (ui[(y) * CW + (x)] && !inwin[(y) * CW + (x)])
#define UNDER(y, x) inwin[(y) * CW + (x)]
  for (int round = 0; round < 16; round++) {
    int best = 0, area = 0, bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    for (int y0 = 0; y0 < CH - 2; y0++)
      for (int x0 = 0; x0 < CW - 2; x0++) {
        bool tl = OPEN(y0, x0) && AT(y0, x0) == 0xfa;
        if (!tl && !UNDER(y0, x0)) continue;
        int top = tl, set = 0;                  // the border tiles seen so far along the top
        for (int x1 = x0 + 1; x1 < CW; x1++) {
          bool tr = OPEN(y0, x1) && AT(y0, x1) == 0xfb;
          if (x1 > x0 + 1 && (tr || UNDER(y0, x1))) {
            int sides = top + tr;
            for (int y1 = y0 + 1; y1 < CH; y1++) {
              bool ol = OPEN(y1, x0), or = OPEN(y1, x1);
              uint8_t l = AT(y1, x0), r = AT(y1, x1);
              bool bl = ol && l == 0xfc, br = or && r == 0xfd;
              if (y1 > y0 + 1 && (bl || UNDER(y1, x0)) && (br || UNDER(y1, x1))) {
                int seen = sides + bl + br, in = 0;
                bool ok = tl || tr || bl || br;
                for (int x = x0 + 1; x < x1 && ok; x++) {
                  if (UNDER(y1, x)) continue;
                  if (!OPEN(y1, x)) ok = false;
                  else if (AT(y1, x) == 0xee) seen++;
                  else if (ui_border(AT(y1, x)) || ++in > SET_IN) ok = false;
                }
                // no other window's border inside it, still to be found
                for (int y = y0 + 1; y < y1 && ok && seen >= best; y++)
                  for (int x = x0 + 1; x < x1 && ok; x++)
                    if (!UNDER(y, x) && (!OPEN(y, x) || (ui_border(AT(y, x)) && AT(y, x) != 0xeb))) ok = false;
                int a = (x1 - x0) * (y1 - y0);
                if (ok && seen >= 5 && (seen > best || (seen == best && a < area)))
                  best = seen, area = a, bx0 = x0, by0 = y0, bx1 = x1, by1 = y1;
              }
              bool sl = ol && (l == 0xfe || l == 0xec), sr = or && (r == 0xff || r == 0xed);
              if ((!sl && !UNDER(y1, x0)) || (!sr && !UNDER(y1, x1))) break;
              sides += sl + sr;
            }
          }
          if (UNDER(y0, x1)) continue;
          if (!OPEN(y0, x1)) break;
          if (AT(y0, x1) == 0xef) top++;
          else if (ui_border(AT(y0, x1)) || ++set > SET_IN) break;
        }
      }
    if (!best) break;
    typeof(v->ui_panel[0]) add[CH];
    int n = 0;
    add[n++] = (typeof(v->ui_panel[0])){(int16_t)(bx0 * 8 + 2), (int16_t)(by0 * 8 + 2), (int16_t)(bx1 * 8 + 5), (int16_t)(by1 * 8 + 5), 0};
    for (int y = by0 + 1; y < by1; y++)
      if ((OPEN(y, bx0) && AT(y, bx0) == 0xec) || (OPEN(y, bx1) && AT(y, bx1) == 0xed))
        add[n++] = (typeof(v->ui_panel[0])){(int16_t)(bx0 * 8 + 5), (int16_t)(y * 8 + 3), (int16_t)(bx1 * 8 + 2), (int16_t)(y * 8 + 3), 1};
    for (int y = by0; y <= by1; y++)
      for (int x = bx0; x <= bx1; x++) inwin[y * CW + x] = true;
    if (v->ui_panels + n > 48) break;
    memmove(&v->ui_panel[n], &v->ui_panel[0], (size_t)v->ui_panels * sizeof v->ui_panel[0]);
    memcpy(&v->ui_panel[0], add, (size_t)n * sizeof add[0]);
    v->ui_panels += n;
  }
#undef AT
#undef OPEN
#undef UNDER
}

// What each window had in the cells another window covers now (have: 1, or 2 on its top or bottom edge): the game keeps no copy on the screen
// (the shop's how-many box is written over the first letter of a row of its list). A row whose other
// letters changed since (the cursor's column aside) is another row by now: forgotten.
typedef struct {
  bool on;
  uint8_t x0, y0, x1, y1;
  int unseen;
  bool have[18][20];
  uint8_t tile[18][20], attr[18][20];
} UiMemory;

static void ui_remember(const DioramaScene *v, const uint8_t *tile, const uint8_t *attr, uint8_t *have, uint8_t *btile, uint8_t *battr) {
  enum { CW = 20, CH = 18, MEMS = 8, FORGET = 30 };
  static UiMemory mem[MEMS];
  uint8_t top[CW * CH];                         // the uppermost window over each cell, + 1
  memset(top, 0, sizeof top);
  memset(have, 0, CW * CH * sizeof *have);
  struct { int x0, y0, x1, y1; } win[48];
  int n = 0;
  for (int k = 0; k < v->ui_panels; k++) {
    if (v->ui_panel[k].rule) continue;
    win[n].x0 = (v->ui_panel[k].x0 - 2) / 8, win[n].y0 = (v->ui_panel[k].y0 - 2) / 8;
    win[n].x1 = (v->ui_panel[k].x1 - 5) / 8, win[n].y1 = (v->ui_panel[k].y1 - 5) / 8;
    n++;
    for (int y = win[n - 1].y0; y <= win[n - 1].y1; y++)
      for (int x = win[n - 1].x0; x <= win[n - 1].x1; x++) top[y * CW + x] = (uint8_t)n;
  }
  for (int i = 0; i < MEMS; i++)
    if (mem[i].on && ++mem[i].unseen > FORGET) mem[i].on = false;
  for (int k = 0; k < n; k++) {
    UiMemory *m = NULL, *spare = &mem[0];
    for (int i = 0; i < MEMS && !m; i++) {
      if (mem[i].on && mem[i].x0 == win[k].x0 && mem[i].y0 == win[k].y0 && mem[i].x1 == win[k].x1 && mem[i].y1 == win[k].y1) m = &mem[i];
      else if (spare->on && (!mem[i].on || mem[i].unseen > spare->unseen)) spare = &mem[i];
    }
    if (!m) {
      m = spare;
      memset(m, 0, sizeof *m);
      m->on = true;
      m->x0 = (uint8_t)win[k].x0, m->y0 = (uint8_t)win[k].y0, m->x1 = (uint8_t)win[k].x1, m->y1 = (uint8_t)win[k].y1;
    }
    m->unseen = 0;
    for (int y = win[k].y0; y <= win[k].y1; y++) {
      bool changed = false;
      for (int x = win[k].x0; x <= win[k].x1; x++) {
        int c = y * CW + x;
        if (top[c] != k + 1) continue;
        if (m->have[y][x] && m->tile[y][x] != tile[c] && x != win[k].x0 + 1) changed = true;
        m->have[y][x] = true, m->tile[y][x] = tile[c], m->attr[y][x] = attr[c];
      }
      for (int x = win[k].x0; x <= win[k].x1; x++) {
        int c = y * CW + x;
        if (top[c] == k + 1) continue;
        if (changed) m->have[y][x] = false;
        // (the windows go bottom to top: the last one to have the cell lies right under the covering one)
        if (top[c] > k + 1) have[c] = m->have[y][x] ? (y == win[k].y0 || y == win[k].y1 ? 2 : 1) : 0, btile[c] = m->tile[y][x], battr[c] = m->attr[y][x];
      }
    }
  }
}

// The windows not whole on the screen: one another window covers part of, one the game is opening or
// closing (the message window grows from its middle row, its edges last, and loses its edges first)
// or is drawing again row by row, one with something set into its top edge (a page number). Each run
// of rows with the same side is a window as far as it shows, on under what covers it; it goes behind
// the whole ones. An edge alone (a row of the top or the bottom) is nothing yet.
static void ui_pieces(DioramaScene *v, const uint8_t *tile, const bool *ui, bool *inwin) {
  enum { CW = 20, CH = 18, MAXP = 12 };
  typeof(v->ui_panel[0]) piece[MAXP];
  int n = 0;
#define LEFT(t) ((t) == 0xfa || (t) == 0xfe || (t) == 0xec || (t) == 0xfc)
#define RIGHT(t) ((t) == 0xfb || (t) == 0xff || (t) == 0xed || (t) == 0xfd)
#define OPEN(y, x) (ui[(y) * CW + (x)] && !inwin[(y) * CW + (x)])
  for (int side = 0; side < 2; side++)          // from the left sides, then the right ones left over
    for (int cy = 0; cy < CH; cy++)
      for (int cx = 0; cx < CW; cx++) {
        uint8_t t = tile[cy * CW + cx];
        if (!OPEN(cy, cx) || !(side ? RIGHT(t) : LEFT(t))) continue;
        int step = side ? -1 : 1, far = -1, reach = cx, y1 = cy;
        bool hidden = false;
        for (int y = cy; y < CH; y++) {
          uint8_t e = tile[y * CW + cx];
          if (!OPEN(y, cx) || !(side ? RIGHT(e) : LEFT(e))) break;
          if (y > cy && e == (side ? 0xfb : 0xfa)) break;
          // the row's other side: its tile, or where another window (or the screen's end) hides it
          int x = cx + step, r = -1;
          for (; x >= 0 && x < CW; x += step) {
            uint8_t o = tile[y * CW + x];
            if (!OPEN(y, x)) break;
            if (side ? LEFT(o) : RIGHT(o)) { r = x; break; }
            if (side ? RIGHT(o) : LEFT(o)) break;
          }
          if (r >= 0 && far >= 0 && r != far) break;           // another window's rows
          if (r >= 0) far = r;
          else hidden = true, reach = side ? (x < reach ? x : reach) : (x > reach ? x : reach);
          y1 = y;
          if (e == (side ? 0xfd : 0xfc)) break;
        }
        int end = far >= 0 ? far : reach;
        end = end < 0 ? 0 : end >= CW ? CW - 1 : end;
        int x0 = side ? end : cx, x1 = side ? cx : end;
        uint8_t first = tile[cy * CW + cx], last = tile[y1 * CW + cx];
        bool top = first == (side ? 0xfb : 0xfa), bottom = last == (side ? 0xfd : 0xfc);
        for (int y = cy; y <= y1; y++)
          for (int x = x0; x <= x1; x++) inwin[y * CW + x] = true;
        if ((cy == y1 && (top || bottom)) || x1 - x0 < 2 || n == MAXP) continue;
        bool open_r = !side && far < 0 && hidden, open_l = side && far < 0 && hidden;
        piece[n++] = (typeof(v->ui_panel[0])){(int16_t)(x0 * 8 + (open_l ? 0 : 2)), (int16_t)(cy * 8 + (top ? 2 : -3)),
                                              (int16_t)(x1 * 8 + (open_r ? 7 : 5)), (int16_t)(y1 * 8 + (bottom ? 5 : 10)), 0};
        for (int y = cy + 1; y < y1 && n < MAXP; y++)
          if (tile[y * CW + cx] == (side ? 0xed : 0xec))
            piece[n++] = (typeof(v->ui_panel[0])){(int16_t)(x0 * 8 + 5), (int16_t)(y * 8 + 3), (int16_t)(x1 * 8 + 2), (int16_t)(y * 8 + 3), 1};
      }
#undef LEFT
#undef RIGHT
#undef OPEN
  // what is left of an edge (its corner covered) lies on the window it belongs to
  for (int i = 0; i < CW * CH; i++)
    if (ui[i] && !inwin[i] && ui_border(tile[i])) inwin[i] = true;
  if (n > 48 - v->ui_panels) n = 48 - v->ui_panels;
  memmove(&v->ui_panel[n], &v->ui_panel[0], (size_t)v->ui_panels * sizeof v->ui_panel[0]);
  memcpy(&v->ui_panel[0], piece, (size_t)n * sizeof piece[0]);
  v->ui_panels += n;
}

// the tiles the field's figures were drawn with last frame, while a service's windows are up
static uint8_t field_tile[32];
static bool field_tiles_on;
static bool ui_full;            // a page in the field's place (ui_page)

static void style_ui(DioramaScene *v, GB *gb, uint8_t lcdc, DioramaColour colour) {
  enum { CW = 20, CH = 18 };
  uint8_t tile[CH][CW], attr[CH][CW];
  bool ui[CH][CW], inwin[CH][CW], text[CH][CW], art[CH][CW];
  // the blank's palette, over the field's rows and the status bar's (a message's is the map's, the
  // bar's its own: with one for both, the bar's letters lost their window while a message opened)
  int blank_pal[2] = {-1, -1};
  for (int cy = 0; cy < CH; cy++)
    for (int cx = 0; cx < CW; cx++) {
      bool w;
      shown_tile(gb, lcdc, cx, cy, &tile[cy][cx], &attr[cy][cx], &w);
      ui[cy][cx] = v->ui_mask[(cy * 8 + 4) * 160 + cx * 8 + 4] != 0;
      inwin[cy][cx] = false;
      if (ui[cy][cx] && tile[cy][cx] == UI_BLANK && blank_pal[cy >= 16] < 0) blank_pal[cy >= 16] = attr[cy][cx] & 7;
    }
  for (int k = 0; k < 2; k++)
    if (blank_pal[k] < 0) blank_pal[k] = blank_pal[!k];
  v->ui_panels = 0;
  // the windows
  ui_windows(v, &tile[0][0], &ui[0][0], &inwin[0][0]);
  uint8_t below[CH][CW], btile[CH][CW], battr[CH][CW];
  ui_remember(v, &tile[0][0], &attr[0][0], &below[0][0], &btile[0][0], &battr[0][0]);
  ui_pieces(v, &tile[0][0], &ui[0][0], &inwin[0][0]);
  ui_check(gb, &tile[0][0], &ui[0][0], &inwin[0][0], &attr[0][0]);
  // loose text and pictures outside them
  for (int cy = 0; cy < CH; cy++)
    for (int cx = 0; cx < CW; cx++) {
      uint8_t t = tile[cy][cx];
      bool some = ui[cy][cx] && !inwin[cy][cx] && t != UI_BLANK && !ui_border(t);
      text[cy][cx] = some && (attr[cy][cx] & 7) == blank_pal[cy >= 16];
      art[cy][cx] = some && !text[cy][cx];
    }
  // runs of text: cells a blank apart join, rows touching join; each run a panel
  static int8_t seen[CH][CW];
  memset(seen, 0, sizeof seen);
  for (int cy = 0; cy < CH; cy++)
    for (int cx = 0; cx < CW; cx++) {
      if (!text[cy][cx] || seen[cy][cx]) continue;
      int stack[CW * CH][2], sp = 0, x0 = cx, x1 = cx, y0 = cy, y1 = cy;
      stack[sp][0] = cx, stack[sp][1] = cy, sp++;
      seen[cy][cx] = 1;
      while (sp) {
        sp--;
        int x = stack[sp][0], y = stack[sp][1];
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
        for (int dy = -1; dy <= 1; dy++)
          for (int dx = -2; dx <= 2; dx++) {
            int nx = x + dx, ny = y + dy;
            if ((dy && (dx < -1 || dx > 1)) || nx < 0 || ny < 0 || nx >= CW || ny >= CH || seen[ny][nx] || !text[ny][nx]) continue;
            seen[ny][nx] = 1;
            stack[sp][0] = nx, stack[sp][1] = ny, sp++;
          }
      }
      if (v->ui_panels < 48)
        v->ui_panel[v->ui_panels++] = (typeof(v->ui_panel[0])){(int16_t)(x0 * 8 - 2), (int16_t)(y0 * 8 - 1), (int16_t)(x1 * 8 + 9), (int16_t)(y1 * 8 + 8), 0};
    }
  // the paper: the blank tile's colour (the cream every menu is drawn on)
  int paper = -1;
  bool drawn = false;
  for (int cy = 0; cy < CH && paper < 0; cy++)
    for (int cx = 0; cx < CW && paper < 0; cx++)
      if (ui[cy][cx] && tile[cy][cx] == UI_BLANK) {
        uint8_t a = attr[cy][cx];
        uint16_t addr = (lcdc & 0x10) ? (uint16_t)(UI_BLANK * 16) : (uint16_t)(0x1000 + (int8_t)UI_BLANK * 16);
        const uint8_t *d = gb_vram_bank(gb, (a >> 3) & 1) + addr;
        int ci = ((d[1] >> 7) & 1) << 1 | ((d[0] >> 7) & 1);
        paper = (gb->bg_pal[((a & 7) * 4 + ci) * 2] | gb->bg_pal[((a & 7) * 4 + ci) * 2 + 1] << 8) & 0x7fff;
        // a page with pictures of its own there (the library's book): all of it shows, no paper
        for (int y = 0; y < 8 && !drawn; y++)
          drawn = d[y * 2] != (ci & 1 ? 0xff : 0) || d[y * 2 + 1] != (ci & 2 ? 0xff : 0);
        if (drawn) paper = 0x8000;
      }
  if (ui_full && paper < 0) paper = 0x8000;       // (and one without a blank on it)
  // what the game sets into a window's top or bottom edge (a page number): letters between two of
  // the edge's tiles
  bool edge[CH][CW];
  for (int cy = 0; cy < CH; cy++)
    for (int cx = 0; cx < CW; cx++) {
      edge[cy][cx] = false;
      if (!ui[cy][cx] || !inwin[cy][cx] || ui_border(tile[cy][cx])) continue;
      int l = cx, r = cx;
      while (l > 0 && !ui_border(tile[cy][l])) l--;
      while (r < CW - 1 && !ui_border(tile[cy][r])) r++;
      uint8_t a = tile[cy][l], b = tile[cy][r];
      edge[cy][cx] = ((a == 0xef || a == 0xfa) && (b == 0xef || b == 0xfb)) || ((a == 0xee || a == 0xfc) && (b == 0xee || b == 0xfd));
    }
  // where a sprite over a window is the field's own (a slime's edge past the farm's menu): drawn on
  // the field, never on the window
  static uint8_t field_px[160 * 144];
  memset(field_px, 0, sizeof field_px);
  if (field_tiles_on)
    for (int pass = 1; pass <= 2; pass++)
      for (int k = 0; k < 40; k++) {
        const uint8_t *e = &gb->mem[0xfe00 + k * 4];
        bool own = (field_tile[e[2] >> 3] >> (e[2] & 7)) & 1;
        if (own != (pass == 1)) continue;
        for (int y = e[0] - 16; y < e[0] - 8 + ((lcdc & 4) ? 8 : 0); y++)
          for (int x = e[1] - 8; x < e[1]; x++)
            if (y >= 0 && y < 144 && x >= 0 && x < 160) field_px[y * 160 + x] = own;
      }
  // the pixels: what the background there would be, against what the screen shows (a sprite)
  for (int y = 0; y < 144; y++)
    for (int x = 0; x < 160; x++) {
      int i = y * 160 + x;
      uint8_t *o = &v->ui_rgba[i * 4];
      o[0] = o[1] = o[2] = o[3] = 0;
      if (!v->ui_mask[i]) continue;
      int cx = x / 8, cy = y / 8;
      uint8_t t = tile[cy][cx], a = attr[cy][cx];
      int ty = (a & 0x40) ? 7 - y % 8 : y % 8, tx = (a & 0x20) ? x % 8 : 7 - x % 8;
      uint16_t addr = (lcdc & 0x10) ? (uint16_t)(t * 16) : (uint16_t)(0x1000 + (int8_t)t * 16);
      const uint8_t *d = gb_vram_bank(gb, (a >> 3) & 1) + addr + ty * 2;
      int ci = (((d[1] >> tx) & 1) << 1) | ((d[0] >> tx) & 1);
      uint16_t bg = (uint16_t)(gb->bg_pal[((a & 7) * 4 + ci) * 2] | gb->bg_pal[((a & 7) * 4 + ci) * 2 + 1] << 8);
      if ((gb->frame[i] & 0x7fff) != (bg & 0x7fff) && !field_px[i]) {
        colour(gb->frame[i], o);              // a sprite over it
        o[3] = 255;
        continue;
      }
      if (ui_border(t) && inwin[cy][cx]) continue;          // the panel's own edge instead
      if (!diorama_ui_light && edge[cy][cx] && paper >= 0) {   // a number set into an edge: on paper
        colour(bg, o);
        o[3] = 255;
        continue;
      }
      if ((bg & 0x7fff) == paper || (paper < 0 && ci == 0)) continue;   // the paper: clear
      if (diorama_ui_light && (inwin[cy][cx] || text[cy][cx])) {
        // letters light on the dark panel: the darker the ink, the lighter
        int r, g, b;
        raw_rgb(bg, &r, &g, &b);
        int lum = (r * 3 + g * 6 + b) * 255 / (31 * 10), l = 255 - lum * 2 / 3;
        o[0] = o[1] = (uint8_t)(l - 8), o[2] = (uint8_t)l, o[3] = 255;
      } else {
        colour(bg, o);
        o[3] = 255;
      }
    }
  // the letters under a covering window
  memset(v->ui_below, 0, sizeof v->ui_below);
  for (int i = 0; i < 160 * 144; i++) {
    int x = i % 160, y = i / 160, cx = x / 8, cy = y / 8;
    if (!below[cy][cx] || ui_border(btile[cy][cx])) continue;
    uint8_t t = btile[cy][cx], a = battr[cy][cx];
    int ty = (a & 0x40) ? 7 - y % 8 : y % 8, tx = (a & 0x20) ? x % 8 : 7 - x % 8;
    uint16_t addr = (lcdc & 0x10) ? (uint16_t)(t * 16) : (uint16_t)(0x1000 + (int8_t)t * 16);
    const uint8_t *d = gb_vram_bank(gb, (a >> 3) & 1) + addr + ty * 2;
    int ci = (((d[1] >> tx) & 1) << 1) | ((d[0] >> tx) & 1);
    uint16_t bg = (uint16_t)(gb->bg_pal[((a & 7) * 4 + ci) * 2] | gb->bg_pal[((a & 7) * 4 + ci) * 2 + 1] << 8);
    // (a page number set into an edge keeps its paper, as above)
    if (((bg & 0x7fff) == paper || (paper < 0 && ci == 0)) && (below[cy][cx] < 2 || diorama_ui_light)) continue;
    uint8_t *o = &v->ui_below[i * 4];
    colour(bg, o);
    if (diorama_ui_light) {
      int r, g, b;
      raw_rgb(bg, &r, &g, &b);
      int l = 255 - (r * 3 + g * 6 + b) * 255 / (31 * 10) * 2 / 3;
      o[0] = o[1] = (uint8_t)(l - 8), o[2] = (uint8_t)l;
    }
    o[3] = 255;
  }
  v->ui_any = true;
}

// A page in the field's place (the library's book): some of its tiles have the number the map has
// there, so the test by number leaves holes with the field in them. When most of the screen is not
// the map's, a cell whose colours (its attributes) aren't the map's either belongs to the page.
static void ui_page(DioramaScene *v, GB *gb, const uint8_t *map, uint8_t scx, uint8_t scy, uint8_t hsx, uint8_t hsy) {
  int page = 0;
  for (int cy = 0; cy < TH; cy++)
    for (int cx = 0; cx < TW; cx++) page += v->ui_rgba[((cy * 8 + 4) * 160 + cx * 8 + 4) * 4 + 3];
  if (!(ui_full = page >= TW * TH * 2 / 3)) return;
  const uint8_t *attrs = map + (gb_vram_bank(gb, 1) - gb_vram_bank(gb, 0));
  for (int y = 0; y < SCREEN_H; y++)
    for (int x = 0; x < SCREEN_W; x++) {
      int mx = (scx + x) & 255, my = (scy + y) & 255, bx = ((mx - hsx) & 255) / 8, by = ((my - hsy) & 255) / 8;
      if (bx >= TW || by >= TH) continue;
      uint8_t a = rd(gb, (uint16_t)(W_BG_ATTRS + by * 16 + bx / 2)), own = (bx & 1) ? a & 15 : a >> 4;
      if (attrs[(my / 8) * 32 + mx / 8] != own) v->ui_rgba[(y * 160 + x) * 4 + 3] = 1;
    }
}

// A script's "blank map" (command $62: the whole background one solid tile, $da, the King's night before Starry
// Night): the field is away until the script puts it back. Not a window over the lit room, a black box in its
// middle: none of it is UI, and the picture is as dark as the tile (set_fade). 12-23, round 23
static bool blank_map;
static void ui_blank_map(DioramaScene *v, GB *gb, uint8_t lcdc) {
  enum { SOLID = 0xda, SCRIPT = 0xd8d7 };
  uint8_t t[TH][TW], a, c = 0;
  int n = 0;
  bool w;
  blank_map = false;
  if (!rd(gb, SCRIPT)) return;
  for (int cy = 0; cy < TH; cy++)
    for (int cx = 0; cx < TW; cx++) {
      shown_tile(gb, lcdc, cx, cy, &t[cy][cx], &a, &w);
      if (w) t[cy][cx] = 0;
      if (t[cy][cx] == SOLID && v->ui_rgba[((cy * 8 + 4) * 160 + cx * 8 + 4) * 4 + 3]) n++, c = a & 7;
    }
  if (n < TW * TH / 2) return;
  int r, g, b;
  raw_rgb((uint16_t)(gb->bg_pal[(c * 4 + 3) * 2] | gb->bg_pal[(c * 4 + 3) * 2 + 1] << 8), &r, &g, &b);
  if (r + g + b > 24) return;
  blank_map = true;
  for (int y = 0; y < SCREEN_H; y++)
    for (int x = 0; x < SCREEN_W; x++)
      if (t[y / 8][x / 8] == SOLID) v->ui_rgba[(y * 160 + x) * 4 + 3] = 0;
}

// The window layer (the status bar), and background tiles that differ from the map's own (the
// message window, menus and shop windows are drawn into the background map over the field).
// True when something of it is over the field itself (a window, a menu), not only the status bar.
static const Screen *under_window;   // a script's window is in the game's own buffer too: the screen's tiles without it (scene_build)

static bool build_ui(DioramaScene *v, GB *gb, uint8_t lcdc, bool scrolling, DioramaColour colour) {
  bool over = false;
  v->ui_rects = 0;
  v->fx_any = false;
  memset(v->ui_rgba, 0, sizeof v->ui_rgba);
  v->ui_any = false;
  uint8_t scx = gb->mem[0xff43], scy = gb->mem[0xff42], wy = gb->mem[0xff4a], wx = gb->mem[0xff4b];
  uint8_t hsx = rd(gb, H_SCROLL_X), hsy = rd(gb, H_SCROLL_Y);
  const uint8_t *map = gb_vram_bank(gb, 0) + ((lcdc & 0x08) ? 0x1c00 : 0x1800);
  bool keep[2][20];
  status_window(gb, lcdc, map, keep);
  for (int y = 0; y < 144; y++)
    for (int x = 0; x < 160; x++) {
      // the status bar is the background's bottom 16 lines, scrolled elsewhere mid-frame (during a
      // screen scroll the game moves it into the window there: still the status bar)
      bool win = (lcdc & 0x20) && y >= wy && x + 7 >= wx;
      // without the status bar: a window the game draws over its rows still shows (status_window)
      bool ui = y >= SCREEN_H ? !v->hide_status || (win && wy < SCREEN_H) || keep[(y - SCREEN_H) / 8 & 1][x / 8] : win;
      if (!ui && !scrolling && y < SCREEN_H && ((x | y) & 7) == 0) {
        // one test per tile
        int mx = (scx + x) & 255, my = (scy + y) & 255;
        int bx = ((mx - hsx) & 255) / 8, by = ((my - hsy) & 255) / 8;
        if (bx < TW && by < TH && map[(my / 8) * 32 + mx / 8] != (under_window ? under_window->tile[by][bx] : rd(gb, (uint16_t)(W_BG_TILES + by * 32 + bx)))) {
          for (int yy = 0; yy < 8; yy++)
            for (int xx = 0; xx < 8; xx++) v->ui_rgba[((y + yy) * 160 + x + xx) * 4 + 3] = 1;
        }
      }
      if (ui) v->ui_rgba[(y * 160 + x) * 4 + 3] = 1;
      if (y < SCREEN_H && v->ui_rgba[(y * 160 + x) * 4 + 3]) over = true;
    }
  ui_full = false;
  blank_map = false;
  if (over && !scrolling) ui_blank_map(v, gb, lcdc);
  if (over && !scrolling && !blank_map) ui_page(v, gb, map, scx, scy, hsx, hsy);
  for (int i = 0; i < 160 * 144; i++) v->ui_mask[i] = v->ui_rgba[i * 4 + 3];
  if (getenv("DWM_UI_DUMP")) {
    for (int cy = 0; cy < 18; cy++) {
      for (int cx = 0; cx < 20; cx++) {
        uint8_t t, a;
        bool w;
        shown_tile(gb, lcdc, cx, cy, &t, &a, &w);
        fprintf(stderr, "%02x%c", t, v->ui_rgba[((cy * 8 + 4) * 160 + cx * 8 + 4) * 4 + 3] ? (w ? 'w' : '*') : ' ');
      }
      fprintf(stderr, "\n");
    }
    fprintf(stderr, "\n");
  }
  v->ui_panels = 0;
  for (int i = 0; i < 160 * 144; i++)
    if (v->ui_mask[i]) {
      if (diorama_ui_style) style_ui(v, gb, lcdc, colour);
      else {
        // Menus: Game: what the game draws there, as it draws it
        for (int k = 0; k < 160 * 144; k++) {
          uint8_t *o = &v->ui_rgba[k * 4];
          o[3] = 0;
          if (v->ui_mask[k]) colour(gb->frame[k], o), o[3] = 255;
        }
        v->ui_any = true;
      }
      break;
    }
  return over;
}

// --- flag reports -----------------------------------------------------------------------------------

static bool described;          // a scene was built (cache and kind[] are this map's)
static int map_id, map_floor, dungeon_floor;

static const char kind_letter[] = {[K_VOID] = ' ', [K_FLOOR] = '.', [K_WALL] = '#', [K_WATER] = '~', [K_LEAVES] = 'T', [K_BANK] = ',', [K_BUSH] = 'b', [K_SKY] = '^'};
static const char *const kind_name[] = {[K_VOID] = "void (no screen there)", [K_FLOOR] = "floor", [K_WALL] = "wall / furniture",
                                        [K_WATER] = "water", [K_LEAVES] = "leaves (tree dome)",
                                        [K_BANK] = "bank (a shore block's dry part)", [K_BUSH] = "bush (walkable leaves)",
                                        [K_SKY] = "sky (open air, far below)"};

static int app(char *out, size_t size, int n, const char *fmt, ...) {
  if (n < 0 || (size_t)n >= size) return n;
  va_list ap;
  va_start(ap, fmt);
  int k = vsnprintf(out + n, size - (size_t)n, fmt, ap);
  va_end(ap);
  return k < 0 ? n : n + k;
}

bool diorama_scene_tiles_dump(const DioramaScene *v, GB *gb, const char *path) {
  if (!cache.valid) return false;
  FILE *f = fopen(path, "wb");
  if (!f) return false;
  int map = rd(gb, W_CUR_MAP);
  bool floor = rd(gb, W_CUR_MAP_IS_FLOOR) != 0;
  size_t rec = (size_t)(floor ? FLOOR_RECORDS : MAP_RECORDS) + (size_t)(map & (floor ? 15 : 127)) * 8;
  uint8_t head[16] = {'D', 'W', 'M', 'T', 'I', 'L', 'E', '1', (uint8_t)map, floor, gb->rom[rec + 1], gb->rom[rec],
                      cache.threshold, (uint8_t)cache.sw, (uint8_t)cache.sh, IO(R_LCDC)};
  fwrite(head, 1, sizeof head, f);
  for (int i = 0; i < 16; i++) {
    const Screen *s = &cache.s[i];
    fputc(s->ok, f);
    fwrite(s->tile, 1, sizeof s->tile, f);
    fwrite(s->attr, 1, sizeof s->attr, f);
    for (int k = 0; k < 32; k++) fputc(s->pal[k] & 0xff, f), fputc(s->pal[k] >> 8, f);
  }
  fwrite(gb_vram_bank(gb, 0), 1, 0x2000, f);
  fwrite(gb_vram_bank(gb, 1), 1, 0x2000, f);
  // what the scene made of it: each tile's kind, then the mound blocks
  uint8_t wh[5] = {(uint8_t)(v->w & 255), (uint8_t)(v->w >> 8), (uint8_t)(v->h & 255), (uint8_t)(v->h >> 8), (uint8_t)v->mounds};
  fwrite(wh, 1, sizeof wh, f);
  fwrite(kind, 1, (size_t)(v->w / 8) * (v->h / 8), f);
  for (int i = 0; i < v->mounds; i++) {
    uint8_t m[4] = {(uint8_t)(v->mound_at[i].x & 255), (uint8_t)(v->mound_at[i].x >> 8), (uint8_t)(v->mound_at[i].z & 255), (uint8_t)(v->mound_at[i].z >> 8)};
    fwrite(m, 1, sizeof m, f);
  }
  fclose(f);
  return true;
}

void diorama_scene_describe(const DioramaScene *v, int x, int z, char *out, size_t size) {
  int n = 0;
  out[0] = 0;
  if (!described || !cache.valid) { snprintf(out, size, "(no scene)\n"); return; }
  int W = v->w, TWm = W / 8, bx = x / 16, bz = z / 16;
  n = app(out, size, n, "map: %s %d (wCurMap $%02x), dungeon floor %d, %d x %d pixels (%d x %d screens), lowest walkable tile $%02x\n",
          map_floor ? "floor layout" : "fixed map", map_id, map_id, dungeon_floor, cache.w, cache.h, cache.sw, cache.sh, cache.threshold);
  n = app(out, size, n, "screens loaded:");
  for (int i = 0; i < cache.sh * 4; i++)
    if (i % 4 < cache.sw) n = app(out, size, n, " %d%s", i, cache.s[i].ok ? "" : "(missing)");
  n = app(out, size, n, "\n\nflagged block: %d,%d (map pixels %d..%d, %d..%d), screen %d, tile %d,%d in it\n", bx, bz, bx * 16,
          bx * 16 + 15, bz * 16, bz * 16 + 15, (bz * 16 / SCREEN_H) * 4 + bx * 16 / SCREEN_W, (bx * 16 % SCREEN_W) / 8,
          (bz * 16 % SCREEN_H) / 8);
  if (x < 0 || z < 0 || x >= W || z >= v->h) return;
  static const char *const quarter[4] = {"top-left", "top-right", "bottom-left", "bottom-right"};
  for (int q = 0; q < 4; q++) {
    int tx = bx * 2 + q % 2, ty = bz * 2 + q / 2;
    const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
    if (!s->ok) { n = app(out, size, n, "  %-12s no screen\n", quarter[q]); continue; }
    uint8_t t = s->tile[ty % TH][tx % TW], a = s->attr[ty % TH][tx % TW];
    long r = 0, g = 0, b = 0;
    int lo = 127, hi = -128;
    for (int yy = 0; yy < 8; yy++)
      for (int xx = 0; xx < 8; xx++) {
        int i = (ty * 8 + yy) * W + tx * 8 + xx;
        uint32_t c = v->rgba[i];
        r += c & 255, g += (c >> 8) & 255, b += (c >> 16) & 255;
        if (v->height[i] < lo) lo = v->height[i];
        if (v->height[i] > hi) hi = v->height[i];
      }
    n = app(out, size, n, "  %-12s tile $%02x%s, attr palette %d bank %d, colour about #%02lx%02lx%02lx, kind %s, height %d..%d\n",
            quarter[q], t, t < cache.threshold ? " (below the threshold: solid)" : "", a & 7, (a >> 3) & 1, r / 64, g / 64, b / 64,
            kind_name[kind[ty * TWm + tx]], lo, hi);
  }
  n = app(out, size, n, "  (the game tests the bottom-right tile: that one decides solid or not)\n");
  n = app(out, size, n, "\nkinds around it (. floor  # wall  ~ water  T leaves  , bank  b bush, blank void; [ ] the flagged block):\n");
  for (int dz = -3; dz <= 3; dz++) {
    n = app(out, size, n, "  ");
    for (int dx = -4; dx <= 4; dx++) {
      int qx = (bx + dx) * 2 + 1, qz = (bz + dz) * 2 + 1;
      char c = '-';
      if (qx >= 0 && qz >= 0 && qx < TWm && qz < v->h / 8) c = kind_letter[kind[qz * TWm + qx]];
      n = app(out, size, n, dx == 0 && dz == 0 ? "[%c]" : " %c ", c);
    }
    n = app(out, size, n, "\n");
  }
  n = app(out, size, n, "\nsprite cards within 24 pixels (x, z of the bottom-left; lift; size):\n");
  int found = 0;
  for (int i = 0; i < v->sprites; i++) {
    const DioramaSprite *s = &v->sprite[i];
    if (s->x + s->w < bx * 16 - 24 || s->x > bx * 16 + 40 || s->z < bz * 16 - 24 || s->z > bz * 16 + 40) continue;
    n = app(out, size, n, "  %.0f,%.0f lift %.0f, %.0fx%.0f\n", s->x, s->z, s->lift, s->w, s->h);
    found++;
  }
  if (!found) n = app(out, size, n, "  none\n");
}

// --- battles ----------------------------------------------------------------------------------------
// A battle is staged where it started: the field scene stays (the battle screen has replaced the
// field's tile pictures in video memory, so nothing of it is rebuilt), a clearing is made around
// the player, everything between it and the camera is cut down to stumps, and the battlers stand
// in two lines: the party's monsters nearest the camera with their backs to it, the enemies
// opposite, facing it. They are the monsters' own small sprites from the ROM (app/avatar.h). The
// game's battle runs as it always does; the cards follow its tables live: the one acting lunges
// at its target, one that loses HP flashes and shakes, one that gains HP glows, one knocked out
// fades (an enemy away, a party monster to a ghost). The battle's windows and its effect sprites
// stay flat on top. Without a field scene to stand in (the game was resumed in a battle) the
// battle gets a meadow of its own.

enum {
  BATTLE_MODE = 2,
  W_BATTLE_STATE = 0xd9ec, W_BATTLE_ACTING = 0xdb88, W_BATTLE_TARGET = 0xdb89,
  W_ENEMY_COUNT = 0xda02,                         // wEnemyCountMinusOne
  W_BATTLER_HP = 0xdba3, W_BATTLER_SPECIES = 0xdc3c, W_BATTLER_STATUS = 0xdd1b,
  BATTLE_STATE_ACTIONS = 7,                       // wBattleState while actions are carried out
  CARD_ROW = 32,                                  // the battlers' 24 x 24 cells in the atlas, from this row
  PARTY_GAP = 30, ENEMY_GAP = 34, LEDGE_GAP = 22, LEDGE_ENEMY_Z = -18, ARENA_ENEMY_Z = -20, PARTY_Z = 14, ENEMY_Z = -30,
  BATTLE_PITCH = 44, BATTLE_DIST = 210,           // its camera (diorama_gl.c BATTLE_PITCH_DEG, _SPAN), at 16:9
};

#define COFFIN_SCALE 1.2f                         // the coffin is a small picture (12 x 15): as big as a monster

static struct {
  bool on, own_plane;
  bool whole;                                     // in a room: nothing levelled but under a battler's feet (place_battle)
  bool ledge;                                     // on a ledge of a cliff map (place_on_ledge)
  int gap, enemy_gap, enemy_z;                    // how far apart they stand (battle_form)
  bool fill;                                      // ... and so is what lies between the lines
  bool tiles;                                     // the lines are cut out in whole tiles (in_line)
  int back;                                       // how far behind a line's feet it is levelled
  int foes;                                       // how many enemies are coming, 0 not known
  bool arena;                                     // in 52 or 5d (place_in_arena): the enemies' line a little nearer, clear of the crowd behind it
  bool narrow;                                    // in an arena too narrow for the lines as they are: closer together (place_in_arena)
  int up;                                         // how much higher the enemies' ledge is than the party's (4a's mountain; round 23)
  bool front[8];                                  // drawn over what is before it (big_hides), at front_x
  float front_x[8];
  float start, cx, cz;
  int hp[8], status[8], species[8];
  float hit[8], heal[8], down[8];                 // when it happened (seconds), -100 never
  int acting;
  float last;                                     // the time of the last build
  float lunge[8];                                 // 0 in line .. 1 stepped out at its target
  int lunge_to[8];                                // that target's slot (-1: its own side, a hop)
  int frames_species[8];
  bool frames_ok[8];
  uint8_t frames[8][AVATAR_FRAMES * AVATAR_W * AVATAR_H * 4];
  int coffin_ok;                                  // the coffin's pictures are read: 1, not in this ROM: -1
  uint8_t coffin[AVATAR_FRAMES * AVATAR_W * AVATAR_H * 4];
} battle;

// The field as it was when a battle started on it, put back when the battle is over (instead of
// building it all again, a hitch on a slow device): the battle levels a clearing in the same plane.
static struct {
  bool ok;
  uint32_t cache_version;
  int16_t height[DIORAMA_MAX_W * DIORAMA_MAX_H];
  uint32_t rgba[DIORAMA_MAX_W * DIORAMA_MAX_H], foliage_rgba[DIORAMA_MAX_W * DIORAMA_MAX_H];
  int foliage;
  struct { int16_t x, z; } foliage_at[DIORAMA_FOLIAGE_MAX];
  int mounds;
  struct { int16_t x, z; } mound_at[DIORAMA_FOLIAGE_MAX];
  uint8_t mound_h[DIORAMA_FOLIAGE_MAX][256];
  int props;
  struct { int16_t x, z, w, h, id; } prop[256];
  int cards, heaps;
  uint8_t card[sizeof ((DioramaScene *)0)->card], heap[sizeof ((DioramaScene *)0)->heap];
  int16_t lift[DIORAMA_MAX_W * DIORAMA_MAX_H];
  bool oblique, room;
  int moat, lboxes, clouds, low, sunk, wall_rows, back_wall, leaf_x, leaf_z;
  bool lobed, warm, sea, endless, round;
  int far_w;
  int shaft, upper;
  uint8_t trunk[DIORAMA_MAX_W];
  int16_t under[DIORAMA_MAX_W * DIORAMA_MAX_H], side_low[DIORAMA_MAX_W * DIORAMA_MAX_H];
  uint8_t step[DIORAMA_MAX_W * DIORAMA_MAX_H];
  uint8_t side[2][(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];
  int side_pats;
  uint8_t hang[DIORAMA_MAX_W * DIORAMA_MAX_H], dusk[DIORAMA_MAX_W * DIORAMA_MAX_H];
  bool hangs;
  int hang_x, hang_z;
  struct { int16_t x, z, w, h; bool facade; } side_pat[DIORAMA_SIDE_PATS];
  struct { int16_t x0, x1, r0, r1, p; uint32_t rgb; } lbox[4096];
  struct { int16_t x0, z0, x1, z1; } cloud[64];
} field_copy;

static void keep_field(const DioramaScene *v) {
  size_t n = (size_t)v->w * v->h;
  memcpy(field_copy.height, v->height, n * sizeof v->height[0]);
  memcpy(field_copy.rgba, v->rgba, n * 4);
  memcpy(field_copy.foliage_rgba, v->foliage_rgba, n * 4);
  field_copy.foliage = v->foliage;
  memcpy(field_copy.foliage_at, v->foliage_at, sizeof v->foliage_at);
  field_copy.mounds = v->mounds;
  memcpy(field_copy.mound_at, v->mound_at, sizeof v->mound_at[0] * (size_t)v->mounds);
  memcpy(field_copy.mound_h, v->mound_h, sizeof v->mound_h[0] * (size_t)v->mounds);
  field_copy.props = v->props;
  memcpy(field_copy.prop, v->prop, sizeof v->prop);
  field_copy.cards = v->cards;
  memcpy(field_copy.card, v->card, sizeof v->card);
  field_copy.heaps = v->heaps;
  memcpy(field_copy.heap, v->heap, sizeof v->heap[0] * (size_t)v->heaps);
  memcpy(field_copy.lift, v->lift, n * sizeof v->lift[0]);
  field_copy.oblique = v->oblique, field_copy.room = v->room, field_copy.lobed = v->lobed, field_copy.warm = v->warm, field_copy.sea = v->sea, field_copy.endless = v->endless, field_copy.round = v->round, field_copy.far_w = v->far_w, field_copy.shaft = v->shaft, field_copy.upper = v->upper, field_copy.lboxes = v->lboxes, field_copy.clouds = v->clouds, field_copy.low = v->low, field_copy.sunk = v->sunk, field_copy.wall_rows = v->wall_rows, field_copy.back_wall = v->back_wall, field_copy.leaf_x = v->leaf_x, field_copy.leaf_z = v->leaf_z;
  memcpy(field_copy.trunk, v->trunk, sizeof v->trunk);
  memcpy(field_copy.under, v->under, sizeof v->under);
  memcpy(field_copy.side_low, v->side_low, sizeof v->side_low);
  memcpy(field_copy.step, v->step, sizeof v->step);
  field_copy.side_pats = v->side_pats;
  field_copy.moat = v->moat, field_copy.hangs = v->hangs, field_copy.hang_x = v->hang_x, field_copy.hang_z = v->hang_z;
  memcpy(field_copy.hang, v->hang, sizeof v->hang);
  memcpy(field_copy.dusk, v->dusk, sizeof v->dusk);
  memcpy(field_copy.side, v->side, sizeof v->side);
  memcpy(field_copy.side_pat, v->side_pat, sizeof v->side_pat);
  memcpy(field_copy.lbox, v->lbox, sizeof v->lbox);
  memcpy(field_copy.cloud, v->cloud, sizeof v->cloud);
  field_copy.cache_version = cache.version;
  field_copy.ok = true;
}

static void restore_field(DioramaScene *v) {
  size_t n = (size_t)v->w * v->h;
  memcpy(v->height, field_copy.height, n * sizeof v->height[0]);
  memcpy(v->rgba, field_copy.rgba, n * 4);
  memcpy(v->foliage_rgba, field_copy.foliage_rgba, n * 4);
  v->foliage = field_copy.foliage;
  memcpy(v->foliage_at, field_copy.foliage_at, sizeof v->foliage_at);
  v->mounds = field_copy.mounds;
  memcpy(v->mound_at, field_copy.mound_at, sizeof v->mound_at[0] * (size_t)v->mounds);
  memcpy(v->mound_h, field_copy.mound_h, sizeof v->mound_h[0] * (size_t)v->mounds);
  v->mounds_version++;
  v->props = field_copy.props;
  memcpy(v->prop, field_copy.prop, sizeof v->prop);
  v->cards = field_copy.cards;
  memcpy(v->card, field_copy.card, sizeof v->card);
  v->heaps = field_copy.heaps;
  memcpy(v->heap, field_copy.heap, sizeof v->heap[0] * (size_t)v->heaps);
  prop_tops(v);
  memcpy(v->lift, field_copy.lift, n * sizeof v->lift[0]);
  v->oblique = field_copy.oblique, v->room = field_copy.room, v->lobed = field_copy.lobed, v->warm = field_copy.warm, v->sea = field_copy.sea, v->endless = field_copy.endless, v->round = field_copy.round, v->far_w = field_copy.far_w, v->shaft = field_copy.shaft, v->upper = field_copy.upper, v->lboxes = field_copy.lboxes, v->clouds = field_copy.clouds, v->low = field_copy.low, v->sunk = field_copy.sunk, v->wall_rows = field_copy.wall_rows, v->back_wall = field_copy.back_wall, v->leaf_x = field_copy.leaf_x, v->leaf_z = field_copy.leaf_z;
  memcpy(v->trunk, field_copy.trunk, sizeof v->trunk);
  memcpy(v->under, field_copy.under, sizeof v->under);
  memcpy(v->side_low, field_copy.side_low, sizeof v->side_low);
  memcpy(v->step, field_copy.step, sizeof v->step);
  v->side_pats = field_copy.side_pats;
  v->moat = field_copy.moat, v->hangs = field_copy.hangs, v->hang_x = field_copy.hang_x, v->hang_z = field_copy.hang_z;
  memcpy(v->hang, field_copy.hang, sizeof v->hang);
  memcpy(v->dusk, field_copy.dusk, sizeof v->dusk);
  memcpy(v->side, field_copy.side, sizeof v->side);
  memcpy(v->side_pat, field_copy.side_pat, sizeof v->side_pat);
  memcpy(v->lbox, field_copy.lbox, sizeof v->lbox);
  memcpy(v->cloud, field_copy.cloud, sizeof v->cloud);
  v->props_version++;
  v->heights_version++;
  v->colours_version++;
  v->foliage_version++;
}
// a map of ledges one above the other (4e's pillar, 01's tree, 4c): not an island in the sky, whose top is level
static bool cliff_map(const DioramaScene *v) { return v->oblique && v->leaf_x < 0; }
static float field_px, field_pz;                  // the player on the last field scene
// transitions: the last scene built (have_scene, the game frame), a battle's crumble (the frame it
// started) and the battle's ground rising (the frame it started)
enum { HOLD_FRAMES = 240, CRUMBLE_FRAMES = 84, CRUMBLE_WAIT = 150, RISE_FRAMES = 50, BATTLE_SETTLE = 60 };
static bool have_scene;
static uint64_t shown_frame, crumble_from, rise_from;
static float smoothstep01(float t) { t = t < 0 ? 0 : t > 1 ? 1 : t; return t * t * (3 - 2 * t); }
// the game's time in frames, going on while the screen is off (frame_count counts pictures; the
// game loads a battle's pictures with the screen off, and the battle starting must not stop there);
// never 0 (crumble_from and rise_from are 0 when not set)
static uint64_t game_time(GB *gb) { return gb->cycles / FRAME_CYCLES + 1; }
static void set_fade(DioramaScene *v, GB *gb);

static float noise2(int x, int y) {
  uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return (float)((h ^ (h >> 16)) & 0xffff) / 65535.0f;
}

// a meadow with a hedge behind the enemies, for a battle with no field scene
static void meadow(DioramaScene *v) {
  v->w = 320, v->h = 256;
  int W = v->w;
  for (int z = 0; z < v->h; z++)
    for (int x = 0; x < W; x++) {
      int i = z * W + x;
      float n = noise2(x / 3, z / 3) * 0.6f + noise2(x, z) * 0.4f;
      int r = 70 + (int)(n * 40), g = 140 + (int)(n * 50), b = 60 + (int)(n * 25), mat = DIORAMA_MAT_PLAIN, h = 0;
      if (noise2(x / 2 + 999, z / 2) > 0.985f) r = 240, g = 230, b = 120;          // flowers
      float edge = 96 + 10 * sinf(x * 0.07f) + 6 * noise2(x / 8, 7);
      if (z < edge) {
        float d = (edge - z) / 10.0f;
        h = 6 + (int)(10 * fminf(d, 1.0f) + 3 * noise2(x / 2, z / 2));
        r = 40 + (int)(n * 30), g = 100 + (int)(n * 50), b = 40 + (int)(n * 20), mat = DIORAMA_MAT_LEAVES;
      }
      v->height[i] = (int16_t)h;
      v->rgba[i] = (uint32_t)r | (uint32_t)g << 8 | (uint32_t)b << 16 | (uint32_t)mat << 24;
    }
  v->foliage = v->fronts = v->mounds = v->props = v->cards = v->heaps = 0, v->bare = false, v->endless = false, v->far_w = 0;
  v->props_version++;
  v->heights_version++;
  v->colours_version++;
  v->foliage_version++;
  v->mounds_version++;
}

// The clearing and the cut: nothing stands between the camera and the battle.
// whether map pixel (x, z) is where a line of battlers stands (a strip across the arena)
static bool in_line(float x, float z) {
  float pz = battle.cz + PARTY_Z, ez = battle.cz + battle.enemy_z, w = battle.gap < PARTY_GAP ? battle.enemy_gap + 12.0f : 56;
  // (whole tiles: a wall cut in the middle of one kept the floor's picture on what was left standing, a
  // strip of floor along the top of every dungeon's wall, and a pale shelf in the sea; 12-23, round 23)
  if (battle.fill) {
    // (levelled, it is one floor from line to line)
    if (z >= ez && z <= pz) z = ez;
  }
  if (battle.tiles) {
    int tx = (int)floorf(x / 8), tz = (int)floorf(z / 8);
    return tx >= (int)floorf((battle.cx - w) / 8) && tx < (int)ceilf((battle.cx + w) / 8) &&
           ((tz >= (int)floorf((pz - battle.back) / 8) && tz < (int)ceilf((pz + 7) / 8)) || (tz >= (int)floorf((ez - battle.back) / 8) && tz < (int)ceilf((ez + 7) / 8)));
  }
  return fabsf(x - battle.cx) < w && ((z > pz - battle.back && z < pz + 7) || (z > ez - battle.back && z < ez + 7));
}

// the same for a hedge over its trunks (hedge_hang): whole trees across, no half trunk at the line's end
static bool hedge_cut(int x, int z) {
  float x0 = (float)(x & ~15), x1 = x0 + 15;
  return in_line(battle.cx < x0 ? x0 : battle.cx > x1 ? x1 : battle.cx, (float)z);
}

// whether any pixel of map tile (tx, ty) is in a line (the lines don't keep to the tile grid)
static bool tile_in_line(int tx, int ty) {
  for (int y = 0; y < 8; y += 7)
    for (int x = 0; x < 8; x += 7)
      if (in_line(tx * 8 + (float)x, ty * 8 + (float)y)) return true;
  return false;
}

// Outdoors, a wall's tile between the lines or just before the party is levelled and paved as in them (12-22,
// round 22: 32's town wall stayed as slabs of brick between the lines and under the party's boxes). Only what would
// be cut to a slab: a wall behind the enemies stands as it did (33's back wall got a gap at each end)
static bool wall_by_line(const DioramaScene *v, int tx, int ty) {
  if (v->hangs || v->moat || v->room || kind[ty * (v->w / 8) + tx] != K_WALL) return false;
  float x = tx * 8 + 4.0f, z = ty * 8 + 4.0f;
  if (battle.tiles && z < battle.cz + PARTY_Z) return false;   // (between the lines all is floor by now: only before the party)
  return fabsf(x - battle.cx) < 64 && z - 4 > battle.cz + battle.enemy_z - 10 && z < battle.cz + PARTY_Z + 24;
}

// a floor tile beside water: the shore's edge is drawn in it (3d: a line of it went on over the levelled lake)
static bool shore_tile(const DioramaScene *v, int tx, int ty) {
  if (v->room || v->hangs || v->moat || tile_mat(tx, ty) != DIORAMA_TM_NONE) return false;
  int TWm = v->w / 8;
  for (int d = 0; d < 4; d++) {
    int x = tx + (d == 0) - (d == 1), y = ty + (d == 2) - (d == 3);
    if (x >= 0 && y >= 0 && x < TWm && y < v->h / 8 && (kind[y * TWm + x] == K_WATER || kind[y * TWm + x] == K_BANK)) return true;
  }
  return false;
}

// The ground the battle needs: where the two lines stand is levelled and paved with the nearest
// floor's own tiles (no monster on a cut-down bush or rock), and everything else in front of the
// enemies is cut down to stumps, so nothing stands between the camera and the battle. own: the
// plane is the battle's own meadow (no map tiles to go by).
// A gate floor's walls (GATE_FACE) for a battle: whole blocks of them go from the battlers' lines, those in
// front of the enemies are low, and what stays is built again as gate_walls does, with its own front and its
// edge lines. (Cut a pixel at a time, the floor paved over them ran up the walls behind the enemies, and
// scraps of wall lay about; 12-23, round 23)
static void gate_arena(DioramaScene *v, int ez) {
  enum { LOW = 2, SCRAP = 4 };
  static uint8_t part[sizeof gate_part], high[sizeof gate_part], seen[sizeof gate_part];
  static int todo[sizeof gate_part];
  int W = v->w, BW = W / 16, BH = v->h / 16, n = BW * BH;
  memcpy(part, gate_part, sizeof part);
  for (int i = 0; i < n; i++) {
    int bx = i % BW * 16, bz = i / BW * 16;
    seen[i] = 0, high[i] = gate_part[i] > GATE_TOP ? bz + 8 > ez - 10 ? LOW : 16 : 0;
    bool line = false;
    for (int q = 0; q < 4 && high[i]; q++) line |= tile_in_line(bx / 8 + q % 2, bz / 8 + q / 2) || wall_by_line(v, bx / 8 + q % 2, bz / 8 + q / 2);
    if (line) high[i] = 0;
  }
  // (a low piece of a few blocks goes too)
  for (int i = 0; i < n; i++) {
    if (high[i] != LOW || seen[i]) continue;
    int got = 0, at = 0;
    todo[got++] = i, seen[i] = 1;
    for (; at < got; at++) {
      int c = todo[at];
      const int nb[4] = {c % BW ? c - 1 : -1, c % BW + 1 < BW ? c + 1 : -1, c - BW, c + BW < n ? c + BW : -1};
      for (int k = 0; k < 4; k++) if (nb[k] >= 0 && high[nb[k]] == LOW && !seen[nb[k]]) seen[nb[k]] = 1, todo[got++] = nb[k];
    }
    if (got < SCRAP) for (int k = 0; k < got; k++) high[todo[k]] = 0;
  }
  // (the edge lines where a wall ends or is lower: gate_lid asks gate_part; put back below)
  for (int h = LOW; h <= 16; h += 16 - LOW) {
    for (int i = 0; i < n; i++) gate_part[i] = high[i] >= h ? GATE_MID : 0;
    for (int i = 0; i < n; i++) {
      if (high[i] != h) continue;
      int bx = i % BW * 16, bz = i / BW * 16, lid = gate_lid(i, BW), lkey = tile_key(lid % BW * 2, lid / BW * 2);
      bool front = i + BW >= n || high[i + BW] < h;
      bool l = i % BW && !gate_part[i - 1], r = i % BW + 1 < BW && !gate_part[i + 1];
      int fkey = l && r ? 0x20 : l ? 0x06 : r ? 0x0a : 0x08;
      if (gate_first[fkey] < 0) fkey = 0x08;
      for (int p = 0; p < 256; p++) {
        int d = (bz + p / 16) * W + bx + p % 16;
        bool known = lkey >= 0 && lkey < 64;
        if (known) v->rgba[d] = gate_pic[lkey][p];
        v->height[d] = (int16_t)h;
        if (front && gate_first[fkey] >= 0) v->foliage_rgba[d] = (gate_pic[fkey][p] & 0xffffffu) | 0xfe000000u;
      }
      memset(&v->step[(bz + 15) * W + bx], front ? 3 : 0, 16);
    }
  }
  memcpy(gate_part, part, sizeof part);
  for (int i = 0; i < n; i++) {
    if (high[i] || part[i] <= GATE_TOP) continue;
    for (int p = 0; p < 256; p++) {
      int d = (i / BW * 16 + p / 16) * W + i % BW * 16 + p % 16;
      if (gate_ground_ok) v->rgba[d] = gate_ground[p];
      v->height[d] = 0;
    }
    memset(&v->step[(i / BW * 16 + 15) * W + i % BW * 16], 0, 16);
  }
}

static void pave_block(DioramaScene *v, int bx, int bz);
static void clear_arena(DioramaScene *v, bool own) {
  int W = v->w, TWm = W / 8, THm = v->h / 8, ez = (int)battle.cz + battle.enemy_z;
  bool paved = false, gate = gate_form() == GATE_FACE;
  battle.tiles = !own && !v->hangs && !v->moat;
  battle.fill = false;
  if (battle.tiles) ez = v->room ? (int)floorf((ez - battle.back) / 8.0f) * 8 + 9 : (int)floorf((ez - 10) / 8.0f) * 8 + 10;   // (what is cut to stumps too)
  if (!own && !gate) {
    int pz = (int)battle.cz + PARTY_Z;
    int src = plain_floor_tile(v, (int)battle.cx - 96, ez - 32, (int)battle.cx + 96, pz + 32, false);
    if (src >= 0) {
      int sx = (src % TWm) * 8, sy = (src / TWm) * 8;
      paved = battle.fill = true;
      for (int ty = 0; ty < THm; ty++)
        for (int tx = 0; tx < TWm; tx++) {
          if ((kind[ty * TWm + tx] == K_FLOOR && !shore_tile(v, tx, ty)) || (!tile_in_line(tx, ty) && !wall_by_line(v, tx, ty))) continue;
          for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++)
              // (a hedge over its trunks only where it is levelled: what stays of its tiles keeps its
              // leaves, or its top was paved; 12-22, round 20)
              // (and round a moat's platform only what is levelled over it: its picture lies further up)
              if (v->moat ? in_line((float)(tx * 8 + x), (float)(ty * 8 + y)) || v->height[(ty * 8 + y) * W + tx * 8 + x] == 0
                          : !v->hangs || hedge_cut(tx * 8 + x, ty * 8 + y))
                v->rgba[(ty * 8 + y) * W + tx * 8 + x] = (v->rgba[(sy + y) * W + sx + x] & 0xffffffu) | (uint32_t)DIORAMA_MAT_PLAIN << 24;
        }
    }
  }
  battle.fill = false;
  int kept = 0;
  for (int f = 0; f < v->foliage; f++) {
    float fx = v->foliage_at[f].x + 8.0f, fz = v->foliage_at[f].z + 8.0f;
    if (in_line(fx, fz) || in_line(fx, fz - 8) || in_line(fx, fz + 8) || fz > ez - 10) continue;
    v->foliage_at[kept++] = v->foliage_at[f];
  }
  v->foliage = kept;
  v->foliage_version++;
  // (a gate floor's columns and peaks: open floor where one goes)
  kept = 0;
#define GATE_STAYS(bx, bz) ((bz) + 16 < ez - 12 || fabsf((bx) + 8.0f - battle.cx) > 200)
  for (int k = 0; k < v->heaps; k++) {
    int bx = v->heap[k].x, bz = v->heap[k].z;
    if (!GATE_STAYS(bx, bz)) continue;
    // (the last row left is seen whole, and stands on floor: built as inner ones they were lids over a dark pit)
    if (v->heap[k].form == DIORAMA_HEAP_DRUM && !(GATE_STAYS(bx, bz + 16) && GATE_STAYS(bx - 16, bz) && GATE_STAYS(bx + 16, bz))) v->heap[k].inner = false;
    v->heap[kept++] = v->heap[k];
  }
  // (a column's block and the open one behind it, also where none was built: dark squares lay about)
  for (int i = 0; i < W / 16 * (v->h / 16) && !own && gate_ground_ok && gate_form() > GATE_FACE; i++) {
    int bx = i % (W / 16) * 16, bz = i / (W / 16) * 16;
    int foot = bz + (gate_form() == DIORAMA_HEAP_DRUM ? 16 : 0);
    if (!gate_part[i] || GATE_STAYS(bx, foot)) continue;
    for (int p = 0; p < 256; p++) v->rgba[(bz + p / 16) * W + bx + p % 16] = gate_ground[p];
  }
#undef GATE_STAYS
  if (kept != v->heaps) v->heaps = kept, v->props_version++;
  kept = 0;
  for (int m = 0; m < v->mounds; m++) {
    float mx = v->mound_at[m].x + 8.0f, mz = v->mound_at[m].z + 8.0f;
    if (in_line(mx, mz) || in_line(mx, mz - 8) || in_line(mx, mz + 8)) {
      if (!own) pave_block(v, (int)v->mound_at[m].x & ~15, (int)v->mound_at[m].z & ~15);   // (its picture lay flat there, 05's rocks)
      continue;
    }
    if (kept != m) {
      v->mound_at[kept] = v->mound_at[m];
      memcpy(v->mound_h[kept], v->mound_h[m], sizeof v->mound_h[0]);
    }
    kept++;
  }
  v->mounds = kept;
  v->mounds_version++;
  battle.fill = !own;
  // (the moat where the picture it reads is paved now: its own block)
  for (int i = 0; i + v->moat * W < W * v->h && v->moat; i++) {
    int z = i / W + v->moat;
    if (v->height[i] == -v->moat && in_line((float)(i % W), (float)z) && v->height[z * W + i % W] != 0) v->step[i] = 7;
  }
  static uint8_t cut[DIORAMA_MAX_W * DIORAMA_MAX_H / 64];   // hedge tiles with a tree cut down
  memset(cut, 0, sizeof cut);
  if (gate) gate_arena(v, ez);
  for (int z = 0; z < v->h && !gate; z++)
    for (int x = 0; x < W; x++) {
      int i = z * W + x, h = v->height[i];
      if (h == DIORAMA_VOID) continue;
      if (v->moat && in_line((float)x, (float)z)) v->step[i] = 0;
      bool hedge = v->hangs && kind[(z / 8) * TWm + x / 8] == K_LEAVES;
      if (hedge ? hedge_cut(x, z) : in_line((float)x, (float)z) || (paved && wall_by_line(v, x / 8, z / 8))) h = 0;
      // (beside the enemies' line a tree stays whole: cut half through it stood on its own flat front)
      // (from the very next row: one row left at its full height stood across the line as a fin, map 61;
      // nor the tip of a tree that starts just there)
      else if ((hedge ? z >= ez + 7 || (z >= ez - 1 && z >= 8 && kind[(z / 8 - 1) * TWm + x / 8] != K_LEAVES) : z > ez - 10) && h > 2) h = 2;
      // (cut down, it no longer hangs over anything, and its trunks in the row go with it)
      if (hedge && h != v->height[i]) v->hang[i] = 0, cut[(z / 8) * TWm + x / 8] = 1;
      if (hedge && h <= 2 && hedge_foot(v, x / 8, z / 8)) v->foliage_rgba[i] = 0;
      v->height[i] = (int16_t)h;
    }
  // (nor is the ground at a cut tree's foot in its shade: the first tree up from it says)
  for (int i = 0; i < W * v->h && v->hangs; i++)
    for (int k = 0; k <= 16 && v->dusk[i] && i / W >= k; k++) {
      int t = ((i / W - k) / 8) * TWm + i % W / 8;
      if (kind[t] != K_LEAVES) continue;
      if (cut[t]) v->dusk[i] = 0;
      break;
    }
  v->heights_version++;
  v->colours_version++;
}

// What hides a battler (12-22, round 19: 08's enemy stood behind the throne's back, 3f's in a tree and
// an ally in the church, 49's and 4d's allies behind the flames). A battler must be seen whole:
// - a thing too big to leave out (a house, 08's roots, or one with no ground under its picture) moves the
//   battle to the nearest place where it hides none, the middle one first;
// - the small props and cards that still hide one are left out until the field is put back;
// - with one still hidden by a big thing, the battlers are drawn over it (build_battle, depth_z).
// In a room the battle goes to where its lines stand on floor, and the room stays as it is (47's altar was
// cut to rubble, a slab of carpet laid over its wall): a picture leaning into the wall behind it is drawn
// over that wall, a battler in a pool gets a block of the floor beside it, a dais is stood on. Only a room
// too tight for that is levelled as the open maps are (clear_arena). So too on a platform in a moat (44, 4b:
// slabs of its floor lay across the lava): a battler past its edge has one block of it under its feet.
enum { BATTLE_SLOTS = 6 };
// How the two lines stand (12-23, round 23): in a small room, a corridor or on a ledge closer together, down to
// their pictures side by side (the party's boxes are 17 wide), instead of in a wall or on a slab over the dark
enum { BATTLE_FORMS = 4, LEDGE_FORMS = 6, PILLAR_GAP = 48 };
static const struct { int8_t gap, enemy_gap, enemy_z, cost; } battle_form[LEDGE_FORMS] = {{PARTY_GAP, ENEMY_GAP, ENEMY_Z, 0}, {24, 26, -24, 8}, {19, 20, -18, 16}, {19, 20, -12, 22}, {22, 22, -18, 10}, {PILLAR_GAP, PILLAR_GAP, -10, 22}};
static void take_form(int f) { battle.gap = battle_form[f].gap, battle.enemy_gap = battle_form[f].enemy_gap, battle.enemy_z = battle_form[f].enemy_z; }
static int slot_x(int i) { return (i % 3 - 1) * (i < 3 ? battle.enemy_gap : battle.gap); }
static int slot_z(int i) { return i < 3 ? battle.enemy_z : PARTY_Z; }
// (one enemy stands in the middle; allies are mostly three)
static float slot_weight(int i) { return i >= 3 || i == 1 ? 1 : battle.foes == 1 ? 0.15f : battle.foes > 1 ? 1 : 0.6f; }

static bool big_prop(const DioramaScene *v, int k) {
  const DioramaProp *pd = &diorama_props[v->prop[k].id];
  return pd->pave == 3 || v->prop[k].w > 48 || v->prop[k].h > 48;
}

// the lines from a battler's picture (its feet at x, z, y high) to the battle's camera, and what crosses them
typedef struct { float e[3], p[9][3]; } Sight;
static Sight sight_of(float cx, float cz, float x, float y, float z) {
  const float pitch = BATTLE_PITCH * 3.14159265f / 180, s = sinf(pitch), c = cosf(pitch);
  Sight q = {{cx, 9 + s * BATTLE_DIST, cz + 7 + c * BATTLE_DIST}, {{0}}};
  for (int i = 0; i < 9; i++) {
    float up = 2 + (i / 3) * 7.0f;
    q.p[i][0] = x + (i % 3 - 1) * 7.0f, q.p[i][1] = y + up * c, q.p[i][2] = z - up * s;
  }
  return q;
}

static bool prop_hides(const DioramaScene *v, int k, const Sight *q) {
  int n;
  const DioramaPropVert *m = diorama_prop_mesh(v->prop[k].id, &n);
  float ox = v->prop[k].x, oz = v->prop[k].z;
  // (most things are nowhere near: past them on every line)
  if (ox > q->p[2][0] + 60 || ox + v->prop[k].w < q->p[0][0] - 60 || oz + v->prop[k].h < q->p[6][2]) return false;
  // (nor does a line that misses the box round its mesh meet any of it: 3c's eggs took a second)
  static float box[256][6];
  static uint8_t boxed[256];
  int id = v->prop[k].id;
  float now[6], *bx = id < 256 ? box[id] : now;
  if (id >= 256 || !boxed[id]) {
    for (int i = 0; i < 3; i++) bx[i] = 1e9f, bx[i + 3] = -1e9f;
    for (int i = 0; i < n; i++) {
      const float at[3] = {m[i].x, m[i].y, m[i].z};
      for (int a = 0; a < 3; a++) bx[a] = fminf(bx[a], at[a] - 0.01f), bx[a + 3] = fmaxf(bx[a + 3], at[a] + 0.01f);
    }
    if (id < 256) boxed[id] = 1;
  }
  int line[9], lines = 0;
  const float o[3] = {ox, 0, oz};
  for (int i = 0; i < 9; i++) {
    float from = 0, to = 1e9f;
    for (int a = 0; a < 3; a++) {
      float d = q->e[a] - q->p[i][a], at = q->p[i][a] - o[a];
      if (fabsf(d) < 1e-4f) { if (at < bx[a] || at > bx[a + 3]) to = -1; continue; }
      float t0 = (bx[a] - at) / d, t1 = (bx[a + 3] - at) / d;
      from = fmaxf(from, fminf(t0, t1)), to = fminf(to, fmaxf(t0, t1));
    }
    if (from <= to) line[lines++] = i;
  }
  if (!lines) return false;
  for (int t = 0; t + 2 < n; t += 3) {
    const DioramaPropVert *a = &m[t], *b = &m[t + 1], *c = &m[t + 2];
    // (all of it on one side of every line, 45's columns: most of a big mesh; round 23)
    float bx = q->e[0] - ox, tx0 = q->p[0][0] < q->e[0] ? q->p[0][0] - ox : bx, tx1 = q->p[2][0] > q->e[0] ? q->p[2][0] - ox : bx;
    if ((a->x > tx1 && b->x > tx1 && c->x > tx1) || (a->x < tx0 && b->x < tx0 && c->x < tx0)) continue;
    if (oz + a->z < q->p[6][2] && oz + b->z < q->p[6][2] && oz + c->z < q->p[6][2]) continue;
    float ax = ox + a->x, ay = a->y, az = oz + a->z;
    float ux = b->x - a->x, uy = b->y - a->y, uz = b->z - a->z, wx = c->x - a->x, wy = c->y - a->y, wz = c->z - a->z;
    for (int l = 0; l < lines; l++) {
      int i = line[l];
      float dx = q->e[0] - q->p[i][0], dy = q->e[1] - q->p[i][1], dz = q->e[2] - q->p[i][2];
      float hx = dy * wz - dz * wy, hy = dz * wx - dx * wz, hz = dx * wy - dy * wx, det = ux * hx + uy * hy + uz * hz;
      if (fabsf(det) < 1e-4f) continue;
      float sx = q->p[i][0] - ax, sy = q->p[i][1] - ay, sz = q->p[i][2] - az;
      float f = (sx * hx + sy * hy + sz * hz) / det;
      if (f < 0 || f > 1) continue;
      float gx = sy * uz - sz * uy, gy = sz * ux - sx * uz, gz = sx * uy - sy * ux, g = (dx * gx + dy * gy + dz * gz) / det;
      if (g < 0 || f + g > 1) continue;
      if ((wx * gx + wy * gy + wz * gz) / det > 0.002f) return true;
    }
  }
  return false;
}

static bool card_hides(const DioramaScene *v, int k, const Sight *q) {
  const float pitch = BATTLE_PITCH * 3.14159265f / 180, s = sinf(pitch), c = cosf(pitch);
  float y0 = v->card[k].rise, z0 = v->card[k].z - 2.0f, at = y0 * s + z0 * c;   // (it faces the camera, as they do)
  for (int i = 0; i < 9; i++) {
    float from = q->p[i][1] * s + q->p[i][2] * c, to = q->e[1] * s + q->e[2] * c, t = (at - from) / (to - from);
    if (t <= 0.002f || t >= 1) continue;
    float x = q->p[i][0] + (q->e[0] - q->p[i][0]) * t, y = q->p[i][1] + (q->e[1] - q->p[i][1]) * t, z = q->p[i][2] + (q->e[2] - q->p[i][2]) * t;
    float up = (y - y0) * c - (z - z0) * s;
    if (x > v->card[k].x0 && x < v->card[k].x1 && up > 0 && up < v->card[k].h) return true;
  }
  return false;
}

// whether a thing on x0..x1 with its foot at z stands where the battler's feet are (04's sign, half behind them)
static bool underfoot(int x0, int x1, int z, float x, float fz) { return x1 > x - 8 && x0 < x + 8 && z > fz - 12 && z < fz + 18; }

static float seat_at(const DioramaScene *v, float x, float z) {
  int px = (int)x, pz = (int)z;
  float y = v->props && !v->flat && px >= 0 && pz >= 0 && px < v->w && pz < v->h ? prop_top[pz * v->w + px] : 0;
  return battle.whole ? fmaxf(y, dais_rise(x, z)) : y;
}

static int ground_at(const DioramaScene *v, float x, float z) {   // DIORAMA_VOID off the map
  int px = (int)x, pz = (int)z;
  return px < 0 || pz < 0 || px >= v->w || pz >= v->h ? DIORAMA_VOID : v->height[pz * v->w + px];
}

// whether the room's walls hide a battler: what stands before its feet, or (behind) what it leans into.
// Nothing up to `low` counts: a step 8 high before its feet (47's front steps) is drawn over, not levelled
static bool walls_hide(const DioramaScene *v, const Sight *q, float feet, bool behind, int low) {
  for (int i = 0; i < 9; i++) {
    float dx = q->e[0] - q->p[i][0], dy = q->e[1] - q->p[i][1], dz = q->e[2] - q->p[i][2];
    for (float z = q->p[i][2]; behind ? z < feet : z < feet + 48; z += 2) {
      if (!behind && z < feet) continue;
      float t = (z - q->p[i][2]) / dz;
      int h = ground_at(v, q->p[i][0] + dx * t, z);
      if (h != DIORAMA_VOID && h > low && (low == 0 || i % 3 == 1) && h > q->p[i][1] + dy * t + 1) return true;
    }
  }
  return false;
}

static bool big_hides(const DioramaScene *v, float cx, float cz, float x, float z) {
  Sight q = sight_of(cx, cz, x, seat_at(v, x, z), z);
  for (int k = 0; k < v->props; k++)
    if (big_prop(v, k) && prop_hides(v, k, &q)) return true;
  return false;
}

// black round the room: one colour all over, nothing standing there
static bool outside(const DioramaScene *v, float x, float z) {
  int tx = (int)x / 8, ty = (int)z / 8, W = v->w;
  if (kind[ty * (W / 8) + tx] != K_WALL || tile_mat(tx, ty) != DIORAMA_TM_NONE) return false;
  for (int i = 0; i < 64; i++)
    if ((v->rgba[(ty * 8 + i / 8) * W + tx * 8 + i % 8] ^ v->rgba[ty * 8 * W + tx * 8]) & 0xffffffu) return false;
  return true;
}

// a tile of the things built up out of a room's floor: a table, a stool, a chest (not a counter: all of it)
static bool furniture(const DioramaScene *v, int tx, int ty) {
  if (tx < 0 || ty < 0 || tx >= v->w / 8 || ty >= v->h / 8) return false;
  int m = tile_mat(tx, ty), h = v->height[(ty * 8 + 4) * v->w + tx * 8 + 4];
  // (a table's front, under its labelled top)
  if (m == DIORAMA_TM_NONE && ty > 0 && h >= 0 && h <= 12 && kind[ty * (v->w / 8) + tx] == K_WALL) m = tile_mat(tx, ty - 1), h = v->height[(ty * 8 - 4) * v->w + tx * 8 + 4];
  // (13's shelves in the middle of the room: all their height is at their foot)
  if (m == DIORAMA_TM_STAND && h > 16 && ty > 0 && tile_mat(tx, ty - 1) == m) h = v->height[(ty * 8 - 4) * v->w + tx * 8 + 4] == 0 ? 0 : h;
  return (m == DIORAMA_TM_LOW || m == DIORAMA_TM_STAND) && h != DIORAMA_VOID && h <= 16;
}

// What stands between the two lines (12-23, round 23: 05's hay, 06's and 0c's tables, 42's hedge): the fight
// should be across open floor. (between: whether a thing on x0..x1 with its foot at z is)
static bool between(float cx, float cz, float x0, float x1, float z) {
  int w = battle.gap + 6;
  return x1 > cx - w && x0 < cx + w && z > cz + battle.enemy_z + 1 && z < cz + PARTY_Z;
}

static int walls_between_at(const DioramaScene *v, float cx, float cz);
static float between_cost(const DioramaScene *v, float cx, float cz, float best) {
  float cost = v->room && walls_between_at(v, cx, cz) > 2 ? 40 : 0;
  int w = battle.gap + 4;
  for (float z = cz + battle.enemy_z + 5; z < cz + PARTY_Z - 4 && cost < best; z += 8)
    for (float x = cx - w + 4; x < cx + w; x += 8) {
      int h = ground_at(v, x, z), k = h == DIORAMA_VOID ? K_VOID : kind[(int)z / 8 * (v->w / 8) + (int)x / 8];
      cost += h == DIORAMA_VOID ? (v->bare ? 0 : 1) : k == K_WATER || k == K_SKY || k == K_BANK || h < -2 ? 0.3f : furniture(v, (int)x / 8, (int)z / 8) ? 0.8f : h > 2 && k != K_FLOOR ? (v->room ? 3 : 0.8f) : 0;
    }
  for (int k = 0; k < v->cards; k++) cost += between(cx, cz, v->card[k].x0, v->card[k].x1, v->card[k].z) ? 5 : 0;
  for (int k = 0; k < v->props; k++)
    if (!diorama_props[v->prop[k].id].wall && between(cx, cz, v->prop[k].x, v->prop[k].x + v->prop[k].w, v->prop[k].z + v->prop[k].h - 2)) cost += big_prop(v, k) ? 14 : 7;
  return cost;
}

// how many tiles of wall stand between the lines
static int walls_between_at(const DioramaScene *v, float cx, float cz) {
  int n = 0, w = battle.gap + 4;
  for (float z = cz + battle.enemy_z + 5; z < cz + PARTY_Z - 4; z += 8)
    for (float x = cx - w + 4; x < cx + w; x += 8) {
      int h = ground_at(v, x, z);
      n += h != DIORAMA_VOID && h > 7 && kind[(int)z / 8 * (v->w / 8) + (int)x / 8] != K_FLOOR && !furniture(v, (int)x / 8, (int)z / 8);
    }
  return n;
}

// no floor in a prop that leaves nothing in its tiles but its mesh, where nobody stands on that: 2f's front wall
// and flower beds, its party stood out there before the house (45 is all such props, its steps walked on); 12-23, round 23
static bool no_floor(const DioramaScene *v, float x, float z) {
  for (int k = 0; k < v->props; k++) {
    const DioramaProp *pd = &diorama_props[v->prop[k].id];
    if (pd->pave == 3 && !pd->tops && !v->sky_rows && x >= v->prop[k].x && x < v->prop[k].x + v->prop[k].w && z >= v->prop[k].z && z < v->prop[k].z + v->prop[k].h &&
        prop_owns(pd, ((int)x - v->prop[k].x) / 8, ((int)z - v->prop[k].z) / 8)) return true;
  }
  return !v->bare;
}

// how bad a place is in a room (place_cost): what a battler would stand in, and what stands before it
static float room_cost(const DioramaScene *v, float cx, float cz, float best) {
  float cost = between_cost(v, cx, cz, best);
  int TWm = v->w / 8;
  for (int i = 0; i < BATTLE_SLOTS && cost < best; i++) {
    float x = cx + slot_x(i), z = cz + slot_z(i), c = 0, seat = seat_at(v, x, z - 1);
    for (int a = -8; a <= 8; a += 8) {
      if (i < 3 && !a && seat > 10) c += seat;   // (up on 48's dais their heads left the picture)
      int h = ground_at(v, x + a, z - 1), k = h == DIORAMA_VOID ? K_VOID : kind[((int)z - 1) / 8 * TWm + (int)(x + a) / 8];
      if (h != DIORAMA_VOID && (v->moat || v->sea ? h < -2 : outside(v, x + a, z - 1))) c += a ? 5 : 30;
      else if (h == DIORAMA_VOID ? !no_floor(v, x + a, z - 1) : k == K_FLOOR || h <= seat + 1) c += k == K_WATER ? 3 : k == K_FLOOR && tile_mat((int)(x + a) / 8, ((int)z - 1) / 8) == DIORAMA_TM_NONE ? 0 : 2;
      else c += a ? 5 : 30;
      if (k == K_WATER || k == K_BANK || (h < -1 && h != DIORAMA_VOID && !(v->moat || v->sea) && k != K_FLOOR)) c += a ? 1 : 6;
    }
    int px = (int)x, pz = (int)z - 1;
    if (px >= 0 && pz >= 0 && px < v->w && pz < v->h && v->props && prop_top[pz * v->w + px] > 1) c += 10;   // (06's slime on a stool)
    if (fabsf(dais_rise(x - 6, z - 1) - dais_rise(x + 6, z - 1)) > 2) c += 24;   // (on the sloping side of a dais, 2e)
    else if (fabsf(dais_rise(x, z - 7) - dais_rise(x, z + 5)) > 2) c += 14;   // (or on its stairs, lost in their stripes: 28)
    float w = slot_weight(i);
    if (cost + c * w >= best) return best;   // (the lines of sight cost the time)
    Sight q = sight_of(cx, cz, x, seat, z);
    // (all of it on one floor, 12's library or the room under it, nobody on the stairs)
    if (v->upper && (diorama_floor_at(v, x, z - 1) != diorama_floor_at(v, cx, cz) || (v->upper_stair[(int)x / 8] && z > v->upper_a && z < v->upper_b))) c += 200;
    if (walls_hide(v, &q, z, false, 0)) c += walls_hide(v, &q, z, false, 8) ? 40 : 8;
    for (int k = 0; k < v->cards; k++) if (card_hides(v, k, &q)) { c += 10; break; }
    for (int k = 0; k < v->props; k++)
      if (!diorama_props[v->prop[k].id].wall && prop_hides(v, k, &q)) { c += !big_prop(v, k) ? 12 : slot_x(i) ? 60 : 200; break; }
    cost += c * w;
  }
  return cost;
}

// whether the place chosen in a room has a battler in a wall or behind one
static bool room_tight(const DioramaScene *v) {
  for (int i = 0; i < BATTLE_SLOTS; i++) {
    if (slot_weight(i) < 1) continue;
    float x = battle.cx + slot_x(i), z = battle.cz + slot_z(i), seat = seat_at(v, x, z - 1);
    int h = ground_at(v, x, z - 1);
    Sight q = sight_of(battle.cx, battle.cz, x, seat, z);
    if (h == DIORAMA_VOID ? no_floor(v, x, z - 1) : outside(v, x, z - 1) || h > seat + 1 || walls_hide(v, &q, z, false, 8)) return true;
  }
  return false;
}

// a battler of an island in the sky (02, 04) with its feet over the air, or on the leaves hanging at its rim
static float off_island(const DioramaScene *v, float x, float z) {
  int h = ground_at(v, x, z - 1);
  return h < -8 ? 40 : kind[((int)z - 1) / 8 * (v->w / 8) + (int)x / 8] == K_LEAVES ? 12 : 0;
}

// how bad a place (cx, cz) is: battlers hidden by something big, ground that isn't floor
static float place_cost(const DioramaScene *v, float cx, float cz, float best) {
  if (battle.whole) return room_cost(v, cx, cz, best);
  float cost = between_cost(v, cx, cz, best);
  int TWm = v->w / 8;
  for (int i = 0; i < BATTLE_SLOTS && cost < best; i++) {
    float x = cx + slot_x(i), z = cz + slot_z(i);
    bool in = x >= 0 && x < v->w && z >= 1 && z <= v->h;
    int k = in ? kind[((int)z - 1) / 8 * TWm + (int)x / 8] : K_VOID;
    if (k != K_FLOOR && !seat_at(v, x, z)) cost += k == K_VOID || k == K_SKY || k == K_WATER ? 12 : 4;
    if (v->leaf_x >= 0) cost += off_island(v, x, z);
    if (big_hides(v, cx, cz, x, z)) cost += !slot_x(i) ? 200 : i < 3 ? 40 : 60;   // (one enemy stands in the middle; allies are mostly three)
  }
  return cost;
}

// 4e's pillar (12-22, round 20): levelled like open ground its ledges were cut to slabs, and on its top the
// battlers hung before the cave with the platform gone. The battle goes to the ledge with room for both
// lines (the pillar's top, 64 x 40: they stand closer there), at its own height (battle_y), and nothing is cut. cx, cz stay the picture's (its row is z - y)
enum { STEP_GAP = 16 };   // (the enemies on a narrow ledge of their own stand closer)
// a mountain with a narrow path (4a): the party on one stretch of it, the enemies on the next one up or the same
static float step_cost(const DioramaScene *v, float cx, float cz, float best, int *up) {
  float cost = 0;
  int y = diorama_lift_at(v, cx, cz + PARTY_Z - 1), e = ground_at(v, cx, cz + (float)y + LEDGE_ENEMY_Z - 1);
  if (e < y || e > y + 16) return 1e9f;
  *up = e - y;
  for (int i = 0; i < BATTLE_SLOTS * 3 && cost < best; i++) {
    bool foe = i / 3 < 3;
    float x = cx + (i / 3 % 3 - 1) * (foe ? STEP_GAP : LEDGE_GAP) + (i % 3 - 1) * 6, z = cz + (foe ? LEDGE_ENEMY_Z : PARTY_Z) + (float)y;
    int h = foe ? e : y;
    if (ground_at(v, x, z - 1) != h || ground_at(v, x, z - 5) != h) cost += i % 3 == 1 ? 30 : 5;
    else if (kind[((int)z - 1 - h) / 8 * (v->w / 8) + (int)x / 8] != K_FLOOR) cost += 4;   // (the rock beside the path)
  }
  return cost;
}

static float ledge_cost(const DioramaScene *v, float cx, float cz, float best) {
  float cost = 0;
  int y = (int)diorama_lift_at(v, cx, cz + PARTY_Z - 1);
  for (int i = 0; i < BATTLE_SLOTS * 3 && cost < best; i++) {
    float x = cx + slot_x(i / 3) + (i % 3 - 1) * 6, z = cz + slot_z(i / 3);
    if (battle.gap == PILLAR_GAP) y = (int)diorama_lift_at(v, cx + slot_x(i / 3), z - 1);   // (each on a pillar of its own height)
    z += (float)y;
    float w = i / 3 < 3 ? slot_weight(i / 3) : 1;
    if (ground_at(v, x, z - 1) != y || ground_at(v, x, z - 7) != y) cost += w * (i % 3 == 1 ? 30 : 5);
    else if (kind[((int)z - 1 - y) / 8 * (v->w / 8) + (int)x / 8] != K_FLOOR) cost += 4;   // (the rock beside the paving)
  }
  return cost;
}

static void clear_furniture(DioramaScene *v);
static void place_in_corridor(DioramaScene *v, float x0, float z0);

// 4c's pillars have room for one battler and its enemy each (spread over them it didn't read as a fight) (12-23, round 23): for the battle they are one ledge,
// as high as the middle one and in its ice, and the lines stand on it as anywhere
static void one_ledge(DioramaScene *v) {
  int W = v->w, y = (int)diorama_lift_at(v, battle.cx, battle.cz), sx = -1, sz = -1, best = 1 << 30;
  int back = battle_form[1].enemy_z, x0 = ((int)battle.cx - 56) & ~7, x1 = x0 + 112, z0 = ((int)battle.cz + y + back - 14) & ~7, z1 = ((int)battle.cz + y + PARTY_Z + 12) & ~7;
  for (int z = 0; z + 16 <= v->h; z += 8)
    for (int x = 0; x + 16 <= W; x += 8) {
      int far = abs(x + 8 - (int)battle.cx) + abs(z + 8 - (int)battle.cz - y);
      if (far >= best || z - y < 0 || z - y + 16 > v->h) continue;
      bool top = true;
      for (int i = 0; i < 256 && top; i++) {
        uint32_t c = v->rgba[(z - y + i / 16) * W + x + i % 16];
        top = v->height[(z + i / 16) * W + x + i % 16] == y;
        far += (c & 255) + (c >> 8 & 255) < 100 ? 8 : 0;   // (not the cracks at its rim)
      }
      if (top && far < best) best = far, sx = x, sz = z;
    }
  v->battle_y = (float)y;
  if (sx < 0) return;
  take_form(1);
  // (as wide as the outer pillars)
#define PILLAR(x) (abs(v->height[((int)battle.cz + y) * W + (x)] - y) <= 16)
  while (x0 >= 8 && PILLAR(x0 - 1)) x0 -= 8;
  while (x1 + 8 <= W && PILLAR(x1)) x1 += 8;
#undef PILLAR
  enum { ROCK = 48 };
  static uint32_t ice[256], rock[ROCK * 16];
  static uint8_t shown[DIORAMA_MAX_W * DIORAMA_MAX_H];
  for (int i = 0; i < 256; i++) ice[i] = v->rgba[(sz - y + i / 16) * W + sx + i % 16];
  int foot = sz;
  while (foot < v->h && v->height[foot * W + sx + 8] == y) foot++;
  for (int i = 0; i < ROCK * 16; i++) rock[i] = foot - y + i / 16 < v->h ? v->rgba[(foot - y + i / 16) * W + sx + i % 16] : ice[i % 256];
  // (never under level 0, where the battlers' feet are in the dark)
  if (y < 0) z0 -= y, z1 -= y, y = 0;
  v->battle_y = (float)y;
  for (int z = z0 < 0 ? 0 : z0; z < z1 && z < v->h; z++)
    for (int x = x0 < 0 ? 0 : x0; x < x1 && x < W; x++) {
      v->height[z * W + x] = (int16_t)y, v->step[z * W + x] = 0;
      if (z - y >= 0 && z - y < v->h) v->rgba[(z - y) * W + x] = ice[(z & 15) * 16 + (x & 15)];
    }
  // (its front: the middle pillar's, but for what is the top of something further down)
  memset(shown, 0, sizeof shown);
  for (int i = 0; i < W * v->h; i++) {
    int row = v->height[i] == DIORAMA_VOID ? -1 : i / W - v->height[i];
    if (row >= 0 && row < v->h) shown[row * W + i % W] = 1;
  }
  for (int k = 0; k < ROCK && z1 - y + k < v->h; k++)
    for (int x = x0 < 0 ? 0 : x0; x < x1 && x < W; x++)
      if (z1 - y + k >= 0 && !shown[(z1 - y + k) * W + x]) v->rgba[(z1 - y + k) * W + x] = rock[k * 16 + (x & 15)];
  v->heights_version++, v->colours_version++;
}

static void place_on_ledge(DioramaScene *v) {
  float x0 = battle.cx, z0 = battle.cz, best = 1e9f;
  // (4a's mountain: the enemies may stand a step up the path, close together)
  for (int z = -LEDGE_ENEMY_Z; z + PARTY_Z <= v->h && v->far_w; z++)
    for (int x = LEDGE_GAP; x + LEDGE_GAP <= v->w; x += 2) {
      int up = 0;
      float far = hypotf(x - x0, z - z0) * 0.1f, c = far >= best ? far : far + step_cost(v, (float)x, (float)z, best - far, &up);
      if (c < best) best = c, battle.cx = (float)x, battle.cz = (float)z, battle.up = up;
    }
  if (best < 1e9f) battle.gap = LEDGE_GAP, battle.enemy_gap = battle.up ? STEP_GAP : LEDGE_GAP, battle.enemy_z = LEDGE_ENEMY_Z;
  else {
    int form = 0;
    // (the last two forms: the pillar's top, and one on each of 4c's three pillars)
    for (int f = 0; f < LEDGE_FORMS; f++) {
      take_form(f);
      for (int z = -battle.enemy_z; z + PARTY_Z <= v->h; z += 2)
        for (int x = battle.enemy_gap; x + battle.enemy_gap <= v->w; x += 2) {
          float far = hypotf(x - x0, z - z0) * 0.1f + battle_form[f].cost, c = far >= best ? far : far + ledge_cost(v, (float)x, (float)z, best - far);
          if (c < best) best = c, battle.cx = (float)x, battle.cz = (float)z, form = f;
        }
      if (getenv("DWM_ARENA_TRACE")) fprintf(stderr, "arena: form %d best %.0f at %.0f,%.0f\n", form, best, battle.cx, battle.cz);
    }
    take_form(form);
  }
  if (battle.gap == PILLAR_GAP) one_ledge(v);
  else v->battle_y = (float)diorama_lift_at(v, battle.cx, battle.cz + PARTY_Z - 1);
  if (getenv("DWM_ARENA_TRACE")) fprintf(stderr, "arena %.0f,%.0f -> %.0f,%.0f, %.0f high, cost %.0f\n", x0, z0, battle.cx, battle.cz, v->battle_y, best);
}

// An arena (12-23, round 23: 5d's stage, 52's sand): the match is in the middle of it, wherever the player stood
// (52's third ally stood on the wall), and all round it stays as it is, the crowd with it. Where it is narrower than
// the lines they stand closer.
static void place_in_arena(DioramaScene *v) {
  int cx = v->w / 2, cz = v->h / 2, z0 = cz, z1 = cz, half = 0;
  while (cx + half < v->w && ground_at(v, (float)(cx + half), (float)cz) != DIORAMA_VOID && ground_at(v, (float)(cx - half - 1), (float)cz) != DIORAMA_VOID) half++;
#define WIDE(z) (ground_at(v, (float)(cx + half - 1), (float)(z)) != DIORAMA_VOID && ground_at(v, (float)(cx - half), (float)(z)) != DIORAMA_VOID)
  while (WIDE(z0 - 1)) z0--;
  while (WIDE(z1)) z1++;
#undef WIDE
  battle.whole = battle.arena = true, battle.narrow = half < PARTY_GAP + 9;
  // (on the stage as far forward as it goes: the enemies' heads on its floor, not among the crowd)
  battle.cx = (float)cx, battle.cz = battle.narrow ? (z0 + z1 - PARTY_Z - ARENA_ENEMY_Z) * 0.5f : z1 - PARTY_Z - 5.0f;
  battle.enemy_z = ARENA_ENEMY_Z;
  if (battle.narrow) battle.gap = battle.enemy_gap = LEDGE_GAP;
  if (getenv("DWM_ARENA_TRACE")) fprintf(stderr, "arena: the middle, %.0f,%.0f, rows %d to %d, %d to each side\n", battle.cx, battle.cz, z0, z1, half);
}

// Rooms with a place of their own (12-23, round 23). 2e: three abreast, the party's right one stood on the stub of the
// front wall. 0a, a corridor with room for nobody: its back wall goes `up` rows further back while the battle lasts,
// with the walls at its sides and its own floor (levelled it was a bare slab over the dark).
static const struct { uint8_t map, foes, form; int16_t cx, cz; uint8_t x0, x1, wall, floor, up; } battle_room[] = {
    {0x2e, 2, 3, 41, 84, 0, 0, 0, 0, 0},
    {0x12, 1, 0, 96, 120, 0, 0, 0, 0, 0}, {0x1b, 1, 1, 72, 94, 0, 0, 0, 0, 0},   // (the middle of the floor: a new rail and throne pushed them aside)
    {0x0a, 1, 0, 168, 90, 12, 30, 6, 12, 6},   // (columns 12-29; the wall's picture from row 6, the floor's two rows 12 and 13)
};

static bool place_in_own_room(DioramaScene *v) {
  for (size_t k = 0; k < sizeof battle_room / sizeof battle_room[0]; k++) {
    if (map_floor || battle_room[k].map != map_id || !v->room || (battle.foes && battle.foes < battle_room[k].foes)) continue;
    int up = battle_room[k].up * 8, z0 = battle_room[k].wall * 8, zf = battle_room[k].floor * 8, W = v->w;
    if (battle_room[k].x1 * 8 > W || zf + 16 > v->h || z0 < up) continue;
    take_form(battle_room[k].form);
    battle.cx = battle_room[k].cx, battle.cz = battle_room[k].cz, battle.whole = true;
    for (int z = z0 - up; z < zf + 16 && up; z++) {
      int from = z + up < zf + 16 ? z + up : zf + ((z - zf) & 15);
      for (int x = battle_room[k].x0 * 8; x < battle_room[k].x1 * 8; x++) {
        int to = z * W + x, i = from * W + x;
        v->height[to] = v->height[i], v->rgba[to] = v->rgba[i], v->foliage_rgba[to] = v->foliage_rgba[i], v->step[to] = v->step[i], v->lift[to] = v->lift[i], v->dusk[to] = v->dusk[i];
      }
    }
    if (up) v->heights_version++, v->colours_version++, v->foliage_version++;
    if (getenv("DWM_ARENA_TRACE")) fprintf(stderr, "arena %.0f,%.0f form %d: the room's own\n", battle.cx, battle.cz, battle_room[k].form);
    return true;
  }
  return false;
}

static void place_battle(DioramaScene *v) {
  if (place_in_own_room(v)) return;
  bool any = battle.whole = v->room || v->moat || v->sea;
  // (out of doors it stays where it started if all of it is on open ground: 12-23, round 23)
  if (!any && place_cost(v, battle.cx, battle.cz, 1e9f) <= 0) return;
  float x0 = battle.cx, z0 = battle.cz, best = 1e9f;
  int form = 0;
  for (int f = 0; f < BATTLE_FORMS; f++) {
    take_form(f);
    // (from the middle outwards: the near ones end the far ones early)
    for (int ring = 0; ring <= 16; ring++)
      for (int iz = -ring; iz <= ring; iz++)
        for (int ix = -ring; ix <= ring; ix += iz == -ring || iz == ring || !ring ? 1 : 2 * ring) {
          int dx = ix * 8, dz = iz * 4;
          float x = x0 + dx, z = z0 + dz, far = sqrtf((float)(dx * dx + dz * dz)) * 0.4f + battle_form[f].cost;
          if (abs(dx) > 96 || x < battle.enemy_gap + 12 || x > v->w - battle.enemy_gap - 12 || z < 14 - battle.enemy_z || z > v->h - PARTY_Z - 4 || far >= best) continue;
          float c = far + place_cost(v, x, z, best - far);
          if (c < best - 0.01f) best = c, battle.cx = x, battle.cz = z, form = f;
        }
  }
  take_form(form);
  if (best >= 1e9f) take_form(0);
  // (hedges and banks whichever way it goes, 60: where it started, levelled)
  if (!any && v->leaf_x < 0 && best > 50 && best < 200) {
    float x = battle.cx, z = battle.cz;
    take_form(0), battle.cx = x0, battle.cz = z0;
    if (place_cost(v, x0, z0, 1e9f) >= 200) take_form(form), battle.cx = x, battle.cz = z;   // (something big in the way there)
  }
  // (nor on both sides of a wall: 57's maze, 41's cells. Costs up to 8 a line are what all of them have)
  bool tight = (v->room || v->sea) && (room_tight(v) || walls_between_at(v, battle.cx, battle.cz) > 2);
  if (getenv("DWM_ARENA_TRACE")) fprintf(stderr, "arena %.0f,%.0f -> %.0f,%.0f form %d cost %.0f%s\n", x0, z0, battle.cx, battle.cz, form, best, tight ? " tight" : "");
  // (nor in a hedge's front: 60's terraces and 42's maze are opened up)
  if (v->room && climb_tileset() && best > 60) tight = true;
  // (no room for it anywhere: levelled, 37's narrow stair)
  if (tight) battle.whole = false;
  if (tight && v->room && !v->upper) place_in_corridor(v, x0, z0);
  if (v->room) clear_furniture(v);
}

// whether the floor tile at (x, z) is part of the thing standing above it: a picture the map has four times at most
static bool rare_tile(const DioramaScene *v, int x, int z) {
  int W = v->w, n = 0;
  if (kind[z / 8 * (W / 8) + x / 8] != K_FLOOR || tile_mat(x / 8, z / 8) != DIORAMA_TM_NONE) return false;
  for (int b = 0; b < v->h; b += 8)
    for (int a = 0; a < W; a += 8) {
      bool same = true;
      for (int i = 0; i < 64 && same; i++) same = !((v->rgba[(b + i / 8) * W + a + i % 8] ^ v->rgba[(z + i / 8) * W + x + i % 8]) & 0xffffffu);
      n += same;
    }
  return n <= 4;
}

// the 16 x 16 block at (bx, bz), level, in the pixels of the nearest block of open floor (the floor beside it)
static void pave_block(DioramaScene *v, int bx, int bz) {
  int W = v->w, TWm = W / 8, best = 1 << 30, sx = -1, sz = -1;
  for (int z = 0; z + 16 <= v->h; z += 16)
    for (int x = 0; x + 16 <= W; x += 16) {
      int far = (x - bx) * (x - bx) + (z - bz) * (z - bz) * 2;
      if (far >= best || (x == bx && z == bz)) continue;
      bool open = true;
      for (int q = 0; q < 4 && open; q++) {
        int tx = x / 8 + q % 2, ty = z / 8 + q / 2;
        open = kind[ty * TWm + tx] == K_FLOOR && tile_mat(tx, ty) == DIORAMA_TM_NONE && v->rgba[z * W + x] >> 24 == DIORAMA_MAT_PLAIN && !rare_tile(v, tx * 8, ty * 8);   // (not 4f's steps)
      }
      if (open) best = far, sx = x, sz = z;
    }
  for (int y = 0; y < 16; y++)
    for (int x = 0; x < 16; x++) {
      int i = (bz + y) * W + bx + x;
      v->height[i] = 0;
      if (v->moat) v->step[i] = 0;
      if (sx >= 0) v->rgba[i] = v->rgba[(sz + y) * W + sx + x];
    }
  // (the moat whose picture lies under the block shows its own again, as in clear_arena)
  for (int z = bz - v->moat; z < bz + 16 - v->moat && v->moat; z++)
    for (int x = bx; x < bx + 16; x++)
      if (z >= 0 && v->height[z * W + x] == -v->moat) v->step[z * W + x] = 7;
  v->heights_version++, v->colours_version++;
}

// the same for one tile at the foot of a thing left out
static void pave_tile(DioramaScene *v, int tx, int ty) {
  int W = v->w, TWm = W / 8, best = 1 << 30, sx = -1, sy = -1;
  for (int y = ty & 1; y < v->h / 8; y += 2)
    for (int x = tx & 1; x < TWm; x += 2) {
      int far = (x - tx) * (x - tx) + (y - ty) * (y - ty) * 2;
      if (far >= best || (x == tx && y == ty) || tile_mat(x, y) != DIORAMA_TM_NONE || kind[y * TWm + x] != K_FLOOR) continue;
      uint32_t m = v->rgba[(y * 8 + 4) * W + x * 8 + 4] >> 24;
      if ((m == DIORAMA_MAT_PLAIN || m == v->rgba[(ty * 8 + 4) * W + tx * 8 + 4] >> 24) && !rare_tile(v, x * 8, y * 8)) best = far, sx = x, sy = y;
    }
  for (int i = 0; i < 64 && sx >= 0; i++) v->rgba[(ty * 8 + i / 8) * W + tx * 8 + i % 8] = v->rgba[(sy * 8 + i / 8) * W + sx * 8 + i % 8];
  v->colours_version++;
}

// all of the small thing tile (tx, ty) is part of (04's rug went half); one bigger than 16 tiles is ground
static void pave_thing(DioramaScene *v, int tx, int ty) {
  int n = 1, at[17][2] = {{tx, ty}};
  for (int i = 0; i < n; i++)
    for (int d = 0; d < 4; d++) {
      int x = at[i][0] + (d == 0) - (d == 1), y = at[i][1] + (d == 2) - (d == 3);
      bool in = x >= 0 && y >= 0 && x < v->w / 8 && y < v->h / 8;
      for (int k = 0; k < n && in; k++) in = at[k][0] != x || at[k][1] != y;
      if (!in || !rare_tile(v, x * 8, y * 8)) continue;
      if (n == 16) return;
      at[n][0] = x, at[n][1] = y, n++;
    }
  for (int i = 0; i < n; i++) pave_tile(v, at[i][0], at[i][1]);
}

// tile (tx, ty) of a thing that goes (its tiles: at) in the floor most of its edge stands on (0c's table left a
// patch of boards in the carpet), of the same place in the floor's 16 x 16 pattern where there is one
// (fresh: another thing than the call before; its edge is read once). Returns how high that floor is (3e's dais)
static int pave_like_edge(DioramaScene *v, const int16_t (*at)[2], int n, bool fresh, int tx, int ty) {
  int W = v->w, TWm = W / 8, best = 0, sx = -1, sy = -1;
  static int16_t e[256][4];
  static int m;
  if (fresh) m = 0;
  // (where the floor round it is labelled itself, 3e's dais, that)
  for (int own = 0; own < 2 && fresh && !m; own++)
    for (int i = 0; i < n; i++)
      for (int d = 0; d < 4 && m < 256; d++) {
        int x = at[i][0] + (d == 0) - (d == 1), y = at[i][1] + (d == 2) - (d == 3);
        if (x < 0 || y < 0 || x >= TWm || y >= v->h / 8 || furniture(v, x, y) || kind[y * TWm + x] != K_FLOOR || tile_mat(x, y) != (own ? DIORAMA_TM_FLAT : DIORAMA_TM_NONE) || rare_tile(v, x * 8, y * 8)) continue;
        e[m][0] = (int16_t)x, e[m][1] = (int16_t)y, e[m][3] = d < 2, m++;
      }
  for (int i = 0; i < m && fresh; i++) {
    e[i][2] = 0;
    for (int k = 0; k < m; k++) {
      bool eq = true;
      for (int q = 0; q < 64 && eq; q++) eq = !((v->rgba[(e[i][1] * 8 + q / 8) * W + e[i][0] * 8 + q % 8] ^ v->rgba[(e[k][1] * 8 + q / 8) * W + e[k][0] * 8 + q % 8]) & 0xffffffu);
      e[i][2] += eq;
    }
  }
  for (int i = 0; i < m; i++) {
    int same = e[i][2] * 20 + e[i][3] * 10;   // (its sides before what is under it: 0c's rug has its border there)
    if (((e[i][0] ^ tx) | (e[i][1] ^ ty)) & 1) same = same * 9 / 10;
    if (same > best) best = same, sx = e[i][0], sy = e[i][1];
  }
  if (sx < 0) { pave_tile(v, tx, ty); return 0; }
  for (int i = 0; i < 64; i++) v->rgba[(ty * 8 + i / 8) * W + tx * 8 + i % 8] = v->rgba[(sy * 8 + i / 8) * W + sx * 8 + i % 8];
  v->colours_version++;
  return v->height[(sy * 8 + 4) * W + sx * 8 + 4];
}

// A table, a stool or a chest under a battler or between the lines goes until the field is put back (12-23,
// round 23: 06's slime stood on a stool, 0c's and 1f's fought across a table), one bigger than 48 tiles stays
static void clear_furniture(DioramaScene *v) {
  static uint8_t seen[DIORAMA_MAX_W * DIORAMA_MAX_H / 64];
  static int16_t at[DIORAMA_MAX_W * DIORAMA_MAX_H / 64][2];
  int TWm = v->w / 8, w = battle.gap + 9;
  if (getenv("DWM_ARENA_TRACE") && atoi(getenv("DWM_ARENA_TRACE")) > 1)   // tiles of the place: kind, material, height
    for (int ty = 0; ty < v->h / 8 && ty < 40; ty++, fputc('\n', stderr))
      for (int tx = 0; tx < TWm && tx < 48; tx++) fprintf(stderr, " %d.%x.%d", kind[ty * TWm + tx], tile_mat(tx, ty), v->height[(ty * 8 + 4) * v->w + tx * 8 + 4]);
  memset(seen, 0, sizeof seen);
  for (int ty = (int)(battle.cz + battle.enemy_z - 6) / 8; ty <= (int)(battle.cz + PARTY_Z + 2) / 8; ty++)
    for (int tx = (int)(battle.cx - w) / 8; tx <= (int)(battle.cx + w) / 8; tx++) {
      if (!furniture(v, tx, ty) || seen[ty * TWm + tx]) continue;
      int n = 1, x0 = tx, x1 = tx, y0 = ty, y1 = ty;
      at[0][0] = (int16_t)tx, at[0][1] = (int16_t)ty, seen[ty * TWm + tx] = 1;
      for (int i = 0; i < n; i++)
        for (int d = 0; d < 4; d++) {
          int x = at[i][0] + (d == 0) - (d == 1), y = at[i][1] + (d == 2) - (d == 3);
          if (!furniture(v, x, y) || seen[y * TWm + x]) continue;
          seen[y * TWm + x] = 1, at[n][0] = (int16_t)x, at[n][1] = (int16_t)y, n++;
          x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
        }
      if (getenv("DWM_ARENA_TRACE")) fprintf(stderr, "arena: furniture %d,%d-%d,%d n %d h %d mat %d\n", x0, y0, x1, y1, n, v->height[(ty * 8 + 4) * v->w + tx * 8 + 4], tile_mat(tx, ty));
      if (n > 48 || y1 * 8 + 8 <= battle.cz + battle.enemy_z - 2) continue;
      // (its top's outline may be drawn in the floor's tiles behind it, 40 and 1f)
      bool fresh = true;
      for (int i = 0; i < n; i++)
        for (int d = -1; d < 2; d += 2)
          if (at[i][1] + d >= 0 && at[i][1] + d < v->h / 8 && !furniture(v, at[i][0], at[i][1] + d) && rare_tile(v, at[i][0] * 8, (at[i][1] + d) * 8)) pave_like_edge(v, at, n, fresh, at[i][0], at[i][1] + d), fresh = false;
      for (int i = 0; i < n; i++) {
        int px = at[i][0] * 8, pz = at[i][1] * 8;
        int floor = pave_like_edge(v, at, n, fresh, at[i][0], at[i][1]);
        fresh = false;
        for (int k = 0; k < 64; k++) {
          int q = (pz + k / 8) * v->w + px + k % 8;
          v->height[q] = (int16_t)floor, v->step[q] = 0;
        }
      }
      v->heights_version++;
    }
  // a thing drawn on the floor between them, two to four tiles nothing else has (16's stool); a rug's corner is one
  memset(seen, 0, sizeof seen);
  for (int ty = (int)(battle.cz + battle.enemy_z) / 8; ty <= (int)(battle.cz + PARTY_Z + 2) / 8; ty++)
    for (int tx = (int)(battle.cx - w) / 8; tx <= (int)(battle.cx + w) / 8; tx++) {
      if (tx < 0 || ty < 0 || tx >= TWm || ty >= v->h / 8) continue;
      if (!battle.whole && tile_mat(tx, ty) == DIORAMA_TM_FLAT) { pave_tile(v, tx, ty); continue; }
      if (seen[ty * TWm + tx] || !rare_tile(v, tx * 8, ty * 8)) continue;
      int n = 1;
      at[0][0] = (int16_t)tx, at[0][1] = (int16_t)ty, seen[ty * TWm + tx] = 1;
      for (int i = 0; i < n; i++)
        for (int d = 0; d < 4; d++) {
          int x = at[i][0] + (d == 0) - (d == 1), y = at[i][1] + (d == 2) - (d == 3);
          if (x < 0 || y < 0 || x >= TWm || y >= v->h / 8 || seen[y * TWm + x] || !rare_tile(v, x * 8, y * 8)) continue;
          seen[y * TWm + x] = 1, at[n][0] = (int16_t)x, at[n][1] = (int16_t)y, n++;
        }
      if (getenv("DWM_ARENA_TRACE")) fprintf(stderr, "arena: drawn on the floor %d,%d n %d\n", tx, ty, n);
      for (int i = 0; i < n && n > 1 && n <= 4; i++) pave_like_edge(v, at, n, !i, at[i][0], at[i][1]);
    }
  // (nor a warp's swirl under the boxes of a party in an opened maze, 42)
  for (int ty = (int)(battle.cz + PARTY_Z + 2) / 8 + 1; ty <= (int)(battle.cz + PARTY_Z + 18) / 8 && !battle.whole; ty++)
    for (int tx = (int)(battle.cx - w) / 8; tx <= (int)(battle.cx + w) / 8; tx++)
      if (tx >= 0 && tx < TWm && ty >= 0 && ty < v->h / 8 && tile_mat(tx, ty) == DIORAMA_TM_FLAT) pave_tile(v, tx, ty);
}

// A corridor 16 wide (0a, 24) or a cell (41) has no room at all. There the enemies stand on its floor with its back
// wall behind them, and it opens up towards the camera: one floor from them to the party (clear_arena)
static void place_in_corridor(DioramaScene *v, float x0, float z0) {
  float best = 1e9f;
  int form = 0, TWm = v->w / 8;
  for (int f = 0; f < 3; f++) {
    take_form(f);
    for (int z = 16 - battle.enemy_z; z + PARTY_Z + 8 <= v->h; z += 4)
      for (int x = battle.enemy_gap + 12; x + battle.enemy_gap + 12 <= v->w; x += 8) {
        float c = hypotf(x - x0, z - z0) * 0.3f + battle_form[f].cost * 0.5f;
        for (int i = 0; i < BATTLE_SLOTS; i++)
          for (int a = -8; a <= 8; a += 8) {
            float px = (float)(x + slot_x(i) + a), pz = (float)(z + slot_z(i) - 1);
            if (kind[(int)pz / 8 * TWm + (int)px / 8] != K_FLOOR) c += i >= 3 ? 1.5f : slot_weight(i) * (a ? 5 : 20);
          }
        // (the wall that has to go, and one behind the enemies)
        for (int tz = (z + battle.enemy_z) / 8; tz < (z + PARTY_Z) / 8 && c < best; tz++)
          for (int tx = (x - battle.enemy_gap - 8) / 8; tx <= (x + battle.enemy_gap + 8) / 8; tx++) c += v->height[(tz * 8 + 4) * v->w + tx * 8 + 4] > 7 ? 0.4f : 0;
        int hb = ground_at(v, (float)x, (float)(z + battle.enemy_z - 12));
        if (hb == DIORAMA_VOID || hb < 8) c += 6;
        if (c < best) best = c, form = f, battle.cx = (float)x, battle.cz = (float)z;
      }
  }
  take_form(form);
  if (getenv("DWM_ARENA_TRACE")) fprintf(stderr, "arena opened up: %.0f,%.0f form %d cost %.0f\n", battle.cx, battle.cz, form, best);
}

// under the feet of a battler in a room: a pool, or a wall's edge, becomes floor
static void pave_feet(DioramaScene *v, float x, float z) {
  float seat = seat_at(v, x, z - 1);
  for (int bx = (int)(x - 7) & ~15; bx <= x + 7; bx += 16) {
    int bz = (int)(z - 1) & ~15;
    if (bx < 0 || bz < 0 || bx + 16 > v->w || bz + 16 > v->h) continue;
    int mx = (int)fminf(fmaxf(x, (float)bx), bx + 15.0f), k = kind[(int)(z - 1) / 8 * (v->w / 8) + mx / 8], h = ground_at(v, (float)mx, z - 1);
    bool wet = k == K_WATER || k == K_BANK;
    if (!wet && fabsf(mx - x) > (v->moat ? 6 : 0)) continue;   // (a sleeve against a wall is drawn over it, the wall left whole)
    if (h == DIORAMA_VOID ? !v->bare : wet || h > seat + 1 || (v->moat && h < -2)) pave_block(v, bx, bz);
  }
  // (nor a pool right behind its feet, under its picture: 28's stood on the water; round 23)
  for (int bx = (int)(x - 7) & ~15; bx <= x + 7 && v->room; bx += 16) {
    int bz = (int)(z - 10) & ~15, mx = (int)fminf(fmaxf(x, (float)bx), bx + 15.0f);
    if (bx < 0 || bz < 0 || bx + 16 > v->w || bz + 16 > v->h) continue;
    int k = kind[(int)(z - 10) / 8 * (v->w / 8) + mx / 8];
    if (k == K_WATER || k == K_BANK) pave_block(v, bx, bz);
  }
}

// what hides the battler at (x, z) is left out, and whether something big still does
static bool clear_sight(DioramaScene *v, float x, float z) {
  static bool out[sizeof ((DioramaScene *)0)->card / sizeof ((DioramaScene *)0)->card[0]];
  int cards = v->cards, props = v->props;
  Sight q = sight_of(battle.cx, battle.cz, x, seat_at(v, x, z - 1), z);
  for (int k = 0; k < v->cards; k++) out[k] = card_hides(v, k, &q) || between(battle.cx, battle.cz, v->card[k].x0, v->card[k].x1, v->card[k].z) || underfoot(v->card[k].x0, v->card[k].x1, v->card[k].z, x, z);
  for (int k = 0; k < v->props;)
    if (!big_prop(v, k) && !diorama_props[v->prop[k].id].wall && (prop_hides(v, k, &q) || between(battle.cx, battle.cz, v->prop[k].x, v->prop[k].x + v->prop[k].w, v->prop[k].z + v->prop[k].h - 2) || ((diorama_props[v->prop[k].id].tops <= 1 || diorama_props[v->prop[k].id].tops > 63) && underfoot(v->prop[k].x, v->prop[k].x + v->prop[k].w, v->prop[k].z + v->prop[k].h, x, z)))) {   // (nobody fights on a bed)
      // (the ground where it stood: the floor beside it; 49's was a bare patch. Not where it lies there already, 2f's rug)
      for (int bz = v->prop[k].z & ~15; v->room && diorama_props[v->prop[k].id].pave != 4 && bz < v->prop[k].z + v->prop[k].h && bz + 16 <= v->h; bz += 16)
        for (int bx = v->prop[k].x & ~15; bx < v->prop[k].x + v->prop[k].w && bx + 16 <= v->w; bx += 16)
          if (bx >= 0 && bz >= 0) pave_block(v, bx, bz);
      v->prop[k] = v->prop[--v->props];
    }
    else {
      if (getenv("DWM_ARENA_TRACE")) fprintf(stderr, "arena: prop %d stays: %d,%d %dx%d, tops %d, big %d\n", v->prop[k].id, v->prop[k].x, v->prop[k].z, v->prop[k].w, v->prop[k].h, diorama_props[v->prop[k].id].tops, big_prop(v, k));
      k++;
    }
  // (a thing two columns wide goes whole)
  for (bool more = true; more;) {
    more = false;
    for (int a = 0; a < v->cards; a++)
      for (int b = 0; b < v->cards && !out[a]; b++)
        if (out[b] && v->card[a].z == v->card[b].z && (v->card[a].x0 == v->card[b].x1 || v->card[a].x1 == v->card[b].x0)) out[a] = more = true;
  }
  // (with what is drawn flat at its foot: 48's statue left its plinth on the floor)
  for (int k = 0; k < v->cards && v->room; k++)
    for (int tx = v->card[k].x0 / 8, ty = (v->card[k].z + 7) / 8; out[k] && ty < v->h / 8 && tx < (v->card[k].x1 + 7) / 8; tx++)
      if (rare_tile(v, tx * 8, ty * 8)) pave_tile(v, tx, ty);
  int kept = 0;
  for (int k = 0; k < v->cards; k++)
    if (!out[k]) v->card[kept++] = v->card[k];
  v->cards = kept;
  if (v->props != props) v->props_version++, prop_tops(v);
  if (getenv("DWM_ARENA_TRACE")) fprintf(stderr, "arena: %d of %d cards, %d of %d props left out at %.0f,%.0f\n", cards - kept, cards, props - v->props, props, x, z);
  if (getenv("DWM_ARENA_TRACE")) for (int k = 0; k < v->cards; k++) fprintf(stderr, "arena: card %d-%d at %d, %d high\n", v->card[k].x0, v->card[k].x1, v->card[k].z, v->card[k].h);
  if (battle.whole) pave_feet(v, x, z);
  // (nor a small thing drawn flat on open ground half under its feet, 04's hatch; a room's carpet stays, and 5d's pinwheels)
  for (int ty = (int)(z - 12) / 8; ty <= (int)(z + 12) / 8 && !v->room && !battle.arena; ty++)
    for (int tx = (int)(x - 15) / 8; tx <= (int)(x + 15) / 8; tx++)
      if (tx >= 0 && ty >= 0 && tx < v->w / 8 && ty < v->h / 8 && rare_tile(v, tx * 8, ty * 8)) pave_thing(v, tx, ty);
  return big_hides(v, battle.cx, battle.cz, x, z) || ((battle.whole || v->room) && (walls_hide(v, &q, z, true, 0) || walls_hide(v, &q, z, false, 0)));
}

// The windows (between the game's corner tiles $fa..$fd) and the sprites (effects, cursors) of the
// battle screen, flat over the 3D picture; the enemy picture is left out (the cards are the enemies).
static void build_battle_ui(DioramaScene *v, GB *gb, uint8_t lcdc, DioramaColour colour) {
  memset(v->ui_rgba, 0, sizeof v->ui_rgba);
  memset(v->fx_rgba, 0, sizeof v->fx_rgba);
  v->ui_any = v->fx_any = false;
  v->ui_rects = 0;
  const uint8_t *map = gb_vram_bank(gb, 0) + ((lcdc & 0x08) ? 0x1c00 : 0x1800);
  uint8_t scx = gb->mem[0xff43], scy = gb->mem[0xff42];
  static uint8_t cell[18][20];
  for (int y = 0; y < 18; y++)
    for (int x = 0; x < 20; x++) cell[y][x] = map[((scy / 8 + y) & 31) * 32 + ((scx / 8 + x) & 31)];
  for (int y = 0; y < 18; y++)
    for (int x = 0; x < 20; x++) {
      if (cell[y][x] != 0xfa) continue;
      int x2 = x + 1, y2 = y + 1;
      while (x2 < 20 && cell[y][x2] != 0xfb) x2++;
      while (y2 < 18 && cell[y2][x] != 0xfc) y2++;
      if (x2 >= 20 || y2 >= 18) continue;
      if (v->ui_rects < 8) v->ui_rect[v->ui_rects++] = (typeof(v->ui_rect[0])){(uint8_t)x, (uint8_t)y, (uint8_t)x2, (uint8_t)y2};
      for (int py = y * 8; py < y2 * 8 + 8; py++)
        for (int px = x * 8; px < x2 * 8 + 8; px++) v->ui_rgba[(py * 160 + px) * 4 + 3] = 1;
    }
  uint8_t wy = gb->mem[0xff4a], wx = gb->mem[0xff4b];
  if ((lcdc & 0x20) && wy < 144) {
    if (v->ui_rects < 8) v->ui_rect[v->ui_rects++] = (typeof(v->ui_rect[0])){(uint8_t)(wx >= 7 ? (wx - 7) / 8 : 0), (uint8_t)(wy / 8), 19, 17};
    for (int py = wy; py < 144; py++)
      for (int px = wx >= 7 ? wx - 7 : 0; px < 160; px++) v->ui_rgba[(py * 160 + px) * 4 + 3] = 1;
  }
  if (lcdc & 0x02) {
    int h = (lcdc & 0x04) ? 16 : 8;
    const uint8_t *oam = &gb->mem[0xfe00];
    for (int i = 0; i < 40; i++) {
      const uint8_t *e = &oam[i * 4];
      int sx = e[1] - 8, sy = e[0] - 16;
      if (e[0] == 0 || e[0] >= 160 || e[1] == 0 || e[1] >= 168) continue;
      uint8_t tile = h == 16 ? e[2] & 0xfe : e[2];
      const uint8_t *td = gb_vram_bank(gb, (e[3] >> 3) & 1) + tile * 16;
      for (int y = 0; y < h; y++) {
        int row = (e[3] & 0x40) ? h - 1 - y : y, py = sy + y;
        if (py < 0 || py >= 144) continue;
        for (int x = 0; x < 8; x++) {
          int px = sx + x, bit = (e[3] & 0x20) ? x : 7 - x;
          if (px < 0 || px >= 160) continue;
          if ((((td[row * 2 + 1] >> bit) & 1) << 1 | ((td[row * 2] >> bit) & 1)) != 0 && !v->ui_rgba[(py * 160 + px) * 4 + 3])
            v->fx_rgba[(py * 160 + px) * 4 + 3] = 1;
        }
      }
    }
  }
  for (int i = 0; i < 160 * 144; i++)
    if (v->ui_rgba[i * 4 + 3]) {
      colour(gb->frame[i], &v->ui_rgba[i * 4]);
      v->ui_rgba[i * 4 + 3] = 255;
      v->ui_any = true;
    }
  for (int i = 0; i < 160 * 144; i++)
    if (v->fx_rgba[i * 4 + 3]) {
      colour(gb->frame[i], &v->fx_rgba[i * 4]);
      v->fx_rgba[i * 4 + 3] = 255;
      v->fx_any = true;
    }
}

static bool row_opaque(const uint8_t *rgba, int y) {
  for (int x = 0; x < AVATAR_W; x++)
    if (rgba[(y * AVATAR_W + x) * 4 + 3]) return true;
  return false;
}

static float battler_x(int s, const int *order, int n) {
  int k = 0;
  for (int i = 0; i < n; i++)
    if (order[i] == s) k = i;
  return battle.cx + (k - (n - 1) * 0.5f) * (s < 4 ? battle.gap : battle.enemy_gap);
}

static bool build_battle(DioramaScene *v, GB *gb, uint8_t lcdc, DioramaColour colour) {
  // the game's own time: the battle's moves keep to its pace (and to fast-forward)
  float now = (float)(gb->frame_count / 59.7275);
  if (!battle.on) {
    struct timespec t0;
    trace_clock(&t0);
    // the battle starts: where the player stood, or a meadow
    battle.on = true;
    battle.start = now;
    battle.acting = -1;
    battle.last = now;
    for (int s = 0; s < 8; s++) battle.lunge[s] = 0, battle.lunge_to[s] = -1;
    bool field = described && cache.valid && v->w == cache.w && v->h == cache.h && rd(gb, W_CUR_MAP) == map_id &&
                 rd(gb, W_CUR_MAP_IS_FLOOR) == map_floor;
    battle.own_plane = !field;
    if (field) battle.cx = field_px, battle.cz = field_pz;
    else {
      meadow(v);
      if (v->flat) {
        // flat: its colours as they are, nothing over the sprites
        for (int i = 0; i < v->w * v->h; i++) v->rgba[i] |= 0xff000000u;
        memset(v->flat_flag, 0, (size_t)v->w * v->h);
      }
      battle.cx = 160, battle.cz = 150;
      v->focus_x = battle.cx, v->focus_z = battle.cz;
    }
    // (a gate floor's further from the map's sides: all its places look alike, and the black past the map
    // filled a corner of the picture; round 23)
    float side = field && !v->flat && v->w >= 320 && gate_form() == GATE_FACE ? 128 : 68;
    if (v->w >= 136) battle.cx = fminf(fmaxf(battle.cx, side), v->w - side);
    else battle.cx = v->w * 0.5f;
    if (v->h >= 84) battle.cz = fminf(fmaxf(battle.cz, 44), v->h - 40.0f);
    else battle.cz = v->h * 0.5f;
    field_copy.ok = false;
    // (HD Enhanced: the map stays a picture; its people aren't drawn in the battle)
    if (field && built_version == cache.version && !v->flat) keep_field(v);
    battle.whole = battle.arena = battle.narrow = false;
    v->battle_y = 0, battle.up = 0;
    battle.ledge = !v->flat && field && cliff_map(v);
    battle.tiles = false, battle.back = v->room ? 1 : 16;   // (a room keeps the wall behind the enemies, 58)
    battle.foes = rd(gb, W_ENEMY_COUNT) < 3 ? rd(gb, W_ENEMY_COUNT) + 1 : 0;
    take_form(0);
    if (battle.ledge) place_on_ledge(v), v->focus_x = battle.cx, v->focus_z = battle.cz;   // (another ledge than the player's: in the dark)
    else if (!v->flat && field && v->bare && v->props && v->prop[0].w > 128) place_in_arena(v);
    else if (!v->flat && field) place_battle(v);
    memset(battle.front, 0, sizeof battle.front);
    for (int s = 0; s < 8; s++) battle.front_x[s] = -1e9f;
    if (!v->flat && !battle.whole && !battle.ledge) clear_arena(v, battle.own_plane);
    if (getenv("DWM_ARENA_TRACE")) {
      struct timespec t1;
      trace_clock(&t1);
      fprintf(stderr, "arena: placed in %.1f ms\n", (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6);
    }
    // the ground comes back up out of the dark, the middle first (after the field crumbled)
    rise_from = crumble_from ? game_time(gb) : 0;
    crumble_from = 0;
    // the field comes back as it was after the battle: put back (above), or built again
    if (!field_copy.ok) {
      built_version = ~0u;
      coloured_key = 0;
    }
    for (int s = 0; s < 8; s++) {
      battle.species[s] = -1;
      battle.hit[s] = battle.heal[s] = battle.down[s] = -100;
    }
  }
  // the battlers, from the battle's tables
  int allies[4], enemies[4], na = 0, ne = 0;
  for (int s = 0; s < 8; s++) {
    int sp = rd(gb, (uint16_t)(W_BATTLER_SPECIES + s)), st = rd(gb, (uint16_t)(W_BATTLER_STATUS + s));
    int hp = rd16(gb, (uint16_t)(W_BATTLER_HP + s * 2));
    if (sp != battle.species[s]) {
      battle.species[s] = sp;
      battle.hp[s] = hp;
      battle.status[s] = st;
      battle.hit[s] = battle.heal[s] = -100;
      battle.down[s] = st == 1 ? now - 10 : -100;
    }
    if (hp < battle.hp[s] && v->flat) battle.hit[s] = now;
    if (hp > battle.hp[s] && st != 1 && v->flat) battle.heal[s] = now;
    if (st == 1 && battle.status[s] != 1) battle.down[s] = now;
    if (st != 1) battle.down[s] = -100;
    battle.hp[s] = hp, battle.status[s] = st;
    // empty, or not filled in yet (the tables start zeroed: in play with no HP)
    if (sp == 0xff || (st == 0 && hp == 0)) {
      battle.species[s] = sp == 0xff ? 0xff : -1;
      continue;
    }
    if (battle.frames_species[s] != sp + 1) {
      battle.frames_species[s] = sp + 1;
      battle.frames_ok[s] = avatar_rgba(gb->rom, gb->rom_size, (uint8_t)sp, battle.frames[s]) != 0;
    }
    if (s < 4) allies[na++] = s;
    else enemies[ne++] = s;
  }
  int acting = rd(gb, W_BATTLE_STATE) == BATTLE_STATE_ACTIONS ? rd(gb, W_BATTLE_ACTING) : -1;
  if (acting > 7) acting = -1;
  battle.acting = acting;
  int target = rd(gb, W_BATTLE_TARGET);
  // the one acting steps out at its target and stays there until its action is over (the hit
  // lands meanwhile), then steps back: a quarter of a second each way
  float dt = fminf(fmaxf(now - battle.last, 0), 0.25f);
  battle.last = now;
  for (int s = 0; s < 8; s++) {
    if (s == acting && target < 8) battle.lunge_to[s] = (target < 4) != (s < 4) ? target : -1;
    battle.lunge[s] = s == acting ? fminf(1, battle.lunge[s] + dt * 4) : fmaxf(0, battle.lunge[s] - dt * 4);
  }
  // each one's place clear, as they come in (the game fills in their number during its first frames)
  bool front = false;
  int enemy_z = battle.enemy_z;
  for (int s = 0; s < 8 && !battle.own_plane && !v->flat; s++) {
    if (battle.species[s] < 0 || battle.species[s] == 0xff) continue;
    float x = battler_x(s, s < 4 ? allies : enemies, s < 4 ? na : ne);
    if (battle.front_x[s] != x) battle.front_x[s] = x, battle.front[s] = !battle.ledge && clear_sight(v, x, battle.cz + (s < 4 ? PARTY_Z : enemy_z));
    front |= battle.front[s];
  }
  if (!battle.coffin_ok) battle.coffin_ok = coffin_rgba(gb->rom, gb->rom_size, battle.coffin) ? 1 : -1;
  // the cards
  v->sprites = 0;
  if (v->chests) v->chests = 0, v->chest_version++;   // (back with the field's figures)
  for (int s = 0; s < 3; s++) v->ally_on[s] = false;
  memset(v->card_sprite, -1, sizeof v->card_sprite);
  memset(v->atlas, 0, sizeof v->atlas);
  for (int s = 0; s < 8; s++) {
    if (battle.species[s] < 0 || battle.species[s] == 0xff || !battle.frames_ok[s] || battle.status[s] == 0xff) continue;
    bool ally = s < 4;
    float x = battler_x(s, ally ? allies : enemies, ally ? na : ne), z = battle.cz + v->battle_y + (ally ? PARTY_Z : enemy_z);
    float seat = battle.own_plane ? 0 : v->battle_y > 0 ? v->battle_y + (ally ? 0 : battle.up) : seat_at(v, x, z - 1);
    if (battle.ledge && battle.gap == PILLAR_GAP) seat = diorama_lift_at(v, x, z - v->battle_y - 1), z += seat - v->battle_y;   // (4c: each on its own pillar)
    if (s < 3) v->ally_on[s] = true, v->ally_x[s] = x, v->ally_z[s] = battle.ledge && battle.gap == PILLAR_GAP ? battle.cz + v->battle_y + PARTY_Z : z;   // (the boxes in one row)
    int f = (int)((now - battle.start) * 3.2f + s * 0.37f) & 1;
    float lift = f ? 1.0f : 0.0f, flash = 0, alpha = 1;
    // acting: a lunge at the target (the other side), or a hop (its own side: healing, a boost)
    battle_fx_home[s][0] = x, battle_fx_home[s][1] = z;
    const BattleFxPose *po = v->flat ? &(BattleFxPose){0} : &battle_fx_pose[s];   // (HD Enhanced has no effects of its own)
    if (po->on) {
      x += po->x, z += po->z, lift += po->lift;
      if (battle.up && po->dash) seat += (ally ? battle.up : -battle.up) * po->k;
    } else if (battle.lunge[s] > 0 && (v->flat || !battle_fx_strikes(rd(gb, 0xdb8a)))) {
      float k = battle.lunge[s];
      int target = battle.lunge_to[s];
      k = k * k * (3 - 2 * k);
      // (a caster only leans in: its spell goes the way)
      int skill = rd(gb, 0xdb8a);
      float step = !v->flat && battle_fx_has(skill) && (skill < 0x3a || skill >= 0x58) ? 0.10f : 0.42f;
      if (target >= 0 && battle.species[target] != 0xff) {
        float tx = battler_x(target, target < 4 ? allies : enemies, target < 4 ? na : ne);
        float tz = battle.cz + v->battle_y + (target < 4 ? PARTY_Z : enemy_z);
        x += (tx - x) * step * k;
        z += (tz - z) * step * k;
        if (battle.up && ally != (target < 4)) seat += (ally ? battle.up : -battle.up) * step * k;
      } else lift += 7 * k;
    }
    float th = now - battle.hit[s];
    if (th >= 0 && th < 0.6f && !po->hit) {
      x += sinf(th * 70) * 2.2f * (1 - th / 0.6f);
      flash = fmodf(th, 0.12f) < 0.06f ? 0.85f : 0;
    }
    float tg = now - battle.heal[s];
    if (tg >= 0 && tg < 0.8f) flash = fmaxf(flash, 0.45f * (1 - tg / 0.8f));
    if (po->on) flash = fmaxf(flash, po->flash);
    // one of the party that has fallen: the coffin it is in the walking party (battle_fx.c says when)
    bool grave = ally && !v->flat && battle.coffin_ok > 0, down = battle.status[s] == 1;
    BattleFxFallen gone = {0};
    if (grave) {
      gone = battle_fx_fallen(gb, s);
      down = gone.coffin;
      if (gone.coffin || gone.sh != 1) x = battle_fx_home[s][0] + gone.dx, z = battle_fx_home[s][1], lift = gone.lift, flash = gone.flash;
      else if (battle.status[s] == 1) lift = po->on ? po->lift : 0;
    } else if (down) {
      float td = now - battle.down[s];
      alpha = 1 - fminf(td / 0.8f, 1) * (ally ? 0.65f : 1);
      lift = 0;
    }
    int frame = (ally ? 4 : 0) + (battle.status[s] == 1 || down ? 0 : f);
    int cx = s * AVATAR_W;
    const uint8_t *src = (gone.coffin ? battle.coffin : battle.frames[s]) + (size_t)frame * AVATAR_W * AVATAR_H * 4;
    // the monster's feet on the ground: its picture has empty rows under it (and above it)
    int low = AVATAR_H - 1, high = 0;
    while (low > 0 && !row_opaque(src, low)) low--;
    while (high < low && !row_opaque(src, high)) high++;
    lift -= (float)(AVATAR_H - 1 - low) * (gone.coffin ? gone.sh * COFFIN_SCALE : gone.sh > 0 ? gone.sh : 1);
    if (s < 3) v->ally_top[s] = (float)(low - high + 1);
    for (int y = 0; y < AVATAR_H; y++) memcpy(&v->atlas[(CARD_ROW + y) * DIORAMA_ATLAS_W + cx], src + y * AVATAR_W * 4, AVATAR_W * 4);
    v->card_sprite[s] = (int8_t)v->sprites;
    DioramaSprite *o = &v->sprite[v->sprites++];
    o->rise = seat + (battle.own_plane ? 0 : diorama_floor_at(v, x, battle.cz));   // (on 08's throne; 12's library)
    float sw = po->on ? po->sw : 1, sh = po->on ? po->sh : 1;   // (squashed by a blow)
    if (grave && (gone.coffin || gone.sh != 1)) sw = gone.sw * (gone.coffin ? COFFIN_SCALE : 1), sh = gone.sh * (gone.coffin ? COFFIN_SCALE : 1);
    o->x = x - AVATAR_W * sw / 2.0f;
    o->z = z;
    o->lift = lift;
    o->w = AVATAR_W * sw, o->h = AVATAR_H * sh;
    o->u0 = cx / (float)DIORAMA_ATLAS_W, o->v0 = CARD_ROW / (float)DIORAMA_ATLAS_H;
    o->u1 = (cx + AVATAR_W) / (float)DIORAMA_ATLAS_W, o->v1 = (CARD_ROW + AVATAR_H) / (float)DIORAMA_ATLAS_H;
    o->flash = flash, o->alpha = alpha, o->depth_z = front ? 150.0f : 0, o->leaf_x = o->leaf_z = -1, o->leaf_h = o->leaf_row = 0, o->refl_dz = 0;
    o->flat = 0, o->behind = false;
  }
  build_battle_ui(v, gb, lcdc, colour);
  v->flat_battle = v->flat;
  v->flat_cam_x = battle.cx, v->flat_cam_z = battle.cz + (PARTY_Z + battle.enemy_z) / 2.0f;
  v->player_x = battle.cx, v->player_z = battle.cz;
  v->focus_x += (battle.cx - v->focus_x) * 0.12f;
  v->focus_z += (battle.cz - v->focus_z) * 0.12f;
  v->battle = fminf(1, v->battle + 0.025f);
  set_fade(v, gb);
  v->crumble = 0;
  if (rise_from) {
    float t = (float)(game_time(gb) - rise_from) / RISE_FRAMES;
    if (t >= 1) rise_from = 0;
    else {
      v->crumble = 1 - t;
      v->crumble_x = battle.cx, v->crumble_z = battle.cz + v->battle_y;
      // from the dark (the game flashes white as its battle starts: not here)
      v->fade = fminf(fminf(v->fade, 0), -0.9f * (1 - smoothstep01(t / 0.4f)));
    }
  }
  v->dark = false;
  return true;
}

// --- the frame --------------------------------------------------------------------------------------

// A transition (a map change, a warp, a battle starting, the screen off between): the last scene
// stays, with the game's fade, instead of the flat picture for a moment. transition: the field
// says so; otherwise only while the picture is dark or white anyway (a screen of another kind is
// coming), and not for long.
static int hold(DioramaScene *v, GB *gb, bool transition) {
  if (!have_scene || gb->frame_count - shown_frame > HOLD_FRAMES) return DIORAMA_NONE;
  bool lcd = (gb->mem[0xff40] & 0x80) != 0;
  float fade = v->fade;
  if (lcd) set_fade(v, gb);
  if (!transition && lcd && fabsf(v->fade) < 0.9f) {
    v->fade = fade;
    return DIORAMA_NONE;
  }
  if (!lcd) v->fade = fade;
  v->ui_any = false;
  v->ui_rects = 0;
  v->fx_any = false;
  if (crumble_from) {
    // a battle starting: the world crumbles away into the dark
    float t = (float)(game_time(gb) - crumble_from) / CRUMBLE_FRAMES;
    v->crumble = fminf(1, fmaxf(t, 0.001f));
    v->fade = -0.9f * smoothstep01((v->crumble - 0.65f) / 0.35f);
  }
  if (battle.on) {
    // the battle's ground rising, with the screen off while the game loads the battle's pictures:
    // it goes on (frozen, it was a pause in the middle of the battle starting)
    v->battle = fminf(1, v->battle + 0.025f);
    v->focus_x += (battle.cx - v->focus_x) * 0.12f;
    v->focus_z += (battle.cz - v->focus_z) * 0.12f;
    if (rise_from) {
      float t = (float)(game_time(gb) - rise_from) / RISE_FRAMES;
      if (t >= 1) rise_from = 0, v->crumble = 0;
      else {
        v->crumble = 1 - t;
        v->fade = fminf(0, -0.9f * (1 - smoothstep01(t / 0.4f)));
      }
    }
  }
  return DIORAMA_HELD;
}

// --- the field's figures, drawn again ----------------------------------------------------------------
// The game leaves out every sprite piece off its 160 x 128 screen. The whole map is in view here, so
// a figure at the screen's edge would be cut in half, and the followers would vanish for a while
// after a seamless scroll (they are still on the screen before). So on a plain field frame the
// game's own drawing runs again on the machine, which is then put back as it was: the player and
// the party (DrawFieldPlayerAndParty) with the scroll moved to centre on the player, then the map
// objects and the floor's treasures (bank $06 entry 1, DrawFloorTreasures) at the real scroll.
enum { W_SHADOW_OAM = 0xc000, H_NEXT_SPRITE_SLOT = 0xffcb, H_SPRITE_CLIP = 0xffd3, W_HIDE_SPRITES = 0xc8ec,
       W_SERVICE_TYPE = 0xc8ef, SERVICE_NO_SPRITES = 0x0f, W_SCRIPT_FLAGS = 0xd8d7, W_FADE_MODE = 0xc850,
       SCENE_MAP = 0x08, DRAW_PARTY = 0x565e, DRAW_TREASURES = 0x5f8b };

typedef struct {
  uint8_t party[160], rest[160];
  int party_n, rest_n, party_x, party_y;
  float party_fx[40], party_fy[40];         // each party piece's fraction of a pixel (fraction_of)
  int8_t party_member[40];                  // and which member it is (0 the player)
} Figures;

// The drawing runs on a machine beside the real one (gb_copy_lean: all of it but its pictures and its
// sound, which no game code reads), with gb_mem's 64 KB kept and put back. Until 12-24 the real machine
// was saved as a state and loaded back after each of the two passes: 900 KB copied a frame for it.
static GB *aside;
static uint8_t aside_mem[0x10000];

// the real machine again, as a state's load left it: its 64 KB, and the part no state holds, which
// the drawing's machine went on with
static void aside_back(GB *gb) {
  memcpy(gb_mem, aside_mem, sizeof gb_mem);
  memcpy((uint8_t *)gb + GB_STATE_BYTES, (const uint8_t *)aside + GB_STATE_BYTES, sizeof(GB) - GB_STATE_BYTES);
  gb->mem = gb_mem;
  gb->hung = false;
  gb->apu_lag = 0;
}

static int draw_pass(GB *gb, int scroll_x, int scroll_y, bool party, uint8_t *oam) {
  wr(gb, H_SCROLL_X, (uint8_t)scroll_x), wr(gb, H_SCROLL_X + 1, (uint8_t)(scroll_x >> 8));
  wr(gb, H_SCROLL_Y, (uint8_t)scroll_y), wr(gb, H_SCROLL_Y + 1, (uint8_t)(scroll_y >> 8));
  memset(&gb->mem[W_SHADOW_OAM], 0, 160);
  gb->mem[H_NEXT_SPRITE_SLOT] = 0;
  gb->mem[H_SPRITE_CLIP] = 0;                     // whole: the game's windows aren't where the display has them
  bool ok;
  bus_write(gb, 0x2000, 1);                       // bank $01 in, as the field frame has it
  if (party) ok = gb_call(gb, DRAW_PARTY, 400000);
  else {
    gb->h = 0x06, gb->l = 0x01;
    ok = gb_call(gb, 0x0010, 400000);
    bus_write(gb, 0x2000, 1);
    ok = ok && gb_call(gb, DRAW_TREASURES, 400000);
  }
  int n = gb->mem[H_NEXT_SPRITE_SLOT];
  if (!ok || n > 40) return -1;
  memcpy(oam, &gb->mem[W_SHADOW_OAM], 160);
  return n;
}

// The party between pixels. The game moves the player 0.75 pixels a frame (positions in 256ths:
// hPlayerXSub, hPlayerYSub) and draws it rounded down: one pixel, one, one, then none. A Game Boy
// pixel is about nine on the screen here, so drawn as the game draws it the party would judder. The
// player is drawn where it really is (its fraction is in memory). A follower stands where the
// player was some trail entries ago (wPlayerTrail, whole pixels), and an entry is only written on a
// frame the player's pixel changed, so it moves one, one, one, none as well: it is drawn at the
// average of its last four frames' places, which is that same walk at an even 0.75 a frame.
enum { W_TRAIL = 0xc973, W_TRAIL_INDEX = 0xca37, TRAIL_LEN = 49, W_PARTY_COUNT = 0xca8d,
       H_PLAYER_X_SUB = 0xff91, H_PLAYER_Y_SUB = 0xff94, FOLLOW_AVG = 4 };
static int follow_x[3][FOLLOW_AVG], follow_y[3][FOLLOW_AVG];
// Fast forward at x1.5 runs two game frames and one by turns: the player, each of the party and with them the camera
// are drawn where they were at the picture's own moment (DioramaScene.lag), by the way they went a frame since the picture before
static float picture_late;
typedef struct { float x, z, dx, dz; uint64_t frame; } Went;
static Went went[5];                  // the party, the player's camera
static void set_back(Went *w, uint64_t frame, float *x, float *z) {
  if (frame != w->frame) {
    float n = frame > w->frame && frame - w->frame <= 8 ? (float)(frame - w->frame) : 0;
    w->dx = n ? (*x - w->x) / n : 0, w->dz = n ? (*z - w->z) / n : 0;
    if (fabsf(w->dx) > 4 || fabsf(w->dz) > 4) w->dx = w->dz = 0;
    w->x = *x, w->z = *z, w->frame = frame;
  }
  *x -= w->dx * picture_late, *z -= w->dz * picture_late;
}
static uint64_t follow_frame;

// Which member of the party a field sprite piece is, from its tile (-1 none): DrawFieldPlayerAndParty
// draws follower k with tile base $10 + $10 k (its pictures are 16 tiles there), the player with
// its own (0); the people and treasures use tiles from $50. Where they stand can't tell: walking
// through each other, or bunched up at a wall, members overlap.
static int party_member_of(GB *gb, int tile) {
  int members = 1 + (rd(gb, W_PARTY_COUNT) > 3 ? 3 : rd(gb, W_PARTY_COUNT));
  if (tile >= 0x50) return -1;
  int k = tile < 0x20 ? 0 : (tile >> 4) - 1;
  return k < members ? k : -1;
}

// where the followers were these last frames, a call a game frame (the app's, also for the frames that get no picture)
void diorama_scene_frame(GB *gb) {
  uint64_t frame = gb->frame_count;
  bool next = frame == follow_frame + 1;
  if (frame == follow_frame || rd(gb, W_GAME_MODE) != 1) return;
  follow_frame = frame;
  int members = 1 + (rd(gb, W_PARTY_COUNT) > 3 ? 3 : rd(gb, W_PARTY_COUNT)), idx = rd(gb, W_TRAIL_INDEX) % TRAIL_LEN;
  for (int k = 1; k < members; k++) {
    uint16_t a = (uint16_t)(W_TRAIL + (idx - 16 * k + TRAIL_LEN * 2) % TRAIL_LEN * 4);
    int x = rd(gb, a) | (rd(gb, (uint16_t)(a + 2)) >> 4) << 8, y = rd(gb, (uint16_t)(a + 1)) | (rd(gb, (uint16_t)(a + 2)) & 15) << 8;
    int *hx = follow_x[k - 1], *hy = follow_y[k - 1];
    // a gap (a menu) or a jump (a warp): start again from here
    bool far = !next || abs(hx[0] - x) > 4 || abs(hy[0] - y) > 4;
    if (!far) memmove(hx + 1, hx, sizeof(int) * (FOLLOW_AVG - 1)), memmove(hy + 1, hy, sizeof(int) * (FOLLOW_AVG - 1));
    for (int j = 0; j < (far ? FOLLOW_AVG : 1); j++) hx[j] = x, hy[j] = y;
  }
}

// which member of the party (the player, then the followers) each piece of the party pass belongs
// to; and how far that member is drawn from its whole pixel
static void fraction_of(GB *gb, Figures *fig) {
  int members = 1 + (rd(gb, W_PARTY_COUNT) > 3 ? 3 : rd(gb, W_PARTY_COUNT));
  int mx[4], my[4];
  float mfx[4], mfy[4];
  mx[0] = rd16(gb, H_PLAYER_X), my[0] = rd16(gb, H_PLAYER_Y);
  mfx[0] = rd(gb, H_PLAYER_X_SUB) / 256.0f, mfy[0] = rd(gb, H_PLAYER_Y_SUB) / 256.0f;
  int idx = rd(gb, W_TRAIL_INDEX) % TRAIL_LEN;
  uint64_t frame = gb->frame_count;
  diorama_scene_frame(gb);
  for (int k = 1; k < members; k++) {
    int e = (idx - 16 * k + TRAIL_LEN * 2) % TRAIL_LEN;
    uint16_t a = (uint16_t)(W_TRAIL + e * 4);
    mx[k] = rd(gb, a) | (rd(gb, (uint16_t)(a + 2)) >> 4) << 8;
    my[k] = rd(gb, (uint16_t)(a + 1)) | (rd(gb, (uint16_t)(a + 2)) & 15) << 8;
    int *hx = follow_x[k - 1], *hy = follow_y[k - 1];
    int sx = 0, sy = 0;
    for (int j = 0; j < FOLLOW_AVG; j++) sx += hx[j], sy += hy[j];
    mfx[k] = (float)sx / FOLLOW_AVG - mx[k], mfy[k] = (float)sy / FOLLOW_AVG - my[k];
  }
  for (int k = 0; k < members; k++) {
    float x = (float)mx[k] + mfx[k], y = (float)my[k] + mfy[k];
    set_back(&went[k], frame, &x, &y);
    mfx[k] = x - (float)mx[k], mfy[k] = y - (float)my[k];
  }
  // (5 below its own place: where the feet of one standing still are drawn, build_sprites)
  for (int k = 0; k < 4; k++) member_x[k] = k < members ? (float)mx[k] + mfx[k] : -1000, member_z[k] = k < members ? (float)my[k] + mfy[k] + 5 : -1000;
  for (int i = 0; i < fig->party_n; i++) {
    int k = party_member_of(gb, fig->party[i * 4 + 2]);
    if (k < 0) k = 0;
    fig->party_member[i] = (int8_t)k;
    fig->party_fx[i] = mfx[k], fig->party_fy[i] = mfy[k];
  }
}

static bool draw_figures(GB *gb, int cam_x, int cam_y, Figures *fig) {
  if (!aside) {
    aside = calloc(1, sizeof *aside);
    if (!aside) return false;
  }
  gb_apu_sync(gb);                    // (what saving a state did to the real machine)
  gb_sync_stores(gb);
  memcpy(aside_mem, gb_mem, sizeof aside_mem);
  fig->party_x = rd16(gb, H_PLAYER_X) - SCREEN_W / 2;
  fig->party_y = rd16(gb, H_PLAYER_Y) - SCREEN_H / 2;
  gb_copy_lean(aside, gb);
  fig->party_n = draw_pass(aside, fig->party_x, fig->party_y, true, fig->party);
  aside_back(gb);
  if (fig->party_n < 0) return false;
  fraction_of(gb, fig);
  gb_copy_lean(aside, gb);
  fig->rest_n = draw_pass(aside, cam_x, cam_y, false, fig->rest);
  aside_back(gb);
  return fig->rest_n >= 0;
}

static int shown(GB *gb) {
  have_scene = true;
  shown_frame = gb->frame_count;
  return DIORAMA_BUILT;
}

// --- a hole's or a portal's screen effect ----------------------------------------------------------
// The game's WarpEffect (06:6b87, bit 5 of wFieldModeFlags): the sprites flicker out, then the picture
// is squashed towards its middle line (on floors) or waved sideways (elsewhere) by a scroll value
// per screen line (wScanlineScratchBuffer $c100, read by the LCD status interrupt every second line: wLCDStatMode 3 for
// the vertical scroll, 2 for the horizontal), then (the squash) blank columns close in from both
// sides (state 19, w_c908 columns from each), then it fades and the map changes. The same per-line
// offsets bend the 3D picture (diorama_gl.c), stretched to its width and height.
enum { W_LCD_STAT_MODE = 0xc892, W_EFFECT_STATE = 0xc905, W_EFFECT_COLUMN = 0xc908, W_LINE_SCROLL = 0xc100 };

static void warp_effect(DioramaScene *v, GB *gb, uint8_t flags, DioramaColour colour) {
  v->warp_lines = 0;
  v->warp_wipe = 0;
  if (!(flags & FLAG_WARP)) return;
  uint8_t mode = rd(gb, W_LCD_STAT_MODE), state = rd(gb, W_EFFECT_STATE);
  if (mode == 2 || mode == 3) {
    int base = mode == 3 ? rd(gb, H_SCROLL_Y) : rd(gb, H_SCROLL_X);
    for (int y = 0; y < 128; y++) {
      // the interrupt fires on lines 0, 2, 4... (vertical) or 1, 3, 5... (horizontal); line 0 of
      // the horizontal one keeps the normal scroll
      int line = mode == 3 ? y & ~1 : (y & 1 ? y : y - 1);
      int value = line < 0 ? base : rd(gb, (uint16_t)(W_LINE_SCROLL + line));
      v->warp_off[y] = (float)(int8_t)(uint8_t)(value - base);
    }
    v->warp_lines = mode == 3 ? 1 : 2;
  }
  if (state == 19) v->warp_wipe = rd(gb, W_EFFECT_COLUMN) / 20.0f;
  else if (state == 20 || state == 21) v->warp_wipe = 0.5f;
  // the blank colour: what the game's own picture shows where nothing of the map is (a line
  // squashed off it, a column wiped), else the background's first colour
  int blank_at = -1;
  if (v->warp_lines == 1)
    for (int y = 0; y < 128 && blank_at < 0; y++)
      if (y + v->warp_off[y] < 0 || y + v->warp_off[y] >= 128) blank_at = y * FB_W + FB_W / 2;
  if (blank_at < 0 && v->warp_wipe > 0) blank_at = 64 * FB_W;
  uint8_t c[3];
  colour(blank_at >= 0 ? gb->frame[blank_at] : (uint16_t)rd16(gb, W_BG_PALS), c);
  for (int i = 0; i < 3; i++) v->blank[i] = c[i] / 255.0f;
}

static int scene_build(DioramaScene *v, GB *gb, DioramaColour colour);
int diorama_scene_build(DioramaScene *v, GB *gb, DioramaColour colour) {
  picture_late = v->flat ? 0 : v->lag;
  int r = scene_build(v, gb, colour);
  // HD Enhanced, a frame after a battle with the picture all white or black (the battle handing
  // back to the field): the battle held, faded all the way, not the game's own picture for a frame
  if (r == DIORAMA_NONE && v->flat && v->flat_battle && (gb->mem[0xff40] & 0x80)) {
    uint16_t want[32];
    for (int i = 0; i < 32; i++) want[i] = (uint16_t)rd16(gb, (uint16_t)(W_BG_PALS + i * 2));
    float f = fade_amount(gb->bg_pal, want);
    if (fabsf(f) > 0.9f) {
      v->fade = f;
      v->ui_any = v->fx_any = false;
      return DIORAMA_HELD;
    }
  }
  return r;
}

// DWM_UI_CHECK: why the picture is the game's own (the line that said so)
static int none_at(GB *gb, int line) {
  static int on = -1, was;
  static uint64_t frame;
  if (on < 0) on = getenv("DWM_UI_CHECK") != NULL;
  if (on && (line != was || gb->frame_count > frame + 1))
    fprintf(stderr, "none frame %ld line %d map %02x floor %d flags %02x mode %02x\n", (long)gb->frame_count, line, rd(gb, W_CUR_MAP),
            rd(gb, W_CUR_MAP_IS_FLOOR), rd(gb, W_FIELD_FLAGS), rd(gb, W_GAME_MODE));
  was = line, frame = gb->frame_count;
  return DIORAMA_NONE;
}


static int scene_build(DioramaScene *v, GB *gb, DioramaColour colour) {
  uint8_t lcdc = gb->mem[0xff40], flags = rd(gb, W_FIELD_FLAGS), mode = rd(gb, W_GAME_MODE);
  // A battle hands back to the field a few frames before the field is drawn again (the LCD goes off
  // for that): until then VRAM holds the battle's tile pictures, and kinds read from them would
  // turn the water into walls. Hold the battle's picture until the LCD has gone off, or a second.
  // (12-23, round 23: verified C puts the field back within one frame, with no frame of the LCD off to
  // see: the picture faded to white and then came back as the battle for 40 frames. Settled too when the
  // fade has been all the way and is on its way back: what fades in is the field)
  static bool in_battle, settling;
  static float faded;
  static uint32_t battle_end;
  if (!(lcdc & 0x80)) {
    settling = false;
    return hold(v, gb, false);
  }
  if (v->flat && mode != FIELD_MODE && mode != BATTLE_MODE) return none_at(gb, __LINE__);   // HD Enhanced: menus as the game draws them
  if (mode == BATTLE_MODE) {
    in_battle = true;
    faded = fabsf(fade_now(gb));
    v->figures_field = false;
    v->warp_lines = 0, v->warp_wipe = 0;
    return build_battle(v, gb, lcdc, colour) ? shown(gb) : hold(v, gb, false);
  }
  battle.on = false;
  if (in_battle) in_battle = false, settling = true, battle_end = (uint32_t)gb->frame_count;
  // (HD Enhanced: the game's own picture, the battle fading out, until the field is drawn again: the
  // field's map was drawn under the battle's windows)
  if (settling && v->flat) {
    // HD Enhanced: the battle staged on until it has faded out all the way (white or black), its
    // windows fading with it, or the LCD went off (above)
    uint16_t want[32];
    for (int i = 0; i < 32; i++) want[i] = (uint16_t)rd16(gb, (uint16_t)(W_BG_PALS + i * 2));
    if (fabsf(fade_amount(gb->bg_pal, want)) > 0.97f || (uint32_t)gb->frame_count - battle_end >= BATTLE_SETTLE) settling = false;
    else if (v->flat_battle) {
      build_battle_ui(v, gb, lcdc, colour);
      set_fade(v, gb);
      return DIORAMA_HELD;
    }
  }
  if (settling && !v->flat) {
    float f = fabsf(fade_now(gb));
    if (faded > 0.9f && f < faded) settling = false;
    else faded = fmaxf(faded, f);
  }
  // (lost, and carried to another map: the LCD went off before the mode changed. Once the picture comes out of the
  // white that map is drawn; the arena stood there again for a second, the King's message already printing)
  if (settling && !v->flat && described && rd(gb, W_CUR_MAP) != map_id && mode == FIELD_MODE) {
    uint16_t want[32];
    for (int i = 0; i < 32; i++) want[i] = (uint16_t)rd16(gb, (uint16_t)(W_BG_PALS + i * 2));
    if (fabsf(fade_amount(gb->bg_pal, want)) < 0.9f) settling = false;
  }
  if (settling && (uint32_t)gb->frame_count - battle_end < BATTLE_SETTLE) return hold(v, gb, true);
  settling = false;
  if (mode != FIELD_MODE) return hold(v, gb, false);
  // a hole's or a portal's effect (FLAG_WARP) plays on the field itself, copied below; the map
  // change after it holds the picture as it ended (white)
  if (rd(gb, W_MAP_CHANGE) != 0 || (flags & FLAG_BATTLE)) {
    if ((flags & FLAG_BATTLE) && !crumble_from && have_scene && gb->frame_count - shown_frame < 4) {
      crumble_from = game_time(gb);
      v->crumble_x = v->player_x, v->crumble_z = v->player_z;
    }
    return hold(v, gb, true);
  }
  // the battle's request is cleared a little before the battle starts: still crumbling
  if (crumble_from && game_time(gb) - crumble_from < CRUMBLE_WAIT) return hold(v, gb, true);
  // the area map, naming: flat
  if (flags & ~(FLAG_MESSAGE | FLAG_MENU | FLAG_SCROLL | FLAG_SERVICE | FLAG_WARP)) return none_at(gb, __LINE__);
  crumble_from = rise_from = 0;
  v->crumble = 0;
  // the game's background map is bent and blanked by the effect: no tile tests on it meanwhile
  bool scrolling = (flags & (FLAG_SCROLL | FLAG_WARP)) != 0;
  warp_effect(v, gb, flags, colour);
  uint64_t key = map_key(gb);
  if (!cache.valid || cache.key != key) {
    if (!load_map(gb)) return none_at(gb, __LINE__);
    cache.valid = true;
    cache.key = key;
    if (v->flat) coloured_key = 0;      // another map's colours never stay under a menu (Continue on a save with the menu open)
  }
  under_window = NULL;
  // the screen the game holds is the truth: a door opened, a floor's exit placed (not while a menu
  // or a message is up: the game draws those into the same buffer)
  if (!scrolling && (!(flags & (FLAG_MENU | FLAG_MESSAGE)) || (!v->flat && flags == FLAG_MESSAGE && rd(gb, W_CUR_MAP) == 0x5e))) {
    int idx = rd(gb, W_SCREEN_INDEX);
    if (idx < 16 && idx % 4 < cache.sw && idx / 4 < cache.sh) {
      static Screen live;
      read_screen(gb, &live);
      Screen *c = &cache.s[idx];
      // (nor one a script has left open over a change of map, with no flag set for it: 5e's, as an egg is
      // handed over, was laid on the floor as part of the map; its corner tile is no map's. 12-23, round 23)
      bool window = !v->flat && rd(gb, W_SCRIPT_FLAGS) && c->ok && memchr(live.tile, 0xfa, sizeof live.tile) && !memchr(c->tile, 0xfa, sizeof c->tile);
      if (window) under_window = c;
      else if (!c->ok || memcmp(live.tile, c->tile, sizeof live.tile) || memcmp(live.attr, c->attr, sizeof live.attr) ||
          memcmp(live.pal, c->pal, sizeof live.pal)) {
        *c = live;
        cache.version++;
      }
    }
  }
  v->w = cache.w, v->h = cache.h;
  // back from a battle: the field as it was, unless the map changed meanwhile
  if (field_copy.ok && v->flat) field_copy.ok = false;
  if (field_copy.ok) {
    field_copy.ok = false;
    if (field_copy.cache_version == cache.version && built_version == cache.version && v->w * v->h > 0) restore_field(v);
    else built_version = ~0u, coloured_key = 0;
  }
  // a menu or a message loads its font over tile pictures the map uses: kinds read from them would
  // be wrong until the map changes (a resume with the menu open, or the story moving on in the middle
  // of a message: Pulio's first monster), so they are read from the tile pictures as
  // load_map had the game load them again, which have no font over them
  bool lettered = (flags & (FLAG_MENU | FLAG_MESSAGE | FLAG_SERVICE)) != 0;
  if (!v->flat && built_version != cache.version && lettered && !cache.vram_ok) return none_at(gb, __LINE__);
  if (!v->flat && built_version != cache.version) {
    if (lettered) tile_vram[0] = cache.vram[0], tile_vram[1] = cache.vram[1];
    build_heights(v, gb, lcdc);
    tile_vram[0] = tile_vram[1] = NULL;
    built_version = cache.version;
    coloured_key = 0;
  }
  // colours: again whenever a tile picture (an animation), a palette or the screen filter changed
  uint8_t probe[6];
  colour(0x7fff, probe);
  colour(0x1234, probe + 3);
  uint64_t ck = fnv(0xcbf29ce484222325ull, gb_vram_bank(gb, 0), 0x1800);
  ck = fnv(ck, gb_vram_bank(gb, 1), 0x1800);
  ck = fnv(ck, &cache.version, sizeof cache.version);
  ck = fnv(ck, probe, sizeof probe);
  ck = fnv(ck, &lcdc, 1);
  ck = fnv(ck, &v->flat, 1);
  // (a light's palettes; under a message too, from the tile pictures load_map left)
  bool light = !v->flat && light_on(gb);
  static bool was_light;
  bool relight = !v->flat && (light || was_light) && cache.vram_ok;
  if (light) ck = fnv(ck, gb->bg_pal, 64);
  // ...but not while a menu or a message is up: they load the font over tile pictures the map uses
  // (the floor would be lettered); the colours of the frame before stay
  bool over = build_ui(v, gb, lcdc, scrolling, colour);
  bool font_over = (over || (flags & (FLAG_MENU | FLAG_MESSAGE)) != 0) && coloured_key != 0;
  // started with a menu up (a resume), or built again under one: no colours to keep yet, and the font is over the
  // map's tiles: the colours from the tile pictures load_map's run of the game left (the flat
  // picture without them)
  bool font_up = over || (flags & (FLAG_MENU | FLAG_MESSAGE));
  if (!coloured_key && font_up && !cache.vram_ok) return none_at(gb, __LINE__);
  if (ck != coloured_key && (!font_over || relight)) {
    was_light = light;
    if (font_up) tile_vram[0] = cache.vram[0], tile_vram[1] = cache.vram[1];
    if (v->flat) build_flat_colours(v, gb, lcdc, colour);
    else build_colours(v, gb, lcdc, colour);
    tile_vram[0] = tile_vram[1] = NULL;
    coloured_key = ck;
  }
  static uint64_t crowd_key;
  if (font_over && !v->flat && (flags & FLAG_MESSAGE) && !(flags & FLAG_MENU) && crowd_key != ck) crowd_moves(v, gb, lcdc, colour), crowd_key = ck;
  // HD Enhanced: the colours the palette registers have now (a fade or a flash, a message up or not)
  if (v->flat && coloured_key && memcmp(flat_built_hw, gb->bg_pal, 64)) flat_recolour(v, gb, colour);
  // the camera the sprites were drawn with: the hardware's OAM is the frame before's (the game
  // copies it in at the start of a frame, then moves on), and so are SCX and SCY; the game's own
  // scroll is this frame's, 8 pixels on in a screen scroll (the figures would jump)
  int cam_x = rd16(gb, H_SCROLL_X), cam_y = rd16(gb, H_SCROLL_Y);
  static Figures fig;
  // (also with a message or a menu up: from the game's OAM the party's followers past the Game
  // Boy's screen, on the screen before a seamless scroll, would vanish while you talk, and whoever
  // stands where the game has its window would be cut off there: hSpriteClipMode)
  uint8_t plain = (uint8_t)(flags & ~(v->flat ? FLAG_MESSAGE | FLAG_MENU : FLAG_MESSAGE));
  // a service's windows (the farm, a shop): the same, and its pages that put the field's figures
  // away (a monster's INFO) keep the ones from before
  bool service = (flags & FLAG_SERVICE) && rd(gb, W_SERVICE_TYPE) != SERVICE_NO_SPRITES;
  bool away = service && (rd(gb, W_HIDE_SPRITES) || rd(gb, W_FADE_MODE));
  if (service) plain &= (uint8_t)~FLAG_SERVICE;
  // a script waits while its message or service is up: its people stand as the game draws them
  bool script = rd(gb, W_SCRIPT_FLAGS) && !(service || (flags & FLAG_MESSAGE));
  // a script that moves the player over a room's walls (each step of the player's by script: bit 4; and
  // from then on for as long as they are over them: the script ends as he lands)
  script_leap = v->room && !v->oblique && ((rd(gb, W_SCRIPT_FLAGS) & 0x10) || script_leap) && !(flags & FLAG_SCROLL) &&
                walls_at(v, rd16(gb, H_PLAYER_X), rd16(gb, H_PLAYER_Y));
  field_tiles_on = false;
  // The field menu: the game stops the field and takes the player and the party out of OAM (the
  // menu's portraits and icons go there, and over the party's tile pictures): the figures of the
  // last field frame stay where they were, as still as the game holds them, under the menu.
  if (((flags & FLAG_MENU) || away) && v->figures_field && v->figures_key == key) {
    // (kept)
  } else if (!plain && !script && !away && !rd(gb, W_FADE_MODE) && (rd(gb, W_CUR_MAP_IS_FLOOR) || rd(gb, W_CUR_MAP) != SCENE_MAP) &&
      draw_figures(gb, cam_x, cam_y, &fig)) {
    // a plain field frame: the figures as the game draws them this frame, the party in a view
    // round the player (none of it is cut off at the screen's edge)
    SpriteList lists[2] = {{fig.party, fig.party_n, fig.party_x, fig.party_y, false, fig.party_fx, fig.party_fy, fig.party_member},
                           {fig.rest, fig.rest_n, cam_x, cam_y, false, NULL, NULL, NULL}};
    if (v->flat) build_flat_sprites(v, gb, lcdc, lists, 2, colour);
    else build_sprites(v, gb, lcdc, lists, 2, colour);
    v->figures_field = !(flags & FLAG_MENU), v->figures_key = key;
    if (service) {      // the tiles they have, for the windows of the next frame (style_ui)
      field_tiles_on = true;
      memset(field_tile, 0, sizeof field_tile);
      for (int i = 0; i < fig.party_n; i++) field_tile[fig.party[i * 4 + 2] >> 3] |= (uint8_t)(1 << (fig.party[i * 4 + 2] & 7));
      for (int i = 0; i < fig.rest_n; i++) field_tile[fig.rest[i * 4 + 2] >> 3] |= (uint8_t)(1 << (fig.rest[i * 4 + 2] & 7));
    }
  } else {
    v->figures_field = false;
    // the camera the sprites were drawn with: the hardware's OAM is the frame before's (the game
    // copies it in at the start of a frame, then moves on), and so are SCX and SCY; the game's own
    // scroll is this frame's, 8 pixels on in a screen scroll (the figures would jump)
    cam_x -= (uint8_t)((cam_x & 255) - gb->mem[0xff43]);
    cam_y -= (uint8_t)((cam_y & 255) - gb->mem[0xff42]);
    // on the field (a screen scroll) the party's pieces are known by their tiles (fraction_of);
    // the people and treasures there are drawn with tiles from $50 on
    static int8_t member[40];
    // (in a script and with a message up too: the party standing on one spot, as after a warp, made one figure of
    // all their pieces, a monster over the player. Maps 08 and 45 have their people's pictures there; 12-23, round 23)
    uint8_t m = rd(gb, W_CUR_MAP);
    bool field = v->flat ? !(flags & ~FLAG_SCROLL) && !rd(gb, W_SCRIPT_FLAGS) : !(flags & ~(FLAG_SCROLL | FLAG_MESSAGE | FLAG_WARP)) && (rd(gb, W_CUR_MAP_IS_FLOOR) || (m != SCENE_MAP && m != 0x45));
    for (int i = 0; i < 40; i++) member[i] = field ? party_member_of(gb, gb->mem[0xfe00 + i * 4 + 2]) : -1;
    SpriteList list = {&gb->mem[0xfe00], 40, cam_x, cam_y, true, NULL, NULL, member};
    if (v->flat) build_flat_sprites(v, gb, lcdc, &list, 1, colour);
    else build_sprites(v, gb, lcdc, &list, 1, colour);
  }
  // the player and the camera, between pixels (see fraction_of): the camera follows a smooth path
  float px = rd16(gb, H_PLAYER_X) + rd(gb, H_PLAYER_X_SUB) / 256.0f, pz = rd16(gb, H_PLAYER_Y) + rd(gb, H_PLAYER_Y_SUB) / 256.0f + 4;
  if (!v->flat) set_back(&went[4], gb->frame_count, &px, &pz);
  if (v->mark_on) px = (float)v->mark_x + 8, pz = (float)v->mark_z + 8;     // flag mode: the lit block
  bool cut = fabsf(px - v->player_x) > 200 || fabsf(pz - v->player_z) > 200;
  float was_x = v->player_x, was_z = v->player_z;
  v->player_x = px, v->player_z = pz;
  v->flat_bg_master = (lcdc & 1) != 0;
  // While a script runs, the picture keeps to the screen the game shows: it stages its scenes for that one
  // screen (the opening's Milayou is carried off across the kitchen while Terry stands at its left wall:
  // she left past the picture's edge), and moves the player where the field shouldn't follow (up into the
  // drawer: the camera lurched after him and back). It goes there and back over half a second; a script the
  // map starts with has it from its first picture. 12-23, round 23
  static int focus_map = -1;
  static float staged;
  int here = rd(gb, W_CUR_MAP) | rd(gb, W_CUR_MAP_IS_FLOOR) << 8 | rd(gb, W_DUNGEON_FLOOR) << 16;
  // (a scene, not a floor's conveyor or switch: those are scripts too, over in a second (55: 64 frames))
  static int stood;
  bool script_on = rd(gb, W_SCRIPT_FLAGS) != 0;
  stood = !script_on ? 0 : px == was_x && pz == was_z ? stood + 1 : stood;
  bool stage = !v->mark_on && !v->flat && script_on && (stood > 80 || here != focus_map || staged >= 1);
  if (here != focus_map) cut = !v->mark_on, focus_map = here;    // (another map: no glide over from the last one)
  staged = cut ? (float)stage : fminf(fmaxf(staged + (stage ? 0.033f : -0.033f), 0), 1);
  v->staged = smoothstep01(staged);
  if (staged > 0) {
    enum { STAGE_X = 14, STAGE_Z = 8 };     // how far off its middle it may look (a picture of 220 across shows 160 whole)
    static float mx, mz;
    float sx = rd16(gb, H_SCROLL_X) + 80.0f, sz = rd16(gb, H_SCROLL_Y) + 66.0f;
    // (into the next screen at the pace of a run: the game's scroll may take no time at all)
    if (stage && (cut || staged < 0.04f)) mx = sx, mz = sz;
    else if (stage) mx += fminf(fmaxf(sx - mx, -4), 4), mz += fminf(fmaxf(sz - mz, -4), 4);
    float k = smoothstep01(staged);
    px += (fminf(fmaxf(px, mx - STAGE_X), mx + STAGE_X) - px) * k;
    if (!v->oblique) pz += (fminf(fmaxf(pz, mz - STAGE_Z), mz + STAGE_Z) - pz) * k;   // (a cliff map's height goes with the player's ledge)
  }
  v->sharp_z = staged > 0 ? pz : v->player_z;
  if (cut) v->focus_x = px, v->focus_z = pz;
  // (lost, and carried to another map: its view starts there, it doesn't swing over from the battle's place)
  if (v->battle > 0 && map_id >= 0 && map_id != rd(gb, W_CUR_MAP)) v->battle = 0, v->focus_x = px, v->focus_z = pz;
  // (out of a battle as slowly as its camera goes: the view swung over to the player and back again)
  float ease = v->battle > 0 ? 0.06f : 0.2f;
  v->focus_x += (px - v->focus_x) * ease;
  v->focus_z += (pz - v->focus_z) * ease;
  // (the palace in the sky is seen whole from where it stands: Durran talked from behind the message window)
  v->talk = v->sky_rows && v->bare && (flags & FLAG_MESSAGE) ? fminf(1, v->talk + 0.05f) : fmaxf(0, v->talk - 0.05f);
  described = true;
  field_px = v->player_x, field_pz = v->player_z;
  map_id = rd(gb, W_CUR_MAP), map_floor = rd(gb, W_CUR_MAP_IS_FLOOR), dungeon_floor = rd(gb, W_DUNGEON_FLOOR);
  if (cliff_map(v) && v->battle > 0) v->focus_x = v->player_x, v->focus_z = v->player_z, v->battle_y = (float)diorama_lift_at(v, v->player_x, v->player_z);
  v->flat_battle = false;           // (the field again: its fade is what its colours haven't got)
  set_fade(v, gb);
  v->dark = false;
  v->battle = fmaxf(0, v->battle - 0.04f);
  return shown(gb);
}

// the game's fade: its palette registers against the colours it means
static void set_fade(DioramaScene *v, GB *gb) {
  long hw = 0, want = 0;
  for (int i = 0; i < 32; i++) {
    int r, g, b;
    raw_rgb((uint16_t)(gb->bg_pal[i * 2] | gb->bg_pal[i * 2 + 1] << 8), &r, &g, &b);
    hw += r + g + b;
    raw_rgb((uint16_t)rd16(gb, (uint16_t)(W_BG_PALS + i * 2)), &r, &g, &b);
    want += r + g + b;
  }
  long top = 32 * 93;
  v->fade = hw < want ? -(float)(want - hw) / (float)(want ? want : 1) : hw > want ? (float)(hw - want) / (float)(top - want > 0 ? top - want : 1) : 0;
  if (v->fade < -1) v->fade = -1;
  if (v->fade > 1) v->fade = 1;
  if (!v->flat && v->fade > 0 && light_on(gb)) v->fade = 0;     // (build_colours has it)
  // The castle's healing (script commands $27, $35) flashes the picture with each palette's light and dark colours
  // changed over for 8 frames: as light on the whole as before, so nothing showed. A soft white light here (12-23,
  // round 23)
  // (the game turns round its own copy of the palettes too: against those the map was read with)
  // (a script's only: lava and swamp on a gate floor turn the palettes round at every step too, and the whole picture
  // went white each time; tools/check_flicker.py "veil")
  if (!v->flat && cache.valid && rd(gb, 0xd8d7) && !rd(gb, W_CUR_MAP_IS_FLOOR)) {
    const int at = rd(gb, W_SCREEN_INDEX) & 15;
    int turned = 0, same = 0;
    for (int i = 0; i < 32 && cache.s[at].ok; i++) {
      int now = (gb->bg_pal[i * 2] | gb->bg_pal[i * 2 + 1] << 8) & 0x7fff;
      turned += now == (cache.s[at].pal[i ^ 2] & 0x7fff);
      same += now == (cache.s[at].pal[i] & 0x7fff);
    }
    if (turned >= 28 && same < 20) v->fade = 0.45f;
  }
  if (v->flat) {
    // round the map: black as the registers show it (white in a fade to white, black in a flash)
    uint16_t want[32];
    int at = -1;
    for (int i = 0; i < 32; i++) {
      want[i] = (uint16_t)rd16(gb, (uint16_t)(W_BG_PALS + i * 2));
      if (at < 0 && !want[i]) at = i;
    }
    v->flat_margin = at >= 0 ? (uint16_t)(gb->bg_pal[at * 2] | gb->bg_pal[at * 2 + 1] << 8)
                             : shown_colour(0, 0, gb->bg_pal, (uint16_t[32]){1}, v->fade);
    // the map's colours have the fade as the registers were when they were built: only the rest
    // (a battle's are the battle's: all of it)
    uint16_t built[32];
    if (v->flat_battle) return;
    for (int i = 0; i < 32; i++) built[i] = (uint16_t)(flat_built_hw[i * 2] | flat_built_hw[i * 2 + 1] << 8);
    v->fade = fade_amount(gb->bg_pal, built);
  }
  if (blank_map && rd(gb, W_GAME_MODE) == FIELD_MODE) v->fade = -1, v->flat_margin = 0;
}
