// The port's play aids where the field runs as C (tools/port_patches.py puts these calls into
// patched copies of the decomp's files). They do in C what cpu.c's traps do to the original:
// hold-B running (gb.run_armed) and seamless screen scrolls (gb.glide_armed). With neither armed
// every one of them does nothing and the C is the decomp's own.
#include <stdbool.h>
#include "core/gb.h"
#include "hooks/hooks.h"

void RecordPlayerTrail(void);
void MovePlayerByVelocity(void);
void cpu_glide_flush_strip(GB *gb);

enum { W_FIELD_FLAGS = 0xc8eb, H_PLAYER_FLAGS = 0xff90, FIELD_SCROLLING = 0x04 };

// right after UpdatePlayerMovement in UpdateFieldPlayer: the trail, then the move, once more
void port_run_extra_move(void) {
  GB *gb = hook_machine();
  if (!gb || !gb->run_armed) return;
  gb->run_armed = false;
  RecordPlayerTrail();
  MovePlayerByVelocity();
}

bool port_glide_on(void) {
  GB *gb = hook_machine();
  return gb && gb->glide_armed;
}

// RunFieldFrame: no scroll starts while the player is still mid-step (bit 0 of hPlayerFlags): from
// where the step began the player is still past the new screen's edge, and the game would scroll back
int port_glide_hold_scroll(void) {
  return port_glide_on() && (gb_mem[H_PLAYER_FLAGS] & 1);
}

// after each scroll step in FieldUpdateInputAndModes: its strip straight into VRAM, then true while
// the scroll goes on, so every step runs in this one frame
bool port_glide_scroll_step(void) {
  GB *gb = hook_machine();
  if (!gb || !gb->glide_armed) return false;
  cpu_glide_flush_strip(gb);
  return (gb_mem[W_FIELD_FLAGS] & FIELD_SCROLLING) && ++gb->glide_steps <= 64;
}
