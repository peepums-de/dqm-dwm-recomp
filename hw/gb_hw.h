/* Dragon Warrior Monsters, C conversion: the hardware layer.
 *
 * Proposed for c/include/gb_hw.h.  Game code reaches the Game Boy's hardware
 * only through these calls: the registers at $ff00-$ff7f and $ffff, video
 * memory, the colour palettes, the sprite table, and the cartridge's bank
 * switches.  Ordinary memory (work RAM, high RAM, save RAM once mapped) stays
 * plain `mem[]` as in gb.h.
 *
 * Why calls and not plain memory: a register write can do something (start a
 * sound channel, move the palette index on, switch a bank), and many registers
 * are written several times in one routine (a palette or VRAM port, a channel
 * set up and then restarted).  Plain memory keeps only the last value, so such
 * a routine can neither run correctly in a port nor be checked.  Through these
 * calls every write happens in order, and each backend decides what it means:
 *
 *   - the test library (gb_hw_ref.c) stores the value in mem[] and appends it
 *     to a log, so tools/ccheck.py can compare the log with the writes the
 *     original makes in tools/dwm/cpu.py, one by one;
 *   - an emulator port writes it through the emulated bus;
 *   - a native port draws with it.
 *
 * Each call is one instruction (or one tight loop) of the original, named by
 * what it means.  The comment on each says which pattern it replaces.  Convert
 * one write in the original to one call here, in the same order, so the logs
 * line up.  Reads of registers that change on their own (LY, STAT, the joypad,
 * the divider) also go through here, so a test can feed the values the
 * hardware would give.
 */
#ifndef DWM_GB_HW_H
#define DWM_GB_HW_H

#include "gb.h"

/* ---- registers ($ff00-$ff7f and $ffff) ---------------------------------- */

/* Write hardware register $ff00+reg (reg $00-$7f, or $ff for rIE).
 *   ldh [rXX], a        ld [rXX], a        ld [$ff00+c], a
 * Every register without a call of its own below: LCDC, STAT, SCY, SCX, LYC,
 * WY, WX, BGP, OBP0, OBP1, P1, IF, IE, SB, SC, RP, the sound registers. */
DWM_API void gb_hw_write(u8 reg, u8 value);

/* Read hardware register $ff00+reg as the CPU would.
 *   ldh a, [rXX]        ld a, [rXX]        ld a, [$ff00+c]
 * Use it for every register whose value comes from the hardware: LY, STAT,
 * P1 (the joypad), DIV, TIMA, IF, the sound status NR52. */
DWM_API u8 gb_hw_read(u8 reg);

/* ---- video memory ($8000-$9fff) ------------------------------------------ */

/* Choose the video memory bank (0 or 1) that $8000-$9fff shows.
 *   ldh [rVBK], a */
DWM_API void gb_vram_select(u8 bank);

/* One byte of video memory, in the bank selected.
 *   ld [hl], a  /  ld [hl+], a  /  ld [de], a ... with the address in $8000-$9fff */
DWM_API void gb_vram_write(u16 addr, u8 value);

/* A run of bytes into video memory, in the bank selected, lowest address first.
 * A copy loop into $8000-$9fff:
 *   .loop  ld a, [hl+] / ld [de], a / inc de / dec bc / ... jr nz, .loop
 * or a call of a copy routine (CopyBytes and the like) with a VRAM
 * destination.  Logged as one write per byte, as the loop does it. */
DWM_API void gb_vram_copy(u16 dst, const u8 *src, u16 count);

/* `count` copies of one byte into video memory (a clear or fill loop).
 *   .loop  ld [hl+], a / dec bc / ... jr nz, .loop */
DWM_API void gb_vram_fill(u16 dst, u8 value, u16 count);

/* A byte of video memory, in the bank selected.
 *   ld a, [hl] with the address in $8000-$9fff
 * Not logged: reading video memory has no effect. */
DWM_API u8 gb_vram_read(u16 addr);

/* ---- colour palettes (CGB) ----------------------------------------------- */

/* Set the palette index register: rBCPS (obj false) or rOCPS (obj true).
 * `spec` is written as is: bits 0-5 the byte index (palette * 8 + colour * 2
 * + high byte), bit 7 to move the index on after each data write.
 *   ld a, n / ldh [rBCPS], a        ld a, n / ldh [rOCPS], a */
DWM_API void gb_palette_select(bool obj, u8 spec);

/* One byte through the palette data port: rBCPD or rOCPD.
 *   ld a, [hl+] / ldh [rBCPD], a    ... / ldh [rOCPD], a */
DWM_API void gb_palette_data(bool obj, u8 value);

/* A whole run of palette bytes from `index`: one select with auto-increment,
 * then `count` data writes.  The usual load loop:
 *   ld a, index | $80 / ldh [rBCPS], a / .loop ld a, [hl+] / ldh [rBCPD], a / dec c / jr nz, .loop
 * Write it as separate select and data calls where the original does more
 * between the writes (such as waiting for the screen between colours). */
DWM_API void gb_palette_load(bool obj, u8 index, const u8 *bytes, u8 count);

/* ---- sprite table (OAM, $fe00-$fe9f) -------------------------------------- */

/* Start the sprite-table transfer from page $XX00 (160 bytes to $fe00).
 *   ld a, HIGH(wShadowOAM) / ldh [rDMA], a     (OAMDMARoutine, run from HRAM)
 * The wait loop after it is part of the transfer: leave it out. */
DWM_API void gb_oam_dma(u8 page);

/* One byte of the sprite table, written directly.
 *   ld [hl], a with the address in $fe00-$fe9f */
DWM_API void gb_oam_write(u16 addr, u8 value);

/* ---- banks ------------------------------------------------------------------ */

/* Choose the work RAM bank (1-7; 0 means 1) that $d000-$dfff shows.
 *   ldh [rSVBK], a */
DWM_API void gb_wram_select(u8 bank);

/* Map ROM bank `bank` at $4000-$7fff, and set gb_bank to it.
 *   ld [MBC_ROM_BANK], a       ($2100) */
DWM_API void gb_rom_select(u8 bank);

/* Map save RAM bank `bank` at $a000-$bfff.
 *   ld [MBC_RAM_BANK], a       ($4100) */
DWM_API void gb_sram_select(u8 bank);

/* Turn access to save RAM on ($0a) or off ($00).
 *   ld a, SRAM_ENABLE / ld [MBC_RAM_ENABLE], a     ($0100)
 *   xor a / ld [MBC_RAM_ENABLE], a */
DWM_API void gb_sram_enable(bool on);

/* Any other cartridge register write, value as is (MBC_MODE at $6100, or an
 * enable write of a value other than $0a or $00).
 *   ld [$0000-$7fff], a */
DWM_API void gb_mbc_write(u16 addr, u8 value);

/* ---- the log (test library) ------------------------------------------------ */

/* What a logged call did.  A call that writes several bytes logs one entry
 * per byte, in the order the original's loop writes them; addresses are the
 * Game Boy addresses written: $ff00+reg (or $ffff), $8000-$9fff, $fe00-$fe9f,
 * and for the cartridge MBC_ROM_BANK ($2100), MBC_RAM_BANK ($4100),
 * MBC_RAM_ENABLE ($0100), or the address given to gb_mbc_write.  Palette and
 * bank selects are register writes ($ff68-$ff6b, $ff4f, $ff70, $ff46).
 * Compare cartridge writes by register (enable $0000-$1fff, ROM bank low
 * $2000-$2fff, high $3000-$3fff, RAM bank $4000-$5fff, mode $6000-$7fff):
 * the chip ignores the rest of the address. */
typedef enum {
    GB_HW_IO_WRITE = 1,    /* a register write, $ff00-$ff7f or $ffff */
    GB_HW_IO_READ = 2,     /* a register read (value: what was returned) */
    GB_HW_VRAM_WRITE = 3,  /* $8000-$9fff */
    GB_HW_OAM_WRITE = 4,   /* $fe00-$fe9f */
    GB_HW_MBC_WRITE = 5,   /* $0000-$7fff */
} GbHwKind;

typedef struct {
    u8 kind;               /* GbHwKind */
    u8 value;
    u16 addr;
} GbHwEvent;

#define GB_HW_LOG_MAX 0x10000

/* Empty the log (and forget the overflow). */
DWM_API void gb_hw_log_reset(void);

/* How many entries the log holds, and the entries, oldest first.  Past
 * GB_HW_LOG_MAX entries the rest are dropped and gb_hw_log_overflowed says so. */
DWM_API u32 gb_hw_log_count(void);
DWM_API const GbHwEvent *gb_hw_log(void);
DWM_API bool gb_hw_log_overflowed(void);

/* ---- feeding reads (test library) -------------------------------------------- */

/* The next reads of register $ff00+reg return these values, one per read, in
 * order.  When they run out, the last one keeps being returned (so feeding
 * {144} lets a wait for line 144 end).  A register never fed reads mem[]. */
DWM_API void gb_hw_feed(u8 reg, const u8 *values, u32 count);

/* Forget every fed value. */
DWM_API void gb_hw_feed_reset(void);

#endif /* DWM_GB_HW_H */
