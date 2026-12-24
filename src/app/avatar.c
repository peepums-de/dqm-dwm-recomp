// Monster sprites from the ROM: see avatar.h. Addresses are the USA ROM's, names the decomp's.
//
//  1. MenuMonsterSpriteGfx (07:6e14; the field's FieldSpriteGfxBlocks 01:49df is the same table):
//     two bytes per sprite number (block index, bank); a monster's sprite number is species + $10.
//  2. That compressed block (DecompressUnlocked 00:14e1, the decomp's c/home/decompress.c) holds
//     16 tiles.
//  3. The metasprite: species < $80 in bank $10, the rest in bank $11, a pointer at $407f per
//     species to six frame pointers; a frame is pieces {dy, dx, tile, attr} ending with $80.
//  4. The OBJ palette number per species (10:417f / 11:412d), colours from DefaultOBJPalettes
//     (17:5615). Colour 0 is transparent.
#include "app/avatar.h"
#include <stdbool.h>
#include <string.h>

typedef struct { const uint8_t *rom; size_t size; } Rom;

static int rom8(const Rom *r, uint8_t bank, uint16_t addr, uint8_t *out) {
  size_t off = addr < 0x4000 ? addr : (size_t)bank * 0x4000 + (addr - 0x4000);
  if (off >= r->size) return 0;
  *out = r->rom[off];
  return 1;
}

static int rom16(const Rom *r, uint8_t bank, uint16_t addr, uint16_t *out) {
  uint8_t lo, hi;
  if (!rom8(r, bank, addr, &lo) || !rom8(r, bank, (uint16_t)(addr + 1), &hi)) return 0;
  *out = (uint16_t)(lo | hi << 8);
  return 1;
}

#define LZ_WINDOW 0x1000

// DecompressUnlocked into a buffer instead of the Game Boy's memory (same steps as the decomp's C).
static int decompress(const Rom *r, uint8_t bank, uint8_t index, uint8_t *out, uint16_t cap, uint16_t *len) {
  uint16_t src, length;
  uint8_t marker, v;
  if (!rom16(r, bank, (uint16_t)(0x4001 + index * 2), &src) || !rom16(r, bank, src, &length) ||
      !rom8(r, bank, (uint16_t)(src + 2), &marker) || length == 0 || length > cap)
    return 0;
  memset(out, 0, length);
  uint16_t written = 0;
  src = (uint16_t)(src + 3);
  while (written != length) {
    if (!rom8(r, bank, src++, &v)) return 0;
    if (v != marker) { out[written++] = v; continue; }
    uint8_t low, high, extra;
    if (!rom8(r, bank, src++, &low) || !rom8(r, bank, src++, &high)) return 0;
    uint16_t count = (uint16_t)((high & 0x0f) + 4);
    int at = ((high >> 4) << 8) | low;
    if (count == 0x13) {
      if (!rom8(r, bank, src++, &extra)) return 0;
      count = (uint16_t)(extra + 0x13);
    }
    do {
      uint8_t copied;
      if (at >= length) {
        at -= LZ_WINDOW;
        if (at < 0) { at += LZ_WINDOW; copied = 0; }
        else copied = out[at];
      } else {
        copied = out[at];
      }
      out[written++] = copied;
      at++;
    } while (written != length && --count != 0);
  }
  *len = length;
  return 1;
}

#define MENU_MONSTER_SPRITE_GFX 0x6e14   // bank $07
#define METASPRITE_TABLE 0x407f          // banks $10 and $11
#define DEFAULT_OBJ_PALETTES 0x5615      // bank $17

// sprite number e, its frames from the metasprite list i of the table at tables in bank mb, its palette
// number at pal_addr + i
static int sprite_rgba(const Rom *rom, uint16_t e, uint8_t mb, uint16_t tables, uint16_t pal_addr, uint8_t i, uint8_t *rgba) {
  Rom r = *rom;
  // 1-2: the tiles
  uint8_t idx, bank, tiles[0x400];
  uint16_t len;
  if (!rom8(&r, 0x07, (uint16_t)(MENU_MONSTER_SPRITE_GFX + e * 2), &idx) ||
      !rom8(&r, 0x07, (uint16_t)(MENU_MONSTER_SPRITE_GFX + e * 2 + 1), &bank) ||
      !decompress(&r, bank, idx, tiles, sizeof tiles, &len) || len < 256)
    return 0;

  // 3-4: the frames and the palette
  uint16_t table;
  uint8_t pal;
  if (!rom16(&r, mb, (uint16_t)(tables + i * 2), &table) || !rom8(&r, mb, (uint16_t)(pal_addr + i), &pal)) return 0;
  uint8_t colours[4][3];
  for (int c = 0; c < 4; c++) {
    uint16_t col;
    if (!rom16(&r, 0x17, (uint16_t)(DEFAULT_OBJ_PALETTES + (pal & 7) * 8 + c * 2), &col)) return 0;
    int R = col & 31, G = (col >> 5) & 31, B = (col >> 10) & 31;
    colours[c][0] = (uint8_t)(R << 3 | R >> 2);
    colours[c][1] = (uint8_t)(G << 3 | G >> 2);
    colours[c][2] = (uint8_t)(B << 3 | B >> 2);
  }

  for (int f = 0; f < AVATAR_FRAMES; f++) {
    uint16_t q;
    if (!rom16(&r, mb, (uint16_t)(table + f * 2), &q)) return 0;
    uint8_t *frame = rgba + f * AVATAR_W * AVATAR_H * 4;
    for (int piece = 0; piece < 32; piece++) {
      uint8_t dy, dx, tile, attr;
      if (!rom8(&r, mb, q, &dy) || dy == 0x80) break;
      if (!rom8(&r, mb, (uint16_t)(q + 1), &dx) || !rom8(&r, mb, (uint16_t)(q + 2), &tile) ||
          !rom8(&r, mb, (uint16_t)(q + 3), &attr))
        return 0;
      q = (uint16_t)(q + 4);
      // the origin (the sprite's feet) at (12, 20) leaves room for every layout the game uses
      int ox = 12 + (int8_t)dx, oy = 20 + (int8_t)dy;
      const uint8_t *t = tiles + (tile & 15) * 16;
      for (int y = 0; y < 8; y++) {
        int row = (attr & 0x40) ? 7 - y : y;
        for (int x = 0; x < 8; x++) {
          int bit = (attr & 0x20) ? x : 7 - x;
          int c = ((t[row * 2] >> bit) & 1) | (((t[row * 2 + 1] >> bit) & 1) << 1);
          int px = ox + x, py = oy + y;
          if (!c || px < 0 || py < 0 || px >= AVATAR_W || py >= AVATAR_H) continue;
          uint8_t *o = frame + (py * AVATAR_W + px) * 4;
          o[0] = colours[c][0];
          o[1] = colours[c][1];
          o[2] = colours[c][2];
          o[3] = 255;
        }
      }
    }
  }
  return 1;
}

int avatar_rgba(const uint8_t *rom, size_t rom_size, uint8_t species, uint8_t *rgba) {
  Rom r = {rom, rom_size};
  memset(rgba, 0, AVATAR_FRAMES * AVATAR_W * AVATAR_H * 4);
  if (species > 0xd6) return 0;   // the tables have 231 sprite numbers: species $00-$d6
  bool low = species < 0x80;
  return sprite_rgba(&r, (uint16_t)(species + 0x10), low ? 0x10 : 0x11, METASPRITE_TABLE, low ? 0x417f : 0x412d,
                     low ? species : (uint8_t)(species - 0x80), rgba);
}

// The coffin: sprite number 1 (LoadPartyMonsterFieldGraphics 01:4986), a character of bank $04
// (CharacterMetaspriteTable; the palette numbers of SetCharacterSpritePalette 04:4126).
int coffin_rgba(const uint8_t *rom, size_t rom_size, uint8_t *rgba) {
  Rom r = {rom, rom_size};
  memset(rgba, 0, AVATAR_FRAMES * AVATAR_W * AVATAR_H * 4);
  return sprite_rgba(&r, 1, 0x04, 0x4137, 0x4157, 1, rgba);
}

// --- the menus' tiles ---------------------------------------------------------------------------
// The font: 256 glyphs of one tile each at 4f:4010 (GetGlyphAndTextCursor 00:091a). The window
// tiles: block 0 of bank $2e, which the game unpacks to $8d00 (tiles $d0-$ff: the YES letters,
// the cursor $e8, the down arrow $ea, the borders $ee/$ef/$fe/$ff and the corners $fa-$fd).
#define FONT_BANK 0x4f
#define FONT_ADDR 0x4010
#define BOX_TILES_BANK 0x2e

static void tile_pixels(const uint8_t *t, uint8_t *out, int stride) {
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++)
      out[y * stride + x] = (uint8_t)(((t[y * 2] >> (7 - x)) & 1) | (((t[y * 2 + 1] >> (7 - x)) & 1) << 1));
}

int ui_tiles(const uint8_t *rom, size_t rom_size, uint8_t *out) {
  Rom r = {rom, rom_size};
  memset(out, 0, UI_TILES_W * UI_TILES_H);
  uint8_t t[16];
  for (int g = 0; g < 256; g++) {
    for (int i = 0; i < 16; i++)
      if (!rom8(&r, FONT_BANK, (uint16_t)(FONT_ADDR + g * 16 + i), &t[i])) return 0;
    tile_pixels(t, out + (g / 16) * 8 * UI_TILES_W + (g % 16) * 8, UI_TILES_W);
  }
  static uint8_t box[0x1000];
  uint16_t len;
  if (!decompress(&r, BOX_TILES_BANK, 0, box, sizeof box, &len)) return 0;
  for (int i = 0; i < 48 && (i + 1) * 16 <= len; i++)
    tile_pixels(box + i * 16, out + (16 + i / 16) * 8 * UI_TILES_W + (i % 16) * 8, UI_TILES_W);
  return 1;
}
