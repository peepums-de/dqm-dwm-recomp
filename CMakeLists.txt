cmake_minimum_required(VERSION 3.25)
project(dwm_thor C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-Wall -Wextra -Wno-unused-parameter)
if(MINGW)
  add_link_options(-static-libgcc -static)
endif()

# The DWM decomp (its converted C routines and its symbol names). A clone lives in ref/dwm-decomp.
set(DWM_DECOMP_DIR "${CMAKE_SOURCE_DIR}/ref/dwm-decomp" CACHE PATH "The DWM decomp repository")
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# src/gen: the hook table and ram.h, regenerated whenever the decomp's C changes
file(GLOB_RECURSE DWM_C_SRC CONFIGURE_DEPENDS "${DWM_DECOMP_DIR}/c/*.c")
list(FILTER DWM_C_SRC EXCLUDE REGEX ".*/c/gb\\.c$")       # its machine globals are ours
list(FILTER DWM_C_SRC EXCLUDE REGEX ".*/c/gb_hw_ref\\.c$")  # its test hardware layer: ours is in src/hooks/hooks.c
# the port's patched copies of a few decomp files (tools/port_patches.py: play aids the C must call)
execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/port_patches.py --list
                OUTPUT_VARIABLE DWM_PATCHED OUTPUT_STRIP_TRAILING_WHITESPACE)
set(DWM_PATCHED_SRC)
set(DWM_PATCHED_ORIG)
foreach(rel ${DWM_PATCHED})
  list(REMOVE_ITEM DWM_C_SRC "${DWM_DECOMP_DIR}/${rel}")
  list(APPEND DWM_PATCHED_ORIG "${DWM_DECOMP_DIR}/${rel}")
  list(APPEND DWM_PATCHED_SRC "${CMAKE_SOURCE_DIR}/src/gen/patched/${rel}")
endforeach()
add_custom_command(
  OUTPUT ${DWM_PATCHED_SRC}
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/port_patches.py --decomp ${DWM_DECOMP_DIR}
          --out ${CMAKE_SOURCE_DIR}/src/gen/patched
  DEPENDS ${DWM_PATCHED_ORIG} ${CMAKE_SOURCE_DIR}/tools/port_patches.py
  COMMENT "Patching the port's copies of decomp files")

add_custom_command(
  OUTPUT ${CMAKE_SOURCE_DIR}/src/gen/hook_table.c ${CMAKE_SOURCE_DIR}/src/gen/ram.h ${CMAKE_SOURCE_DIR}/src/gen/gb_jump_routines.c
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/gen_hooks.py --decomp ${DWM_DECOMP_DIR}
  DEPENDS ${DWM_C_SRC} ${CMAKE_SOURCE_DIR}/tools/gen_hooks.py ${DWM_DECOMP_DIR}/config/symbols.txt
          ${CMAKE_SOURCE_DIR}/src/hooks/verified.txt
  COMMENT "Generating the hook table from the decomp's C")

# The engine: the Game Boy Color, the converted routines and the hook layer. No SDL.
add_library(dwmcore STATIC
  src/core/gb.c src/core/bus.c src/core/cpu.c src/core/io.c src/core/timer.c src/core/ppu.c
  src/core/render.c src/core/apu.c src/core/sgb.c
  src/hooks/hooks.c src/hooks/co.c src/hooks/assist_c.c src/hooks/ff_music.c src/gen/hook_table.c src/gen/gb_jump_routines.c
  ${DWM_C_SRC} ${DWM_PATCHED_SRC})
target_include_directories(dwmcore PUBLIC src PRIVATE src/gen ${DWM_DECOMP_DIR}/c/include ${DWM_DECOMP_DIR}/c hw)
# the decomp's C is checked with -Wall -Wextra -Werror there; here it only has to build
set_source_files_properties(${DWM_C_SRC} ${DWM_PATCHED_SRC} PROPERTIES COMPILE_OPTIONS "-w")
# (the sound driver a second time: a routine it lacks would be the game's own, on its memory)
set_source_files_properties(src/hooks/ff_music.c PROPERTIES COMPILE_OPTIONS "-Wno-unused-function;-Werror=undefined-internal")
set(DWM_CORE_OPT "-O2" CACHE STRING "Optimisation flags of the engine")
separate_arguments(DWM_CORE_OPT_LIST NATIVE_COMMAND "${DWM_CORE_OPT}")
target_compile_options(dwmcore PRIVATE ${DWM_CORE_OPT_LIST})

add_library(dwmutil STATIC src/app/png.c src/app/archive.c src/app/avatar.c src/app/rewind.c src/app/panel_data.c src/app/profile.c src/diorama/diorama_scene.c src/diorama/battle_fx.c src/diorama/battle_ahead.c src/diorama/world.c)
target_include_directories(dwmutil PUBLIC src)
target_link_libraries(dwmutil PUBLIC dwmcore)

if(NOT ANDROID)
  add_executable(dwm-headless src/app/headless.c)
  target_link_libraries(dwm-headless dwmcore dwmutil)
endif()

# --- the app: SDL3, RetroAchievements --------------------------------------------------------------
option(DWM_APP "Build the SDL3 app" ON)
if(NOT DWM_APP)
  return()
endif()

# SDL3 from source, linked statically. FETCHCONTENT_SOURCE_DIR_SDL3 may point at a local copy.
include(FetchContent)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
  URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.16/SDL3-3.4.16.tar.gz
  URL_HASH SHA256=7322236cd12090c3eb40b9728be4d49c76f66ad17d04369584d4ecad5cf77c68)
FetchContent_MakeAvailable(SDL3)

# rcheevos (third_party/rcheevos/README.md says what was copied) and the app's side of it
file(GLOB RCHEEVOS_SRC third_party/rcheevos/src/*.c third_party/rcheevos/src/rapi/*.c
  third_party/rcheevos/src/rcheevos/*.c third_party/rcheevos/src/rhash/md5.c)
set(NET_SRC src/net/http_common.c)
if(ANDROID)
  list(APPEND NET_SRC src/net/http_android.c)
elseif(WIN32)
  list(APPEND NET_SRC src/net/http_winhttp.c)
else()
  list(APPEND NET_SRC src/net/http_curl.c)
endif()
add_library(dwmra STATIC src/ra/ra.c ${NET_SRC} ${RCHEEVOS_SRC})
target_include_directories(dwmra PUBLIC src third_party/rcheevos/include PRIVATE third_party/rcheevos/src)
set_source_files_properties(${RCHEEVOS_SRC} PROPERTIES COMPILE_OPTIONS "-w")
target_link_libraries(dwmra PUBLIC dwmcore dwmutil SDL3::SDL3-static)
if(WIN32)
  target_link_libraries(dwmra PUBLIC winhttp)
elseif(NOT ANDROID)
  target_link_libraries(dwmra PUBLIC ${CMAKE_DL_LIBS})
endif()

if(ANDROID)
  enable_language(CXX)          # SDL's Android HIDAPI is C++
  add_library(main SHARED src/app/app.c src/diorama/diorama_gl.c)
  target_link_libraries(main dwmra dwmcore dwmutil SDL3::SDL3-static android log)
  # Calls between the library's own functions go straight to them, not through the PLT (a shared
  # library's default, so that another library could replace them: nothing does). The interpreter
  # calls gb_tick and bus_read for every machine cycle; the stubs were 2-3% of the app's time.
  target_link_options(main PRIVATE -Wl,-Bsymbolic-functions)
  set_target_properties(main PROPERTIES LINKER_LANGUAGE CXX)
else()
  # the version is the Android app's (android/app/build.gradle.kts)
  # (read again when that file changes: an old build folder kept the version before, 12-27)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS android/app/build.gradle.kts)
  file(STRINGS android/app/build.gradle.kts DWM_VERSION_LINE REGEX "versionName = ")
  string(REGEX REPLACE ".*\"([^\"]+)\".*" "\\1" DWM_VERSION "${DWM_VERSION_LINE}")
  add_executable(dwm-thor WIN32 src/app/app.c src/diorama/diorama_gl.c)
  # Only for tools/check_update.py: a program that asks a test server on this machine for updates, and one that says
  # it is another version. Never for a release.
  option(DWM_UPDATE_TEST "The updater's test build" OFF)
  if(DWM_UPDATE_TEST)
    target_compile_definitions(dwm-thor PRIVATE DWM_UPDATE_TEST)
    if(DWM_TEST_VERSION)
      set(DWM_VERSION "${DWM_TEST_VERSION}")
    endif()
  endif()
  target_compile_definitions(dwm-thor PRIVATE DWM_VERSION="${DWM_VERSION}")
  if(WIN32)
    target_sources(dwm-thor PRIVATE src/app/update_win.c)
    target_link_libraries(dwm-thor winhttp bcrypt)
    enable_language(RC)
    target_sources(dwm-thor PRIVATE pc/app.rc)      # the icon and what Windows shows about the file
  endif()
  target_link_libraries(dwm-thor dwmra dwmcore dwmutil SDL3::SDL3-static)
endif()
