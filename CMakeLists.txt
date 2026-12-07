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
option(TADRECOMP_EDITOR "Build the graphics editor (tadedit; needs the frontend and Dear ImGui)" ON)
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
  src/cpu/m68k/m68k_native.cpp
  src/romset/crc32.cpp
  src/romset/inflate.cpp
  src/romset/zip.cpp
  src/romset/romset.cpp
  src/romset/patch.cpp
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

# --- editor model (no UI): tile edits, undo, patches ------------------------
add_library(tadeditcore STATIC src/editor/document.cpp)
target_link_libraries(tadeditcore PUBLIC tadfrontend)

# --- the 68000 recompiler: C++ from the program in a dump -------------------
add_library(tadrecompgen STATIC src/recomp/m68k_gen.cpp)
target_link_libraries(tadrecompgen PUBLIC tadcore)
add_executable(tadrecomp-gen src/recomp/gen_main.cpp)
target_link_libraries(tadrecomp-gen PRIVATE tadrecompgen)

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

  # The editor: Dear ImGui (MIT) over SDL3's renderer, fetched at a fixed
  # tag. Offline, point FETCHCONTENT_SOURCE_DIR_IMGUI at a copy of it.
  if(TADRECOMP_EDITOR)
    include(FetchContent)
    FetchContent_Declare(imgui
      GIT_REPOSITORY https://github.com/ocornut/imgui.git
      GIT_TAG v1.93.1
      GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(imgui)
    add_library(tadimgui STATIC
      ${imgui_SOURCE_DIR}/imgui.cpp
      ${imgui_SOURCE_DIR}/imgui_draw.cpp
      ${imgui_SOURCE_DIR}/imgui_tables.cpp
      ${imgui_SOURCE_DIR}/imgui_widgets.cpp
      ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
      ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp)
    target_include_directories(tadimgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
    target_link_libraries(tadimgui PUBLIC ${TADRECOMP_SDL})
    if(NOT MSVC)
      target_compile_options(tadimgui PRIVATE -w)
    endif()
    add_executable(tadedit WIN32 src/editor/editor_main.cpp)
    target_link_libraries(tadedit PRIVATE tadeditcore tadimgui ${TADRECOMP_SDL})
    list(APPEND TADRECOMP_PROGRAMS tadedit)
  endif()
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

  # The recompiler against the interpreter: code generated (at build time)
  # from a ROM of random instructions, run in lockstep with the interpreter.
  add_executable(m68k_fuzz_rom tests/m68k_fuzz_rom.cpp)
  target_link_libraries(m68k_fuzz_rom PRIVATE tadrecompgen)
  set(fuzz ${CMAKE_CURRENT_BINARY_DIR}/fuzz)
  set(fuzz_sources ${fuzz}/fuzz_m68k.cpp)
  foreach(n 00 01 02 03)
    list(APPEND fuzz_sources ${fuzz}/fuzz_m68k_${n}.cpp)
  endforeach()
  add_custom_command(OUTPUT ${fuzz}/fuzz.bin ${fuzz}/fuzz.cover
                     COMMAND ${CMAKE_COMMAND} -E make_directory ${fuzz}
                     COMMAND m68k_fuzz_rom ${fuzz}/fuzz.bin ${fuzz}/fuzz.cover
                     DEPENDS m68k_fuzz_rom VERBATIM)
  add_custom_command(OUTPUT ${fuzz_sources}
                     COMMAND tadrecomp-gen --raw ${fuzz}/fuzz.bin --name fuzz --out ${fuzz} --no-vectors
                             --cover ${fuzz}/fuzz.cover --files 4 --chunk 256
                     DEPENDS tadrecomp-gen ${fuzz}/fuzz.bin ${fuzz}/fuzz.cover VERBATIM)
  set_source_files_properties(${fuzz_sources} PROPERTIES GENERATED TRUE
                              COMPILE_OPTIONS $<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>)
  add_executable(m68k_lockstep tests/m68k_lockstep.cpp ${fuzz_sources})
  target_link_libraries(m68k_lockstep PRIVATE tadcore)
  add_test(NAME m68k_lockstep COMMAND m68k_lockstep ${fuzz}/fuzz.bin)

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

  # A demo set drawn for this project (no game data), which the editor's
  # screenshots in docs/images are taken on (scripts/editor-screenshots.sh).
  add_executable(editor_demo_set tests/editor_demo_set.cpp)
  target_link_libraries(editor_demo_set PRIVATE tadcore)
  target_include_directories(editor_demo_set PRIVATE tests)
  set(demo ${CMAKE_CURRENT_BINARY_DIR}/synthetic/demo)
  add_test(NAME editor_demo_set COMMAND editor_demo_set --write-set ${demo})
  set_tests_properties(editor_demo_set PROPERTIES FIXTURES_SETUP demo_set)
  add_test(NAME editor_demo_headless COMMAND tadrecomp-headless --roms ${demo} --frames 10 --screenshot ${demo}.png)
  set_tests_properties(editor_demo_headless PROPERTIES FIXTURES_REQUIRED demo_set
                       PASS_REGULAR_EXPRESSION "last frame crc32 [0-9a-f]+")

  # The editor's model on those sets: tile edits, undo, patches, ROM files.
  add_executable(edit_test tests/edit_test.cpp)
  target_link_libraries(edit_test PRIVATE tadeditcore)
  target_include_directories(edit_test PRIVATE tests)
  add_test(NAME editor COMMAND edit_test ${CMAKE_CURRENT_BINARY_DIR}/synthetic)
  set_tests_properties(editor PROPERTIES FIXTURES_REQUIRED "cabal_set;toki_set;bloodbro_set;exzisus_set")
  # The editor's window, drawn off screen (Linux: SDL's offscreen driver).
  if(TARGET tadedit AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME editor_window COMMAND tadedit --roms ${CMAKE_CURRENT_BINARY_DIR}/synthetic/bloodbro
             --open 3:1:2x2 --ui-test --ui-frames 30 --ui-screenshot ${CMAKE_CURRENT_BINARY_DIR}/synthetic/tadedit.png)
    # A stroke on the canvas paints, and Ctrl+Z takes it back.
    set_tests_properties(editor_window PROPERTIES FIXTURES_REQUIRED bloodbro_set
                         ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
                         PASS_REGULAR_EXPRESSION "painted [1-9][0-9]* pixels.*after Ctrl\\+Z, 0 pixels differ")
  endif()
endif()
