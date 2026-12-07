# SPDX-License-Identifier: GPL-3.0-or-later
# Runs PROGRAM (the headless program, with 68000 code generated from the set
# in ROMS) three ways: on that code, with --interpret, and with --cover. The
# last frame and the sound must be the same each time; --cover must list
# the instructions that ran. OUT: a folder for the files.
#   cmake -DPROGRAM=... -DROMS=... -DOUT=... -P native_vs_interpreter.cmake
file(MAKE_DIRECTORY ${OUT})
file(REMOVE ${OUT}/cover.txt)
foreach(mode native interpret cover)
  set(args --roms ${ROMS} --frames 120 --wav ${OUT}/${mode}.wav --press 2:coin1 --press 20:start1
           --press 40:p1_b1 --press 60:p1_left)
  if(mode STREQUAL "interpret")
    list(APPEND args --interpret)
  elseif(mode STREQUAL "cover")
    list(APPEND args --cover ${OUT}/cover.txt)
  endif()
  execute_process(COMMAND ${PROGRAM} ${args} OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE rc)
  if(rc)
    message(FATAL_ERROR "${mode}: ${PROGRAM} failed (${rc}):\n${out}${err}")
  endif()
  string(REGEX MATCH "last frame crc32 [0-9a-f]+" crc_${mode} "${out}")
  file(SHA1 ${OUT}/${mode}.wav wav_${mode})
  if(err MATCHES "native code generated")
    set(used_${mode} TRUE)
  else()
    set(used_${mode} FALSE)
  endif()
endforeach()
if(NOT used_native OR used_interpret OR used_cover)
  message(FATAL_ERROR "generated code ran: ${used_native} on its own, ${used_interpret} with --interpret, "
                      "${used_cover} with --cover")
endif()
foreach(mode interpret cover)
  if(NOT crc_${mode} STREQUAL crc_native OR NOT wav_${mode} STREQUAL wav_native)
    message(FATAL_ERROR "native: ${crc_native}, sound ${wav_native}\n${mode}: ${crc_${mode}}, sound ${wav_${mode}}")
  endif()
endforeach()
file(STRINGS ${OUT}/cover.txt covered REGEX "^[0-9a-f]+$")
list(LENGTH covered count)
if(count EQUAL 0)
  message(FATAL_ERROR "--cover wrote no addresses")
endif()
message(STATUS "${crc_native}, sound ${wav_native}: the same on generated code and interpreted; "
               "${count} instructions covered")
