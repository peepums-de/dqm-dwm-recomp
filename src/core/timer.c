// The timer (DIV, TIMA). From the Oracles port's engine (kirby-letsgo/oracles-decomp, GPL-3.0).
#include "core/gb.h"
#include "core/tick.h"

static void tima_inc(GB *gb) {
  if (++IO(R_TIMA) == 0) gb->tima_reload = 1;
}

// The CPU accesses the timer at the start of its M-cycle, before the timer's step in that cycle
// (tw_, tr_, th_, thr_, dv_ ROMs: SameBoy and GBHawk), while gb_tick steps the timer before the
// access. timer_tick keeps the state from before its step; reads see it, and writes apply to it and
// redo the step. The state only lives from a step to the access in the same M-cycle, so it stays out of
// the GB struct (and out of save states). One thread runs the machine (the game's), so it is a plain
// global: as _Thread_local it was a call into the C library on every machine cycle on Android below
// API 29 (emulated TLS: __emutls_get_address and pthread_getspecific, 5% of the app's time).
// The step itself is timer_tick_inline (core/tick.h), which gb_tick runs every machine cycle.
TimerPre timer_pre;
#define pre timer_pre

void timer_tick(GB *gb) { timer_tick_inline(gb); }

uint8_t timer_io_read(GB *gb, uint8_t r) {
  return r == R_DIV ? pre.div >> 8 : pre.tima;
}

void timer_io_write(GB *gb, uint8_t r, uint8_t v) {
  gb->div_counter = pre.div;
  IO(R_TIMA) = pre.tima;
  gb->tima_reload = pre.reload;
  IO(R_IF) = (IO(R_IF) & ~INT_TIMER) | pre.if_timer;
  if (r == R_DIV) timer_write_div(gb);
  else if (r == R_TAC) timer_write_tac(gb, v);
  else if (r == R_TMA) { IO(R_TMA) = v; if (gb->tima_reload == 2) IO(R_TIMA) = v; }
  else if (gb->tima_reload != 2) { IO(R_TIMA) = v; gb->tima_reload = 0; }
  timer_tick(gb);
}

void timer_write_div(GB *gb) {
  uint16_t old = gb->div_counter;
  gb->div_counter = 0;
  if (timer_bit(old, IO(R_TAC))) tima_inc(gb);
}

void timer_write_tac(GB *gb, uint8_t v) {
  bool was = timer_bit(gb->div_counter, IO(R_TAC));
  IO(R_TAC) = v & 7;
  if (was && !timer_bit(gb->div_counter, IO(R_TAC))) tima_inc(gb);
}
