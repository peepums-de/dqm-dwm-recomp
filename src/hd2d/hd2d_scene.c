// HD-2D mode's scene (hd2d.h): the map as a height field with colours, the sprites as cards, and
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
#include "hd2d/hd2d.h"
#include "app/avatar.h"
#include "hd2d/materials.h"
#include "hd2d/world.h"
#include "hooks/hooks.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
  uint8_t mat[512];           // HD2D_TM_* by video memory bank << 8 | tile number
  uint8_t cut[512];           // a card tile's cut (materials.txt card.WAY): 0 the port's choice, else the way + 1
  bool has_cmask[512];        // a card tile's mask by hand (materials.h hd2d_card_masks)
  bool ctop[512];             // a card tile in its prop's top row (hd2d_card_masks top)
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
static uint8_t kind[(HD2D_MAX_H / 8) * (HD2D_MAX_W / 8)];

void hd2d_scene_invalidate(void) { cache.valid = false; coloured_key = 0; }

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
  if (w < SCREEN_W || h < SCREEN_H || w > HD2D_MAX_W || h > HD2D_MAX_H) return false;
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
  for (size_t i = 0; rec + 1 < gb->rom_size && i < sizeof hd2d_tilesets / sizeof hd2d_tilesets[0]; i++) {
    const Hd2dTileset *t = &hd2d_tilesets[i];
    if (t->bank != gb->rom[rec + 1] || t->entry != gb->rom[rec]) continue;
    cache.table = true;
    for (int k = 0; k < t->count; k++) {
      uint16_t e = hd2d_tile_materials[t->start + k];
      cache.mat[e & 511] = (uint8_t)((e >> 9) & 15);
      cache.cut[e & 511] = (uint8_t)(e >> 13);
    }
    for (size_t q = 0; q < sizeof hd2d_card_masks / sizeof hd2d_card_masks[0]; q++) {
      const Hd2dCardMask *cm = &hd2d_card_masks[q];
      if (cm->bank != t->bank || cm->entry != t->entry || (!cm->key && !cm->rows[0])) continue;
      cache.has_cmask[cm->key & 511] = true;
      cache.ctop[cm->key & 511] = cm->top;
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

// the material of map tile (tx, ty) from the table (HD2D_TM_NONE without one)
static int tile_mat(int tx, int ty) {
  const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
  if (!cache.table || !s->ok) return HD2D_TM_NONE;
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
// a tile deep at its foot, the picture upright on its front (hd2d_gl.c, Hd2dScene.stand); the
// ground behind it is level, hidden by it. A model (a throne) is shaped in 3D: a height per tile,
// its picture over it, and the background round its top and sides cut away to the floor.
enum { LOW_H = 3 };
static struct { int x0, y0, x1, y1; } model_at[8];   // the models on this map (map pixels)
static int models;
static uint8_t model_cut[HD2D_MAX_W * HD2D_MAX_H];    // a model's pixels cut away (its background)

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
enum { CUT_MAX = 128 };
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

// all of a w x h piece's tiles from (tx, ty), top row first (0xffff: any tile, or none)
static bool keys_at(int tx, int ty, int w, int h, const uint16_t *keys) {
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      if (keys[j * w + i] != 0xffff && !anchor_at(tx + i, ty + j, keys[j * w + i])) return false;
  return true;
}

// Each model of the map's tileset wherever its top-left tile is: its heights, its background cut
// away to the floor.
static void shape_models(Hd2dScene *v, GB *gb, uint8_t lcdc) {
  int W = v->w, TWm = W / 8, THm = v->h / 8;
  static bool cut[CUT_MAX * CUT_MAX];
  for (size_t m = 0; m < sizeof hd2d_models / sizeof hd2d_models[0]; m++) {
    const Hd2dModel *md = &hd2d_models[m];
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

const Hd2dPropVert *hd2d_prop_mesh(int id, int *n) {
  if (id < 0 || id >= (int)(sizeof hd2d_props / sizeof hd2d_props[0]) || !hd2d_props[id].count) return *n = 0, NULL;
  *n = (int)hd2d_props[id].count;
  return &hd2d_prop_verts[hd2d_props[id].first];
}

// What a figure stands on where a prop is (a throne's walkable seat: the game lets you walk there,
// so its figure stands on the mesh's top, not in it): per map pixel, the top of the props' meshes
// there (their upward faces, the highest), eased off round them a pixel of height per RAMP_RISE
// so a figure steps up and down rather than jumping. Built with the props (shape_props).
enum { RAMP_RISE = 2 };
static uint8_t prop_top[HD2D_MAX_W * HD2D_MAX_H];

static void prop_tops(Hd2dScene *v) {
  int W = v->w, H = v->h;
  memset(prop_top, 0, (size_t)W * H);
  if (!v->props) return;
  for (int k = 0; k < v->props; k++) {
    int n;
    const Hd2dPropVert *m = hd2d_prop_mesh(v->prop[k].id, &n);
    float ox = v->prop[k].x, oz = v->prop[k].z;
    for (int t = 0; t + 2 < n; t += 3) {
      const Hd2dPropVert *a = &m[t], *b = &m[t + 1], *c = &m[t + 2];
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
          int hy = (int)lroundf(fminf(fmaxf(y, 0), 120));
          if (hy > prop_top[z * W + x]) prop_top[z * W + x] = (uint8_t)hy;
        }
    }
  }
  // the ramps: two sweeps of a distance transform, falling RAMP_RISE a pixel (4 ways)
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
#undef EASE
}

// Each prop of the map's tileset wherever its top-left tile is (and, picked from a sheet, all its
// tiles): the ground under it level (its
// mesh stands on it, hd2d_gl.c), its background (as trimmed in the studio, or the port's own rule)
// marked in model_cut when the prop cuts it away.
static void shape_props(Hd2dScene *v, GB *gb, uint8_t lcdc) {
  int W = v->w, TWm = W / 8, THm = v->h / 8;
  static bool cut[CUT_MAX * CUT_MAX];
  for (size_t m = 0; m < sizeof hd2d_props / sizeof hd2d_props[0]; m++) {
    const Hd2dProp *pd = &hd2d_props[m];
    if (!pd->count || pd->bank != cache.bank || pd->entry != cache.entry || pd->w * 8 > CUT_MAX || pd->h * 8 > CUT_MAX) continue;
    for (int ty = 0; ty + pd->h <= THm; ty++)
      for (int tx = 0; tx + pd->w <= TWm; tx++) {
        if (!anchor_at(tx, ty, pd->anchor) || v->props >= (int)(sizeof v->prop / sizeof v->prop[0])) continue;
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
            model_cut[i] = cut[y * w + x];
            v->height[i] = 0;
          }
        int k = v->props++;
        v->prop[k].x = (int16_t)x0, v->prop[k].z = (int16_t)y0, v->prop[k].w = (int16_t)w, v->prop[k].h = (int16_t)h;
        v->prop[k].id = (int16_t)m;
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
      if (x < 0 || y < 0 || x >= TWm || y >= THm || tile_key(x, y) < 0 || tile_mat(x, y) == HD2D_TM_CLOUD) continue;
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
static int oblique_tileset(void) {
  if (!cache.table) return 0;
  for (size_t i = 0; i < sizeof hd2d_oblique_tilesets / sizeof hd2d_oblique_tilesets[0]; i++)
    if (hd2d_oblique_tilesets[i][0] == cache.bank && hd2d_oblique_tilesets[i][1] == cache.entry && cache.bank) return 2;
  for (int k = 0; k < 512; k++)
    if (cache.mat[k] == HD2D_TM_FACE || cache.mat[k] == HD2D_TM_LADDER) return 1;
  return 0;
}

static void apply_levels(Hd2dScene *v, const Hd2dLevels *L, uint8_t *cls, int16_t *plane, uint8_t *orphan);
static void apply_tree(Hd2dScene *v, const Hd2dLevels *L, uint8_t *cls, int16_t *plane);
static void seed_levels(const Hd2dScene *v, const uint8_t *cls, int map, const char *path);

// the map's levels file (tools/tiles/levels/MM.txt, materials.h hd2d_levels), if it has one
static const Hd2dLevels *levels_of(int map, int tw, int th) {
  for (size_t i = 0; i < sizeof hd2d_levels / sizeof *hd2d_levels; i++)
    if (hd2d_levels[i].grid && hd2d_levels[i].map == map && hd2d_levels[i].w == tw && hd2d_levels[i].h == th) return &hd2d_levels[i];
  return NULL;
}

enum { C_GROUND, C_FACE, C_TOP, C_SKY, C_WATER };

// A tree (the levels file's view tree): the trunk's edge, where the picture has bark with no platform
// over or under it (roles p, and n for mist on it), is one upright pillar: each connected piece of it
// a single plane, standing on what is under its lowest row (the frontmost of its columns), so it
// rises straight with no step or lean (12-18: the user's "one tall pillar", "this is a tree").
static const Hd2dLevels *tree_levels;
static uint8_t deep_front[HD2D_MAX_W * HD2D_MAX_H];   // apply_tree: open air in front of the trunk, its sides go down deep
static bool edge_trunk[HD2D_MAX_W];   // apply_tree: columns of a pillar piece at the map's left or right edge
enum { MIST_FADE = 12 };
static uint8_t mist_fade[HD2D_MAX_W * HD2D_MAX_H];   // build_oblique: mist's distance (px, up to MIST_FADE) from a corner of the bark
static bool pillar_role(int tx, int ty) {
  const Hd2dLevels *cur_levels = tree_levels;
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
static void apply_tree(Hd2dScene *v, const Hd2dLevels *L, uint8_t *cls, int16_t *plane) {
  int W = v->w, H = v->h, TWm = W / 8, THm = H / 8;
  static int16_t comp[(HD2D_MAX_H / 8) * (HD2D_MAX_W / 8)], best[(HD2D_MAX_H / 8) * (HD2D_MAX_W / 8)];
  static int stack[(HD2D_MAX_H / 8) * (HD2D_MAX_W / 8)];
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
  static bool reach[(HD2D_MAX_H / 8) * (HD2D_MAX_W / 8)];
  static int16_t uncapped[(HD2D_MAX_H / 8) * (HD2D_MAX_W / 8)];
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
static void apply_levels(Hd2dScene *v, const Hd2dLevels *L, uint8_t *cls, int16_t *plane, uint8_t *orphan) {
  int W = v->w, H = v->h, TWm = W / 8;
  static int16_t top[HD2D_MAX_W][26], bot[HD2D_MAX_W][26];
  // the roles (scene.py ROLE_CHARS) decide ground or face, not the collision: g ground, h a decal on
  // the ground, f face, d a decal on a face, l a ladder, m mist on a face, e an edge (its sky pixels
  // stay void), t top, c canopy, v void, q liquid
  if (L->roles)
    for (int r = 0; r < H; r++)
      for (int x = 0; x < W; x++) {
        int i = r * W + x;
        switch (L->roles[(r / 8) * TWm + x / 8]) {
        case 'g': case 'h': cls[i] = C_GROUND; break;
        case 'q': cls[i] = C_WATER; break;
        case 'f': case 'd': case 'l': case 'm': case 'k': case 'p': case 'n': cls[i] = C_FACE; break;
        case 'e': if (cls[i] != C_SKY) cls[i] = C_FACE; break;
        case 't': case 'c': case 'b': cls[i] = C_TOP; break;
        case 'v': cls[i] = C_SKY; break;
        default: break;
        }
      }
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
static void seed_levels(const Hd2dScene *v, const uint8_t *cls, int map, const char *path) {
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

static const Hd2dLevels *cur_levels;   // the map's levels file while building (ladder_tile)

// a ladder tile: its role in the levels file, else its material
static bool ladder_tile(int tx, int ty) {
  if (cur_levels && cur_levels->roles) return cur_levels->roles[ty * cur_levels->w + tx] == 'l';
  return tile_mat(tx, ty) == HD2D_TM_LADDER;
}

// a tile's role in the levels file (tools/tiles/scene.py), 0 without one
static char role_at(int tx, int ty) {
  if (!cur_levels || !cur_levels->roles || tx < 0 || ty < 0 || tx >= cur_levels->w || ty >= cur_levels->h) return 0;
  char c = cur_levels->roles[ty * cur_levels->w + tx];
  return c == 'p' ? 'f' : c == 'n' ? 'm' : c;   // the trunk's edge pillar is bark / mist like any other
}

static void build_oblique(Hd2dScene *v, int map, const uint8_t *dark, const uint8_t *wood) {
  int W = v->w, H = v->h, TWm = W / 8;
  v->lboxes = 0;
  tree_levels = cur_levels && cur_levels->tree ? cur_levels : NULL;   // pillar_role: this map's, or none
  int mode = oblique_tileset();
  const Hd2dLevels *levels = map >= 0 ? levels_of(map, TWm, H / 8) : NULL;
  cur_levels = levels;
  if (levels && !mode) mode = 1;
  v->oblique = mode > 0;
  if (!v->oblique) return;
  static uint8_t cls[HD2D_MAX_W * HD2D_MAX_H];
  static int comp[HD2D_MAX_W * HD2D_MAX_H], comp_level[HD2D_MAX_W * HD2D_MAX_H / 4], stack[HD2D_MAX_W * HD2D_MAX_H];
  for (int r = 0; r < H; r++)
    for (int x = 0; x < W; x++) {
      int tx = x / 8, ty = r / 8, m = tile_mat(tx, ty), k = kind[ty * TWm + tx];
      if (m == HD2D_TM_CLOUD) {
        // a cloud drawn on the picture: as what is behind it (cloud_base)
        int bx = tx, by = ty;
        cloud_base(&bx, &by);
        m = tile_mat(bx, by), k = kind[by * TWm + bx];
      }
      cls[r * W + x] = m == HD2D_TM_SKY || k == K_VOID || k == K_SKY ? C_SKY
                     : m == HD2D_TM_FACE || m == HD2D_TM_LADDER ? C_FACE
                     : k == K_WATER ? C_WATER
                     : k == K_FLOOR || k == K_BUSH || k == K_BANK ? C_GROUND
                     : mode == 2 && m == HD2D_TM_NONE ? C_FACE : C_TOP;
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
  static int16_t plane[HD2D_MAX_W * HD2D_MAX_H];
  static uint8_t orphan[HD2D_MAX_W * HD2D_MAX_H];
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
  if (levels) apply_levels(v, levels, cls, plane, orphan);
  // the ladders as the carpenter made them: rails (columns of a ladder that are wood, its palette's
  // two lightest colours, nearly all the way down) and rungs (rows that are wood between a pair of
  // rails), each a box out of the face; the dark gaps between them are the bark behind
  {
    static uint8_t rail[HD2D_MAX_W * HD2D_MAX_H];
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
  for (int x = 0; x < W; x++) {
    int i = (H - 1) * W + x;
    char rl = role_at(x / 8, H / 8 - 1);
    v->trunk[x] = cls[i] == C_FACE && (!rl || strchr("fpmnelk", rl));
  }
  for (int i = 0; i < W * H; i++) v->under[i] = HD2D_UNDER_NONE;
  for (int r = 0; r < H; r++)
    for (int x = 0; x < W; x++) {
      int i = r * W + x, c = cls[i];
      if (c == C_SKY || role_at(x / 8, r / 8) == 'b') continue;
      int z = c == C_FACE ? plane[i] - 1 : r + v->lift[i];
      if (z < 0 || z >= H) continue;
      int16_t *u = &v->under[z * W + x];
      if (r == H - 1 && v->trunk[x]) *u = HD2D_UNDER_DEEP;
      else if (*u != HD2D_UNDER_DEEP && v->lift[i] < *u) *u = v->lift[i];
    }
  if (tree_levels)
    for (int i = 0; i < W * H; i++)
      if (deep_front[i]) v->under[i] = HD2D_UNDER_DEEP;
  v->low = 0;
  for (int i = 0; i < W * H; i++)
    if (cls[i] != C_SKY && v->lift[i] < v->low && role_at(i % W / 8, i / W / 8) != 'b') v->low = v->lift[i];
  // each column's ground: ground and tops lie at their rows + height; a face pixel makes the ground
  // north of where it stands at least its height (a cliff, solid behind)
  static int16_t rec[HD2D_MAX_H];
  for (int x = 0; x < W; x++) {
    for (int z = 0; z < H; z++) v->height[z * W + x] = HD2D_VOID, rec[z] = HD2D_VOID;
    for (int r = 0; r < H; r++) {
      int i = r * W + x, c = cls[i], level = v->lift[i];
      if (c == C_FACE) {
        int z = plane[i] - 1;
        if (z >= H) z = H - 1;
        if (z >= 0 && level > rec[z]) rec[z] = (int16_t)level;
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
    int run = HD2D_VOID;
    for (int z = H - 1; z >= 0; z--) {
      if (rec[z] > run) run = rec[z];
      if (deep_z >= 0 && z < deep_z && tree_levels) v->under[z * W + x] = HD2D_UNDER_DEEP;
      int h = v->height[z * W + x];
      v->step[z * W + x] = 0;
      // (a lid of bark, a leaning face's treads, is lit as the face; a lid that shows a deck's
      // picture, the deck's rows between those its pixels land on, as a floor)
      if (run != HD2D_VOID && (h == HD2D_VOID || run > h)) {
        int pr = z - run;
        v->height[z * W + x] = (int16_t)run;
        v->step[z * W + x] = pr < 0 || pr >= H || cls[pr * W + x] == C_FACE;
      }
    }
    // ground left out between two pieces (behind a wall) keeps the height of the ground in front
    int north = 0;
    while (north < H && v->height[north * W + x] == HD2D_VOID) north++;
    for (int z = H - 1, h = HD2D_VOID; z >= north; z--) {
      if (v->height[z * W + x] != HD2D_VOID) h = v->height[z * W + x];
      else if (h != HD2D_VOID) v->height[z * W + x] = (int16_t)h;
    }
  }
  // a cell whose picture is sky (the open air beside the tree, filled behind like the ground) is
  // nothing: its walls showed the bark beside it as fins and spikes in the sky
  // (and the fill goes no further back past such a gap: what it raised beyond showed the picture
  // far above it, leaves and bark at the wrong height, as loose blocks in the sky; 12-18 round 9)
  for (int x = 0; x < W; x++)
    for (int z = H - 1, gap = HD2D_VOID; z >= 0; z--) {
      int hz = v->height[z * W + x], pr = z - hz;
      if (hz == HD2D_VOID || pr < 0 || pr >= H) { gap = HD2D_VOID; continue; }
      int c = cls[pr * W + x];
      bool own = (c == C_GROUND || c == C_TOP || c == C_WATER) && v->lift[pr * W + x] == hz;
      if (c == C_SKY) gap = hz;
      else if (hz == gap && !own) v->height[z * W + x] = HD2D_VOID;
      else gap = HD2D_VOID;
    }
  for (int z = 0; z < H; z++)
    for (int x = 0; x < W; x++) {
      int hz = v->height[z * W + x], pr = z - hz;
      if (hz != HD2D_VOID && pr >= 0 && pr < H && cls[pr * W + x] == C_SKY) v->height[z * W + x] = HD2D_VOID;
      // (a lid showing the picture above its top edge: nothing is there but the trunk at the map's
      // side, going on up past the picture; 12-18 round 8: grey murk over the crown)
      if (hz != HD2D_VOID && pr < 0 && !edge_trunk[x]) v->height[z * W + x] = HD2D_VOID;
    }
  // a tree's crown (role c, the leaves along the picture's top) is one mass of leaves: in each of its
  // columns everything from its front back to the grid's end rises to one height, the highest the
  // crown's front reaches anywhere, so the leaves stand upright on the plane of what is under them
  // (the picture's crown rows, then its top rows again above, hd2d_gl.c) and nothing, the trunk's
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
    static int16_t crown_z[HD2D_MAX_W];
    int crown_h = HD2D_VOID;
    for (int x = 0; x < W; x++) {
      crown_z[x] = -1;
      for (int r = 0; r < H; r++)
        if (role_at(x / 8, r / 8) == 'c' && cls[r * W + x] != C_SKY && r + v->lift[r * W + x] > crown_z[x]) crown_z[x] = (int16_t)(r + v->lift[r * W + x]);
      if (crown_z[x] >= H) crown_z[x] = (int16_t)(H - 1);
      if (crown_z[x] > crown_h) crown_h = crown_z[x];
    }
    for (int x = 0; x < W && crown_h != HD2D_VOID; x++)
      for (int z = 0; z <= crown_z[x]; z++)
        if (v->height[z * W + x] == HD2D_VOID || v->height[z * W + x] < crown_h) v->height[z * W + x] = (int16_t)crown_h, v->step[z * W + x] = 0;
  }
  // what hangs under a block reaches its front: a face drawn one cell behind a deck's front edge (a
  // pillar piece capped there) carries its depth forward through the cells of the same height in
  // front of it, or the deck's front shows nothing under it (round 10: the branch deck over sky)
  for (int x = 0; x < W; x++)
    for (int z = 1; z < H; z++) {
      int i = z * W + x, hz = v->height[i];
      if (hz == HD2D_VOID || v->height[i - W] != hz) continue;
      int16_t ub = v->under[i - W];
      if (ub == HD2D_UNDER_DEEP || ub == HD2D_UNDER_NONE || v->under[i] == HD2D_UNDER_DEEP) continue;
      if (ub < v->under[i]) v->under[i] = ub;
    }
  // a backdrop (role b: the forest far below the tree, seen past the trunk): its cells are drawn far
  // off along the eye's ray (hd2d_gl.c N_FAR), the same on the screen, behind everything, in the haze
  // Its top edge meets the trunk beside it where the picture has them meet (12-18 round 9: a lid at
  // its own level sat lower and apart, a green box in the sky): the lid's height is the height the
  // trunk's plane gives the backdrop's top row (a lid and an upright face show the picture at
  // different scales, so they can agree on one row: the top, where the treetops touch the trunk)
  for (int x = 0; x < W; x++) {
    int top = -1;
    for (int r = 0; r < H && top < 0; r++)
      if (role_at(x / 8, r / 8) == 'b') top = r;
    if (top < 0) continue;
    int y = HD2D_VOID;
    for (int x2 = x - 1; x2 >= 0 && y == HD2D_VOID; x2--)
      if (cls[top * W + x2] == C_FACE) y = plane[top * W + x2] - top;
    // (the cells the column fill gave it at its own level are nothing now)
    for (int r = top; r < H && y != HD2D_VOID; r++) {
      int i = r * W + x, z = r + v->lift[i];
      if (role_at(x / 8, r / 8) == 'b' && z >= 0 && z < H) v->height[z * W + x] = HD2D_VOID, v->step[z * W + x] = 0;
    }
    for (int r = top; r < H; r++) {
      int i = r * W + x, ly = y == HD2D_VOID ? v->lift[i] : y, z = r + ly;
      if (cls[i] == C_SKY || role_at(x / 8, r / 8) != 'b' || z < 0 || z >= H) continue;
      v->step[z * W + x] = 2, v->height[z * W + x] = (int16_t)ly;   // its own lid, whatever a wall behind made it
    }
    // and on past the picture's bottom (its last rows again, hd2d_gl.c), to the grid's end: the
    // forest goes on below the frame as the trunk does
    if (y != HD2D_VOID && role_at(x / 8, H / 8 - 1) == 'b')
      for (int z = H + y; z < H; z++)
        if (z >= 0) v->step[z * W + x] = 2, v->height[z * W + x] = (int16_t)y;
  }
  // DWM_HD2D_SCENE_DUMP=FILE: what was built, for tools/tiles/scene.py check: "DWMSCN1", map, w, h
  // (16 bits each), then per picture pixel its class (0 ground, 1 face, 2 top, 3 void, 4 liquid),
  // its height (lift) and its plane (16 bits each), then the height field (16 bits a cell)
  const char *dump = getenv("DWM_HD2D_SCENE_DUMP");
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
int hd2d_lift_at(const Hd2dScene *v, float x, float z) {
  if (!v->oblique) return 0;
  int xi = (int)x, zi = (int)z;
  if (xi < 0) xi = 0;
  if (zi < 0) zi = 0;
  if (xi >= v->w) xi = v->w - 1;
  if (zi >= v->h) zi = v->h - 1;
  return v->lift[zi * v->w + xi];
}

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
enum { CARD_FRONT = -2 };
static int card_side(const Hd2dScene *v, int k) {
  int x0 = v->card[k].x0, x1 = v->card[k].x1, z = v->card[k].z, ty = (z - 1) / 8, W = v->w, best = -1, low = 0;
  bool front = z + 8 <= v->h;
  for (int x = x0; front && x < x1; x += 8) front = tile_mat(x / 8, ty + 1) != HD2D_TM_CARD;
  // (in a wood of cards, the nearest tile column out at its sides that isn't one)
  int l = x0 - 8, r = x1;
  while (l >= 0 && l >= x0 - 32 && tile_mat(l / 8, ty) == HD2D_TM_CARD) l -= 8;
  while (r + 8 <= W && r < x1 + 32 && tile_mat(r / 8, ty) == HD2D_TM_CARD) r += 8;
  const int at[3] = {l >= 0 && tile_mat(l / 8, ty) != HD2D_TM_CARD ? l : -1,
                     r + 8 <= W && tile_mat(r / 8, ty) != HD2D_TM_CARD ? r : -1, front ? CARD_FRONT : -1};
  for (int q = 0; q < 3; q++) {
    if (at[q] == -1) continue;
    int hq = at[q] == CARD_FRONT ? v->height[z * W + x0] : v->height[(z - 1) * W + at[q]];
    if (best == -1 || hq < low || (hq == low && best != CARD_FRONT && abs(at[q] - x0) < abs(best - x0) && at[q] != CARD_FRONT)) best = at[q], low = hq;
  }
  return best;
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
static int card_ref(const Hd2dScene *v, int x0, int x1, int z, int c, int x, int y) {
  int rx = x, ry = y;
  if (c < 4) {
    int found = -1, s = c < 2 ? -16 : 16;
    rx = -1;
    for (int xr = x + s; xr >= 0 && xr < v->w && xr > x0 - 112 && xr < x1 + 112; xr += s) {
      if (xr >= x0 && xr < x1) continue;
      if (tile_mat(xr / 8, y / 8) == HD2D_TM_CARD) continue;
      if (++found == c % 2) { rx = xr; break; }
    }
  } else {
    ry = y + 16 * ((z - y + 15) / 16) + (c - 4) * 16;
  }
  if (rx < 0 || rx >= v->w || ry < 0 || ry >= v->h || tile_mat(rx / 8, ry / 8) == HD2D_TM_CARD) return -1;
  return !((v->rgba[y * v->w + x] ^ v->rgba[ry * v->w + rx]) & 0xffffffu);
}

// is pixel (x, y) of a card (x0..x1, rows top..z) the room behind the thing, by pattern: the first of
// the card's references (order: the one that fits its edge best first) that can be read has its
// colour there, and with r 1 the pixels round it in the card too (12-18: a pot's black outline and
// grey body are the cracked floor's colours as well, and a set of colours took the pot; a busy
// floor's three colours match a barrel's insides here and there, a pixel at a time)
static bool card_pat(const Hd2dScene *v, int x0, int x1, int top, int z, int x, int y, const int *dx, const int *dy, const int *order, int r) {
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
static int16_t under_at[(HD2D_MAX_W / 8) * 8][2];
static void card_under(const Hd2dScene *v, int x0, int x1, int z, int h) {
  int cw = x1 - x0, W = v->w, TWm = v->w / 8, THm = v->h / 8;
  for (int ty = (z - h) / 8; ty < z / 8; ty++)
    for (int tx = x0 / 8; tx < x1 / 8; tx++) {
      int t = (ty - (z - h) / 8) * (cw / 8) + tx - x0 / 8, best = 15;
      under_at[t][0] = under_at[t][1] = -1;
      for (int ry = ty - 12; ry <= ty + 12; ry++)
        for (int rx = tx - 12; rx <= tx + 12; rx++) {
          if (rx < 0 || ry < 0 || rx >= TWm || ry >= THm || tile_mat(rx, ry) == HD2D_TM_CARD) continue;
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

// cut card k's background in one way (mode 0 by the colours bg round it, 1 by the pattern beside it a
// pixel at a time, 2 by the one reference that fits its edge best, three by three, 4 by that one a
// pixel at a time): from its edge,
// through room two by two at least (the flood doesn't run in through the one-pixel gaps between
// leaves: 12-18 a pot of flowers came out full of holes), then a pixel's edge of it more. bare: 1
// or 2 where the room shows; returns the pixels kept
static int card_cut(const Hd2dScene *v, int x0, int x1, int z, int h, int mode, const uint32_t *bg, int nbg,
                    const int *dx, const int *dy, const int *order, uint8_t *bare) {
  static uint8_t isbg[HD2D_MAX_W * 64], wide[HD2D_MAX_W * 64];
  static int stack[HD2D_MAX_W * 64];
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
static int card_outline(const Hd2dScene *v, int x0, int x1, int z, int h, uint8_t *bare) {
  static int stack[HD2D_MAX_W * 64];
  static int32_t comp[HD2D_MAX_W * 64];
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
static int32_t piece_of[HD2D_MAX_W * 64];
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
  static uint8_t seen[HD2D_MAX_W * 64];
  static int stack[HD2D_MAX_W * 64];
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
static bool card_back(const Hd2dScene *v, int k, int x) {
  int z = v->card[k].z, h = v->card[k].h, y = z - h - 1;
  // (a room's walls stand upright at their foot (upright_walls): nothing to bring forward; 07's
  // statues stood in front of a block of bark, round 8)
  if (y < 0 || room_tileset()) return false;
  int hb = v->height[y * v->w + x];
  return hb != HD2D_VOID && hb + 2 >= h + v->card[k].rise;
}

static int inset_lid(int tx, int z, int ph) {
  if (z - ph >= 8) return tx;
  for (int d = 1; d < 64; d++)
    for (int s = -1; s <= 1; s += 2) {
      int x = tx + s * d;
      if (x >= 0 && x < (int)(cache.w / 8) && tile_mat(x, (z - 1) / 8) != HD2D_TM_INSET) return x;
    }
  return -1;
}

static void shape_heights(Hd2dScene *v, GB *gb, uint8_t lcdc) {
  int W = v->w, TWm = W / 8, THm = v->h / 8;
  v->stands = 0;
  models = 0;
  v->props = 0;
  v->props_version++;
  memset(model_cut, 0, (size_t)W * v->h);
  for (int by = 0; cache.table && by < THm / 2; by++)
    for (int bx = 0; bx < TWm / 2; bx++) {
      if (!block_mats(bx, by, HD2D_TM_LOW)) continue;
      for (int q = 0; q < 4; q++) {
        int tx = bx * 2 + q % 2, ty = by * 2 + q / 2;
        if (kind[ty * TWm + tx] != K_WALL) continue;
        for (int y = ty * 8; y < ty * 8 + 8; y++)
          for (int x = tx * 8; x < tx * 8 + 8; x++) v->height[y * W + x] = LOW_H;
      }
    }
#define STAND_MAT(tx, ty) (cache.table ? tile_mat(tx, ty) : HD2D_TM_NONE)
  for (int tx = 0; tx < TWm; tx++)
    for (int t0 = 0; t0 < THm;) {
      int sm = STAND_MAT(tx, t0);
      if (sm != HD2D_TM_STAND && sm != HD2D_TM_POST) { t0++; continue; }
      int t1 = t0;
      // (a column of the same furniture stacked, a fence of posts: each one stands alone, the run
      // ends where its first tile comes again)
      while (t1 + 1 < THm && STAND_MAT(tx, t1 + 1) == sm && tile_key(tx, t1 + 1) != tile_key(tx, t0)) t1++;
      int z = (t1 + 1) * 8, h = (t1 - t0 + 1) * 8;
      if (h > 64) h = 64;
      // its top: the picture's top two rows (a rim), a post's its top third (the cut face)
      int top = sm == HD2D_TM_POST ? h * 3 / 8 : 2, bh = h;
      // (in a room, tall furniture as the picture has it: its top tile row the lid, the rest its
      // front, h - 8 high: 12's bookcases showed their orange frame on the lid and their cream top
      // on the front, round 10)
      // (two tiles too, as a chest: its lid band and studs on the lid, the rest its front; the top two
      // rows drawn back over a full-height box made plain or striped lids, rounds 16-17)
      if (sm == HD2D_TM_STAND && h >= 16 && room_tileset()) top = 8, bh = h - 8;
      for (int y = z - h; y < z; y++)
        for (int x = tx * 8; x < tx * 8 + 8; x++) v->height[y * W + x] = (int16_t)(y < z - 8 ? 0 : bh);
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
      if (tile_mat(tx, t0) != HD2D_TM_CARD) { t0++; continue; }
      int t1 = t0;
      // (or at a tile a hand mask puts in its prop's top row: 3b's audience, a row of people behind
      // another, stood up as one card lay on the floor, 12-19)
      while (t1 + 1 < THm && tile_mat(tx, t1 + 1) == HD2D_TM_CARD && tile_key(tx, t1 + 1) != tile_key(tx, t0) &&
             !(tile_key(tx, t1 + 1) >= 0 && cache.ctop[tile_key(tx, t1 + 1)]))
        t1++;
      int z = (t1 + 1) * 8, h = (t1 - t0 + 1) * 8, n = v->cards, k = 0;
      t0 = t1 + 1;
      if (h > 64) h = 64;
      while (k < n && !(v->card[k].x1 == tx * 8 && v->card[k].z == z && v->card[k].h == h)) k++;
      if (k < n) v->card[k].x1 = (int16_t)(tx * 8 + 8);
      else if (n < (int)(sizeof v->card / sizeof v->card[0])) {
        v->card[n].x0 = (int16_t)(tx * 8), v->card[n].x1 = (int16_t)(tx * 8 + 8), v->card[n].z = (int16_t)z, v->card[n].h = (int16_t)h;
        v->cards++;
      }
    }
  for (int k = 0; k < v->cards; k++) {
    int x0 = v->card[k].x0, x1 = v->card[k].x1, z = v->card[k].z, h = v->card[k].h;
    int nx = card_side(v, k);
    v->card[k].rise = 0, v->card[k].side = (int16_t)nx;
    if (nx == -1) continue;
    // (row by row the height beside it, but where that is another card (47's pillar beside a
    // brazier, both still walls here) the height beside its foot: 12-19, the pillar's top stood on
    // a box)
    // (never higher than beside its foot: a wall's foot beside 07's statue stood a floor-coloured
    // box behind it once the cut took its background away, 12-19; a wall behind it as tall as it
    // comes forward below, card_back)
    for (int y = z - h; y < z; y++)
      for (int x = x0; x < x1; x++) {
        int sx = nx + (x - x0) % 8;
        int16_t hy = v->height[(tile_mat(sx / 8, y / 8) == HD2D_TM_CARD ? z - 1 : y) * W + sx], hf = v->height[(z - 1) * W + sx];
        v->height[y * W + x] = nx == CARD_FRONT ? v->height[(z + (y - (z - h)) % 8) * W + x]
                             : hy != HD2D_VOID && hf != HD2D_VOID && hy > hf ? hf : hy;
      }
    int rise = v->height[(z - 1) * W + x0];
    v->card[k].rise = (int16_t)(rise > 0 && rise != HD2D_VOID ? rise : 0);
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
      if (tile_mat(tx, t0) != HD2D_TM_INSET) { t0++; continue; }
      int t1 = t0;
      while (t1 + 1 < THm && tile_mat(tx, t1 + 1) == HD2D_TM_INSET) t1++;
      int z = (t1 + 1) * 8, ph = (t1 - t0 + 1) * 8, h = v->height[(z - 1) * W + tx * 8];
      t0 = t1 + 1;
      // only where a wall's front is (taller than what is in front of it), with its row above or,
      // in the map's top rows (a sign over the casino's back wall: 12-18 its picture lay on the
      // top and again upside down on the front), the wall beside it
      int lid = inset_lid(tx, z, ph);
      if (h <= 0 || ph > 32 || lid < 0 || (z < v->h && v->height[z * W + tx * 8] >= h)) continue;
      // the wall's top there is the row above the picture (build_colours), its relief too
      for (int y = z - ph; y < z; y++)
        memcpy(&v->height[y * W + tx * 8], z - ph >= 8 ? &v->height[(z - ph - 8 + (y - (z - ph)) % 8) * W + tx * 8] : &v->height[y * W + lid * 8],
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
    if (over) v->front[f] = v->front[--v->fronts];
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
typedef struct { int16_t x, a, b, b0, donor; uint8_t n, fwd, slab; } UprightRun;
static UprightRun upright[HD2D_MAX_W * 8];
static int uprights;
static bool room_tileset(void) {
  if (!cache.table) return false;
  for (size_t i = 0; i < sizeof hd2d_room_tilesets / sizeof hd2d_room_tilesets[0]; i++)
    if (hd2d_room_tilesets[i][0] == cache.bank && hd2d_room_tilesets[i][1] == cache.entry && cache.bank) return true;
  return false;
}
static void upright_walls(Hd2dScene *v) {
  int W = v->w, H = v->h, TWm = W / 8;
  static uint8_t back_of[HD2D_MAX_W * 8];
  uprights = 0;
  if (v->oblique || !room_tileset()) return;
  // (leaves on a wall's tile too: 30's cave wall, moss on every other tile of its top row, stood in
  // spires, round 10)
#define PLAIN_WALL(x, y) (kind[((y) / 8) * TWm + (x) / 8] == K_WALL && (tile_mat((x) / 8, (y) / 8) == HD2D_TM_NONE || tile_mat((x) / 8, (y) / 8) == HD2D_TM_INSET || \
                          tile_mat((x) / 8, (y) / 8) == HD2D_TM_LEAVES) && \
                          v->height[(y) * W + (x)] > 0 && v->height[(y) * W + (x)] != HD2D_VOID)
  for (int x = 0; x < W; x++)
    for (int y = 0; y < H;) {
      if (!PLAIN_WALL(x, y)) { y++; continue; }
      int a = y;
      while (y < H && PLAIN_WALL(x, y)) y++;
      int b = y;
      // (its foot: floor, or a low piece of furniture standing on the floor at it: 06's gate had a
      // bench at one column's foot and that column stayed an old wall between new ones, round 8)
      int fm = b < H ? tile_mat(x / 8, b / 8) : HD2D_TM_NONE, fh = b < H ? v->height[b * W + x] : HD2D_VOID;
      // (or water: 2d's back wall stood upright over its warp and old beside it over the pool, round 9)
      bool foot = b < H && ((fh == 0 && kind[(b / 8) * TWm + x / 8] == K_FLOOR) || (fh <= 0 && fh != HD2D_VOID && kind[(b / 8) * TWm + x / 8] == K_WATER) ||
                            (fm != HD2D_TM_NONE && fm != HD2D_TM_INSET && fh > -16 && fh < 16 && fh != HD2D_VOID));
      if (!foot || b - a < 4 || uprights >= (int)(sizeof upright / sizeof upright[0])) continue;
      // (a back wall (from the map's top or the void): its front 16 to 32 rows; others 16: a dais's
      // frame or a counter grew into tall slabs and fins, round 6)
      bool back = a == 0 || v->height[(a - 1) * W + x] == HD2D_VOID;
      back_of[uprights] = back;
      upright[uprights].x = (int16_t)x, upright[uprights].a = (int16_t)a, upright[uprights].b = upright[uprights].b0 = (int16_t)b;
      upright[uprights].donor = -1, upright[uprights].n = 16, upright[uprights].fwd = 0, upright[uprights].slab = 0;
      uprights++;
    }
  // (a wall's foot one row along its length: a column whose wall ends higher, on floor (a doorway
  // painted in the wall) or behind a card (a pillar standing in front of it), comes down to its
  // neighbours' foot, the most common within 48 px; 06's gate stood its doorway's columns 16 rows
  // behind the rest, 23's wall a block further back behind each pillar, round 8. Rows that were a
  // card's take the wall's pixels from a column of the same stretch a whole number of tiles away)
  static int16_t b_of[HD2D_MAX_W * 8];
  // (twice: furniture wider than the wall beside it made its foot the most common, and the drawers
  // beside 10's bookcases waited for theirs, round 11)
  for (int pass = 0; pass < 2; pass++) {
    for (int u = 0; u < uprights; u++) {
      b_of[u] = upright[u].b;
      int best = upright[u].b, bc = 0;
      for (int w = 0; w < uprights; w++) {
        if (back_of[w] != back_of[u] || abs(upright[w].x - upright[u].x) > 48 || upright[w].a != upright[u].a) continue;
        int c = 0;
        for (int w2 = 0; w2 < uprights; w2++)
          if (back_of[w2] == back_of[u] && abs(upright[w2].x - upright[u].x) <= 48 && upright[w2].a == upright[u].a && upright[w2].b == upright[w].b) c++;
        // (a tie keeps its own: at the edge of 48 px 03's wall had single columns standing forward)
        if (c > bc || (c == bc && upright[w].b == upright[u].b)) bc = c, best = upright[w].b;
      }
      int x = upright[u].x, b = upright[u].b;
      // (or through furniture standing against it, up to 24 rows: 0d's wall stopped over the drawers
      // and the bookcase, a loose piece and a hole where it went on behind them, round 11)
      bool by_stand = false;
      for (int r = b; r <= best && r < H && !by_stand; r++) by_stand = tile_mat(x / 8, r / 8) == HD2D_TM_STAND;
      // (the second pass only behind furniture: on its own it spread 03's foot along the wall, a
      // few columns standing out of the floor beside a window, round 12)
      if (best <= b || best - b > (by_stand ? 24 : 16) || best >= H || (pass && !by_stand)) continue;
#define OPEN_ROW(r) ((v->height[(r) * W + x] == 0 && kind[((r) / 8) * TWm + x / 8] == K_FLOOR) || tile_mat(x / 8, (r) / 8) == HD2D_TM_CARD || \
                       tile_mat(x / 8, (r) / 8) == HD2D_TM_STAND)
      // (a card in those rows must stand at a back wall's foot: 2e's alcove brazier stands 16 rows in
      // front of the wall beside it, and its flame showed again on the alcove's back wall, round 15;
      // 23's pillars before its inner wall are further out and need the wall behind them)
      bool flush = true;
      for (int k = 0; k < v->cards && flush && back_of[u]; k++)
        if (x >= v->card[k].x0 && x < v->card[k].x1 && v->card[k].z - v->card[k].h < best && v->card[k].z > b && v->card[k].z > best + 8) flush = false;
      bool open = flush && OPEN_ROW(best);
      for (int r = b; r < best && open; r++) open = OPEN_ROW(r);
#undef OPEN_ROW
      if (!open) continue;
      int donor = -1;
      for (int w = 0; w < uprights; w++)
        if (upright[w].b0 == best && upright[w].a == upright[u].a && back_of[w] == back_of[u] && (upright[w].x - x) % 8 == 0 &&
            (donor < 0 || abs(upright[w].x - x) < abs(donor - x)))
          donor = upright[w].x;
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
  int kept = 0;
  for (int u = 0; u < uprights; u++) {
    int a = upright[u].a, b = upright[u].b;
    bool slab = false;
    if (back_of[u] && b - a >= 12 && b - a < 20)
      for (int w = 0; w < uprights && !slab; w++)
        slab = back_of[w] && upright[w].b - upright[w].a >= 20 && upright[w].b > b && abs(upright[w].x - upright[u].x) <= 32;
    if (b - a >= 20 || slab) {
      upright[u].n = (uint8_t)(slab ? b - a : !back_of[u] || b - a - 8 < 16 ? 16 : b - a - 8 > 40 ? 40 : b - a - 8);
      upright[u].slab = slab;
      back_of[kept] = back_of[u], upright[kept++] = upright[u];
    } else
      for (int r = upright[u].b0; r < upright[u].b; r++) v->height[r * W + upright[u].x] = 0;
  }
  uprights = kept;
  // DWM_UPRIGHT_TRACE=1: each upright wall's column, top, first foot, foot, height, back, slab, donor
  if (getenv("DWM_UPRIGHT_TRACE"))
    for (int u = 0; u < uprights; u++)
      fprintf(stderr, "upright x %d a %d b0 %d b %d n %d back %d slab %d donor %d\n", upright[u].x, upright[u].a, upright[u].b0, upright[u].b,
              upright[u].n, back_of[u], upright[u].slab, upright[u].donor);
  // (a stub of back wall, under 20 rows (31's over the fossil), over something standing at its foot (0d's bookcase) beside
  // back walls stood up: nothing there; it stood as a loose block over the wall's top, round 10)
  {
    static uint8_t upb[HD2D_MAX_W];
    memset(upb, 0, (size_t)W);
    for (int u = 0; u < uprights; u++)
      if (back_of[u]) upb[upright[u].x] = 1;
    for (int x = 0; x < W; x++) {
      if (upb[x]) continue;
      int a = 0;
      while (a < H && v->height[a * W + x] == HD2D_VOID) a++;
      int b = a;
      while (b < H && PLAIN_WALL(x, b)) b++;
      if (b == a || b - a >= 20 || b >= H || tile_mat(x / 8, b / 8) == HD2D_TM_NONE) continue;
      bool near = tile_mat(x / 8, b / 8) == HD2D_TM_STAND;
      for (int d = -32; d <= 32 && !near; d++) near = x + d >= 0 && x + d < W && upb[x + d];
      if (!near) continue;
      for (int r = a; r < b; r++) v->height[r * W + x] = HD2D_VOID;
      // (and the floor behind furniture against it, under its lid: 12's bookcases stood apart from
      // the wall with a strip of floor behind them)
      for (int r = b; r < H && tile_mat(x / 8, r / 8) == HD2D_TM_STAND && v->height[r * W + x] == 0; r++) v->height[r * W + x] = HD2D_VOID;
    }
  }
  // (a back wall one height along its length: the most common of its columns' within 24 px; 06's
  // rock-face gate, its foot uneven, stood in slabs of three heights, round 7)
  static uint8_t n_of[HD2D_MAX_W * 8];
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
  for (int u = 0; u < uprights; u++) {
    int x = upright[u].x, a = upright[u].a, b = upright[u].b, n = upright[u].n = n_of[u];
    bool back = back_of[u];
    for (int r = a; r < b; r++) v->height[r * W + x] = (int16_t)(n + v->height[r * W + x] - 16);
    // (a wall with ground behind it stands n rows further forward, as the picture's projection puts
    // it: its lid shows its own top rows, the ground behind goes on under where its top rows were
    // drawn, so what stands behind it (37's statues, a hatch behind a parapet) is seen as the game
    // shows it; round 6)
    int g = back ? 0 : v->height[(a - 1) * W + x];
    bool fwd = !back && g != HD2D_VOID && g < n && b - a >= n + 4;
    if (fwd)
      for (int r = a; r < a + n; r++) v->height[r * W + x] = (int16_t)g;
    // (a back wall is as deep as the picture's lid rows, nothing behind them: its lid repeated the
    // top tile row up the whole depth, 1b's throne posts stood as towers of curls, round 8)
    if (back && b - a >= n + 8)
      for (int r = a; r < a + n; r++) v->height[r * W + x] = HD2D_VOID;
    if (upright[u].slab)
      for (int r = a; r < b - 1; r++) v->height[r * W + x] = HD2D_VOID;
    upright[u].fwd = fwd;
    // hd2d_gl.c: its front shows u_facade's rows over its foot (standing furniture's way); 4: 16 rows
    // further up, in the floor behind a wall stood forward, where a card's picture is at its foot
    v->step[(b - 1) * W + x] = upright[u].donor >= 0 && fwd && n == 16 ? 4 : 3;
    // (an inset there (shape_heights) is plain wall now: 23's torches stood as old walls among new)
    for (int f = 0; f < v->stands;)
      if (v->stand[f].inset && x >= v->stand[f].x0 && x < v->stand[f].x1 && v->stand[f].z > a && v->stand[f].z <= b)
        v->stand[f] = v->stand[--v->stands];
      else f++;
  }
  // A room's front wall (floor behind it, nothing in front: the bottom of the room) half as tall, cut
  // away so the floor behind shows as the game draws it: warps, pits, stairs and a table right behind
  // it were half hidden at 16 (13, 2d, 5a, 50, 40, 03; round 12)
  // (the room's outside, the tile in the map's corner (2d's black), counts as nothing in front)
  // (only a tile of one colour: in most rooms the corner is wall, and 00's and 18's walls broke)
  int outside = tile_key(0, 0);
  for (int p = 1; p < 64 && outside >= 0; p++)
    if ((v->rgba[(p / 8) * W + p % 8] & 0xffffffu) != (v->rgba[0] & 0xffffffu)) outside = -1;
#define OUTSIDE(y) (tile_key(x / 8, (y) / 8) == outside)
  for (int x = 0; x < W; x++)
    for (int y = 1; y < H;) {
      if (!PLAIN_WALL(x, y) || v->step[y * W + x] || OUTSIDE(y)) { y++; continue; }
      int a = y;
      while (y < H && PLAIN_WALL(x, y) && !v->step[y * W + x] && !OUTSIDE(y)) y++;
      int b = y, g = v->height[(a - 1) * W + x];
      // (behind it anything low: floor, stairs, a table; 40's wall stood whole behind its table and
      // 03's rim over its stairs, round 13. A rim one tile deep a quarter as tall)
      bool behind = g != HD2D_VOID && g < 8 && !PLAIN_WALL(x, a - 1);
      bool front = b >= H || v->height[b * W + x] == HD2D_VOID || OUTSIDE(b);
      if (!behind || !front || b - a > 24) continue;
      for (int r = a; r < b; r++) {
        int16_t h = v->height[r * W + x];
        if (h > 0 && h <= 16) v->height[r * W + x] = (int16_t)(b - a <= 8 ? (h + 3) / 4 : (h + 1) / 2);
      }
    }
  // (and a wall pixel in those rows the run missed (a carving's dark line split its column) the same,
  // where a cut one is beside it in its row: 00's carved front wall stood with lumps at full
  // height, rounds 17-18)
  for (int pass = 0; pass < 8; pass++)
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
        int i = y * W + x;
        if (v->height[i] <= 8 || v->height[i] > 16 || kind[(y / 8) * TWm + x / 8] != K_WALL || v->step[i]) continue;
        int16_t lo = 0;
        for (int d = -1; d <= 1; d += 2)
          if (x + d >= 0 && x + d < W && kind[(y / 8) * TWm + (x + d) / 8] == K_WALL && v->height[i + d] > 0 && v->height[i + d] <= 8 && v->height[i + d] > lo)
            lo = v->height[i + d];
        bool cut = lo > 0;
        for (int r = y - 1; cut && r >= 0 && kind[(r / 8) * TWm + x / 8] == K_WALL; r--) cut = y - r < 24;
        if (cut) v->height[i] = lo;
      }
#undef OUTSIDE
#undef PLAIN_WALL
}

static void build_heights(Hd2dScene *v, GB *gb, uint8_t lcdc) {
  int W = v->w, H = v->h, TWm = W / 8, THm = H / 8;
  static uint8_t px[64];
  static int8_t relief[HD2D_MAX_W * HD2D_MAX_H];
  static int sum[(HD2D_MAX_H / 8) * (HD2D_MAX_W / 8)][3];
  static uint8_t dark[HD2D_MAX_W * HD2D_MAX_H];     // the darker pixels of their tile: mortar, gaps between leaves
  static uint8_t wood[HD2D_MAX_W * HD2D_MAX_H];     // the pixels in one of their palette's two lightest colours
  memset(relief, 0, (size_t)W * H);
  memset(dark, 0, (size_t)W * H);
  memset(wood, 0, (size_t)W * H);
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
        if (lum5(pal[px[i]]) * 10 < L * 7) dark[(ty * 8 + i / 8) * W + tx * 8 + i % 8] = 1;
        int brighter = 0;
        for (int q = 0; q < 4; q++) brighter += lum5(pal[q]) > lum5(pal[px[i]]);
        if (brighter < 2) wood[(ty * 8 + i / 8) * W + tx * 8 + i % 8] = 1;
      }
    }
  // The kind of each 16 x 16 block, as the game decides it: the player tests a block's centre,
  // which lies in its lower-right tile, so that tile alone says whether the block is solid. What
  // kind of solid comes from the material table (materials.h: all four tiles water is water, some
  // a shore, two leaves a tree), or for a tileset not in it from the colours of all four tiles.
#define WET(i) (cache.table ? tile_mat((i) % TWm, (i) / TWm) == HD2D_TM_WATER : watery(sum[i]))
  for (int by = 0; by < THm / 2; by++)
    for (int bx = 0; bx < TWm / 2; bx++) {
      int tx = bx * 2 + 1, ty = by * 2 + 1;
      const Screen *s = &cache.s[(ty / TH) * 4 + tx / TW];
      uint8_t k;
      if (!s->ok) k = K_VOID;
      else if (s->tile[ty % TH][tx % TW] >= cache.threshold) k = K_FLOOR;
      else {
        int R = 0, G = 0, B = 0;
        for (int q = 0; q < 4; q++) {
          const int *c = sum[(by * 2 + q / 2) * TWm + bx * 2 + q % 2];
          R += c[0], G += c[1], B += c[2];
        }
        R /= 4, G /= 4, B /= 4;
        // (all four flat: a picture on the floor the player may not cross, 4f's ring of runes)
        if (cache.table) k = block_mats(bx, by, HD2D_TM_SKY) == 4 ? K_SKY : block_mats(bx, by, HD2D_TM_WATER) == 4 ? K_WATER
                           : block_mats(bx, by, HD2D_TM_LEAVES) >= 2 ? K_LEAVES : block_mats(bx, by, HD2D_TM_FLAT) == 4 ? K_FLOOR : K_WALL;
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
        int sky = block_mats(bx, by, HD2D_TM_SKY);
        if (sky > 0 && sky < 4) {
          for (int q = 0; q < 4; q++) {
            int tx2 = bx * 2 + q % 2, ty2 = by * 2 + q / 2, i = ty2 * TWm + tx2;
            if (tile_mat(tx2, ty2) == HD2D_TM_SKY) kind[i] = K_SKY;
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
      if (kind[ty * TWm + tx] != K_WALL || tile_mat(tx, ty) != HD2D_TM_CARD) continue;
      for (int q = 0; q < 3; q++) {
        int tx2 = bx * 2 + q % 2, ty2 = by * 2 + q / 2;
        const Screen *s = &cache.s[(ty2 / TH) * 4 + tx2 / TW];
        if (s->ok && tile_mat(tx2, ty2) != HD2D_TM_CARD && s->tile[ty2 % TH][tx2 % TW] >= cache.threshold) kind[ty2 * TWm + tx2] = K_FLOOR;
      }
    }
  // walkable bushes: with the material table a floor block with two bush tiles or more; without it
  // a floor block all leaf green and leafy, standing among other ground (a leafy field, green all
  // round, stays flat). They stand up as cards you walk through (splice_bushes)
  v->foliage = 0;
  if (cache.table) {
    for (int by = 0; by < THm / 2; by++)
      for (int bx = 0; bx < TWm / 2; bx++) {
        if (kind[(by * 2 + 1) * TWm + bx * 2 + 1] != K_FLOOR || block_mats(bx, by, HD2D_TM_BUSH) < 2) continue;
        for (int q = 0; q < 4; q++) kind[(by * 2 + q / 2) * TWm + bx * 2 + q % 2] = K_BUSH;
        if (v->foliage < HD2D_FOLIAGE_MAX)
          v->foliage_at[v->foliage].x = (int16_t)(bx * 16), v->foliage_at[v->foliage].z = (int16_t)(by * 16), v->foliage++;
      }
  } else {
    int BW = TWm / 2, BH = THm / 2;
    static uint8_t green[(HD2D_MAX_H / 16) * (HD2D_MAX_W / 16)];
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
    static uint8_t bush[(HD2D_MAX_H / 16) * (HD2D_MAX_W / 16)];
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
        if (v->foliage < HD2D_FOLIAGE_MAX)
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
          v->front[v->fronts].z = (int16_t)(by * 16);
          v->fronts++;
          for (int bx = x0; bx <= x1; bx++)
            for (int q = 0; q < 4; q++) kind[(by * 2 + q / 2) * TWm + bx * 2 + q % 2] = K_FLOOR;
        }
        x0 = x1;
      }
#undef BK
  }
  // leaves: a dome over every clump, higher the further from its edge (two-pass distance)
  static uint8_t dist[HD2D_MAX_W * HD2D_MAX_H];
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int i = y * W + x;
      if (kind[(y / 8) * TWm + x / 8] != K_LEAVES) { dist[i] = 0; continue; }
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
      if (x == W - 1 || y == H - 1) d = imin(d, 1);
      dist[i] = (uint8_t)d;
    }
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int i = y * W + x, h = 0;
      switch (kind[(y / 8) * TWm + x / 8]) {
      case K_VOID: h = HD2D_VOID; break;
      case K_FLOOR: h = 0; break;
      case K_WATER: h = -3; break;
      case K_SKY: h = -48; break;       // open air: the clouds far below the island
      case K_WALL: h = 16 + relief[i]; break;
      case K_LEAVES: {
        float d = dist[i] > 8 ? 8.0f : (float)dist[i];
        h = (int)(4.0f + 14.0f * sqrtf(d / 8.0f)) + relief[i];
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
  memset(edge_trunk, 0, sizeof edge_trunk);   // (only an oblique map's build sets any: hd2d_gl.c reads it on every map)
  shape_heights(v, gb, lcdc);
  build_oblique(v, rd(gb, W_CUR_MAP_IS_FLOOR) ? -1 : rd(gb, W_CUR_MAP), dark, wood);
  upright_walls(v);
  v->room = !v->oblique && room_tileset();
  // DWM_HD2D_HEIGHT_DUMP=FILE: w, h (16 bits), the height field (16 bits a cell), step, and the tile
  // kinds (a byte a tile), any map: for looking at a room's build
  const char *hdump = getenv("DWM_HD2D_HEIGHT_DUMP");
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
// walkable grass. For paving where something is taken away (a battle's lines, a bush stood up).
static int plain_floor_tile(const Hd2dScene *v, int x0, int z0, int x1, int z1) {
  int W = v->w, TWm = W / 8, THm = v->h / 8;
  enum { CAND = 64 };
  uint32_t hash[CAND];
  int count[CAND], where[CAND], plain[CAND], kinds = 0;
  for (int ty = 0; ty < THm; ty++)
    for (int tx = 0; tx < TWm; tx++) {
      int x = tx * 8 + 4, z = ty * 8 + 4;
      if (kind[ty * TWm + tx] != K_FLOOR || x < x0 || x > x1 || z < z0 || z > z1) continue;
      // flat, plain ground only
      uint32_t hsh = 2166136261u;
      bool flat = true;
      for (int y = 0; y < 8; y++)
        for (int xx = 0; xx < 8; xx++) {
          int i = (ty * 8 + y) * W + tx * 8 + xx;
          hsh = (hsh ^ (v->rgba[i] & 0xffffffu)) * 16777619u;
          if (v->rgba[i] >> 24 != HD2D_MAT_PLAIN || v->height[i] > 1) flat = false;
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
static void splice_bushes(Hd2dScene *v) {
  int W = v->w, TWm = W / 8;
  memset(v->foliage_rgba, 0, sizeof v->foliage_rgba[0] * (size_t)W * v->h);
  v->foliage_version++;
  if (!v->foliage) return;
  int src = plain_floor_tile(v, 0, 0, W, v->h);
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
    int stack[256], top = 0;
    for (int p = 0; p < 256; p++)
      if ((p / 16 == 0 || p / 16 == 15 || p % 16 == 0 || p % 16 == 15) && ground_c[p]) bare[p] = true, stack[top++] = p;
    while (top) {
      int p = stack[--top], x = p % 16, y = p / 16;
      const int nb[4] = {x > 0 ? p - 1 : -1, x < 15 ? p + 1 : -1, y > 0 ? p - 16 : -1, y < 15 ? p + 16 : -1};
      for (int k = 0; k < 4; k++)
        if (nb[k] >= 0 && ground_c[nb[k]] && !bare[nb[k]]) bare[nb[k]] = true, stack[top++] = nb[k];
    }
    for (int y = 0; y < 16; y++)
      for (int x = 0; x < 16; x++) {
        int i = (bz + y) * W + bx + x;
        v->foliage_rgba[i] = bare[y * 16 + x] ? 0 : (v->rgba[i] & 0xffffffu) | 0xff000000u;
        v->rgba[i] = ground[(y % 8) * 8 + x % 8] | (uint32_t)HD2D_MAT_PLAIN << 24;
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
static void splice_mounds(Hd2dScene *v) {
  int W = v->w, TWm = W / 8;
  uint64_t was = fnv(fnv(14695981039346656037ull, &v->mounds, sizeof v->mounds), v->mound_at, sizeof v->mound_at[0] * (size_t)v->mounds);
  was = fnv(was, v->mound_h, sizeof v->mound_h[0] * (size_t)v->mounds);
  v->mounds = 0;
  for (int bz = 0; bz + 16 <= v->h; bz += 16)
    for (int bx = 0; bx + 16 <= W; bx += 16) {
      if (v->mounds >= HD2D_FOLIAGE_MAX) break;
      bool floor = true;
      for (int q = 0; q < 4; q++) floor = floor && kind[(bz / 8 + q / 2) * TWm + bx / 8 + q % 2] == K_FLOOR;
      if (!floor || (cache.table && !block_mats(bx / 16, bz / 16, HD2D_TM_MOUND))) continue;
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
      if (count < 48 || count > 224 || ring > 30 || lum / count < 140) continue;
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

// The colours of every pixel, from live tile pictures and each screen's palettes.
static int lum8(uint32_t c) { return (int)(c & 255) * 3 + (int)((c >> 8) & 255) * 6 + (int)((c >> 16) & 255); }

static void build_colours(Hd2dScene *v, GB *gb, uint8_t lcdc, Hd2dColour colour) {
  int W = v->w, H = v->h, TWm = W / 8, THm = H / 8;
  static uint8_t px[2][256][64];
  for (int b = 0; b < 2; b++)
    for (int t = 0; t < 256; t++) tile_pixels(gb, lcdc, (uint8_t)t, b, px[b][t]);
  static const uint8_t mat[] = {[K_VOID] = HD2D_MAT_PLAIN, [K_FLOOR] = HD2D_MAT_PLAIN, [K_WALL] = HD2D_MAT_PLAIN,
                                [K_WATER] = HD2D_MAT_WATER, [K_LEAVES] = HD2D_MAT_LEAVES,
                                [K_BANK] = HD2D_MAT_PLAIN, [K_BUSH] = HD2D_MAT_LEAVES,
                                [K_SKY] = HD2D_MAT_SKY};
  long wood_sum[4] = {0, 0, 0, 0}, rung_sum[4] = {0, 0, 0, 0};
  for (int si = 0; si < 16; si++) {
    const Screen *s = &cache.s[si];
    int sx = si % 4, sy = si / 4;
    if (sx >= cache.sw || sy >= cache.sh) continue;
    uint32_t rgb[32];
    for (int i = 0; i < 32; i++) {
      uint8_t c[3];
      colour(s->pal[i], c);
      rgb[i] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16;
    }
    for (int ty = 0; ty < TH; ty++)
      for (int tx = 0; tx < TW; tx++) {
        int mx = sx * TW + tx, my = sy * TH + ty;
        if (mx >= TWm || my >= THm) continue;
        uint32_t m = (uint32_t)mat[kind[my * TWm + mx]] << 24;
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
          // a ladder (drawn in 3D: Hd2dScene.lbox): its rails the wood of every ladder on the map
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
            if (bx < 0 || tile_key(bx, my) < 0 || ladder_tile(bx, my) || tile_mat(bx, my) == HD2D_TM_CLOUD) {
              bx = mx + d;
              if (bx >= TWm || tile_key(bx, my) < 0 || ladder_tile(bx, my) || tile_mat(bx, my) == HD2D_TM_CLOUD) continue;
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
        if (cache.table && tile_mat(mx, my) == HD2D_TM_CLOUD) {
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
            if (tile_mat(bx, by) == HD2D_TM_SKY) m = (uint32_t)HD2D_MAT_SKY << 24;
          }
        }
        char rl = v->oblique ? role_at(mx, my) : 0;
        if (m == (uint32_t)HD2D_MAT_PLAIN << 24 && rl && strchr("ghkdl", rl)) m = (uint32_t)HD2D_MAT_DECK << 24;
        // (a lip tile the game walks on is planks, all of it: lit as the deck, round 12)
        if (m == (uint32_t)HD2D_MAT_DECK << 24 && rl == 'k' && kind[my * TWm + mx] == K_FLOOR) m = (uint32_t)HD2D_MAT_DECK_LIT << 24;
        for (int y = 0; y < 8; y++)
          for (int x = 0; x < 8; x++) {
            uint32_t c = pal[p[y * 8 + x]], mm = m;
            // (an oblique map's leaves are only their green: the bark the game drew between the
            // crown's lowest tufts is bark, lit as the wall under it; 12-19, a bright orange strip
            // ending in a straight line at the tile's edge)
            if (v->oblique && m == (uint32_t)HD2D_MAT_LEAVES << 24 && (c & 255) > ((c >> 8) & 255)) mm = (uint32_t)HD2D_MAT_PLAIN << 24;
            v->rgba[(my * 8 + y) * W + mx * 8 + x] = c | (misty ? (uint32_t)(HD2D_MAT_MIST + mist[y * 8 + x]) << 24 : mm);
          }
      }
  }
  // a lip tile the game walks on is lit as the deck down to its planks' scalloped edge (each column's
  // lowest light pixel in the run of lip tiles, and the dark one under it); the bark under that, still
  // in the lip's tiles, is bark (12-19: lit as the deck it was a bright orange smear under the tab)
  if (v->oblique)
    for (int x = 0; x < W; x++)
      for (int r = 0; r < H;) {
        if ((v->rgba[r * W + x] >> 24) != HD2D_MAT_DECK_LIT) { r++; continue; }
        int e = r, last = -1;
        while (e < H && (v->rgba[e * W + x] >> 24) == HD2D_MAT_DECK_LIT) {
          if (lum8(v->rgba[e * W + x] & 0xffffffu) >= 2200) last = e;
          e++;
        }
        for (int q = last + 2 > r ? last + 2 : r; q < e; q++) v->rgba[q * W + x] = (v->rgba[q * W + x] & 0xffffffu) | (uint32_t)HD2D_MAT_DECK << 24;
        r = e;
      }
  // the mist's amounts softened here, once, over 9 x 9 pixels (the shader reads one): its dithered
  // rows sampled every other pixel in the shader made combs along a puff's edge (round 12)
  if (v->oblique) {
    static uint8_t raw[HD2D_MAX_W * HD2D_MAX_H];
    static uint16_t col[HD2D_MAX_W * HD2D_MAX_H];
    for (int i = 0; i < W * H; i++) {
      int a = (int)(v->rgba[i] >> 24) - HD2D_MAT_MIST;
      raw[i] = a >= 0 && a < 16 ? (uint8_t)a : 0;
    }
    for (int x = 0; x < W; x++)
      for (int r = 0; r < H; r++) {
        int sum = 0;
        for (int d = -4; d <= 4; d++) if (r + d >= 0 && r + d < H) sum += raw[(r + d) * W + x];
        col[r * W + x] = (uint16_t)sum;
      }
    for (int i = 0; i < W * H; i++) {
      int a = (int)(v->rgba[i] >> 24) - HD2D_MAT_MIST, x = i % W, sum = 0;
      if (a < 0 || a >= 16) continue;
      for (int d = -4; d <= 4; d++) if (x + d >= 0 && x + d < W) sum += col[i + d];
      int m = (sum + 40) / 81;
      v->rgba[i] = (v->rgba[i] & 0xffffff) | (uint32_t)(HD2D_MAT_MIST + (m > 15 ? 15 : m)) << 24;
    }
  }
  if (getenv("DWM_OBL_TRACE")) fprintf(stderr, "ladder wood: %ld pixels, %d boxes\n", wood_sum[3], v->lboxes);
  if (wood_sum[3]) {
    for (int b = 0; b < v->lboxes; b++) {
      const long *ws = HD2D_LBOX_RUNG(&v->lbox[b]) && rung_sum[3] ? rung_sum : wood_sum;
      // wood: the game's ladder is pale grey and cream, read as warm timber (rails darker than rungs)
      float k = HD2D_LBOX_RUNG(&v->lbox[b]) ? 0.92f : 0.5f;
      uint32_t r = (uint32_t)(ws[0] / ws[3] * k), g = (uint32_t)(ws[1] / ws[3] * 0.78f * k), bl = (uint32_t)(ws[2] / ws[3] * 0.5f * k);
      v->lbox[b].rgb = (r > 255 ? 255 : r) << 16 | g << 8 | bl;
    }
    v->props_version++;   // the ladders' colours are in the props' vertices
  }
  (void)H;
  // the clouds: each run of cloud tiles (touching, corners too) as its box
  v->clouds = 0;
  if (cache.table) {
    static uint8_t seen[(HD2D_MAX_W / 8) * (HD2D_MAX_H / 8)];
    static int st[(HD2D_MAX_W / 8) * (HD2D_MAX_H / 8)];
    memset(seen, 0, sizeof seen);
    for (int t0 = 0; t0 < TWm * THm && v->clouds < 64; t0++) {
      if (seen[t0] || tile_mat(t0 % TWm, t0 / TWm) != HD2D_TM_CLOUD || role_at(t0 % TWm, t0 / TWm) == 'm') continue;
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
            if (!seen[n] && tile_mat(nx, ny) == HD2D_TM_CLOUD && role_at(nx, ny) != 'm') seen[n] = 1, st[sp++] = n;
          }
      }
      v->cloud[v->clouds].x0 = (int16_t)x0, v->cloud[v->clouds].z0 = (int16_t)z0;
      v->cloud[v->clouds].x1 = (int16_t)x1, v->cloud[v->clouds].z1 = (int16_t)z1;
      v->clouds++;
    }
  }
  // open sky: its commonest colour is the colour past the map's edges
  v->has_sky = false;
  {
    enum { N = 8 };
    uint32_t col[N];
    int cnt[N], nc = 0;
    for (int i = 0; i < W * H; i++)
      if (v->rgba[i] >> 24 == HD2D_MAT_SKY) {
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
      for (int k = 0; k < 3; k++) v->sky[k] = (col[best] >> (8 * k) & 0xff) / 255.0f;
    }
  }
  splice_bushes(v);
  splice_mounds(v);
  // furniture fronts (build_heights): the row's picture becomes the face (in foliage_rgba, solid),
  // the ground there the ground in front of it
  for (int f = 0; f < v->fronts; f++)
    for (int y = v->front[f].z; y < v->front[f].z + 16 && y + 16 < v->h; y++)
      for (int x = v->front[f].x0; x < v->front[f].x1; x++) {
        int i = y * W + x;
        // alpha 254: solid, and not a bush's leaves (those are 255: the sprite shader looks)
        v->foliage_rgba[i] = (v->rgba[i] & 0xffffffu) | 0xfe000000u;
        v->rgba[i] = v->rgba[i + 16 * W];
      }
  // standing furniture (shape_heights): the picture becomes the front (foliage_rgba, solid as the
  // fronts), the box's top its top two rows (its rim), the ground behind it the ground in front
  for (int f = 0; f < v->stands; f++) {
    int z = v->stand[f].z, h = v->stand[f].h, ph = v->stand[f].inset;
    if (ph) {
      // a picture in a wall: it goes on the front, the wall's top gets the row above it
      for (int x = v->stand[f].x0; x < v->stand[f].x1; x++) {
        int lid = inset_lid(x / 8, z, ph);
        for (int y = z - ph; y < z; y++) v->foliage_rgba[y * W + x] = (v->rgba[y * W + x] & 0xffffffu) | 0xfe000000u;
        for (int y = z - ph; y < z; y++)
          v->rgba[y * W + x] = z - ph >= 8 ? v->rgba[(z - ph - 8 + (y - (z - ph)) % 8) * W + x] : v->rgba[y * W + lid * 8 + x % 8];
      }
      continue;
    }
    if (z + 8 > v->h) continue;
    for (int x = v->stand[f].x0; x < v->stand[f].x1; x++) {
      for (int y = z - h; y < z; y++) v->foliage_rgba[y * W + x] = (v->rgba[y * W + x] & 0xffffffu) | 0xfe000000u;
      for (int y = z - h; y < z; y++) {
        int i = y * W + x;
        // (a lid row that is the picture's dark outline or seam takes the nearest light one of the
        // top rows: half of 5a's chests' lids and 36's slot machines' were black, rounds 11-12)
        int top = v->stand[f].top;
        if (y >= z - 8) {
          int r0 = z - h, src = r0 + (y - (z - 8)) * top / 8;
          // (nor the room's colour round it: 36's slot machines' lids took the carpet's orange from
          // round their outline and stood as empty frames)
          uint32_t bk = z - h > 0 && tile_mat(x / 8, (z - h - 1) / 8) != HD2D_TM_STAND ? v->rgba[(z - h - 1) * W + x] & 0xffffffu : 0x1000000u, fr = z < v->h && tile_mat(x / 8, z / 8) != HD2D_TM_STAND ? v->rgba[z * W + x] & 0xffffffu : 0x1000000u;
#define DARK_PX(p) (((((p) & 0xff) < 0x50) && ((((p) >> 8) & 0xff) < 0x50) && ((((p) >> 16) & 0xff) < 0x50)) || ((p) & 0xffffffu) == bk || ((p) & 0xffffffu) == fr)
          if (DARK_PX(v->foliage_rgba[src * W + x]))
            for (int d = 1; d <= top + 1; d++) {
              if (src - d >= r0 && !DARK_PX(v->foliage_rgba[(src - d) * W + x])) { src -= d; break; }
              if (src + d < r0 + top + 2 && src + d < z && !DARK_PX(v->foliage_rgba[(src + d) * W + x])) { src += d; break; }
            }
#undef DARK_PX
          v->rgba[i] = (v->foliage_rgba[src * W + x] & 0xffffffu) | (uint32_t)HD2D_MAT_PLAIN << 24;
        }
        else v->rgba[i] = v->rgba[(z + (y - (z - h)) % 8) * W + x];
      }
    }
  }
  // cards (shape_heights): the picture goes to foliage_rgba (solid as the fronts), clear where the
  // room shows round the thing: from the card's edge, the colours of the tiles beside it and above
  // it; the ground there becomes the ground beside it
  for (int k = 0; k < v->cards; k++) {
    int x0 = v->card[k].x0, x1 = v->card[k].x1, z = v->card[k].z, h = v->card[k].h, cw = x1 - x0;
    int nx = v->card[k].side;
    if (nx == -1) continue;
    enum { NC = 48 };
    uint32_t bg[NC];
    int nbg = 0;
    // (the two pixels beside it on both sides, not other cards: a brazier by the carpet's border
    // has the wall's bricks round it. Not what is over it: a pillar's foot over a brazier, or a
    // throne's corner, is another thing (12-18: their black and orange took the bowl and the
    // flame), and the floor over a door across a passage is the colour of the door's frame. A
    // thing walled in by cards (a bank of flower pots) looks further, a tile round it)
    for (int ring = 2; ring <= 8 && nbg == 0; ring += 6)
      for (int y = z - h - ring < 0 ? 0 : z - h - ring; y < z; y++)
        for (int x = x0 - ring; x < x1 + ring; x++) {
          bool side = x < x0 || x >= x1, over = y < z - h;
          if (x < 0 || x >= W || (over && ring == 2) || (!side && !over)) continue;
          if (tile_mat(x / 8, y / 8) == HD2D_TM_CARD) continue;
          uint32_t c = v->rgba[y * W + x] & 0xffffffu;
          if (!colour_in(c, bg, nbg) && nbg < NC) bg[nbg++] = c;
        }
    static uint8_t bare[HD2D_MAX_W * 64];
    // (by pattern when one reference, the picture at its side or in front of it, explains two in
    // five of its edge's pixels: the floor goes on behind it; else by the colours round it: a
    // brazier on a floor laid by hand, or bricks of another pattern by the room's edge)
    int edge = 0;
    const int rdx[6] = {0}, rdy[6] = {0};   // (card_ref's references are by number)
    int score[6] = {0}, order[6] = {0, 1, 2, 3, 4, 5};
    for (int p = 0; p < cw * h; p++)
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
    for (int p = 0; p < cw * h; p++)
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
    for (int p = 0; p < cw * h; p++)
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
    static uint8_t cut[7][HD2D_MAX_W * 64];
    card_under(v, x0, x1, z, h);
    int pattern = -1, pieces = 0, kept = 0, by_colour = 0, best = 0;
    for (int mode = 0; mode < 6; mode++) {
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
    card_outline(v, x0, x1, z, h, cut[6]);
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
    static uint8_t glow[HD2D_MAX_W * 64];
    memset(glow, 0, (size_t)cw * h);
    if (masked) {
      for (int p = 0; p < cw * h; p++) {
        int x = x0 + p % cw, y = z - h + p / cw;
        const Screen *sc = &cache.s[(y / 8 / TH) * 4 + x / 8 / TW];
        int at = sc->attr[(y / 8) % TH][(x / 8) % TW], mx = at & 0x20 ? 7 - x % 8 : x % 8, my = at & 0x40 ? 7 - y % 8 : y % 8;
        bare[p] = !((cache.cmask[tile_key(x / 8, y / 8)][my] >> (7 - mx)) & 1);
        glow[p] = (cache.cglow[tile_key(x / 8, y / 8)][my] >> (7 - mx)) & 1;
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
    int pf = -2;
    for (int y = z - h; y < z; y++)
      for (int x = x0; x < x1; x++) {
        int i = y * W + x;
        // (a flame glows: alpha 0xfc, hd2d_gl.c draws it bright whatever the light)
        v->foliage_rgba[i] = bare[(y - (z - h)) * cw + x - x0] ? 0 : (v->rgba[i] & 0xffffffu) | (glow[(y - (z - h)) * cw + x - x0] ? 0xfc000000u : 0xfe000000u);
        // (against a wall: the wall come forward, its own picture h rows up; its last row drawn down
        // the box made brown planks behind 4d's braziers, 12-19)
        // (the ground the game draws round the thing, each tile's own (card_under), where one is
        // found: the picture beside it was another card's, or a carpet's border; 12-19)
        int t = ((y - (z - h)) / 8) * (cw / 8) + (x - x0) / 8, ux = under_at[t][0], uy = under_at[t][1];
        bool junk = v->room && ux >= 0 && (tile_mat(ux / 8, uy / 8) != HD2D_TM_NONE || kind[(uy / 8) * (W / 8) + ux / 8] != K_FLOOR);
        int sx = nx == CARD_FRONT ? x : nx + (x - x0) % 8, sy = nx == CARD_FRONT ? z + (y - (z - h)) % 8 : y;
        bool side_ok = sy < v->h && tile_mat(sx / 8, sy / 8) == HD2D_TM_NONE && kind[(sy / 8) * (W / 8) + sx / 8] == K_FLOOR;
        if (junk && !side_ok && pf == -2) pf = plain_floor_tile(v, x0 - 48, z - h - 48, x1 + 48, z + 48);
        v->rgba[i] = card_back(v, k, x) && y < z - 1 ? v->rgba[(y - h >= 0 ? y - h : z - h - 1) * W + x]
                   : ux >= 0 && !junk ? (v->rgba[(uy + y % 8) * W + ux + x % 8] & 0xffffffu) | (v->rgba[i] & 0xff000000u)
                   : junk && !side_ok && pf >= 0 ? (v->rgba[((pf / (W / 8)) * 8 + y % 8) * W + (pf % (W / 8)) * 8 + x % 8] & 0xffffffu) | (uint32_t)HD2D_MAT_PLAIN << 24
                   : nx == CARD_FRONT ? v->rgba[(z + (y - (z - h)) % 8) * W + x] : v->rgba[y * W + nx + (x - x0) % 8];
      }
  }
  if (v->cards) v->foliage_version++;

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
        v->foliage_rgba[i] = model_cut[i] ? 0 : (v->rgba[i] & 0xffffffu) | 0xfe000000u;
      }
    if (!hd2d_props[v->prop[k].id].pave) continue;
    // the ground in front, unless that is not floor (another post of a fence, the island's edge):
    // then the plainest floor near it
    bool front = y1 + 8 <= v->h;
    for (int x = x0; x < x1 && front; x += 8) front = kind[(y1 / 8) * (W / 8) + x / 8] == K_FLOOR;
    int pt = front ? -1 : plain_floor_tile(v, x0 - 48, y0 - 48, x1 + 48, y1 + 48);
    if (front)
      for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) v->rgba[y * W + x] = v->rgba[(y1 + (y - y0) % 8) * W + x];
    else if (pt >= 0)
      for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) v->rgba[y * W + x] = (v->rgba[((pt / (W / 8)) * 8 + (y - y0) % 8) * W + (pt % (W / 8)) * 8 + (x - x0) % 8] & 0xffffffu) | (uint32_t)HD2D_MAT_PLAIN << 24;
  }
  // a room's walls (upright_walls): the front's rows in foliage_rgba where the picture has them,
  // over the foot (hd2d_gl.c draws it as standing furniture: row z - y), the lid the rest n rows
  // back (the rows under the foot were tried first: a card or stand there showed on the wall's
  // front too, 1f's crate twice, round 8)
  for (int u = 0; u < uprights; u++) {
    int x = upright[u].x, a = upright[u].a, b = upright[u].b, n = upright[u].n;
    uint32_t col[HD2D_MAX_H];
    for (int r = a; r < b; r++) col[r] = v->rgba[(r >= upright[u].b0 && upright[u].donor >= 0 && (tile_mat(x / 8, r / 8) == HD2D_TM_CARD || tile_mat(x / 8, r / 8) == HD2D_TM_STAND) ? r * W + upright[u].donor : r * W + x)];
    if (v->step[(b - 1) * W + x] == 4)
      for (int r = b - 16; r < b; r++) v->foliage_rgba[(r - 16) * W + x] = (col[r] & 0xffffffu) | 0xfe000000u;
    else
      for (int r = a; r < b; r++)
        if (r < upright[u].b0 || !(v->foliage_rgba[r * W + x] >> 24)) v->foliage_rgba[r * W + x] = (col[r] & 0xffffffu) | 0xfe000000u;
    int cap = b - n - a < 8 ? b - n - a : 8;
    for (int r = a; r < b; r++) v->rgba[r * W + x] = col[r - n >= a ? r - n : cap > 0 ? a + (r - a) % cap : a];
    // (stood forward: the ground behind it, its last tile row again, where its top rows were)
    // (from the nearest column whose tile there is plain floor: 03's stairs, just above a parapet,
    // were repeated twice down the floor, round 9)
    if (upright[u].fwd) {
      int xs = x;
      for (int d = 0; d <= 64 && a >= 8; d = d > 0 ? -d : 8 - d) {
        int c = x + d;
        if (c >= 0 && c < W && tile_mat(c / 8, (a - 1) / 8) == HD2D_TM_NONE && kind[((a - 1) / 8) * (W / 8) + c / 8] == K_FLOOR) { xs = c; break; }
      }
      for (int r = a; r < a + n; r++) v->rgba[r * W + x] = v->rgba[(a >= 8 ? a - 8 + (r - a) % 8 : (r - a) % a) * W + xs];
    }
  }
  if (uprights) v->foliage_version++;
  v->colours_version++;
  // DWM_HD2D_RGBA_DUMP=FILE: w, h (16 bits), the ground's picture and foliage_rgba (32 bits a pixel)
  const char *cdump = getenv("DWM_HD2D_RGBA_DUMP");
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
// vram, pal: another screen's people (hd2d/world.h) are drawn with that screen's sprite tiles and
// palettes; NULL: the machine's own
typedef struct { int sx, sy, h; uint8_t tile, attr; float fx, fy; int list, member; const uint8_t *vram[2]; const uint16_t *pal; } RawSprite;

static int find_root(int *p, int a) {
  while (p[a] != a) a = p[a] = p[p[a]];
  return a;
}

static bool ui_at(const Hd2dScene *v, int x, int y) {
  if (x < 0 || y < 0 || x >= 160 || y >= 144) return false;
  return v->ui_mask[y * 160 + x] != 0;
}

// A list of sprites in OAM's format and the view they were placed in. `screen`: it is what the
// screen shows (the status bar's and a window's sprites are left out).
// member: which figure each piece belongs to, when that is known (the party); else NULL and the
// pieces are grouped by where they are
typedef struct { const uint8_t *oam; int count, cam_x, cam_y; bool screen; const float *fx, *fy; const int8_t *member; } SpriteList;

static void build_sprites(Hd2dScene *v, GB *gb, uint8_t lcdc, const SpriteList *lists, int nlists, Hd2dColour colour) {
  v->sprites = 0;
  memset(v->atlas, 0, sizeof v->atlas);
  // sprites are switched off mid-frame for the status bar, so LCDC after the frame says off
  int h = (lcdc & 0x04) ? 16 : 8;
  static RawSprite raw[HD2D_SPRITES_MAX];
  int n = 0;
  for (int l = 0; l < nlists; l++)
    for (int i = 0; i < lists[l].count && n < HD2D_SPRITES_MAX; i++) {
      const uint8_t *e = &lists[l].oam[i * 4];
      if (e[0] == 0 || e[0] >= 160 || e[1] == 0 || e[1] >= 168) continue;
      int sx = e[1] - 8, sy = e[0] - 16;
      if (lists[l].screen) {
        if (sy >= SCREEN_H) continue;                          // the status bar's
        if (ui_at(v, sx + 4, sy + h / 2)) continue;            // a window's (a cursor)
      }
      raw[n++] = (RawSprite){lists[l].cam_x + sx, lists[l].cam_y + sy, h, e[2], e[3],
                             lists[l].fx ? lists[l].fx[i] : 0, lists[l].fy ? lists[l].fy[i] : 0, l,
                             lists[l].member ? lists[l].member[i] : -1, {NULL, NULL}, NULL};
    }
  // the other screens' people, each screen's in its own list after the game's
  const WorldGhost *wg;
  int ng = world_current(gb) ? world_ghosts(&wg) : 0;
  for (int k = 0; k < ng; k++)
    for (int i = 0; i < wg[k].n && n < HD2D_SPRITES_MAX; i++) {
      const WorldSprite *e = &wg[k].spr[i];
      raw[n++] = (RawSprite){e->x, e->y, wg[k].tall ? 16 : 8, e->tile, e->attr, 0, 0, 2 + k, -1,
                             {wg[k].vram[0], wg[k].vram[1]}, wg[k].ob_pal};
    }
  // A figure's sprites follow each other in OAM and fit in about 16 x 16 (the player, a follower,
  // a person). The party's are known by member (fraction_of). Anyone else's: each sprite joins the
  // figure before it when it touches it and the figure stays that small, otherwise it starts the
  // next (people walking in a line touch too, so touching alone would stack them into one tower).
  static int parent[HD2D_SPRITES_MAX], foot[HD2D_SPRITES_MAX];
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
  // the figures' order in their list: the first in OAM on top where they overlap (a follower
  // walking through the player, the party a little closer than 16 pixels walking sideways). The
  // depth from the feet alone swaps with their fractions of a pixel from frame to frame: flicker.
  static int later[HD2D_SPRITES_MAX];
  for (int i = 0; i < n; i++) {
    later[i] = 0;
    if (parent[i] != i) continue;
    for (int j = i + 1; j < n; j++) later[i] += parent[j] == j && raw[j].list == raw[i].list;
  }
  static int left[HD2D_SPRITES_MAX], right[HD2D_SPRITES_MAX], leaf[HD2D_SPRITES_MAX], water_z[HD2D_SPRITES_MAX];
  for (int i = 0; i < n; i++) foot[i] = -10000, left[i] = 1 << 20, right[i] = -(1 << 20);
  for (int i = 0; i < n; i++) {
    int r = find_root(parent, i), f = raw[i].sy + raw[i].h;
    if (f > foot[r]) foot[r] = f;
    if (raw[i].sx < left[r]) left[r] = raw[i].sx;
    if (raw[i].sx + 8 > right[r]) right[r] = raw[i].sx + 8;
  }
  // the bush or mound each figure stands in: the block under the middle of its feet
  // (Hd2dSprite.leaf_x; a mound is HD2D_FOLIAGE_MAX + its number)
  for (int i = 0; i < n; i++) {
    leaf[i] = -1;
    if (parent[i] != i || foot[i] <= 0) continue;
    int bx = ((left[i] + right[i]) / 2) & ~15, bz = (foot[i] - 1) & ~15;
    for (int b = 0; b < v->foliage && leaf[i] < 0; b++)
      if (v->foliage_at[b].x == bx && v->foliage_at[b].z == bz) leaf[i] = b;
    for (int b = 0; b < v->mounds && leaf[i] < 0; b++)
      if (v->mound_at[b].x == bx && v->mound_at[b].z == bz) leaf[i] = HD2D_FOLIAGE_MAX + b;
  }
  // the water in front of each figure (the first row of it within REFL_REACH of its feet, under its
  // middle or either side of it: at a bank's edge, not a tile back), where its reflection starts
  enum { REFL_REACH = 16 };
  for (int i = 0; i < n; i++) {
    water_z[i] = -1;
    if (parent[i] != i || foot[i] <= 0) continue;
    int mid = (left[i] + right[i]) / 2;
    for (int z = foot[i]; z < foot[i] + REFL_REACH && z < v->h && water_z[i] < 0; z++)
      for (int dx = -3; dx <= 3; dx += 3) {
        int x = mid + dx;
        if (x >= 0 && x < v->w && v->rgba[z * v->w + x] >> 24 == HD2D_MAT_WATER) { water_z[i] = z; break; }
      }
  }
  // a figure on a prop (a throne's seat) stands on its top (prop_tops), under the middle of its feet
  static int rise[HD2D_SPRITES_MAX];
  for (int i = 0; i < n; i++) {
    rise[i] = 0;
    if (parent[i] != i || foot[i] <= 0 || !v->props) continue;
    int x = (left[i] + right[i]) / 2, z = foot[i] - 3;
    if (x < 0 || z < 0 || x >= v->w || z >= v->h) continue;
    for (int k = 0; k < v->props; k++)
      if (x >= v->prop[k].x - 8 && x < v->prop[k].x + v->prop[k].w + 8 && z >= v->prop[k].z - 8 && z < v->prop[k].z + v->prop[k].h + 8) {
        rise[i] = prop_top[z * v->w + x];
        break;
      }
  }
  // A figure that is exactly a 16 x 16 block of tiles of material flat (a warp's swirl: the game
  // spins the floor's swirl by drawing other frames of it over it) lies on that block, 1 + the
  // ground's height; 0 stands up. The party never does (they walk onto the swirl).
  static int lies[HD2D_SPRITES_MAX], top_of[HD2D_SPRITES_MAX];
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
    if (block_mats(x0 / 16, y0 / 16, HD2D_TM_FLAT) == 4) lies[i] = 1 + v->height[(y0 + 8) * v->w + x0 + 8];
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
        v->atlas[(cell_y + y) * HD2D_ATLAS_W + cell_x + x] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | 0xffu << 24;
      }
    }
    int f = foot[find_root(parent, i)];
    Hd2dSprite *o = &v->sprite[v->sprites++];
    o->rise = 0;
    o->x = (float)r->sx + r->fx;
    o->z = (float)(f - 3) + r->fy;                        // a little inside the block it stands on
    o->lift = (float)(f - (r->sy + r->h) + rise[find_root(parent, i)]);
    if (v->oblique) {
      // on its ledge: lifted by its ground's height, and as far on (the picture row is z - y)
      int up = hd2d_lift_at(v, (float)(left[find_root(parent, i)] + right[find_root(parent, i)]) / 2, (float)f - 1);
      o->z += (float)up, o->rise = (float)up;
      if (getenv("DWM_OBL_TRACE")) {
        int cx = (left[find_root(parent, i)] + right[find_root(parent, i)]) / 2, zz = (int)o->z;
        fprintf(stderr, "spr x %.0f foot %d up %d z %.1f lift %.1f h@(%d,%d)=%d h@z+3=%d\n", o->x, f, up, o->z, o->lift, cx, zz,
                zz >= 0 && zz < v->h ? v->height[zz * v->w + cx] : -999, zz + 3 < v->h ? v->height[(zz + 3) * v->w + cx] : -999);
      }
    }
    o->w = 8;
    o->h = (float)r->h;
    o->u0 = cell_x / (float)HD2D_ATLAS_W;
    o->v0 = cell_y / (float)HD2D_ATLAS_H;
    o->u1 = (cell_x + 8) / (float)HD2D_ATLAS_W;
    o->v1 = (cell_y + r->h) / (float)HD2D_ATLAS_H;
    o->flash = 0, o->alpha = 1;
    int k = later[find_root(parent, i)];
    // never nearer than its whole-pixel feet: a figure in a bush stays behind its leaves (the bush's
    // card stands where the feet of one in that block are)
    o->depth_z = (float)(f - 3) - o->z - 0.05f - 0.1f * (float)(3 - (k > 3 ? 3 : k));
    // in a room, a figure whose feet are in something standing (a throne's seat: not floor) is in
    // front of it, as high as its picture puts it: behind the throne's card or wall it showed as a
    // see-through smudge (1b, 47, 49; round 14). Figures on the floor behind a pillar stay behind it
    if (v->room && !v->oblique) {
      int cx = (left[find_root(parent, i)] + right[find_root(parent, i)]) / 2, fz = f - 1, to = -1;
      if (getenv("DWM_FIG_TRACE") && cx >= 0 && cx < v->w && fz >= 0 && fz < v->h)
        fprintf(stderr, "fig x %d foot %d kind %d mat %d\n", cx, f, kind[(fz / 8) * (v->w / 8) + cx / 8], tile_mat(cx / 8, fz / 8));
      if (cx >= 0 && cx < v->w && fz >= 0 && fz < v->h &&
          (kind[(fz / 8) * (v->w / 8) + cx / 8] == K_WALL || tile_mat(cx / 8, fz / 8) == HD2D_TM_CARD)) {
        for (int k = 0; k < v->cards; k++)
          if (cx >= v->card[k].x0 && cx < v->card[k].x1 && fz >= v->card[k].z - v->card[k].h && fz < v->card[k].z && v->card[k].z > to)
            to = v->card[k].z;
        for (int u = 0; u < uprights; u++)
          if (upright[u].x == cx && fz >= upright[u].a && fz < upright[u].b && upright[u].b > to) to = upright[u].b;
      }
      if (to > f) {
        float d = (float)to + 1 - o->z;   // just in front of it
        o->z += d, o->lift += d;
      }
    }
    // a bush covers the legs (6 pixels, from its picture's bottom row); a mound the feet (3, from
    // the middle of its blob, the dirt rather than its outline)
    int b = leaf[find_root(parent, i)];
    o->leaf_x = o->leaf_z = -1;
    if (b >= 0 && b < HD2D_FOLIAGE_MAX) {
      o->leaf_x = v->foliage_at[b].x, o->leaf_z = v->foliage_at[b].z;
      o->leaf_h = 6, o->leaf_row = o->leaf_z + 15;
    } else if (b >= HD2D_FOLIAGE_MAX) {
      o->leaf_x = v->mound_at[b - HD2D_FOLIAGE_MAX].x, o->leaf_z = v->mound_at[b - HD2D_FOLIAGE_MAX].z;
      o->leaf_h = 3, o->leaf_row = o->leaf_z + 11;
    }
    int wz = water_z[find_root(parent, i)];
    o->refl_dz = wz >= 0 ? fmaxf(wz - o->z, 0.01f) : 0;
    o->flat = 0;
    if (lies[find_root(parent, i)]) {
      // lying on its block, the picture as the game draws it (no reflection, no leaves)
      o->x = (float)r->sx, o->z = (float)(r->sy + r->h), o->lift = 0;
      o->depth_z = 0, o->leaf_x = o->leaf_z = -1, o->refl_dz = 0;
      o->flat = (float)lies[find_root(parent, i)];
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
static uint16_t flat_index[HD2D_MAX_W * HD2D_MAX_H];

// each screen's 32 colours as the screen shows them now
static void flat_tables(GB *gb, Hd2dColour colour, uint32_t rgb[16][32]) {
  uint16_t want[32];
  for (int i = 0; i < 32; i++) want[i] = (uint16_t)rd16(gb, (uint16_t)(W_BG_PALS + i * 2));
  float f = fade_amount(gb->bg_pal, want);
  memcpy(flat_built_hw, gb->bg_pal, 64);
  for (int si = 0; si < 16; si++)
    for (int i = 0; i < 32; i++) {
      uint8_t c[3];
      colour(shown_colour(cache.s[si].pal[i], i, gb->bg_pal, want, f), c);
      rgb[si][i] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | 0xffu << 24;
    }
}

// The palette registers changed (a fade, a flash) and the tiles can't be read again (a message's
// font is over them): the same pixels in the new colours.
static void flat_recolour(Hd2dScene *v, GB *gb, Hd2dColour colour) {
  static uint32_t rgb[16][32];
  flat_tables(gb, colour, rgb);
  for (int i = 0; i < v->w * v->h; i++) {
    uint16_t k = flat_index[i];
    v->rgba[i] = k == 0xffff ? 0xff000000u : rgb[k >> 5][k & 31];
  }
  v->colours_version++;
}

// the map's own colours, every screen, and per pixel whether it is colour 0 and over sprites
static void build_flat_colours(Hd2dScene *v, GB *gb, uint8_t lcdc, Hd2dColour colour) {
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
  v->colours_version++;
}

// one sprite into the flat atlas: its picture from tiles (4 KB of sprite tiles a bank, $8000 up)
// and object palettes (the game's buffer)
static void flat_sprite(Hd2dScene *v, float x, float y, int h, uint8_t tile, uint8_t attr, int member,
                        const uint8_t *vram0, const uint8_t *vram1, const uint16_t *ob_pal, Hd2dColour colour) {
  if (v->flat_sprites >= HD2D_FLAT_SPRITES_MAX) return;
  int k = v->flat_sprites, cx = (k % 32) * 8, cy = (k / 32) * 16;
  if (h == 16) tile &= 0xfe;
  const uint8_t *td = ((attr & 8) ? vram1 : vram0) + tile * 16;
  for (int yy = 0; yy < 16; yy++)
    for (int xx = 0; xx < 8; xx++) v->flat_atlas[(cy + yy) * HD2D_FLAT_ATLAS_W + cx + xx] = 0;
  for (int yy = 0; yy < h; yy++) {
    int row = (attr & 0x40) ? h - 1 - yy : yy;
    for (int xx = 0; xx < 8; xx++) {
      int bit = (attr & 0x20) ? xx : 7 - xx, ci = (((td[row * 2 + 1] >> bit) & 1) << 1) | ((td[row * 2] >> bit) & 1);
      if (!ci) continue;
      uint8_t c[3];
      colour(ob_pal[(attr & 7) * 4 + ci], c);
      v->flat_atlas[(cy + yy) * HD2D_FLAT_ATLAS_W + cx + xx] = c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | 0xffu << 24;
    }
  }
  v->flat_sprite[v->flat_sprites++] = (Hd2dFlatSprite){x, y, (uint8_t)h, (uint8_t)((attr & 0x80) != 0), (int8_t)member,
                                                       (uint16_t)cx, (uint16_t)cy};
}

// The figures, drawn in order with the last on top (OAM's first sprite is on top: each list goes
// in backwards): the ghost screens' people, then the field's own lists.
static void build_flat_sprites(Hd2dScene *v, GB *gb, uint8_t lcdc, const SpriteList *lists, int nlists, Hd2dColour colour) {
  v->flat_sprites = 0;
  int h = (lcdc & 0x04) ? 16 : 8;
  const WorldGhost *g;
  int ng = world_current(gb) ? world_ghosts(&g) : 0;
  // the object palettes as the screen shows them now (shown_colour)
  uint16_t want[32], pal[32];
  for (int i = 0; i < 32; i++) want[i] = (uint16_t)rd16(gb, (uint16_t)(W_OB_PALS + i * 2));
  float f = fade_amount(gb->ob_pal, want);
  for (int i = 0; i < 32; i++) pal[i] = (uint16_t)(gb->ob_pal[i * 2] | gb->ob_pal[i * 2 + 1] << 8);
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
int hd2d_ui_style = 1;
int hd2d_ui_light = 0;     // the letters light (dark panels), else in the game's own colours (its cream ones)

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
static void ui_windows(Hd2dScene *v, const uint8_t *tile, const bool *ui, bool *inwin) {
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

static void ui_remember(const Hd2dScene *v, const uint8_t *tile, const uint8_t *attr, uint8_t *have, uint8_t *btile, uint8_t *battr) {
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
static void ui_pieces(Hd2dScene *v, const uint8_t *tile, const bool *ui, bool *inwin) {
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

static void style_ui(Hd2dScene *v, GB *gb, uint8_t lcdc, Hd2dColour colour) {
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
      if (!hd2d_ui_light && edge[cy][cx] && paper >= 0) {   // a number set into an edge: on paper
        colour(bg, o);
        o[3] = 255;
        continue;
      }
      if ((bg & 0x7fff) == paper || (paper < 0 && ci == 0)) continue;   // the paper: clear
      if (hd2d_ui_light && (inwin[cy][cx] || text[cy][cx])) {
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
    if (((bg & 0x7fff) == paper || (paper < 0 && ci == 0)) && (below[cy][cx] < 2 || hd2d_ui_light)) continue;
    uint8_t *o = &v->ui_below[i * 4];
    colour(bg, o);
    if (hd2d_ui_light) {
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
static void ui_page(Hd2dScene *v, GB *gb, const uint8_t *map, uint8_t scx, uint8_t scy, uint8_t hsx, uint8_t hsy) {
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

// The window layer (the status bar), and background tiles that differ from the map's own (the
// message window, menus and shop windows are drawn into the background map over the field).
// True when something of it is over the field itself (a window, a menu), not only the status bar.
static bool build_ui(Hd2dScene *v, GB *gb, uint8_t lcdc, bool scrolling, Hd2dColour colour) {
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
        if (bx < TW && by < TH && map[(my / 8) * 32 + mx / 8] != rd(gb, (uint16_t)(W_BG_TILES + by * 32 + bx))) {
          for (int yy = 0; yy < 8; yy++)
            for (int xx = 0; xx < 8; xx++) v->ui_rgba[((y + yy) * 160 + x + xx) * 4 + 3] = 1;
        }
      }
      if (ui) v->ui_rgba[(y * 160 + x) * 4 + 3] = 1;
      if (y < SCREEN_H && v->ui_rgba[(y * 160 + x) * 4 + 3]) over = true;
    }
  ui_full = false;
  if (over && !scrolling) ui_page(v, gb, map, scx, scy, hsx, hsy);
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
      if (hd2d_ui_style) style_ui(v, gb, lcdc, colour);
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

bool hd2d_scene_tiles_dump(const Hd2dScene *v, GB *gb, const char *path) {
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

void hd2d_scene_describe(const Hd2dScene *v, int x, int z, char *out, size_t size) {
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
    const Hd2dSprite *s = &v->sprite[i];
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
  W_BATTLER_HP = 0xdba3, W_BATTLER_SPECIES = 0xdc3c, W_BATTLER_STATUS = 0xdd1b,
  BATTLE_STATE_ACTIONS = 7,                       // wBattleState while actions are carried out
  CARD_ROW = 32,                                  // the battlers' 24 x 24 cells in the atlas, from this row
  PARTY_GAP = 30, ENEMY_GAP = 34, PARTY_Z = 14, ENEMY_Z = -30,
};

static struct {
  bool on, own_plane;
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
} battle;

// The field as it was when a battle started on it, put back when the battle is over (instead of
// building it all again, a hitch on a slow device): the battle levels a clearing in the same plane.
static struct {
  bool ok;
  uint32_t cache_version;
  int16_t height[HD2D_MAX_W * HD2D_MAX_H];
  uint32_t rgba[HD2D_MAX_W * HD2D_MAX_H], foliage_rgba[HD2D_MAX_W * HD2D_MAX_H];
  int foliage;
  struct { int16_t x, z; } foliage_at[HD2D_FOLIAGE_MAX];
  int mounds;
  struct { int16_t x, z; } mound_at[HD2D_FOLIAGE_MAX];
  uint8_t mound_h[HD2D_FOLIAGE_MAX][256];
  int props;
  struct { int16_t x, z, w, h, id; } prop[256];
  int16_t lift[HD2D_MAX_W * HD2D_MAX_H];
  bool oblique, room;
  int lboxes, clouds, low;
  uint8_t trunk[HD2D_MAX_W];
  int16_t under[HD2D_MAX_W * HD2D_MAX_H];
  uint8_t step[HD2D_MAX_W * HD2D_MAX_H];
  struct { int16_t x0, x1, r0, r1, p; uint32_t rgb; } lbox[4096];
  struct { int16_t x0, z0, x1, z1; } cloud[64];
} field_copy;

static void keep_field(const Hd2dScene *v) {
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
  memcpy(field_copy.lift, v->lift, n * sizeof v->lift[0]);
  field_copy.oblique = v->oblique, field_copy.room = v->room, field_copy.lboxes = v->lboxes, field_copy.clouds = v->clouds, field_copy.low = v->low;
  memcpy(field_copy.trunk, v->trunk, sizeof v->trunk);
  memcpy(field_copy.under, v->under, sizeof v->under);
  memcpy(field_copy.step, v->step, sizeof v->step);
  memcpy(field_copy.lbox, v->lbox, sizeof v->lbox);
  memcpy(field_copy.cloud, v->cloud, sizeof v->cloud);
  field_copy.cache_version = cache.version;
  field_copy.ok = true;
}

static void restore_field(Hd2dScene *v) {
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
  memcpy(v->lift, field_copy.lift, n * sizeof v->lift[0]);
  v->oblique = field_copy.oblique, v->room = field_copy.room, v->lboxes = field_copy.lboxes, v->clouds = field_copy.clouds, v->low = field_copy.low;
  memcpy(v->trunk, field_copy.trunk, sizeof v->trunk);
  memcpy(v->under, field_copy.under, sizeof v->under);
  memcpy(v->step, field_copy.step, sizeof v->step);
  memcpy(v->lbox, field_copy.lbox, sizeof v->lbox);
  memcpy(v->cloud, field_copy.cloud, sizeof v->cloud);
  v->props_version++;
  v->heights_version++;
  v->colours_version++;
  v->foliage_version++;
}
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
static void set_fade(Hd2dScene *v, GB *gb);

static float noise2(int x, int y) {
  uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return (float)((h ^ (h >> 16)) & 0xffff) / 65535.0f;
}

// a meadow with a hedge behind the enemies, for a battle with no field scene
static void meadow(Hd2dScene *v) {
  v->w = 320, v->h = 256;
  int W = v->w;
  for (int z = 0; z < v->h; z++)
    for (int x = 0; x < W; x++) {
      int i = z * W + x;
      float n = noise2(x / 3, z / 3) * 0.6f + noise2(x, z) * 0.4f;
      int r = 70 + (int)(n * 40), g = 140 + (int)(n * 50), b = 60 + (int)(n * 25), mat = HD2D_MAT_PLAIN, h = 0;
      if (noise2(x / 2 + 999, z / 2) > 0.985f) r = 240, g = 230, b = 120;          // flowers
      float edge = 96 + 10 * sinf(x * 0.07f) + 6 * noise2(x / 8, 7);
      if (z < edge) {
        float d = (edge - z) / 10.0f;
        h = 6 + (int)(10 * fminf(d, 1.0f) + 3 * noise2(x / 2, z / 2));
        r = 40 + (int)(n * 30), g = 100 + (int)(n * 50), b = 40 + (int)(n * 20), mat = HD2D_MAT_LEAVES;
      }
      v->height[i] = (int16_t)h;
      v->rgba[i] = (uint32_t)r | (uint32_t)g << 8 | (uint32_t)b << 16 | (uint32_t)mat << 24;
    }
  v->foliage = v->fronts = v->mounds = v->props = 0;
  v->props_version++;
  v->heights_version++;
  v->colours_version++;
  v->foliage_version++;
  v->mounds_version++;
}

// The clearing and the cut: nothing stands between the camera and the battle.
// whether map pixel (x, z) is where a line of battlers stands (a strip across the arena)
static bool in_line(float x, float z) {
  float pz = battle.cz + PARTY_Z, ez = battle.cz + ENEMY_Z;
  return fabsf(x - battle.cx) < 56 && ((z > pz - 16 && z < pz + 7) || (z > ez - 16 && z < ez + 7));
}

// whether any pixel of map tile (tx, ty) is in a line (the lines don't keep to the tile grid)
static bool tile_in_line(int tx, int ty) {
  for (int y = 0; y < 8; y += 7)
    for (int x = 0; x < 8; x += 7)
      if (in_line(tx * 8 + (float)x, ty * 8 + (float)y)) return true;
  return false;
}

// The ground the battle needs: where the two lines stand is levelled and paved with the nearest
// floor's own tiles (no monster on a cut-down bush or rock), and everything else in front of the
// enemies is cut down to stumps, so nothing stands between the camera and the battle. own: the
// plane is the battle's own meadow (no map tiles to go by).
static void clear_arena(Hd2dScene *v, bool own) {
  int W = v->w, TWm = W / 8, THm = v->h / 8, ez = (int)battle.cz + ENEMY_Z;
  if (!own) {
    int pz = (int)battle.cz + PARTY_Z;
    int src = plain_floor_tile(v, (int)battle.cx - 96, ez - 32, (int)battle.cx + 96, pz + 32);
    if (src >= 0) {
      int sx = (src % TWm) * 8, sy = (src / TWm) * 8;
      for (int ty = 0; ty < THm; ty++)
        for (int tx = 0; tx < TWm; tx++) {
          if (!tile_in_line(tx, ty) || kind[ty * TWm + tx] == K_FLOOR) continue;
          for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++)
              v->rgba[(ty * 8 + y) * W + tx * 8 + x] = (v->rgba[(sy + y) * W + sx + x] & 0xffffffu) | (uint32_t)HD2D_MAT_PLAIN << 24;
        }
    }
  }
  int kept = 0;
  for (int f = 0; f < v->foliage; f++) {
    float fx = v->foliage_at[f].x + 8.0f, fz = v->foliage_at[f].z + 8.0f;
    if (in_line(fx, fz) || in_line(fx, fz - 8) || in_line(fx, fz + 8) || fz > ez - 10) continue;
    v->foliage_at[kept++] = v->foliage_at[f];
  }
  v->foliage = kept;
  v->foliage_version++;
  kept = 0;
  for (int m = 0; m < v->mounds; m++) {
    float mx = v->mound_at[m].x + 8.0f, mz = v->mound_at[m].z + 8.0f;
    if (in_line(mx, mz) || in_line(mx, mz - 8) || in_line(mx, mz + 8)) continue;
    if (kept != m) {
      v->mound_at[kept] = v->mound_at[m];
      memcpy(v->mound_h[kept], v->mound_h[m], sizeof v->mound_h[0]);
    }
    kept++;
  }
  v->mounds = kept;
  v->mounds_version++;
  for (int z = 0; z < v->h; z++)
    for (int x = 0; x < W; x++) {
      int i = z * W + x, h = v->height[i];
      if (h == HD2D_VOID) continue;
      if (in_line((float)x, (float)z)) h = 0;
      else if (z > ez - 10 && h > 2) h = 2;
      v->height[i] = (int16_t)h;
    }
  v->heights_version++;
  v->colours_version++;
}

// The windows (between the game's corner tiles $fa..$fd) and the sprites (effects, cursors) of the
// battle screen, flat over the 3D picture; the enemy picture is left out (the cards are the enemies).
static void build_battle_ui(Hd2dScene *v, GB *gb, uint8_t lcdc, Hd2dColour colour) {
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
  return battle.cx + (k - (n - 1) * 0.5f) * (s < 4 ? PARTY_GAP : ENEMY_GAP);
}

static bool build_battle(Hd2dScene *v, GB *gb, uint8_t lcdc, Hd2dColour colour) {
  // the game's own time: the battle's moves keep to its pace (and to fast-forward)
  float now = (float)(gb->frame_count / 59.7275);
  if (!battle.on) {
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
    if (v->w >= 136) battle.cx = fminf(fmaxf(battle.cx, 68), v->w - 68.0f);
    else battle.cx = v->w * 0.5f;
    if (v->h >= 84) battle.cz = fminf(fmaxf(battle.cz, 44), v->h - 40.0f);
    else battle.cz = v->h * 0.5f;
    field_copy.ok = false;
    // (HD Enhanced: the map stays a picture; its people aren't drawn in the battle)
    if (field && built_version == cache.version && !v->flat) keep_field(v);
    if (!v->flat) clear_arena(v, battle.own_plane);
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
    if (hp < battle.hp[s]) battle.hit[s] = now;
    if (hp > battle.hp[s] && st != 1) battle.heal[s] = now;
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
  // the cards
  v->sprites = 0;
  for (int s = 0; s < 3; s++) v->ally_on[s] = false;
  memset(v->card_sprite, -1, sizeof v->card_sprite);
  memset(v->atlas, 0, sizeof v->atlas);
  for (int s = 0; s < 8; s++) {
    if (battle.species[s] < 0 || battle.species[s] == 0xff || !battle.frames_ok[s] || battle.status[s] == 0xff) continue;
    bool ally = s < 4;
    float x = battler_x(s, ally ? allies : enemies, ally ? na : ne), z = battle.cz + (ally ? PARTY_Z : ENEMY_Z);
    if (s < 3) v->ally_on[s] = true, v->ally_x[s] = x, v->ally_z[s] = z;
    int f = (int)((now - battle.start) * 3.2f + s * 0.37f) & 1;
    float lift = f ? 1.0f : 0.0f, flash = 0, alpha = 1;
    // acting: a lunge at the target (the other side), or a hop (its own side: healing, a boost)
    if (battle.lunge[s] > 0) {
      float k = battle.lunge[s];
      int target = battle.lunge_to[s];
      k = k * k * (3 - 2 * k);
      if (target >= 0 && battle.species[target] != 0xff) {
        float tx = battler_x(target, target < 4 ? allies : enemies, target < 4 ? na : ne);
        float tz = battle.cz + (target < 4 ? PARTY_Z : ENEMY_Z);
        x += (tx - x) * 0.42f * k;
        z += (tz - z) * 0.42f * k;
      } else lift += 7 * k;
    }
    float th = now - battle.hit[s];
    if (th >= 0 && th < 0.6f) {
      x += sinf(th * 70) * 2.2f * (1 - th / 0.6f);
      flash = fmodf(th, 0.12f) < 0.06f ? 0.85f : 0;
    }
    float tg = now - battle.heal[s];
    if (tg >= 0 && tg < 0.8f) flash = fmaxf(flash, 0.45f * (1 - tg / 0.8f));
    if (battle.status[s] == 1) {
      float td = now - battle.down[s];
      alpha = 1 - fminf(td / 0.8f, 1) * (ally ? 0.65f : 1);
      lift = 0;
    }
    int frame = (ally ? 4 : 0) + (battle.status[s] == 1 ? 0 : f);
    int cx = s * AVATAR_W;
    const uint8_t *src = battle.frames[s] + (size_t)frame * AVATAR_W * AVATAR_H * 4;
    // the monster's feet on the ground: its picture has empty rows under it (and above it)
    int low = AVATAR_H - 1, high = 0;
    while (low > 0 && !row_opaque(src, low)) low--;
    while (high < low && !row_opaque(src, high)) high++;
    lift -= (float)(AVATAR_H - 1 - low);
    if (s < 3) v->ally_top[s] = (float)(low - high + 1);
    for (int y = 0; y < AVATAR_H; y++) memcpy(&v->atlas[(CARD_ROW + y) * HD2D_ATLAS_W + cx], src + y * AVATAR_W * 4, AVATAR_W * 4);
    v->card_sprite[s] = (int8_t)v->sprites;
    Hd2dSprite *o = &v->sprite[v->sprites++];
    o->rise = 0;
    o->x = x - AVATAR_W / 2.0f;
    o->z = z;
    o->lift = lift;
    o->w = AVATAR_W, o->h = AVATAR_H;
    o->u0 = cx / (float)HD2D_ATLAS_W, o->v0 = CARD_ROW / (float)HD2D_ATLAS_H;
    o->u1 = (cx + AVATAR_W) / (float)HD2D_ATLAS_W, o->v1 = (CARD_ROW + AVATAR_H) / (float)HD2D_ATLAS_H;
    o->flash = flash, o->alpha = alpha, o->depth_z = 0, o->leaf_x = o->leaf_z = -1, o->leaf_h = o->leaf_row = 0, o->refl_dz = 0;
    o->flat = 0;
  }
  build_battle_ui(v, gb, lcdc, colour);
  v->flat_battle = v->flat;
  v->flat_cam_x = battle.cx, v->flat_cam_z = battle.cz + (PARTY_Z + ENEMY_Z) / 2.0f;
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
      v->crumble_x = battle.cx, v->crumble_z = battle.cz;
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
static int hold(Hd2dScene *v, GB *gb, bool transition) {
  if (!have_scene || gb->frame_count - shown_frame > HOLD_FRAMES) return HD2D_NONE;
  bool lcd = (gb->mem[0xff40] & 0x80) != 0;
  float fade = v->fade;
  if (lcd) set_fade(v, gb);
  if (!transition && lcd && fabsf(v->fade) < 0.9f) {
    v->fade = fade;
    return HD2D_NONE;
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
  return HD2D_HELD;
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

static uint8_t *snap;
static size_t snap_n;

static void snap_back(GB *gb, uint32_t ring_r, uint32_t ring_w) {
  gb_state_load(gb, snap, snap_n);
  gb->apu.ring_r = ring_r, gb->apu.ring_w = ring_w;     // the sound already made stays to be played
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
  bool next = frame == follow_frame + 1, same = frame == follow_frame;
  follow_frame = frame;
  for (int k = 1; k < members; k++) {
    int e = (idx - 16 * k + TRAIL_LEN * 2) % TRAIL_LEN;
    uint16_t a = (uint16_t)(W_TRAIL + e * 4);
    mx[k] = rd(gb, a) | (rd(gb, (uint16_t)(a + 2)) >> 4) << 8;
    my[k] = rd(gb, (uint16_t)(a + 1)) | (rd(gb, (uint16_t)(a + 2)) & 15) << 8;
    int *hx = follow_x[k - 1], *hy = follow_y[k - 1];
    // a frame skipped (fast-forward, a menu) or a jump (a warp): start again from here
    bool far = abs(hx[0] - mx[k]) > 4 || abs(hy[0] - my[k]) > 4;
    if ((!next && !same) || far)
      for (int j = 0; j < FOLLOW_AVG; j++) hx[j] = mx[k], hy[j] = my[k];
    else if (next) {
      memmove(hx + 1, hx, sizeof(int) * (FOLLOW_AVG - 1)), memmove(hy + 1, hy, sizeof(int) * (FOLLOW_AVG - 1));
      hx[0] = mx[k], hy[0] = my[k];
    }
    int sx = 0, sy = 0;
    for (int j = 0; j < FOLLOW_AVG; j++) sx += hx[j], sy += hy[j];
    mfx[k] = (float)sx / FOLLOW_AVG - mx[k], mfy[k] = (float)sy / FOLLOW_AVG - my[k];
  }
  for (int i = 0; i < fig->party_n; i++) {
    int k = party_member_of(gb, fig->party[i * 4 + 2]);
    if (k < 0) k = 0;
    fig->party_member[i] = (int8_t)k;
    fig->party_fx[i] = mfx[k], fig->party_fy[i] = mfy[k];
  }
}

static bool draw_figures(GB *gb, int cam_x, int cam_y, Figures *fig) {
  if (!snap) {
    snap_n = gb_state_size();
    snap = malloc(snap_n);
    if (!snap) return false;
  }
  uint32_t ring_r = gb->apu.ring_r, ring_w = gb->apu.ring_w;
  gb_state_save(gb, snap);
  fig->party_x = rd16(gb, H_PLAYER_X) - SCREEN_W / 2;
  fig->party_y = rd16(gb, H_PLAYER_Y) - SCREEN_H / 2;
  fig->party_n = draw_pass(gb, fig->party_x, fig->party_y, true, fig->party);
  snap_back(gb, ring_r, ring_w);
  if (fig->party_n < 0) return false;
  fraction_of(gb, fig);
  fig->rest_n = draw_pass(gb, cam_x, cam_y, false, fig->rest);
  snap_back(gb, ring_r, ring_w);
  return fig->rest_n >= 0;
}

static int shown(GB *gb) {
  have_scene = true;
  shown_frame = gb->frame_count;
  return HD2D_BUILT;
}

// --- a hole's or a portal's screen effect ----------------------------------------------------------
// The game's WarpEffect (06:6b87, bit 5 of wFieldModeFlags): the sprites flicker out, then the picture
// is squashed towards its middle line (on floors) or waved sideways (elsewhere) by a scroll value
// per screen line (wScanlineScratchBuffer $c100, read by the LCD status interrupt every second line: wLCDStatMode 3 for
// the vertical scroll, 2 for the horizontal), then (the squash) blank columns close in from both
// sides (state 19, w_c908 columns from each), then it fades and the map changes. The same per-line
// offsets bend the 3D picture (hd2d_gl.c), stretched to its width and height.
enum { W_LCD_STAT_MODE = 0xc892, W_EFFECT_STATE = 0xc905, W_EFFECT_COLUMN = 0xc908, W_LINE_SCROLL = 0xc100 };

static void warp_effect(Hd2dScene *v, GB *gb, uint8_t flags, Hd2dColour colour) {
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

static int scene_build(Hd2dScene *v, GB *gb, Hd2dColour colour);
int hd2d_scene_build(Hd2dScene *v, GB *gb, Hd2dColour colour) {
  int r = scene_build(v, gb, colour);
  // HD Enhanced, a frame after a battle with the picture all white or black (the battle handing
  // back to the field): the battle held, faded all the way, not the game's own picture for a frame
  if (r == HD2D_NONE && v->flat && v->flat_battle && (gb->mem[0xff40] & 0x80)) {
    uint16_t want[32];
    for (int i = 0; i < 32; i++) want[i] = (uint16_t)rd16(gb, (uint16_t)(W_BG_PALS + i * 2));
    float f = fade_amount(gb->bg_pal, want);
    if (fabsf(f) > 0.9f) {
      v->fade = f;
      v->ui_any = v->fx_any = false;
      return HD2D_HELD;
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
  return HD2D_NONE;
}

static int scene_build(Hd2dScene *v, GB *gb, Hd2dColour colour) {
  uint8_t lcdc = gb->mem[0xff40], flags = rd(gb, W_FIELD_FLAGS), mode = rd(gb, W_GAME_MODE);
  // A battle hands back to the field a few frames before the field is drawn again (the LCD goes off
  // for that): until then VRAM holds the battle's tile pictures, and kinds read from them would
  // turn the water into walls. Hold the battle's picture until the LCD has gone off, or a second.
  static bool in_battle, settling;
  static uint32_t battle_end;
  if (!(lcdc & 0x80)) {
    settling = false;
    return hold(v, gb, false);
  }
  if (v->flat && mode != FIELD_MODE && mode != BATTLE_MODE) return none_at(gb, __LINE__);   // HD Enhanced: menus as the game draws them
  if (mode == BATTLE_MODE) {
    in_battle = true;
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
      return HD2D_HELD;
    }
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
  }
  // the screen the game holds is the truth: a door opened, a floor's exit placed (not while a menu
  // or a message is up: the game draws those into the same buffer)
  if (!scrolling && !(flags & (FLAG_MENU | FLAG_MESSAGE))) {
    int idx = rd(gb, W_SCREEN_INDEX);
    if (idx < 16 && idx % 4 < cache.sw && idx / 4 < cache.sh) {
      static Screen live;
      read_screen(gb, &live);
      Screen *c = &cache.s[idx];
      if (!c->ok || memcmp(live.tile, c->tile, sizeof live.tile) || memcmp(live.attr, c->attr, sizeof live.attr) ||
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
  // ...but not while a menu or a message is up: they load the font over tile pictures the map uses
  // (the floor would be lettered); the colours of the frame before stay
  bool over = build_ui(v, gb, lcdc, scrolling, colour);
  bool font_over = (over || (flags & (FLAG_MENU | FLAG_MESSAGE)) != 0) && coloured_key != 0;
  // started with a menu up (a resume), or built again under one: no colours to keep yet, and the font is over the
  // map's tiles: the colours from the tile pictures load_map's run of the game left (the flat
  // picture without them)
  bool font_up = over || (flags & (FLAG_MENU | FLAG_MESSAGE));
  if (!coloured_key && font_up && !cache.vram_ok) return none_at(gb, __LINE__);
  if (ck != coloured_key && !font_over) {
    if (font_up) tile_vram[0] = cache.vram[0], tile_vram[1] = cache.vram[1];
    if (v->flat) build_flat_colours(v, gb, lcdc, colour);
    else build_colours(v, gb, lcdc, colour);
    tile_vram[0] = tile_vram[1] = NULL;
    coloured_key = ck;
  }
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
    bool field = !(flags & ~FLAG_SCROLL) && !rd(gb, W_SCRIPT_FLAGS);
    for (int i = 0; i < 40; i++) member[i] = field ? party_member_of(gb, gb->mem[0xfe00 + i * 4 + 2]) : -1;
    SpriteList list = {&gb->mem[0xfe00], 40, cam_x, cam_y, true, NULL, NULL, member};
    if (v->flat) build_flat_sprites(v, gb, lcdc, &list, 1, colour);
    else build_sprites(v, gb, lcdc, &list, 1, colour);
  }
  // the player and the camera, between pixels (see fraction_of): the camera follows a smooth path
  float px = rd16(gb, H_PLAYER_X) + rd(gb, H_PLAYER_X_SUB) / 256.0f, pz = rd16(gb, H_PLAYER_Y) + rd(gb, H_PLAYER_Y_SUB) / 256.0f + 4;
  if (v->mark_on) px = (float)v->mark_x + 8, pz = (float)v->mark_z + 8;     // flag mode: the lit block
  else if (fabsf(px - v->player_x) > 200 || fabsf(pz - v->player_z) > 200) v->focus_x = px, v->focus_z = pz;
  v->player_x = px, v->player_z = pz;
  v->flat_bg_master = (lcdc & 1) != 0;
  v->focus_x += (px - v->focus_x) * 0.2f;
  v->focus_z += (pz - v->focus_z) * 0.2f;
  described = true;
  field_px = v->player_x, field_pz = v->player_z;
  map_id = rd(gb, W_CUR_MAP), map_floor = rd(gb, W_CUR_MAP_IS_FLOOR), dungeon_floor = rd(gb, W_DUNGEON_FLOOR);
  v->flat_battle = false;           // (the field again: its fade is what its colours haven't got)
  set_fade(v, gb);
  v->dark = false;
  v->battle = fmaxf(0, v->battle - 0.04f);
  return shown(gb);
}

// the game's fade: its palette registers against the colours it means
static void set_fade(Hd2dScene *v, GB *gb) {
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
}
