#pragma once
// The continuous world (HD Enhanced and Diorama): every screen of the map keeps its people.
//
// DWM holds only the screen you're on: its map objects (wMapObjects, 8 records of 32 bytes) are
// built from the screen's list each time you walk onto it (LoadMapObjects), so the people of the
// other screens don't exist, and the ones you left are back where they started when you return.
// Here each other screen of an ordinary map has a ghost: a copy of the machine with that screen's
// objects loaded by the game's own LoadMapObjects. Every frame the objects of the field move
// (live), the ghosts within a screen of the player move too, by the game's UpdateAllMapObjects
// run on their copy, and are drawn by its DrawMapObjects, so the view can show them. When the
// player crosses into another screen, the screen left takes the records the game had for it (its
// people go on from where they were) and the game's freshly built records of the new screen are
// replaced by its ghost's (its people are where they had walked to).
//
// That last part changes the game, so it runs only while world_step is called every frame
// (the app in HD Enhanced and Diorama; recordings mark those frames REC_WORLD) and is part of what a
// replay must repeat. Generated floors keep their objects across screens already: no ghosts there.
#include "core/gb.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct {
  int16_t x, y;                 // the sprite's top-left on the map, in pixels
  uint8_t tile, attr;           // as in OAM
} WorldSprite;

typedef struct {
  int screen;                   // 0..15 (row * 4 + column)
  int n;                        // sprites drawn
  WorldSprite spr[40];
  uint8_t vram[2][0x1000];      // the sprite tiles ($8000..$8fff, both banks)
  uint16_t ob_pal[32];          // the object palettes (the game's buffer)
  bool tall;                    // 8 x 16 sprites
  int swirl;                    // the first tile of its warp swirls' picture, -1: none (world_swirl)
} WorldGhost;

// Forget the ghosts (a state loaded, a reset, a recording starting): the next step builds them
// again from the machine as it is.
void world_reset(void);
// After each frame while the world is on. Changes the machine only at a screen change (above);
// otherwise runs the game's code on it and puts it back exactly as it was.
void world_step(GB *gb);
// The ghosts drawn by the last step, for the view: how many, into *out.
int world_ghosts(const WorldGhost **out);
// A scene's actor isn't drawn again on the screens ahead (Diorama; HD Enhanced stays as it was).
extern bool world_actors_once;
// The first sprite tile of the machine's warp swirls (object sprite $4d: the game spins a warp's swirl by
// drawing its other frames over the floor's), -1 where its objects have none (12-23, round 23).
int world_swirl(GB *gb);
// Whether the last step's ghosts are of the map the machine is on now.
bool world_current(GB *gb);
