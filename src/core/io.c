#include <stdio.h>
#include <stdlib.h>
// The IO registers at $ff00-$ff7f and their side effects on the timer, PPU, APU, DMA and banks.
// Adapted from the Oracles port's engine (kirby-letsgo/oracles-decomp, GPL-3.0).
#include "core/gb.h"
#include "core/sgb.h"
#include "hooks/ff_music.h"

unsigned gb_sound_resets;

static uint8_t joypad_read(const GB *gb) {
  uint8_t sel = gb->mem[0xff00 + R_P1] & 0x30;
  uint8_t lines = 0x0f;
  if (!(sel & 0x10)) lines &= (uint8_t)~(gb->joy >> 4);
  if (!(sel & 0x20)) lines &= (uint8_t)~(gb->joy & 0x0f);
  return (uint8_t)(0xc0 | sel | (lines & 0x0f));
}

LinkPartner link_partner;

// one byte at the game's 8192 Hz clock: 8 bits of 512 dots
#define LINK_BYTE_DOTS 4096

static void link_sc_write(GB *gb, uint8_t v) {
  LinkPartner *lp = &link_partner;
  lp->wait = 0;                       // a new write ends whatever was pending (00:127f)
  if (!(v & 0x80)) return;
  uint8_t x = IO(R_SB);
  if (v & 1) {
    lp->reply = x == 0xf0 ? 0xf2 : x == 0xf1 ? 0xf3 : x == 0xf5 ? 0xf5 : 0xf8;
    lp->echo = false;
    lp->last_x = x;
    lp->wait = LINK_BYTE_DOTS;
  } else if (x == 0xf9) {
    lp->echo = true;                  // decided when it ends: the menu state may change meanwhile
    lp->wait = LINK_BYTE_DOTS;
  }
}

void link_partner_tick(GB *gb, int dots) {
  LinkPartner *lp = &link_partner;
  if ((lp->wait -= dots) > 0) return;
  lp->wait = 0;
  uint8_t r = lp->reply;
  if (lp->echo) {
    r = lp->last_x;
    if (gb->mem[0xc88a] == 0)
      for (int i = 0; i < lp->nover; i++)
        if (gb->mem[0xc88b] == lp->over[i].mode && gb->mem[0xc8d2] == lp->over[i].state) r = lp->over[i].reply;
  }
  IO(R_SB) = r;
  IO(R_SC) &= 0x7f;
  IO(R_IF) |= INT_SERIAL;
  lp->replies++;
}

int io_log_real = 1;      // DWM_STAT_LOG: a read the program made (not the hooks' own syncs)

uint8_t io_read(GB *gb, uint8_t r) {
  switch (r) {
  case R_P1: return joypad_read(gb);
  case R_SB: return IO(R_SB);
  case R_SC: return IO(R_SC) | 0x7c;
  case R_DIV: case R_TIMA: return timer_io_read(gb, r);
  case R_TMA: return IO(r);
  case R_TAC: return IO(R_TAC) | 0xf8;
  case R_IF: return IO(R_IF) | 0xe0;
  case R_LY: return ppu_ly_read(gb);
  case R_LCDC: case R_SCY: case R_SCX: case R_LYC: case R_DMA:
  case R_BGP: case R_OBP0: case R_OBP1: case R_WY: case R_WX: return IO(r);
  case R_STAT: {
    // DWM_STAT_LOG=FROM:TO (frames): each STAT read with the machine cycle and LY (research)
    static int on = -1;
    static long from, to;
    if (on < 0) { const char *e = getenv("DWM_STAT_LOG"); on = e && sscanf(e, "%ld:%ld", &from, &to) == 2; }
    if (on && io_log_real && (long)gb->frame_count >= from && (long)gb->frame_count <= to)
      fprintf(stderr, "S %llu %02x ly %d pc %04x\n", (unsigned long long)gb->mcycles, IO(R_STAT) | 0x80, IO(R_LY), gb->pc);
    return IO(R_STAT) | 0x80;
  }
  case R_KEY1: return (uint8_t)((gb->double_speed ? 0x80 : 0) | (gb->speed_armed ? 1 : 0) | 0x7e);
  case R_VBK: return 0xfe | (IO(R_VBK) & 1);
  case R_HDMA1: case R_HDMA2: case R_HDMA3: case R_HDMA4: return 0xff;
  case R_HDMA5: return (uint8_t)((gb->hdma_active ? 0 : 0x80) | ((gb->hdma_len - 1) & 0x7f));
  case R_RP: return 0x3e | (IO(R_RP) & 0xc1);
  case R_BCPS: return IO(R_BCPS) | 0x40;
  case R_BCPD: return gb->bg_pal[IO(R_BCPS) & 0x3f];
  case R_OCPS: return IO(R_OCPS) | 0x40;
  case R_OCPD: return gb->ob_pal[IO(R_OCPS) & 0x3f];
  case R_OPRI: return IO(R_OPRI) | 0xfe;
  case R_SVBK: return 0xf8 | (IO(R_SVBK) & 7);
  default:
    if (r >= 0x10 && r <= 0x3f) { gb_apu_sync(gb); return apu_read(&gb->apu, r); }
    return 0xff;
  }
}

// Every register as io_read gives it, into out[0x80]: the hook layer shows them all to each converted
// routine (hooks.c io_sync_in), hundreds of times a frame. Most are the stored byte with some bits
// set, or $ff; the ones worked out when read go through io_read itself. io_read_all must stay
// io_read's twin: `dwm-headless --statelog` compares the two on every frame.
void io_read_all(GB *gb, uint8_t *out) {
  // each register is (the stored byte & keep) | set, except the ones io_read works out (`worked`):
  // $ff for what io_read does not know is keep 0, set $ff
  static uint8_t keep[0x80], set[0x80];
  static const uint8_t worked[] = {R_P1, R_DIV, R_TIMA, R_LY, R_STAT, R_KEY1, R_HDMA5, R_BCPD, R_OCPD};
  static bool ready;
  if (!ready) {
    for (int r = 0; r < 0x80; r++) keep[r] = 0, set[r] = 0xff;
    static const struct { uint8_t r, keep, set; } plain[] = {
      {R_SB, 0xff, 0}, {R_SC, 0xff, 0x7c}, {R_TMA, 0xff, 0}, {R_TAC, 0xff, 0xf8}, {R_IF, 0xff, 0xe0},
      {R_LCDC, 0xff, 0}, {R_SCY, 0xff, 0}, {R_SCX, 0xff, 0}, {R_LYC, 0xff, 0}, {R_DMA, 0xff, 0}, {R_BGP, 0xff, 0},
      {R_OBP0, 0xff, 0}, {R_OBP1, 0xff, 0}, {R_WY, 0xff, 0}, {R_WX, 0xff, 0}, {R_BCPS, 0xff, 0x40}, {R_OCPS, 0xff, 0x40},
      {R_VBK, 0x01, 0xfe}, {R_RP, 0xc1, 0x3e}, {R_OPRI, 0xff, 0xfe}, {R_SVBK, 0x07, 0xf8}};
    for (size_t i = 0; i < sizeof plain / sizeof plain[0]; i++) keep[plain[i].r] = plain[i].keep, set[plain[i].r] = plain[i].set;
    ready = true;
  }
  const uint8_t *io = gb->mem + 0xff00;
  for (int r = 0; r < 0x80; r++) out[r] = (uint8_t)((io[r] & keep[r]) | set[r]);
  for (size_t i = 0; i < sizeof worked; i++) out[worked[i]] = io_read(gb, worked[i]);
  gb_apu_sync(gb);
  apu_read_all(&gb->apu, out + 0x10);
}

void io_write(GB *gb, uint8_t r, uint8_t v) {
  switch (r) {
  case R_P1:
    IO(R_P1) = v & 0x30;
    if (sgb_listening) sgb_joyp_write(gb, v);
    return;
  case R_SB: IO(R_SB) = v; return;
  case R_SC:
    // no link partner: a transfer this side clocks ends at once with $ff received
    IO(R_SC) = v & 0x83;
    if (link_partner.on) { link_sc_write(gb, v); return; }
    if ((v & 0x81) == 0x81) {
      IO(R_SB) = 0xff;
      IO(R_SC) &= 0x7f;
      IO(R_IF) |= INT_SERIAL;
    }
    return;
  case R_DIV: case R_TIMA: case R_TMA: case R_TAC: timer_io_write(gb, r, v); return;
  case R_IF: IO(R_IF) = v & 0x1f; return;
  case R_LCDC: ppu_write_lcdc(gb, v); return;
  case R_STAT: IO(R_STAT) = (uint8_t)((IO(R_STAT) & 0x07) | (v & 0x78)); ppu_update_stat(gb); return;
  case R_LY: return;
  case R_LYC: IO(R_LYC) = v; ppu_update_stat(gb); return;
  case R_DMA: IO(R_DMA) = v; oam_dma(gb, v); return;
  case R_KEY1: gb->speed_armed = v & 1; return;
  case R_VBK: IO(R_VBK) = v & 1; gb_map_vram(gb, v & 1); return;
  case R_BOOT: return;
  case R_HDMA1: case R_HDMA2: case R_HDMA3: case R_HDMA4: IO(r) = v; return;
  case R_HDMA5: hdma5_write(gb, v); return;
  case R_BCPS: IO(R_BCPS) = v & 0xbf; return;
  case R_BCPD: {
    uint8_t i = IO(R_BCPS) & 0x3f;
    gb->bg_pal[i] = v;
    if (IO(R_BCPS) & 0x80) IO(R_BCPS) = (uint8_t)(0x80 | ((i + 1) & 0x3f));
    return;
  }
  case R_OCPS: IO(R_OCPS) = v & 0xbf; return;
  case R_OCPD: {
    uint8_t i = IO(R_OCPS) & 0x3f;
    gb->ob_pal[i] = v;
    if (IO(R_OCPS) & 0x80) IO(R_OCPS) = (uint8_t)(0x80 | ((i + 1) & 0x3f));
    return;
  }
  case R_SVBK: IO(R_SVBK) = v & 7; gb_map_wram(gb, v & 7); return;
  default:
    if (r == 0x26) gb_sound_resets++;    // (only InitSound writes it)
    if (r >= 0x10 && r <= 0x3f) { gb_apu_sync(gb); apu_write(&gb->apu, r, v); return; }
    IO(r) = v;
    return;
  }
}

// OAM DMA (instant) and the HDMA/GDMA engines.
void oam_dma(GB *gb, uint8_t page) {
  uint16_t src = (uint16_t)page << 8;
  for (int i = 0; i < 160; i++) OAM[i] = bus_read(gb, (uint16_t)(src + i));
}

static void hdma_copy(GB *gb, int bytes) {
  for (int i = 0; i < bytes; i++)
    gb->mem[0x8000 + ((gb->hdma_dst + i) & 0x1fff)] = bus_read(gb, (uint16_t)(gb->hdma_src + i));
  gb->hdma_src = (uint16_t)(gb->hdma_src + bytes);
  gb->hdma_dst = (uint16_t)(gb->hdma_dst + bytes);
}

void bus_hdma_chunk(GB *gb) {
  if (!gb->hdma_active) return;
  hdma_copy(gb, 16);
  int stall = gb->double_speed ? 16 : 8;
  for (int i = 0; i < stall; i++) gb_tick(gb);
  if (--gb->hdma_len == 0) gb->hdma_active = false;
}

void hdma5_write(GB *gb, uint8_t v) {
  if (gb->hdma_active && !(v & 0x80)) { gb->hdma_active = false; gb->hdma_len = (uint8_t)((v & 0x7f) + 1); return; }
  gb->hdma_src = (uint16_t)(((IO(R_HDMA1) << 8) | IO(R_HDMA2)) & 0xfff0);
  gb->hdma_dst = (uint16_t)(((IO(R_HDMA3) << 8) | IO(R_HDMA4)) & 0x1ff0);
  gb->hdma_len = (uint8_t)((v & 0x7f) + 1);
  if (v & 0x80) { gb->hdma_active = true; return; }
  hdma_copy(gb, gb->hdma_len * 16);
  int stall = gb->hdma_len * (gb->double_speed ? 16 : 8) + 1;
  for (int i = 0; i < stall; i++) gb_tick(gb);
  gb->hdma_len = 0;
  gb->hdma_active = false;
  gb->irq_delay = true;
}
