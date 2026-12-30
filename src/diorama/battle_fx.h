// Diorama's battle effects (battle_fx.c): what they draw this frame, for diorama_gl.c, and where an attack
// puts the battlers, for diorama_scene.c.
#ifndef DWM_BATTLE_FX_H
#define DWM_BATTLE_FX_H
#include "diorama/diorama.h"

enum { BATTLE_FX_W = 512, BATTLE_FX_H = 1024, BATTLE_FX_VERTS = 60000 };   // the atlas; the most vertices a list holds

// u < 0: no picture, the colour alone; u >= 2: a soft round light
typedef struct { float p[3], u, v, c[4]; } BattleFxVertex;

typedef struct {
  float zoom, sx, sy, tx, tz, pan, dim;     // the camera: nearer (1: as it was), shaken, towards (tx, tz) by pan; the stage's light (1: as it was)
  float lp[4][4], lc[4][4];                 // up to four lights: place and reach, colour
  float cards;                              // how much the party's HP boxes show, 0 to 1: away while an effect plays on the enemies
  float names;                              // how much the enemies' names show, 0 to 1
  BattleFxVertex v[2][BATTLE_FX_VERTS];     // triangles: [0] as they are, [1] added as light
  int n[2];
  uint32_t px[BATTLE_FX_W * BATTLE_FX_H];   // the atlas, RGBA; rows used: cy + rowh
  int cx, cy, rowh;
} BattleFx;
extern BattleFx battle_fx;

// where an attack puts a battler, from its own place (battle_fx_home, set by the scene)
typedef struct { int on, hit, dash; float x, z, lift, sw, sh, flash, k; } BattleFxPose;
extern BattleFxPose battle_fx_pose[8];
extern float battle_fx_home[8][2];

// How one of the party that has fallen shows (12-23): as the coffin it is in the walking party, dropped
// in its place once the blow's number is out, until it is revived. Enemies go up in embers as before.
typedef struct { bool coffin; float dx, lift, sw, sh, flash; } BattleFxFallen;
BattleFxFallen battle_fx_fallen(const GB *gb, int s);

// set when the machine was put in another moment (a state loaded, a rewind): nothing goes on from before
extern bool battle_fx_moved;

// how many of the game's frames go by for each one of the effects' own (1: played at the game's pace). In fast forward
// the effects, blows, numbers and falls keep a slower clock than the game (the app sets it), so each can still be seen
extern float battle_fx_haste;

// after each game frame while Diorama is up: keeps the battle's own memory as it is now. In fast forward many frames go by
// between two pictures, and some of what starts an effect or a blow is there for two of them: battle_fx_update reads each
void battle_fx_frame(GB *gb);
// after each diorama_scene_build, before diorama_gl_draw
void battle_fx_update(DioramaScene *v, GB *gb);
// whether battle_fx moves the battlers for this action itself
bool battle_fx_strikes(int skill);
// "A critical hit!" is being said: the blow about to land is one
bool battle_fx_crit(const GB *gb);
// whether battle_fx draws an effect for this action that can hurt or heal (battle_ahead.c looks ahead then)
bool battle_fx_hurts(int skill);
// whether it draws one effect for the whole side
bool battle_fx_whole(int skill);
// whether a blow on battler s has just been shown, its HP to drop for it (no second flash then)
bool battle_fx_told(int s);
// whether battle_fx draws an effect of its own for this action
bool battle_fx_has(int skill);
// how tall battler s's picture is, in pixels
int battle_fx_tall(const DioramaScene *v, int s);

#endif
