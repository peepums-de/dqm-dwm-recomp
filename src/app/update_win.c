// The Windows version's updates (12-24). See update.h.
//
// Everything happens in the program's own folder, in a folder of ours in it, "dwm-update":
//   dwm-update.txt   how far the update is (the journal)
//   download.zip     the release's zip, checked against the size and SHA-256 GitHub gives for it
//   new\             the new version, unpacked
//   old\             a copy of the version that runs
// 1. The running version makes all that ready. The new one starts once, unseen, to show that it can (--update-check).
//    So far nothing in the program's folder has changed.
// 2. The new version is started from new\ (--update-finish), waits until the running one has saved and closed, and puts
//    its files in place, each by one rename over the old one: there is a whole program there at every moment.
// 3. It starts the program in its place. When that has drawn its first picture it says so in the journal and deletes
//    dwm-update; if it closes before that, the files from old\ come back the same way and the old version starts.
// A power cut at any point: the next start reads the journal and goes on or goes back (update_first).
// Only files with the names a release has are ever written or deleted (name_ours).
#ifdef _WIN32
#include "app/update.h"
#include "app/archive.h"
#include <SDL3/SDL.h>
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wctype.h>

#define REPO "peepums-de/dqm-dwm-recomp"
#define LATEST "https://api.github.com/repos/" REPO "/releases/latest"
#define EXE_NAME "DQM-DWM Recomp.exe"
#define ZIP_TOP "DQM-DWM Recomp/"
#define JOURNAL_HEAD "DQM-DWM Recomp: an update. This folder goes away by itself."
#define README_HEAD "DQM-DWM Recomp for Windows"
enum { EVERY_S = 6 * 60 * 60, FILES = 40, PATHS = 1024, CHECK_OK = 77, ZIP_MOST = 100 << 20, TRY_MS = 60000 };

// --- tests ---------------------------------------------------------------------------------------------------
// Only in a build with -DDWM_UPDATE_TEST=ON (tools/check_update.py), never in a release: DWM_UPDATE_SERVER=
// http://127.0.0.1:PORT stands in for GitHub, DWM_UPDATE_FAULT makes something go wrong.
#ifdef DWM_UPDATE_TEST
bool update_tests(void) { return true; }
static const char *fault(const char *what) {            // (a list with commas; what follows the name)
  size_t n = strlen(what);
  for (const char *f = getenv("DWM_UPDATE_FAULT"); f; f = strchr(f, ',') ? strchr(f, ',') + 1 : NULL)
    if (!strncmp(f, what, n) && (!f[n] || f[n] == ':' || f[n] == ',')) return f + n;
  return NULL;
}
static void step(const char *name) {
  char k[64];
  snprintf(k, sizeof k, "kill-%s", name);
  if (fault(k)) TerminateProcess(GetCurrentProcess(), 99);
}
static bool disk_full(uint64_t written) {
  const char *f = fault("full");
  return f && written >= strtoull(f + 1, NULL, 10);
}
#else
bool update_tests(void) { return false; }
#define step(name) ((void)0)
#define disk_full(written) (false)
#endif

// --- names and paths ---------------------------------------------------------------------------------------------

static wchar_t exe_path[PATHS], home[PATHS], box[PATHS];      // this program; the program's folder; its dwm-update
static bool paths_ok;

static void widen(const char *s, wchar_t *out, int n) { if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, out, n)) out[0] = 0; }
static void join(wchar_t out[PATHS], const wchar_t *dir, const char *name) {
  wchar_t w[128];
  widen(name, w, 128);
  for (wchar_t *p = w; *p; p++) if (*p == '/') *p = '\\';
  _snwprintf(out, PATHS, L"%ls\\%ls", dir, w);
  out[PATHS - 1] = 0;
}
static void parent(wchar_t *p) {
  wchar_t *b = wcsrchr(p, '\\');
  if (b) *b = 0;
}
static const wchar_t *last(const wchar_t *p) {
  const wchar_t *b = wcsrchr(p, '\\');
  return b ? b + 1 : p;
}
static bool is_dir(const wchar_t *p) {      // (a link to a folder is not one)
  DWORD a = GetFileAttributesW(p);
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}
static bool is_file(const wchar_t *p) {
  DWORD a = GetFileAttributesW(p);
  return a != INVALID_FILE_ATTRIBUTES && !(a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

// The names a release may have, and no others: the program, README.txt, LICENSE.txt, licences/NAME.txt
static bool name_ours(const char *n) {
  if (!strcmp(n, EXE_NAME) || !strcmp(n, "README.txt") || !strcmp(n, "LICENSE.txt")) return true;
  if (strncmp(n, "licences/", 9)) return false;
  n += 9;
  size_t l = strlen(n);
  if (l < 5 || l > 40 || strcmp(n + l - 4, ".txt")) return false;
  for (size_t i = 0; i < l - 4; i++)
    if (!(n[i] >= 'a' && n[i] <= 'z') && !(n[i] >= 'A' && n[i] <= 'Z') && !(n[i] >= '0' && n[i] <= '9') && n[i] != '-' && n[i] != '_') return false;
  static const char *const devices[] = {"con", "prn", "aux", "nul"};
  for (int i = 0; i < 4; i++) if (l == 7 && !_strnicmp(n, devices[i], 3)) return false;
  return !(l == 8 && (!_strnicmp(n, "com", 3) || !_strnicmp(n, "lpt", 3)));
}

static uint64_t path_key(const wchar_t *p) {
  uint64_t k = 0xcbf29ce484222325ull;
  for (; *p; p++) k = (k ^ (uint16_t)towlower(*p)) * 0x100000001b3ull;
  return k;
}
static void object_name(char out[64], const char *kind, int i) { snprintf(out, 64, "Global\\DWM-Thor-%s-%016llx-%d", kind, (unsigned long long)path_key(home), i); }

static bool object_there(const char *name) {           // (another user's can't be opened: it is there all the same)
  HANDLE h = OpenMutexA(SYNCHRONIZE, FALSE, name);
  bool there = h || GetLastError() == ERROR_ACCESS_DENIED;
  if (h) CloseHandle(h);
  return there;
}

// Every copy that runs from this folder holds one of eight named slots; Windows lets go of it when it ends.
enum { SLOTS = 8 };
static int my_slot = -1;
static void slot_take(void) {
  for (int i = 0; i < SLOTS && my_slot < 0; i++) {
    char n[64];
    object_name(n, "copy", i);
    HANDLE h = CreateMutexA(NULL, FALSE, n);
    if (h && GetLastError() == ERROR_ALREADY_EXISTS) CloseHandle(h);
    else if (h) my_slot = i;                // (held until the end)
  }
}
static bool other_copy(void) {
  for (int i = 0; i < SLOTS; i++) {
    char n[64];
    object_name(n, "copy", i);
    if (i != my_slot && object_there(n)) return true;
  }
  return false;
}
static bool finish_running(void) {
  char n[64];
  object_name(n, "update", 0);
  return object_there(n);
}

// --- files -----------------------------------------------------------------------------------------------------

static bool write_all(HANDLE f, const void *data, size_t n) {
  static uint64_t written;
  const uint8_t *p = data;
  (void)written;
  while (n) {
    DWORD k = n > 1 << 20 ? 1 << 20 : (DWORD)n, w = 0;
    if (disk_full(written)) { SetLastError(ERROR_DISK_FULL); return false; }
    if (!WriteFile(f, p, k, &w, NULL)) return false;
    if (!w) { SetLastError(ERROR_DISK_FULL); return false; }
    p += w, n -= w, written += w;
  }
  return true;
}
static bool write_file(const wchar_t *path, const void *data, size_t n) {
  HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  if (f == INVALID_HANDLE_VALUE) return false;
  bool ok = write_all(f, data, n) && FlushFileBuffers(f);
  DWORD e = GetLastError();
  ok = CloseHandle(f) && ok;
  if (!ok) SetLastError(e);
  return ok;
}
static uint8_t *load(const wchar_t *path, size_t most, size_t *size) {
  HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
  if (f == INVALID_HANDLE_VALUE) return NULL;
  LARGE_INTEGER n;
  uint8_t *b = NULL;
  size_t at = 0;
  if (GetFileSizeEx(f, &n) && n.QuadPart >= 0 && (uint64_t)n.QuadPart <= most && (b = malloc((size_t)n.QuadPart + 1))) {
    while (at < (size_t)n.QuadPart) {
      DWORD got = 0;
      size_t left = (size_t)n.QuadPart - at;
      if (!ReadFile(f, b + at, left > 1 << 20 ? 1 << 20 : (DWORD)left, &got, NULL) || !got) break;
      at += got;
    }
    if (at != (size_t)n.QuadPart) free(b), b = NULL;
    else b[at] = 0;
  }
  CloseHandle(f);
  if (size) *size = at;
  return b;
}
static bool same_file(const wchar_t *a, const wchar_t *b) {
  size_t n, m;
  uint8_t *x = load(a, 512 << 20, &n), *y = load(b, 512 << 20, &m);
  bool same = x && y && n == m && !memcmp(x, y, n);
  free(x), free(y);
  return same;
}
// The mark a browser gives a download, so Windows treats the new program as one that came from the internet
static void mark_download(const wchar_t *path) {
  static const char mark[] = "[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=" UPDATE_PAGE_URL "\r\n";
  wchar_t s[PATHS + 32];
  DWORD w;
  _snwprintf(s, PATHS + 32, L"%ls:Zone.Identifier", path);
  HANDLE f = CreateFileW(s, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
  if (f == INVALID_HANDLE_VALUE) return;                 // (FAT has no such marks)
  WriteFile(f, mark, sizeof mark - 1, &w, NULL);
  CloseHandle(f);
}
// A copy of `from`, whole and on the disk
static bool held(DWORD e) { return e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED || e == ERROR_USER_MAPPED_FILE || e == ERROR_LOCK_VIOLATION; }
static bool copy_once(const wchar_t *from, const wchar_t *to) {
  SetFileAttributesW(to, FILE_ATTRIBUTE_NORMAL);
  if (!CopyFileW(from, to, FALSE)) return false;
  SetFileAttributesW(to, FILE_ATTRIBUTE_NORMAL);
  HANDLE f = CreateFileW(to, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
  if (f == INVALID_HANDLE_VALUE) return false;
  bool ok = FlushFileBuffers(f);
  CloseHandle(f);
  if (ok && !same_file(from, to)) { SetLastError(ERROR_SHARING_VIOLATION); return false; }
  return ok;
}
static bool copy_whole(const wchar_t *from, const wchar_t *to) {
  if (disk_full(UINT64_MAX)) { SetLastError(ERROR_DISK_FULL); return false; }
  for (int i = 0; !copy_once(from, to); i++) {
    if (i == 50 || !held(GetLastError())) return false;
    Sleep(100);
  }
  return true;
}
// `from` in the place of `to`, by one rename: `to` is the old file or the new one, whole, at every moment. What has just
// closed may still be held for a moment (by Windows, by a virus scanner)
static bool put_file(const wchar_t *from, const wchar_t *to) {
  wchar_t tmp[PATHS];
  join(tmp, box, "put.tmp");
  if (!copy_whole(from, tmp)) return false;
  for (int i = 0; i < 100; i++) {
    if (MoveFileExW(tmp, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    if (!held(GetLastError())) return false;
    Sleep(100);
  }
  return false;
}

// --- the journal ---------------------------------------------------------------------------------------------------

enum { J_NONE, J_STAGING, J_READY, J_SWAPPING, J_TRYING, J_GOOD, J_BACK, J_CLEAN, J_STATES };
static const char *const j_names[J_STATES] = {"none", "staging", "ready", "swapping", "trying", "good", "back", "clean"};
typedef struct {
  int state, tries, files;
  char before[24], after[24];                      // the two versions
  char exe[512];                                   // the program's name in its folder (the player may have changed it)
  struct { char name[64]; bool had; } file[FILES]; // the texts beside it, and whether there was one of that name
} Journal;
static Journal jour;

static bool journal_put(int state, int tries) {
  static char t[8192];
  wchar_t p[PATHS], tmp[PATHS];
  int n = snprintf(t, sizeof t, JOURNAL_HEAD "\r\nstate=%s\r\ntries=%d\r\nbefore=%s\r\nafter=%s\r\nexe=%s\r\n", j_names[state], jour.tries, jour.before, jour.after, jour.exe);
  for (int i = 0; i < jour.files; i++) n += snprintf(t + n, sizeof t - (size_t)n, "file=%d,%s\r\n", jour.file[i].had, jour.file[i].name);
  n += snprintf(t + n, sizeof t - (size_t)n, "end\r\n");
  join(p, box, "dwm-update.txt"), join(tmp, box, "journal.tmp");
  while (!write_file(tmp, t, (size_t)n) || !MoveFileExW(tmp, p, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    if (!--tries || !held(GetLastError())) return false;
    Sleep(50);                                    // (somebody reads it: a moment)
  }
  jour.state = state;
  return true;
}
static bool journal_write(int state) { return journal_put(state, 40); }
// false: no journal of ours there
static bool journal_read(void) {
  wchar_t p[PATHS];
  memset(&jour, 0, sizeof jour);
  if (!is_dir(box)) return false;
  join(p, box, "dwm-update.txt");
  char *t = is_file(p) ? (char *)load(p, 8192, NULL) : NULL;
  if (!t || strncmp(t, JOURNAL_HEAD, strlen(JOURNAL_HEAD))) { free(t); return false; }
  bool end = false;
  for (char *l = strtok(t, "\r\n"); l; l = strtok(NULL, "\r\n")) {
    if (!strncmp(l, "state=", 6)) { for (int i = 0; i < J_STATES; i++) if (!strcmp(l + 6, j_names[i])) jour.state = i; }
    else if (!strncmp(l, "tries=", 6)) jour.tries = atoi(l + 6);
    else if (!strncmp(l, "before=", 7)) snprintf(jour.before, sizeof jour.before, "%s", l + 7);
    else if (!strncmp(l, "after=", 6)) snprintf(jour.after, sizeof jour.after, "%s", l + 6);
    else if (!strncmp(l, "exe=", 4)) snprintf(jour.exe, sizeof jour.exe, "%s", l + 4);
    else if (!strncmp(l, "file=", 5) && strlen(l) > 7 && jour.files < FILES && name_ours(l + 7) && strcmp(l + 7, EXE_NAME)) {
      jour.file[jour.files].had = l[5] == '1';
      snprintf(jour.file[jour.files++].name, sizeof jour.file[0].name, "%s", l + 7);
    }
    else if (!strcmp(l, "end")) end = true;
  }
  free(t);
  // (the name of a file in the folder, not a way out of it)
  if (!end || !jour.exe[0] || strpbrk(jour.exe, "\\/:*?\"<>|") || !strcmp(jour.exe, "..")) jour.state = J_CLEAN;
  return true;
}
static void journal_exe(wchar_t out[PATHS]) {
  wchar_t w[512];
  widen(jour.exe, w, 512);
  _snwprintf(out, PATHS, L"%ls\\%ls", home, w);
  out[PATHS - 1] = 0;
}

// dwm-update goes: the files of ours in it, then its folders where nothing else is in them. The journal is the last.
static bool clean_folder(const wchar_t *dir, const char *under) {
  wchar_t all[PATHS], p[PATHS];
  WIN32_FIND_DATAW d;
  bool ok = true;
  if (!is_dir(dir)) return true;
  join(all, dir, "*");
  HANDLE h = FindFirstFileW(all, &d);
  if (h == INVALID_HANDLE_VALUE) return false;
  do {
    char n[300], full[340];
    if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    if (!WideCharToMultiByte(CP_UTF8, 0, d.cFileName, -1, n, sizeof n, NULL, NULL)) continue;
    snprintf(full, sizeof full, "%s%s", under, n);
    if (!name_ours(full)) continue;
    join(p, dir, n);
    SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL);
    ok = DeleteFileW(p) && ok;
  } while (FindNextFileW(h, &d));
  FindClose(h);
  if (!under[0]) {
    join(p, dir, "licences");
    ok = clean_folder(p, "licences/") && ok;
  }
  RemoveDirectoryW(dir);
  return ok;
}
static bool clean(void) {
  static const char *const loose[] = {"download.zip", "put.tmp", "journal.tmp", "dwm-update.txt"};
  wchar_t p[PATHS];
  bool ok = true;
  if (!is_dir(box)) return true;
  join(p, box, "new"), ok = clean_folder(p, "") && ok;
  join(p, box, "old"), ok = clean_folder(p, "") && ok;
  for (int i = 0; i < 4; i++) {
    if (i == 3 && !ok) return false;                      // (the next start tries again)
    join(p, box, loose[i]);
    if (is_file(p)) ok = DeleteFileW(p) && ok;
  }
  RemoveDirectoryW(box);
  return ok;
}
// dwm-update with no journal in it, or half of the first one: a power cut in the first moment. True: it is out of the way.
static bool leftover_gone(void) {
  wchar_t p[PATHS];
  if (GetFileAttributesW(box) == INVALID_FILE_ATTRIBUTES) return true;
  if (!is_dir(box)) return false;
  join(p, box, "journal.tmp");
  if (is_file(p)) DeleteFileW(p);
  return RemoveDirectoryW(box) != 0;             // (only where nothing else is in it)
}
// what the update's own program still holds is free a moment after it has ended
static SDL_AtomicInt cleaning, clean_stop;
static int SDLCALL clean_later(void *user) {
  (void)user;
  for (int i = 0; i < 300 && !SDL_GetAtomicInt(&clean_stop) && (finish_running() || !clean()); i++) SDL_Delay(200);
  SDL_SetAtomicInt(&cleaning, 0);
  return 0;
}
static void clean_start(void) {
  SDL_SetAtomicInt(&cleaning, 1);
  SDL_Thread *t = SDL_CreateThread(clean_later, "update-clean", NULL);
  if (t) SDL_DetachThread(t);
  else SDL_SetAtomicInt(&cleaning, 0);
}
static void clean_soon(void) {
  journal_write(J_CLEAN);
  clean_start();
}

// --- putting the files in place, and back -------------------------------------------------------------------------------

static bool texts_put(void) {
  wchar_t from[PATHS], to[PATHS], sub[PATHS], in[PATHS];
  join(sub, home, "licences"), join(in, box, "new");
  for (int i = 0; i < jour.files; i++) {
    join(from, in, jour.file[i].name), join(to, home, jour.file[i].name);
    if (!strncmp(jour.file[i].name, "licences/", 9) && !is_dir(sub) && !CreateDirectoryW(sub, NULL)) return false;
    if (!put_file(from, to)) return false;
    if (i == 0) step("text");
  }
  return true;
}
// the texts as they were: the old ones, and none where there was none
static bool texts_back(void) {
  wchar_t from[PATHS], to[PATHS], in[PATHS], fresh[PATHS];
  bool ok = true;
#ifdef DWM_UPDATE_TEST
  if (fault("texts-stay")) return false;
#endif
  join(in, box, "old"), join(fresh, box, "new");
  for (int i = 0; i < jour.files; i++) {
    join(from, in, jour.file[i].name), join(to, home, jour.file[i].name);
    if (jour.file[i].had) { if (is_file(from) && !same_file(from, to)) ok = put_file(from, to) && ok; }
    else {
      join(from, fresh, jour.file[i].name);
      if (is_file(to) && same_file(from, to)) ok = DeleteFileW(to) && ok;       // (only what the update put there)
    }
  }
  return ok;
}
// The program that was, and its texts. True: it is there. A text somebody holds stays for the next start (the journal says "back")
static bool all_back(void) {
  wchar_t from[PATHS], to[PATHS], in[PATHS];
  journal_write(J_BACK);
  step("back");
  join(in, box, "old"), join(from, in, EXE_NAME), journal_exe(to);
  if (!is_file(from)) return false;
  if (!same_file(from, to) && !put_file(from, to)) return false;
  step("back-exe");
  if (texts_back()) journal_write(J_CLEAN);
  return true;
}

// --- starting programs -----------------------------------------------------------------------------------------------------

// What the player started the program with, for its next start: without the program, the updater's own part (always the
// last) and what is for one start only (a save to take over, a state to open, a sign-in)
static const wchar_t *argument(const wchar_t *c, wchar_t *plain, size_t size) {      // one, as Windows' C library splits them
  size_t n = 0;
  for (bool q = false; *c && (q || (*c != ' ' && *c != '\t'));) {
    int b = 0;
    while (*c == '\\') b++, c++;
    if (*c == '"') {
      for (int i = 0; i < b / 2; i++) if (n + 1 < size) plain[n++] = '\\';
      if (b % 2 == 0) q = !q;
      else if (n + 1 < size) plain[n++] = '"';
      c++;
      continue;
    }
    for (int i = 0; i < b; i++) if (n + 1 < size) plain[n++] = '\\';
    if (*c && (q || (*c != ' ' && *c != '\t'))) { if (n + 1 < size) plain[n++] = *c; c++; }
  }
  plain[n] = 0;
  return c;
}
static const wchar_t *own_arguments(void) {
  static const struct { const wchar_t *name; int more; } once[] = {{L"--import-sav", 1}, {L"--state", 1}, {L"--ra-login", 2}};
  static wchar_t out[8192], word[2048];
  const wchar_t *c = argument(GetCommandLineW(), word, 2048);
  size_t n = 0;
  for (int skip = 0;;) {
    const wchar_t *from = c;
    while (*c == ' ' || *c == '\t') c++;
    if (!*c) break;
    c = argument(c, word, 2048);
    if (!wcsncmp(word, L"--update-", 9)) break;
    if (skip) { skip--; continue; }
    for (int i = 0; i < 3; i++) if (!wcscmp(word, once[i].name)) skip = once[i].more + 1;
    if (skip) { skip--; continue; }
    size_t k = (size_t)(c - from);
    if (n + k >= 8000) break;
    wmemcpy(out + n, from, k), n += k;
  }
  out[n] = 0;
  return out;
}
static HANDLE run(const wchar_t *exe, const wchar_t *before, const wchar_t *ours) {
  static wchar_t line[PATHS + 8192 + 128];
  STARTUPINFOW si = {.cb = sizeof si};
  PROCESS_INFORMATION pi;
  _snwprintf(line, sizeof line / sizeof *line - 1, L"\"%ls\"%ls%ls", exe, before, ours);
  if (!CreateProcessW(exe, line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return NULL;
  CloseHandle(pi.hThread);
  AllowSetForegroundWindow(pi.dwProcessId);
  return pi.hProcess;
}
static bool run_program(const wchar_t *ours) {
  wchar_t p[PATHS];
  journal_exe(p);
  HANDLE h = run(p, own_arguments(), ours);
  if (h) CloseHandle(h);
  return h != NULL;
}

// --update-check VERSION: can this version run here? A window nobody sees, and a picture in it.
static int check_run(const char *version) {
  if (strcmp(version, DWM_VERSION)) return 3;
#ifdef DWM_UPDATE_TEST
  if (fault("check-fails") && !strcmp(DWM_VERSION, "0.2.2")) return 4;
  if (fault("check-hangs") && !strcmp(DWM_VERSION, "0.2.2")) Sleep(INFINITE);
#endif
  SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) return 5;
  SDL_Window *w = SDL_CreateWindow("Dragon Warrior Monsters", 320, 288, SDL_WINDOW_HIDDEN);
  SDL_Renderer *r = w ? SDL_CreateRenderer(w, "opengl") : NULL;
  if (w && !r) r = SDL_CreateRenderer(w, NULL);
  bool ok = r && SDL_RenderClear(r) && SDL_RenderPresent(r);
  if (r) SDL_DestroyRenderer(r);
  if (w) SDL_DestroyWindow(w);
  SDL_Quit();
  return ok ? CHECK_OK : 6;
}

// --update-finish PID (from new\) and --update-back PID (from old\): the program with that number closes first
static int finish_run(unsigned long pid, bool back) {
  char n[64];
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  if (_wcsicmp(last(home), back ? L"old" : L"new")) return 1;
  parent(home);
  if (_wcsicmp(last(home), L"dwm-update")) return 1;
  parent(home);
  join(box, home, "dwm-update");
  bool read = false;
  for (int i = 0; i < 20 && !(read = journal_read()); i++) Sleep(50);
  if (!read || (back ? jour.state != J_BACK && jour.state != J_TRYING : jour.state != J_READY)) return 1;
  object_name(n, "update", 0);
  if (!CreateMutexA(NULL, FALSE, n) || GetLastError() == ERROR_ALREADY_EXISTS) return 1;
  step(back ? "back-wait" : "wait");
  HANDLE h = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : NULL;
  if (h && WaitForSingleObject(h, 180000) != WAIT_OBJECT_0) return 1;      // (it didn't close: nothing has changed)
  if (h) CloseHandle(h);
  if (back) {
    bool ok = all_back();
    run_program(ok ? L" --update-said back" : L" --update-said stuck");
    return 0;
  }
  if (!journal_write(J_SWAPPING)) { run_program(L" --update-said swap"); return 0; }
  step("swapping");
  wchar_t to[PATHS];
  journal_exe(to);
  bool ok = texts_put();
  step("texts");
#ifdef DWM_UPDATE_TEST
  if (fault("swap-fails")) ok = false;
#endif
  ok = ok && put_file(exe_path, to);
  step("exe");
  if (ok) jour.tries = 1, ok = journal_write(J_TRYING);
  if (!ok) {
    bool was = all_back();
    run_program(was ? L" --update-said swap" : L" --update-said stuck");
    return 0;
  }
  step("trying");
  HANDLE game = run(to, own_arguments(), L" --update-new");
#ifdef DWM_UPDATE_TEST
  if (game && fault("blocked-late")) TerminateProcess(game, 1), CloseHandle(game), game = NULL, Sleep(300);
#endif
  // until its first picture; a program that waits for something is left alone
  for (bool open = game != NULL; open;) {
    open = WaitForSingleObject(game, 200) == WAIT_TIMEOUT;
    if (journal_read() && jour.state != J_TRYING) return 0;      // it works
  }
  if (game) CloseHandle(game);
  bool there = false;
  for (int i = 0; i < 20 && !(there = journal_read()); i++) Sleep(50);
  if (!there || jour.state != J_TRYING) return 0;
  bool was = all_back();
  run_program(was ? L" --update-said start" : L" --update-said stuck");
  return 0;
}

// --- at every start -----------------------------------------------------------------------------------------------------------

static char said[400];
static bool said_bad, trying;

const char *update_said(bool *bad) { *bad = said_bad; return said; }

static void say_from(const char *what) {
  said_bad = true;
  if (!strcmp(what, "start") || !strcmp(what, "back"))
    snprintf(said, sizeof said, "The new version didn't start on this PC, so version %s is back. Your saves are as they were.", DWM_VERSION);
  else if (!strcmp(what, "swap"))
    snprintf(said, sizeof said, "The update couldn't be put in place, so version %s stays. Is another copy of the game open, or may this folder not be changed?", DWM_VERSION);
  else snprintf(said, sizeof said, "The update didn't finish. The files of the version before are in the folder dwm-update, old, beside the game.");
}

static bool new_said;
bool update_first(int *count, char **argv, int *code) {
  int argc = *count;
  DWORD n = GetModuleFileNameW(NULL, exe_path, PATHS);
  bool known = n && n < PATHS;
  if (!known) exe_path[0] = 0;
  wcscpy(home, exe_path);
  parent(home);
  paths_ok = known && wcslen(home) < 165;        // (room for our own names within what Windows' file calls take)
  for (int i = 1; i < argc; i++) {
    const char *v = i + 1 < argc ? argv[i + 1] : "";
    if (!strcmp(argv[i], "--update-check")) { SetErrorMode(0x8003); *code = check_run(v); return true; }
    if (!strcmp(argv[i], "--update-finish")) { *code = finish_run(strtoul(v, NULL, 10), false); return true; }
    if (!strcmp(argv[i], "--update-back")) { *code = finish_run(strtoul(v, NULL, 10), true); return true; }
    if (!strcmp(argv[i], "--update-new")) new_said = true;
    if (!strcmp(argv[i], "--update-said")) say_from(v);
    if (!strncmp(argv[i], "--update-", 9)) { *count = i; break; }      // (always the last)
  }
  if (!paths_ok) return false;
  join(box, home, "dwm-update");
  if (finish_running() && !new_said && !said[0]) {
    // opened by hand while the files are being changed: it opens by itself in a moment
    for (int i = 0; i < 50 && finish_running(); i++) Sleep(100);
    if (finish_running()) { *code = 0; return true; }
  }
  slot_take();
  if (!journal_read()) return false;
  bool after = !strcmp(jour.after, DWM_VERSION), before = !strcmp(jour.before, DWM_VERSION);
  step("start");
  if (new_said && after && jour.state == J_TRYING) { trying = true; return false; }
  if (other_copy()) return false;                          // (another copy's update: that one looks after it)
  // a power cut, or a program ended from outside
  if (after && jour.state == J_SWAPPING) { jour.tries = 2, trying = journal_write(J_TRYING); return false; }
  if (after && !said[0] && (jour.state == J_BACK || (jour.state == J_TRYING && jour.tries >= 2))) {
    // it was tried and never drew a picture: the old version, which puts itself back
    wchar_t old[PATHS], in[PATHS], ours[64];
    join(in, box, "old"), join(old, in, EXE_NAME);
    _snwprintf(ours, 64, L" --update-back %lu", GetCurrentProcessId());
    HANDLE h = is_file(old) ? run(old, own_arguments(), ours) : NULL;
    if (h) { CloseHandle(h); *code = 0; return true; }
    trying = true;
    return false;
  }
  if (after && (jour.state == J_TRYING || jour.state == J_BACK)) { jour.tries = 2, journal_write(J_TRYING), trying = true; return false; }
  if (before && (jour.state == J_SWAPPING || jour.state == J_TRYING || jour.state == J_BACK) && !texts_back()) return false;
  clean_soon();
  return false;
}

void update_works(void) {
  static Uint64 next;
  if (!trying || SDL_GetTicks() < next) return;
  next = SDL_GetTicks() + 1000;                   // (not written: once more in a second, for as long as it takes)
  step("works");
#ifdef DWM_UPDATE_TEST
  static int times;
  if (fault("works-late") && times++ < 2) return;
#endif
  if (!journal_read() || !journal_put(J_GOOD, 1)) return;
  trying = false;
  step("good");
  snprintf(said, sizeof said, "Updated to version %s", DWM_VERSION);
  said_bad = false;
  clean_start();
}

// --- GitHub's answer ---------------------------------------------------------------------------------------------------------------
// Just enough JSON: the text ends with a 0, and anything that isn't as it should be gives NULL.

static const char *j_ws(const char *p) { while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++; return p; }
static const char *j_skip(const char *p, int deep) {
  p = j_ws(p);
  if (*p == '"') {
    for (p++; *p && *p != '"'; p++) if (*p == '\\' && !*++p) return NULL;
    return *p ? p + 1 : NULL;
  }
  if (*p == '{' || *p == '[') {
    char end = *p == '{' ? '}' : ']';
    if (deep > 40) return NULL;
    p = j_ws(p + 1);
    if (*p == end) return p + 1;
    for (;;) {
      if (end == '}') {
        if (*p != '"' || !(p = j_skip(p, deep + 1)) || *(p = j_ws(p)) != ':') return NULL;
        p++;
      }
      if (!(p = j_skip(p, deep + 1))) return NULL;
      p = j_ws(p);
      if (*p == end) return p + 1;
      if (*p != ',') return NULL;
      p = j_ws(p + 1);
    }
  }
  const char *s = p;
  while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || *p == '-' || *p == '+' || *p == '.' || *p == 'E') p++;
  return p > s ? p : NULL;
}
static const char *j_get(const char *o, const char *key) {      // (an object already found whole)
  size_t n = strlen(key);
  if (!o || *(o = j_ws(o)) != '{') return NULL;
  for (o = j_ws(o + 1); *o == '"';) {
    bool it = !strncmp(o + 1, key, n) && o[n + 1] == '"';
    o = j_ws(j_skip(o, 0)) + 1;
    if (it) return j_ws(o);
    o = j_ws(j_skip(o, 0));
    if (*o == ',') o = j_ws(o + 1);
  }
  return NULL;
}
static int hex4(const char *p) {
  int v = 0;
  for (int i = 0; i < 4; i++) {
    int c = p[i], d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
    if (d < 0) return -1;
    v = v << 4 | d;
  }
  return v;
}
// a string's letters as the menus' font has them: ASCII, with plain marks for the usual others
static bool j_text(const char *p, char *out, size_t size) {
  size_t n = 0;
  out[0] = 0;
  if (!p || *p != '"') return false;
  for (p++; *p && *p != '"';) {
    int c = (uint8_t)*p++;
    if (c == '\\') {
      c = (uint8_t)*p++;
      if (c == 'n') c = '\n';
      else if (c == 'r' || c == 'b' || c == 'f') continue;
      else if (c == 't') c = ' ';
      else if (c == 'u') { if ((c = hex4(p)) < 0) return false; p += 4; }
    } else if (c >= 0xc0) {
      int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
      c &= 0x3f >> more;
      while (more-- && ((uint8_t)*p & 0xc0) == 0x80) c = c << 6 | (*p++ & 0x3f);
    }
    if (c == 0x2022 || c == 0x2013 || c == 0x2014) c = '-';
    else if (c == 0x2018 || c == 0x2019) c = '\'';
    else if (c == 0x201c || c == 0x201d) c = '"';
    else if (c == 0xa0) c = ' ';
    else if (c > 126 || (c < 32 && c != '\n')) continue;
    if (n + 1 < size) out[n++] = (char)c;
  }
  out[n] = 0;
  return true;
}

static void version_parts(const char *v, int p[3]) {
  p[0] = p[1] = p[2] = 0;
  if (*v == 'v' || *v == 'V') v++;
  for (int i = 0; i < 3; i++) {
    while (*v >= '0' && *v <= '9' && p[i] < 100000000) p[i] = p[i] * 10 + (*v++ - '0');
    while (*v && *v != '.') v++;
    if (*v) v++;
  }
}
static int version_compare(const char *a, const char *b) {
  int x[3], y[3];
  version_parts(a, x), version_parts(b, y);
  for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
  return 0;
}
static bool tag_right(const char *t) {       // vN.N or vN.N.N: it goes into the file's name and address
  int parts = 0;
  if (*t++ != 'v' || strlen(t) > 16) return false;
  for (;;) {
    int n = 0;
    while (*t >= '0' && *t <= '9') t++, n++;
    if (!n || n > 5) return false;
    parts++;
    if (!*t) return parts == 2 || parts == 3;
    if (*t++ != '.') return false;
  }
}

typedef struct {
  char tag[24], url[256], sha[65], notes[1400];
  uint64_t size;
} Release;

static void notes_short(const char *body, char *out, size_t size) {
  int lines = 0;
  size_t n = 0;
  out[0] = 0;
  while (*body) {
    char l[600];
    size_t k = strcspn(body, "\n"), w = 0;
    const char *p = body;
    body += k + (body[k] != 0);
    while (k && (*p == ' ' || *p == '#')) p++, k--;
    bool item = k > 1 && (*p == '-' || *p == '*') && p[1] == ' ';
    if (item) p += 2, k -= 2, l[w++] = '-', l[w++] = ' ';
    for (; k && w < sizeof l - 1; p++, k--) {
      if (*p == '`') continue;
      if (*p == '*' && k > 1 && p[1] == '*') { p++, k--; continue; }
      l[w++] = *p;
    }
    while (w && l[w - 1] == ' ') w--;
    l[w] = 0;
    if (!w) continue;
    if (w > 140) memcpy(l + 137, "...", 4);
    if (lines++ == 8) { snprintf(out + n, size - n, "\n..."); return; }
    n += (size_t)snprintf(out + n, size - n, "%s%s", n ? "\n" : "", l);
    if (n >= size) return;
  }
}

// The release: its number, its notes and its Windows zip
enum { REL_BAD, REL_NO_ZIP, REL_OK };
static int release_read(const char *json, Release *r) {
  static char body[20000];
  char name[128], want[128], digest[128], state[32], url[512], want_url[512];
  memset(r, 0, sizeof *r);
  if (!j_skip(json, 0)) return REL_BAD;
  const char *draft = j_get(json, "draft"), *pre = j_get(json, "prerelease"), *a = j_get(json, "assets");
  if ((draft && *draft == 't') || (pre && *pre == 't')) return REL_BAD;
  if (!j_text(j_get(json, "tag_name"), r->tag, sizeof r->tag) || !tag_right(r->tag)) return REL_BAD;
  if (j_text(j_get(json, "body"), body, sizeof body)) notes_short(body, r->notes, sizeof r->notes);
  snprintf(want, sizeof want, "dwm-thor-%s-windows.zip", r->tag);
  snprintf(want_url, sizeof want_url, "https://github.com/" REPO "/releases/download/%s/%s", r->tag, want);
  if (!a || *a != '[') return REL_BAD;
  for (a = j_ws(a + 1); *a == '{';) {
    const char *size = j_get(a, "size");
    if (j_text(j_get(a, "name"), name, sizeof name) && !strcmp(name, want)) {
      if (!j_text(j_get(a, "browser_download_url"), url, sizeof url) || strcmp(url, want_url)) return REL_BAD;
      if (j_text(j_get(a, "state"), state, sizeof state) && strcmp(state, "uploaded")) return REL_BAD;
      snprintf(r->url, sizeof r->url, "%s", url);
      r->size = size ? strtoull(size, NULL, 10) : 0;
      // (without a digest the zip can't be checked: the offer stands, the install says no)
      if (j_text(j_get(a, "digest"), digest, sizeof digest) && !strncmp(digest, "sha256:", 7) && strlen(digest) == 71) snprintf(r->sha, sizeof r->sha, "%s", digest + 7);
      for (char *c = r->sha; *c; c++) if (*c >= 'A' && *c <= 'F') *c |= 32;
      return r->size > 0 && r->size <= ZIP_MOST ? REL_OK : REL_BAD;
    }
    a = j_ws(j_skip(a, 0));
    if (*a == ',') a = j_ws(a + 1);
  }
  return REL_NO_ZIP;
}

// --- the net --------------------------------------------------------------------------------------------------------------------------

typedef bool (*Sink)(void *user, const uint8_t *data, size_t n);
static SDL_AtomicInt cancelled;

// GET over HTTPS with Windows' own certificate checks, each piece to `sink`. 0: no answer, or it broke off (the reason in *err);
// else the server's status. A redirect from HTTPS to plain HTTP is not followed (WinHTTP's own rule).
static int get(const char *url, const wchar_t *accept, Sink sink, void *user, DWORD *err) {
  wchar_t w[600], host[256], path[1024];
  URL_COMPONENTS u = {.dwStructSize = sizeof u, .lpszHostName = host, .dwHostNameLength = 256, .lpszUrlPath = path, .dwUrlPathLength = 1024};
  bool secure = true;
#ifdef DWM_UPDATE_TEST
  char over[700];
  const char *server = getenv("DWM_UPDATE_SERVER");
  if (server && (!strncmp(server, "http://127.0.0.1:", 17) || !strncmp(server, "https://127.0.0.1:", 18))) {
    snprintf(over, sizeof over, "%s%s", server, strstr(url, "://") + 3);
    char *slash = over + strlen(server);
    memmove(slash + 1, slash, strlen(slash) + 1), *slash = '/';
    url = over, secure = !strncmp(server, "https", 5);
  } else if (!server || strcmp(server, "real")) { *err = 1; return 0; }      // (the real one only when a test says so)
#endif
  widen(url, w, 600);
  int status = 0;
  *err = 0;
  if (!WinHttpCrackUrl(w, 0, 0, &u) || (secure && u.nScheme != INTERNET_SCHEME_HTTPS)) { *err = ERROR_WINHTTP_INVALID_URL; return 0; }
  HINTERNET s = WinHttpOpen(L"dwm-thor-updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  HINTERNET c = s ? WinHttpConnect(s, host, u.nPort, 0) : NULL;
  HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0) : NULL;
  static uint8_t b[65536];                    // (one at a time asks)
  DWORD code = 0, len = sizeof code;
  if (!r) goto bad;
  WinHttpSetTimeouts(r, 15000, 15000, 30000, 30000);
  if (!WinHttpSendRequest(r, accept, (DWORD)-1L, NULL, 0, 0, 0) || !WinHttpReceiveResponse(r, NULL)) goto bad;
  if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &len, WINHTTP_NO_HEADER_INDEX)) goto bad;
  while (code == 200) {
    DWORD got = 0;
    if (SDL_GetAtomicInt(&cancelled)) { *err = ERROR_CANCELLED; goto end; }
    if (!WinHttpReadData(r, b, 65536, &got)) goto bad;
    if (!got) break;
    if (!sink(user, b, got)) { *err = GetLastError(); if (!*err) *err = ERROR_WRITE_FAULT; goto end; }
  }
  status = (int)code;
  goto end;
bad:
  *err = GetLastError();
  if (!*err) *err = 1;
end:
  if (r) WinHttpCloseHandle(r);
  if (c) WinHttpCloseHandle(c);
  if (s) WinHttpCloseHandle(s);
  return status;
}

// --- what the window shows (any thread) ---------------------------------------------------------------------------------------------------

static SDL_Mutex *lock;
static UpdateView view;
static Release found;
static char prefs[1200], skipped[24];
static int64_t looked;

void update_view(UpdateView *out) {
  if (!lock) { memset(out, 0, sizeof *out); return; }
  SDL_LockMutex(lock);
  *out = view;
  SDL_UnlockMutex(lock);
}
static void set_state(int state, const char *text) {
  SDL_LockMutex(lock);
  view.state = state;
  view.downloading = false;
  snprintf(view.text, sizeof view.text, "%s", text ? text : "");
  SDL_UnlockMutex(lock);
}
static void prefs_write(void) {
  SDL_IOStream *f = SDL_IOFromFile(prefs, "wb");
  if (!f) return;
  SDL_IOprintf(f, "last_check=%lld\nskipped=%s\n", (long long)looked, skipped);
  SDL_CloseIO(f);
}
void update_open(const char *data_dir) {
  lock = SDL_CreateMutex();
#ifdef DWM_UPDATE_TEST
  if (trying && fault("start-dies")) TerminateProcess(GetCurrentProcess(), 5);
#endif
  snprintf(prefs, sizeof prefs, "%supdate.txt", data_dir);
  char *t = SDL_LoadFile(prefs, NULL);
  for (char *l = t ? strtok(t, "\r\n") : NULL; l; l = strtok(NULL, "\r\n")) {
    if (!strncmp(l, "last_check=", 11)) looked = strtoll(l + 11, NULL, 10);
    else if (!strncmp(l, "skipped=", 8)) snprintf(skipped, sizeof skipped, "%s", l + 8);
  }
  SDL_free(t);
}
void update_idle(void) { if (lock && view.state != UP_WORKING && view.state != UP_CHECKING && view.state != UP_READY) set_state(UP_IDLE, NULL); }
void update_cancel(void) {
  SDL_SetAtomicInt(&cancelled, 1);
  set_state(UP_WORKING, "Stopping...");
}
void update_later(void) {
  snprintf(skipped, sizeof skipped, "%s", found.tag);
  prefs_write();
  set_state(UP_IDLE, NULL);
}

// --- looking for a new version ---------------------------------------------------------------------------------------------------------------

typedef struct { char *text; size_t n; } Answer;
static bool answer_sink(void *user, const uint8_t *d, size_t n) {
  Answer *a = user;
  if (a->n + n > 4 << 20) return false;
  char *t = realloc(a->text, a->n + n + 1);
  if (!t) return false;
  memcpy(t + a->n, d, n);
  a->text = t, a->n += n, t[a->n] = 0;
  return true;
}
static int SDLCALL check_thread(void *user) {
  Answer a = {0};
  Release r;
  DWORD err;
  (void)user;
  int status = get(LATEST, L"Accept: application/vnd.github+json", answer_sink, &a, &err);
  int rel = status == 200 && a.text && strlen(a.text) == a.n ? release_read(a.text, &r) : REL_BAD;
  bool newer = rel != REL_BAD && version_compare(r.tag, DWM_VERSION) > 0, no_zip = newer && rel == REL_NO_ZIP;
  if (no_zip) newer = false;
  free(a.text);
  SDL_LockMutex(lock);
  if (newer) {
    found = r;
    snprintf(view.version, sizeof view.version, "%s", r.tag + 1);
    snprintf(view.notes, sizeof view.notes, "%s", r.notes);
    view.size = r.size, view.got = 0;
  }
  // a release without a Windows zip is no news to the player, only to who asked
  snprintf(view.text, sizeof view.text, "%s", no_zip ? "You have version " DWM_VERSION ". The newest release has no Windows version yet." : "");
  view.state = rel == REL_BAD ? UP_NO_ANSWER : !newer ? UP_NONE : !view.manual && !strcmp(r.tag, skipped) ? UP_IDLE : UP_FOUND;
  if (!view.manual && view.state != UP_FOUND) view.state = UP_IDLE;
  SDL_UnlockMutex(lock);
  return 0;
}
static void work(SDL_ThreadFunction f, const char *name) {
  SDL_SetAtomicInt(&cancelled, 0);
  SDL_Thread *t = SDL_CreateThread(f, name, NULL);
  if (t) SDL_DetachThread(t);
  else set_state(UP_ERROR, "Windows is out of memory. Nothing was changed.");
}
void update_check(bool manual) {
  if (!lock) return;
  int64_t now = (int64_t)time(NULL);
  SDL_LockMutex(lock);
  int s = view.state;
  if (s == UP_CHECKING && manual) view.manual = true;      // (the quiet one is on its way: its answer will do)
  SDL_UnlockMutex(lock);
  if (s == UP_CHECKING || s == UP_WORKING || s == UP_READY) return;
  if (!manual && looked <= now && now - looked < EVERY_S) return;
  looked = now;
  prefs_write();
  SDL_LockMutex(lock);
  view.state = UP_CHECKING, view.manual = manual;
  SDL_UnlockMutex(lock);
  work(check_thread, "update-check");
}

// --- the zip ---------------------------------------------------------------------------------------------------------------------------------

typedef struct { char name[64]; uint32_t at, packed, size, crc; int method; } Entry;
static uint32_t le(const uint8_t *p, int n) { uint32_t v = 0; while (n--) v = v << 8 | p[n]; return v; }

// The files in the zip, each of them one a release has; anything else in it (a way out of the folder, a link, a program we
// don't know, two of a name) and the whole zip is refused. Returns how many, 0 when refused.
static int zip_files(const uint8_t *z, size_t n, Entry *e) {
  size_t end = 0;
  if (n < 22) return 0;
  for (size_t i = n - 22;; i--) {
    if (le(z + i, 4) == 0x06054b50 && i + 22 + le(z + i + 20, 2) == n) { end = i; break; }
    if (!i || i + 65557 < n) return 0;
  }
  uint32_t count = le(z + end + 10, 2), size = le(z + end + 12, 4), at = le(z + end + 16, 4);
  if (le(z + end + 4, 4) || le(z + end + 8, 2) != count || !count || count > FILES || (uint64_t)at + size != end) return 0;
  int out = 0;
  const uint8_t *p = z + at, *stop = z + end;
  for (uint32_t i = 0; i < count; i++) {
    if (stop - p < 46 || le(p, 4) != 0x02014b50) return 0;
    uint32_t flags = le(p + 8, 2), len = le(p + 28, 2), more = le(p + 30, 2) + le(p + 32, 2), unix_mode = le(p + 38, 4) >> 16, local = le(p + 42, 4);
    char name[128];
    if ((uint64_t)(stop - p) < 46 + (uint64_t)len + more || len >= sizeof name || memchr(p + 46, 0, len)) return 0;
    memcpy(name, p + 46, len), name[len] = 0;
    Entry f = {.at = local, .packed = le(p + 20, 4), .size = le(p + 24, 4), .crc = le(p + 16, 4), .method = (int)le(p + 10, 2)};
    p += 46 + len + more;
    if ((unix_mode & 0xf000) != 0 && (unix_mode & 0xf000) != 0x8000 && (unix_mode & 0xf000) != 0x4000) return 0;     // a link, a device
    if (!strcmp(name, ZIP_TOP) || !strcmp(name, ZIP_TOP "licences/")) { if (f.size) return 0; continue; }
    if (strncmp(name, ZIP_TOP, strlen(ZIP_TOP)) || !name_ours(name + strlen(ZIP_TOP))) return 0;
    snprintf(f.name, sizeof f.name, "%.63s", name + strlen(ZIP_TOP));
    for (int k = 0; k < out; k++) if (!_stricmp(e[k].name, f.name)) return 0;
    if ((flags & 1) || (f.method != 0 && f.method != 8) || (f.method == 0 && f.packed != f.size) || f.size > 32u << 20) return 0;
    // its own header says the same name; the data lies before the list
    if ((uint64_t)local + 30 + len > at || le(z + local, 4) != 0x04034b50 || le(z + local + 26, 2) != len || memcmp(z + local + 30, name, len)) return 0;
    f.at = local + 30 + len + le(z + local + 28, 2);
    if ((uint64_t)f.at + f.packed > at) return 0;
    e[out++] = f;
  }
  if (p != stop) return 0;
  int need = 0;
  for (int k = 0; k < out; k++) need |= !strcmp(e[k].name, EXE_NAME) ? 1 : !strcmp(e[k].name, "README.txt") ? 2 : !strcmp(e[k].name, "LICENSE.txt") ? 4 : 0;
  return need == 7 ? out : 0;
}
static uint32_t crc32_of(const uint8_t *p, size_t n) {
  uint32_t c = 0xffffffffu;
  static uint32_t t[256];
  if (!t[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t v = i; for (int k = 0; k < 8; k++) v = v & 1 ? v >> 1 ^ 0xedb88320u : v >> 1; t[i] = v; }
  while (n--) c = t[(c ^ *p++) & 255] ^ c >> 8;
  return ~c;
}
static uint8_t *zip_file(const uint8_t *z, const Entry *f) {
  size_t n = 0;
  uint8_t *d = f->method ? archive_inflate(z + f->at, f->packed, &n) : malloc(f->size + 1);
  if (d && !f->method) memcpy(d, z + f->at, n = f->size);
  if (d && (n != f->size || crc32_of(d, n) != f->crc)) free(d), d = NULL;
  return d;
}

// --- the download, and everything made ready ----------------------------------------------------------------------------------------------------

#define NO_CHANGE " Nothing was changed."
typedef struct { HANDLE f; BCRYPT_HASH_HANDLE h; uint64_t got, size; DWORD bad; } Load;
static bool zip_sink(void *user, const uint8_t *d, size_t n) {
  Load *l = user;
  if (l->got + n > l->size) { SetLastError(ERROR_INVALID_DATA); return false; }
  if (BCryptHashData(l->h, (PUCHAR)d, (ULONG)n, 0) < 0) return false;
  if (!write_all(l->f, d, n)) { l->bad = GetLastError(); return false; }
  l->got += n;
#ifdef DWM_UPDATE_TEST
  if (fault("first-bytes")) {                     // (the real server: that the address leads to a zip is all that is wanted)
    FILE *t = fopen(getenv("DWM_UPDATE_LOG"), "ab");
    if (t) fprintf(t, "first bytes %c%c, %llu in the release, sha256 %s\n", d[0], d[1], (unsigned long long)l->size, found.sha), fclose(t);
    SDL_SetAtomicInt(&cancelled, 1);
  }
#endif
  SDL_LockMutex(lock);
  view.got = l->got;
  SDL_UnlockMutex(lock);
  step("download");
  return true;
}
static const char *write_error(DWORD e) {
  if (e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL) return "There isn't enough room on the disk for the update." NO_CHANGE;
  return "The update couldn't be written into the game's folder." NO_CHANGE;
}
// The zip, checked: NULL, or what went wrong ("" when the player stopped it)
static const char *download(void) {
  wchar_t p[PATHS];
  static char why[200];
  BCRYPT_ALG_HANDLE alg = NULL;
  Load l = {.size = found.size};
  uint8_t sum[32];
  char hex[65];
  DWORD err = 0;
  if (!found.sha[0]) return "GitHub gives no checksum for this download, so it can't be checked." NO_CHANGE;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0 || BCryptCreateHash(alg, &l.h, NULL, 0, NULL, 0, 0) < 0)
    return "Windows couldn't check the download." NO_CHANGE;
  join(p, box, "download.zip");
  l.f = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  if (l.f == INVALID_HANDLE_VALUE) return write_error(GetLastError());
  int status = get(found.url, L"Accept: application/octet-stream", zip_sink, &l, &err);
  bool whole = BCryptFinishHash(l.h, sum, 32, 0) >= 0;
  FlushFileBuffers(l.f);
  CloseHandle(l.f);
  BCryptDestroyHash(l.h), BCryptCloseAlgorithmProvider(alg, 0);
  if (SDL_GetAtomicInt(&cancelled)) return "";
  if (l.bad) return write_error(l.bad);
  if (err == ERROR_INVALID_DATA) return "The download isn't the file GitHub describes, so it wasn't used." NO_CHANGE;
  if (status && status != 200) {
    snprintf(why, sizeof why, "The download stopped: the server said %d." NO_CHANGE, status);
    return why;
  }
  if (!status) return "The download stopped. Is the PC online?" NO_CHANGE;
  if (l.got != l.size) {
    snprintf(why, sizeof why, "The download ended early (%.1f MB of %.1f MB)." NO_CHANGE, l.got / 1048576.0, l.size / 1048576.0);
    return why;
  }
  for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", sum[i]);
  if (!whole || strcmp(hex, found.sha)) return "The download isn't the file GitHub describes, so it wasn't used." NO_CHANGE;
  mark_download(p);
  return NULL;
}
static uint64_t room(void) {
  ULARGE_INTEGER n;
  return GetDiskFreeSpaceExW(home, &n, NULL, NULL) ? n.QuadPart : UINT64_MAX;
}
// new\ from the zip
static const char *unpack(void) {
  static const char bad[] = "The download is damaged or isn't this game, so it wasn't used." NO_CHANGE;
  static Entry e[FILES];
  wchar_t p[PATHS], in[PATHS], sub[PATHS];
  size_t n;
  uint64_t need = 0;
  join(p, box, "download.zip");
  uint8_t *z = load(p, ZIP_MOST, &n);
  if (!z) return bad;
  int files = zip_files(z, n, e);
  const char *why = files ? NULL : bad;
  join(in, box, "new"), join(sub, in, "licences");
  for (int i = 0; i < files; i++) need += (uint64_t)e[i].size * 3;      // (the new, the old, and the one being put in place)
  if (!why && room() < need + (8 << 20)) why = write_error(ERROR_DISK_FULL);
  if (!why && (!CreateDirectoryW(in, NULL) || !CreateDirectoryW(sub, NULL))) why = write_error(GetLastError());
  for (int i = 0; i < files && !why; i++) {
    uint8_t *d = zip_file(z, &e[i]);
    bool exe = !strcmp(e[i].name, EXE_NAME);
    if (!d) { why = bad; break; }
    uint32_t pe = e[i].size > 0x200 ? le(d + 0x3c, 4) : 0;
    if (exe && (!pe || memcmp(d, "MZ", 2) || pe < 0x40 || pe > e[i].size - 0x40 || memcmp(d + pe, "PE\0\0", 4) || le(d + pe + 4, 2) != 0x8664)) why = bad;
    join(p, in, e[i].name);
    if (!why && !write_file(p, d, e[i].size)) why = write_error(GetLastError());
    free(d);
    if (exe && !why) mark_download(p);
    if (!why && !exe) {
      jour.file[jour.files].had = false;
      snprintf(jour.file[jour.files++].name, sizeof jour.file[0].name, "%s", e[i].name);
    }
    if (i == 0) step("unpack");
  }
  free(z);
  return why;
}
// old\: the version that runs. In a folder that isn't the zip's own (the program alone, moved somewhere) the texts there are
// somebody else's: they are left alone, and only the program changes.
static const char *keep_old(void) {
  wchar_t p[PATHS], q[PATHS], in[PATHS], sub[PATHS];
  size_t n = 0;
  join(p, home, "README.txt");
  char *t = is_file(p) ? (char *)load(p, 1 << 20, &n) : NULL;
  join(sub, home, "licences");
  bool own = t && !strncmp(t, README_HEAD, strlen(README_HEAD)) && (GetFileAttributesW(sub) == INVALID_FILE_ATTRIBUTES || is_dir(sub));
  free(t);
  if (!own) jour.files = 0;
  join(in, box, "old"), join(q, in, "licences");
  if (!CreateDirectoryW(in, NULL) || !CreateDirectoryW(q, NULL)) return write_error(GetLastError());
  join(q, in, EXE_NAME);
  if (!copy_whole(exe_path, q)) return write_error(GetLastError());
  for (int i = 0; i < jour.files; i++) {
    join(p, home, jour.file[i].name), join(q, in, jour.file[i].name);
    if (GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES) continue;
    if (!is_file(p) || !copy_whole(p, q)) return write_error(GetLastError());
    jour.file[i].had = true;
  }
  return NULL;
}
// the new version starts once, unseen, beside this one
static const char *try_new(void) {
  static const char no[] = "The new version doesn't start on this PC." NO_CHANGE;
  wchar_t p[PATHS], in[PATHS], ours[80], v[24];
  join(in, box, "new"), join(p, in, EXE_NAME);
  widen(jour.after, v, 24);
  _snwprintf(ours, 80, L" --update-check %ls", v);
  UINT mode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  HANDLE h = run(p, L"", ours);
  DWORD e = GetLastError(), code = 0;
#ifdef DWM_UPDATE_TEST
  if (h && fault("blocked")) CloseHandle(h), h = NULL, e = ERROR_VIRUS_INFECTED;
#endif
  SetErrorMode(mode);
  if (!h) {
    // (a virus scanner, Smart App Control or a rule of this PC)
    if (e == ERROR_VIRUS_INFECTED || e == ERROR_VIRUS_DELETED || e == ERROR_ACCESS_DENIED || e == ERROR_ACCESS_DISABLED_BY_POLICY || e == ERROR_INVALID_IMAGE_HASH || e == 4551 || e == ERROR_FILE_NOT_FOUND)
      return "Windows blocked the new version." NO_CHANGE;
    return no;
  }
  DWORD limit = TRY_MS;
#ifdef DWM_UPDATE_TEST
  if (fault("check-hangs")) limit = fault("long") ? 30000 : 3000;
#endif
  DWORD left = limit;
  while (left && !SDL_GetAtomicInt(&cancelled) && WaitForSingleObject(h, 100) == WAIT_TIMEOUT) left -= 100;
  if (WaitForSingleObject(h, 0) != WAIT_OBJECT_0) TerminateProcess(h, 1), WaitForSingleObject(h, 5000);
  GetExitCodeProcess(h, &code);
  CloseHandle(h);
  return SDL_GetAtomicInt(&cancelled) ? "" : code == CHECK_OK ? NULL : no;
}

static const char *prepare(void) {
  const char *why;
  char name[1600];
  if (!paths_ok) return "The game's folder has too long a path for the update. Move it somewhere shorter." NO_CHANGE;
  if (other_copy()) return "Another copy of the game is open. Close it, then try again." NO_CHANGE;
  SDL_SetAtomicInt(&clean_stop, 1);
  while (SDL_GetAtomicInt(&cleaning)) SDL_Delay(20);
  SDL_SetAtomicInt(&clean_stop, 0);
  if (!(journal_read() ? clean() : leftover_gone()))
    return "The folder dwm-update beside the game is in the way. Move it somewhere else, then try again." NO_CHANGE;
  if (!CreateDirectoryW(box, NULL)) {
    if (GetLastError() == ERROR_ALREADY_EXISTS) return "The folder dwm-update beside the game is in the way. Move it somewhere else, then try again." NO_CHANGE;
    return "The game may not change its own folder. Move it to another place, or get the new version from the release page." NO_CHANGE;
  }
  memset(&jour, 0, sizeof jour);
  snprintf(jour.before, sizeof jour.before, "%s", DWM_VERSION);
  snprintf(jour.after, sizeof jour.after, "%s", found.tag + 1);
  if (!WideCharToMultiByte(CP_UTF8, 0, last(exe_path), -1, name, sizeof name, NULL, NULL) || strlen(name) >= sizeof jour.exe) return write_error(0);
  snprintf(jour.exe, sizeof jour.exe, "%.511s", name);
  if (!journal_write(J_STAGING)) {
    DWORD e = GetLastError();
    leftover_gone();
    return write_error(e);
  }
  step("staging");
  if (room() < found.size + (8 << 20)) return write_error(ERROR_DISK_FULL);
  if ((why = download())) return why;
  step("downloaded");
  set_state(UP_WORKING, "Unpacking it...");
  if ((why = unpack())) return why;
  if (SDL_GetAtomicInt(&cancelled)) return "";
  if ((why = keep_old())) return why;
  step("kept");
  set_state(UP_WORKING, "Trying the new version...");
  if ((why = try_new())) return why;
  if (SDL_GetAtomicInt(&cancelled)) return "";
  if (other_copy()) return "Another copy of the game is open. Close it, then try again." NO_CHANGE;
  if (!journal_write(J_READY)) return write_error(GetLastError());
  step("ready");
  return NULL;
}
static int SDLCALL go_thread(void *user) {
  (void)user;
  const char *why = prepare();
  if (why && jour.before[0] && jour.state <= J_READY) for (int i = 0; i < 20 && journal_read() && !clean(); i++) SDL_Delay(250);
  if (!why) set_state(UP_READY, NULL);
  else if (!why[0]) set_state(UP_IDLE, NULL);
  else set_state(UP_ERROR, why);
  return 0;
}
void update_go(void) {
  SDL_LockMutex(lock);
  bool ok = view.state == UP_FOUND;
  if (ok) view.state = UP_WORKING, view.downloading = true, view.got = 0;
  SDL_UnlockMutex(lock);
  if (ok) memset(&jour, 0, sizeof jour), work(go_thread, "update-go");
}
bool update_swap(void) {
  wchar_t p[PATHS], in[PATHS], ours[64];
  join(in, box, "new"), join(p, in, EXE_NAME);
  _snwprintf(ours, 64, L" --update-finish %lu", GetCurrentProcessId());
  HANDLE h = run(p, own_arguments(), ours);
  for (int i = 0; h && i < 100; i++) {                       // (a moment, until it says it waits)
    if (finish_running()) { CloseHandle(h); return true; }
    if (WaitForSingleObject(h, 50) != WAIT_TIMEOUT) break;
  }
  if (h) TerminateProcess(h, 1), WaitForSingleObject(h, 5000), CloseHandle(h);
  clean();
  set_state(UP_ERROR, "Windows blocked the new version." NO_CHANGE);
  return false;
}
#endif
