// The Game Boy Color the game runs on.
//
// Adapted from the Oracles port's engine (kirby-letsgo/oracles-decomp, GPL-3.0), with one change of
// design: the memory the CPU sees from $8000 up is one flat 64 KB array, `gb_mem`, shared with the
// converted C routines of the DWM decomp (they index it as `mem[address]`). Banked memory keeps
// the mapped bank in that array and the others in stores beside it; a bank switch swaps them.
//
// That also gives RetroAchievements the exact layout its Game Boy Color sets are written against.
#ifndef DWM_CORE_GB_H
#define DWM_CORE_GB_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "core/apu.h"

enum {
  R_P1 = 0x00, R_SB = 0x01, R_SC = 0x02, R_DIV = 0x04, R_TIMA = 0x05, R_TMA = 0x06, R_TAC = 0x07,
  R_IF = 0x0f,
  R_LCDC = 0x40, R_STAT = 0x41, R_SCY = 0x42, R_SCX = 0x43, R_LY = 0x44, R_LYC = 0x45, R_DMA = 0x46,
  R_BGP = 0x47, R_OBP0 = 0x48, R_OBP1 = 0x49, R_WY = 0x4a, R_WX = 0x4b, R_KEY1 = 0x4d, R_VBK = 0x4f,
  R_BOOT = 0x50, R_HDMA1 = 0x51, R_HDMA2 = 0x52, R_HDMA3 = 0x53, R_HDMA4 = 0x54, R_HDMA5 = 0x55,
  R_RP = 0x56, R_BCPS = 0x68, R_BCPD = 0x69, R_OCPS = 0x6a, R_OCPD = 0x6b, R_OPRI = 0x6c, R_SVBK = 0x70,
};
enum { INT_VBLANK = 1, INT_STAT = 2, INT_TIMER = 4, INT_SERIAL = 8, INT_JOYPAD = 16 };
enum { JOY_A = 1, JOY_B = 2, JOY_SELECT = 4, JOY_START = 8, JOY_RIGHT = 16, JOY_LEFT = 32, JOY_UP = 64, JOY_DOWN = 128 };
enum { MBC_NONE = 0, MBC_1 = 1, MBC_5 = 5 };

#define FZ 0x80
#define FN 0x40
#define FH 0x20
#define FC 0x10
#define FRAME_CYCLES 70224
#define FB_W 160
#define FB_H 144

// The flat memory: $8000-$ffff as currently mapped ($0000-$7fff is never stored here; ROM reads go
// through the cartridge). The DWM decomp's C code knows it by this name.
extern uint8_t gb_mem[0x10000];

typedef struct GB {
  uint8_t a, f, b, c, d, e, h, l;
  uint16_t sp, pc;
  bool ime, ime_delay, halted, halt_bug, hung;
  bool irq_delay;                 // a GDMA ended inside the last instruction
  bool double_speed, speed_armed;

  // cartridge
  const uint8_t *rom;
  size_t rom_size;
  int mbc;
  uint32_t rom_bank;
  uint8_t ram_bank;
  bool ram_enabled;
  size_t eram_size;
  uint8_t eram[0x8000];           // the save RAM banks; bank `eram_mapped` is live in gb_mem[$a000]
  uint8_t eram_mapped;

  // banked video and work RAM: the mapped bank is live in gb_mem, its copy here is stale
  uint8_t vram[2][0x2000];
  uint8_t wram[8][0x1000];        // [0] is unused ($c000 is never banked)
  uint8_t vram_mapped, wram_mapped;
  uint8_t bg_pal[64], ob_pal[64];

  uint16_t div_counter;
  int tima_reload;

  int ppu_dot, mode3_end;
  uint8_t ppu_mode;
  bool stat_line, first_line_after_enable;
  int window_line;
  uint16_t framebuffer[FB_W * FB_H];   // being drawn
  uint16_t frame[FB_W * FB_H];         // the last finished picture
  bool frame_ready;
  uint64_t frame_count;

  uint16_t hdma_src, hdma_dst;
  uint8_t hdma_len;
  bool hdma_active, hdma_chunk_pending;

  uint8_t joy;                    // buttons held, JOY_* bits
  Apu apu;
  uint64_t cycles, mcycles, irq_count;

  // not part of the machine: kept across reset and save states
  uint8_t *mem;                   // == gb_mem
  int apu_lag;                    // dots the sound unit has still to run (gb_apu_sync)
  bool run_armed;                 // hold-B running: one more move this frame (app/assist.h, cpu.c)
  bool glide_armed;               // seamless screen scrolls (app/assist.h, cpu.c)
  int glide_steps;                // scroll steps run this frame
  char stop_reason[160];
} GB;

// The part of GB a save state holds: everything from `a` up to `mem`.
#define GB_STATE_BYTES offsetof(GB, mem)

void gb_init(GB *gb);
bool gb_load_rom(GB *gb, const uint8_t *rom, size_t size);
void gb_reset(GB *gb);
void gb_tick(GB *gb);
// The sound unit is run late: gb_tick only counts its dots, and they are run before anything reads
// or changes it: a sound register's read or write, a save state, and the end of gb_run_frame and
// gb_call. Code that touches gb->apu inside a frame (its ring's counters too) calls this first.
void gb_apu_sync(GB *gb);
void gb_step(GB *gb);
// Runs the routine at `addr` as if the instruction at the current PC had called it, with the
// registers as they are, until it returns (false if it has not within max_mcycles). Interrupts are
// held off meanwhile and then restored. The caller saves and restores the machine around it when
// the call must leave no trace (gb_state_save / gb_state_load).
bool gb_call(GB *gb, uint16_t addr, uint64_t max_mcycles);
void gb_run_frame(GB *gb);           // until the next picture is finished (or a frame's time with the LCD off)
extern bool gb_blind;                 // no picture and no sound made (diorama/battle_ahead.c): the rest runs as ever
void gb_stop(GB *gb, const char *what);
void cpu_dispatch_interrupt(GB *gb);
void gb_speed_switch(GB *gb);

// banks, wherever they currently live
uint8_t *gb_vram_bank(GB *gb, int bank);
uint8_t *gb_wram_bank(GB *gb, int bank);   // 0..7; 0 is $c000
uint8_t *gb_eram_bank(GB *gb, int bank);
void gb_map_vram(GB *gb, int bank);
void gb_map_wram(GB *gb, int bank);
void gb_map_eram(GB *gb);
// copy every mapped bank back into its store (before saving), and back out (after loading)
void gb_sync_stores(GB *gb);
void gb_load_stores(GB *gb);

// the battery-backed save RAM, as a .sav file holds it
size_t gb_sram_size(const GB *gb);
void gb_sram_get(GB *gb, uint8_t *out);
void gb_sram_set(GB *gb, const uint8_t *in, size_t n);

// save states: a flat byte image of the machine
size_t gb_state_size(void);
void gb_state_save(GB *gb, uint8_t *out);
bool gb_state_load(GB *gb, const uint8_t *in, size_t n);

// A machine to run game code on beside the real one (the other screens' people, the field's figures
// drawn again): `to` becomes `from`, the part no save state holds too, without the two pictures and
// the sound's ring: the machine only ever writes those, so nothing it does depends on them. gb_mem is
// one for every machine: whoever runs `to` keeps the 64 KB and puts them back.
void gb_copy_lean(GB *to, const GB *from);

// IO and hardware (core/io.c, ppu.c, timer.c, dma.c, render.c)
uint8_t io_read(GB *gb, uint8_t r);
void io_read_all(GB *gb, uint8_t *out);   // io_read of every register, $ff00-$ff7f
// A fake link partner for test plays only (dwm-headless --link-partner; the decomp's round 2 link
// recipe): the game is the asking console and the partner answers each transfer the game starts.
// $f0 -> $f2 and $f1 -> $f3 (start menu), $f5 -> $f5 (SyncLinkCable), and the $f9 the serial
// interrupt sends on the partner's clock gets back the byte the game sent before it (echo), or an
// override while the link menus are in a given state. Other partner-clocked transfers never end.
// Not part of the machine or of save states (shadow mode saves it with its snapshot).
typedef struct {
  bool on;
  uint8_t last_x;                 // the game's last byte on its own clock
  int wait;                       // dots until the pending transfer ends (0: none)
  uint8_t reply;                  // what SB holds when it ends; 0 with `echo`: worked out then
  bool echo;
  int nover;
  struct { uint8_t mode, state, reply; } over[16];   // reply while $c88b = mode, $c8d2 = state
  unsigned long replies;          // completed transfers (a test's check)
} LinkPartner;
extern LinkPartner link_partner;
void link_partner_tick(GB *gb, int dots);
void io_write(GB *gb, uint8_t r, uint8_t v);
extern void (*io_write_watch)(GB *gb, uint8_t r, uint8_t v);   // the CPU's register writes (core/bus.c)
extern void (*bus_write_watch)(GB *gb, uint16_t a, uint8_t v);  // its hardware writes, in order (core/bus.c)
extern void (*step_watch)(GB *gb, uint16_t old_pc, uint16_t old_sp);  // after each step (core/cpu.c)
void oam_dma(GB *gb, uint8_t page);
void hdma5_write(GB *gb, uint8_t v);
void bus_hdma_chunk(GB *gb);
void timer_tick(GB *gb);
void timer_write_div(GB *gb);
void timer_write_tac(GB *gb, uint8_t v);
uint8_t timer_io_read(GB *gb, uint8_t r);
void timer_io_write(GB *gb, uint8_t r, uint8_t v);
void ppu_tick(GB *gb, int dots);
void ppu_tick_dots(GB *gb, int dots);     // dot by dot, the screen on (core/tick.h takes the quiet spans)
void ppu_write_lcdc(GB *gb, uint8_t v);
void ppu_update_stat(GB *gb);
void render_scanline(GB *gb);
void framebuffer_to_rgba(const uint16_t *fb, uint8_t *rgba);

static inline uint8_t *gb_io(GB *gb) { return gb->mem + 0xff00; }
#define IO(r) (gb->mem[0xff00 + (r)])
#define IE (gb->mem[0xffff])
#define OAM (gb->mem + 0xfe00)
static inline uint8_t ppu_ly_read(const GB *gb) {
  uint8_t ly = gb->mem[0xff00 + R_LY];
  return (ly == 153 && gb->ppu_dot >= 4) ? 0 : ly;
}

uint8_t bus_read(GB *gb, uint16_t addr);
void bus_write(GB *gb, uint16_t addr, uint8_t v);
#endif
