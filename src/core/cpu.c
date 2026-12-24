// The SM83 interpreter. From the Oracles port's engine (kirby-letsgo/oracles-decomp, GPL-3.0); the
// step loop at the end asks the hook layer (src/hooks) first, so converted routines run as C.
#include "core/gb.h"
#include "hooks/hooks.h"

// hold-B running (app/assist.h): in UpdateFieldPlayer (bank 1), the return from
// UpdatePlayerMovement, and the two routines a scroll frame runs twice
enum { RUN_TRAP_PC = 0x4eef, RUN_MOVE = 0x5287, RUN_TRAIL = 0x5629 };

// seamless screen scrolls (app/assist.h): StartScreenScrollIfOffscreen (bank 1), FieldScrollScreen,
// FieldScrollShowStatusBarInWindow and the trail fill in FieldScrollFinish (bank 6)
enum { GLIDE_START = 0x4efa, GLIDE_SCROLL = 0x62f6, GLIDE_BAR = 0x66e5, GLIDE_TRAIL = 0x63f0, GLIDE_TRAIL_END = 0x642a };
enum { W_FIELD_FLAGS = 0xc8eb, H_PLAYER_FLAGS = 0xff90, W_STRIP_DEST = 0xc740, W_STRIP_VERTICAL = 0xc742,
       W_STRIP_LENGTH = 0xc743, W_STRIP_DATA = 0xc744, W_IS_CGB = 0xc81d };

static void ret_now(GB *gb) {
  gb->pc = (uint16_t)(bus_read(gb, gb->sp) | bus_read(gb, (uint16_t)(gb->sp + 1)) << 8);
  gb->sp = (uint16_t)(gb->sp + 2);
  for (int i = 0; i < 4; i++) gb_tick(gb);
}

static void push_now(GB *gb, uint16_t v) {
  gb->sp = (uint16_t)(gb->sp - 2);
  bus_write(gb, (uint16_t)(gb->sp + 1), (uint8_t)(v >> 8));
  bus_write(gb, gb->sp, (uint8_t)v);
}

// FlushBGMapStrip (00:143c) as the vertical blank runs it, but straight into VRAM: the strip a scroll
// step queued reaches the map even mid-frame (the CPU's own writes would be dropped in mode 3)
void cpu_glide_flush_strip(GB *gb) {
  uint16_t dest = (uint16_t)(gb->mem[W_STRIP_DEST] | gb->mem[W_STRIP_DEST + 1] << 8);
  if (!dest || gb->mem[W_STRIP_VERTICAL] == 0xff) return;
  bool vertical = gb->mem[W_STRIP_VERTICAL] != 0;
  int n = gb->mem[W_STRIP_LENGTH];
  const uint8_t *src = &gb->mem[W_STRIP_DATA];
  for (int bank = 0; bank < (gb->mem[W_IS_CGB] ? 2 : 1); bank++) {
    uint8_t *vram = gb_vram_bank(gb, bank);
    uint16_t a = dest;
    for (int i = 0; i < n; i++) {
      if (a >= 0x8000 && a < 0xa000) vram[a - 0x8000] = *src;
      src++;
      if (vertical) a = (uint16_t)((a + 32) & ~0x0400);
      else a = (uint16_t)((a & 0xffe0) | ((a + 1) & 0x1f));
    }
  }
  gb->mem[W_STRIP_DEST] = gb->mem[W_STRIP_DEST + 1] = 0;
}

// true when the instruction at PC was handled here
static bool glide_trap(GB *gb) {
  if (gb->rom_bank == 1 && gb->pc == GLIDE_START) {
    // a step that crossed into the new screen is finished first: from where it started the
    // player is still off the new screen's edge, and the game would scroll straight back
    if (!(gb->mem[H_PLAYER_FLAGS] & 1)) return false;
    ret_now(gb);
    return true;
  }
  if (gb->rom_bank != 6) return false;
  if (gb->pc == GLIDE_SCROLL) {
    // every step of the scroll in this one frame: each returns here, its strip goes to VRAM, and
    // the next runs, until FieldScrollFinish clears the scroll bit
    cpu_glide_flush_strip(gb);
    if (!(gb->mem[W_FIELD_FLAGS] & 0x04) || ++gb->glide_steps > 64) {
      ret_now(gb);
      return true;
    }
    push_now(gb, GLIDE_SCROLL);
    return false;
  }
  if (gb->pc == GLIDE_BAR) {
    // the status bar would only sit in the window during the scroll's frames: there are none
    ret_now(gb);
    return true;
  }
  if (gb->pc == GLIDE_TRAIL) {
    // the followers keep walking behind the player instead of all jumping onto it
    gb->pc = GLIDE_TRAIL_END;
    return true;
  }
  return false;
}

#define HL (((uint16_t)gb->h << 8) | gb->l)
#define BC (((uint16_t)gb->b << 8) | gb->c)
#define DE (((uint16_t)gb->d << 8) | gb->e)
#define AF (((uint16_t)gb->a << 8) | gb->f)

static inline uint8_t rd(GB *gb, uint16_t a) { gb_tick(gb); return bus_read(gb, a); }
static inline void wr(GB *gb, uint16_t a, uint8_t v) { gb_tick(gb); bus_write(gb, a, v); }

static inline uint8_t fetch(GB *gb) {
  uint8_t v = rd(gb, gb->pc);
  if (gb->halt_bug) gb->halt_bug = false;
  else gb->pc++;
  return v;
}
static inline uint16_t fetch16(GB *gb) {
  uint8_t lo = fetch(gb);
  uint8_t hi = fetch(gb);
  return lo | ((uint16_t)hi << 8);
}
static inline void set_hl(GB *gb, uint16_t v) { gb->h = v >> 8; gb->l = v; }

static uint8_t get_r(GB *gb, int i) {
  switch (i) {
  case 0: return gb->b; case 1: return gb->c; case 2: return gb->d; case 3: return gb->e;
  case 4: return gb->h; case 5: return gb->l; case 6: return rd(gb, HL); default: return gb->a;
  }
}
static void set_r(GB *gb, int i, uint8_t v) {
  switch (i) {
  case 0: gb->b = v; break; case 1: gb->c = v; break; case 2: gb->d = v; break; case 3: gb->e = v; break;
  case 4: gb->h = v; break; case 5: gb->l = v; break; case 6: wr(gb, HL, v); break; default: gb->a = v; break;
  }
}
static uint16_t get_rp(GB *gb, int i) {
  switch (i) { case 0: return BC; case 1: return DE; case 2: return HL; default: return gb->sp; }
}
static void set_rp(GB *gb, int i, uint16_t v) {
  switch (i) {
  case 0: gb->b = v >> 8; gb->c = v; break; case 1: gb->d = v >> 8; gb->e = v; break;
  case 2: set_hl(gb, v); break; default: gb->sp = v; break;
  }
}
static uint16_t get_rp2(GB *gb, int i) { return i == 3 ? AF : get_rp(gb, i); }
static void set_rp2(GB *gb, int i, uint16_t v) {
  if (i == 3) { gb->a = v >> 8; gb->f = v & 0xf0; } else set_rp(gb, i, v);
}
static bool cond(GB *gb, int i) {
  switch (i) { case 0: return !(gb->f & FZ); case 1: return gb->f & FZ; case 2: return !(gb->f & FC); default: return gb->f & FC; }
}

static void push(GB *gb, uint16_t v) {
  gb_tick(gb);
  wr(gb, --gb->sp, v >> 8);
  wr(gb, --gb->sp, v);
}
static uint16_t pop(GB *gb) {
  uint8_t lo = rd(gb, gb->sp++);
  uint8_t hi = rd(gb, gb->sp++);
  return lo | ((uint16_t)hi << 8);
}

static void alu(GB *gb, int op, uint8_t v) {
  uint8_t a = gb->a;
  int c = (gb->f & FC) ? 1 : 0;
  int r;
  uint8_t f = 0;
  switch (op) {
  case 0: r = a + v; f = ((r & 0xff) == 0 ? FZ : 0) | ((a & 0xf) + (v & 0xf) > 0xf ? FH : 0) | (r > 0xff ? FC : 0); gb->a = r; break;
  case 1: r = a + v + c; f = ((r & 0xff) == 0 ? FZ : 0) | ((a & 0xf) + (v & 0xf) + c > 0xf ? FH : 0) | (r > 0xff ? FC : 0); gb->a = r; break;
  case 2: r = a - v; f = FN | ((r & 0xff) == 0 ? FZ : 0) | ((a & 0xf) < (v & 0xf) ? FH : 0) | (a < v ? FC : 0); gb->a = r; break;
  case 3: r = a - v - c; f = FN | ((r & 0xff) == 0 ? FZ : 0) | ((a & 0xf) - (v & 0xf) - c < 0 ? FH : 0) | (r < 0 ? FC : 0); gb->a = r; break;
  case 4: gb->a = a & v; f = (gb->a == 0 ? FZ : 0) | FH; break;
  case 5: gb->a = a ^ v; f = gb->a == 0 ? FZ : 0; break;
  case 6: gb->a = a | v; f = gb->a == 0 ? FZ : 0; break;
  default: r = a - v; f = FN | ((r & 0xff) == 0 ? FZ : 0) | ((a & 0xf) < (v & 0xf) ? FH : 0) | (a < v ? FC : 0); break;
  }
  gb->f = f;
}

static uint8_t rot(GB *gb, int op, uint8_t v) {
  uint8_t c = (gb->f & FC) ? 1 : 0, nc, r;
  switch (op) {
  case 0: nc = v >> 7; r = (v << 1) | nc; break;
  case 1: nc = v & 1; r = (v >> 1) | (nc << 7); break;
  case 2: nc = v >> 7; r = (v << 1) | c; break;
  case 3: nc = v & 1; r = (v >> 1) | (c << 7); break;
  case 4: nc = v >> 7; r = v << 1; break;
  case 5: nc = v & 1; r = (v >> 1) | (v & 0x80); break;
  case 6: nc = 0; r = (v << 4) | (v >> 4); break;
  default: nc = v & 1; r = v >> 1; break;
  }
  gb->f = (r == 0 ? FZ : 0) | (nc ? FC : 0);
  return r;
}

static void daa(GB *gb) {
  int a = gb->a;
  uint8_t f = gb->f & (FN | FC);
  if (!(gb->f & FN)) {
    if ((gb->f & FH) || (a & 0x0f) > 9) a += 0x06;
    if ((gb->f & FC) || a > 0x9f) { a += 0x60; f |= FC; }
  } else {
    if (gb->f & FH) a = (a - 6) & 0xff;
    if (gb->f & FC) a -= 0x60;
  }
  a &= 0xff;
  if (a == 0) f |= FZ;
  gb->a = a;
  gb->f = f;
}

static void cb(GB *gb) {
  uint8_t op = fetch(gb);
  int x = op >> 6, y = (op >> 3) & 7, z = op & 7;
  if (x == 0) { set_r(gb, z, rot(gb, y, get_r(gb, z))); return; }
  uint8_t v = get_r(gb, z);
  if (x == 1) { gb->f = (gb->f & FC) | FH | ((v & (1 << y)) ? 0 : FZ); return; }
  if (x == 2) set_r(gb, z, v & ~(1 << y));
  else set_r(gb, z, v | (1 << y));
}

static void stop(GB *gb) {
  fetch(gb);
  if (!gb->speed_armed) { gb->halted = true; return; }
  gb_speed_switch(gb);
}

static void execute(GB *gb, uint8_t op) {
  int x = op >> 6, y = (op >> 3) & 7, z = op & 7, p = y >> 1, q = y & 1;
  switch (x) {
  case 0:
    switch (z) {
    case 0:
      switch (y) {
      case 0: return;
      case 1: { uint16_t a = fetch16(gb); wr(gb, a, gb->sp); wr(gb, a + 1, gb->sp >> 8); return; }
      case 2: stop(gb); return;
      case 3: { int8_t d = fetch(gb); gb_tick(gb); gb->pc += d; return; }
      default: { int8_t d = fetch(gb); if (cond(gb, y - 4)) { gb_tick(gb); gb->pc += d; } return; }
      }
    case 1:
      if (q == 0) { set_rp(gb, p, fetch16(gb)); return; }
      { uint16_t hl = HL, v = get_rp(gb, p); uint32_t r = hl + v;
        gb->f = (gb->f & FZ) | ((hl & 0xfff) + (v & 0xfff) > 0xfff ? FH : 0) | (r > 0xffff ? FC : 0);
        set_hl(gb, r); gb_tick(gb); return; }
    case 2:
      if (q == 0) {
        switch (p) {
        case 0: wr(gb, BC, gb->a); return;
        case 1: wr(gb, DE, gb->a); return;
        case 2: wr(gb, HL, gb->a); set_hl(gb, HL + 1); return;
        default: wr(gb, HL, gb->a); set_hl(gb, HL - 1); return;
        }
      }
      switch (p) {
      case 0: gb->a = rd(gb, BC); return;
      case 1: gb->a = rd(gb, DE); return;
      case 2: gb->a = rd(gb, HL); set_hl(gb, HL + 1); return;
      default: gb->a = rd(gb, HL); set_hl(gb, HL - 1); return;
      }
    case 3:
      set_rp(gb, p, get_rp(gb, p) + (q == 0 ? 1 : -1));
      gb_tick(gb);
      return;
    case 4: { uint8_t v = get_r(gb, y) + 1; set_r(gb, y, v);
      gb->f = (gb->f & FC) | (v == 0 ? FZ : 0) | ((v & 0xf) == 0 ? FH : 0); return; }
    case 5: { uint8_t v = get_r(gb, y) - 1; set_r(gb, y, v);
      gb->f = (gb->f & FC) | FN | (v == 0 ? FZ : 0) | ((v & 0xf) == 0xf ? FH : 0); return; }
    case 6: set_r(gb, y, fetch(gb)); return;
    default:
      switch (y) {
      case 0: case 1: case 2: case 3: gb->a = rot(gb, y, gb->a); gb->f &= ~FZ; return;
      case 4: daa(gb); return;
      case 5: gb->a = ~gb->a; gb->f |= FN | FH; return;
      case 6: gb->f = (gb->f & FZ) | FC; return;
      default: gb->f = (gb->f & FZ) | ((gb->f & FC) ? 0 : FC); return;
      }
    }
  case 1:
    if (z == 6 && y == 6) {
      if ((IE & IO(R_IF) & 0x1f) == 0) gb->halted = true;
      else if (gb->ime) gb->pc--;
      else gb->halt_bug = true;
      return;
    }
    set_r(gb, y, get_r(gb, z));
    return;
  case 2:
    alu(gb, y, get_r(gb, z));
    return;
  default:
    switch (z) {
    case 0:
      switch (y) {
      case 0: case 1: case 2: case 3:
        gb_tick(gb);
        if (cond(gb, y)) { gb->pc = pop(gb); gb_tick(gb); }
        return;
      case 4: wr(gb, 0xff00 | fetch(gb), gb->a); return;
      case 5: { int8_t d = fetch(gb); uint16_t sp = gb->sp;
        gb->f = ((sp & 0xf) + (d & 0xf) > 0xf ? FH : 0) | ((sp & 0xff) + (uint8_t)d > 0xff ? FC : 0);
        gb->sp = sp + d; gb_tick(gb); gb_tick(gb); return; }
      case 6: gb->a = rd(gb, 0xff00 | fetch(gb)); return;
      default: { int8_t d = fetch(gb); uint16_t sp = gb->sp;
        gb->f = ((sp & 0xf) + (d & 0xf) > 0xf ? FH : 0) | ((sp & 0xff) + (uint8_t)d > 0xff ? FC : 0);
        set_hl(gb, sp + d); gb_tick(gb); return; }
      }
    case 1:
      if (q == 0) { set_rp2(gb, p, pop(gb)); return; }
      switch (p) {
      case 0: gb->pc = pop(gb); gb_tick(gb); return;
      case 1: gb->pc = pop(gb); gb_tick(gb); gb->ime = true; return;
      case 2: gb->pc = HL; return;
      default: gb->sp = HL; gb_tick(gb); return;
      }
    case 2:
      switch (y) {
      case 0: case 1: case 2: case 3: { uint16_t a = fetch16(gb); if (cond(gb, y)) { gb->pc = a; gb_tick(gb); } return; }
      case 4: wr(gb, 0xff00 | gb->c, gb->a); return;
      case 5: wr(gb, fetch16(gb), gb->a); return;
      case 6: gb->a = rd(gb, 0xff00 | gb->c); return;
      default: gb->a = rd(gb, fetch16(gb)); return;
      }
    case 3:
      switch (y) {
      case 0: gb->pc = fetch16(gb); gb_tick(gb); return;
      case 1: cb(gb); return;
      case 6: gb->ime = false; gb->ime_delay = false; return;
      case 7: gb->ime_delay = true; return;
      default: gb_stop(gb, "illegal opcode"); return;
      }
    case 4:
      if (y < 4) { uint16_t a = fetch16(gb); if (cond(gb, y)) { push(gb, gb->pc); gb->pc = a; } return; }
      gb_stop(gb, "illegal opcode");
      return;
    case 5:
      if (q == 0) { push(gb, get_rp2(gb, p)); return; }
      if (p == 0) { uint16_t a = fetch16(gb); push(gb, gb->pc); gb->pc = a; return; }
      gb_stop(gb, "illegal opcode");
      return;
    case 6:
      alu(gb, y, fetch(gb));
      return;
    default:
      push(gb, gb->pc);
      gb->pc = y * 8;
      return;
    }
  }
}

// called after each step with the PC and SP before it (app/profile.c watches calls and returns)
void (*step_watch)(GB *gb, uint16_t old_pc, uint16_t old_sp);

static void step(GB *gb);

void gb_step(GB *gb) {
  if (!step_watch) { step(gb); return; }
  uint16_t pc = gb->pc, sp = gb->sp;
  step(gb);
  step_watch(gb, pc, sp);
}

static void step(GB *gb) {
  if (hook_c_parked && hook_c_resume(gb)) return;      // a C call parked at the last frame's end goes on
  if (gb->hdma_chunk_pending) { gb->hdma_chunk_pending = false; bus_hdma_chunk(gb); }
  uint8_t pending = IE & IO(R_IF) & 0x1f;
  if (gb->halted) {
    gb_tick(gb);
    pending = IE & IO(R_IF) & 0x1f;
    if (!pending) return;
    gb->halted = false;
    gb_tick(gb);
  }
  if (gb->irq_delay) pending = 0;
  if (gb->ime && pending) { cpu_dispatch_interrupt(gb); return; }
  if (gb->ime_delay) { gb->ime = true; gb->ime_delay = false; }
  gb->irq_delay = false;
  if (gb->glide_armed && gb->pc >= 0x4000 && glide_trap(gb)) return;
  if (gb->run_armed && gb->pc == RUN_TRAP_PC && gb->rom_bank == 1) {
    // hold-B running (app/assist.h): right after UpdatePlayerMovement, the game's own move once
    // more: RecordPlayerTrail, then MovePlayerByVelocity, then on from here
    gb->run_armed = false;
    const uint16_t ret[2] = {RUN_TRAP_PC, RUN_MOVE};
    for (int i = 0; i < 2; i++) {
      gb->sp = (uint16_t)(gb->sp - 2);
      bus_write(gb, (uint16_t)(gb->sp + 1), (uint8_t)(ret[i] >> 8));
      bus_write(gb, gb->sp, (uint8_t)ret[i]);
    }
    gb->pc = RUN_TRAIL;
    for (int i = 0; i < 8; i++) gb_tick(gb);
    return;
  }
  if (hook_active && hook_at(gb->pc) && hook_dispatch(gb)) return;
  execute(gb, fetch(gb));
  if (hook_shadow_depth) hook_shadow_check(gb);
}
