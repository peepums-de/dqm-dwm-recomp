// The hook layer: routines the DWM decomp has converted to C run as C instead of as Game Boy code.
//
// tools/gen_hooks.py reads each converted function's binding comment (which register carries which
// parameter and result; see ref/dwm-decomp/tools/ccheck.py) and writes src/gen/hook_table.c: one
// thunk per function that takes the registers, calls the C and writes the results back.
//
// Three modes:
//   off     the original code everywhere (the reference)
//   on      enabled hooks replace their routines; the routine's `ret` is done for it
//   shadow  the original code runs, and at every hooked routine the C version is run on a copy of
//           the machine first; when the original returns, its declared results and all memory are
//           compared with the C's. Nothing the game sees changes, so a shadow run plays exactly
//           like an `off` run. This is how a converted routine earns its place in `on` mode.
#ifndef DWM_HOOKS_H
#define DWM_HOOKS_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "core/gb.h"

// HOOK_ADOPT is shadow mode that, when the original returns, takes the C's registers (the
// declared results agree; the other registers are what `on` mode would leave). The original's
// timing is kept, so a run in this mode matches an `off` run frame for frame exactly when no
// caller depends on a register the C does not set. tools/verify_hooks.py uses it.
typedef enum { HOOK_OFF, HOOK_ON, HOOK_SHADOW, HOOK_ADOPT } HookMode;

// register bits for HookEntry.outs / HookStat.drift
// HR_F: all four flags (a binding's F=@f); HR_ZF..HR_CF: one flag each
enum { HR_A = 1, HR_B = 2, HR_C = 4, HR_D = 8, HR_E = 16, HR_H = 32, HR_L = 64, HR_ZF = 128, HR_CF = 256, HR_F = 512,
       HR_NF = 1024, HR_HF = 2048 };

typedef struct { uint16_t lo, hi; } HookRange;

typedef struct {
  uint8_t bank;                 // 0 for the home bank
  uint16_t addr;
  const char *name;
  void (*thunk)(GB *gb);
  uint16_t outs;                // HR_* the routine's binding declares as results
  const HookRange *scratch;     // memory the original uses only as temporaries (not compared)
  uint8_t n_scratch;
  const char *file;
  bool verified;                // listed in src/hooks/verified.txt: on by default in `on` mode
  // @exit (the decomp's ccheck.py): 0 a plain return; 1 `caller`, the C returns true when the original
  // returned from its caller as well (its own return address popped into exit_pairs: 1 AF, 2 BC,
  // 4 DE, 8 HL); 2 `reti`, the end of an interrupt handler with exit_words saved words on the stack
  uint8_t exit_kind, exit_words, exit_pairs;
} HookEntry;

extern bool hook_exit_taken;    // set by an @exit caller routine's thunk

// The C stack (hooks/co.h): in `on` mode a C call that waits past the end of the host's frame parks
// and gb_step goes on with it next frame. While one is parked the machine is mid-call: a saved state
// would lose the call (hook_c_busy). Loading a state drops it (hook_c_abandon).
extern uint64_t hook_frame_end;
bool hook_c_busy(void);
bool hook_c_resume(GB *gb);
GB *hook_machine(void);            // the machine the converted C is running on (NULL before any call)
extern bool hook_c_parked;         // hook_c_resume has something to do (checked before each instruction)
void hook_c_abandon(void);
void hook_c_suppress(int d);

extern const HookEntry hook_table[];
extern const int hook_count;

typedef struct {
  uint64_t calls, compared, mismatches, inconclusive;
  uint16_t drift;               // registers outside the declared results that differed
  bool enabled;
  char first[256];              // the first mismatch, in words
} HookStat;

extern bool hook_active;        // fast path for the step loop
extern int hook_shadow_depth;
// adopt mode takes only these of the C's registers (bit 0 A, 1 F, 2 B, 3 C, 4 D, 5 E, 6 H, 7 L)
extern unsigned hook_adopt_mask;

void hooks_init(HookMode mode);
HookMode hooks_mode(void);
// enable or disable one hook by name ("*" for all); returns how many matched
int hooks_enable(const char *name, bool on);
// the hook_table index of the converted routine at bank:addr (bank 0 below $4000), or -1
int hook_find(uint8_t bank, uint16_t addr);
// read a list of names to leave off (one per line, # comments); returns how many were disabled
int hooks_disable_file(const char *path);
bool hook_dispatch(GB *gb);
// whether any bank has a converted routine at this address: the step loop asks before each
// instruction, and only then calls hook_dispatch
extern uint8_t hook_addr_bits[0x8000 / 8];
static inline bool hook_at(uint16_t pc) { return pc < 0x8000 && ((hook_addr_bits[pc >> 3] >> (pc & 7)) & 1); }
// gb_hw_yield from outside a hook, until an interrupt is taken (dwm-headless --yield-test)
int hook_yield_test(GB *gb, int max);
// gb_hw_missing_routine (a jump from C to a routine not in C) from outside a hook (--missing-test)
void hook_missing_test(GB *gb, uint16_t addr);
void hook_shadow_check(GB *gb);
void hook_shadow_poked(void);
const HookStat *hook_stat(int i);
void hooks_report(FILE *out, bool all);
// one line per hook as JSON, for tools
void hooks_report_json(FILE *out);
#endif
