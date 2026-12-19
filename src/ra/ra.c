// RetroAchievements (see ra.h). rc_client asks for web requests through server_call; they queue for
// the web thread, whose answers wait in a second queue until ra_pump gives them back to rc_client on
// the main thread, where the game's memory is read. Badges download on the same thread into ra/
// in the app folder and are decoded on the main thread when first shown.
#include "ra/ra.h"
#include "core/gb.h"
#include "app/png.h"
#include "net/http.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rc_client.h"
#include "rc_consoles.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__ANDROID__)
#include <jni.h>
#endif

#define MEDIA "https://media.retroachievements.org/"

static rc_client_t *client;
static GB *game_gb;
static char app_dir[1100], ini_path[1200], badge_dir[1200];
static char user_agent[256];
static char game_md5[33];
static bool game_wanted;        // a game runs: load its set once logged in
static bool frame_ran;          // ra_frame since the last ra_pump
static uint32_t list_stamp = 1;

// --- the web thread --------------------------------------------------------------------------------

typedef struct Job {
  struct Job *next;
  char *url, *post, *type;
  rc_client_server_callback_t callback;   // NULL: a badge download
  void *data;
  char badge[24];
  HttpResponse res;
  bool done;
} Job;

static SDL_Mutex *lock;
static SDL_Condition *wake;
static Job *todo, *done_jobs;
static SDL_Thread *web;

static void push(Job **list, Job *j) {
  j->next = NULL;
  while (*list) list = &(*list)->next;
  *list = j;
}

static char *dup(const char *s) {
  size_t n = s ? strlen(s) : 0;
  char *o = malloc(n + 1);
  if (o) { if (n) memcpy(o, s, n); o[n] = 0; }
  return o;
}

static bool write_whole(const char *path, const void *data, size_t n) {
  FILE *f = fopen(path, "wb");
  if (!f) return false;
  bool ok = fwrite(data, 1, n, f) == n;
  return fclose(f) == 0 && ok;
}

static uint8_t *read_whole(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *b = size > 0 ? malloc((size_t)size + 1) : NULL;
  if (b && fread(b, 1, (size_t)size, f) != (size_t)size) { free(b); b = NULL; }
  fclose(f);
  if (b) { b[size] = 0; *n = (size_t)size; }
  return b;
}

static int SDLCALL web_thread(void *unused) {
  (void)unused;
  for (;;) {
    SDL_LockMutex(lock);
    while (!todo) SDL_WaitCondition(wake, lock);
    Job *j = todo;
    todo = j->next;
    SDL_UnlockMutex(lock);
    char headers[400];
    snprintf(headers, sizeof headers, "User-Agent: %s\n%s%s%s", user_agent, j->type && j->type[0] ? "Content-Type: " : "",
             j->type && j->type[0] ? j->type : "", j->type && j->type[0] ? "\n" : "");
    bool post = j->post && j->post[0];
    http_request(post ? "POST" : "GET", j->url, headers, post ? (const uint8_t *)j->post : NULL, post ? strlen(j->post) : 0, &j->res);
    SDL_LockMutex(lock);
    push(&done_jobs, j);
    SDL_UnlockMutex(lock);
  }
  return 0;
}

static void queue_job(Job *j) {
  SDL_LockMutex(lock);
  push(&todo, j);
  SDL_SignalCondition(wake);
  SDL_UnlockMutex(lock);
}

static void server_call(const rc_api_request_t *request, rc_client_server_callback_t callback, void *data, rc_client_t *c) {
  (void)c;
  Job *j = calloc(1, sizeof *j);
  if (!j) return;
  j->url = dup(request->url);
  j->post = dup(request->post_data);
  j->type = dup(request->content_type);
  j->callback = callback;
  j->data = data;
  queue_job(j);
}

// --- badges ----------------------------------------------------------------------------------------

#define BADGES 320
typedef enum { BADGE_NONE, BADGE_ASKED, BADGE_READY, BADGE_FAILED } BadgeState;
static struct { char key[24]; BadgeState state; uint8_t *rgb; int w, h; uint32_t stamp; } badges[BADGES];

static void badge_file(const char *key, char *path, size_t size) {
  char name[32];
  snprintf(name, sizeof name, "%s", key);
  for (char *c = name; *c; c++) if (*c == '/') *c = '_';
  snprintf(path, size, "%s%s.png", badge_dir, name);
}

static bool badge_decode(int i) {
  char path[1300];
  badge_file(badges[i].key, path, sizeof path);
  size_t n;
  uint8_t *png = read_whole(path, &n);
  static const uint8_t black[3] = {0, 0, 0};
  uint8_t *rgb = png ? png_read_rgb(png, n, black, &badges[i].w, &badges[i].h) : NULL;
  free(png);
  if (!rgb) return false;
  free(badges[i].rgb);
  badges[i].rgb = rgb;
  badges[i].state = BADGE_READY;
  badges[i].stamp++;
  return true;
}

const uint8_t *ra_badge(const char *key, int *w, int *h, uint32_t *stamp) {
  if (!key || !key[0] || !lock) return NULL;
  int i = 0, free_at = -1;
  for (; i < BADGES; i++) {
    if (!badges[i].key[0]) { if (free_at < 0) free_at = i; continue; }
    if (!strcmp(badges[i].key, key)) break;
  }
  if (i == BADGES) {
    if (free_at < 0) return NULL;
    i = free_at;
    snprintf(badges[i].key, sizeof badges[i].key, "%s", key);
    badges[i].state = BADGE_ASKED;
    if (!badge_decode(i)) {
      Job *j = calloc(1, sizeof *j);
      if (j) {
        char url[160];
        snprintf(url, sizeof url, MEDIA "%s.png", key);
        j->url = dup(url);
        snprintf(j->badge, sizeof j->badge, "%s", key);
        queue_job(j);
      }
    }
  }
  if (badges[i].state != BADGE_READY) return NULL;
  *w = badges[i].w, *h = badges[i].h, *stamp = badges[i].stamp;
  return badges[i].rgb;
}

static void badge_arrived(Job *j) {
  for (int i = 0; i < BADGES; i++) {
    if (strcmp(badges[i].key, j->badge)) continue;
    char path[1300];
    badge_file(j->badge, path, sizeof path);
    bool ok = j->res.status == 200 && j->res.body && write_whole(path, j->res.body, j->res.size) && badge_decode(i);
    if (!ok) badges[i].state = BADGE_FAILED;
    return;
  }
}

static void ach_badge(const rc_client_achievement_t *a, bool locked, char *out, size_t size) {
  snprintf(out, size, "Badge/%s%s", a->badge_name, locked ? "_lock" : "");
}

// --- state for the pages ---------------------------------------------------------------------------

static RaLogin login_state;
static char login_msg[128], game_title[96], game_line[128];

#define TOASTS 16
static RaToast toasts[TOASTS];
static int toast_head, toast_count;

static void toast(RaToastKind kind, const char *title, const char *text, const char *badge, unsigned points) {
  if (toast_count == TOASTS) { toast_head = (toast_head + 1) % TOASTS; toast_count--; }
  RaToast *t = &toasts[(toast_head + toast_count++) % TOASTS];
  t->kind = kind;
  snprintf(t->title, sizeof t->title, "%s", title ? title : "");
  snprintf(t->text, sizeof t->text, "%s", text ? text : "");
  snprintf(t->badge, sizeof t->badge, "%s", badge ? badge : "");
  t->points = points;
}

bool ra_take_toast(RaToast *t) {
  if (!toast_count) return false;
  *t = toasts[toast_head];
  toast_head = (toast_head + 1) % TOASTS;
  toast_count--;
  return true;
}

const char *ra_game_short_title(void);

static void game_summary(bool pop_up) {
  const rc_client_game_t *game = client ? rc_client_get_game_info(client) : NULL;
  if (!game || !game->id) return;
  rc_client_user_game_summary_t s;
  rc_client_get_user_game_summary(client, &s);
  snprintf(game_title, sizeof game_title, "%s", game->title);
  snprintf(game_line, sizeof game_line, "%u of %u unlocked, %u of %u points", s.num_unlocked_achievements, s.num_core_achievements,
           s.points_unlocked, s.points_core);
  if (pop_up) {
    char badge[24], line[64];
    snprintf(badge, sizeof badge, "Images/%s", game->badge_name);
    snprintf(line, sizeof line, "%u of %u unlocked, %u pts", s.num_unlocked_achievements, s.num_core_achievements, s.points_unlocked);
    toast(RA_TOAST_GAME, ra_game_short_title(), line, badge, 0);
  }
  list_stamp++;
}

const char *ra_game_title(void) { return game_title; }
const char *ra_game_short_title(void) { return game_title; }
const char *ra_game_line(void) { return game_line; }
bool ra_game_loaded(void) { return client && rc_client_is_game_loaded(client); }
uint32_t ra_list_stamp(void) { return list_stamp; }

// --- rc_client's callbacks -------------------------------------------------------------------------

// rcheevos' Game Boy Color addresses (rc_consoles' map, the same as RetroArch's cores give):
// $0000-$FFFF as the CPU sees it, but with $D000 fixed to WRAM bank 1, $A000 to cart RAM bank 0 and
// VRAM to bank 0; WRAM banks 2-7 at $10000-$15FFF, cart RAM banks 1-15 at $16000-$33FFF.
// The engine keeps each area's mapped bank in the flat memory and the rest beside it
// (core/gb.h); gb_*_bank finds a bank wherever it is.
static int byte_at(GB *gb, uint32_t a) {
  if (a < 0x8000) {
    size_t o = a < 0x4000 ? a : (size_t)gb->rom_bank * 0x4000 + (a - 0x4000);
    return o < gb->rom_size ? gb->rom[o] : 0;
  }
  if (a < 0xa000) return gb_vram_bank(gb, 0)[a - 0x8000];
  if (a < 0xc000) return gb->eram_size ? gb_eram_bank(gb, 0)[a - 0xa000] : 0;
  if (a < 0xd000) return gb->mem[a];
  if (a < 0xe000) return gb_wram_bank(gb, 1)[a - 0xd000];
  if (a < 0xfe00) return byte_at(gb, a - 0x2000);
  if (a < 0xfea0) return gb->mem[a];
  if (a < 0xff00) return 0;
  if (a < 0x10000) return gb->mem[a];          // IO, high RAM, IE
  if (a < 0x16000) return gb_wram_bank(gb, 2 + (int)((a - 0x10000) / 0x1000))[(a - 0x10000) % 0x1000];
  if (a < 0x34000) {
    uint32_t o = 0x2000 + (a - 0x16000);
    return o < gb->eram_size ? gb_eram_bank(gb, (int)(o / 0x2000))[o % 0x2000] : 0;
  }
  return -1;
}

static uint32_t read_memory(uint32_t address, uint8_t *buffer, uint32_t num_bytes, rc_client_t *c) {
  (void)c;
  if (!game_gb) return 0;
  for (uint32_t i = 0; i < num_bytes; i++) {
    int v = byte_at(game_gb, address + i);
    if (v < 0) return i;
    buffer[i] = (uint8_t)v;
  }
  return num_bytes;
}

static void log_message(const char *message, const rc_client_t *c) {
  (void)c;
  SDL_Log("ra: %s", message);   // SDL_Log: stderr on the PC, logcat on Android
}

static void on_event(const rc_client_event_t *e, rc_client_t *c) {
  (void)c;
  char badge[24] = "";
  switch (e->type) {
  case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
    ach_badge(e->achievement, false, badge, sizeof badge);
    toast(RA_TOAST_UNLOCK, e->achievement->title, e->achievement->description, badge, e->achievement->points);
    SDL_Log("ra: unlocked %u %s", e->achievement->id, e->achievement->title);
    game_summary(false);
    break;
  case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_SHOW:
  case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_UPDATE:
    ach_badge(e->achievement, true, badge, sizeof badge);
    toast(RA_TOAST_PROGRESS, e->achievement->title, e->achievement->measured_progress, badge, 0);
    list_stamp++;
    break;
  case RC_CLIENT_EVENT_GAME_COMPLETED: {
    const rc_client_game_t *game = rc_client_get_game_info(client);
    if (game) snprintf(badge, sizeof badge, "Images/%s", game->badge_name);
    toast(RA_TOAST_MASTERED, game ? game->title : "", "Every achievement unlocked", badge, 0);
    break;
  }
  case RC_CLIENT_EVENT_SERVER_ERROR:
    toast(RA_TOAST_INFO, "RetroAchievements", e->server_error->error_message, NULL, 0);
    break;
  case RC_CLIENT_EVENT_DISCONNECTED:
    toast(RA_TOAST_INFO, "RetroAchievements", "Offline: unlocks are sent when the connection is back", NULL, 0);
    break;
  case RC_CLIENT_EVENT_RECONNECTED:
    toast(RA_TOAST_INFO, "RetroAchievements", "Back online: unlocks sent", NULL, 0);
    break;
  case RC_CLIENT_EVENT_RESET:
    rc_client_reset(client);
    break;
  default:
    break;
  }
}

static void on_game_loaded(int result, const char *error, rc_client_t *c, void *userdata) {
  (void)c, (void)userdata;
  if (result == RC_OK) { game_summary(true); return; }
  game_title[0] = 0;
  if (result == RC_NO_GAME_LOADED) snprintf(game_line, sizeof game_line, "This ROM is not in RetroAchievements' list");
  else snprintf(game_line, sizeof game_line, "%s", error ? error : "The game's achievements could not be loaded");
  SDL_Log("ra: game: %s", game_line);
  list_stamp++;
}

static void load_game(void) {
  if (!client || !game_wanted || login_state != RA_LOGGED_IN || rc_client_is_game_loaded(client)) return;
  if (!game_md5[0]) { snprintf(game_line, sizeof game_line, "Add the ROM again to turn on achievements"); return; }
  snprintf(game_line, sizeof game_line, "Looking up the game...");
  rc_client_begin_load_game(client, game_md5, on_game_loaded, NULL);
}

static void store_login(const char *user, const char *token) {
  char text[400];
  int n = snprintf(text, sizeof text, "user=%s\ntoken=%s\n", user ? user : "", token ? token : "");
  if (!user || !user[0]) { remove(ini_path); return; }
  write_whole(ini_path, text, (size_t)n);
}

static void on_login(int result, const char *error, rc_client_t *c, void *userdata) {
  (void)userdata;
  if (result != RC_OK) {
    login_state = RA_LOGIN_FAILED;
    snprintf(login_msg, sizeof login_msg, "%s", error ? error : "Couldn't log in");
    SDL_Log("ra: login failed: %s", login_msg);
    // a token the server no longer takes is forgotten; an offline start keeps it for next time
    if (result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN) store_login(NULL, NULL);
    return;
  }
  const rc_client_user_t *u = rc_client_get_user_info(c);
  login_state = RA_LOGGED_IN;
  snprintf(login_msg, sizeof login_msg, "%u points (casual)", u ? u->score_softcore : 0);
  if (u) store_login(u->username, u->token);
  SDL_Log("ra: logged in as %s", u ? u->display_name : "?");
  load_game();
}

// --- the app's side --------------------------------------------------------------------------------

// The system for the User-Agent: "Windows 11" (RtlGetVersion, which isn't capped by the manifest
// the way GetVersionEx is; build 22000 and up is 11), "Android 14" (Build.VERSION.RELEASE).
static void system_name(char *out, size_t size) {
#if defined(_WIN32)
  typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOW *);
  OSVERSIONINFOW v;
  memset(&v, 0, sizeof v);
  v.dwOSVersionInfoSize = sizeof v;
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  RtlGetVersionFn get = ntdll ? (RtlGetVersionFn)(void *)GetProcAddress(ntdll, "RtlGetVersion") : NULL;
  if (!get || get(&v) != 0) snprintf(out, size, "Windows");
  else if (v.dwMajorVersion == 10 && v.dwBuildNumber >= 22000) snprintf(out, size, "Windows 11");
  else if (v.dwMajorVersion == 10) snprintf(out, size, "Windows 10");
  else snprintf(out, size, "Windows %lu.%lu", (unsigned long)v.dwMajorVersion, (unsigned long)v.dwMinorVersion);
#elif defined(__ANDROID__)
  snprintf(out, size, "Android");
  JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
  if (!env) return;
  jclass cls = (*env)->FindClass(env, "android/os/Build$VERSION");
  jfieldID f = cls ? (*env)->GetStaticFieldID(env, cls, "RELEASE", "Ljava/lang/String;") : NULL;
  jstring s = f ? (jstring)(*env)->GetStaticObjectField(env, cls, f) : NULL;
  const char *release = s ? (*env)->GetStringUTFChars(env, s, NULL) : NULL;
  if (release && release[0]) snprintf(out, size, "Android %s", release);
  if (release) (*env)->ReleaseStringUTFChars(env, s, release);
  if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
  if (s) (*env)->DeleteLocalRef(env, s);
  if (cls) (*env)->DeleteLocalRef(env, cls);
#else
  snprintf(out, size, "%s", SDL_GetPlatform());
#endif
}

void ra_init(const char *dir, const char *product) {
  if (client) return;
  snprintf(app_dir, sizeof app_dir, "%s", dir);
  snprintf(ini_path, sizeof ini_path, "%sra.ini", dir);
  snprintf(badge_dir, sizeof badge_dir, "%sra/", dir);
  SDL_CreateDirectory(badge_dir);
  lock = SDL_CreateMutex();
  wake = SDL_CreateCondition();
  web = SDL_CreateThread(web_thread, "ra-web", NULL);
  if (web) SDL_DetachThread(web);
  client = rc_client_create(read_memory, server_call);
  rc_client_enable_logging(client, RC_CLIENT_LOG_LEVEL_INFO, log_message);
  rc_client_set_event_handler(client, on_event);
  // RetroAchievements' rules for this app: casual only (nothing turns hardcore back on), and only
  // the game's official set, found by the ROM file's hash.
  rc_client_set_hardcore_enabled(client, 0);
  rc_client_set_unofficial_enabled(client, 0);
  // Every request (login, game data, unlocks, pings, badges) carries this User-Agent:
  // "DWMThor/0.1.0 (Windows 11) rcheevos/12.x", the system read here, once.
  char clause[64] = "", system[64];
  rc_client_get_user_agent_clause(client, clause, sizeof clause);
  system_name(system, sizeof system);
  snprintf(user_agent, sizeof user_agent, "%s (%s)%s%s", product, system, clause[0] ? " " : "", clause);
  SDL_Log("ra: User-Agent: %s", user_agent);
  // the saved login
  size_t n;
  char *ini = (char *)read_whole(ini_path, &n);
  char user[128] = "", token[128] = "";
  for (char *line = ini ? strtok(ini, "\r\n") : NULL; line; line = strtok(NULL, "\r\n")) {
    if (!strncmp(line, "user=", 5)) snprintf(user, sizeof user, "%s", line + 5);
    if (!strncmp(line, "token=", 6)) snprintf(token, sizeof token, "%s", line + 6);
  }
  free(ini);
  if (user[0] && token[0]) {
    login_state = RA_LOGGING_IN;
    snprintf(login_msg, sizeof login_msg, "Logging in...");
    rc_client_begin_login_with_token(client, user, token, on_login, NULL);
  }
}

void ra_pump(void) {
  if (!client) return;
  for (;;) {
    SDL_LockMutex(lock);
    Job *j = done_jobs;
    if (j) done_jobs = j->next;
    SDL_UnlockMutex(lock);
    if (!j) break;
    if (j->callback) {
      rc_api_server_response_t r = {0};
      r.body = j->res.body ? (const char *)j->res.body : "";
      r.body_length = j->res.body ? j->res.size : 0;
      // no answer at all (offline): rc_client tries again later
      r.http_status_code = j->res.status ? j->res.status : RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
      j->callback(&r, j->data);
    } else badge_arrived(j);
    http_response_free(&j->res);
    free(j->url), free(j->post), free(j->type), free(j);
  }
  if (!frame_ran) rc_client_idle(client);
  frame_ran = false;
}

void ra_login(const char *user, const char *password) {
  if (!client) return;
  rc_client_logout(client);
  login_state = RA_LOGGING_IN;
  snprintf(login_msg, sizeof login_msg, "Logging in...");
  rc_client_begin_login_with_password(client, user, password, on_login, NULL);
}

void ra_logout(void) {
  if (!client) return;
  rc_client_logout(client);
  store_login(NULL, NULL);
  login_state = RA_LOGGED_OUT;
  login_msg[0] = game_title[0] = game_line[0] = 0;
  list_stamp++;
}

RaLogin ra_login_state(char *user, size_t user_size, char *msg, size_t msg_size) {
  const rc_client_user_t *u = client && login_state == RA_LOGGED_IN ? rc_client_get_user_info(client) : NULL;
  if (user) snprintf(user, user_size, "%s", u ? u->display_name : "");
  if (msg) snprintf(msg, msg_size, "%s", login_msg);
  return login_state;
}

void ra_game_start(GB *gb, const char *md5) {
  game_gb = gb;
  game_wanted = true;
  snprintf(game_md5, sizeof game_md5, "%s", md5 ? md5 : "");
  game_title[0] = game_line[0] = 0;
  load_game();
}

void ra_game_end(void) {
  if (client) rc_client_unload_game(client);
  game_gb = NULL;
  game_wanted = false;
  game_title[0] = game_line[0] = 0;
  list_stamp++;
}

void ra_frame(void) {
  if (!client || !game_gb) return;
  rc_client_do_frame(client);
  frame_ran = true;
}

void ra_reset(void) {
  if (client && rc_client_is_game_loaded(client)) rc_client_reset(client);
}

// --- the list ----------------------------------------------------------------------------------------

static int entry_order(const void *pa, const void *pb) {
  const RaEntry *a = pa, *b = pb;
  if (a->bucket != b->bucket) return (int)a->bucket - (int)b->bucket;
  if (a->bucket == RA_UNLOCKED && a->unlocked != b->unlocked) return a->unlocked > b->unlocked ? -1 : 1;
  if (a->bucket == RA_PROGRESS && a->percent != b->percent) return a->percent > b->percent ? -1 : 1;
  return 0;
}

int ra_list(RaEntry **out) {
  *out = NULL;
  if (!ra_game_loaded()) return 0;
  rc_client_achievement_list_t *list = rc_client_create_achievement_list(client, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE,
                                                                         RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
  if (!list) return 0;
  // The server's own "Warning: Unknown Emulator" entry (it names clients it does not list, and only
  // keeps their hardcore unlocks out; casual mode is all this app uses) is not an achievement to show.
  enum { WARNING_ID = 101000001 };
  int n = 0;
  for (uint32_t b = 0; b < list->num_buckets; b++) n += (int)list->buckets[b].num_achievements;
  RaEntry *e = n ? calloc((size_t)n, sizeof *e) : NULL;
  int k = 0;
  for (uint32_t b = 0; e && b < list->num_buckets; b++)
    for (uint32_t i = 0; i < list->buckets[b].num_achievements; i++) {
      const rc_client_achievement_t *a = list->buckets[b].achievements[i];
      if (a->id == WARNING_ID) continue;
      RaEntry *o = &e[k++];
      o->id = a->id;
      snprintf(o->title, sizeof o->title, "%s", a->title ? a->title : "");
      snprintf(o->desc, sizeof o->desc, "%s", a->description ? a->description : "");
      snprintf(o->progress, sizeof o->progress, "%s", a->measured_progress);
      o->percent = a->measured_percent;
      o->points = a->points;
      o->unlocked = a->unlocked ? a->unlock_time : 0;
      o->bucket = a->unlocked ? RA_UNLOCKED : (a->measured_percent > 0 || a->measured_progress[0]) && a->measured_percent < 100 && a->measured_percent > 0 ? RA_PROGRESS : RA_LOCKED;
      ach_badge(a, !a->unlocked, o->badge, sizeof o->badge);
    }
  rc_client_destroy_achievement_list(list);
  if (e) qsort(e, (size_t)k, sizeof *e, entry_order);
  *out = e;
  return e ? k : 0;
}

#include "rhash/md5.h"

void ra_md5_hex(const uint8_t *data, size_t size, char out[33]) {
  md5_state_t s;
  md5_byte_t d[16];
  md5_init(&s);
  md5_append(&s, data, (int)size);
  md5_finish(&s, d);
  for (int i = 0; i < 16; i++) snprintf(out + i * 2, 3, "%02x", d[i]);
}

void ra_test_toast(const char *title, const char *text, const char *badge, unsigned points) {
  toast(RA_TOAST_UNLOCK, title, text, badge, points);
}
