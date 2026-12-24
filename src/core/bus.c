// What the CPU sees at each address. From $8000 up the flat memory holds the mapped banks, so most
// accesses are one array index; the rules that differ from plain memory are kept here.
// Adapted from the Oracles port's engine (kirby-letsgo/oracles-decomp, GPL-3.0).
#include "core/gb.h"

// called before each register write the CPU makes (the hook layer's shadow mode watches them)
void (*io_write_watch)(GB *gb, uint8_t r, uint8_t v);
// called before each write the CPU makes to the hardware: the cartridge's registers, video memory,
// the sprite table, the registers and IE (the hook layer's shadow mode records them in order)
void (*bus_write_watch)(GB *gb, uint16_t a, uint8_t v);

static inline uint8_t rom_read(const GB *gb, uint16_t a) {
  if (a < 0x4000) return gb->rom[a];
  // the bank wraps at the image's size: a mask when that is a power of two (every real cartridge),
  // not a division on each read
  uint32_t banks = (uint32_t)(gb->rom_size / 0x4000);
  uint32_t bank = (banks & (banks - 1)) ? gb->rom_bank % banks : gb->rom_bank & (banks - 1);
  return gb->rom[(bank << 14) | (a & 0x3fff)];
}

uint8_t bus_read(GB *gb, uint16_t a) {
  if (a < 0x8000) return rom_read(gb, a);
  if (a < 0xa000) {
    // the PPU owns VRAM in mode 3: the CPU reads $ff
    if ((IO(R_LCDC) & 0x80) && gb->ppu_mode == 3) return 0xff;
    return gb->mem[a];
  }
  if (a < 0xc000) return (gb->ram_enabled && gb->eram_size) ? gb->mem[a] : 0xff;
  if (a < 0xe000) return gb->mem[a];
  if (a < 0xfe00) return gb->mem[a - 0x2000];     // echo of $c000-$ddff
  if (a < 0xfea0) return gb->mem[a];
  if (a < 0xff00) return 0x00;
  if (a < 0xff80) return io_read(gb, (uint8_t)(a & 0x7f));
  return gb->mem[a];                               // high RAM and IE
}

static void mbc_write(GB *gb, uint16_t a, uint8_t v) {
  if (gb->mbc == MBC_5) {
    if (a < 0x2000) gb->ram_enabled = (v & 0x0f) == 0x0a;
    else if (a < 0x3000) gb->rom_bank = (gb->rom_bank & 0x100) | v;
    else if (a < 0x4000) gb->rom_bank = (gb->rom_bank & 0xff) | ((uint32_t)(v & 1) << 8);
    else if (a < 0x6000) { gb->ram_bank = v & 0x0f; gb_map_eram(gb); }
  } else if (gb->mbc == MBC_1) {
    if (a < 0x2000) gb->ram_enabled = (v & 0x0f) == 0x0a;
    else if (a < 0x4000) { uint8_t b = v & 0x1f; gb->rom_bank = b ? b : 1; }
    else if (a < 0x6000) { gb->ram_bank = v & 3; gb_map_eram(gb); }
  }
}

void bus_write(GB *gb, uint16_t a, uint8_t v) {
  if (bus_write_watch && (a < 0xa000 || (a >= 0xfe00 && a < 0xfea0) || (a >= 0xff00 && a < 0xff80) || a == 0xffff))
    bus_write_watch(gb, a, v);
  if (a < 0x8000) { mbc_write(gb, a, v); return; }
  if (a < 0xa000) {
    if ((IO(R_LCDC) & 0x80) && gb->ppu_mode == 3) return;     // ignored in mode 3
    gb->mem[a] = v;
    return;
  }
  if (a < 0xc000) { if (gb->ram_enabled && gb->eram_size) gb->mem[a] = v; return; }
  if (a < 0xe000) { gb->mem[a] = v; return; }
  if (a < 0xfe00) { gb->mem[a - 0x2000] = v; return; }
  if (a < 0xfea0) { gb->mem[a] = v; return; }
  if (a < 0xff00) return;
  if (a < 0xff80) {
    if (io_write_watch) io_write_watch(gb, (uint8_t)(a & 0x7f), v);
    io_write(gb, (uint8_t)(a & 0x7f), v);
    return;
  }
  gb->mem[a] = v;
}
