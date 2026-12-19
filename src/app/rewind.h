// Rewind: a history of recent save states, stepped back through while a button is held.
//
// Each snapshot is kept as the difference from the one after it (XOR, with runs of unchanged bytes
// packed), so a few seconds of play take little memory. The newest snapshot is kept whole; stepping
// back XORs the newest difference into it, which gives the one before.
#ifndef DWM_REWIND_H
#define DWM_REWIND_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct Rewind Rewind;

// budget: bytes the packed differences may use; the oldest are dropped past it
Rewind *rewind_new(size_t state_size, size_t budget);
void rewind_free(Rewind *r);
// add the machine's state as the newest snapshot
void rewind_push(Rewind *r, const uint8_t *state);
// step back one snapshot; the state to load is written to `out`. False when the history is empty.
bool rewind_pop(Rewind *r, uint8_t *out);
void rewind_clear(Rewind *r);
int rewind_count(const Rewind *r);
#endif
