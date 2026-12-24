// The music at its own speed while the game runs fast (ff_music.c).
#ifndef DWM_FF_MUSIC_H
#define DWM_FF_MUSIC_H
#include "core/gb.h"

extern unsigned gb_sound_resets;                      // how often the game reset its sound (io.c)

void ff_music_start(GB *gb);                          // before the first fast game frame: goes on from what plays now
void ff_music_frame(GB *gb, bool fast, bool reset);   // after each game frame; reset: the game reset its sound in it
void ff_music_run(int frames);                        // so many frames of sound, at the Game Boy's own speed
void ff_music_stop(void);
bool ff_music_on(void);                               // its sound is the one to play, not the machine's
uint32_t ff_music_read(int16_t *out, uint32_t max);   // as apu_read_samples
extern int ff_music_updates;                          // tests: how often the game ran its driver in the last frame
int ff_music_check(GB *gb);                           // tests: the first sound byte that differs from the game's, or -1
#endif
