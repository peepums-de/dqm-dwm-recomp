# rcheevos

RetroAchievements' client library, v12.5.0 (https://github.com/RetroAchievements/rcheevos), MIT
licensed (`LICENSE`). Used by `src/ra/` for achievements (casual mode).

Copied: `include/`, `src/*.c` and headers, `src/rapi/`, `src/rcheevos/`, and only `md5.c`/`md5.h`
from `src/rhash/` (the app knows its four ROMs and hashes the file itself when it is added, so
rcheevos' own ROM hashing is not built: no `RC_CLIENT_SUPPORTS_HASH`).

Left out: `rc_client_raintegration.c` (the Windows RAIntegration DLL) and `rc_libretro.*`.

Local change: `rc_client.c`'s millisecond clock skips `clock_gettime` on Windows (MinGW defines
`CLOCK_MONOTONIC`, but the function is only in winpthreads, which the Windows app does not link) and
uses its QueryPerformanceCounter branch.
