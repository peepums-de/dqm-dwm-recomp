// A monster's small sprite (the one that follows you in the field and shows in the INFO menu),
// decoded straight from the ROM, for the Thor panel's party avatars. The path from species to
// pixels is the game's own (see avatar.c); the decomp names every table it uses.
#ifndef DWM_AVATAR_H
#define DWM_AVATAR_H
#include <stddef.h>
#include <stdint.h>

#define AVATAR_W 24
#define AVATAR_H 24
#define AVATAR_FRAMES 6    // 0/1 facing down (the menu alternates these), 2/3 side, 4/5 up

// Writes AVATAR_FRAMES frames of AVATAR_W x AVATAR_H RGBA (transparent background) for species.
// Returns 0 when the ROM does not have that species (or is not the USA ROM's layout).
int avatar_rgba(const uint8_t *rom, size_t rom_size, uint8_t species, uint8_t *rgba);

// The same for the coffin a fallen monster is in the walking party.
int coffin_rgba(const uint8_t *rom, size_t rom_size, uint8_t *rgba);

// The menus' tiles, as colour numbers 0-3 (one byte a pixel), 16 tiles a row: rows 0-15 the font's
// 256 glyphs (by character code), rows 16-18 the window tiles $d0-$ff. Returns 0 on a bad ROM.
#define UI_TILES_W 128
#define UI_TILES_H 152
int ui_tiles(const uint8_t *rom, size_t rom_size, uint8_t *out);
#endif
