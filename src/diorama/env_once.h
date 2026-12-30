#pragma once
// Test switches (DWM_*_TRACE and the like) come from the environment, which nothing changes while the
// program runs. getenv walks the whole environment every time, and the scene builder asked for some of
// them several times a figure, every game frame: on Windows that was a sixth of Diorama's time on the CPU.
// Included after the system headers, this makes each `getenv("NAME")` in the file look its name up the
// first time it is reached and keep the answer.
#include <stdbool.h>
#include <stdlib.h>
#define getenv(NAME) \
  (__extension__({ \
    static const char *env_value_; \
    static bool env_asked_; \
    if (!env_asked_) env_value_ = (getenv)(NAME), env_asked_ = true; \
    env_value_; \
  }))
