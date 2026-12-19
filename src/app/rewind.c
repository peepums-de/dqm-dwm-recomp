// Rewind history (see rewind.h).
#include "app/rewind.h"
#include <stdlib.h>
#include <string.h>

// a packed difference: pairs of (u32 bytes unchanged, u32 bytes changed) followed by the changed
// bytes XORed, until the state's end
typedef struct {
  uint8_t *data;
  size_t size;
} Delta;

struct Rewind {
  size_t state_size, budget, used;
  uint8_t *newest;          // the newest snapshot, whole
  bool have_newest;
  Delta *ring;              // ring[(head - 1 - i) % cap]: the difference from snapshot -i-1 to -i
  int cap, head, count;
  uint8_t *scratch;         // a packed difference being made (worst case)
};

Rewind *rewind_new(size_t state_size, size_t budget) {
  Rewind *r = calloc(1, sizeof *r);
  if (!r) return NULL;
  r->state_size = state_size;
  r->budget = budget;
  r->cap = 4096;
  r->newest = malloc(state_size);
  r->ring = calloc((size_t)r->cap, sizeof *r->ring);
  r->scratch = malloc(state_size + state_size / 4 + 64);
  if (!r->newest || !r->ring || !r->scratch) { rewind_free(r); return NULL; }
  return r;
}

void rewind_free(Rewind *r) {
  if (!r) return;
  rewind_clear(r);
  free(r->newest);
  free(r->ring);
  free(r->scratch);
  free(r);
}

void rewind_clear(Rewind *r) {
  for (int i = 0; i < r->count; i++) {
    Delta *d = &r->ring[(r->head - 1 - i + r->cap) % r->cap];
    free(d->data);
    d->data = NULL;
  }
  r->count = 0;
  r->used = 0;
  r->have_newest = false;
}

int rewind_count(const Rewind *r) { return r->count; }

static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static uint32_t get32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

// pack a ^ b
static size_t pack(const uint8_t *a, const uint8_t *b, size_t n, uint8_t *out) {
  size_t o = 0, i = 0;
  while (i < n) {
    size_t same = 0;
    while (i + same < n && a[i + same] == b[i + same]) same++;
    i += same;
    size_t diff = 0;
    // a changed run ends at 8 unchanged bytes in a row (shorter gaps are cheaper kept inside it)
    while (i + diff < n) {
      if (a[i + diff] == b[i + diff]) {
        size_t k = 0;
        while (k < 8 && i + diff + k < n && a[i + diff + k] == b[i + diff + k]) k++;
        if (k == 8 || i + diff + k == n) break;
        diff += k;
      } else diff++;
    }
    put32(out + o, (uint32_t)same);
    put32(out + o + 4, (uint32_t)diff);
    o += 8;
    for (size_t k = 0; k < diff; k++) out[o + k] = a[i + k] ^ b[i + k];
    o += diff;
    i += diff;
  }
  return o;
}

static void unpack(uint8_t *state, const uint8_t *p, size_t size) {
  size_t o = 0, i = 0;
  while (o < size) {
    uint32_t same = get32(p + o), diff = get32(p + o + 4);
    o += 8;
    i += same;
    for (uint32_t k = 0; k < diff; k++) state[i + k] ^= p[o + k];
    o += diff;
    i += diff;
  }
}

static void drop_oldest(Rewind *r) {
  Delta *d = &r->ring[(r->head - r->count + r->cap) % r->cap];
  r->used -= d->size;
  free(d->data);
  d->data = NULL;
  r->count--;
}

void rewind_push(Rewind *r, const uint8_t *state) {
  if (!r->have_newest) {
    memcpy(r->newest, state, r->state_size);
    r->have_newest = true;
    return;
  }
  size_t n = pack(state, r->newest, r->state_size, r->scratch);
  uint8_t *copy = malloc(n);
  if (!copy) return;
  memcpy(copy, r->scratch, n);
  if (r->count == r->cap) drop_oldest(r);
  r->ring[r->head] = (Delta){copy, n};
  r->head = (r->head + 1) % r->cap;
  r->count++;
  r->used += n;
  while (r->used > r->budget && r->count > 1) drop_oldest(r);
  memcpy(r->newest, state, r->state_size);
}

bool rewind_pop(Rewind *r, uint8_t *out) {
  if (!r->have_newest || r->count == 0) return false;
  r->head = (r->head - 1 + r->cap) % r->cap;
  Delta *d = &r->ring[r->head];
  unpack(r->newest, d->data, d->size);
  r->used -= d->size;
  free(d->data);
  d->data = NULL;
  r->count--;
  memcpy(out, r->newest, r->state_size);
  return true;
}
