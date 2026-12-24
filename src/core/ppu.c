// The PPU's timing: modes, LY, STAT interrupts, and when each line is drawn.
// Adapted from the Oracles port's engine (kirby-letsgo/oracles-decomp, GPL-3.0).
#include "core/gb.h"
#include "core/tick.h"
#include <string.h>

static void set_mode(GB *gb, uint8_t mode) {
  gb->ppu_mode = mode;
  IO(R_STAT) = (uint8_t)((IO(R_STAT) & 0xfc) | mode);
}

void ppu_update_stat(GB *gb) {
  bool lyc = ppu_ly_read(gb) == IO(R_LYC);
  IO(R_STAT) = (uint8_t)((IO(R_STAT) & 0xfb) | (lyc ? 4 : 0));
  uint8_t s = IO(R_STAT);
  bool line = (gb->ppu_mode == 0 && (s & 0x08)) || (gb->ppu_mode == 1 && (s & 0x10)) ||
              (gb->ppu_mode == 2 && (s & 0x20)) || (lyc && (s & 0x40));
  if (line && !gb->stat_line) IO(R_IF) |= INT_STAT;
  gb->stat_line = line;
}

void ppu_write_lcdc(GB *gb, uint8_t v) {
  bool was_on = IO(R_LCDC) & 0x80;
  IO(R_LCDC) = v;
  if (was_on && !(v & 0x80)) {
    IO(R_LY) = 0;
    gb->ppu_dot = 0;
    gb->window_line = 0;
    gb->stat_line = false;
    set_mode(gb, 0);
    for (int i = 0; i < FB_W * FB_H; i++) gb->framebuffer[i] = 0x7fff;
  } else if (!was_on && (v & 0x80)) {
    IO(R_LY) = 0;
    gb->ppu_dot = 0;
    gb->window_line = 0;
    gb->first_line_after_enable = true;
    set_mode(gb, 0);
    ppu_update_stat(gb);
  }
}

static int mode3_length(const GB *gb) {
  const uint8_t *io = gb->mem + 0xff00, *oam = gb->mem + 0xfe00;
  uint8_t lcdc = io[R_LCDC], ly = io[R_LY], scx = io[R_SCX], wx = io[R_WX], wy = io[R_WY];
  int len = 172 + (scx & 7);
  bool win = (lcdc & 0x20) && ly >= wy && wx <= 166;
  if (win) len += 6;
  if (!(lcdc & 0x02) || gb->first_line_after_enable) return len;
  int h = (lcdc & 0x04) ? 16 : 8;
  int xs[10], n = 0, cnt = 0;
  for (int i = 0; i < 40 && cnt < 10; i++) {
    int sy = oam[i * 4] - 16;
    if (ly >= sy && ly < sy + h) { cnt++; if (oam[i * 4 + 1] < 168) xs[n++] = oam[i * 4 + 1]; }
  }
  for (int i = 1; i < n; i++) { int v = xs[i], j = i - 1; while (j >= 0 && xs[j] > v) { xs[j + 1] = xs[j]; j--; } xs[j + 1] = v; }
  int last_tile = -1000;
  for (int i = 0; i < n; i++) {
    int x = xs[i];
    if (x == 0) { len += 11; continue; }
    int col = (win && x - 8 >= wx - 7) ? x - wx - 1 : x + scx;
    int tile = (col >> 3) + ((win && x - 8 >= wx - 7) ? 100000 : 0);
    len += 6;
    if (tile != last_tile) { int pen = 5 - (col & 7); if (pen > 0) len += pen; last_tile = tile; }
  }
  return len;
}

void ppu_tick(GB *gb, int dots) {
  if (!(IO(R_LCDC) & 0x80)) return;
  if (ppu_quiet_span(gb, gb->ppu_dot + dots)) { gb->ppu_dot += dots; return; }
  ppu_tick_dots(gb, dots);
}

void ppu_tick_dots(GB *gb, int dots) {
  for (int i = 0; i < dots; i++) {
    if (++gb->ppu_dot == (gb->first_line_after_enable ? 452 : 456)) {
      gb->ppu_dot = 0;
      gb->first_line_after_enable = false;
      if (++IO(R_LY) == 154) { IO(R_LY) = 0; gb->window_line = 0; }
    }
    uint8_t ly = IO(R_LY);
    int d = gb->ppu_dot;
    bool first = gb->first_line_after_enable;
    int m2_end = first ? 80 : 82;
    if (ly < 144 && d == m2_end) gb->mode3_end = m2_end + mode3_length(gb);
    if (!first && d < 2) {
      if (ly == 144 && d == 0) IO(R_IF) |= INT_VBLANK;
      uint8_t s = IO(R_STAT);
      bool lyc_new = ppu_ly_read(gb) == IO(R_LYC);
      bool line = (gb->ppu_mode == 0 && (s & 0x08)) || (gb->ppu_mode == 1 && (s & 0x10)) ||
                  (gb->ppu_mode == 2 && (s & 0x20)) || (lyc_new && (s & 0x40));
      if (line && !gb->stat_line) IO(R_IF) |= INT_STAT;
      gb->stat_line = line;
      continue;
    }
    uint8_t mode = ly >= 144 ? 1 : d < m2_end ? (first ? 0 : 2) : d < gb->mode3_end ? 3 : 0;
    if (mode != gb->ppu_mode) {
      set_mode(gb, mode);
      if (mode == 0 && d >= m2_end) {
        render_scanline(gb);
        if (gb->hdma_active) gb->hdma_chunk_pending = true;
      } else if (mode == 1) {
        memcpy(gb->frame, gb->framebuffer, sizeof gb->frame);
        gb->frame_ready = true;
        gb->frame_count++;
      }
    }
    ppu_update_stat(gb);
  }
}
