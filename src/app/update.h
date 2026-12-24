#pragma once
// The Windows version's updates from the port's GitHub releases (update_win.c), as the Android app has them
// (Updater.java): a quiet look at launch, at most once every 6 hours, a window that offers a newer version, and
// "Later" skips that version. What the player sees is in update_page.h.
#include <stdbool.h>
#include <stdint.h>

enum { UP_IDLE, UP_CHECKING, UP_NONE, UP_NO_ANSWER, UP_FOUND, UP_WORKING, UP_READY, UP_ERROR };

typedef struct {
  int state;
  bool manual;                  // the player asked
  char version[24];             // the version found
  uint64_t size, got;           // of its download
  bool downloading;             // UP_WORKING: `got` of `size`; else `text` says what is done
  char text[400];               // UP_WORKING's step, UP_ERROR's reason
  char notes[1400];             // the release's notes, a few plain lines
} UpdateView;

#define UPDATE_PAGE_URL "https://github.com/peepums-de/dqm-dwm-recomp/releases/latest"

// First thing in main: the updater's own switches, and what an update that was cut short left behind.
// True: this run is over, with *code.
// *argc then ends before the updater's own arguments.
bool update_first(int *argc, char **argv, int *code);
// what that has to tell the player ("" for nothing), once the game is up; *bad: an update didn't work
const char *update_said(bool *bad);
// The first picture is on the screen: this version works. The old one's files go.
void update_works(void);

void update_open(const char *data_dir);      // where update.txt is kept (when it last looked, the version put off)
void update_check(bool manual);
void update_view(UpdateView *out);
void update_later(void);                     // not this version
void update_go(void);                        // download it, look at it, make everything ready
void update_cancel(void);
void update_idle(void);                      // the window was closed
bool update_swap(void);                      // UP_READY: the new version waits for this one to close, then takes its place
bool update_tests(void);                     // a build made for tools/check_update.py
