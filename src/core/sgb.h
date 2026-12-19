// Super Game Boy borders.
//
// Dragon Warrior Monsters has four SGB borders and picks one per area (GetMapSGBBorder, 01:43e3).
// On a Game Boy Color it still calls LoadSGBBorder (00:1c89) with the border it wants, which stores
// the number in wSGBBorder ($c81b) and then does nothing more, because wIsSGB ($c81c) is 0. So the
// game always says which border it wants; it just never sends one.
//
// sgb_capture_borders gets the four borders from the game itself. It boots the ROM, sets wIsSGB, and
// calls LoadSGBBorder(n) for each border, as the game does on a Super Game Boy. The routine writes
// the border's tiles and map to the screen and sends SGB command packets through the joypad
// register; this file decodes those packets (CHR_TRN, PCT_TRN) and reads the screen data the way
// the SGB does. The machine is reset afterwards: the game's memory is a single global (the decomp's
// C uses it), so this must run before the real game starts.
#ifndef DWM_SGB_H
#define DWM_SGB_H
#include <stdbool.h>
#include <stdint.h>
#include "core/gb.h"

#define SGB_BORDERS 4
#define SGB_W 256
#define SGB_H 224
#define SGB_GAME_X 48
#define SGB_GAME_Y 40
#define W_SGB_BORDER 0xc81b
#define W_IS_SGB 0xc81c

typedef struct {
  uint8_t tiles[256 * 32];    // 4bpp SNES tiles (CHR_TRN, two halves)
  uint16_t map[32 * 32];      // tile, palette 4-7, flips (PCT_TRN)
  uint16_t pal[4][16];        // palettes 4-7, BGR555
  uint8_t have;               // 1 = low tiles, 2 = high tiles, 4 = map and palettes
} SgbBorder;

// Runs the game's LoadSGBBorder for borders 0..3 on gb (ROM loaded); resets gb afterwards.
// Returns how many borders came out complete.
int sgb_capture_borders(GB *gb, SgbBorder out[SGB_BORDERS]);

// A border as RGBA, 256x224; colour 0 is transparent (alpha 0), as the SGB shows the game's
// backdrop there.
void sgb_border_rgba(const SgbBorder *b, uint8_t *rgba);

// called by io.c for writes to the joypad register while a capture runs
extern bool sgb_listening;
void sgb_joyp_write(GB *gb, uint8_t v);
#endif
