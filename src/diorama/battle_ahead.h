// What a battle effect is about to do (battle_ahead.c): the original takes the HP off, target by
// target, two to four seconds after an effect starts; Diorama shows every number as the effect hits.
#ifndef DWM_BATTLE_AHEAD_H
#define DWM_BATTLE_AHEAD_H
#include "core/gb.h"

typedef struct {
  long f0;          // the frame the effect started (frame_count), 0: none
  int skill;
  bool ready;       // the action has been run to its end: ev holds all it does
  int n;
  struct { uint8_t s, kind; bool seen, fell; int val, drop; } ev[8];   // battler; fell: it goes down; 0 damage, 1 a critical, 2 healed, 3 missed; the game itself has got there; what it says, what the HP does
} BattleAhead;
extern BattleAhead battle_ahead;
extern struct { int actions, right, wrong, late; double ms; } battle_ahead_stat;   // for tests

// before each game frame: whether its buttons are to be let go (what is coming depends on them, and
// nothing shown then does)
bool battle_ahead_hold(void);
// and whether the frame is to run the original code (hooks.h hook_active off): the converted C waits
// for a frame a little differently, and the random numbers come from the time waited. The copy runs the
// original (a frame at a time, whatever it waits for), so from the naming to the last number both do.
bool battle_ahead_original(void);
// after each game frame, with the buttons it had; text: instant text is on (app/assist.h); ms: how
// long it may take (below 0: so many frames, for tests)
void battle_ahead_frame(GB *gb, uint8_t joy, bool text, float ms);
void battle_ahead_stop(void);
#endif
