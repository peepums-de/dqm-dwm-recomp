// The hook layer (see hooks.h).
#include "gb_hw.h"            // the decomp's c/include/gb_hw.h (adopted from hw/gb_hw.h)
#undef mem                    // the decomp's name for gb_mem; here `mem` is GB's field
#include "hooks/hooks.h"
#include <setjmp.h>
#include "hooks/co.h"
#include <stdlib.h>
#include <string.h>

// the DWM decomp's view of the cartridge (ref/dwm-decomp/c/include/gb.h); gb_mem is the core's.
// Set from the machine before every converted routine runs.
const uint8_t *gb_rom;
uint8_t gb_bank = 1;

bool hook_active;
int hook_shadow_depth;
unsigned hook_adopt_mask = 0xff;

static HookMode g_mode;
static HookStat *g_stats;
uint8_t hook_addr_bits[0x8000 / 8];         // any hook at this address, in any bank (hooks.h hook_at)
static int *g_order;                         // hook_table indexes sorted by (bank, addr)
// find's last answers by address (the table never changes after hooks_init, which empties this): a
// game loop asks for the same few routines hundreds of times a frame
static struct { uint32_t key; int idx; } g_found[256];

static uint32_t key_of(const HookEntry *e) { return ((uint32_t)e->bank << 16) | e->addr; }

static int cmp_order(const void *x, const void *y) {
  uint32_t a = key_of(&hook_table[*(const int *)x]), b = key_of(&hook_table[*(const int *)y]);
  return a < b ? -1 : a > b;
}

static void watch_io(GB *gb, uint8_t r, uint8_t v);
static void watch_bus(GB *gb, uint16_t a, uint8_t v);
static void hooks_init_tables(void);

void hooks_init(HookMode mode) {
  g_mode = mode;
  free(g_stats);
  free(g_order);
  g_stats = calloc((size_t)hook_count + 1, sizeof *g_stats);
  g_order = calloc((size_t)hook_count + 1, sizeof *g_order);
  memset(hook_addr_bits, 0, sizeof hook_addr_bits);
  for (int i = 0; i < hook_count; i++) {
    g_order[i] = i;
    g_stats[i].enabled = true;
    uint16_t a = hook_table[i].addr;
    hook_addr_bits[a >> 3] |= (uint8_t)(1 << (a & 7));
  }
  qsort(g_order, (size_t)hook_count, sizeof *g_order, cmp_order);
  memset(g_found, 0, sizeof g_found);
  hooks_init_tables();
  hook_active = mode != HOOK_OFF && hook_count > 0;
  io_write_watch = mode == HOOK_SHADOW || mode == HOOK_ADOPT ? watch_io : NULL;
  bus_write_watch = mode == HOOK_SHADOW || mode == HOOK_ADOPT ? watch_bus : NULL;
  hook_shadow_depth = 0;
}

HookMode hooks_mode(void) { return g_mode; }

int hooks_enable(const char *name, bool on) {
  int n = 0;
  for (int i = 0; i < hook_count; i++)
    if (!strcmp(name, "*") || !strcmp(name, hook_table[i].name)) { g_stats[i].enabled = on; n++; }
  return n;
}

int hooks_disable_file(const char *path) {
  FILE *f = fopen(path, "r");
  if (!f) return 0;
  char line[256];
  int n = 0;
  while (fgets(line, sizeof line, f)) {
    char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '#' || *p == '\n' || *p == '\r' || !*p) continue;
    char *e = p;
    while (*e && *e != ' ' && *e != '\t' && *e != '\n' && *e != '\r' && *e != '#') e++;
    *e = 0;
    n += hooks_enable(p, false);
  }
  fclose(f);
  return n;
}

const HookStat *hook_stat(int i) { return i >= 0 && i < hook_count ? &g_stats[i] : NULL; }

static int find_slow(uint32_t key) {
  int lo = 0, hi = hook_count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    uint32_t k = key_of(&hook_table[g_order[mid]]);
    if (k == key) return g_order[mid];
    if (k < key) lo = mid + 1; else hi = mid - 1;
  }
  return -1;
}

static int find(uint8_t bank, uint16_t addr) {
  uint32_t key = ((uint32_t)bank << 16) | addr;
  unsigned slot = (addr ^ (addr >> 8) ^ bank) & 255;
  if (g_found[slot].key == key + 1) return g_found[slot].idx;
  int idx = find_slow(key);
  g_found[slot].key = key + 1;        // + 1: an empty slot (0) is no key
  g_found[slot].idx = idx;
  return idx;
}

// The decomp's C reads and writes the hardware registers ($ff00-$ff7f) as plain memory. In this core
// some of them are not kept there: the sound registers live in the APU, the joypad and LY are worked
// out when read, and a write can have side effects (a sound channel restarts, a bank switches). So
// before a routine runs, each register's memory byte is set to what the CPU would read; afterwards
// the core's own bytes come back, and each register the C changed is written through io_write, in
// address order. A write of the value the register already reads back is not seen.
static uint8_t io_raw[0x80], io_seen[0x80];
extern int io_log_real;

static void io_sync_in(GB *gb) {
  int real = io_log_real;
  io_log_real = 0;
  // (register by register this was: raw = the byte, seen = io_read, the byte = seen. No register's
  // read depends on another's byte in a way `seen` changes: a palette's index is its low 6 bits.)
  memcpy(io_raw, gb->mem + 0xff00, 0x80);
  io_read_all(gb, io_seen);
  memcpy(gb->mem + 0xff00, io_seen, 0x80);
  io_log_real = real;
}

static void io_sync_out(GB *gb) {
  // the usual call changed no register: the core's bytes come back and nothing is written
  if (!memcmp(gb->mem + 0xff00, io_seen, 0x80)) { memcpy(gb->mem + 0xff00, io_raw, 0x80); return; }
  for (int r = 0; r < 0x80; r++) {
    uint8_t v = gb->mem[0xff00 + r];
    gb->mem[0xff00 + r] = io_raw[r];
    if (v != io_seen[r]) io_write(gb, (uint8_t)r, v);
  }
}

// While the routine runs, the hardware itself can run: a register write through the hardware
// layer (whose side effects reach other registers: a palette index counts on), or time passing
// while the C polls one (hw_poll). For that the core gets its own bytes back (io_hw_enter), and
// afterwards the C sees what the CPU would read now (io_hw_leave). A byte the C changed in memory
// directly stays as the C left it, still to be written by io_sync_out. io_moved marks the
// registers the hardware changed meanwhile: they are not the C's writes.
static uint8_t io_cval[0x80];
static bool io_poked[0x80], io_moved[0x80];

static void io_hw_enter(GB *gb) {
  for (int r = 0; r < 0x80; r++) {
    io_cval[r] = gb->mem[0xff00 + r];
    io_poked[r] = io_cval[r] != io_seen[r];
    gb->mem[0xff00 + r] = io_raw[r];
  }
}

static void io_hw_leave(GB *gb) {
  uint8_t now[0x80];
  memcpy(io_raw, gb->mem + 0xff00, 0x80);
  io_read_all(gb, now);
  // register by register, a palette's data was read after its index register's byte had become what
  // the C sees: the C's own value when it had changed that byte itself
  if (io_poked[R_BCPS]) now[R_BCPD] = gb->bg_pal[io_cval[R_BCPS] & 0x3f];
  if (io_poked[R_OCPS]) now[R_OCPD] = gb->ob_pal[io_cval[R_OCPS] & 0x3f];
  for (int r = 0; r < 0x80; r++) {
    uint8_t s = now[r];
    if (s != io_seen[r]) io_moved[r] = true;
    io_seen[r] = s;
    gb->mem[0xff00 + r] = io_poked[r] ? io_cval[r] : s;
  }
}

// the hardware layer's state (see the end of this file)
static GB *hw_gb;
static bool hw_shadow, hw_snapped;
static uint8_t *hw_snap;
static LinkPartner hw_link_snap;     // the fake link partner (test plays) is outside the state
static GbHwEvent hw_events[GB_HW_LOG_MAX];
static uint32_t hw_count;
static bool hw_overflow;

// gb_restart (the game starting over from Init, `jp $015a`) leaves the C at once: back here, and
// the CPU goes on at $015a instead of returning (Init resets the stack itself)
#define RESTART_PC 0x015a
// (Not setjmp itself outside Windows: Android's saves the signal mask, a system call on every
// converted routine's call, hundreds a frame. Nothing here changes the mask.)
#if defined(_WIN32)
typedef jmp_buf HwJmp;
#define hw_setjmp(b) setjmp(b)
#define hw_longjmp(b, v) longjmp(b, v)
#else
typedef sigjmp_buf HwJmp;
#define hw_setjmp(b) sigsetjmp(b, 0)
#define hw_longjmp(b, v) siglongjmp(b, v)
#endif
static HwJmp hw_restart_jmp;
static unsigned long long missing_runs;   // jumps to a routine not in C (gb_hw_missing_routine)
static bool hw_restarted;
bool hook_exit_taken;
// Shadow and adopt: a C call that waits this long in gb_hw_yield (about 300 frames) is waiting for
// something that can't happen inside one call, a button above all (the joypad only changes between
// host frames). It is abandoned (longjmp, the machine put back) and counted wrong, so a verify run
// can't hang on it.
#define SHADOW_YIELD_MAX 660000u
static uint32_t hw_yields;
static bool hw_hung;
static uint32_t hw_hung_jump;          // set when it was a jump that never returned (bank << 16 | addr)

// gb_stack_pointer: the emulated sp when the C was entered (the address of its return address),
// moved by gb_stack_move (gb_far_enter / gb_far_leave, and C callers of a plain `call`)
static uint16_t hw_sp;
u16 gb_stack_pointer(void) { return hw_sp; }
void gb_stack_move(s16 bytes) { hw_sp = (uint16_t)(hw_sp + bytes); }
void gb_hw_stack_entry(u16 sp) { hw_sp = sp; }
// Init's `ld sp, $dfff` (Init itself is never hooked: its main loop never returns)
void gb_stack_set(u16 sp) {
  hw_sp = sp;
  if (hw_gb && !hw_shadow) hw_gb->sp = sp;
}
// the top of a main-loop pass: only a mark for the decomp's tests
void gb_hw_main_loop_top(void) {}

// The interrupt switch, where the original has ei, di and reti. In shadow mode the change holds
// during the C call and is undone with the rest of the machine (12-18: it used to be dropped, and
// a C wait for an interrupt the C itself enabled never ended). Interrupts are only taken in gb_hw_yield,
// gb_hw_delay and between instructions, so an `ei` never lets one in inside the call (the decomp's
// timing promise: after the C's next step at the earliest).
static void hw_snap_take(GB *gb);
static void hw_set_ime(bool on) {
  if (!hw_gb) return;
  // shadow mode: the machine is saved first and put back after the call, so the C's own ei / di
  // can hold meanwhile (a wait for an interrupt the C enabled itself: SyncLinkCable's serial byte)
  if (hw_shadow) hw_snap_take(hw_gb);
  hw_gb->ime = on;
}
// the machine saved before the C's first change to it in shadow mode (put back in shadow_end)
static void hw_snap_take(GB *gb) {
  if (hw_shadow && !hw_snapped) {
    if (!hw_snap) hw_snap = malloc(gb_state_size());
    if (hw_snap) {
      gb_state_save(gb, hw_snap);
      hw_link_snap = link_partner;
      hw_snapped = true;
    }
  }
}
void gb_hw_ei(void) { hw_set_ime(true); }
void gb_hw_di(void) { hw_set_ime(false); }
void gb_hw_reti(void) { hw_set_ime(true); }

// The cartridge as the C reads it (gb_rom, rom8 in the decomp's c/include/gb.h): every bank number a
// u8 can name, mirrored as the mapper wraps it (src/core/bus.c rom_read), so a garbage bank (a warp
// to a screen the map has no block for) reads what the original reads instead of past the image.
static const uint8_t *hook_rom(GB *gb) {
  static uint8_t *mirror;
  static const uint8_t *for_rom;
  const size_t full = (size_t)256 * 0x4000;
  if (gb->rom_size >= full || gb->rom_size < 0x4000) return gb->rom;
  if (for_rom != gb->rom) {
    if (!mirror) mirror = malloc(full);
    if (!mirror) return gb->rom;
    uint32_t banks = (uint32_t)(gb->rom_size / 0x4000);
    for (uint32_t b = 0; b < 256; b++) memcpy(mirror + (size_t)b * 0x4000, gb->rom + (size_t)(b % banks) * 0x4000, 0x4000);
    for_rom = gb->rom;
  }
  return mirror;
}

// The routines whose C counts the original's clock itself, through their ret / reti (the decomp's
// gb_hw_cycles, 579e8a6): run as a hook, the port adds no closing `ret` time for them. Others that
// call one of them (WaitVRAM) still get theirs.
static const char *const timed_routines[] = {"LCDStatInterrupt", "LCDStatHandler", "LCDStatDisableSprites",
                                             "LCDStatScrollXPerLine", "LCDStatScrollYPerLine", "WaitVRAM"};
static uint8_t *g_timed;              // per hook_table index (hooks_init)
static bool hw_clocked;               // the top-level routine is one of them
static bool hw_ticked;                // gb_hw_cycles ran since the last register access: no polling pass
static u32 hw_cycle_total;            // T-cycles counted by gb_hw_cycles in this call
static int hw_access_debt;            // machine cycles gb_hw_cycles_into ran ahead (hw_cycles)

static void hooks_init_tables(void) {
  free(g_timed);
  g_timed = calloc((size_t)hook_count + 1, 1);
  for (int i = 0; g_timed && i < hook_count; i++)
    for (size_t k = 0; k < sizeof timed_routines / sizeof timed_routines[0]; k++)
      if (!strcmp(hook_table[i].name, timed_routines[k])) g_timed[i] = 1;
}

static void run_thunk(GB *gb, const HookEntry *e) {
  hw_gb = gb;
  io_log_real = 0;
  hw_clocked = g_timed && g_timed[e - hook_table];
  hw_ticked = false;
  hw_cycle_total = 0;
  hw_access_debt = 0;
  hw_sp = gb->sp;
  hw_count = 0;
  hw_overflow = false;
  hw_restarted = false;
  hw_yields = 0;
  hw_hung = false;
  hw_hung_jump = 0;
  gb_rom = hook_rom(gb);
  gb_bank = (uint8_t)gb->rom_bank;
  // DWM_HOOK_TRACE=1: each C call and its return on stderr, with the machine's frame (research)
  static int trace = -1;
  if (trace < 0) trace = getenv("DWM_HOOK_TRACE") != NULL;
  if (trace)
    fprintf(stderr, "C %s in  frame %llu bank %02x sp %04x DE %02x%02x HL %02x%02x\n", e->name,
            (unsigned long long)gb->frame_count, (unsigned)gb->rom_bank, gb->sp, gb->d, gb->e, gb->h, gb->l);
  uint64_t c0 = gb->mcycles;
  if (!hw_setjmp(hw_restart_jmp)) e->thunk(gb);
  else hw_restarted = true;
  io_log_real = 1;
  // DWM_TIME_TRACE=1: the machine cycles each timed routine's C took (research)
  static int ttrace = -1;
  if (ttrace < 0) ttrace = getenv("DWM_TIME_TRACE") != NULL;
  if (ttrace && hw_clocked)
    fprintf(stderr, "T %s %llu frame %llu ly %d\n", e->name, (unsigned long long)(gb->mcycles - c0) * 4,
            (unsigned long long)gb->frame_count, gb->mem[0xff44]);
  if (trace) fprintf(stderr, "C %s out bank %02x\n", e->name, gb_bank);
  if (gb_bank != (uint8_t)gb->rom_bank) gb->rom_bank = gb_bank;
}

// ---------------------------------------------------------------------------------------------
// shadow mode

#define SHADOW_MAX 64                 // nested shadowed calls (the frame dispatchers in C add several levels)
#define SHADOW_LO 0x8000              // the C only writes memory from here up
#define SHADOW_HW_MAX GB_HW_LOG_MAX   // the C's hardware writes kept per call (grown as needed: a
                                      // battle's set-up loads tens of thousands of VRAM bytes)

typedef struct {
  int idx;
  uint16_t entry_sp, ret_sp, ret_pc;
  uint64_t irq;
  uint8_t regs[8];                  // a f b c d e h l, as the C left them
  uint8_t mem[0x10000 - SHADOW_LO]; // memory as the C left it
  uint8_t io_seen[0x80];            // the registers as the CPU read them at the call
  uint8_t io_last[0x80];            // the original's last write to each register
  uint8_t io_writes[0x80];          // 0 none, 1 one value (perhaps written more than once), 2 several values
  // the C's hardware writes in order, when it went through the hardware layer (reads left out);
  // the original's are orig_log[orig_start..] (one log shared by the nested calls)
  GbHwEvent *hw_c;
  uint32_t n_c, cap_c, orig_start;
  bool c_over;
  bool poked;                       // a test poke (dwm-headless rules) changed memory while it ran
} ShadowFrame;

// the original's hardware writes while any routine is shadowed, in order
#define ORIG_LOG_MAX (1u << 20)
static GbHwEvent *orig_log;
static uint32_t orig_n;
static bool orig_over;

static ShadowFrame *g_frames;
static uint8_t g_saved[0x10000 - SHADOW_LO];

static void regs_get(const GB *gb, uint8_t r[8]) {
  r[0] = gb->a; r[1] = gb->f; r[2] = gb->b; r[3] = gb->c; r[4] = gb->d; r[5] = gb->e; r[6] = gb->h; r[7] = gb->l;
}
static void regs_set(GB *gb, const uint8_t r[8]) {
  gb->a = r[0]; gb->f = r[1]; gb->b = r[2]; gb->c = r[3]; gb->d = r[4]; gb->e = r[5]; gb->h = r[6]; gb->l = r[7];
}

static bool shadow_begin(GB *gb, int idx) {
  if (!g_frames) g_frames = calloc(SHADOW_MAX, sizeof *g_frames);
  if (!g_frames || hook_shadow_depth == SHADOW_MAX) return false;
  // a jump back to a routine's own first instruction while it runs is not a new call
  if (hook_shadow_depth) {
    const ShadowFrame *top = &g_frames[hook_shadow_depth - 1];
    if (top->idx == idx && gb->sp == top->entry_sp) return false;
  }
  ShadowFrame *fr = &g_frames[hook_shadow_depth];
  uint8_t entry_regs[8];
  regs_get(gb, entry_regs);
  uint32_t bank = gb->rom_bank;
  memcpy(g_saved, gb->mem + SHADOW_LO, sizeof g_saved);
  io_sync_in(gb);                     // the C sees the registers as the CPU does (restored below)
  memcpy(fr->io_seen, io_seen, sizeof fr->io_seen);
  memset(fr->io_writes, 0, sizeof fr->io_writes);
  if (!hook_shadow_depth) { orig_n = 0; orig_over = false; }
  hw_shadow = true;
  hw_snapped = false;
  memset(io_moved, 0, sizeof io_moved);
  run_thunk(gb, &hook_table[idx]);
  hw_shadow = false;
  bool restarted = hw_restarted;
  // a register the hardware changed while the C ran (time passing, a write's side effect) is
  // compared against what it reads now, not at the call
  for (int r = 0; r < 0x80; r++)
    if (io_moved[r]) fr->io_seen[r] = io_seen[r];
  regs_get(gb, fr->regs);
  memcpy(fr->mem, gb->mem + SHADOW_LO, sizeof fr->mem);
  // the C's hardware writes, then undo what they did outside memory (banks, sound, the cartridge)
  fr->n_c = 0;
  fr->c_over = hw_overflow;
  for (uint32_t i = 0; i < hw_count; i++) {
    if (hw_events[i].kind == GB_HW_IO_READ) continue;
    if (fr->n_c == SHADOW_HW_MAX) { fr->c_over = true; break; }
    if (fr->n_c == fr->cap_c) {
      uint32_t cap = fr->cap_c ? fr->cap_c * 2 : 4096;
      GbHwEvent *grown = realloc(fr->hw_c, sizeof *grown * cap);
      if (!grown) { fr->c_over = true; break; }
      fr->hw_c = grown;
      fr->cap_c = cap;
    }
    fr->hw_c[fr->n_c++] = hw_events[i];
  }
  if (hw_snapped) {
    gb_apu_sync(gb);
    uint32_t ring_r = gb->apu.ring_r, ring_w = gb->apu.ring_w;
    gb_state_load(gb, hw_snap, gb_state_size());
    link_partner = hw_link_snap;
    gb->apu.ring_r = ring_r;
    gb->apu.ring_w = ring_w;
    hw_snapped = false;
  }
  memcpy(gb->mem + SHADOW_LO, g_saved, sizeof g_saved);
  regs_set(gb, entry_regs);
  gb->rom_bank = bank;
  if (hw_hung) {                      // see SHADOW_YIELD_MAX: the original runs
    HookStat *st = &g_stats[idx];
    st->mismatches++;
    if (!st->first[0])
    {
      if (hw_hung_jump)
        snprintf(st->first, sizeof st->first, "frame %llu: the C jumped to %02x:%04x, which ran as the original and never returned; abandoned",
                 (unsigned long long)gb->frame_count, (unsigned)(hw_hung_jump >> 16), (unsigned)(hw_hung_jump & 0xffff));
      else
        snprintf(st->first, sizeof st->first, "frame %llu: the C waited ~300 frames in gb_hw_yield (a wait on a button?) and was abandoned",
                 (unsigned long long)gb->frame_count);
    }
    return false;
  }
  if (restarted) return false;        // the C started the game over: nothing to compare, the original runs
  fr->orig_start = orig_n;
  fr->idx = idx;
  fr->entry_sp = gb->sp;
  // a routine that ends the interrupt handler (@exit reti, entered by a jump with the handler's
  // saved pairs on the stack) returns to the word under them, not to the top word (a saved pair)
  uint16_t skip = hook_table[idx].exit_kind == 2 ? (uint16_t)(2 * hook_table[idx].exit_words) : 0;
  fr->ret_sp = (uint16_t)(gb->sp + skip + 2);
  fr->ret_pc = (uint16_t)(bus_read(gb, (uint16_t)(gb->sp + skip)) | (bus_read(gb, (uint16_t)(gb->sp + skip + 1)) << 8));
  fr->irq = gb->irq_count;
  fr->poked = false;
  hook_shadow_depth++;
  return true;
}

// A test poke (dwm-headless rules, reopen sets, --battle-s) changed memory between frames while
// these calls were open: their results are not compared, and adopt keeps the original's registers.
// The pokes land on the same frames in every mode (12-18: they used to wait for no open call,
// which only happens in shadow and adopt, so an adopt run with nothing adopted parted from off).
void hook_shadow_poked(void) {
  for (int d = 0; d < hook_shadow_depth; d++) g_frames[d].poked = true;
}

// the original's register writes, for every routine being shadowed
static void watch_io(GB *gb, uint8_t r, uint8_t v) {
  (void)gb;
  for (int d = 0; d < hook_shadow_depth; d++) {
    ShadowFrame *fr = &g_frames[d];
    if (fr->io_writes[r] && fr->io_last[r] != v) fr->io_writes[r] = 2;
    else if (!fr->io_writes[r]) fr->io_writes[r] = 1;
    fr->io_last[r] = v;
  }
}

// the original's hardware writes, in order, for every routine being shadowed
static void watch_bus(GB *gb, uint16_t a, uint8_t v) {
  (void)gb;
  if (!hook_shadow_depth) return;
  if (!orig_log) orig_log = malloc(sizeof *orig_log * ORIG_LOG_MAX);
  if (!orig_log || orig_n == ORIG_LOG_MAX) { orig_over = true; return; }
  GbHwEvent *e = &orig_log[orig_n++];
  e->kind = a < 0x8000 ? GB_HW_MBC_WRITE : a < 0xa000 ? GB_HW_VRAM_WRITE : a < 0xff00 ? GB_HW_OAM_WRITE : GB_HW_IO_WRITE;
  e->addr = a;
  e->value = v;
}

// a cartridge write names its register by the address range; the rest of the address is ignored
static uint16_t hw_canon(const GbHwEvent *e) {
  if (e->kind != GB_HW_MBC_WRITE) return e->addr;
  return e->addr < 0x2000 ? 0x0000 : e->addr < 0x3000 ? 0x2000 : e->addr < 0x4000 ? 0x3000 : e->addr < 0x6000 ? 0x4000 : 0x6000;
}

// When the C went through the hardware layer, its writes must be the original's, one for one, in
// order. Returns the number of characters added to `why`.
static int hw_compare(const ShadowFrame *fr, char *why, int size) {
  if (fr->c_over || orig_over) return snprintf(why, (size_t)size, "too many hardware writes to compare; ");
  uint32_t n_orig = orig_n - fr->orig_start;
  uint32_t n = fr->n_c < n_orig ? fr->n_c : n_orig;
  for (uint32_t i = 0; i < n; i++) {
    const GbHwEvent *o = &orig_log[fr->orig_start + i], *c = &fr->hw_c[i];
    if (o->kind != c->kind || hw_canon(o) != hw_canon(c) || o->value != c->value)
      return snprintf(why, (size_t)size, "hardware write %u: original %04x=%02x, C %04x=%02x; ", (unsigned)i, o->addr,
                      o->value, c->addr, c->value);
  }
  if (fr->n_c != n_orig)
    return snprintf(why, (size_t)size, "hardware writes: original %u, C %u; ", (unsigned)n_orig, (unsigned)fr->n_c);
  return 0;
}

static const char *reg_names[] = {"A", "F", "B", "C", "D", "E", "H", "L"};
static const uint16_t reg_bits[] = {HR_A, HR_F, HR_B, HR_C, HR_D, HR_E, HR_H, HR_L};

static bool skipped(const HookEntry *e, uint16_t entry_sp, uint32_t a) {
  if (a >= 0xe000 && a < 0xfe00) return true;           // echo: not stored
  if (a >= 0xfea0 && a < 0xff80) return true;           // unusable, IO
  if (a == 0xffff) return true;
  if (a < entry_sp && a + 0x200 >= entry_sp) return true; // the stack below the return address
  for (int i = 0; i < e->n_scratch; i++)
    if (a >= e->scratch[i].lo && a <= e->scratch[i].hi) return true;
  return false;
}

static void shadow_finish(GB *gb, const ShadowFrame *fr) {
  const HookEntry *e = &hook_table[fr->idx];
  HookStat *st = &g_stats[fr->idx];
  if (g_mode == HOOK_ADOPT && st->enabled) {
    // compare first (below), then leave the C's registers in place of the original's
    uint8_t keep[8];
    memcpy(keep, fr->regs, 8);
    if (fr->poked) { st->inconclusive++; return; }
    if (gb->irq_count != fr->irq) st->inconclusive++;
    else {
      g_mode = HOOK_SHADOW;           // reuse the comparison
      shadow_finish(gb, fr);
      g_mode = HOOK_ADOPT;
    }
    uint8_t now[8];
    regs_get(gb, now);
    for (int r = 0; r < 8; r++)
      if (hook_adopt_mask & (1 << r)) now[r] = keep[r];
    // bit 8: of F take only Z and C from the C (N and H stay the original's)
    if ((hook_adopt_mask & 0x100) && !(hook_adopt_mask & 2)) now[1] = (uint8_t)((now[1] & 0x6f) | (keep[1] & 0x90));
    regs_set(gb, now);
    return;
  }
  if (gb->irq_count != fr->irq || fr->poked) { st->inconclusive++; return; }
  st->compared++;
  char why[256];
  int w = 0;
  why[0] = 0;
  uint8_t orig[8];
  regs_get(gb, orig);
  for (int r = 0; r < 8; r++) {
    if (r == 1) continue;   // F: only the declared flags
    bool declared = e->outs & reg_bits[r];
    if (orig[r] == fr->regs[r]) continue;
    if (declared) {
      if (w < (int)sizeof why - 40)
        w += snprintf(why + w, sizeof why - (size_t)w, "%s: original %02x, C %02x; ", reg_names[r], orig[r], fr->regs[r]);
    } else
      st->drift |= reg_bits[r];
  }
  // the declared flags: one at a time (ZF NF HF CF), or all four (F=@f)
  static const struct { uint16_t bit; uint8_t mask; const char *name; } flags[] = {
    {HR_ZF, FZ, "ZF"}, {HR_NF, FN, "NF"}, {HR_HF, FH, "HF"}, {HR_CF, FC, "CF"}};
  for (int k = 0; k < 4; k++) {
    bool declared = (e->outs & flags[k].bit) || (e->outs & HR_F);
    if (declared && ((orig[1] ^ fr->regs[1]) & flags[k].mask) && w < (int)sizeof why - 40)
      w += snprintf(why + w, sizeof why - (size_t)w, "%s: original %d, C %d; ", flags[k].name,
                    !!(orig[1] & flags[k].mask), !!(fr->regs[1] & flags[k].mask));
  }
  int diffs = 0;
  for (uint32_t a = SHADOW_LO; a < 0x10000; a++) {
    uint8_t o = gb->mem[a], c = fr->mem[a - SHADOW_LO];
    if (o == c || skipped(e, fr->entry_sp, a)) continue;
    if (++diffs <= 3 && w < (int)sizeof why - 40)
      w += snprintf(why + w, sizeof why - (size_t)w, "%04x: original %02x, C %02x; ", (unsigned)a, o, c);
  }
  if (diffs > 3 && w < (int)sizeof why - 40) w += snprintf(why + w, sizeof why - (size_t)w, "%d bytes differ; ", diffs);
  // A C that used the hardware layer: its writes against the original's, in order. The registers it
  // wrote that way are settled by that; the rest are checked as below.
  bool via_hw[0x80] = {false};
  if (fr->n_c || fr->c_over) {
    for (uint32_t i = 0; i < fr->n_c; i++)
      if (fr->hw_c[i].kind == GB_HW_IO_WRITE && fr->hw_c[i].addr < 0xff80) via_hw[fr->hw_c[i].addr & 0x7f] = true;
    if (w < (int)sizeof why - 80) w += hw_compare(fr, why + w, (int)sizeof why - w);
    if (w > (int)sizeof why - 1) w = (int)sizeof why - 1;
  }
  // the registers: what the C leaves in each one (written back through io_write in `on` mode)
  // against what the original wrote there. Several different values in one register (a palette
  // or VRAM port, a channel set up and restarted) cannot be done by one write afterwards: such a
  // routine needs the hardware layer.
  for (int r = 0; r < 0x80; r++) {
    if (via_hw[r]) continue;
    uint8_t c = fr->mem[0xff00 + r - SHADOW_LO];
    bool c_wrote = c != fr->io_seen[r];
    int ow = fr->io_writes[r];
    const char *bad = NULL;
    if (ow == 2) bad = "original writes several values";
    else if (c_wrote && !ow) bad = "only the C writes";
    else if (ow && c_wrote && c != fr->io_last[r]) bad = "different value";
    else if (ow && !c_wrote && fr->io_last[r] != fr->io_seen[r]) bad = "only the original writes";
    if (bad && w < (int)sizeof why - 60)
      w += snprintf(why + w, sizeof why - (size_t)w, "ff%02x: %s (original %02x, C %02x); ", r, bad, fr->io_last[r], c);
  }
  if (w) {
    st->mismatches++;
    if (!st->first[0])
      snprintf(st->first, sizeof st->first, "frame %llu, from %04x: %s", (unsigned long long)gb->frame_count, fr->ret_pc, why);
  }
}

void hook_shadow_check(GB *gb) {
  while (hook_shadow_depth) {
    ShadowFrame *top = &g_frames[hook_shadow_depth - 1];
    if (gb->sp == top->ret_sp && gb->pc == top->ret_pc) {
      hook_shadow_depth--;
      shadow_finish(gb, top);
      continue;                       // an outer routine may return at the same instruction
    }
    if (gb->sp > top->ret_sp) {       // left without returning (the stack was reset)
      g_stats[top->idx].inconclusive++;
      hook_shadow_depth--;
      continue;
    }
    break;
  }
}

// ---------------------------------------------------------------------------------------------

// ---------------------------------------------------------------------------------------------
// The C stack (co.h, 12-18): in `on` mode each top-level C call runs there. When its waits (gb_hw_yield,
// gb_hw_delay, a register poll, original code it jumped to) reach the end of the host's frame (the
// picture finished, or gb_run_frame's time for it with the LCD off), the C parks: gb_step returns with
// the call still open, and the host does its frame (buttons, picture, sound). The next gb_step goes
// back into the C. So a C wait for a button ends as on hardware (PrintTextUntilDone).
static GB *c_gb;
static int c_idx;
static bool c_done, c_on_stack, c_ready;
bool hook_c_parked;                // a C call waits on the C stack for the next frame
static int c_suppress;                // gb_call (Diorama's map reads) runs C on the host's stack
uint64_t hook_frame_end = UINT64_MAX; // gb_run_frame's time limit for the current frame
static bool hook_finish(GB *gb, int idx);

static void c_main(void) {
  for (;;) {
    run_thunk(c_gb, &hook_table[c_idx]);
    c_done = true;
    c_on_stack = false;
    co_to_host();
  }
}

static bool c_stack_usable(void) {
  static int off = -1;               // DWM_NO_C_STACK, read once (getenv on every call cost a third of the speed)
  if (off < 0) off = getenv("DWM_NO_C_STACK") != NULL;
  if (c_suppress || off || !co_ok()) return false;
  if (!c_ready) c_ready = co_start(c_main);
  return c_ready;
}

static void c_switch_in(void) {
  c_on_stack = true;
  co_to_c();
}

// at the end of a frame's worth of time inside a C call on the C stack: back to the host
static void c_park(GB *gb) {
  if (!c_on_stack || !(gb->frame_ready || gb->cycles >= hook_frame_end)) return;
  hook_c_parked = true;
  c_on_stack = false;
  // while parked the machine holds the hardware's own register bytes (a hash, a state, the HD scene
  // read them), and the C sees what the CPU would read when it goes on
  io_hw_enter(gb);
  co_to_host();
  // resumed by hook_c_resume, the host's frame done
  io_hw_leave(gb);
  hook_c_parked = false;
}

bool hook_c_busy(void) { return hook_c_parked; }
GB *hook_machine(void) { return hw_gb; }

bool hook_c_resume(GB *gb) {
  if (!hook_c_parked || c_suppress) return false;
  c_switch_in();
  if (c_done) hook_finish(gb, c_idx);
  return true;
}

void hook_c_abandon(void) {
  if (!hook_c_parked) return;
  hook_c_parked = false;
  c_on_stack = false;
  co_reset();
}

// What a parked call goes on with besides its stack and the machine. gb_call runs other C meanwhile (HD Enhanced's
// figures under a menu, a map's reads), which has the same globals: a parked unpacker went on reading from
// another bank (12-23: brown dirt for a floor's mounds, a party picture all noise), so they are put back after it.
static struct {
  bool on, clocked, ticked, overflow, restarted, hung, exit_taken, active;
  GB *gb;
  GbRegs regs;
  const uint8_t *rom;
  uint8_t bank, raw[0x80], seen[0x80], cval[0x80];
  bool poked[0x80], moved[0x80];
  uint16_t sp;
  uint32_t count, yields, hung_jump;
  u32 cycle_total;
  int debt, log_real;
  HwJmp jmp;
} parked;

static void parked_keep(void) {
  parked.on = hook_c_parked;
  if (!parked.on) return;
  parked.clocked = hw_clocked, parked.ticked = hw_ticked, parked.overflow = hw_overflow, parked.restarted = hw_restarted;
  parked.hung = hw_hung, parked.exit_taken = hook_exit_taken, parked.active = hook_active;
  parked.gb = hw_gb, parked.regs = gb_regs, parked.rom = gb_rom, parked.bank = gb_bank, parked.sp = hw_sp;
  parked.count = hw_count, parked.yields = hw_yields, parked.hung_jump = hw_hung_jump, parked.cycle_total = hw_cycle_total;
  parked.debt = hw_access_debt, parked.log_real = io_log_real;
  memcpy(parked.raw, io_raw, 0x80), memcpy(parked.seen, io_seen, 0x80), memcpy(parked.cval, io_cval, 0x80);
  memcpy(parked.poked, io_poked, sizeof io_poked), memcpy(parked.moved, io_moved, sizeof io_moved);
  memcpy(&parked.jmp, &hw_restart_jmp, sizeof parked.jmp);
}
static void parked_back(void) {
  if (!parked.on || !hook_c_parked) return;
  hw_clocked = parked.clocked, hw_ticked = parked.ticked, hw_overflow = parked.overflow, hw_restarted = parked.restarted;
  hw_hung = parked.hung, hook_exit_taken = parked.exit_taken, hook_active = parked.active;
  hw_gb = parked.gb, gb_regs = parked.regs, gb_rom = parked.rom, gb_bank = parked.bank, hw_sp = parked.sp;
  hw_count = parked.count, hw_yields = parked.yields, hw_hung_jump = parked.hung_jump, hw_cycle_total = parked.cycle_total;
  hw_access_debt = parked.debt, io_log_real = parked.log_real;
  memcpy(io_raw, parked.raw, 0x80), memcpy(io_seen, parked.seen, 0x80), memcpy(io_cval, parked.cval, 0x80);
  memcpy(io_poked, parked.poked, sizeof io_poked), memcpy(io_moved, parked.moved, sizeof io_moved);
  memcpy(&hw_restart_jmp, &parked.jmp, sizeof parked.jmp);
  parked.on = false;
}

void hook_c_suppress(int d) {
  if (d > 0 && !c_suppress) parked_keep();
  c_suppress += d;
  if (d < 0 && !c_suppress) parked_back();
}

int hook_find(uint8_t bank, uint16_t addr) {
  if (!g_order) return -1;
  return find(addr < 0x4000 ? 0 : bank, addr);
}

bool hook_dispatch(GB *gb) {
  uint16_t pc = gb->pc;
  if (pc >= 0x8000 || !(hook_addr_bits[pc >> 3] & (1 << (pc & 7)))) return false;
  int idx = find(pc < 0x4000 ? 0 : (uint8_t)gb->rom_bank, pc);
  if (idx < 0) return false;
  HookStat *st = &g_stats[idx];
  // DivideBCByDE with DE = 0 loops forever in the original too (the decomp's C leaves it undefined):
  // only the original runs. The other dividers answer a divisor of 0 as the original does since the
  // decomp's 94529a4 (12-18; bf_skills2 reached DivideHLByBC with BC = 0).
  if (pc == 0x0abf && gb->d == 0 && gb->e == 0) return false;
  if (g_mode == HOOK_SHADOW || g_mode == HOOK_ADOPT) {
    if (shadow_begin(gb, idx)) st->calls++;
    return false;                     // the original runs
  }
  if (!st->enabled) return false;
  st->calls++;
  io_sync_in(gb);
  hook_exit_taken = false;
  if (c_stack_usable()) {
    // on the C stack: a wait across a frame's end hands back to the host loop (c_park) and the next
    // gb_step resumes it (hook_c_resume)
    c_gb = gb;
    c_idx = idx;
    c_done = false;
    c_switch_in();
    if (!c_done) return true;
  } else {
    run_thunk(gb, &hook_table[idx]);
  }
  return hook_finish(gb, idx);
}

// the end of an `on` call once its C has returned: registers out, the exit, the routine's `ret`
static bool hook_finish(GB *gb, int idx) {
  io_sync_out(gb);
  const HookEntry *he = &hook_table[idx];
  bool reti = false;
  if (he->exit_kind == 2 && !hw_restarted) {
    // the end of an interrupt handler: the saved words come off (the C put them back in the
    // registers), then the interrupt's return address, with interrupts on (`reti`)
    gb->sp = (uint16_t)(gb->sp + 2 * he->exit_words);
    reti = true;
  } else if (he->exit_kind == 1 && hook_exit_taken && !hw_restarted) {
    // returned from its caller too: its own return address went into the named pairs (pop af ...)
    uint16_t own = (uint16_t)(bus_read(gb, gb->sp) | (bus_read(gb, (uint16_t)(gb->sp + 1)) << 8));
    if (he->exit_pairs & 1) { gb->a = (uint8_t)(own >> 8); gb->f = (uint8_t)(own & 0xf0); }
    if (he->exit_pairs & 2) { gb->b = (uint8_t)(own >> 8); gb->c = (uint8_t)own; }
    if (he->exit_pairs & 4) { gb->d = (uint8_t)(own >> 8); gb->e = (uint8_t)own; }
    if (he->exit_pairs & 8) { gb->h = (uint8_t)(own >> 8); gb->l = (uint8_t)own; }
    gb->sp = (uint16_t)(gb->sp + 2);
  }
  if (hw_restarted) {
    gb->pc = RESTART_PC;              // `jp $015a`, with its time
    for (int i = 0; i < 4; i++) gb_tick(gb);
    return true;
  }
  // the routine's `ret`, with its time, so a loop of hooked calls still lets the clock run (a C
  // that counted its clock with gb_hw_cycles counted the ret too)
  uint16_t sp = gb->sp;
  gb->pc = (uint16_t)(bus_read(gb, sp) | (bus_read(gb, (uint16_t)(sp + 1)) << 8));
  gb->sp = (uint16_t)(sp + 2);
  if (!hw_clocked)
    for (int i = 0; i < 4; i++) gb_tick(gb);
  // (the handlers' C turns interrupts back on itself, gb_hw_reti; @exit reti routines too)
  (void)reti;
  return true;
}

void hooks_report(FILE *out, bool all) {
  int used = 0, bad = 0;
  for (int i = 0; i < hook_count; i++) {
    const HookStat *s = &g_stats[i];
    if (s->calls) used++;
    if (s->mismatches) bad++;
  }
  fprintf(out, "hooks: %d converted routines, %d called, %d with mismatches (mode %s)\n", hook_count, used, bad,
          g_mode == HOOK_ON ? "on" : g_mode == HOOK_SHADOW ? "shadow" : g_mode == HOOK_ADOPT ? "adopt" : "off");
  if (missing_runs) fprintf(out, "hooks: %llu jumps to routines not in C ran as the original\n", missing_runs);
  for (int i = 0; i < hook_count; i++) {
    const HookStat *s = &g_stats[i];
    const HookEntry *e = &hook_table[i];
    if (!all && !s->mismatches) continue;
    if (!all && !s->calls) continue;
    char drift[64] = "";
    int w = 0;
    for (int r = 0; r < 8; r++)
      if (s->drift & reg_bits[r]) w += snprintf(drift + w, sizeof drift - (size_t)w, "%s", reg_names[r]);
    fprintf(out, "  %02x:%04x %-34s calls %-8llu compared %-8llu bad %-6llu unsure %-6llu%s%s%s%s\n", e->bank, e->addr,
            e->name, (unsigned long long)s->calls, (unsigned long long)s->compared, (unsigned long long)s->mismatches,
            (unsigned long long)s->inconclusive, drift[0] ? " clobbers " : "", drift, s->first[0] ? "\n      first: " : "",
            s->first);
  }
}

void hooks_report_json(FILE *out) {
  fprintf(out, "[\n");
  for (int i = 0; i < hook_count; i++) {
    const HookStat *s = &g_stats[i];
    const HookEntry *e = &hook_table[i];
    char first[300];
    int w = 0;
    for (const char *p = s->first; *p && w < (int)sizeof first - 2; p++)
      if (*p != '"' && *p != '\\') first[w++] = *p;
    first[w] = 0;
    fprintf(out, "  {\"addr\": \"%02x:%04x\", \"name\": \"%s\", \"calls\": %llu, \"compared\": %llu, \"mismatches\": %llu, "
                 "\"inconclusive\": %llu, \"drift\": %u, \"first\": \"%s\"}%s\n",
            e->bank, e->addr, e->name, (unsigned long long)s->calls, (unsigned long long)s->compared,
            (unsigned long long)s->mismatches, (unsigned long long)s->inconclusive, s->drift, first,
            i + 1 < hook_count ? "," : "");
  }
  fprintf(out, "]\n");
}

// ---------------------------------------------------------------------------------------------
// The hardware layer (hw/gb_hw.h): converted C that writes a register, video memory, a palette, the
// sprite table or a bank goes through these, and each write goes through this core's bus as the
// original's instruction would, at that moment, in order. During the routine the registers' memory
// bytes hold what the CPU reads (io_sync_in), so a write here keeps those bytes in step.
//
// In shadow mode the C runs on the real machine and is undone afterwards: the first write that
// reaches beyond memory (a bank, the sound, the cartridge) saves the machine, and shadow_begin puts
// it back. The writes are logged and compared with the original's (watch_bus).

static void hw_log_add(uint8_t kind, uint16_t a, uint8_t v) {
  if (hw_count == GB_HW_LOG_MAX) { hw_overflow = true; return; }
  hw_events[hw_count].kind = kind;
  hw_events[hw_count].addr = a;
  hw_events[hw_count].value = v;
  hw_events[hw_count].cycle = hw_cycle_total;
  hw_count++;
}

static void hw_bus(uint8_t kind, uint16_t a, uint8_t v) {
  hw_log_add(kind, a, v);
  {
    // DWM_HOOK_TRACE: every millionth hardware write of one C call, to find a C loop that never ends
    static int trace = -1;
    if (trace < 0) trace = getenv("DWM_HOOK_TRACE") != NULL;
    static unsigned long nw;
    if (trace && ++nw % 1000000 == 0)
      fprintf(stderr, "hw write %lu: kind %d %04x=%02x (bank %02x, $ffb3-b6 %02x%02x %02x%02x)\n", nw, kind, a, v,
              gb_bank, gb_mem[0xffb4], gb_mem[0xffb3], gb_mem[0xffb6], gb_mem[0xffb5]);
  }
  GB *gb = hw_gb;
  if (!gb) return;
  hw_snap_take(gb);
  // these are the C's writes, not the original's
  void (*iw)(GB *, uint8_t, uint8_t) = io_write_watch;
  void (*bw)(GB *, uint16_t, uint8_t) = bus_write_watch;
  io_write_watch = NULL;
  bus_write_watch = NULL;
  if (a >= 0xff00 && a < 0xff80) {
    io_hw_enter(gb);
    io_poked[a & 0x7f] = false;       // this write is the register's value now
    bus_write(gb, a, v);
    io_hw_leave(gb);
    io_moved[a & 0x7f] = false;       // the C's own write, compared through the log
  } else {
    bus_write(gb, a, v);
  }
  io_write_watch = iw;
  bus_write_watch = bw;
}

void gb_hw_write(u8 reg, u8 value) { hw_ticked = false; hw_bus(GB_HW_IO_WRITE, (uint16_t)(0xff00 | reg), value); }

// A register that changes on its own (the joypad, DIV, TIMA, IF, NR52, STAT, LY).
static bool hw_live(u8 reg) {
  return reg == 0x00 || reg == 0x04 || reg == 0x05 || reg == 0x0f || reg == 0x26 || reg == 0x41 || reg == 0x44;
}

// The converted C runs in no time. A routine that reads such a register again with nothing in
// between is waiting for the hardware (WaitVRAM's loop on STAT): each read after the first lets the
// hardware run for one pass of the original's loop (ldh a,[r] / bit n,a / jr nz: 8 M-cycles), or
// the loop would never end. Interrupts that come due stay pending until the routine returns. In
// shadow mode the machine is saved first, so the time is undone with the rest.
// time passing inside a hook is the machine's doing, not the C's: in shadow mode the machine is
// saved first (undone with the rest), and the write watches don't count what the hardware does
static void hw_time_begin(GB *gb, void (**iw)(GB *, uint8_t, uint8_t), void (**bw)(GB *, uint16_t, uint8_t)) {
  hw_snap_take(gb);
  *iw = io_write_watch;
  *bw = bus_write_watch;
  io_write_watch = NULL;
  bus_write_watch = NULL;
  io_hw_enter(gb);
}

static void hw_time_end(GB *gb, void (*iw)(GB *, uint8_t, uint8_t), void (*bw)(GB *, uint16_t, uint8_t)) {
  io_hw_leave(gb);
  io_write_watch = iw;
  bus_write_watch = bw;
}

u8 gb_hw_read(u8 reg) {
  GB *gb = hw_gb;
  uint16_t a = (uint16_t)(0xff00 | reg);
  const GbHwEvent *last = hw_count ? &hw_events[hw_count - 1] : NULL;
  bool polling = gb && !hw_ticked && hw_live(reg) && last && last->kind == GB_HW_IO_READ && last->addr == a;
  hw_ticked = false;
  // a wait that never ends (C waiting on a register the hardware never changes): say so once
  static long polls;
  polls = polling ? polls + 1 : 0;
  if (polls == 2000000)
    fprintf(stderr, "gb_hw_read: 2M polls of $ff%02x (last %02x, LCDC %02x, STAT %02x, LY %02x, IE %02x IME %d)\n",
            reg, last->value, gb->mem[0xff40], gb->mem[0xff41], gb->mem[0xff44], gb->mem[0xffff], gb->ime);
  if (polling) {
    void (*iw)(GB *, uint8_t, uint8_t), (*bw)(GB *, uint16_t, uint8_t);
    hw_time_begin(gb, &iw, &bw);
    for (int i = 0; i < 8; i++) gb_tick(gb);
    hw_time_end(gb, iw, bw);
    c_park(gb);
  }
  io_log_real = 1;
  uint8_t v = !gb ? gb_mem[a] : reg < 0x80 ? io_read(gb, reg) : gb->mem[a];
  io_log_real = 0;
  // a poll that reads the same value again is logged once (a long wait would fill the log)
  if (!(polling && last->value == v)) hw_log_add(GB_HW_IO_READ, a, v);
  return v;
}

// One pass of a wait loop in the original whose end only an interrupt handler can bring (the decomp's
// gb_hw_yield: SendLinkSyncByte waits for the serial interrupt to set a flag). Time passes for one
// pass (8 M-cycles), and if an enabled interrupt is due with IME on, the CPU takes it as it would
// between two of the loop's instructions: the original handler runs from its vector, with the
// routine's entry as the pushed address, until its RETI comes back there. Hooks are off meanwhile
// (the handler runs as the original), and its writes are the machine's, not the C's. Not logged:
// the original logs nothing for it.
#define YIELD_STEP_MAX 2000000        // a handler that never returns: give up rather than hang

// A due interrupt (IME on) taken between two of a wait loop's instructions, as gb_hw_yield
// describes: its original handler runs, hooks off, until it comes back to the routine's PC and SP.
static void hw_take_due_interrupt(GB *gb) {
  if (gb->ime && (gb->mem[0xffff] & gb->mem[0xff0f] & 0x1f)) {
    uint8_t regs[8];
    regs_get(gb, regs);
    uint16_t pc = gb->pc, sp = gb->sp;
    bool active = hook_active;
    int depth = hook_shadow_depth;
    void (*sw)(GB *, uint16_t, uint16_t) = step_watch;
    hook_active = false;
    hook_shadow_depth = 0;
    step_watch = NULL;
    cpu_dispatch_interrupt(gb);
    for (long n = 0; n < YIELD_STEP_MAX && !(gb->pc == pc && gb->sp == sp); n++) gb_step(gb);
    step_watch = sw;
    hook_shadow_depth = depth;
    hook_active = active;
    gb->pc = pc;
    gb->sp = sp;
    regs_set(gb, regs);
    gb_bank = (uint8_t)gb->rom_bank;
  }
}

// The original spends t clock cycles (4.19 MHz, 4 a machine cycle) here before its next hardware
// access (the decomp's gb_hw_cycles, for the routines whose timing on the line matters: the LCD
// status handlers, WaitVRAM). The hardware runs that long; an interrupt that comes due with IME on
// is taken at the end, as between two instructions. From then on the call adds no time of its own.
// The core does a memory access after ticking its machine cycle (cpu.c rd / wr: gb_tick, then the
// bus), so an access "t cycles into" an instruction is seen after t + 4: gb_hw_cycles_into runs one
// machine cycle more, and the next span one less.
static void hw_cycles(u16 t, bool boundary) {
  GB *gb = hw_gb;
  if (!gb) return;
  // the core does a memory access after ticking its machine cycle (cpu.c rd / wr: gb_tick, then the
  // bus), so an access "t cycles into" an instruction is seen after t + 4: the span up to it runs one
  // machine cycle more, and the next one less
  if (!boundary) t = (u16)(t + 4), hw_access_debt++;
  else if (hw_access_debt && t >= 4) t = (u16)(t - 4), hw_access_debt--;
  hw_ticked = true;
  hw_cycle_total += t;
  void (*iw)(GB *, uint8_t, uint8_t), (*bw)(GB *, uint16_t, uint8_t);
  hw_time_begin(gb, &iw, &bw);
  for (int i = 0; i < t / 4; i++) gb_tick(gb);
  if (boundary) hw_take_due_interrupt(gb);
  hw_time_end(gb, iw, bw);
  if (boundary) c_park(gb);
}
void gb_hw_cycles(u16 t) { hw_cycles(t, true); }
u32 gb_hw_cycles_total(void) { return hw_cycle_total; }
// the first t cycles of the next instruction, up to its memory access: no interrupt there (not an
// instruction boundary)
void gb_hw_cycles_into(u16 t) { hw_cycles(t, false); }

void gb_hw_yield(void) {
  GB *gb = hw_gb;
  if (!gb) return;
  if (hw_shadow && ++hw_yields > SHADOW_YIELD_MAX) {
    hw_hung = true;
    hw_longjmp(hw_restart_jmp, 1);
  }
  void (*iw)(GB *, uint8_t, uint8_t), (*bw)(GB *, uint16_t, uint8_t);
  hw_time_begin(gb, &iw, &bw);
  for (int i = 0; i < 8; i++) gb_tick(gb);
  hw_take_due_interrupt(gb);
  hw_time_end(gb, iw, bw);
  c_park(gb);
}

// The decomp's gb_hw_delay: an empty countdown in the original (`dec hl / ld a, h / or l / jr nz`,
// 7 M-cycles a turn; SyncLinkCable's $6000). Time passes as long as that loop takes, and interrupts
// that fall due are taken between turns, as the original's loop would (IME on). 0 means 65536 turns.
void gb_hw_delay(u16 turns) {
  GB *gb = hw_gb;
  if (!gb) return;
  void (*iw)(GB *, uint8_t, uint8_t), (*bw)(GB *, uint16_t, uint8_t);
  hw_time_begin(gb, &iw, &bw);
  uint32_t n = turns ? turns : 0x10000u;
  for (uint32_t t = 0; t < n; t++) {
    for (int i = 0; i < 7; i++) gb_tick(gb);
    hw_take_due_interrupt(gb);
    if (c_on_stack && (gb->frame_ready || gb->cycles >= hook_frame_end)) {
      hw_time_end(gb, iw, bw);
      c_park(gb);
      hw_time_begin(gb, &iw, &bw);
    }
  }
  hw_time_end(gb, iw, bw);
}

// The game starting over (`jp $015a`, the decomp's gb_restart in gb_far.h): back to run_thunk,
// which leaves the routine; the CPU then goes on at $015a.
void gb_restart(void) {
  if (hw_gb) hw_longjmp(hw_restart_jmp, 1);
}

// In shadow mode, the hardware writes of original code run for the C (below) are the C's own.
static void missing_watch_bus(GB *gb, uint16_t a, uint8_t v) {
  (void)gb;
  hw_log_add(a < 0x8000 ? GB_HW_MBC_WRITE : a < 0xa000 ? GB_HW_VRAM_WRITE : a < 0xff00 ? GB_HW_OAM_WRITE : GB_HW_IO_WRITE,
             a, v);
}

// A jump through a pointer (gb_jump_hl in the decomp's c/gb_jump.c) to a routine with no C version
// yet: the original runs it, as a `call` would. Its registers come from gb_regs and go back there;
// it runs in the mapped bank (the caller's gb_bank, which the machine already has), with hooks off
// (the routines it calls run as the original too), from a return address of the hooked routine's
// own entry until it comes back there.
#define MISSING_STEP_MAX 50000000     // a routine that never returns: give up rather than hang
#define MISSING_SHADOW_MAX 4000000    // in shadow mode (about 60 frames of CPU): see below

void gb_hw_missing_routine(u8 bank, u16 addr) {
  GB *gb = hw_gb;
  (void)bank;
  if (!gb) return;
  missing_runs++;
  void (*iw)(GB *, uint8_t, uint8_t), (*bw)(GB *, uint16_t, uint8_t);
  hw_time_begin(gb, &iw, &bw);        // the snapshot in shadow mode, the core's own register bytes
  if (hw_shadow) bus_write_watch = missing_watch_bus;
  uint8_t regs[8];
  regs_get(gb, regs);
  uint16_t pc = gb->pc, sp = gb->sp;
  bool active = hook_active;
  int depth = hook_shadow_depth;
  void (*sw)(GB *, uint16_t, uint16_t) = step_watch;
  hook_active = false;
  hook_shadow_depth = 0;
  step_watch = NULL;
  gb->a = gb_regs.a; gb->f = (uint8_t)(gb_regs.f & 0xf0);
  gb->b = gb_regs.b; gb->c = gb_regs.c; gb->d = gb_regs.d; gb->e = gb_regs.e;
  gb->h = gb_regs.h; gb->l = gb_regs.l;
  gb->sp = (uint16_t)(sp - 2);        // the `call`
  bus_write(gb, (uint16_t)(gb->sp + 1), (uint8_t)(pc >> 8));
  bus_write(gb, gb->sp, (uint8_t)pc);
  gb->pc = addr;
  long n = 0, limit = hw_shadow ? MISSING_SHADOW_MAX : MISSING_STEP_MAX;
  while (n < limit && !(gb->pc == pc && gb->sp == sp)) {
    gb_step(gb);
    n++;
    if (c_on_stack && (gb->frame_ready || gb->cycles >= hook_frame_end)) {
      // original code waiting across frames (on mode): the host's frame, then on
      hw_time_end(gb, iw, bw);
      c_park(gb);
      hw_time_begin(gb, &iw, &bw);
      n = 0;
    }
  }
  if (n == limit && hw_shadow) {
    // shadow: the C jumped somewhere the original doesn't go (12-18: VBlankInterrupt's C to 00:023e in
    // the link result screen). Abandon the call like a wait that never ends: counted wrong, the
    // original runs, the machine comes back from the snapshot.
    step_watch = sw;
    hook_shadow_depth = depth;
    hook_active = active;
    hw_time_end(gb, iw, bw);
    hw_hung = true;
    hw_hung_jump = (uint32_t)(bank << 16 | addr);
    hw_longjmp(hw_restart_jmp, 1);
  }
  if (n == limit)
    fprintf(stderr, "hooks: %02x:%04x (a jump from the C of %02x:%04x) run as the original never returned\n", bank,
            addr, pc < 0x4000 ? 0 : gb_bank, pc);
  gb_regs = (GbRegs){gb->a, (u8)(gb->f & 0xf0), gb->b, gb->c, gb->d, gb->e, gb->h, gb->l};
  step_watch = sw;
  hook_shadow_depth = depth;
  hook_active = active;
  gb->pc = pc;
  gb->sp = sp;
  regs_set(gb, regs);
  gb_bank = (uint8_t)gb->rom_bank;
  hw_time_end(gb, iw, bw);
}

// dwm-headless --missing-test: gb_hw_missing_routine as a jump from C would run it, from wherever
// the machine is, with its registers as gb_regs; they come back into the machine's registers.
void hook_missing_test(GB *gb, uint16_t addr) {
  hw_gb = gb;
  hw_count = 0;
  gb_rom = hook_rom(gb);
  gb_bank = (uint8_t)gb->rom_bank;
  io_sync_in(gb);
  gb_regs = (GbRegs){gb->a, (u8)(gb->f & 0xf0), gb->b, gb->c, gb->d, gb->e, gb->h, gb->l};
  gb_hw_missing_routine(addr < 0x4000 ? 0 : gb_bank, addr);
  io_sync_out(gb);
  gb->a = gb_regs.a; gb->f = gb_regs.f; gb->b = gb_regs.b; gb->c = gb_regs.c;
  gb->d = gb_regs.d; gb->e = gb_regs.e; gb->h = gb_regs.h; gb->l = gb_regs.l;
  hw_gb = NULL;
}

// dwm-headless --yield-test: gb_hw_yield as a hooked routine would call it, from wherever the machine
// is, until an interrupt has been taken (or max passes). Returns the passes, or -1 if none came.
int hook_yield_test(GB *gb, int max) {
  uint64_t irq = gb->irq_count;
  hw_gb = gb;
  hw_count = 0;
  gb_rom = hook_rom(gb);
  gb_bank = (uint8_t)gb->rom_bank;
  io_sync_in(gb);
  int n = 0;
  while (n < max && gb->irq_count == irq) { gb_hw_yield(); n++; }
  io_sync_out(gb);
  hw_gb = NULL;
  return gb->irq_count == irq ? -1 : n;
}

void gb_vram_select(u8 bank) { gb_hw_write(0x4f, bank); }
void gb_vram_write(u16 addr, u8 value) { hw_bus(GB_HW_VRAM_WRITE, addr, value); }

void gb_vram_copy(u16 dst, const u8 *src, u16 count) {
  for (u16 i = 0; i < count; i++) gb_vram_write((u16)(dst + i), src[i]);
}

void gb_vram_fill(u16 dst, u8 value, u16 count) {
  for (u16 i = 0; i < count; i++) gb_vram_write((u16)(dst + i), value);
}

u8 gb_vram_read(u16 addr) { return hw_gb ? bus_read(hw_gb, addr) : gb_mem[addr]; }

void gb_palette_select(bool obj, u8 spec) { gb_hw_write(obj ? 0x6a : 0x68, spec); }
void gb_palette_data(bool obj, u8 value) { gb_hw_write(obj ? 0x6b : 0x69, value); }

void gb_palette_load(bool obj, u8 index, const u8 *bytes, u8 count) {
  gb_palette_select(obj, (u8)(index | 0x80));
  for (u8 i = 0; i < count; i++) gb_palette_data(obj, bytes[i]);
}

void gb_oam_dma(u8 page) { gb_hw_write(0x46, page); }
void gb_oam_write(u16 addr, u8 value) { hw_bus(GB_HW_OAM_WRITE, addr, value); }
void gb_wram_select(u8 bank) { gb_hw_write(0x70, bank); }

// the cartridge has 128 banks: a larger number wraps round (the decomp's rule, as its cpu.py)
void gb_rom_select(u8 bank) {
  hw_bus(GB_HW_MBC_WRITE, 0x2100, bank);
  gb_bank = bank & 0x7f;
}

void gb_sram_select(u8 bank) { hw_bus(GB_HW_MBC_WRITE, 0x4100, bank); }
void gb_sram_enable(bool on) { hw_bus(GB_HW_MBC_WRITE, 0x0100, on ? 0x0a : 0x00); }

// Save RAM on (the last write to $0000-$1fff had $a in its low nibble): the core's own flag, which
// the C's cartridge writes set through the bus (decomp 28d3a0b: gb_write8 drops $a000-$bfff when off)
bool gb_sram_enabled(void) { return hw_gb && hw_gb->ram_enabled; }

void gb_mbc_write(u16 addr, u8 value) {
  hw_bus(GB_HW_MBC_WRITE, addr, value);
  if (addr >= 0x2000 && addr < 0x3000) gb_bank = value & 0x7f;   // $3000-$3fff: no ninth bit here
}

void gb_hw_log_reset(void) { hw_count = 0; hw_overflow = false; }
u32 gb_hw_log_count(void) { return hw_count; }
const GbHwEvent *gb_hw_log(void) { return hw_events; }
bool gb_hw_log_overflowed(void) { return hw_overflow; }

// in this port reads come from the machine itself
void gb_hw_feed(u8 reg, const u8 *values, u32 count) { (void)reg, (void)values, (void)count; }
void gb_hw_feed_reset(void) {}
