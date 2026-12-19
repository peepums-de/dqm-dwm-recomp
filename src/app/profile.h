// A profile of the game's routines: how often each is called and how many machine cycles it takes,
// with and without the routines it calls. Built by watching each CPU step (core/cpu.c's step_watch)
// for calls (call, rst, interrupts), returns, and jumps onto a known routine's first instruction (so
// a routine reached through FarCall, or by a tail jump, is counted as itself).
//
// dwm-headless --profile PATH writes it; tools/profile.py names the routines and sorts them.
#ifndef DWM_PROFILE_H
#define DWM_PROFILE_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "core/gb.h"

// Start watching `gb`. `symbols` is the decomp's config/symbols.txt (the function entries); without
// it only calls are seen.
bool profile_start(GB *gb, const char *symbols);
void profile_stop(GB *gb);

// One line a routine, the most time spent in the routine itself first:
// bank:addr <TAB> calls <TAB> cycles with callees <TAB> cycles itself <TAB> hook (- none, C converted, V verified)
void profile_write(FILE *out);

#endif
