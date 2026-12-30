set(PIX68K_CORE_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
# Called from the project root (full build or portable libretro build).
# Xcode 15 の Apple clang 15.0.x は 68030 / 68060 のコアを誤ってコンパイルする (ADDQ が SUBQ として動いた。#351)。
# Apple clang 16 (Xcode 16) 以降で直っている。分かったうえで試すときは -DPIX68K_ALLOW_APPLE_CLANG_15=ON で止めずに進む
option(PIX68K_ALLOW_APPLE_CLANG_15 "Apple clang 15.0.x でもビルドする (68030 / 68060 が正しく動かないことがある)" OFF)
if(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 15.0
   AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16.0)
  set(_pix68k_clang15_msg "Apple clang ${CMAKE_CXX_COMPILER_VERSION} (Xcode 15) is known to miscompile the 68030/68060 core "
    "(ADDQ runs as SUBQ, #351). Use Xcode 16 or later (Apple clang 16+). "
    "To build anyway, pass -DPIX68K_ALLOW_APPLE_CLANG_15=ON.")
  if(PIX68K_ALLOW_APPLE_CLANG_15)
    message(WARNING ${_pix68k_clang15_msg})
  else()
    message(FATAL_ERROR ${_pix68k_clang15_msg})
  endif()
endif()
# 68000 のコアは submodule の external/yac68k (MIT)。add_subdirectory() は使わず、ソースの一覧 (yac68k.cmake) を
# この m68k ライブラリに入れる。68030 / 68060 と同じライブラリ・同じフラグのままにし、Vita の IPO や -mcpu、
# libretro の PIC、Vita の静的ライブラリをまとめる処理 (libretro/vita/combine.cmake) を今のまま使うため
if(NOT EXISTS "${PIX68K_CORE_ROOT}/external/yac68k/yac68k.cmake")
  message(FATAL_ERROR "external/yac68k is empty. Run: git submodule update --init external/yac68k")
endif()
include(${PIX68K_CORE_ROOT}/external/yac68k/yac68k.cmake)
add_library(m68k STATIC ${YAC68K_SOURCES})
if(PIX68K_BUILD_CPU020)
  target_sources(m68k PRIVATE ${PIX68K_CORE_ROOT}/src/m68k/cpu020.cpp ${PIX68K_CORE_ROOT}/src/m68k/fpu.cpp
    ${PIX68K_CORE_ROOT}/src/m68k/fpu_core.cpp ${PIX68K_CORE_ROOT}/src/m68k/fpu_xfloat.cpp
    ${PIX68K_CORE_ROOT}/src/m68k/fpu_trans.cpp ${PIX68K_CORE_ROOT}/src/m68k/fpu_decimal.cpp)
  target_compile_definitions(m68k PUBLIC YAC68K_WITH_68030 YAC68K_WITH_68060)
else()
  target_compile_definitions(m68k PUBLIC PIX68K_NO_CPU020)
endif()
target_include_directories(m68k PUBLIC "${PIX68K_CORE_ROOT}/src" ${YAC68K_INCLUDE_DIRS})
target_compile_options(m68k PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)

add_library(x68k STATIC ${PIX68K_CORE_ROOT}/src/x68k/machine.cpp ${PIX68K_CORE_ROOT}/src/x68k/mfp.cpp ${PIX68K_CORE_ROOT}/src/x68k/rtc.cpp ${PIX68K_CORE_ROOT}/src/x68k/video.cpp ${PIX68K_CORE_ROOT}/src/x68k/devices.cpp
  ${PIX68K_CORE_ROOT}/src/x68k/gvram.cpp ${PIX68K_CORE_ROOT}/src/x68k/render.cpp
  ${PIX68K_CORE_ROOT}/src/x68k/fdd.cpp ${PIX68K_CORE_ROOT}/src/x68k/fdc.cpp ${PIX68K_CORE_ROOT}/src/x68k/fuk.cpp ${PIX68K_CORE_ROOT}/src/x68k/fuk_reader.cpp ${PIX68K_CORE_ROOT}/src/x68k/dmac.cpp ${PIX68K_CORE_ROOT}/src/x68k/keyboard.cpp ${PIX68K_CORE_ROOT}/src/x68k/textscreen.cpp ${PIX68K_CORE_ROOT}/src/x68k/sram_file.cpp
  ${PIX68K_CORE_ROOT}/src/x68k/scc.cpp ${PIX68K_CORE_ROOT}/src/x68k/mouse.cpp ${PIX68K_CORE_ROOT}/src/x68k/ppi.cpp ${PIX68K_CORE_ROOT}/src/x68k/sasi.cpp ${PIX68K_CORE_ROOT}/src/x68k/spc.cpp ${PIX68K_CORE_ROOT}/src/x68k/scsi_disk.cpp ${PIX68K_CORE_ROOT}/src/x68k/cd_drive.cpp
  ${PIX68K_CORE_ROOT}/src/x68k/opm.cpp ${PIX68K_CORE_ROOT}/src/x68k/adpcm.cpp ${PIX68K_CORE_ROOT}/src/x68k/sound.cpp ${PIX68K_CORE_ROOT}/src/x68k/video_replay.cpp ${PIX68K_CORE_ROOT}/src/x68k/sound_replay.cpp
  ${PIX68K_CORE_ROOT}/src/x68k/ts6bga.cpp ${PIX68K_CORE_ROOT}/src/x68k/state.cpp ${PIX68K_CORE_ROOT}/src/x68k/mercury.cpp ${PIX68K_CORE_ROOT}/src/x68k/opn3.cpp ${PIX68K_CORE_ROOT}/src/x68k/neptune.cpp ${PIX68K_CORE_ROOT}/src/x68k/ym3802.cpp)
# 数値演算プロセッサボードの MC68881 は yac68k のもの (yac68k/mc68881.h)。m68k ライブラリには同じ名前の fpu.cpp があるので、
# ボードと同じライブラリに入れる
if(PIX68K_BUILD_FPU_BOARD)
  target_sources(x68k PRIVATE ${PIX68K_CORE_ROOT}/src/x68k/fpu_board.cpp)
else()
  target_compile_definitions(x68k PUBLIC PIX68K_NO_FPU_BOARD)
endif()
# yac68k の 68030 (#723) の 68882 も同じクラス
if(PIX68K_BUILD_CPU020)
  target_sources(x68k PRIVATE ${PIX68K_CORE_ROOT}/src/x68k/yac_cpu32.cpp ${PIX68K_CORE_ROOT}/src/x68k/yac_cpu32_state.cpp)
endif()
if(PIX68K_BUILD_CPU020 OR PIX68K_BUILD_FPU_BOARD)
  set(PIX68K_YAC_FPU ${YAC68K_MC68881_SOURCES})
  if(PIX68K_BUILD_CPU020) # 68060 の内蔵 FPU。68881 と同じファイルがある
    list(APPEND PIX68K_YAC_FPU ${YAC68K_FPU_060_SOURCES})
    list(REMOVE_DUPLICATES PIX68K_YAC_FPU)
  endif()
  target_sources(x68k PRIVATE ${PIX68K_YAC_FPU})
endif()
target_include_directories(x68k PUBLIC "${PIX68K_CORE_ROOT}/src")
# -fcheck-new: new が 0 を返す環境 (Circle) で、確保の失敗を Machine::ok() で返すため
target_compile_options(x68k PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti -fcheck-new)
target_link_libraries(x68k m68k)

