#include <stdlib.h>
// The machine: start-up state, the clock, banks, the save RAM and save states.
// Adapted from the Oracles port's engine (kirby-letsgo/oracles-decomp, GPL-3.0).
#include "core/gb.h"
#include "core/tick.h"
#include "hooks/hooks.h"
#include <stdio.h>
#include <string.h>

uint8_t gb_mem[0x10000];

void gb_init(GB *gb) {
  memset(gb, 0, sizeof *gb);
  gb->mem = gb_mem;
}

bool gb_load_rom(GB *gb, const uint8_t *rom, size_t size) {
  if (size < 0x8000 || (size & 0x3fff)) return false;
  switch (rom[0x147]) {
  case 0x00: gb->mbc = MBC_NONE; break;
  case 0x01: case 0x02: case 0x03: gb->mbc = MBC_1; break;
  case 0x19: case 0x1a: case 0x1b: case 0x1c: case 0x1d: case 0x1e: gb->mbc = MBC_5; break;
  default: return false;
  }
  static const size_t ram_sizes[] = {0, 0, 0x2000, 0x8000, 0x20000, 0x10000};
  uint8_t rs = rom[0x149];
  gb->rom = rom;
  gb->rom_size = size;
  gb->eram_size = rs < 6 ? ram_sizes[rs] : 0;
  if (gb->eram_size > sizeof gb->eram) gb->eram_size = sizeof gb->eram;
  return true;
}

// ---------------------------------------------------------------------------------------------
// Banks. gb_mem holds the mapped bank of each banked area; the stores hold the rest.

uint8_t *gb_vram_bank(GB *gb, int bank) {
  bank &= 1;
  return bank == gb->vram_mapped ? gb->mem + 0x8000 : gb->vram[bank];
}

uint8_t *gb_wram_bank(GB *gb, int bank) {
  bank &= 7;
  if (bank == 0) return gb->mem + 0xc000;
  return bank == gb->wram_mapped ? gb->mem + 0xd000 : gb->wram[bank];
}

static int eram_banks(const GB *gb) { return gb->eram_size ? (int)((gb->eram_size + 0x1fff) / 0x2000) : 1; }

uint8_t *gb_eram_bank(GB *gb, int bank) {
  bank %= eram_banks(gb);
  return bank == gb->eram_mapped ? gb->mem + 0xa000 : gb->eram + bank * 0x2000;
}

void gb_map_vram(GB *gb, int bank) {
  bank &= 1;
  if (bank == gb->vram_mapped) return;
  memcpy(gb->vram[gb->vram_mapped], gb->mem + 0x8000, 0x2000);
  memcpy(gb->mem + 0x8000, gb->vram[bank], 0x2000);
  gb->vram_mapped = (uint8_t)bank;
}

void gb_map_wram(GB *gb, int bank) {
  bank &= 7;
  if (bank == 0) bank = 1;
  if (bank == gb->wram_mapped) return;
  memcpy(gb->wram[gb->wram_mapped], gb->mem + 0xd000, 0x1000);
  memcpy(gb->mem + 0xd000, gb->wram[bank], 0x1000);
  gb->wram_mapped = (uint8_t)bank;
}

void gb_map_eram(GB *gb) {
  int bank = gb->ram_bank % eram_banks(gb);
  if (bank == gb->eram_mapped) return;
  memcpy(gb->eram + gb->eram_mapped * 0x2000, gb->mem + 0xa000, 0x2000);
  memcpy(gb->mem + 0xa000, gb->eram + bank * 0x2000, 0x2000);
  gb->eram_mapped = (uint8_t)bank;
}

void gb_sync_stores(GB *gb) {
  memcpy(gb->vram[gb->vram_mapped], gb->mem + 0x8000, 0x2000);
  memcpy(gb->wram[gb->wram_mapped], gb->mem + 0xd000, 0x1000);
  memcpy(gb->eram + gb->eram_mapped * 0x2000, gb->mem + 0xa000, 0x2000);
}

void gb_load_stores(GB *gb) {
  memcpy(gb->mem + 0x8000, gb->vram[gb->vram_mapped], 0x2000);
  memcpy(gb->mem + 0xd000, gb->wram[gb->wram_mapped], 0x1000);
  memcpy(gb->mem + 0xa000, gb->eram + gb->eram_mapped * 0x2000, 0x2000);
}

size_t gb_sram_size(const GB *gb) { return gb->eram_size; }

void gb_sram_get(GB *gb, uint8_t *out) {
  gb_sync_stores(gb);
  memcpy(out, gb->eram, gb->eram_size);
}

void gb_sram_set(GB *gb, const uint8_t *in, size_t n) {
  if (n > gb->eram_size) n = gb->eram_size;
  memcpy(gb->eram, in, n);
  memcpy(gb->mem + 0xa000, gb->eram + gb->eram_mapped * 0x2000, 0x2000);
}

// ---------------------------------------------------------------------------------------------
// Start-up: the state the Game Boy Color's boot ROM leaves for a colour game.

void gb_reset(GB *gb) {
  const uint8_t *rom = gb->rom;
  size_t rom_size = gb->rom_size, eram_size = gb->eram_size;
  int mbc = gb->mbc;
  uint8_t eram[sizeof gb->eram];
  memcpy(eram, gb->eram, sizeof eram);                  // the battery keeps it
  memcpy(eram + gb->eram_mapped * 0x2000, gb->mem + 0xa000, 0x2000);

  memset(gb, 0, sizeof *gb);
  memset(gb_mem, 0, sizeof gb_mem);
  gb->mem = gb_mem;
  gb->rom = rom; gb->rom_size = rom_size; gb->eram_size = eram_size; gb->mbc = mbc;
  memcpy(gb->eram, eram, sizeof eram);
  memcpy(gb->mem + 0xa000, gb->eram, 0x2000);
  gb->rom_bank = 1;
  gb->wram_mapped = 1;
  gb->div_counter = 4;
  for (int i = 0; i < FB_W * FB_H; i++) gb->framebuffer[i] = gb->frame[i] = 0x7fff;
  apu_reset(&gb->apu);

  gb->a = 0x11; gb->f = 0x80; gb->b = 0x00; gb->c = 0x00;
  gb->d = 0xff; gb->e = 0x56; gb->h = 0x00; gb->l = 0x0d;
  gb->sp = 0xfffe; gb->pc = 0x0100;
  static const uint8_t init_io[][2] = {
    {R_P1, 0xcf}, {R_SC, 0x7f}, {R_TAC, 0xf8}, {R_LCDC, 0x91},
    {R_BGP, 0xfc}, {R_KEY1, 0x7e}, {R_VBK, 0x00}, {R_HDMA5, 0xff}, {R_SVBK, 0x00},
  };
  for (size_t i = 0; i < sizeof init_io / sizeof init_io[0]; i++) IO(init_io[i][0]) = init_io[i][1];
  IO(R_IF) = 0x01;
  IO(R_STAT) = 0x02;
  gb->ppu_mode = 2;
  gb->mode3_end = 254;
}

// ---------------------------------------------------------------------------------------------
// The clock: every M-cycle steps the timer and the PPU and counts the APU's dots (core/tick.h).

bool gb_blind;

void gb_tick(GB *gb) { gb_tick_inline(gb); }

void gb_apu_sync(GB *gb) {
  int dots = gb->apu_lag;
  if (!dots) return;
  gb->apu_lag = 0;
  apu_tick(&gb->apu, dots);
}

void gb_run_frame(GB *gb) {
  uint64_t limit = gb->cycles + FRAME_CYCLES * 2;
  bool lcd_on = IO(R_LCDC) & 0x80;
  if (!lcd_on) limit = gb->cycles + FRAME_CYCLES;
  gb->frame_ready = false;
  gb->glide_steps = 0;
  hook_frame_end = limit;             // a C call on the C stack parks there (hooks.c c_park)
  while (!gb->frame_ready && gb->cycles < limit && !gb->hung) {
    gb_step(gb);
    if (!lcd_on && (IO(R_LCDC) & 0x80)) { lcd_on = true; limit = hook_frame_end = gb->cycles + FRAME_CYCLES * 2; }
  }
  gb_apu_sync(gb);                    // the frame's sound, for whoever plays it
}

void gb_stop(GB *gb, const char *what) {
  snprintf(gb->stop_reason, sizeof gb->stop_reason, "%s at %02x:%04x (frame %llu, sp %04x)", what,
           gb->pc < 0x4000 || gb->pc >= 0x8000 ? 0 : (unsigned)gb->rom_bank, gb->pc,
           (unsigned long long)gb->frame_count, gb->sp);
  fprintf(stderr, "engine stopped: %s\n", gb->stop_reason);
  gb->hung = true;
}

// The vector is chosen after the high PC push, from IE as that push left it.
void cpu_dispatch_interrupt(GB *gb) {
  gb->irq_count++;
  {
    static int on = -1;
    static long from, to;
    if (on < 0) { const char *e = getenv("DWM_STAT_LOG"); on = e && sscanf(e, "%ld:%ld", &from, &to) == 2; }
    if (on && (long)gb->frame_count >= from && (long)gb->frame_count <= to)
      fprintf(stderr, "I %llu if %02x ie %02x pc %04x sp %04x\n", (unsigned long long)gb->mcycles, IO(R_IF), gb->mem[0xffff], gb->pc, gb->sp);
  }
  gb_tick(gb);
  gb_tick(gb);
  gb->ime = false;
  uint16_t pc = gb->pc;
  gb_tick(gb);
  gb_tick(gb); bus_write(gb, --gb->sp, pc >> 8);
  uint8_t pending = IE & IO(R_IF) & 0x1f;
  gb_tick(gb); bus_write(gb, --gb->sp, (uint8_t)pc);
  if (!pending) { gb->pc = 0; return; }
  int i = 0;
  while (!(pending & (1 << i))) i++;
  IO(R_IF) &= (uint8_t)~(1 << i);
  gb->pc = (uint16_t)(0x40 + i * 8);
}

void gb_speed_switch(GB *gb) {
  gb->speed_armed = false;
  gb->double_speed = !gb->double_speed;
  timer_write_div(gb);
  ppu_tick(gb, 12);
  for (int i = 0; i < 32769; i++) gb_tick(gb);
}

// ---------------------------------------------------------------------------------------------
// Save states: a header, the machine's fields, then the flat memory.

#define STATE_MAGIC "DWMS"
#define STATE_VERSION 1u

typedef struct { char magic[4]; uint32_t version, gb_bytes, mem_bytes; } StateHeader;

size_t gb_state_size(void) { return sizeof(StateHeader) + GB_STATE_BYTES + sizeof gb_mem; }

void gb_state_save(GB *gb, uint8_t *out) {
  gb_apu_sync(gb);
  gb_sync_stores(gb);
  StateHeader h = {{'D', 'W', 'M', 'S'}, STATE_VERSION, (uint32_t)GB_STATE_BYTES, (uint32_t)sizeof gb_mem};
  memcpy(out, &h, sizeof h);
  memcpy(out + sizeof h, gb, GB_STATE_BYTES);
  memcpy(out + sizeof h + GB_STATE_BYTES, gb_mem, sizeof gb_mem);
}

bool gb_state_load(GB *gb, const uint8_t *in, size_t n) {
  StateHeader h;
  if (n != gb_state_size()) return false;
  memcpy(&h, in, sizeof h);
  if (memcmp(h.magic, STATE_MAGIC, 4) || h.version != STATE_VERSION || h.gb_bytes != GB_STATE_BYTES ||
      h.mem_bytes != sizeof gb_mem)
    return false;
  const uint8_t *rom = gb->rom;
  size_t rom_size = gb->rom_size;
  memcpy(gb, in + sizeof h, GB_STATE_BYTES);
  gb->rom = rom;
  gb->rom_size = rom_size;
  memcpy(gb_mem, in + sizeof h + GB_STATE_BYTES, sizeof gb_mem);
  gb->mem = gb_mem;
  gb->hung = false;
  gb->apu_lag = 0;                     // the state's sound unit is whole: what this one had still to run is gone with it
  gb->apu.ring_r = gb->apu.ring_w;     // no sound left over from when the state was made
  return true;
}

void gb_copy_lean(GB *to, const GB *from) {
  size_t a = offsetof(GB, framebuffer), b = offsetof(GB, frame_ready);
  size_t c = offsetof(GB, apu) + offsetof(Apu, ring), d = offsetof(GB, apu) + offsetof(Apu, ring_w);
  memcpy(to, from, a);
  memcpy((uint8_t *)to + b, (const uint8_t *)from + b, c - b);
  memcpy((uint8_t *)to + d, (const uint8_t *)from + d, sizeof(GB) - d);
}

bool gb_call(GB *gb, uint16_t addr, uint64_t max_mcycles) {
  uint16_t ret = gb->pc, sp = gb->sp;
  bool ime = gb->ime;
  gb->ime = gb->ime_delay = false;
  gb->halted = false;
  gb->sp = (uint16_t)(sp - 2);
  bus_write(gb, gb->sp, (uint8_t)ret);
  bus_write(gb, (uint16_t)(gb->sp + 1), (uint8_t)(ret >> 8));
  gb->pc = addr;
  uint64_t end = gb->mcycles + max_mcycles;
  bool done = false;
  hook_c_suppress(1);                 // C called here runs to its end on the host's stack
  while (gb->mcycles < end && !gb->hung) {
    gb_step(gb);
    if (gb->pc == ret && gb->sp == sp) { done = true; break; }
  }
  hook_c_suppress(-1);
  gb->ime = ime;
  gb_apu_sync(gb);
  return done;
}
