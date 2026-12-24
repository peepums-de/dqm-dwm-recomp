// One machine cycle of the clock, written so that the usual cycle (nothing happens but counters
// moving) is a few dozen instructions in one function with no calls: gb_tick (gb.c) is this body.
// What each part does is exactly what timer.c, ppu.c and apu.c did when gb_tick called them one
// after the other; the rare cycles go to the same code as before (ppu_tick_dots).
#ifndef DWM_CORE_TICK_H
#define DWM_CORE_TICK_H
#include "core/gb.h"

// The timer's state from before its step in this cycle (timer.c says why reads and writes need it).
// One thread runs the machine, so it is a plain global: as _Thread_local it was a call into the C
// library on every machine cycle on Android below API 29 (emulated TLS).
typedef struct { uint16_t div; uint8_t tima, if_timer; int reload; } TimerPre;
extern TimerPre timer_pre;

static inline bool timer_bit(uint16_t counter, uint8_t tac) {
  static const uint8_t tac_bit[4] = {9, 3, 5, 7};
  return (tac & 4) && ((counter >> tac_bit[tac & 3]) & 1);
}

static inline void timer_tick_inline(GB *gb) {
  uint8_t *io = gb->mem + 0xff00;
  uint16_t old = gb->div_counter;
  timer_pre.div = old;
  timer_pre.tima = io[R_TIMA];
  timer_pre.reload = gb->tima_reload;
  timer_pre.if_timer = io[R_IF] & INT_TIMER;
  if (gb->tima_reload == 1) {
    io[R_TIMA] = io[R_TMA];
    io[R_IF] |= INT_TIMER;
    gb->tima_reload = 2;
  } else if (gb->tima_reload == 2) {
    gb->tima_reload = 0;
  }
  uint16_t now = (uint16_t)(old + 4);
  gb->div_counter = now;
  uint8_t tac = io[R_TAC];
  if (timer_bit(old, tac) && !timer_bit(now, tac) && ++io[R_TIMA] == 0) gb->tima_reload = 1;
}

// Most dots change nothing in the PPU but the dot counter: the mode stays, no line begins or ends,
// and STAT and its interrupt line already say what they would be set to. Such a span is taken in
// one step. It is checked, not assumed: the dots after `ppu_dot` up to `to` must all be past a
// line's first five (LY, the vertical blank, mode 2 and line 153's LY of 0 come there), before its
// end, not the dot mode 3's length is worked out on (m2_end), all in the one mode the PPU is in now,
// with STAT's LYC bit and the interrupt line as ppu_update_stat would leave them. Anything else goes
// dot by dot (ppu_tick_dots).
static inline bool ppu_quiet_span(const GB *gb, int to) {
  int d = gb->ppu_dot;
  bool first = gb->first_line_after_enable;
  if (d < 4 || to >= (first ? 452 : 456)) return false;
  const uint8_t *io = gb->mem + 0xff00;
  uint8_t ly = io[R_LY], mode;
  int m2_end = first ? 80 : 82;
  if (ly >= 144) mode = 1;
  else if (to < m2_end) mode = first ? 0 : 2;
  else if (d < m2_end) return false;
  else if (to < gb->mode3_end) mode = 3;
  else if (d + 1 >= gb->mode3_end) mode = 0;
  else return false;
  if (mode != gb->ppu_mode) return false;
  uint8_t s = io[R_STAT];
  bool lyc = (ly == 153 ? 0 : ly) == io[R_LYC];        // ppu_ly_read from dot 4 on
  bool line = (mode == 0 && (s & 0x08)) || (mode == 1 && (s & 0x10)) || (mode == 2 && (s & 0x20)) || (lyc && (s & 0x40));
  return lyc == ((s & 0x04) != 0) && line == gb->stat_line;
}

static inline void gb_tick_inline(GB *gb) {
  timer_tick_inline(gb);
  int dots = gb->double_speed ? 2 : 4;
  if (gb->mem[0xff00 + R_LCDC] & 0x80) {
    if (ppu_quiet_span(gb, gb->ppu_dot + dots)) gb->ppu_dot += dots;
    else ppu_tick_dots(gb, dots);
  }
  // the sound unit runs these dots when somebody next looks at it (gb_apu_sync): nothing it does
  // reaches the rest of the machine before that
  if (!gb_blind) gb->apu_lag += dots;
  if (link_partner.wait) link_partner_tick(gb, dots);
  gb->cycles += (uint64_t)dots;
  gb->mcycles++;
}
#endif
