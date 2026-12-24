// The music at its own speed while the game runs fast: a second copy of the game's sound driver, with memory and a
// sound unit of its own. It starts as the game's stands, is run once a sixtieth of a second whatever the game does, and
// is told what the game starts and stops. Nothing here writes to the game, so recordings and what the game does stay
// the same. After fast forward it stays the one that is heard, now a frame to each of the game's, until the game starts
// its next piece: the music never jumps to where the game's own copy has got to.
//
// The driver is the decomp's C, compiled a second time here with every global renamed. A routine
// missing here would be the game's own, on the game's memory: CMakeLists.txt makes that an error.
#include "hooks/ff_music.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Apu apu;

// --- the driver -------------------------------------------------------------------------------------
#define gb_mem ffm_mem
#define gb_rom ffm_rom
#define gb_bank ffm_bank
#define gb_regs ffm_regs
#define gb_hw_write ffm_hw_write
#define gb_hw_read ffm_hw_read
#define gb_rom_select ffm_rom_select
#define gb_sram_select ffm_sram_select
#define gb_hw_di ffm_hw_di
#define gb_hw_ei ffm_hw_ei
#include "home.h"
#include "gb_hw.h"
#include "gb_far.h"
#undef DWM_API
#define DWM_API static
#include "home/sound.c"
#include "home/sound_volume.c"
#include "home/sound_streams.c"
#define AddGold ffm_AddGold
#define AddGoldValueCapped ffm_AddGoldValueCapped
#include "home/sound_steps.c"
#include "home/sound_w7_01.c"
#define taken_leftovers taken_leftovers_2
#include "home/sound_w2_02.c"
#undef taken_leftovers
#include "home/sound_update.c"
#include "home/music.c"

u8 ffm_mem[0x10000], ffm_bank;
const u8 *ffm_rom;
GbRegs ffm_regs;
void ffm_hw_write(u8 reg, u8 value) { if (reg >= 0x10 && reg < 0x40) apu_write(&apu, reg, value); }
u8 ffm_hw_read(u8 reg) { return reg >= 0x10 && reg < 0x40 ? apu_read(&apu, reg) : 0xff; }
void ffm_rom_select(u8 bank) { ffm_bank = bank; }
void ffm_sram_select(u8 bank) { (void)bank; }
void ffm_hw_di(void) {}
void ffm_hw_ei(void) {}
static void StartFourSoundStreams(void) { StartSoundStream(), StartThreeSoundStreams(); }
static void AddGoldValueCapped(u8 high, u8 middle, u8 low, u16 gold) { (void)high, (void)middle, (void)low, (void)gold; }

#undef mem

// --- following the game -----------------------------------------------------------------------------
enum { SLOTS = 6, SLOT = SOUND_SLOT_SIZE, ALL = 0xde2c - wSoundSlots, FULL = 0x77, SILENCE = 0x02 };
static bool on, testing;
int ff_music_updates;
static uint8_t was[ALL], was_volume, held;    // the game's sound after its last frame; a piece waiting for a jingle's end
static uint64_t seen;                         // the game frame that was
static long ticks, asked_n, begun[SLOTS], asked[SLOTS];
static uint32_t last[SLOTS];                  // each slot's last effect, when it began here and when the game last asked for it

static const uint8_t *game(GB *gb) { return gb_wram_bank(gb, 1) + (wSoundSlots - 0xd000); }
static bool plays(const uint8_t *s, int i) { return !(s[i * SLOT] == 0xff && s[i * SLOT + 25] == 0xff); }
static bool fresh(const uint8_t *s, int i) { return !s[i * SLOT] && !s[i * SLOT + 25]; }
static uint32_t what(const uint8_t *s, int i) { return s[i * SLOT + 2] | s[i * SLOT + 3] << 8 | s[i * SLOT + 4] << 16; }
static bool blip(uint32_t w) { return w == 0x1e4a95 || w == 0x1e4a9c; }              // a letter's sound ($5a, $5b)
static bool in_effect_slots(uint8_t m) { return m == 0x3f || m == 0x47 || m == 0x49 || m == 0x4f; }

// DWM_MUSIC_TRACE=1 (tests): what is begun, held back and left out, with the game's frame and this driver's
static void trace(const char *say, unsigned v, int slot) {
  static int t = -1;
  if (t < 0) t = getenv("DWM_MUSIC_TRACE") != NULL;
  if (t) fprintf(stderr, "music %llu %ld %s %02x slot %d\n", (unsigned long long)seen, ticks, say, v, slot);
}

bool ff_music_on(void) { return on; }
void ff_music_stop(void) { on = false; }

void ff_music_start(GB *gb) {
  if (gb->rom_size < 0x200000) return;
  ffm_rom = gb->rom, ffm_bank = 1;
  memset(ffm_mem, 0, sizeof ffm_mem);
  memcpy(was, game(gb), ALL);
  memcpy(ffm_mem + wSoundSlots, was, ALL);
  memcpy(ffm_mem + 0xff80, gb->mem + 0xff80, 0x7f);                // (the loops' high byte is kept there, for all slots)
  apu = gb->apu;
  apu.ring_r = apu.ring_w;
  was_volume = apu.regs[0x14], held = 0, seen = gb->frame_count, ticks = asked_n = 0;
  for (int i = 0; i < SLOTS; i++) last[i] = 0, begun[i] = asked[i] = -99;
  on = true;
}

// a piece begins, 0 only stops what plays; an effect the game was through with before is heard to its end
static void begin(uint8_t music) {
  uint8_t *m = ffm_mem + wSoundSlots, keep[2 * SLOT], pan = 0;
  bool k[2];
  memcpy(keep, m, sizeof keep);
  for (int i = 0; i < 2; i++) {
    k[i] = music && !in_effect_slots(music) && plays(m, i) && !plays(was, i);
    if (k[i]) pan |= (uint8_t)(0x11 << (keep[i * SLOT + 1] & 3));
  }
  pan &= ffm_mem[wSoundNR51];
  trace("begins", music, -1);
  if (music) PlayMusic(music);
  else InitSound();
  for (int i = 0; i < 2; i++)
    if (k[i]) memcpy(m + i * SLOT, keep + i * SLOT, SLOT);
  ffm_mem[wSoundNR51] |= pan;
  held = 0;
}

void ff_music_frame(GB *gb, bool fast, bool reset) {
  if (!on) return;
  if (gb->frame_count < seen || gb->frame_count - seen > 2) {     // another moment: a state was loaded
    on = false;
    if (fast) ff_music_start(gb);
    return;
  }
  seen = gb->frame_count;
  const uint8_t *g = game(gb);
  uint8_t *m = ffm_mem + wSoundSlots, volume = gb->apu.regs[0x14], music = gb->mem[wCurrentMusic];
  int updates = ff_music_updates = (uint8_t)(g[wSoundFrameCounter - wSoundSlots] - was[wSoundFrameCounter - wSoundSlots]);
  if (!fast) ff_music_run(testing ? updates : 1);                  // (a busy game leaves its own out now and then)
  bool music_slot[SLOTS] = {false};
  asked_n++;
  if (reset) {
    bool any = false, over = was_volume == FULL, jingle = false;
    for (int i = 0; i < SLOTS; i++) {
      any |= plays(g, i);
      music_slot[i] = i >= 2 || in_effect_slots(music);
      if (plays(m, i) && plays(was, i) && i >= 2) over = false;    // the game cuts it short: so it is here
      if (plays(m, i) && !plays(was, i) && i >= 2) jingle = true;
    }
    if (!any) music = 0;
    // a jingle the game has already heard out, at its speed, is heard out here too, and only then the next piece starts
    if (music && jingle && over && !held && !in_effect_slots(music)) held = music == SILENCE ? 0 : music, trace("waits for the jingle", music, -1);
    else {
      begin(music);
      if (!fast) on = false, trace("the game's own again", music, -1);   // both begin the same piece now
    }
  }
  for (int i = 0; i < SLOTS; i++) {
    // begun in this frame: not updated yet, or (a frame with two updates) already another sound than before
    if (!plays(g, i) || (reset && music_slot[i])) continue;
    if (fresh(g, i) ? !updates && fresh(was, i) && what(was, i) == what(g, i) : what(was, i) == what(g, i) && !(reset && i < 2)) continue;
    uint32_t w = what(g, i);
    long gap = asked_n - asked[i];
    bool again = w == last[i];
    asked[i] = asked_n;
    // the same sound over and over (the letters of a message, steps against a wall) keeps its own beat
    if (again && fast && ticks - begun[i] < (gap < 8 ? gap : 8)) { trace("beat", w & 0xffff, i); continue; }
    // no letter cuts off a blow the game has heard out
    if (blip(w) && fast && plays(m, i) && !blip(what(m, i)) && !plays(was, i)) { trace("letter left out", w & 0xffff, i); continue; }
    if (plays(m, i)) ffm_mem[wSoundNR51] &= channel_keep_mask[m[i * SLOT + 1] & 3];
    memcpy(m + i * SLOT, g + i * SLOT, SLOT);
    m[i * SLOT] = m[i * SLOT + 25] = 0, m[i * SLOT + 9] = 0xff;     // from its start
    trace("sound", w & 0xffff, i);
    last[i] = w, begun[i] = ticks;
  }
  if (apu.regs[0x14] != volume) apu_write(&apu, 0x24, volume);    // the volume goes down with the screen's fade
  memcpy(was, g, ALL);
  was_volume = volume;
  if (!fast && !held) {
    bool any = false;
    for (int i = 0; i < SLOTS; i++) any |= plays(m, i) || plays(g, i);
    if (!any) on = false;
  }
}

void ff_music_run(int frames) {
  for (; frames > 0; frames--) {
    if (held) {
      bool any = false;
      for (int i = 2; i < SLOTS; i++) any |= plays(ffm_mem + wSoundSlots, i);
      if (!any) begin(held), apu_write(&apu, 0x24, was_volume);
    }
    UpdateSound();
    apu_tick(&apu, FRAME_CYCLES);
    ticks++;
  }
}

uint32_t ff_music_read(int16_t *out, uint32_t max) { return apu_read_samples(&apu, out, max); }

int ff_music_check(GB *gb) {
  on = testing = true;                                            // (it stays with the game's next piece as well)
  const uint8_t *g = game(gb);
  for (int i = 0; i < ALL; i++)
    if (g[i] != ffm_mem[wSoundSlots + i] && i != wSoundTrackToLoad - wSoundSlots && i != wSoundTrackToLoad + 1 - wSoundSlots) return i;
  for (int i = 0; i < 0x30; i++)                                   // (3, 4: the sweep moves them within a frame)
    if (gb->apu.regs[i] != apu.regs[i] && i != 3 && i != 4) return 0x100 + i;
  return -1;
}
