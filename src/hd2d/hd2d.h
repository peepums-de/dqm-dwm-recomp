#pragma once
// HD-2D mode (work in progress): the field drawn as a lit 3D diorama. The map's own pixels are
// raised by what the game's collision says each tile is (walls tall, trees domed, water sunk), the
// sprites stand up as cards, and a tilted camera follows the player with sun shadows, depth of
// field, bloom and sun glare. Menus and windows the game draws over the field stay flat on top.
//
// Rendering only: nothing here changes what the game does. The scene is built on the CPU from the
// machine after a frame (hd2d_scene.c; the screens of the map around come from the game's own
// LoadCurrentMapScreen run on a copy of the machine, which is then put back). hd2d_gl.c draws it
// with OpenGL 3.3 / OpenGL ES 3.0 in the context of SDL's renderer. Outside the field, or while the
// field does something the view can't show (a map change, the area map, a battle starting), the
// scene build says no and the normal flat picture is shown. A battle is staged on the field where
// it started, the battlers in two lines as cards that follow the battle's tables (hd2d_scene.c).
//
// The renderer comes from the Oracles port's voxel mode (same author, GPL-3.0).
#include "core/gb.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
  HD2D_MAX_W = 640, HD2D_MAX_H = 512,       // a map is at most 4 x 4 screens of 160 x 128
  HD2D_VOID = -128,                         // a height: nothing there (outside the map)
  HD2D_SPRITES_MAX = 400,                   // the field's 40 and the other screens' people (hd2d/world.h)
  HD2D_ATLAS_W = 256, HD2D_ATLAS_H = 256,
  HD2D_FOLIAGE_MAX = 1024,
  HD2D_FLAT_SPRITES_MAX = 640,              // HD Enhanced: the field's 40 and every ghost screen's
  HD2D_FLAT_ATLAS_W = 256, HD2D_FLAT_ATLAS_H = 320,
};

// HD Enhanced: a sprite as the Game Boy draws it, on the map. Drawn in order, the last on top.
typedef struct {
  float x, y;                   // its top-left on the map, in pixels (fractions: the party between pixels)
  uint8_t h;                    // 8 or 16
  uint8_t behind;               // OAM priority: under the background's colours 1 to 3
  int8_t member;                // a member of the party (0 the player), -1 anyone else
  uint16_t ax, ay;              // its picture in flat_atlas
} Hd2dFlatSprite;

// materials, in the alpha of the plane's colours
enum { HD2D_UNDER_DEEP = -32768, HD2D_UNDER_NONE = 32767 };
enum { HD2D_MAT_PLAIN = 255, HD2D_MAT_WATER = 128, HD2D_MAT_LEAVES = 192, HD2D_MAT_SKY = 64,
       HD2D_MAT_MIST = 232,     // mist on a face: 232 + how much (0..15) the game drew there
       HD2D_MAT_DECK = 250,     // plain, but not the trunk's bark (an oblique map's planks, rims, doors,
                                // signs, ladders): below the picture the trunk goes on only in bark
       HD2D_MAT_DECK_LIT = 251 };   // a deck's: planks drawn on a wall that the game walks on (a nub
                                    // under a deck's front): every pixel lit as the deck

typedef struct {
  float x, z;                   // plane position of the card's bottom-left corner (map pixels)
  float lift;                   // how far its bottom is above its figure's feet
  float rise;                   // the ground's height under it (an oblique map's ledge; else 0)
  float w, h;                   // 8 x 8 or 8 x 16
  float u0, v0, u1, v1;         // in the atlas, 0..1
  float flash;                  // 0..1 towards white (a battler hit)
  float alpha;                  // 1 solid, less is see-through (a battler knocked out)
  // added to z for the depth test only: figures overlapping at much the same depth are ordered
  // by their whole-pixel feet (the fractions of a pixel would swap them from frame to frame), then
  // as on the Game Boy (the sprite first in OAM on top) by a tenth of a pixel, never nearer
  float depth_z;
  // the walkable bush or dirt mound its figure stands in (the block under the middle of its feet:
  // top-left corner, map pixels), leaf_x -1 none: the figure's lowest leaf_h pixels take its
  // picture, the row leaf_row of it at the ground going up. No other bush or mound ever hides a
  // figure (the game draws them over every one)
  float leaf_x, leaf_z, leaf_h, leaf_row;
  // how far in front of its feet (z) the water near its figure begins, 0 none (no reflection): its reflection hangs
  // from the water's edge, all of it in the water (from its feet, the bank would hide most of it)
  float refl_dz;
  // 0: the card stands up. Else it lies flat on the ground, which is flat - 1 high: a warp's swirl,
  // drawn over the floor's own swirl (tiles of material flat); z is then its bottom row, lift 0
  float flat;
} Hd2dSprite;

typedef struct {
  // HD Enhanced (set by the caller): the map flat, as the Game Boy draws it, the whole of it at
  // once: rgba is then the map's own colours, flat_flag per pixel what it does to sprites, and the
  // figures (the field's and the ghost screens', hd2d/world.h) are flat_sprite. No heights.
  bool flat;
  uint8_t flat_flag[HD2D_MAX_W * HD2D_MAX_H];  // bit 0 not the tile's colour 0; bit 1 the tile is over sprites
  bool flat_bg_master;          // LCDC bit 0: with it off sprites are over everything
  int flat_sprites;
  Hd2dFlatSprite flat_sprite[HD2D_FLAT_SPRITES_MAX];
  uint32_t flat_atlas[HD2D_FLAT_ATLAS_W * HD2D_FLAT_ATLAS_H];
  int w, h;                     // the plane: the whole map, in pixels
  int16_t height[HD2D_MAX_W * HD2D_MAX_H];     // per pixel, HD2D_VOID where none
  // oblique (a tileset with face tiles, materials.txt): the map is built as the artist drew it, a
  // point at height y on ground row z showing the picture's row z - y: faces (cliffs, a wall's
  // front) stand up, the ledges above them are lifted by their height. height[] is then over the
  // ground's rows, and lift[] gives each picture pixel's height (its ground row is its row + lift)
  bool oblique;
  bool room;     // a room's tileset (materials.txt `room`): its walls stand upright (upright_walls)
  int16_t lift[HD2D_MAX_W * HD2D_MAX_H];
  uint32_t rgba[HD2D_MAX_W * HD2D_MAX_H];      // per pixel, R G B and material bytes in memory order
  uint32_t heights_version;     // changes whenever height[] was rebuilt
  uint32_t colours_version;     // changes whenever rgba[] changed
  int sprites;
  Hd2dSprite sprite[HD2D_SPRITES_MAX];
  uint32_t atlas[HD2D_ATLAS_W * HD2D_ATLAS_H];  // the sprites' pixels, alpha 0 where clear
  // walkable bushes, stood up as cards you walk through: each a 16 x 16 block (its top-left), its
  // picture in foliage_rgba (alpha 0 where the ground showed); the ground under it is paved
  int foliage;
  struct { int16_t x, z; } foliage_at[HD2D_FOLIAGE_MAX];
  uint32_t foliage_rgba[HD2D_MAX_W * HD2D_MAX_H];
  uint32_t foliage_version;
  // furniture whose front the game draws in the row in front of it (a table: a post at each end,
  // the panel between walkable): that row, x0..x1 along the edge at z (map pixels), stands up as
  // the front face of the solid row behind it, its picture in foliage_rgba; the ground there is
  // paved with the ground in front
  int fronts;
  struct { int16_t x0, x1, z; } front[16];
  // standing furniture (materials.h HD2D_TM_STAND: a bookshelf, a chest of drawers, a pillar): a
  // column of its tiles, x0..x1, rows z - h .. z, is one picture drawn upright on the front face of a
  // box h tall and a tile deep at its foot (its picture in foliage_rgba); its top shows the
  // picture's top rows, the ground behind it is paved
  int stands;
  // inset (tiles of material inset: a window, a door): a picture set into a wall's front, inset (8 to 32)
  // pixels tall; the wall keeps its shape, its front (h, the wall's height) shows the picture
  // upright, squeezed when taller, and its top the wall's row above the picture. 0: furniture.
  struct { int16_t x0, x1, z, h, inset, top; } stand[256];   // top: rows of the picture its top shows
  // small things stood up (materials.h HD2D_TM_CARD: a brazier and its flame, a jar, a statue, a
  // pillar): a column of card tiles, x0..x1, rows z - h .. z, stands at its foot facing the camera
  // as the figures do, its picture in foliage_rgba (clear where the room showed round it); the
  // ground there is the ground beside it, picture and height
  int cards;
  struct { int16_t x0, x1, z, h, rise, side; } card[192];   // rise: the floor it stands on; side: the x its ground copies
  // props (materials.h hd2d_props: furniture modelled in Big Baba Asset Studio over its picture):
  // each where its picture is on the map, x, z its top-left, w, h its size (map pixels), id its
  // mesh (hd2d_prop_mesh); its picture in foliage_rgba (alpha 0 where the background is cut away),
  // the ground under it level. props_version changes when they do
  int props;
  struct { int16_t x, z, w, h, id; } prop[256];
  uint32_t props_version;
  // dirt mounds (an orange-brown blob in a walkable block) rise as domes you walk through: each a
  // 16 x 16 block (its top-left), mound_h its pixels' heights (16ths of a pixel); their pictures
  // are in foliage_rgba too (a figure standing in one has its feet in it). mounds_version changes
  // when they do
  int mounds;
  struct { int16_t x, z; } mound_at[HD2D_FOLIAGE_MAX];
  uint8_t mound_h[HD2D_FOLIAGE_MAX][256];
  uint32_t mounds_version;
  float focus_x, focus_z;       // where the camera looks (map pixels), eased after the player
  float player_x, player_z;     // the player's feet: the focus of the depth of field
  bool dark;                    // dimmer, warmer light
  float fade;                   // the game's fade: below 0 towards black, above 0 towards white (-1..1)
  // HD Enhanced: the map and figures take the colours the palette registers have (a fade or a
  // flash comes out in them, as on the Game Boy): fade is only what they don't show yet (a frame
  // held); flat_margin the colour round the map (black as the registers show it)
  uint16_t flat_margin;         // (a Game Boy colour)
  // battles: 0 on the field, easing to 1 in a battle, where the camera comes down closer and
  // lower over the battle and stops keeping to the map's edges
  float battle;
  // a battle starting: the world crumbles away (0 whole, 1 all fallen), round (crumble_x,
  // crumble_z); and the battle's ground coming back the same way
  float crumble, crumble_x, crumble_z;
  // the app draws the party itself: leave out the game's status bar under the field
  bool hide_status;
  // the figures (sprite / flat_sprite and their atlas) are a field frame's: the field menu keeps them
  // while it is up (the game takes the party out of OAM for the menu's own pictures)
  bool figures_field;
  uint64_t figures_key;         // (the map they were on)
  // a hole's or a portal's screen effect, copied onto the picture: per Game Boy screen line (128),
  // how far the line's picture comes from, up/down (warp_lines 1, the squash) or across (2, the
  // wave), in Game Boy pixels; what comes from off the picture is the blank colour. warp_wipe: the
  // part of the width blanked from each side (0 to 0.5).
  int warp_lines;
  float warp_off[128], warp_wipe, blank[3];
  // clouds the picture draws (materials.txt "cloud": drawn as what is behind them); the drawing
  // floats soft clouds through each one's rows (map pixels, x0..x1, z0..z1 of the picture)
  int clouds;
  struct { int16_t x0, z0, x1, z1; } cloud[64];
  // an oblique map's ladders in 3D: the rails and rungs (the ladder's lighter pixels), each a box
  // standing out of the face: pixel columns x0..x1, picture rows r0..r1, the face's plane p (a
  // pixel at row r is at height p - r), its colour 0xRRGGBB; the face behind is drawn as bark
  int low;      // an oblique map: the lowest point anything in the picture hangs to (the mesh's floor)
  uint8_t trunk[HD2D_MAX_W];   // an oblique map: 1 where the picture's bottom row is the trunk's bark
                               // (its walls over open sky go on down below the picture there)
  uint8_t step[HD2D_MAX_W * HD2D_MAX_H];    // an oblique map: 1 where a cell's height is a face's (a
                               // leaning face is a staircase of tiny tops: lit as the face, not as floor)
  int16_t under[HD2D_MAX_W * HD2D_MAX_H];   // an oblique map: per ground cell the lowest point anything
                               // standing or hanging there reaches (a wall over open sky stops there,
                               // not at the map's floor); HD2D_UNDER_DEEP where that is the picture's
                               // bottom row of the trunk (it goes on down); HD2D_UNDER_NONE nothing
  int lboxes;
// a ladder box that is a rung (wide and at most 3 rows), not a rail
#define HD2D_LBOX_RUNG(b) ((b)->x1 - (b)->x0 >= 3 && (b)->r1 - (b)->r0 <= 2)
  struct { int16_t x0, x1, r0, r1, p; uint32_t rgb; } lbox[4096];
  bool has_sky;                      // the map has open sky (materials.txt "sky"): sky[] is its colour, past the map too
  float sky[3];
  float time;                   // seconds, for water and leaves
  // flag mode: a 16 x 16 block lit up (its top-left in map pixels); the camera and the depth of
  // field go to it instead of the player
  bool mark_on;
  int mark_x, mark_z;
  // what the game draws over the field (windows, the status bar), to lay over the 3D picture:
  // the game's picture where alpha is 255
  uint8_t ui_rgba[160 * 144 * 4];
  // HD menus: the game's windows and loose lines of text as panels the caller draws under ui_rgba
  // (in Game Boy pixels, inclusive); ui_rgba then holds only their letters (light), pictures and
  // sprites, the cream between them clear. ui_mask: where the game's own picture is UI at all.
  uint8_t ui_mask[160 * 144];
  int ui_panels;
  struct { int16_t x0, y0, x1, y1; uint8_t rule; } ui_panel[48];   // rule: a window's divider line, not a panel
  // the letters another window covers, as they were before it opened (the game writes over their
  // tiles): what to show there when the caller draws the covering window somewhere else
  uint8_t ui_below[160 * 144 * 4];
  bool ui_any;
  // in a battle, for laying its windows out over the 3D picture: each window's rectangle in tiles
  // (inclusive, in ui_rgba), the effect sprites outside them apart in fx_rgba, and where the
  // party's first three monsters stand (slots 0-2; top: how tall the monster is above its feet)
  int ui_rects;
  struct { uint8_t x0, y0, x1, y1; } ui_rect[8];
  uint8_t fx_rgba[160 * 144 * 4];
  bool fx_any;
  // HD Enhanced: a battle, staged flat as HD-2D's (the field's map, the battlers as cards, the
  // battle's windows); flat_cam_x, flat_cam_z: the map point the camera centres on
  bool flat_battle;
  float flat_cam_x, flat_cam_z;
  int8_t card_sprite[8];   // in a battle: each battle slot's card in sprite[] (-1 none)
  bool ally_on[3];
  float ally_x[3], ally_z[3], ally_top[3];
} Hd2dScene;

// The colour of a Game Boy Color colour on screen (the app's screen filter).
typedef void (*Hd2dColour)(uint16_t c, uint8_t out[3]);

// Builds this frame's scene from the machine: HD2D_BUILT; HD2D_HELD in a transition (a map change,
// a warp, a battle starting, the screen off): the last scene again, with the game's fade (and a
// battle's crumble); HD2D_NONE when the frame is not field play the view can show. It may run the
// game's code on the machine and put it back exactly as it was. v is large: keep one, static or on
// the heap.
enum { HD2D_NONE, HD2D_BUILT, HD2D_HELD };
int hd2d_scene_build(Hd2dScene *v, GB *gb, Hd2dColour colour);
// Forget the cached map (after a state load or reset the next build reloads it anyway; this is
// for when the screen filter changes).
void hd2d_scene_invalidate(void);
// What the scene made of the 16 x 16 block at map pixel (x, z) and around it, as text for a flag
// report: the map, the block's tiles and attributes, the collision threshold, the kind and heights
// it became, its neighbours, the sprite cards near it. Uses the last scene built.
void hd2d_scene_describe(const Hd2dScene *v, int x, int z, char *out, size_t size);
// Research (tools/tiles): the cached map's screens (tile numbers, attributes, palettes), its map
// record (tileset, threshold), both video memory banks, and each tile's kind and the mound blocks
// the scene made of them, to path. Uses the last scene built (v).
bool hd2d_scene_tiles_dump(const Hd2dScene *v, GB *gb, const char *path);

// A prop's mesh (materials.h, from tools/tiles/models/*.dwm.json): triangles, three vertices each,
// in map pixels from its picture's top-left (x across, y up, z down the picture), each with the
// pixel of the picture it shows (u, v from the same corner; u < 0: none, its own colour rgb,
// 0xRRGGBB) and its normal. n: how many vertices; NULL for an id there is none of.
typedef struct { float x, y, z, u, v, nx, ny, nz; uint32_t rgb; } Hd2dPropVert;
const Hd2dPropVert *hd2d_prop_mesh(int id, int *n);
// how high the ground under a picture pixel is (Hd2dScene.oblique; 0 on other maps)
int hd2d_lift_at(const Hd2dScene *v, float x, float z);

// --- drawing (hd2d_gl.c) ---

// Whether the current GL context can draw the view (GL 3.3 / GLES 3.0). Checked once.
bool hd2d_gl_ready(void);
// Draws the scene into the bound framebuffer's rectangle (x, y, w, h in pixels, y from the top of a
// framebuffer fb_h tall) and puts back the GL state SDL's renderer relies on.
bool hd2d_gl_draw(const Hd2dScene *v, int x, int y, int w, int h, int fb_h);
// Where a point of the plane (map pixels, y up) was on the last picture drawn: 0..1 across and
// down the rectangle. False before anything was drawn or behind the camera.
bool hd2d_gl_project(float x, float y, float z, float *u, float *v);
// HD-2D's battle camera for scene v in a w x h picture (no GL needed): view-projection, camera up
void hd2d_battle_camera(const Hd2dScene *v, int w, int h, float vp[16], float up[3]);
void hd2d_gl_shutdown(void);

// HD menus (style_ui): 1 the game's windows as panels with the field showing through, 0 its own
// picture of them (cream). Set by the app (settings.menus).
extern int hd2d_ui_style;
extern int hd2d_ui_light;
