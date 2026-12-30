#pragma once
// Diorama mode: the field drawn as a lit 3D diorama. The map's own pixels are
// raised by what the game's collision says each tile is (walls tall, trees domed, water sunk), the
// sprites stand up as cards, and a tilted camera follows the player with sun shadows, depth of
// field, bloom and sun glare. Menus and windows the game draws over the field stay flat on top.
//
// Rendering only: nothing here changes what the game does. The scene is built on the CPU from the
// machine after a frame (diorama_scene.c; the screens of the map around come from the game's own
// LoadCurrentMapScreen run on a copy of the machine, which is then put back). diorama_gl.c draws it
// with OpenGL 3.3 / OpenGL ES 3.0 in the context of SDL's renderer. Outside the field, or while the
// field does something the view can't show (a map change, the area map, a battle starting), the
// scene build says no and the normal flat picture is shown. A battle is staged on the field where
// it started, the battlers in two lines as cards that follow the battle's tables (diorama_scene.c).
//
// The renderer comes from the Oracles port's voxel mode (same author, GPL-3.0).
#include "core/gb.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
  DIORAMA_MAX_W = 640, DIORAMA_MAX_H = 512,       // a map is at most 4 x 4 screens of 160 x 128
  DIORAMA_VOID = -128,                         // a height: nothing there (outside the map)
  DIORAMA_SPRITES_MAX = 400,                   // the field's 40 and the other screens' people (diorama/world.h)
  DIORAMA_ATLAS_W = 256, DIORAMA_ATLAS_H = 256,
  DIORAMA_FOLIAGE_MAX = 1024,
  DIORAMA_HEAPS_MAX = (DIORAMA_MAX_W / 16) * (DIORAMA_MAX_H / 16),
  DIORAMA_SIDE_PATS = 48,                      // the pieces of front a room's side walls show
  DIORAMA_FLAT_SPRITES_MAX = 640,              // HD Enhanced: the field's 40 and every ghost screen's
  DIORAMA_FLAT_ATLAS_W = 256, DIORAMA_FLAT_ATLAS_H = 320,
};

// HD Enhanced: a sprite as the Game Boy draws it, on the map. Drawn in order, the last on top.
typedef struct {
  float x, y;                   // its top-left on the map, in pixels (fractions: the party between pixels)
  uint8_t h;                    // 8 or 16
  uint8_t behind;               // OAM priority: under the background's colours 1 to 3
  int8_t member;                // a member of the party (0 the player), -1 anyone else
  uint16_t ax, ay;              // its picture in flat_atlas
} DioramaFlatSprite;

// materials, in the alpha of the plane's colours
enum { DIORAMA_UNDER_DEEP = -32768, DIORAMA_UNDER_NONE = 32767 };
enum { DIORAMA_MAT_PLAIN = 255, DIORAMA_MAT_WATER = 128, DIORAMA_MAT_LEAVES = 192, DIORAMA_MAT_SKY = 64, DIORAMA_MAT_OPEN = 80 /* a hole the cave behind shows through (DioramaScene.wall_rows) */,
       DIORAMA_MAT_MIST = 232,     // mist on a face: 232 + how much (0..15) the game drew there
       DIORAMA_MAT_DECK = 250,     // plain, but not the trunk's bark (an oblique map's planks, rims, doors,
                                // signs, ladders): below the picture the trunk goes on only in bark
       DIORAMA_MAT_DECK_LIT = 251,     // a deck's: planks drawn on a wall that the game walks on (a nub
                                    // under a deck's front): every pixel lit as the deck
       DIORAMA_MAT_GLOW = 254,     // plain, in its own colours in the shade too (materials.txt flat.glow)
       DIORAMA_MAT_STEP = 252 };       // plain, a dais's low steps: they throw no shadow on each other
#define DIORAMA_MAT_LEDGE 251     // plain, in a room: a wall's top right in front of a higher one's step: no shade on it (DIORAMA_MAT_DECK_LIT is an oblique map's)
#define DIORAMA_MAT_RAMP 253      // plain, a wall's top that climbs in steps a pixel high (upright_walls): all of it lit as a top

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
  bool behind;                  // right behind a wall: its legs are behind the wall, showing faintly through it
} DioramaSprite;

enum { DIORAMA_HEAP_DRUM = 2, DIORAMA_HEAP_PEAK = 3 };

typedef struct {
  // HD Enhanced (set by the caller): the map flat, as the Game Boy draws it, the whole of it at
  // once: rgba is then the map's own colours, flat_flag per pixel what it does to sprites, and the
  // figures (the field's and the ghost screens', diorama/world.h) are flat_sprite. No heights.
  bool flat;
  uint8_t flat_flag[DIORAMA_MAX_W * DIORAMA_MAX_H];  // bit 0 not the tile's colour 0; bit 1 the tile is over sprites
  bool flat_bg_master;          // LCDC bit 0: with it off sprites are over everything
  int flat_sprites;
  DioramaFlatSprite flat_sprite[DIORAMA_FLAT_SPRITES_MAX];
  uint32_t flat_atlas[DIORAMA_FLAT_ATLAS_W * DIORAMA_FLAT_ATLAS_H];
  // (set by the caller) how far the picture's moment is behind the last game frame, 0..1 of a frame: the player, the
  // party and the camera are drawn there (fast forward at x1.5: two game frames and one by turns)
  float lag;
  int w, h;                     // the plane: the whole map, in pixels
  int16_t height[DIORAMA_MAX_W * DIORAMA_MAX_H];     // per pixel, DIORAMA_VOID where none
  // oblique (a tileset with face tiles, materials.txt): the map is built as the artist drew it, a
  // point at height y on ground row z showing the picture's row z - y: faces (cliffs, a wall's
  // front) stand up, the ledges above them are lifted by their height. height[] is then over the
  // ground's rows, and lift[] gives each picture pixel's height (its ground row is its row + lift)
  bool oblique;
  bool room;     // a room's tileset (materials.txt `room`): its walls stand upright (upright_walls)
  int16_t lift[DIORAMA_MAX_W * DIORAMA_MAX_H];
  uint32_t rgba[DIORAMA_MAX_W * DIORAMA_MAX_H];      // per pixel, R G B and material bytes in memory order
  uint32_t heights_version;     // changes whenever height[] was rebuilt
  uint32_t colours_version;     // changes whenever rgba[] changed
  int sprites;
  DioramaSprite sprite[DIORAMA_SPRITES_MAX];
  uint32_t atlas[DIORAMA_ATLAS_W * DIORAMA_ATLAS_H];  // the sprites' pixels, alpha 0 where clear
  // walkable bushes, stood up as cards you walk through: each a 16 x 16 block (its top-left), its
  // picture in foliage_rgba (alpha 0 where the ground showed); the ground under it is paved
  int foliage;
  struct { int16_t x, z; } foliage_at[DIORAMA_FOLIAGE_MAX];
  uint32_t foliage_rgba[DIORAMA_MAX_W * DIORAMA_MAX_H];
  uint32_t foliage_version;
  // furniture whose front the game draws in the row in front of it (a table: a post at each end,
  // the panel between walkable): that row, x0..x1 along the edge at z (map pixels), stands up as
  // the front face of the solid row behind it, its picture in foliage_rgba; the ground there is
  // paved with the ground in front
  int fronts;
  struct { int16_t x0, x1, z; bool out; } front[16];   // out: a wall's outer face over the open sky (sky.face)
  // standing furniture (materials.h DIORAMA_TM_STAND: a bookshelf, a chest of drawers, a pillar): a
  // column of its tiles, x0..x1, rows z - h .. z, is one picture drawn upright on the front face of a
  // box h tall and a tile deep at its foot (its picture in foliage_rgba); its top shows the
  // picture's top rows, the ground behind it is paved
  int stands;
  // inset (tiles of material inset: a window, a door): a picture set into a wall's front, inset (8 to 32)
  // pixels tall; the wall keeps its shape, its front (h, the wall's height) shows the picture
  // upright, squeezed when taller, and its top the wall's row above the picture. 0: furniture.
  struct { int16_t x0, x1, z, h, inset, top; } stand[256];   // top: rows of the picture its top shows
  // small things stood up (materials.h DIORAMA_TM_CARD: a brazier and its flame, a jar, a statue, a
  // pillar): a column of card tiles, x0..x1, rows z - h .. z, stands at its foot facing the camera
  // as the figures do, its picture in foliage_rgba (clear where the room showed round it); the
  // ground there is the ground beside it, picture and height
  int cards;
  struct { int16_t x0, x1, z, h, rise, side; bool no_shadow; int8_t back, cut_y, cut_n; } card[192];   // rise: the floor it stands on; side: the x its ground copies; no_shadow: on a floor too dark to show one; back: rows it stands behind its foot; cut_y, cut_n: rows of its picture left out (from cut_y down)
  // props (materials.h diorama_props: furniture modelled in Big Baba Asset Studio over its picture):
  // each where its picture is on the map, x, z its top-left, w, h its size (map pixels), id its
  // mesh (diorama_prop_mesh); its picture in foliage_rgba (alpha 0 where the background is cut away),
  // the ground under it level. props_version changes when they do
  int props;
  struct { int16_t x, z, w, h, id; } prop[256];
  uint32_t props_version;
  // A gate floor's treasure boxes, from the game's list of them (12-24): the red chest (make_chest.py) in place of
  // its sprite, open: its lid up. chest_rgb: the chest's colours as this display shows them.
  int chests;
  struct { int16_t x, z; bool open; } chest[8];
  uint32_t chest_version, chest_rgb[16];
  bool bare;                    // the map's ground is a hollow in a prop's picture (08's roots): nothing under or round it, no sides
  // a gate floor's walls that are things standing in rows (materials.txt gate=, 12-23, round 23): a 16 x 16
  // block each (its top-left), a round column (form DIORAMA_HEAP_DRUM: its top's picture at tx, tz, its shaft's
  // at fx, fz) or two peaks of a mountain (DIORAMA_HEAP_PEAK), their pictures in foliage_rgba; inner: more of the
  // same in front of it and to both sides, only its top shows. props_version changes when they do
  int heaps;
  struct { int16_t x, z, tx, tz, fx, fz; uint8_t form, kind, tall; bool inner; } heap[DIORAMA_HEAPS_MAX];
  // dirt mounds (an orange-brown blob in a walkable block) rise as domes you walk through: each a
  // 16 x 16 block (its top-left), mound_h its pixels' heights (16ths of a pixel); their pictures
  // are in foliage_rgba too (a figure standing in one has its feet in it). mounds_version changes
  // when they do
  int mounds;
  struct { int16_t x, z; } mound_at[DIORAMA_FOLIAGE_MAX];
  uint8_t mound_h[DIORAMA_FOLIAGE_MAX][256];
  uint32_t mounds_version;
  float focus_x, focus_z;       // where the camera looks (map pixels), eased after the player
  float talk;                   // 0 to 1: a message is up in 45's palace, whose view goes down for it (diorama_gl.c; 12-23, round 23)
  float player_x, player_z;     // the player's feet
  float staged;                 // 0..1: a script plays its scene on the game's own screen, the camera keeps to it
  float sharp_z;                // the row the depth of field is sharp at: the player's, a scene's middle in a script
  bool crowded;                 // an arena with its crowd (52, 5d): the message window stays below, clear of the people
  float glow;                   // how much of the bloom and the sun's glare (0 or 1: all of it)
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
  float battle_y;   // how high the battle's ground is (on top of 4e's pillar), 0 on every other map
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
  int sunk;     // the lowest floor in front of a stage (raise_daises; 0: none): the ground there is not a pit
  int leaf_x, leaf_z;   // an island in the sky (role fringe, map 02): a 16 x 16 piece of the picture that is all
                        // leaves, for its sides; leaf_x -1 on every other map
  bool lobed;    // it has deep lobes of leaves (02, not 04): the walls between them show leaves at their size on
                 // the screen (round 20)
  int shaft;     // a shaft going up out of a room (materials.txt shaft=N, 18's well): the row (z) its wall stands on,
                 // the picture's rows over it upright; who climbs it is at height shaft + 1 - z; 0 none
  int upper, upper_z, upper_a, upper_b;   // a room whose upper half is a storey higher (raise_upper, 12's library): by
                 // how much, the row its front wall's face stands on, its stairs' first row and the one after their
                 // last; `lift` is then each cell's floor, `height` what stands on it; 0 none
  uint8_t upper_stair[DIORAMA_MAX_W / 8];   // the stairs' tile columns
  bool warm;     // the shade on the ground is warm (materials.txt shade=warm: 33's sand)
  bool sea;      // its water goes on all round the map, out to the view's edges (materials.txt place=sea: 46's throne)
  float sea_rgb[3];   // and that water's colour, the mean of what the game draws
  int wall_rows; // the picture's top rows that are back wall from side to side (4e's cave): the cave is on
                 // one plane behind it all, its picture in foliage_rgba (cave_wall), again past its edges (round 20); 0 none
  int back_wall; // an oblique map: the plane (map row) its back wall stands on (levels role w), -1 none
  int16_t side_low[DIORAMA_MAX_W * DIORAMA_MAX_H];   // lobed: how far down the wall at the ground's side goes in each cell, 0 as under
  uint8_t trunk[DIORAMA_MAX_W];   // an oblique map: 1 where the picture's bottom row is the trunk's bark
                               // (its walls over open sky go on down below the picture there)
  uint8_t step[DIORAMA_MAX_W * DIORAMA_MAX_H];    // an oblique map: 1 where a cell's height is a face's (a
                               // leaning face is a staircase of tiny tops: lit as the face, not as floor)
  int16_t under[DIORAMA_MAX_W * DIORAMA_MAX_H];   // an oblique map: per ground cell the lowest point anything
                               // standing or hanging there reaches (a wall over open sky stops there,
                               // not at the map's floor); DIORAMA_UNDER_DEEP where that is the picture's
                               // bottom row of the trunk (it goes on down); DIORAMA_UNDER_NONE nothing
  // a room's walls (12-22, round 20): what the faces pointing right (0) and left (1) of a wall's tile
  // show, 1 + a pattern's number, 0 the pixel at their edge drawn down: a piece of the same wall's
  // front, w wide, its rows z - h .. z the right way up, over and over along the wall (in foliage_rgba
  // where facade, else in rgba)
  uint8_t side[2][(DIORAMA_MAX_W / 8) * (DIORAMA_MAX_H / 8)];
  int side_pats;
  struct { int16_t x, z, w, h; bool facade; } side_pat[DIORAMA_SIDE_PATS];
  // a hedge over its own trunks (12-22, round 20): how high its underside hangs over the open ground at
  // its edge (0 solid to the ground), and the plain floor block shown there (its top-left)
  uint8_t hang[DIORAMA_MAX_W * DIORAMA_MAX_H];
  // moat: how deep the ground round an oblique map's platform lies (44's lava, 4b's swamp: one sheet,
  // step 7 where the picture doesn't draw it: the block at hang_x, hang_z again); 0: none
  int moat;
  // (round: the sheet goes on all round the map, materials.txt place=round: tiles of it picked at random, from the
  // corners in lava, and now and then the block at spike, -1 none; the paths that leave the map with it; round 23)
  bool round;
  bool plain;    // its faces keep the drawing's own colours in the shade (materials.txt shade=none: 4c; round 23)
  int head;      // how much further up the map the field's camera looks (materials.txt head=N: 48's boss; round 23)
  int16_t lava[24][2], spike[2];
  uint8_t dusk[DIORAMA_MAX_W * DIORAMA_MAX_H];   // the shade between its trees on the ground, 255 deepest; in a room: how warm the shade on its cream floor is
  bool hangs;
  int hang_x, hang_z;
  int lboxes;
// a ladder box that is a rung (wide and at most 3 rows), not a rail
#define DIORAMA_LBOX_RUNG(b) ((b)->x1 - (b)->x0 >= 3 && (b)->r1 - (b)->r0 <= 2)
  struct { int16_t x0, x1, r0, r1, p; uint32_t rgb; } lbox[4096];
  bool has_sky;                      // the map has open sky (materials.txt "sky"): sky[] is its colour, past the map too
  float sky[3];
  int16_t sky_x, sky_z;              // a room's sky that is a pattern (47's stripes): a 16 x 16 block of it, drawn all round; sky_x -1: none
  int16_t sky_h;                     // over 0: a sky that changes down the picture (3e's sunset): 16 columns from sky_x, this many rows, going on to both sides at the room's level
  float red_floor;                        // a room's red or orange floor, 0 to 1: its shade is warm (diorama_gl.c)
  bool sky_rows;                // an island in the sky (role fringe): the air's colour at each tile row of the
  float sky_row[DIORAMA_MAX_H / 8][3];   // picture (04: deep blue at the top, cyan, then a bank of cloud)
  // an island's clouds as the game draws them (sky_rows): how much cloud each picture pixel's air has,
  // softened, and going on behind the island; drawn behind it all (diorama_gl.c, bank_fs; round 20)
  uint8_t bank[DIORAMA_MAX_W * DIORAMA_MAX_H];
  float bank_rgb[3];            // their colour, a tone under white
  int bank_version;             // counts up with each one made
  bool endless;                 // the whole map is one floor tile over and over (5e, all white): the floor goes on out of sight (round 23)
  // far scenery (tools/tiles/far.txt: 4a's plain and mountains, 3a's clouds and trees): a strip of the game's own
  // tiles, far_w x far_h pixels (far_w 0: none), upright behind it all over and over to both sides; its first row
  // stands at the map's row far_top, its last far_loop rows go on below it (diorama_gl.c, far_fs; round 23)
  int far_w, far_h, far_top, far_loop;
  uint32_t far_rgba[256 * 128];
  int far_version;              // counts up with each one made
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
  // HD Enhanced: a battle, staged flat as Diorama's (the field's map, the battlers as cards, the
  // battle's windows); flat_cam_x, flat_cam_z: the map point the camera centres on
  bool flat_battle;
  float flat_cam_x, flat_cam_z;
  int8_t card_sprite[8];   // in a battle: each battle slot's card in sprite[] (-1 none)
  bool ally_on[3];
  float ally_x[3], ally_z[3], ally_top[3];
} DioramaScene;

// The colour of a Game Boy Color colour on screen (the app's screen filter).
typedef void (*DioramaColour)(uint16_t c, uint8_t out[3]);

// Builds this frame's scene from the machine: DIORAMA_BUILT; DIORAMA_HELD in a transition (a map change,
// a warp, a battle starting, the screen off): the last scene again, with the game's fade (and a
// battle's crumble); DIORAMA_NONE when the frame is not field play the view can show. It may run the
// game's code on the machine and put it back exactly as it was. v is large: keep one, static or on
// the heap.
enum { DIORAMA_NONE, DIORAMA_BUILT, DIORAMA_HELD };
int diorama_scene_build(DioramaScene *v, GB *gb, DioramaColour colour);
void diorama_scene_frame(GB *gb);   // after every game frame, also one that gets no picture: where the party walks
// Forget the cached map (after a state load or reset the next build reloads it anyway; this is
// for when the screen filter changes).
void diorama_scene_invalidate(void);
// What the scene made of the 16 x 16 block at map pixel (x, z) and around it, as text for a flag
// report: the map, the block's tiles and attributes, the collision threshold, the kind and heights
// it became, its neighbours, the sprite cards near it. Uses the last scene built.
void diorama_scene_describe(const DioramaScene *v, int x, int z, char *out, size_t size);
// Research (tools/tiles): the cached map's screens (tile numbers, attributes, palettes), its map
// record (tileset, threshold), both video memory banks, and each tile's kind and the mound blocks
// the scene made of them, to path. Uses the last scene built (v).
bool diorama_scene_tiles_dump(const DioramaScene *v, GB *gb, const char *path);

// A prop's mesh (materials.h, from tools/tiles/models/*.dwm.json): triangles, three vertices each,
// in map pixels from its picture's top-left (x across, y up, z down the picture), each with the
// pixel of the picture it shows (u, v from the same corner; u < 0: none, its own colour rgb,
// 0xRRGGBB) and its normal. One with a pixel says in rgb how it is lit: DIORAMA_PROP_FLAME only its
// flame's pixels (the hand mask's glowing ones), bright in any light, no shadow; DIORAMA_PROP_GLOW bright, none too;
// DIORAMA_PROP_WALL as a room's upright wall (in shade it keeps most of its colour); DIORAMA_PROP_FIGURE evenly,
// as the figures are, never in its own shadow; DIORAMA_PROP_RIM is a black outline: a shell round the thing,
// drawn only where it faces away from the camera, so it shows just past the thing's edge from anywhere, and
// throws no shadow; DIORAMA_PROP_WARM and the two after it a wall in a fire's light, a third, two thirds or
// all of it; DIORAMA_PROP_OPEN a wall that throws no shadow into its room (08's roots); DIORAMA_PROP_FADE a wall that goes
// up into the dark, all of it from 40 to 88 high, and throws no longer a shadow than the walls (49's columns);
// DIORAMA_PROP_LOW a wall whose shadow is cast by its lowest 24 only (3f's house); DIORAMA_PROP_SHADE one as _OPEN, its
// front in the shade (the back of 08's throne); DIORAMA_PROP_CLOTH as furniture, its u, v a pixel of the ground's
// picture (rgba), where an arena's stands have the pattern of their seats (diorama_scene.c crowd_colours); DIORAMA_PROP_GROUND the same, lit as the floor beside it (52's sand under its front wall); DIORAMA_PROP_DEEP a wall that goes down into the clouds (45's columns under its floor); else as furniture. n: how many vertices; NULL for an id there is none of.
enum { DIORAMA_PROP_FLAME = 1, DIORAMA_PROP_GLOW = 2, DIORAMA_PROP_WALL = 3, DIORAMA_PROP_FIGURE = 4, DIORAMA_PROP_RIM = 5, DIORAMA_PROP_WARM = 6,
       DIORAMA_PROP_NO_SHADOW = 9, DIORAMA_PROP_OPEN = 10, DIORAMA_PROP_FADE = 11, DIORAMA_PROP_LOW = 12, DIORAMA_PROP_SHADE = 13, DIORAMA_PROP_CLOTH = 14, DIORAMA_PROP_GROUND = 15,
       DIORAMA_PROP_ROCK = 16 /* as _FIGURE, lighter on the side to the sun: DioramaScene.heap */, DIORAMA_PROP_DEEP = 17 };   // as DIORAMA_PROP_FIGURE, casting none (4f's candelabra: dashes on its dark stone; 12-22 round 20)
typedef struct { float x, y, z, u, v, nx, ny, nz; uint32_t rgb; } DioramaPropVert;
const DioramaPropVert *diorama_prop_mesh(int id, int *n);
enum { DIORAMA_CHEST_COLOUR = 0x1000000 };   // added to a vertex's rgb: it is a number of DioramaScene.chest_rgb
int diorama_chest_prop(bool open);    // the chest's mesh
bool diorama_prop_stood_on(int id);   // whether a figure stands on it (its json's "tops")
// how high the ground under a picture pixel is (DioramaScene.oblique; 0 on other maps)
float diorama_lift_at(const DioramaScene *v, float x, float z);
float diorama_floor_at(const DioramaScene *v, float x, float z);   // a room's upper floor (DioramaScene.upper) under a figure, and for the camera
float diorama_floor_view(const DioramaScene *v, float z);

// --- drawing (diorama_gl.c) ---

// Whether the current GL context can draw the view (GL 3.3 / GLES 3.0). Checked once.
bool diorama_gl_ready(void);
// the player's choices for this display (Settings, under DISPLAY), set before each diorama_gl_draw
enum { DIORAMA_FULL, DIORAMA_LIGHT };                            // detail: diorama_gl.c says what Light leaves out
enum { DIORAMA_BLUR_OFF, DIORAMA_BLUR_SOFT, DIORAMA_BLUR_FULL };  // the miniature's blur in front of and behind the player
enum { DIORAMA_NEAR, DIORAMA_STANDARD, DIORAMA_FAR };            // how far off the field's camera is (battles: always the same)
typedef struct { int detail, blur, distance; } DioramaLook;
extern DioramaLook diorama_look;
// Draws the scene into the bound framebuffer's rectangle (x, y, w, h in pixels, y from the top of a
// framebuffer fb_h tall) and puts back the GL state SDL's renderer relies on.
typedef struct { bool on; float bloom; int over, nan; } DioramaProbe;   // tests (app.c --flicker)
extern DioramaProbe diorama_gl_probe;
bool diorama_gl_draw(const DioramaScene *v, int x, int y, int w, int h, int fb_h);
// Where a point of the plane (map pixels, y up) was on the last picture drawn: 0..1 across and
// down the rectangle. False before anything was drawn or behind the camera.
bool diorama_gl_project(float x, float y, float z, float *u, float *v);
// Diorama's battle camera for scene v in a w x h picture (no GL needed): view-projection, camera up
void diorama_battle_camera(const DioramaScene *v, int w, int h, float vp[16], float up[3]);
void diorama_gl_shutdown(void);

// HD menus (style_ui): 1 the game's windows as panels with the field showing through, 0 its own
// picture of them (cream). Set by the app (settings.menus).
extern int diorama_ui_style;
extern int diorama_ui_light;
