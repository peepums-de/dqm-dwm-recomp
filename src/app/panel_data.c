// The lower screen's pages (see panel_data.h). Addresses and tables: docs/panel_research.md.
#include "app/panel_data.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- the game's memory and ROM -----------------------------------------------------------------------

// work RAM as the game normally sees it: $d000-$dfff is bank 1 (battle code maps bank 2 for moments)
static uint8_t ram(const GB *gb, uint16_t a) {
  if (a >= 0xd000 && a < 0xe000 && gb->wram_mapped != 1) return gb->wram[1][a - 0xd000];
  return gb->mem[a];
}
static uint16_t ram16(const GB *gb, uint16_t a) { return (uint16_t)(ram(gb, a) | ram(gb, (uint16_t)(a + 1)) << 8); }

// save RAM bank 0 (the sleep storage)
static uint8_t sram(const GB *gb, uint16_t a) {
  if (gb->eram_mapped == 0 && gb->ram_enabled) return gb->mem[a];
  return gb->eram[a - 0xa000];
}

static uint8_t rom8(const GB *gb, uint8_t bank, uint16_t a) {
  size_t off = a < 0x4000 ? a : (size_t)bank * 0x4000 + (a - 0x4000);
  return off < gb->rom_size ? gb->rom[off] : 0xff;
}
static uint16_t rom16(const GB *gb, uint8_t bank, uint16_t a) {
  return (uint16_t)(rom8(gb, bank, a) | rom8(gb, bank, (uint16_t)(a + 1)) << 8);
}

// the game's text, to UTF-8: digits, letters and the few marks names and skills use
static void decode(const GB *gb, uint8_t bank, uint16_t a, int max, char *out, size_t size) {
  size_t o = 0;
  for (int i = 0; i < max && o + 4 < size; i++) {
    uint8_t c = rom8(gb, bank, (uint16_t)(a + i));
    const char *s = NULL;
    char one[2] = {0, 0};
    if (c == 0xf0) break;
    if (c <= 0x09) one[0] = (char)('0' + c);
    else if (c >= 0x24 && c <= 0x3d) one[0] = (char)('A' + c - 0x24);
    else if (c >= 0x3e && c <= 0x57) one[0] = (char)('a' + c - 0x3e);
    else switch (c) {
      case 0x5e: s = ","; break;
      case 0x5f: s = "."; break;
      case 0x62: case 0xf1: case 0x9e: case 0xb6: s = " "; break;
      case 0x63: s = "!"; break;
      case 0x64: s = "?"; break;
      case 0x67: s = "'t"; break;
      case 0x68: s = "'s"; break;
      case 0x9c: s = "-"; break;
      case 0xa2: s = "+"; break;
      case 0xa3: s = ":"; break;
      case 0xa7: s = "\xe2\x99\x82"; break;    // the male sign
      case 0xa8: s = "\xe2\x99\x80"; break;    // the female sign
      default: s = ""; break;
    }
    if (!s) s = one;
    size_t n = strlen(s);
    if (o + n >= size) break;
    memcpy(out + o, s, n);
    o += n;
  }
  out[o] = 0;
}

// entry `i` of one of bank $41's text tables
static void text41(const GB *gb, uint16_t table, int i, char *out, size_t size) {
  decode(gb, 0x41, rom16(gb, 0x41, (uint16_t)(table + 2 * i)), 24, out, size);
}

// a name kept in memory (a monster's or the player's): up to 8 bytes, $f0 ends
static void mem_name(const GB *gb, uint16_t a, char *out, size_t size, bool in_sram) {
  size_t o = 0;
  for (int i = 0; i < 8 && o + 4 < size; i++) {
    uint8_t c = in_sram ? sram(gb, (uint16_t)(a + i)) : ram(gb, (uint16_t)(a + i));
    if (c == 0xf0) break;
    if (c <= 0x09) out[o++] = (char)('0' + c);
    else if (c >= 0x24 && c <= 0x3d) out[o++] = (char)('A' + c - 0x24);
    else if (c >= 0x3e && c <= 0x57) out[o++] = (char)('a' + c - 0x3e);
    else if (c == 0x62) out[o++] = ' ';
    else if (c == 0x9c) out[o++] = '-';
    else if (c == 0x5f) out[o++] = '.';
  }
  while (o && out[o - 1] == ' ') o--;
  out[o] = 0;
}

enum {
  SPECIES_TABLE = 0x4339, SKILL_TABLE = 0x4539, PERSONALITY_TABLE = 0x4997,   // bank $41
  SPECIES_COUNT = 221, LIBRARY_SPECIES = 215,
  SPECIES_DATA = 0x4461, SPECIES_DATA_SIZE = 43,                             // bank $03
  EXP_TABLE = 0x41e6,                                                        // bank $13
  MP_COST_TABLE = 0x570c,                                                    // bank $07
  W_PLAYER_NAME = 0xca42, W_GOLD = 0xca4b, W_PLAY_MINUTES = 0xcab7, W_PLAY_HOURS = 0xcab8,
  W_PARTY_COUNT = 0xca8d, W_PARTY_ORDER = 0xca8e, W_SPECIES_FLAGS = 0xca94, W_SLEEP_VALID = 0xca41,
  W_GAME_MODE = 0xc88a, W_ENEMY_COUNT = 0xda02, W_BATTLER_HP = 0xdba3, W_BATTLER_SPECIES = 0xdc3c,   // (HP, max HP, MP, max MP: $10 apart)
  W_RECORDS = 0xcac1, RECORD = 0x95, RECORDS = 20, S_SLEEP_RECORDS = 0xb124,
};

// record fields
enum {
  M_STATE = 0x00, M_NAME = 0x01, M_SPECIES = 0x09, M_GENDER = 0x0b, M_DAD = 0x15, M_MOM = 0x16, M_SKILLS = 0x29,
  M_PENDING = 0x31, M_STATUS = 0x4a, M_LEVEL = 0x4b, M_GROWN = 0x4c, M_EXP = 0x4d, M_HP = 0x50, M_MAXHP = 0x52,
  M_MP = 0x54, M_MAXMP = 0x56, M_ATK = 0x58, M_DEF = 0x5a, M_AGL = 0x5c, M_INT = 0x5e, M_WILD = 0x60, M_PLUS = 0x62,
  M_EGG = 0x63, M_BRAVERY = 0x64, M_KINDNESS = 0x65, M_SMARTS = 0x67, M_DAD_NAME = 0x83, M_MOM_NAME = 0x8c,
};

static const char *const FAMILY[] = {"Slime", "Dragon", "Beast", "Bird", "Plant", "Bug", "Devil", "Zombie", "Material", "Boss"};

const char *panel_species_name(GB *gb, int species) {
  static char names[SPECIES_COUNT][24];
  static bool made;
  if (!made) {
    for (int i = 0; i < SPECIES_COUNT; i++) text41(gb, SPECIES_TABLE, i, names[i], sizeof names[i]);
    made = true;
  }
  return species >= 0 && species < SPECIES_COUNT ? names[species] : "";
}

enum { ITEM_TABLE = 0x48e7, ITEM_COUNT = 44 };   // ItemNameTable 41:48e7, entries 0 to 43

const char *panel_item_name(GB *gb, int item) {
  static char names[ITEM_COUNT][24];
  static bool made;
  if (!made) {
    for (int i = 0; i < ITEM_COUNT; i++) text41(gb, ITEM_TABLE, i, names[i], sizeof names[i]);
    made = true;
  }
  return item > 0 && item < ITEM_COUNT ? names[item] : "";
}

void panel_item_rank(GB *gb, uint8_t rank[256]) {
  int order[ITEM_COUNT];
  for (int i = 0; i < ITEM_COUNT; i++) order[i] = i;
  for (int i = 1; i < ITEM_COUNT; i++)   // insertion sort by name, ties by number
    for (int j = i; j > 1 && strcmp(panel_item_name(gb, order[j - 1]), panel_item_name(gb, order[j])) > 0; j--) {
      int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
    }
  memset(rank, 0xfe, 256);
  rank[0xff] = rank[0] = 0xff;
  for (int i = 1; i < ITEM_COUNT; i++) rank[order[i]] = (uint8_t)i;
}

static int species_family(const GB *gb, int species) {
  if (species < 0 || species >= SPECIES_COUNT) return -1;
  int f = rom8(gb, 0x03, (uint16_t)(SPECIES_DATA + species * SPECIES_DATA_SIZE));
  return f < 10 ? f : -1;
}

static void skill_name(GB *gb, int id, char *out, size_t size) { text41(gb, SKILL_TABLE, id, out, size); }

// the menu's MP cost (999 = all of it); Ahhh costs as entry $72 for a male monster
static int mp_cost(const GB *gb, int id, int gender) {
  if (id == 0x70 && !(gender & 1)) id = 0x72;
  return id < 224 ? rom16(gb, 0x07, (uint16_t)(MP_COST_TABLE + 2 * id)) : 0;
}

// --- writing lines -----------------------------------------------------------------------------------

typedef struct {
  char *p;
  size_t size, n;
} Out;

static void put(Out *o, const char *fmt, ...) {
  if (o->n + 1 >= o->size) return;
  va_list ap;
  va_start(ap, fmt);
  int w = vsnprintf(o->p + o->n, o->size - o->n, fmt, ap);
  va_end(ap);
  if (w < 0) return;
  o->n += (size_t)w;
  if (o->n >= o->size) o->n = o->size - 1;
}

// --- a monster ---------------------------------------------------------------------------------------

typedef uint8_t (*ReadFn)(const GB *gb, uint16_t a);
static uint8_t rd_ram(const GB *gb, uint16_t a) { return ram(gb, a); }
static uint8_t rd_sram(const GB *gb, uint16_t a) { return sram(gb, a); }

static int personality(int bravery, int kindness, int smarts) {
#define RATE(x) ((x) >= 0xc0 ? 0 : (x) >= 0x40 ? 1 : 2)
  return 9 * RATE(bravery) + 3 * RATE(kindness) + RATE(smarts);
#undef RATE
}

// One monster: "M" then fields (see PanelPresentation.showMonsters for their order).
// `slot`: its place in the battle being fought (0-2), -1 for none. The game copies the party into the battle's own tables
// and writes the HP and MP back only when it is over.
static void put_monster(GB *gb, Out *o, const char *where, int rec, uint16_t b, ReadFn rd, int slot) {
#define R8(off) rd(gb, (uint16_t)(b + (off)))
#define R16(off) (R8(off) | R8((off) + 1) << 8)
  char name[32], dad[32], mom[32];
  bool in_sram = rd == rd_sram;
  mem_name(gb, (uint16_t)(b + M_NAME), name, sizeof name, in_sram);
  int species = R8(M_SPECIES), gender = R8(M_GENDER), level = R8(M_LEVEL), egg = R8(M_EGG);
  int family = species_family(gb, species);
  uint32_t exp = (uint32_t)(R8(M_EXP) | R8(M_EXP + 1) << 8 | R8(M_EXP + 2) << 16);
  // experience to the next level: curve[level] is the total for level+1 (0 at 99 or once grown)
  int curve = rom8(gb, 0x03, (uint16_t)(SPECIES_DATA + species * SPECIES_DATA_SIZE + 2)) & 31;
  long to_next = 0;
  if (level >= 1 && level < 99 && level != R8(M_GROWN)) {
    uint16_t e = (uint16_t)(EXP_TABLE + curve * 297 + level * 3);
    uint32_t need = (uint32_t)(rom8(gb, 0x13, e) | rom8(gb, 0x13, (uint16_t)(e + 1)) << 8 | rom8(gb, 0x13, (uint16_t)(e + 2)) << 16);
    to_next = need > exp ? (long)(need - exp) : 0;
  }
  char pers[32];
  text41(gb, PERSONALITY_TABLE, personality(R8(M_BRAVERY), R8(M_KINDNESS), R8(M_SMARTS)), pers, sizeof pers);
  // dad and mom: "name (species +plus)"
  dad[0] = mom[0] = 0;
  if (R8(M_DAD) != 0xff) {
    char n[32];
    mem_name(gb, (uint16_t)(b + M_DAD_NAME), n, sizeof n, in_sram);
    snprintf(dad, sizeof dad, "%s", panel_species_name(gb, R8(M_DAD)));
    if (n[0]) snprintf(dad, sizeof dad, "%s (%s)", n, panel_species_name(gb, R8(M_DAD)));
  }
  if (R8(M_MOM) != 0xff) {
    char n[32];
    mem_name(gb, (uint16_t)(b + M_MOM_NAME), n, sizeof n, in_sram);
    snprintf(mom, sizeof mom, "%s", panel_species_name(gb, R8(M_MOM)));
    if (n[0]) snprintf(mom, sizeof mom, "%s (%s)", n, panel_species_name(gb, R8(M_MOM)));
  }
  int life[4] = {R16(M_HP), R16(M_MAXHP), R16(M_MP), R16(M_MAXMP)}, status = R8(M_STATUS);
  if (slot >= 0) {
    for (int i = 0; i < 4; i++) life[i] = ram16(gb, (uint16_t)(W_BATTLER_HP + 0x10 * i + 2 * slot));
    if (!life[0]) status = 0x80;
    else status &= 0x7f;
  }
  put(o, "M\t%s\t%d\t%d\t%s\t%s\t%d\t%d\t%c\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%ld\t%d\t%d\t%s\t%d\t%s\t%d\t%s\t%s\t", where,
      rec, species, name, panel_species_name(gb, species), level, R8(M_PLUS), (gender & 1) ? 'F' : 'M', life[0],
      life[1], life[2], life[3], R16(M_ATK), R16(M_DEF), R16(M_AGL), R16(M_INT), to_next, R8(M_GROWN),
      R16(M_WILD), pers, status, family >= 0 ? FAMILY[family] : "", egg, dad, mom);
  // known skills, "name:cost" with ';' between
  bool first = true;
  for (int i = 0; i < 8; i++) {
    int id = R8(M_SKILLS + i);
    if (id == 0xff) continue;
    char s[32];
    skill_name(gb, id, s, sizeof s);
    put(o, "%s%s:%d", first ? "" : ";", s, mp_cost(gb, id, gender));
    first = false;
  }
  put(o, "\n");
#undef R8
#undef R16
}

static void put_header(GB *gb, Out *o) {
  char player[32];
  mem_name(gb, W_PLAYER_NAME, player, sizeof player, false);
  int gold = ram(gb, W_GOLD) | ram(gb, W_GOLD + 1) << 8 | ram(gb, W_GOLD + 2) << 16;
  int owned = 0;
  for (int s = 0; s < 240; s++)
    if (ram(gb, (uint16_t)(W_SPECIES_FLAGS + s / 8)) & (0x80 >> (s & 7))) owned++;
  // before a game is loaded (the title screen) the player's name is still zeros
  put(o, "P\t%d\t%s\t%d\t%d\t%d\t%d\n", ram(gb, W_PLAYER_NAME) != 0, player, gold, ram(gb, W_PLAY_HOURS),
      ram(gb, W_PLAY_MINUTES), owned);
}

static bool obtained(const GB *gb, int s) { return ram(gb, (uint16_t)(W_SPECIES_FLAGS + s / 8)) & (0x80 >> (s & 7)); }

bool panel_in_battle(const GB *gb) { return gb->mem[W_GAME_MODE] == 2 && ram(gb, W_PLAYER_NAME) != 0; }

// the enemies of the battle being fought: "E species name family new hp"
static void put_enemies(GB *gb, Out *o) {
  int count = (ram(gb, W_ENEMY_COUNT) & 3) + 1;
  for (int k = 4; k < 4 + count && k < 7; k++) {
    int s = ram(gb, (uint16_t)(W_BATTLER_SPECIES + k));
    if (s >= SPECIES_COUNT || !ram16(gb, (uint16_t)(W_BATTLER_HP + 0x10 + 2 * k))) continue;
    int fam = species_family(gb, s);
    put(o, "E\t%d\t%s\t%s\t%d\t%d\n", s, panel_species_name(gb, s), fam >= 0 ? FAMILY[fam] : "",
        s < LIBRARY_SPECIES && !obtained(gb, s), ram16(gb, (uint16_t)(W_BATTLER_HP + 2 * k)) != 0);
  }
}

static void build_party(GB *gb, Out *o) {
  put_header(gb, o);
  bool battle = panel_in_battle(gb);
  if (battle) put_enemies(gb, o);
  int count = ram(gb, W_PARTY_COUNT);
  for (int i = 0; i < 3 && i < count; i++) {
    int r = ram(gb, (uint16_t)(W_PARTY_ORDER + i));
    if (r == 0xff || (r & 0x7f) >= RECORDS) continue;
    bool in = battle && ram(gb, (uint16_t)(W_BATTLER_SPECIES + i)) != 0xff && ram16(gb, (uint16_t)(W_BATTLER_HP + 0x10 + 2 * i));
    put_monster(gb, o, "party", r & 0x7f, (uint16_t)(W_RECORDS + (r & 0x7f) * RECORD), rd_ram, in ? i : -1);
  }
}

// the farm (owned, not in the party), the eggs, and the monsters asleep in the save
static void build_farm(GB *gb, Out *o) {
  put_header(gb, o);
  for (int r = 0; r < RECORDS; r++) {
    uint16_t b = (uint16_t)(W_RECORDS + r * RECORD);
    int state = ram(gb, b + M_STATE), egg = ram(gb, b + M_EGG);
    if (state == 0) continue;
    if (egg) put_monster(gb, o, "egg", r, b, rd_ram, -1);
    else if (state != 2) put_monster(gb, o, "farm", r, b, rd_ram, -1);
  }
  if (ram(gb, W_SLEEP_VALID) & 0x80)
    for (int r = 0; r < RECORDS; r++) {
      uint16_t b = (uint16_t)(S_SLEEP_RECORDS + r * RECORD);
      if (sram(gb, b + M_STATE) == 0) continue;
      put_monster(gb, o, sram(gb, b + M_EGG) ? "sleepegg" : "sleep", r, b, rd_sram, -1);
    }
}

// The species of the child of a pedigree and a partner, as PredictBreedResult (16:45a3) finds it, from the game's own
// tables: 380 pairs are looked at when a Library card opens, too many to run the game's routine for between two frames
// (panel_breed_check compares the two).
enum { BREED_RECIPES = 0x4974, BREED_COMBOS = 0x4b30 };                      // bank $16
static int child_plus(int plus1, int plus2, int level1, int level2) {
  int sum = level1 + level2, p = (plus1 > plus2 ? plus1 : plus2) + 1;
  p += sum >= 100 ? 4 : sum >= 76 ? 3 : sum >= 60 ? 2 : sum >= 40 ? 1 : 0;
  return p > 99 ? 99 : p;
}
static int child_species(const GB *gb, int ped, int par, int plus) {
  int ped_fam = 0xf0 + species_family(gb, ped), par_fam = 0xf0 + species_family(gb, par);
  for (uint16_t a = BREED_COMBOS; a < 0x8000 - 5; a += 5) {
    int p = rom8(gb, 0x16, a), q = rom8(gb, 0x16, (uint16_t)(a + 1));
    if (p == 0xff) break;
    if ((p == ped || p == ped_fam) && (q == par || q == par_fam) && rom8(gb, 0x16, (uint16_t)(a + 2)) <= plus)
      return rom8(gb, 0x16, (uint16_t)(a + 3));
  }
  for (int pass = 0; pass < 2; pass++) {       // the partner's own species, then its family
    int found = -1;
    for (int s = 0; s < SPECIES_COUNT; s++) {
      int p = rom8(gb, 0x16, (uint16_t)(BREED_RECIPES + 2 * s)), q = rom8(gb, 0x16, (uint16_t)(BREED_RECIPES + 2 * s + 1));
      if (q != (pass ? par_fam : par)) continue;
      if (p == ped) return s;
      if (p == ped_fam) found = s;
    }
    if (found >= 0) return found;
  }
  return ped;
}

// The pairs of your own monsters whose child is `want`: "K pedigree partner ready" (ready 0: one of them has to reach
// level 10 first). Each pair once: the way round that gives it, the first one where both do.
static void put_makers(GB *gb, Out *o, int want) {
  int lv[RECORDS], sp[RECORDS], plus[RECORDS], sex[RECORDS], shown = 0, more = 0;
  bool can[RECORDS];
  for (int r = 0; r < RECORDS; r++) {
    uint16_t b = (uint16_t)(W_RECORDS + r * RECORD);
    can[r] = ram(gb, b) != 0 && !ram(gb, b + M_EGG);
    sp[r] = ram(gb, b + M_SPECIES), lv[r] = ram(gb, b + M_LEVEL), plus[r] = ram(gb, b + M_PLUS), sex[r] = ram(gb, b + M_GENDER) & 1;
    if (sp[r] >= SPECIES_COUNT) can[r] = false;
  }
  for (int ready = 1; ready >= 0; ready--)
    for (int i = 0; i < RECORDS; i++)
      for (int j = i + 1; j < RECORDS; j++) {
        if (!can[i] || !can[j] || sex[i] == sex[j] || (lv[i] >= 10 && lv[j] >= 10) != ready) continue;
        int p = child_plus(plus[i], plus[j], lv[i] < 10 ? 10 : lv[i], lv[j] < 10 ? 10 : lv[j]);
        int a = child_species(gb, sp[i], sp[j], p) == want ? i : child_species(gb, sp[j], sp[i], p) == want ? j : -1;
        if (a < 0) continue;
        if (shown == 8) { more++; continue; }
        shown++;
        put(o, "K");
        for (int k = 0, r = a; k < 2; k++, r = i + j - a) {
          char n[32];
          mem_name(gb, (uint16_t)(W_RECORDS + r * RECORD + M_NAME), n, sizeof n, false);
          put(o, "\t%s", n[0] ? n : panel_species_name(gb, sp[r]));
        }
        put(o, "\t%d\n", ready);
      }
  if (more) put(o, "N\t%d\n", more);
}

// every species: "L id name family obtained"; with `open` one you have had: "C id skills" (the three it learns by
// itself) and the pairs that make it
static void build_library(GB *gb, Out *o, int open) {
  put_header(gb, o);
  for (int s = 0; s < LIBRARY_SPECIES; s++) {
    int fam = species_family(gb, s);
    put(o, "L\t%d\t%s\t%s\t%d\n", s, panel_species_name(gb, s), fam >= 0 ? FAMILY[fam] : "", obtained(gb, s));
  }
  if (open < 0 || open >= LIBRARY_SPECIES || !obtained(gb, open)) return;
  put(o, "C\t%d\t", open);
  for (int i = 0; i < 3; i++) {
    char s[32];
    skill_name(gb, rom8(gb, 0x03, (uint16_t)(SPECIES_DATA + open * SPECIES_DATA_SIZE + 6 + i)), s, sizeof s);
    put(o, "%s%s", i ? ", " : "", s);
  }
  put(o, "\n");
  put_makers(gb, o, open);
}

// --- breeding: the game's own code, run and undone --------------------------------------------------

enum {
  W_PEDIGREE_SPECIES = 0xda6f, W_PARTNER_SPECIES = 0xda70, W_RESULT_SPECIES = 0xda71, W_PEDIGREE_REC = 0xda75,
  W_PARTNER_REC = 0xda76, W_RESULT_PLUS = 0xda77, W_LINK_ACTIVE = 0xc86c, W_NEW_RECORD = 0xcac0,
  REC_WORK_PEDIGREE = 20, REC_WORK_PARTNER = 21,
};

// rst $10 with H = bank, L = entry: the game's far call
static bool far_call(GB *gb, uint8_t bank, uint8_t entry) {
  gb->h = bank;
  gb->l = entry;
  return gb_call(gb, 0x0010, 200000);
}

static void wr(GB *gb, uint16_t a, uint8_t v) {
  if (a >= 0xd000 && a < 0xe000 && gb->wram_mapped != 1) gb->wram[1][a - 0xd000] = v;
  else gb->mem[a] = v;
}

typedef struct {
  bool ok, egg;               // ran; built a whole egg (else species and plus only)
  int species, plus, grown;
  int stats[6];               // max HP, max MP, ATK, DEF, AGL, INT
  int skills[25], n_skills;
} BreedResult;

// The child of `ped` (pedigree) and `par`. With a free record the game's CreateBreedingEgg builds
// the whole egg (the parents copied into its work records 20 and 21, as the shrine does); with all
// 20 records in use only PredictBreedResult runs (species and plus). The caller restores the machine.
static BreedResult breed(GB *gb, int ped, int par) {
  BreedResult res = {0};
  bool free_slot = false;
  for (int r = 0; r < RECORDS; r++)
    if (ram(gb, (uint16_t)(W_RECORDS + r * RECORD)) == 0) free_slot = true;
  wr(gb, W_LINK_ACTIVE, 0);
  if (free_slot) {
    for (int k = 0; k < RECORD; k++) {
      wr(gb, (uint16_t)(W_RECORDS + REC_WORK_PEDIGREE * RECORD + k), ram(gb, (uint16_t)(W_RECORDS + ped * RECORD + k)));
      wr(gb, (uint16_t)(W_RECORDS + REC_WORK_PARTNER * RECORD + k), ram(gb, (uint16_t)(W_RECORDS + par * RECORD + k)));
    }
    if (!far_call(gb, 0x16, 0)) return res;
    int egg = ram(gb, W_NEW_RECORD);
    if (egg >= RECORDS) return res;
    uint16_t b = (uint16_t)(W_RECORDS + egg * RECORD);
    res.ok = res.egg = true;
    res.species = ram(gb, b + M_SPECIES);
    res.plus = ram(gb, b + M_PLUS);
    res.grown = ram(gb, b + M_GROWN);
    static const int stat_off[6] = {M_MAXHP, M_MAXMP, M_ATK, M_DEF, M_AGL, M_INT};
    for (int i = 0; i < 6; i++) res.stats[i] = ram16(gb, (uint16_t)(b + stat_off[i]));
    for (int i = 0; i < 25; i++) {
      int s = ram(gb, (uint16_t)(b + M_PENDING + i));
      if (s != 0xff) res.skills[res.n_skills++] = s;
    }
    return res;
  }
  wr(gb, W_PEDIGREE_SPECIES, ram(gb, (uint16_t)(W_RECORDS + ped * RECORD + M_SPECIES)));
  wr(gb, W_PARTNER_SPECIES, ram(gb, (uint16_t)(W_RECORDS + par * RECORD + M_SPECIES)));
  wr(gb, W_PEDIGREE_REC, (uint8_t)ped);
  wr(gb, W_PARTNER_REC, (uint8_t)par);
  if (!far_call(gb, 0x16, 3)) return res;
  res.ok = true;
  res.species = ram(gb, W_RESULT_SPECIES);
  res.plus = ram(gb, W_RESULT_PLUS);
  return res;
}

// A test: child_species against the game's own routine for every pair of species. Returns how many differ.
int panel_breed_check(GB *gb) {
  size_t n = gb_state_size();
  uint8_t *saved = malloc(n);
  if (!saved) return -1;
  gb_state_save(gb, saved);
  int wrong = 0;
  for (int a = 0; a < LIBRARY_SPECIES; a++)
    for (int b = 0; b < LIBRARY_SPECIES; b++)
      for (int plus = 0; plus < (a == b ? 7 : 1); plus++) {
        int sp[2] = {a, b};
        for (int r = 0; r < 2; r++) {
          uint16_t at = (uint16_t)(W_RECORDS + r * RECORD);
          wr(gb, at + M_SPECIES, (uint8_t)sp[r]), wr(gb, at + M_PLUS, (uint8_t)plus), wr(gb, at + M_LEVEL, 10);
        }
        wr(gb, W_LINK_ACTIVE, 0);
        wr(gb, W_PEDIGREE_SPECIES, (uint8_t)a), wr(gb, W_PARTNER_SPECIES, (uint8_t)b);
        wr(gb, W_PEDIGREE_REC, 0), wr(gb, W_PARTNER_REC, 1);
        bool ran = far_call(gb, 0x16, 3);
        int game = ram(gb, W_RESULT_SPECIES), ours = child_species(gb, a, b, child_plus(plus, plus, 10, 10));
        if ((!ran || game != ours) && wrong++ < 10) printf("breed %d + %d plus %d: game %d%s, ours %d\n", a, b, plus, game, ran ? "" : " (didn't run)", ours);
        gb_state_load(gb, saved, n);
      }
  free(saved);
  return wrong;
}

// Which partners `ped` can have at the shrine: owned, not an egg, level 10 or more, the other gender,
// and the party not left empty. "B" per other monster: why not (empty when it can), then the child.
static void build_breed(GB *gb, Out *o, int ped) {
  put_header(gb, o);
  // every owned monster that is not an egg, for choosing the pedigree
  for (int r = 0; r < RECORDS; r++) {
    uint16_t b = (uint16_t)(W_RECORDS + r * RECORD);
    if (ram(gb, b) == 0 || ram(gb, b + M_EGG)) continue;
    put_monster(gb, o, ram(gb, b) == 2 ? "party" : "farm", r, b, rd_ram, -1);
  }
  if (ped < 0 || ped >= RECORDS) return;
  uint16_t pb = (uint16_t)(W_RECORDS + ped * RECORD);
  if (ram(gb, pb) == 0 || ram(gb, pb + M_EGG)) return;
  int party_count = ram(gb, W_PARTY_COUNT);
  size_t n = gb_state_size();
  uint8_t *saved = malloc(n);
  if (!saved) return;
  gb_state_save(gb, saved);
  for (int r = 0; r < RECORDS; r++) {
    if (r == ped) continue;
    uint16_t b = (uint16_t)(W_RECORDS + r * RECORD);
    if (ram(gb, b) == 0 || ram(gb, b + M_EGG)) continue;
    const char *why = "";
    if (ram(gb, pb + M_LEVEL) < 10) why = "Pedigree is below level 10";
    else if (ram(gb, b + M_LEVEL) < 10) why = "Below level 10";
    else if (!((ram(gb, pb + M_GENDER) ^ ram(gb, b + M_GENDER)) & 1)) why = "Same gender";
    else {
      int in_party = (ram(gb, pb) == 2) + (ram(gb, b) == 2);
      if (in_party && in_party >= party_count) why = "Would leave the party empty";
    }
    BreedResult res = breed(gb, ped, r);
    gb_state_load(gb, saved, n);
    char name[32];
    mem_name(gb, (uint16_t)(b + M_NAME), name, sizeof name, false);
    put(o, "B\t%d\t%s\t%s\t%d\t%c\t%s\t%d\t%d\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t", r, name,
        panel_species_name(gb, ram(gb, b + M_SPECIES)), ram(gb, b + M_LEVEL), (ram(gb, b + M_GENDER) & 1) ? 'F' : 'M', why,
        res.ok, res.species, res.ok ? panel_species_name(gb, res.species) : "", res.plus, res.egg, res.grown,
        res.stats[0], res.stats[1], res.stats[2], res.stats[3], res.stats[4], res.stats[5]);
    for (int i = 0; i < res.n_skills; i++) {
      char s[32];
      skill_name(gb, res.skills[i], s, sizeof s);
      put(o, "%s%s", i ? ";" : "", s);
    }
    put(o, "\n");
  }
  free(saved);
}

// --- gate floors ---------------------------------------------------------------------------------------

enum {
  W_IS_FLOOR = 0xc969, W_MAP_LOADING = 0xc88f, W_GATE = 0xc935, W_FLOOR = 0xc939, W_FLOOR_COUNT = 0xc93a,
  W_FLOOR_STYLE = 0xc93f, W_SCREEN_LAYOUTS = 0xc940, W_VISITED = 0xc950, W_SCREEN = 0xc925, W_TILES = 0xc300,
  W_EXIT_SCREEN = 0xc960, W_EXIT_X = 0xc964, W_EXIT_Y = 0xc966, W_TREASURES = 0xd793, W_SPECIAL_SCREEN = 0xc926,
  W_SPECIAL_X = 0xd7ea, W_SPECIAL_Y = 0xd7ec, H_PLAYER_X = 0xff92, H_PLAYER_Y = 0xff95, H_FACING = 0xff8e,
  SCREEN_BW = 10, SCREEN_BH = 8,
};

// the walls of each screen as last seen on this floor: '#' wall, '.' floor, 0 not seen
static char seen_blocks[16][SCREEN_BW * SCREEN_BH + 1];
static uint8_t seen_key[20];

void panel_track(GB *gb) {
  if (!ram(gb, W_IS_FLOOR) || ram(gb, W_MAP_LOADING)) return;
  // a new floor (gate, floor number and layout) forgets the last one's walls
  uint8_t key[20];
  key[0] = ram(gb, W_GATE);
  key[1] = ram(gb, W_FLOOR);
  for (int i = 0; i < 16; i++) key[2 + i] = ram(gb, (uint16_t)(W_SCREEN_LAYOUTS + i));
  key[18] = ram(gb, W_FLOOR_STYLE);
  key[19] = 0;
  if (memcmp(key, seen_key, sizeof key)) {
    memcpy(seen_key, key, sizeof key);
    memset(seen_blocks, 0, sizeof seen_blocks);
  }
  int s = ram(gb, W_SCREEN);
  if (s >= 16) return;
  // a block is floor when the tile at its centre-ish (row 2by+1, column 2bx+1) is $30 or more
  char *b = seen_blocks[s];
  for (int by = 0; by < SCREEN_BH; by++)
    for (int bx = 0; bx < SCREEN_BW; bx++)
      b[by * SCREEN_BW + bx] = ram(gb, (uint16_t)(W_TILES + (2 * by + 1) * 32 + 2 * bx + 1)) >= 0x30 ? '.' : '#';
  b[SCREEN_BW * SCREEN_BH] = 0;
}

// The exits of each room type (8 up, 4 down, 2 left, 1 right), as PanelPresentation.java's EXITS.
static const uint8_t room_exits[16] = {0xf, 0x7, 0xb, 0xd, 0xe, 0x3, 0x5, 0x6, 0x9, 0xa, 0xc, 0x8, 0x4, 0x2, 0x1, 0x0};
static char room_block(int room, int x, int y) {
  int ex = room_exits[room >> 4 & 15];
  bool side = x == 0 || x == SCREEN_BW - 1, end = y == 0 || y == SCREEN_BH - 1;
  if (!side && !end) return '.';
  if (y == 0 && (ex & 8) && (x == 4 || x == 5)) return '.';
  if (y == SCREEN_BH - 1 && (ex & 4) && (x == 4 || x == 5)) return '.';
  if (x == 0 && (ex & 2) && (y == 3 || y == 4)) return '.';
  if (x == SCREEN_BW - 1 && (ex & 1) && (y == 3 || y == 4)) return '.';
  return '#';
}
static void map_marks(GB *gb, Out *o);
void panel_map(GB *gb, PanelMap *m) {
  memset(m, 0, sizeof *m);
  m->on = ram(gb, W_IS_FLOOR) != 0;
  m->gate = ram(gb, W_GATE) + 1, m->floor = ram(gb, W_FLOOR) + 1;
  if (!m->on) return;
  for (int s = 0; s < 16; s++) {
    if (!ram(gb, (uint16_t)(W_VISITED + s))) continue;
    int room = ram(gb, (uint16_t)(W_SCREEN_LAYOUTS + s));
    if (seen_blocks[s][0]) memcpy(m->block[s], seen_blocks[s], SCREEN_BW * SCREEN_BH);
    else if (room >> 4 != 15)
      for (int i = 0; i < SCREEN_BW * SCREEN_BH; i++) m->block[s][i] = room_block(room, i % SCREEN_BW, i / SCREEN_BW);
  }
  // the same marks as build_map's lines, the player last
  char t[1024];
  Out o = {t, sizeof t, 0};
  t[0] = 0;
  map_marks(gb, &o);
  for (char *l = t; *l && m->marks < 16; ) {
    int v[5] = {0};
    char k = l[0];
    sscanf(l + 1, "%d%d%d%d%d", &v[0], &v[1], &v[2], &v[3], &v[4]);
    if (k != 'T' || !v[3])
      m->mark[m->marks].x = v[0], m->mark[m->marks].y = v[1], m->mark[m->marks].way = v[2],
      m->mark[m->marks++].kind = k == 'T' ? (v[2] ? '*' : '!') : k == 'O' ? '?' : k;
    l = strchr(l, '\n');
    if (!l) break;
    l++;
  }
}

// "F on gate floor count style"; "S screen room visited blocks"; "X bx by" (the exit); "T bx by box
// opened contents"; "O bx by" (the floor's special visitor); "Y bx by facing" (you). Blocks are 16 px.
static void map_marks(GB *gb, Out *o);
static void build_map(GB *gb, Out *o) {
  bool on = ram(gb, W_IS_FLOOR) != 0;
  put(o, "F\t%d\t%d\t%d\t%d\t%d\n", on, ram(gb, W_GATE), ram(gb, W_FLOOR) + 1, ram(gb, W_FLOOR_COUNT), ram(gb, W_FLOOR_STYLE));
  if (!on) return;
  for (int s = 0; s < 16; s++)
    put(o, "S\t%d\t%d\t%d\t%s\n", s, ram(gb, (uint16_t)(W_SCREEN_LAYOUTS + s)), ram(gb, (uint16_t)(W_VISITED + s)) != 0,
        seen_blocks[s][0] ? seen_blocks[s] : "");
  map_marks(gb, o);
}
static void map_marks(GB *gb, Out *o) {
  int es = ram(gb, W_EXIT_SCREEN);
  if (es < 16 && ram(gb, (uint16_t)(W_VISITED + es)))
    put(o, "X\t%d\t%d\n", ram16(gb, W_EXIT_X) >> 4, ram16(gb, W_EXIT_Y) >> 4);
  for (int i = 0; i < 8; i++) {
    uint16_t t = (uint16_t)(W_TREASURES + i * 4);
    int flags = ram(gb, t);
    if (flags == 0xff) break;
    int bx = ram(gb, (uint16_t)(t + 2)), by = ram(gb, (uint16_t)(t + 3));
    int screen = (by / SCREEN_BH) * 4 + bx / SCREEN_BW;
    if (screen < 16 && !ram(gb, (uint16_t)(W_VISITED + screen))) continue;
    put(o, "T\t%d\t%d\t%d\t%d\t%d\n", bx, by, (flags & 0x78) != 0, (flags & 0x80) != 0, ram(gb, (uint16_t)(t + 1)));
  }
  int ss = ram(gb, W_SPECIAL_SCREEN);
  if (ss < 16 && ram(gb, (uint16_t)(W_VISITED + ss)))
    put(o, "O\t%d\t%d\n", ram16(gb, W_SPECIAL_X) >> 4, ram16(gb, W_SPECIAL_Y) >> 4);
  int px = gb->mem[H_PLAYER_X] | gb->mem[H_PLAYER_X + 1] << 8, py = gb->mem[H_PLAYER_Y] | gb->mem[H_PLAYER_Y + 1] << 8;
  put(o, "Y\t%d\t%d\t%d\n", px >> 4, py >> 4, gb->mem[H_FACING] & 3);
}

size_t panel_build(GB *gb, int page, int arg, char *out, size_t size) {
  Out o = {out, size, 0};
  if (size) out[0] = 0;
  switch (page) {
  case PANEL_PARTY: build_party(gb, &o); break;
  case PANEL_FARM: build_farm(gb, &o); break;
  case PANEL_LIBRARY: build_library(gb, &o, arg); break;
  case PANEL_BREED: build_breed(gb, &o, arg); break;
  case PANEL_MAP: build_map(gb, &o); break;
  default: break;
  }
  return o.n;
}
