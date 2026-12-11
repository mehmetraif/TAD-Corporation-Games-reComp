cmake_minimum_required(VERSION 3.20)
project(TADreComp VERSION 0.0.3 LANGUAGES C CXX)

# A release's version is its tag, as OSD/OS's is: release.yml passes it
# (-DTADRECOMP_RELEASE=v<version>), and the programs, the libretro core's
# info and SOURCE.txt say it. No number is changed by hand for a release.
# A build that isn't one says project()'s version above (OSD/OS's build of
# the core from a commit reads it there).
set(TADRECOMP_RELEASE "" CACHE STRING "The release's tag, v<major>.<minor>.<patch> (release.yml); empty for any other build")
if(NOT TADRECOMP_RELEASE STREQUAL "")
  if(NOT TADRECOMP_RELEASE MATCHES "^v([0-9]+\\.[0-9]+\\.[0-9]+)$")
    message(FATAL_ERROR "TADRECOMP_RELEASE is ${TADRECOMP_RELEASE}: a release's tag is v<major>.<minor>.<patch>")
  endif()
  set(PROJECT_VERSION "${CMAKE_MATCH_1}")
endif()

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
option(TADRECOMP_LIBRETRO "Build the libretro core (tadrecomp_libretro)" ON)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8)
else()
  add_compile_options(-Wall -Wextra -Wno-unused-parameter)
  # No path of the machine it was built on in the programs (__FILE__ in
  # SDL's and the sources' messages): the source and build folders, and
  # those given for SDL and Dear ImGui, by short names.
  add_compile_options("-ffile-prefix-map=${CMAKE_SOURCE_DIR}=tadrecomp"
                      "-ffile-prefix-map=${CMAKE_BINARY_DIR}=build")
  foreach(dep IN ITEMS SDL3 IMGUI)
    if(FETCHCONTENT_SOURCE_DIR_${dep})
      get_filename_component(dep_dir "${FETCHCONTENT_SOURCE_DIR_${dep}}" ABSOLUTE)
      add_compile_options("-ffile-prefix-map=${dep_dir}=${dep}")
    endif()
  endforeach()
endif()
# For C++ the recompiler generated: no warnings, big objects.
set(TADRECOMP_GENERATED_FLAGS $<$<CXX_COMPILER_ID:MSVC>:/w> $<$<CXX_COMPILER_ID:MSVC>:/bigobj>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>)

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
  src/machine/seibu/seibu_driver.cpp
  src/boards/cabal/cabal.cpp
  src/boards/cabal/cabal_video.cpp
  src/boards/cabal/cabal_sets.cpp
  src/boards/toki/toki.cpp
  src/boards/toki/toki_video.cpp
  src/boards/toki/toki_sets.cpp
  src/boards/bloodbro/bloodbro.cpp
  src/boards/bloodbro/bloodbro_game.cpp
  src/boards/bloodbro/bloodbro_text.cpp
  src/boards/bloodbro/bloodbro_hud.cpp
  src/boards/bloodbro/bloodbro_frames.cpp
  src/boards/bloodbro/bloodbro_six.cpp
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
add_library(tadfrontend STATIC src/frontend/agent.cpp src/frontend/console.cpp src/frontend/options.cpp src/frontend/png.cpp)
target_link_libraries(tadfrontend PUBLIC tadcore)
target_compile_definitions(tadfrontend PUBLIC TADRECOMP_VERSION="${PROJECT_VERSION}")

# --- editor model (no UI): tile edits, undo, patches ------------------------
add_library(tadeditcore STATIC src/editor/catalog.cpp src/editor/document.cpp src/editor/picture.cpp src/editor/scene_trace.cpp src/editor/tile_trace.cpp
  src/editor/sounds.cpp src/editor/texts.cpp src/editor/timeline.cpp)
find_package(Threads REQUIRED)  # the database plays its scenes on a thread
target_link_libraries(tadeditcore PUBLIC tadfrontend Threads::Threads)

# --- the 68000 recompiler: C++ from the program in a dump -------------------
add_library(tadrecompgen STATIC src/recomp/m68k_gen.cpp)
target_link_libraries(tadrecompgen PUBLIC tadcore)
add_executable(tadrecomp-gen src/recomp/gen_main.cpp)
target_link_libraries(tadrecomp-gen PRIVATE tadrecompgen)

# Code tadrecomp-gen generated from your dump: point TADRECOMP_RECOMP_DIR at
# the folder (or folders) it wrote, and the programs run it for the 68000
# program it was made from (docs/recompiler.md). Built locally, never shipped.
set(TADRECOMP_RECOMP_DIR "" CACHE PATH "Folders of C++ generated by tadrecomp-gen from your dumps")
if(TADRECOMP_RECOMP_DIR)
  set(generated)
  foreach(dir IN LISTS TADRECOMP_RECOMP_DIR)
    file(GLOB found CONFIGURE_DEPENDS ${dir}/*_m68k.cpp ${dir}/*_m68k_[0-9][0-9].cpp)
    if(NOT found)
      message(FATAL_ERROR "TADRECOMP_RECOMP_DIR: no code from tadrecomp-gen in ${dir}")
    endif()
    list(APPEND generated ${found})
  endforeach()
  add_library(tadgenerated OBJECT ${generated})
  target_link_libraries(tadgenerated PUBLIC tadcore)
  target_compile_options(tadgenerated PRIVATE ${TADRECOMP_GENERATED_FLAGS})
  list(LENGTH generated count)
  message(STATUS "68000 code generated from dumps: ${count} files")
endif()
# Each program links it itself (objects in a static library would be dropped).
function(tad_link_generated target)
  if(TARGET tadgenerated)
    target_link_libraries(${target} PRIVATE tadgenerated)
  endif()
endfunction()

# --- libretro core: the boards for RetroArch and OSD/OS's libretro module ---
# (its netplay carries the LAN). libretro.h is MIT (thirdparty/libretro).
if(TADRECOMP_LIBRETRO)
  set_target_properties(ymfm tadcore tadfrontend PROPERTIES POSITION_INDEPENDENT_CODE ON)
  if(TARGET tadgenerated)
    set_target_properties(tadgenerated PROPERTIES POSITION_INDEPENDENT_CODE ON)
  endif()
  add_library(tadlibretro OBJECT src/libretro/libretro_core.cpp)
  target_include_directories(tadlibretro PUBLIC thirdparty/libretro)
  target_link_libraries(tadlibretro PUBLIC tadfrontend)
  set_target_properties(tadlibretro PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden)
  add_library(tadrecomp_libretro SHARED $<TARGET_OBJECTS:tadlibretro>)
  target_link_libraries(tadrecomp_libretro PRIVATE tadfrontend)
  tad_link_generated(tadrecomp_libretro)
  # libretro's names: tadrecomp_libretro.so, .dll, .dylib; only retro_* exported.
  set_target_properties(tadrecomp_libretro PROPERTIES PREFIX "")
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT APPLE AND NOT WIN32)
    target_link_options(tadrecomp_libretro PRIVATE -Wl,--exclude-libs,ALL)
  endif()
  if(MINGW)
    target_link_options(tadrecomp_libretro PRIVATE -static -static-libgcc -static-libstdc++)
  endif()
  install(TARGETS tadrecomp_libretro LIBRARY DESTINATION lib RUNTIME DESTINATION bin)
  # The info's display_version is the build's version.
  configure_file(libretro/tadrecomp_libretro.info.in tadrecomp_libretro.info @ONLY)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/tadrecomp_libretro.info DESTINATION lib)
endif()

# --- headless runner: runs a game without a window (checks, screenshots) ---
add_executable(tadrecomp-headless src/frontend/headless_main.cpp)
target_link_libraries(tadrecomp-headless PRIVATE tadfrontend)
tad_link_generated(tadrecomp-headless)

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

  # Gamepads, as tadrecomp and tadedit read them.
  add_library(tadpads STATIC src/frontend/pads.cpp)
  target_link_libraries(tadpads PUBLIC tadfrontend ${TADRECOMP_SDL})

  add_executable(tadrecomp WIN32 src/frontend/sdl_main.cpp)
  target_link_libraries(tadrecomp PRIVATE tadfrontend tadpads ${TADRECOMP_SDL})
  tad_link_generated(tadrecomp)
  set(TADRECOMP_PROGRAMS tadrecomp)
  foreach(set_name IN LISTS TADRECOMP_SETS)
    add_executable(${set_name} WIN32 src/frontend/sdl_main.cpp)
    target_compile_definitions(${set_name} PRIVATE TADRECOMP_SET="${set_name}")
    target_link_libraries(${set_name} PRIVATE tadfrontend tadpads ${TADRECOMP_SDL})
    tad_link_generated(${set_name})
    list(APPEND TADRECOMP_PROGRAMS ${set_name})
  endforeach()

  # The editor: Dear ImGui (MIT, its docking branch) over SDL3's renderer, fetched at a fixed
  # tag. Offline, point FETCHCONTENT_SOURCE_DIR_IMGUI at a copy of it.
  if(TADRECOMP_EDITOR)
    include(FetchContent)
    FetchContent_Declare(imgui
      GIT_REPOSITORY https://github.com/ocornut/imgui.git
      GIT_TAG v1.93.1-docking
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
    # Letters the default font lacks (Turkish ı ş ğ İ Ş Ğ, and the rest of
    # Latin Extended-A): Droid Sans (Apache License 2.0), from Dear ImGui's
    # misc/fonts, built in and merged into it.
    set(extra_font_ttf ${imgui_SOURCE_DIR}/misc/fonts/DroidSans.ttf)
    set(extra_font_cpp ${CMAKE_CURRENT_BINARY_DIR}/tadedit_font.cpp)
    if(NOT EXISTS ${extra_font_cpp} OR ${extra_font_ttf} IS_NEWER_THAN ${extra_font_cpp})
      file(READ ${extra_font_ttf} font_hex HEX)
      string(REGEX REPLACE "([0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f])"
             "\\1\n" font_hex "${font_hex}")
      string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," font_hex "${font_hex}")
      file(WRITE ${extra_font_cpp}
           "// Dear ImGui's misc/fonts/DroidSans.ttf (Apache License 2.0), as bytes. Generated by CMake.\n"
           "#include <cstddef>\n"
           "extern const unsigned char kExtraFont[] = {\n${font_hex}};\n"
           "extern const std::size_t kExtraFontSize = sizeof kExtraFont;\n")
    endif()
    add_executable(tadedit WIN32 src/editor/editor_main.cpp ${extra_font_cpp})
    target_link_libraries(tadedit PRIVATE tadeditcore tadimgui tadpads ${TADRECOMP_SDL})
    tad_link_generated(tadedit)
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
                              COMPILE_OPTIONS "${TADRECOMP_GENERATED_FLAGS}")
  add_executable(m68k_lockstep tests/m68k_lockstep.cpp ${fuzz_sources})
  target_link_libraries(m68k_lockstep PRIVATE tadcore)
  add_test(NAME m68k_lockstep COMMAND m68k_lockstep ${fuzz}/fuzz.bin)

  # The boards on code generated from their synthetic sets' 68000 programs:
  # the same frames and sound as interpreted.
  set(native_sources)
  foreach(board IN ITEMS cabal toki bloodbro)
    set(dir ${CMAKE_CURRENT_BINARY_DIR}/native)
    set(code ${dir}/code/${board}/${board}_m68k.cpp ${dir}/code/${board}/${board}_m68k_00.cpp)
    add_custom_command(OUTPUT ${code}
                       COMMAND ${board}_synthetic_test --write-set ${dir}/sets/${board}
                       COMMAND tadrecomp-gen --roms ${dir}/sets/${board} --out ${dir}/code/${board} --files 1
                       DEPENDS ${board}_synthetic_test tadrecomp-gen VERBATIM)
    list(APPEND native_sources ${code})
    add_test(NAME ${board}_native
             COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:tadrecomp-headless-native> -DROMS=${dir}/sets/${board}
                     -DOUT=${dir}/runs/${board} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/support/native_vs_interpreter.cmake)
  endforeach()
  set_source_files_properties(${native_sources} PROPERTIES GENERATED TRUE
                              COMPILE_OPTIONS "${TADRECOMP_GENERATED_FLAGS}")
  add_executable(tadrecomp-headless-native src/frontend/headless_main.cpp ${native_sources})
  target_link_libraries(tadrecomp-headless-native PRIVATE tadfrontend)

  add_executable(romset_test tests/romset_test.cpp)
  target_link_libraries(romset_test PRIVATE tadcore)
  target_include_directories(romset_test PRIVATE tests)
  add_test(NAME romset COMMAND romset_test)

  add_executable(video_test tests/video_test.cpp)
  target_link_libraries(video_test PRIVATE tadcore)
  add_test(NAME video COMMAND video_test)

  # games/<set>/game.cfg, what OSD/OS reads of a release's sets, as the set
  # table makes them (game_cfg --write games, after a change to the table).
  add_executable(game_cfg tests/game_cfg.cpp)
  target_link_libraries(game_cfg PRIVATE tadcore)
  add_test(NAME game_cfg COMMAND game_cfg --check ${CMAKE_CURRENT_SOURCE_DIR}/games)

  # What the editor reads of Blood Bros.' program and RAM (its scenes), on a
  # program put together by the test.
  add_executable(bloodbro_game_test tests/bloodbro_game_test.cpp)
  target_link_libraries(bloodbro_game_test PRIVATE tadcore)
  target_include_directories(bloodbro_game_test PRIVATE tests)
  add_test(NAME bloodbro_game COMMAND bloodbro_game_test)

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

  # The write tracer on the 68000 boards, and the tilemaps' sources.
  add_executable(trace_test tests/trace_test.cpp)
  target_link_libraries(trace_test PRIVATE tadeditcore)
  add_test(NAME write_trace COMMAND trace_test ${CMAKE_CURRENT_BINARY_DIR}/synthetic)
  set_tests_properties(write_trace PROPERTIES FIXTURES_REQUIRED "bloodbro_set;cabal_set;toki_set")

  # Save states on every board: saved, loaded into the same and a new game.
  add_executable(state_test tests/state_test.cpp)
  target_link_libraries(state_test PRIVATE tadfrontend)
  add_test(NAME save_states COMMAND state_test ${CMAKE_CURRENT_BINARY_DIR}/synthetic)
  set_tests_properties(save_states PROPERTIES FIXTURES_REQUIRED "cabal_set;toki_set;bloodbro_set;exzisus_set")

  # The agent that plays (--agent, the editor's database) and its aids.
  add_executable(agent_test tests/agent_test.cpp)
  target_link_libraries(agent_test PRIVATE tadfrontend)
  target_include_directories(agent_test PRIVATE tests)
  add_test(NAME agent COMMAND agent_test)

  # The editor's timeline: going to frames by snapshots, edited inputs.
  add_executable(timeline_test tests/timeline_test.cpp)
  target_link_libraries(timeline_test PRIVATE tadeditcore)
  foreach(board IN ITEMS cabal toki bloodbro exzisus)
    add_test(NAME ${board}_timeline COMMAND timeline_test --roms ${CMAKE_CURRENT_BINARY_DIR}/synthetic/${board})
    set_tests_properties(${board}_timeline PROPERTIES FIXTURES_REQUIRED ${board}_set)
  endforeach()

  # The editor's model on those sets: tile edits, undo, patches, ROM files.
  # The libretro core as a frontend drives it.
  if(TADRECOMP_LIBRETRO)
    add_executable(libretro_test tests/libretro_test.cpp $<TARGET_OBJECTS:tadlibretro>)
    target_link_libraries(libretro_test PRIVATE tadeditcore)
    target_include_directories(libretro_test PRIVATE tests thirdparty/libretro)
    add_test(NAME libretro COMMAND libretro_test ${CMAKE_CURRENT_BINARY_DIR}/synthetic)
    set_tests_properties(libretro PROPERTIES FIXTURES_REQUIRED "cabal_set;toki_set;bloodbro_set;exzisus_set")
  endif()

  add_executable(edit_test tests/edit_test.cpp)
  target_link_libraries(edit_test PRIVATE tadeditcore)
  target_include_directories(edit_test PRIVATE tests)
  add_test(NAME editor COMMAND edit_test ${CMAKE_CURRENT_BINARY_DIR}/synthetic)
  set_tests_properties(editor PROPERTIES FIXTURES_REQUIRED "cabal_set;toki_set;bloodbro_set;exzisus_set;demo_set")
  # The editor's window, drawn off screen (Linux: SDL's offscreen driver).
  if(TARGET tadedit AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME editor_window COMMAND tadedit --roms ${CMAKE_CURRENT_BINARY_DIR}/synthetic/bloodbro
             --open 3:1:2x2 --ui-test --ui-frames 30 --ui-screenshot ${CMAKE_CURRENT_BINARY_DIR}/synthetic/tadedit.png)
    # A stroke on the canvas paints, and Ctrl+Z takes it back; a click on the
    # timeline's coin lane adds a press there.
    set_tests_properties(editor_window PROPERTIES FIXTURES_REQUIRED bloodbro_set
                         ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
                         PASS_REGULAR_EXPRESSION "painted [1-9][0-9]* pixels.*after Ctrl\\+Z, 0 pixels differ.*timeline: coin1 held at 3 for 8,")
  endif()
endif()
