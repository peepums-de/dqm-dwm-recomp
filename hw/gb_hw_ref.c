/* Dragon Warrior Monsters, C conversion: the hardware layer for the test
 * library (proposed for c/gb_hw_ref.c; see include/gb_hw.h).
 *
 * Every write is stored in mem[] at its address, as a flat 64 KB memory does,
 * and appended to the log.  Nothing else happens: no bank is swapped and no
 * sound starts, so mem[] ends as the original leaves it in tools/dwm/cpu.py
 * (if cpu.py does model a bank switch or the sprite transfer, do the same here;
 * GB_HW_REF_DMA below is the one place that already can).  Register reads come
 * from the values fed with gb_hw_feed, else from mem[].
 */
#include "gb_hw.h"

/* 1 to copy the 160 bytes on a write to rDMA, as the hardware does (cpu.py only stores the byte). */
#ifndef GB_HW_REF_DMA
#define GB_HW_REF_DMA 0
#endif

enum {
    REG_DMA = 0x46, REG_VBK = 0x4f, REG_BCPS = 0x68, REG_BCPD = 0x69, REG_OCPS = 0x6a, REG_OCPD = 0x6b,
    REG_SVBK = 0x70, REG_IE = 0xff,
    MBC_RAM_ENABLE = 0x0100, MBC_ROM_BANK = 0x2100, MBC_RAM_BANK = 0x4100,
    FEED_MAX = 256,
};

static GbHwEvent hw_log[GB_HW_LOG_MAX];
static u32 hw_count;
static bool hw_overflow;

static u8 feed_values[256][FEED_MAX];
static u16 feed_count[256], feed_next[256];

static void log_event(GbHwKind kind, u16 addr, u8 value)
{
    if (hw_count == GB_HW_LOG_MAX) {
        hw_overflow = true;
        return;
    }
    hw_log[hw_count].kind = (u8)kind;
    hw_log[hw_count].addr = addr;
    hw_log[hw_count].value = value;
    hw_count++;
}

static u16 reg_addr(u8 reg) { return (u16)(0xff00 | reg); }

static void store(GbHwKind kind, u16 addr, u8 value)
{
    if (addr >= 0x8000)
        mem[addr] = value;
    log_event(kind, addr, value);
}

void gb_hw_write(u8 reg, u8 value)
{
    store(GB_HW_IO_WRITE, reg_addr(reg), value);
}

u8 gb_hw_read(u8 reg)
{
    u8 v;

    if (feed_count[reg]) {
        u16 i = feed_next[reg];

        v = feed_values[reg][i];
        if (i + 1 < feed_count[reg])
            feed_next[reg] = (u16)(i + 1);
    } else {
        v = mem[reg_addr(reg)];
    }
    log_event(GB_HW_IO_READ, reg_addr(reg), v);
    return v;
}

void gb_vram_select(u8 bank) { gb_hw_write(REG_VBK, bank); }

void gb_vram_write(u16 addr, u8 value) { store(GB_HW_VRAM_WRITE, addr, value); }

void gb_vram_copy(u16 dst, const u8 *src, u16 count)
{
    for (u16 i = 0; i < count; i++)
        gb_vram_write((u16)(dst + i), src[i]);
}

void gb_vram_fill(u16 dst, u8 value, u16 count)
{
    for (u16 i = 0; i < count; i++)
        gb_vram_write((u16)(dst + i), value);
}

u8 gb_vram_read(u16 addr) { return mem[addr]; }

void gb_palette_select(bool obj, u8 spec) { gb_hw_write(obj ? REG_OCPS : REG_BCPS, spec); }

void gb_palette_data(bool obj, u8 value) { gb_hw_write(obj ? REG_OCPD : REG_BCPD, value); }

void gb_palette_load(bool obj, u8 index, const u8 *bytes, u8 count)
{
    gb_palette_select(obj, (u8)(index | 0x80));
    for (u8 i = 0; i < count; i++)
        gb_palette_data(obj, bytes[i]);
}

void gb_oam_dma(u8 page)
{
    gb_hw_write(REG_DMA, page);
#if GB_HW_REF_DMA
    for (u16 i = 0; i < 0xa0; i++)
        mem[0xfe00 + i] = mem[(u16)((page << 8) + i)];
#endif
}

void gb_oam_write(u16 addr, u8 value) { store(GB_HW_OAM_WRITE, addr, value); }

void gb_wram_select(u8 bank) { gb_hw_write(REG_SVBK, bank); }

void gb_rom_select(u8 bank)
{
    gb_bank = bank;
    log_event(GB_HW_MBC_WRITE, MBC_ROM_BANK, bank);
}

void gb_sram_select(u8 bank) { log_event(GB_HW_MBC_WRITE, MBC_RAM_BANK, bank); }

void gb_sram_enable(bool on) { log_event(GB_HW_MBC_WRITE, MBC_RAM_ENABLE, on ? 0x0a : 0x00); }

void gb_mbc_write(u16 addr, u8 value)
{
    if (addr >= 0x2000 && addr < 0x3000)
        gb_bank = value;
    log_event(GB_HW_MBC_WRITE, addr, value);
}

void gb_hw_log_reset(void)
{
    hw_count = 0;
    hw_overflow = false;
}

u32 gb_hw_log_count(void) { return hw_count; }

const GbHwEvent *gb_hw_log(void) { return hw_log; }

bool gb_hw_log_overflowed(void) { return hw_overflow; }

void gb_hw_feed(u8 reg, const u8 *values, u32 count)
{
    if (count > FEED_MAX)
        count = FEED_MAX;
    for (u32 i = 0; i < count; i++)
        feed_values[reg][i] = values[i];
    feed_count[reg] = (u16)count;
    feed_next[reg] = 0;
}

void gb_hw_feed_reset(void)
{
    for (int r = 0; r < 256; r++)
        feed_count[r] = feed_next[r] = 0;
}
