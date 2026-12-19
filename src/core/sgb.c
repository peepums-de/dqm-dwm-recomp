// Super Game Boy borders: see sgb.h.
#include "core/sgb.h"
#include "hooks/hooks.h"
#include <string.h>

bool sgb_listening;

static SgbBorder *cur;           // the border the running LoadSGBBorder call fills
static uint8_t packet[16 * 7];   // a command: up to 7 packets of 16 bytes
static int packet_no, bit_no;    // the packet being received, and the bit within it
static bool in_packet, armed;

// --- the screen, as the SGB reads it during a transfer ----------------------------------------------

// The colour (0-3, after BGP) of background pixel (x, y) of the picture.
static int bg_shade(GB *gb, int x, int y) {
  uint8_t lcdc = IO(R_LCDC);
  const uint8_t *vram = gb_vram_bank(gb, 0);
  int px = (x + IO(R_SCX)) & 255, py = (y + IO(R_SCY)) & 255;
  uint16_t map = (lcdc & 0x08) ? 0x1c00 : 0x1800;
  uint8_t tile = vram[map + (py / 8) * 32 + px / 8];
  uint16_t data = (lcdc & 0x10) ? (uint16_t)(tile * 16) : (uint16_t)(0x1000 + (int8_t)tile * 16);
  uint8_t lo = vram[data + (py & 7) * 2], hi = vram[data + (py & 7) * 2 + 1];
  int bit = 7 - (px & 7);
  int c = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
  return (IO(R_BGP) >> (c * 2)) & 3;
}

// The 4 KB a transfer sends: the screen's first 256 tiles in reading order (20 per row), each
// turned back into the 16 bytes of a Game Boy tile.
static void read_screen(GB *gb, uint8_t *out) {
  for (int t = 0; t < 256; t++) {
    int tx = (t % 20) * 8, ty = (t / 20) * 8;
    for (int r = 0; r < 8; r++) {
      uint8_t lo = 0, hi = 0;
      for (int b = 0; b < 8; b++) {
        int s = bg_shade(gb, tx + b, ty + r);
        lo = (uint8_t)(lo | ((s & 1) << (7 - b)));
        hi = (uint8_t)(hi | ((s >> 1) << (7 - b)));
      }
      out[t * 16 + r * 2] = lo;
      out[t * 16 + r * 2 + 1] = hi;
    }
  }
}

static void run_command(GB *gb) {
  if (!cur) return;
  uint8_t data[4096];
  switch (packet[0] >> 3) {
  case 0x13:   // CHR_TRN: 128 border tiles
    read_screen(gb, data);
    memcpy(cur->tiles + (packet[1] & 1) * 4096, data, 4096);
    cur->have |= (packet[1] & 1) ? 2 : 1;
    break;
  case 0x14:   // PCT_TRN: the map, then palettes 4-7
    read_screen(gb, data);
    for (int i = 0; i < 32 * 32; i++) cur->map[i] = (uint16_t)(data[i * 2] | data[i * 2 + 1] << 8);
    for (int p = 0; p < 4; p++)
      for (int c = 0; c < 16; c++) cur->pal[p][c] = (uint16_t)(data[0x800 + (p * 16 + c) * 2] | data[0x801 + (p * 16 + c) * 2] << 8);
    cur->have |= 4;
    break;
  default: break;   // palettes, masks, sound: not needed for the border
  }
}

// The SGB's serial protocol on P14/P15: a reset pulse (both low) starts a packet, then each bit is
// one line pulled low (P14 low = 0, P15 low = 1) followed by both high; after 128 bits a 0 bit
// ends the packet. The first byte's low 3 bits say how many packets the command has.
void sgb_joyp_write(GB *gb, uint8_t v) {
  switch (v & 0x30) {
  case 0x00:
    in_packet = true;
    bit_no = 0;
    armed = false;
    memset(packet + packet_no * 16, 0, 16);
    break;
  case 0x30:
    armed = true;
    break;
  case 0x10: case 0x20: {
    if (!in_packet || !armed) break;
    armed = false;
    int one = (v & 0x30) == 0x10;
    if (bit_no < 128) {
      if (one) packet[packet_no * 16 + bit_no / 8] |= (uint8_t)(1 << (bit_no & 7));
      bit_no++;
      break;
    }
    in_packet = false;   // the stop bit
    int total = packet[0] & 7;
    if (total == 0) { packet_no = 0; break; }
    if (++packet_no >= total) {
      run_command(gb);
      packet_no = 0;
    }
    break;
  }
  }
}

// --- running the game's LoadSGBBorder ---------------------------------------------------------------

#define LOAD_SGB_BORDER 0x1c89
#define FRAME_MCYCLES (70224 / 4)

// Calls a home-bank routine with A = a, as if the code at the current PC had called it, and runs
// until it returns. Interrupts keep running as usual.
static bool call_routine(GB *gb, uint16_t addr, uint8_t a, int max_frames) {
  uint16_t ret = gb->pc, sp = gb->sp;
  gb->halted = false;
  gb->sp = (uint16_t)(sp - 2);
  bus_write(gb, gb->sp, (uint8_t)ret);
  bus_write(gb, (uint16_t)(gb->sp + 1), (uint8_t)(ret >> 8));
  gb->pc = addr;
  gb->a = a;
  uint64_t end = gb->mcycles + (uint64_t)max_frames * FRAME_MCYCLES;
  while (gb->mcycles < end) {
    gb_step(gb);
    if (gb->pc == ret && gb->sp == sp) return true;
  }
  return false;
}

int sgb_capture_borders(GB *gb, SgbBorder out[SGB_BORDERS]) {
  HookMode mode = hooks_mode();
  hooks_init(HOOK_OFF);
  memset(out, 0, sizeof(SgbBorder) * SGB_BORDERS);
  gb_reset(gb);
  // past the start-up code, with interrupts on (the transfers wait for the screen)
  for (int f = 0; f < 120; f++) gb_run_frame(gb);
  int complete = 0;
  sgb_listening = true;
  for (int n = 0; n < SGB_BORDERS; n++) {
    cur = &out[n];
    packet_no = 0;
    in_packet = armed = false;
    gb->mem[W_IS_SGB] = 1;
    gb->mem[W_SGB_BORDER] = 0xff;
    // the transfers write tiles and map through $8000-$9fff: video memory bank 0
    io_write(gb, R_VBK, 0);
    if (call_routine(gb, LOAD_SGB_BORDER, (uint8_t)n, 600) && out[n].have == 7) complete++;
  }
  sgb_listening = false;
  cur = NULL;
  gb_reset(gb);
  hooks_init(mode);
  return complete;
}

// --- drawing -----------------------------------------------------------------------------------------

void sgb_border_rgba(const SgbBorder *b, uint8_t *rgba) {
  memset(rgba, 0, SGB_W * SGB_H * 4);
  for (int ty = 0; ty < SGB_H / 8; ty++)
    for (int tx = 0; tx < SGB_W / 8; tx++) {
      uint16_t e = b->map[ty * 32 + tx];
      const uint8_t *t = b->tiles + (e & 0xff) * 32;
      int pal = ((e >> 10) & 7) - 4;
      if (pal < 0) pal = 0;
      for (int r = 0; r < 8; r++) {
        int row = (e & 0x8000) ? 7 - r : r;
        uint8_t p0 = t[row * 2], p1 = t[row * 2 + 1], p2 = t[16 + row * 2], p3 = t[17 + row * 2];
        for (int x = 0; x < 8; x++) {
          int bit = (e & 0x4000) ? x : 7 - x;
          int c = ((p0 >> bit) & 1) | ((p1 >> bit) & 1) << 1 | ((p2 >> bit) & 1) << 2 | ((p3 >> bit) & 1) << 3;
          if (!c) continue;
          uint16_t col = b->pal[pal][c];
          uint8_t *o = rgba + ((ty * 8 + r) * SGB_W + tx * 8 + x) * 4;
          int R = col & 31, G = (col >> 5) & 31, B = (col >> 10) & 31;
          o[0] = (uint8_t)(R << 3 | R >> 2);
          o[1] = (uint8_t)(G << 3 | G >> 2);
          o[2] = (uint8_t)(B << 3 | B >> 2);
          o[3] = 255;
        }
      }
    }
}
