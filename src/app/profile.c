// The routine profile (see profile.h).
#include "app/profile.h"
#include "hooks/hooks.h"
#include <stdlib.h>
#include <string.h>

// a routine: bank << 16 | address (bank 0 below $4000)
typedef struct {
  uint32_t key;
  bool used;
  uint64_t calls, incl, self;
} Entry;

#define TABLE (1 << 16)
static Entry *table;
static uint8_t *is_entry;         // the function entries from symbols.txt: one bit a key in 24 bits

typedef struct {
  uint32_t key, cur;              // the routine called, and the one it is in now (after a tail jump)
  uint32_t entry_sp;              // where its return address is
  uint64_t start, cur_start, cur_child;
} Frame;

#define DEPTH 256
static Frame frames[DEPTH];
static int depth;

static Entry *entry(uint32_t key) {
  uint32_t h = (key * 2654435761u) >> 16;
  for (;;) {
    Entry *e = &table[h & (TABLE - 1)];
    if (!e->used) { e->used = true; e->key = key; return e; }
    if (e->key == key) return e;
    h++;
  }
}

static uint32_t key_of(const GB *gb, uint16_t addr) {
  return addr < 0x4000 || addr >= 0x8000 ? addr : ((gb->rom_bank & 0xff) << 16) | addr;
}

static bool known_entry(uint32_t key) { return is_entry && (is_entry[key >> 3] & (1 << (key & 7))); }

static uint16_t stack16(const GB *gb, uint16_t sp) {
  return (uint16_t)(gb->mem[sp] | gb->mem[(uint16_t)(sp + 1)] << 8);
}

// the frame on top ends now
static void pop_frame(uint64_t now) {
  Frame *f = &frames[--depth];
  uint64_t incl = now - f->start;
  entry(f->key)->incl += incl;
  entry(f->cur)->self += now - f->cur_start - f->cur_child;
  if (f->cur != f->key) entry(f->cur)->incl += now - f->cur_start;
  if (depth) frames[depth - 1].cur_child += incl;
}

static void watch(GB *gb, uint16_t old_pc, uint16_t old_sp) {
  uint64_t now = gb->mcycles;
  uint16_t pc = gb->pc, sp = gb->sp;
  if (sp == (uint16_t)(old_sp - 2)) {
    uint16_t pushed = stack16(gb, sp);
    if (pc != pushed && (pushed == old_pc || pushed == old_pc + 1 || pushed == old_pc + 3)) {
      // a call (call, rst, an interrupt): frames whose return address is at or below this one's
      // were left without returning
      while (depth > 1 && frames[depth - 1].entry_sp <= sp) pop_frame(now);
      if (depth == DEPTH) return;
      uint32_t k = key_of(gb, pc);
      Frame *f = &frames[depth++];
      f->key = f->cur = k;
      f->entry_sp = sp;
      f->start = f->cur_start = now;
      f->cur_child = 0;
      entry(k)->calls++;
      return;
    }
  }
  if (sp == (uint16_t)(old_sp + 2) && pc == stack16(gb, old_sp) && pc != old_pc + 1) {
    // a return: every frame up to this return address ends
    while (depth > 1 && frames[depth - 1].entry_sp < sp) pop_frame(now);
    return;
  }
  if (is_entry && (pc < old_pc || pc > old_pc + 3)) {
    // a jump onto a routine's first instruction: from here on the frame is in that routine
    uint32_t k = key_of(gb, pc);
    Frame *f = &frames[depth - 1];
    if (k != f->cur && known_entry(k)) {
      entry(f->cur)->self += now - f->cur_start - f->cur_child;
      if (f->cur != f->key) entry(f->cur)->incl += now - f->cur_start;
      f->cur = k;
      f->cur_start = now;
      f->cur_child = 0;
      entry(k)->calls++;
    }
  }
}

static void load_symbols(const char *path) {
  FILE *f = fopen(path, "r");
  if (!f) return;
  is_entry = calloc(1, 1 << 21);
  char line[512];
  while (is_entry && fgets(line, sizeof line, f)) {
    if (line[0] == '#' || !strstr(line, " kind:function")) continue;
    const char *a = strstr(line, " addr:");
    unsigned bank, addr;
    if (!a || sscanf(a, " addr:%x:%x", &bank, &addr) != 2) continue;
    uint32_t k = addr < 0x4000 ? addr : ((bank & 0xff) << 16) | addr;
    is_entry[k >> 3] |= (uint8_t)(1 << (k & 7));
  }
  fclose(f);
}

bool profile_start(GB *gb, const char *symbols) {
  table = calloc(TABLE, sizeof *table);
  if (!table) return false;
  if (symbols) load_symbols(symbols);
  // the root: what runs outside any call seen
  depth = 1;
  frames[0].key = frames[0].cur = 0xffffffu;
  frames[0].entry_sp = 0x10000;
  frames[0].start = frames[0].cur_start = gb->mcycles;
  frames[0].cur_child = 0;
  step_watch = watch;
  return true;
}

void profile_stop(GB *gb) {
  step_watch = NULL;
  while (depth > 0) pop_frame(gb->mcycles);
}

static int by_self(const void *a, const void *b) {
  const Entry *x = *(Entry *const *)a, *y = *(Entry *const *)b;
  return x->self < y->self ? 1 : x->self > y->self ? -1 : 0;
}

void profile_write(FILE *out) {
  if (!table) return;
  Entry **list = malloc(sizeof *list * TABLE);
  if (!list) return;
  int n = 0;
  for (int i = 0; i < TABLE; i++)
    if (table[i].used) list[n++] = &table[i];
  qsort(list, (size_t)n, sizeof *list, by_self);
  for (int i = 0; i < n; i++) {
    const Entry *e = list[i];
    char hook = '-';
    if (e->key != 0xffffffu) {
      int h = hook_find((uint8_t)(e->key >> 16), (uint16_t)e->key);
      if (h >= 0) hook = hook_table[h].verified ? 'V' : 'C';
    }
    if (e->key == 0xffffffu) fprintf(out, "--:----");
    else fprintf(out, "%02x:%04x", (unsigned)(e->key >> 16), (unsigned)(e->key & 0xffff));
    fprintf(out, "\t%llu\t%llu\t%llu\t%c\n", (unsigned long long)e->calls, (unsigned long long)e->incl,
            (unsigned long long)e->self, hook);
  }
  free(list);
}
