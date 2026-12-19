// Checks hw/gb_hw_ref.c: the log, the fed reads. Build with the decomp's include directory and a
// generated ram.h (src/gen after a build):
//   clang -I ref/dwm-decomp/c/include -I src/gen -I hw hw/test_gb_hw.c hw/gb_hw_ref.c -o build-win/test_gb_hw.exe
#include <stdio.h>
#include "gb_hw.h"

u8 gb_mem[0x10000];
const u8 *gb_rom;
u8 gb_bank = 1;
GbRegs gb_regs;

static int failures;

static void expect(bool ok, const char *what) {
  if (!ok) { printf("FAIL: %s\n", what); failures++; }
}

static bool event(u32 i, GbHwKind kind, u16 addr, u8 value) {
  const GbHwEvent *e = gb_hw_log();
  return i < gb_hw_log_count() && e[i].kind == kind && e[i].addr == addr && e[i].value == value;
}

int main(void) {
  // a palette loaded the usual way: one select with auto-increment, then the data bytes in order
  static const u8 colours[4] = {0xff, 0x7f, 0x00, 0x00};
  gb_hw_log_reset();
  gb_palette_load(false, 0x08, colours, 4);
  expect(gb_hw_log_count() == 5, "palette: 5 writes");
  expect(event(0, GB_HW_IO_WRITE, 0xff68, 0x88), "palette: select first");
  expect(event(1, GB_HW_IO_WRITE, 0xff69, 0xff) && event(4, GB_HW_IO_WRITE, 0xff69, 0x00), "palette: data in order");
  expect(gb_mem[0xff69] == 0x00, "palette: mem keeps the last value");

  // VRAM in bank 1, then back to bank 0
  gb_hw_log_reset();
  gb_vram_select(1);
  gb_vram_fill(0x9800, 0x20, 3);
  gb_vram_select(0);
  expect(gb_hw_log_count() == 5, "vram: 5 writes");
  expect(event(0, GB_HW_IO_WRITE, 0xff4f, 1) && event(3, GB_HW_VRAM_WRITE, 0x9802, 0x20) && event(4, GB_HW_IO_WRITE, 0xff4f, 0),
         "vram: bank, bytes, bank");

  // banks
  gb_hw_log_reset();
  gb_rom_select(0x17);
  gb_sram_enable(true);
  gb_sram_select(2);
  gb_sram_enable(false);
  expect(gb_bank == 0x17, "rom: gb_bank follows");
  expect(event(0, GB_HW_MBC_WRITE, 0x2100, 0x17) && event(1, GB_HW_MBC_WRITE, 0x0100, 0x0a) &&
         event(2, GB_HW_MBC_WRITE, 0x4100, 2) && event(3, GB_HW_MBC_WRITE, 0x0100, 0x00), "mbc writes");

  // sprite DMA: the register write is logged (the copy only with GB_HW_REF_DMA)
  gb_hw_log_reset();
  gb_oam_dma(0xc0);
  expect(event(0, GB_HW_IO_WRITE, 0xff46, 0xc0), "dma write");

  // fed reads: in order, then the last repeats; an unfed register reads mem
  static const u8 lines[3] = {140, 143, 144};
  gb_hw_feed(0x44, lines, 3);
  gb_mem[0xff41] = 0x85;
  gb_hw_log_reset();
  u8 a = gb_hw_read(0x44), b = gb_hw_read(0x44), c = gb_hw_read(0x44), d = gb_hw_read(0x44);
  expect(a == 140 && b == 143 && c == 144 && d == 144, "fed LY");
  expect(gb_hw_read(0x41) == 0x85, "unfed STAT reads mem");
  expect(event(4, GB_HW_IO_READ, 0xff41, 0x85), "reads are logged");
  gb_hw_feed_reset();
  gb_mem[0xff44] = 7;
  expect(gb_hw_read(0x44) == 7, "feed reset");

  // IE is register $ff
  gb_hw_write(0xff, 0x0f);
  expect(gb_mem[0xffff] == 0x0f, "IE at $ffff");

  // the log stops at its size and says so
  gb_hw_log_reset();
  gb_vram_fill(0x8000, 0, 0xffff);
  gb_vram_fill(0x8000, 0, 2);
  expect(gb_hw_log_count() == GB_HW_LOG_MAX && gb_hw_log_overflowed(), "overflow");

  printf(failures ? "%d failed\n" : "all passed\n", failures);
  return failures != 0;
}
