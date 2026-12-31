cmake_minimum_required(VERSION 3.22)
project(emu386 CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "Use clang: the CPU core needs guaranteed tail calls. See tools/test.sh.")
endif()

option(EMU_CHECKED "Build with address and undefined-behaviour checks" OFF)
if(EMU_CHECKED)
  # Without the "function" check: it rejects calls into generated machine code.
  add_compile_options(-O1 -g -fsanitize=address,undefined -fno-sanitize=function -fno-sanitize-recover=undefined)
  add_link_options(-fsanitize=address,undefined)
endif()

add_library(emucore STATIC
  core/machine/machine.cpp core/machine/state.cpp core/machine/library.cpp core/disk/disk.cpp core/util/json.cpp core/util/png.cpp
  core/devices/pic.cpp core/devices/pit.cpp core/devices/dma.cpp core/devices/rtc.cpp core/devices/keyboard.cpp core/devices/fwcfg.cpp
  core/devices/pci.cpp core/devices/ide.cpp core/devices/floppy.cpp core/devices/vga.cpp
  core/probe_report.cpp core/bench/minicpu.cpp core/bench/corebench.cpp core/jit/jitmem_probe.cpp
  core/cpu/cpu.cpp core/cpu/protect.cpp core/cpu/decode.cpp core/cpu/exec.cpp)
target_include_directories(emucore PUBLIC core)
if(EMU_CHECKED)  # the M0 measuring tool takes minutes to compile with checks
  set_source_files_properties(core/bench/minicpu.cpp PROPERTIES COMPILE_OPTIONS -fno-sanitize=all)
endif()
target_compile_options(emucore PRIVATE -Wall -Wextra)

if(ANDROID)
  add_library(emu386 SHARED host/android/jni.cpp)
  target_link_libraries(emu386 PRIVATE emucore android log)
  add_executable(emu386-cli EXCLUDE_FROM_ALL host/desktop/emu386.cpp)  # the command-line program, see tools/phone_cli.sh
  target_link_libraries(emu386-cli PRIVATE emucore)
else()
  enable_testing()
  find_package(Threads REQUIRED)
  set(RANDOM_PROGRAMS 1500 CACHE STRING "How many random programs test_cpu runs")
  set(SST386_DIR "$ENV{HOME}/ext/sst386" CACHE PATH "The SingleStepTests/80386 suite, see tools/get_sst386.sh")
  set(SST386_EVERY 1 CACHE STRING "Run every n-th single-step test")

  find_program(NASM nasm REQUIRED)
  set(PMODE ${CMAKE_BINARY_DIR}/pmode.com)
  add_custom_command(OUTPUT ${PMODE} COMMAND ${NASM} -f bin -o ${PMODE} ${CMAKE_SOURCE_DIR}/tests/pmode/pmode.asm DEPENDS tests/pmode/pmode.asm)
  add_custom_target(pmode ALL DEPENDS ${PMODE})

  add_executable(test_m0 tests/test_m0.cpp)
  add_executable(test_disk tests/test_disk.cpp)
  add_executable(test_cpu tests/test_cpu.cpp)
  add_executable(test_state tests/test_state.cpp)
  add_executable(run_sst386 tests/sst386/run_sst386.cpp)
  foreach(t test_m0 test_cpu test_disk test_state run_sst386)
    target_link_libraries(${t} PRIVATE emucore Threads::Threads)
    target_compile_options(${t} PRIVATE -Wall -Wextra)
  endforeach()
  add_test(NAME m0 COMMAND test_m0)
  add_test(NAME cpu COMMAND test_cpu ${PMODE} ${CMAKE_SOURCE_DIR}/tests/pmode/expected.txt ${RANDOM_PROGRAMS})
  add_test(NAME disk COMMAND test_disk)
  set(DOS_TEST all CACHE STRING "all, or quick for slow builds")
  add_test(NAME dos COMMAND bash ${CMAKE_SOURCE_DIR}/tests/dos/boot.sh "${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:emu386>" ${DOS_TEST})
  set(STATE_POINTS 60 CACHE STRING "How many save states test_state continues from")
  add_test(NAME state COMMAND test_state ${CMAKE_SOURCE_DIR}/images/freedos ${CMAKE_SOURCE_DIR}/firmware ${STATE_POINTS})
  add_test(NAME vga COMMAND bash ${CMAKE_SOURCE_DIR}/tests/vga/run.sh "${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:emu386>" ${DOS_TEST})
  add_test(NAME sst386 COMMAND run_sst386 ${SST386_DIR} -n ${SST386_EVERY} -v 1)
endif()

if(NOT ANDROID)
  add_executable(emu386 host/desktop/emu386.cpp)
  target_link_libraries(emu386 PRIVATE emucore)
  target_compile_options(emu386 PRIVATE -Wall -Wextra)
endif()
add_executable(m0probe host/desktop/m0probe.cpp)
target_link_libraries(m0probe PRIVATE emucore)
if(ANDROID)
  target_link_libraries(m0probe PRIVATE android)
endif()
