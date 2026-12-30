// The look ahead: from the moment a spell or a slash is named, a copy of the machine is run on, a few
// frames to each of the game's own, until the action is over, and what it did to every battler's HP
// is kept for battle_fx.c. The machine itself is put back each time and never sees any of it.
// The game draws its random numbers from how long its main loop waits, so the copy does what the
// game will do only with the same buttons: from the effect's start to its last number both get none.
#include "diorama/battle_ahead.h"
#include "app/assist.h"
#include "diorama/battle_fx.h"
#include "hooks/hooks.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

BattleAhead battle_ahead;
__typeof__(battle_ahead_stat) battle_ahead_stat;
enum { LONGEST = 900 };                 // frames an effect may keep the buttons
#define M(a) w1[(a) - 0xd000]
#define HP(s) (M(0xdba3 + 2 * (s)) | M(0xdba4 + 2 * (s)) << 8)

static uint8_t *copy, *own;             // the machine that is ahead; the real one while that runs
static bool orig, on, stale, hold, over;      // running; a button was pressed since; ...; this action needs no more
static int effects, side, act_, sk_, hp[8], hp_[8], st[8], st_[8], we, we_, frames;
static bool ws, ws_, wb, wb_, wd, wd_;
static bool crit, said[8];
static long last;
static int calls, ran, slow;            // since the effect started: how far the copy got; actions left alone, too slow for it

static double now_ms(void) {
  struct timespec t;
#ifdef __ANDROID__
  clock_gettime(CLOCK_MONOTONIC, &t);   // (timespec_get: from API 29 on; the app runs from 26)
#else
  timespec_get(&t, TIME_UTC);
#endif
  return (double)(t.tv_sec % 100000) * 1e3 + (double)t.tv_nsec / 1e6;
}
void battle_ahead_stop(void) {
  orig = on = stale = hold = over = false;
  memset(said, 0, sizeof said);
  act_ = sk_ = -1;
  memset(&battle_ahead, 0, sizeof battle_ahead);
}
bool battle_ahead_hold(void) { return hold; }
bool battle_ahead_original(void) { return orig && !over; }

// The original plays its effects on the enemies' side only: on the party's, Diorama's starts as the blow
// falls (battle_fx_update), one for the side or one for each.
static bool falls(const uint8_t *w1) { return M(0xd9ec) == 7 && M(0xd9ed) == 1 && M(0xd9ee) >= 14 && M(0xdb89) < 4; }

// a blow that does nothing: dodged, or for no damage
static bool nothing(const uint8_t *w1, bool strike, bool dodge) {
  return dodge || (strike && battle_fx_strikes(M(0xdb8a)) && !(M(0xdb56) | M(0xdb57)));
}
static bool struck(const uint8_t *w1) { return M(0xd9ed) == 1 && M(0xd9ee) >= 14; }
static bool dodged(const uint8_t *w1) { return M(0xd9ed) == 5; }

static void arm(GB *gb, const uint8_t *w1, long f0) {
  gb_state_save(gb, copy);
  on = true, stale = false, frames = 0, crit = false, effects = f0 != 0;
  memset(&battle_ahead, 0, sizeof battle_ahead);
  battle_ahead.f0 = f0, battle_ahead.skill = sk_;
  for (int s = 0; s < 8; s++) hp[s] = HP(s), st[s] = M(0xdd1b + s) == 1;
  we = M(0xda80), ws = falls(w1), wb = struck(w1), wd = dodged(w1);
}
static void add(int s, int kind, int val, int drop, bool fell) {
  BattleAhead *b = &battle_ahead;
  if (said[s]) return;                    // (the game was first)
  for (int i = 0; i < b->n; i++)
    if (b->ev[i].s == s) return;          // (a second blow on it: with the game's own words)
  if (b->n < 8) b->ev[b->n].s = s, b->ev[b->n].kind = kind, b->ev[b->n].val = val, b->ev[b->n].drop = drop, b->ev[b->n].fell = fell, b->ev[b->n++].seen = false;
}
// What was just done to battler s: HP lost (below 0: healed). One that falls has any numbers for its HP
// for a few frames (the game's doing): what it lost is what the game is about to say ($db56), once.
static int hurt(const uint8_t *w1, int s, int before, int *was) {
  int down = M(0xdd1b + s) == 1, fell = down && !*was;
  *was = down;
  if (fell && before) return M(0xdb56) | M(0xdb57) << 8;
  return down || !before ? 0 : before - HP(s);
}
// the copy, a frame on; false: the action is over
static bool look(GB *gb) {
  BattleAhead *b = &battle_ahead;
  const uint8_t *w1 = gb_wram_bank(gb, 1);
  int e = M(0xda80), t = M(0xdb89);
  bool live = M(0xd9ec) == 7 && M(0xdb88) == act_ && !gb->hung && ++frames < LONGEST + 120;
  bool w = falls(w1), first = e == 2 && we != 2, blow = w && !ws;
  we = e, ws = w;
  if (live && (first || blow)) {
    // (some play it on one enemy after another, and only then say what it did to each; else the next is
    // looked at by itself)
    if (b->f0 && (first ? b->n > 0 : !battle_fx_whole(sk_))) return false;
    effects += first;
    if (!b->f0) b->f0 = (long)gb->frame_count;
  }
  crit |= battle_fx_crit(gb);
  // (an enemy that heals itself has its HP before the effect starts: battle_fx.c shows that as it comes)
  if (!b->f0)
    for (int s = 0; s < 8; s++) hurt(w1, s, hp[s], &st[s]), hp[s] = HP(s);
  if (b->f0) {
    if (t < 8) side = t & 4;
    for (int s = 0; s < 8; s++) {
      int h = HP(s), d = hurt(w1, s, hp[s], &st[s]);
      if (d > 0) add(s, crit, d, d, st[s]), crit = false;
      if (d < 0) add(s, 2, -d, -d, false);
      hp[s] = h;
    }
    if (live && t < 8 && nothing(w1, struck(w1) && !wb, dodged(w1) && !wd)) add(t, 3, 0, 0, false);
    wb = struck(w1), wd = dodged(w1);
    // everyone it is meant for has been hit: the rest is only words
    int left = 0;
    for (int s = side; s < side + 3; s++) {
      bool had = false;
      for (int i = 0; i < b->n; i++) had |= b->ev[i].s == s;
      left += !had && M(0xdc3c + s) != 0xff && M(0xdd1b + s) != 1;
    }
    if (b->n && (left <= 0 || (!battle_fx_whole(sk_) && b->n >= effects))) return false;
  }
  return live;
}

void battle_ahead_frame(GB *gb, uint8_t joy, bool text, float ms) {
  long f = (long)gb->frame_count;
  const uint8_t *w1 = gb_wram_bank(gb, 1);
  if (gb->mem[0xc88a] != 2 || f < last || f - last > 2) battle_ahead_stop();   // no battle; another moment
  last = f;
  if (gb->mem[0xc88a] != 2) return;
  if (!copy) copy = malloc(gb_state_size());
  if (!own) own = malloc(gb_state_size());
  if (!copy || !own) return;
  int S = M(0xd9ec), sub = M(0xd9ed), step = M(0xd9ee), act = M(0xdb88), sk = M(0xdb8a), e = M(0xda80);
  BattleAhead *b = &battle_ahead;
  if (S != 7 || act != act_ || sk != sk_) {
    if (b->ready)
      for (int i = 0; i < b->n; i++)
        if (!b->ev[i].seen) battle_ahead_stat.wrong++;
    battle_ahead_stop();
    act_ = act, sk_ = sk;
    for (int s = 0; s < 8; s++) hp_[s] = HP(s), st_[s] = M(0xdd1b + s) == 1;
    we_ = e, ws_ = falls(w1), wb_ = struck(w1), wd_ = dodged(w1);
  }
  if (S != 7) return;
  // what the game itself did, against what was seen
  for (int s = 0; s < 8; s++) {
    int d = hurt(w1, s, hp_[s], &st_[s]), i = 0;
    bool miss = M(0xdb89) == s && nothing(w1, struck(w1) && !wb_, dodged(w1) && !wd_);
    hp_[s] = HP(s);
    if ((!d && !miss) || !b->f0 || f < b->f0) continue;
    while (i < b->n && (b->ev[i].s != s || b->ev[i].seen)) i++;
    if (i < b->n) {
      b->ev[i].seen = true;
      if (b->ev[i].drop == abs(d)) battle_ahead_stat.right++; else battle_ahead_stat.wrong++;
    } else battle_ahead_stat.late++, said[s] = true;
  }
  bool first = e == 2 && we_ != 2, blow = falls(w1) && !ws_;
  bool none = true;                       // nothing done yet: one more enemy's turn in the same effect
  for (int i = 0; i < b->n; i++) none &= !b->ev[i].seen;
  for (int s = 0; s < 8; s++) none &= !said[s];
  bool begins = (first && !(hold && none)) || (blow && !((hold || over) && battle_fx_whole(sk)));
  we_ = e, ws_ = falls(w1), wb_ = struck(w1), wd_ = dodged(w1);
  if (!battle_fx_hurts(sk)) return;
  if (!slow) orig = true;
  if (slow && begins) slow--;
  if (slow) return;                       // (the numbers come with the game's words then)
  if (!hold && joy) stale = true;
  if (begins) {
    memset(said, 0, sizeof said);
    over = false;
    // the effect starts: the copy was right so far, or a new one is made (a C call may be half way
    // through a wait: then at the first frame without)
    if (!((on || b->ready) && !stale && (!b->f0 || b->f0 == f))) on = false, memset(b, 0, sizeof *b), b->f0 = f, b->skill = sk;
    calls = ran = 0;
    hold = true, battle_ahead_stat.actions++;
  } else if (!on && !hold && !over && !b->ready && sub == 1 && step >= 1 && step < 14 && !hook_c_busy()) arm(gb, w1, 0);
  if (hold && !on && !b->ready && !hook_c_busy()) arm(gb, w1, b->f0 ? b->f0 : f);
  if (hold && b->f0 && f - b->f0 > LONGEST) hold = on = false, over = true;
  if (hold && b->ready) {
    for (int i = 0; i < b->n; i++) b->ev[i].seen |= said[b->ev[i].s];
    bool all = true;
    for (int i = 0; i < b->n; i++) all &= b->ev[i].seen;
    if (all) hold = false, over = true;
  }
  if (!on || b->ready || (stale && !hold)) return;

  double t0 = now_ms();
  hook_c_suppress(1);                     // (a parked C call of the game's stays as it is)
  bool active = hook_active;
  uint64_t end = hook_frame_end;
  uint32_t ring = gb->apu.ring_r;
  gb_state_save(gb, own);
  gb_state_load(gb, copy, gb_state_size());
  hook_active = false, gb_blind = true;
  for (int k = 0; k < 24; k++) {
    gb->joy = 0;
    if (text) instant_text_step(gb);
    gb_run_frame(gb);
    ran++;
    if (!look(gb)) { on = false; if (b->f0) b->ready = true; else over = true; break; }
    double used = now_ms() - t0;
    if (ms < 0 ? k + 1 >= -ms : used + used / (k + 1) > ms) break;
  }
  if (hold && ++calls == 12 && !b->ready && ran < 24) hold = on = false, over = true, slow = 10;
  gb_state_save(gb, copy);
  gb_state_load(gb, own, gb_state_size());
  gb->apu.ring_r = ring;
  hook_active = active, gb_blind = false, hook_frame_end = end;
  hook_c_suppress(-1);
  double used = now_ms() - t0;
  if (used > battle_ahead_stat.ms) battle_ahead_stat.ms = used;
}
