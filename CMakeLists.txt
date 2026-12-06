cmake_minimum_required(VERSION 3.20)
project(TADreComp VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(TADRECOMP_FRONTEND "Build the SDL3 frontend (tadrecomp)" ON)
option(TADRECOMP_FETCH_SDL "Download and build SDL3 when it is not installed" ON)
option(TADRECOMP_TESTS "Build the test programs" ON)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8)
else()
  add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif()

# --- third-party ----------------------------------------------------------
# ymfm (BSD-3-Clause, Aaron Giles): the YM2151 (OPM) and YM3812 (OPL2). The
# OPL file also holds the Y8950 and OPL4, which need the ADPCM and PCM files.
add_library(ymfm STATIC
  thirdparty/ymfm/src/ymfm_opm.cpp
  thirdparty/ymfm/src/ymfm_opl.cpp
  thirdparty/ymfm/src/ymfm_adpcm.cpp
  thirdparty/ymfm/src/ymfm_pcm.cpp)
target_include_directories(ymfm PUBLIC thirdparty/ymfm/src)
if(NOT MSVC)
  target_compile_options(ymfm PRIVATE -w)
endif()

# --- core: CPUs, sound chips, boards, ROM sets (no platform code) ----------
add_library(tadcore STATIC
  src/cpu/z80/z80.cpp
  src/cpu/m68k/m68k.cpp
  src/romset/crc32.cpp
  src/romset/inflate.cpp
  src/romset/zip.cpp
  src/romset/romset.cpp
  src/sound/msm5205.cpp
  src/sound/ym2151.cpp
  src/sound/ym3812.cpp
  src/sound/okim6295.cpp
  src/video/gfx.cpp
  src/machine/seibu/sei80bu.cpp
  src/machine/seibu/seibu_sound.cpp
  src/machine/seibu/seibu_opl_sound.cpp
  src/boards/cabal/cabal.cpp
  src/boards/cabal/cabal_video.cpp
  src/boards/cabal/cabal_sets.cpp
  src/boards/toki/toki.cpp
  src/boards/toki/toki_video.cpp
  src/boards/toki/toki_sets.cpp
  src/boards/bloodbro/bloodbro.cpp
  src/boards/bloodbro/bloodbro_video.cpp
  src/boards/bloodbro/bloodbro_sets.cpp
  src/boards/exzisus/exzisus.cpp
  src/boards/exzisus/exzisus_video.cpp
  src/boards/exzisus/exzisus_sets.cpp
  src/boards/games.cpp
)
target_include_directories(tadcore PUBLIC src)
target_link_libraries(tadcore PUBLIC ymfm)

# --- frontend pieces shared by the programs: options, settings, PNG --------
add_library(tadfrontend STATIC src/frontend/options.cpp src/frontend/png.cpp)
target_link_libraries(tadfrontend PUBLIC tadcore)
target_compile_definitions(tadfrontend PUBLIC TADRECOMP_VERSION="${PROJECT_VERSION}")

# --- headless runner: runs a game without a window (checks, screenshots) ---
add_executable(tadrecomp-headless src/frontend/headless_main.cpp)
target_link_libraries(tadrecomp-headless PRIVATE tadfrontend)

# --- SDL3 frontend --------------------------------------------------------
# `tadrecomp` plays any set (--game, or found from the files); OSD/OS starts a
# program per game, named after its set, which plays that set alone.
set(TADRECOMP_SETS
  cabal cabala cabalukj cabaluk cabalus cabalus2
  toki tokiu tokip tokia tokiua juju
  bloodbro bloodbroj bloodbroja bloodbrou bloodbrok
  exzisus exzisusa exzisust)
if(TADRECOMP_FRONTEND)
  find_package(SDL3 CONFIG QUIET)
  if(NOT SDL3_FOUND AND TADRECOMP_FETCH_SDL)
    include(FetchContent)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3
      GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
      GIT_TAG release-3.2.28
      GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(SDL3)
  elseif(NOT SDL3_FOUND)
    message(FATAL_ERROR "SDL3 not found: install it or set TADRECOMP_FETCH_SDL=ON")
  endif()
  if(TARGET SDL3::SDL3-static)
    set(TADRECOMP_SDL SDL3::SDL3-static)
  else()
    set(TADRECOMP_SDL SDL3::SDL3)
  endif()

  add_executable(tadrecomp WIN32 src/frontend/sdl_main.cpp)
  target_link_libraries(tadrecomp PRIVATE tadfrontend ${TADRECOMP_SDL})
  set(TADRECOMP_PROGRAMS tadrecomp)
  foreach(set_name IN LISTS TADRECOMP_SETS)
    add_executable(${set_name} WIN32 src/frontend/sdl_main.cpp)
    target_compile_definitions(${set_name} PRIVATE TADRECOMP_SET="${set_name}")
    target_link_libraries(${set_name} PRIVATE tadfrontend ${TADRECOMP_SDL})
    list(APPEND TADRECOMP_PROGRAMS ${set_name})
  endforeach()
  install(TARGETS ${TADRECOMP_PROGRAMS} tadrecomp-headless RUNTIME DESTINATION bin)
endif()

# --- tests ----------------------------------------------------------------
if(TADRECOMP_TESTS)
  enable_testing()
  add_executable(z80_singlestep tests/z80_singlestep.cpp)
  target_link_libraries(z80_singlestep PRIVATE tadcore)
  target_include_directories(z80_singlestep PRIVATE tests)

  add_executable(m68k_singlestep tests/m68k_singlestep.cpp)
  target_link_libraries(m68k_singlestep PRIVATE tadcore)
  target_include_directories(m68k_singlestep PRIVATE tests)

  add_executable(romset_test tests/romset_test.cpp)
  target_link_libraries(romset_test PRIVATE tadcore)
  target_include_directories(romset_test PRIVATE tests)
  add_test(NAME romset COMMAND romset_test)

  # Each board's synthetic test, then the headless program on the synthetic
  # set's files (loading by name, the CLI, PNG and WAV output).
  foreach(board IN ITEMS cabal toki bloodbro exzisus)
    add_executable(${board}_synthetic_test tests/${board}_synthetic_test.cpp)
    target_link_libraries(${board}_synthetic_test PRIVATE tadcore)
    target_include_directories(${board}_synthetic_test PRIVATE tests)
    add_test(NAME ${board}_synthetic COMMAND ${board}_synthetic_test)
    set(dir ${CMAKE_CURRENT_BINARY_DIR}/synthetic/${board})
    add_test(NAME ${board}_synthetic_files COMMAND ${board}_synthetic_test --write-set ${dir})
    set_tests_properties(${board}_synthetic_files PROPERTIES FIXTURES_SETUP ${board}_set)
    add_test(NAME ${board}_headless COMMAND tadrecomp-headless --roms ${dir} --frames 30
             --screenshot ${dir}.png --wav ${dir}.wav --press 2:coin1 --press 20:start1)
    set_tests_properties(${board}_headless PROPERTIES FIXTURES_REQUIRED ${board}_set
                         PASS_REGULAR_EXPRESSION "last frame crc32 [0-9a-f]+")
  endforeach()
endif()
