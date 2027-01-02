cmake_minimum_required(VERSION 3.20)
project(pix68k CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Release ではフレームポインタを持たない (#224)。aarch64 の GCC と Apple clang は、指定しなければ関数を呼ぶ関数ごとに
# x29 を設定する (Pi 5 の Linux の GCC 14.2 で、060turbo の OutRun の命令数が 1.1〜1.3% 減った)。
# perf record -g などでフレームポインタをたどって呼び出し元を見たいときは -DPIX68K_FRAME_POINTER=ON でビルドする
option(PIX68K_FRAME_POINTER "Release でもフレームポインタを持つ (perf record -g などのため)" OFF)
if(PIX68K_FRAME_POINTER)
  # 既定でフレームポインタを省くコンパイラ (x86_64 の clang の -O3 など) でも持たせる
  add_compile_options($<$<CONFIG:Release>:-fno-omit-frame-pointer>)
else()
  add_compile_options($<$<CONFIG:Release>:-fomit-frame-pointer>)
endif()

# ベアメタル (Circle) と同じ制約でビルドできることを確かめるため、コアは例外と RTTI なしでビルドする
# 68030 / 68060 のコア (cpu020.cpp) と FPU (fpu.cpp) も同じライブラリに入れる
# 68030 / 68060 のコアか数値演算プロセッサボードを外した構成 (ベアメタル版の PIX68K_CPU020=0 と Pi 2、Vita の構成) も、
# ホスト版でビルドして試験できる: -DPIX68K_NO_CPU020=ON、-DPIX68K_NO_FPU_BOARD=ON
option(PIX68K_NO_CPU020 "68030 / 68060 のコアを入れない" OFF)
option(PIX68K_NO_FPU_BOARD "数値演算プロセッサボードを入れない" OFF)
set(PIX68K_BUILD_CPU020 ON)
set(PIX68K_BUILD_FPU_BOARD ON)
foreach(part CPU020 FPU_BOARD)
  # コンパイラのフラグ (CMAKE_CXX_FLAGS、環境変数 CXXFLAGS) で定義したときも同じ扱いにする。ソースの一覧と食い違わせない。
  # -D のあとの空白はあってもなくてもよい
  if(PIX68K_NO_${part} OR " ${CMAKE_CXX_FLAGS} " MATCHES "[ \t]-D[ \t]*PIX68K_NO_${part}[ \t=]")
    set(PIX68K_BUILD_${part} OFF)
    add_compile_definitions(PIX68K_NO_${part})
  endif()
endforeach()
include(cmake/emulation-core.cmake)

# 68000 のコアの単体試験 (cpu_test、cpu_divbcd_test) は external/yac68k にある。SingleStepTests/680x0 の試験 (sst_runner) は
# pix68k の tests/sst にある。どちらも pix68k と同じ m68k ライブラリでビルドする
add_executable(sst_runner tests/sst/sst_runner.cpp)
target_link_libraries(sst_runner m68k)

# Windows: 日本語などを含むパスを扱うため、実行ファイルにマニフェストを埋め込み、プロセスの ANSI のコードページを
# UTF-8 にする (host/windows/utf8.manifest。Windows 10 1903 以降)。fopen、stat、opendir、argv などの char* の文字列が
# UTF-8 のまま通る。pix68k_utf8(<target>) で足す
if(WIN32)
  enable_language(RC)
  set(PIX68K_UTF8_MANIFEST ${CMAKE_SOURCE_DIR}/host/windows/utf8.manifest)
  configure_file(host/windows/utf8.rc.in ${CMAKE_BINARY_DIR}/utf8.rc @ONLY)
  set_source_files_properties(${CMAKE_BINARY_DIR}/utf8.rc PROPERTIES OBJECT_DEPENDS ${PIX68K_UTF8_MANIFEST})
endif()
function(pix68k_utf8 target)
  if(WIN32)
    target_sources(${target} PRIVATE ${CMAKE_BINARY_DIR}/utf8.rc)
  endif()
endfunction()

enable_testing()
set(SST_DIR "$ENV{HOME}/.cache/pix68k/sst/bin" CACHE PATH "SingleStepTests (変換済み) の場所")
# 変換済みのデータ (tools/fetch_sst.sh で取る) がなければ飛ばす。CI の job は取ってから動かす
add_test(NAME sst68000 COMMAND sh -c "set -- '${SST_DIR}'/*.sst; [ -e \"$1\" ] || { echo 'SKIP: no SingleStepTests in ${SST_DIR} (tools/fetch_sst.sh)'; exit 77; }; '${CMAKE_BINARY_DIR}/sst_runner' -c -e '${CMAKE_SOURCE_DIR}/tests/sst/expected_failures.txt' -a '${CMAKE_SOURCE_DIR}/tests/sst/address_errors.txt' \"$@\"")
set_tests_properties(sst68000 PROPERTIES SKIP_RETURN_CODE 77)

add_executable(cpu_test external/yac68k/tests/cpu_test.cpp)
target_link_libraries(cpu_test m68k)
add_test(NAME cpu_test COMMAND cpu_test)
add_executable(cpu_divbcd_test external/yac68k/tests/cpu_divbcd_test.cpp)
target_link_libraries(cpu_divbcd_test m68k)
add_test(NAME cpu_divbcd_test COMMAND cpu_divbcd_test)
# ここから cpu060_test までは 68030 / 68060 のコアと、その FPU の試験
if(PIX68K_BUILD_CPU020)
add_executable(cpu020_test tests/unit/cpu020_test.cpp)
target_link_libraries(cpu020_test m68k)
add_test(NAME cpu020_test COMMAND cpu020_test)
# 68030 / 68060 の命令ごとのサイクル数と結果を、命令の処理を 68060 用と分ける前の値と比べる (#170)
add_executable(cpu020_cycles_test tests/unit/cpu020_cycles_test.cpp)
target_link_libraries(cpu020_cycles_test m68k)
add_test(NAME cpu020_cycles_test COMMAND cpu020_cycles_test)
add_executable(fpu882_test tests/unit/fpu882_test.cpp)
target_link_libraries(fpu882_test m68k)
add_test(NAME fpu882_test COMMAND fpu882_test)
add_executable(cpu030_mmu_test tests/unit/cpu030_mmu_test.cpp)
target_link_libraries(cpu030_mmu_test m68k)
add_test(NAME cpu030_mmu_test COMMAND cpu030_mmu_test)
add_executable(cpu060_test tests/unit/cpu060_test.cpp)
target_link_libraries(cpu060_test m68k)
add_test(NAME cpu060_test COMMAND cpu060_test)
endif()

if(PIX68K_BUILD_CPU020)
# Human68k の実行ファイルを CPU のコアだけで動かす (XEiJ の instructiontest.x / fputest.x を動かす)
add_executable(run_x tests/m68k/run_x.cpp)
target_link_libraries(run_x x68k m68k)
target_compile_options(run_x PRIVATE -Wall -Wextra)
endif()

# FPU の計算の部分 (拡張精度の値の演算) の試験。演算は 68030 / 68060 が使う
if(PIX68K_BUILD_CPU020)
  add_executable(xfloat_test tests/m68k/xfloat_test.cpp)
  target_link_libraries(xfloat_test m68k)
  add_test(NAME xfloat_test COMMAND xfloat_test)
  # FPU の命令の層の試験 (Cpu020 の上で命令を動かす。ステートの往復も見るので x68k にもリンクする)
  add_executable(fpu_insn_test tests/m68k/fpu_insn_test.cpp)
  target_link_libraries(fpu_insn_test x68k m68k)
  add_test(NAME fpu_insn_test COMMAND fpu_insn_test)
endif()
# XEiJ の instructiontest.x (実機の結果) / fputest.x (計算で求めた期待値。FMOVECR だけは実機の値) と比べる。
# 全部は時間がかかるので一部だけ。
# ファイルがなければ飛ばす。すべて動かすときは build/run_x --cpu 68030 instructiontest.x all など
set(XEIJ_DIR "$ENV{HOME}/x68k/xeij" CACHE PATH "XEiJ の場所 (misc/instructiontest.x、misc/fputest.x、data/IPLROM30.DAT)")
if(PIX68K_BUILD_CPU020)
add_test(NAME m68030_instructiontest COMMAND sh ${CMAKE_SOURCE_DIR}/tests/m68k/xeij_test.sh $<TARGET_FILE:run_x> 68030
  ${XEIJ_DIR}/misc/instructiontest.x bfextu bfins cas2.l chk2.l divs.l divu.l mulu.l muls.l pack unpk rtd)
set_tests_properties(m68030_instructiontest PROPERTIES SKIP_RETURN_CODE 77 COST 100) # 長いので先に始める (ctest -j)
# instructiontest.x の水準 hard の chk2 / cmp2。未定義の N と V の違いは easy では出ず、hard で出る
add_test(NAME m68030_instructiontest_hard COMMAND sh ${CMAKE_SOURCE_DIR}/tests/m68k/xeij_test.sh $<TARGET_FILE:run_x> 68030
  ${XEIJ_DIR}/misc/instructiontest.x hard chk2 cmp2)
set_tests_properties(m68030_instructiontest_hard PROPERTIES SKIP_RETURN_CODE 77)
# fmove.p は入れない。68882 の読み込みの誤差を実機の測定に合わせたので、正確に計算した期待値とは合わない。FMOVE.P と FMOVECR は、
# xfloat_test が実機の測定の行 (fpu882_real.inc) と比べる
add_test(NAME m68882_fputest COMMAND sh ${CMAKE_SOURCE_DIR}/tests/m68k/xeij_test.sh $<TARGET_FILE:run_x> 68030
  ${XEIJ_DIR}/misc/fputest.x --allow 356 fsqrt fsin fetox flogn fmovecr fbcc)
set_tests_properties(m68882_fputest PROPERTIES SKIP_RETURN_CODE 77)
# 水準 hard の超越関数のうち、結果が ±1 や x に近く、丸めの方向を誤りやすいものと、
# 引数が π/2 の倍数に近く、引数を縮めた後の桁が足りなくなりやすいもの (fsin / fcos / ftan / fsincos)
add_test(NAME m68882_fputest_hard COMMAND sh ${CMAKE_SOURCE_DIR}/tests/m68k/xeij_test.sh $<TARGET_FILE:run_x> 68030
  ${XEIJ_DIR}/misc/fputest.x --allow 438 hard fetoxm1 ftanh fasin fatanh fsinh fsin fcos ftan fsincos)
set_tests_properties(m68882_fputest_hard PROPERTIES SKIP_RETURN_CODE 77)
# yac68k の 68030 と 68882 (#723)。違うのは FMOVECR の 10 件と FCOSH の 12 件が前のコアより少ないことだけ。
# 項目は前のコアの試験と同じで、ctest -j で同時に動かせるように分ける。--tested は結果の件数。分け方を変えて項目が抜けると失敗する。
# 分けた件数の合計は、分けずに動かしたときと同じ (命令 39、fputest 338480、hard 426768)。
# fputest.x は名前の先頭が同じものをまとめて動かす (fsin で fsinh と fsincos も動く) ので、それらは同じ組に入れる
# 登録の条件はファイルごとに見る。片方がなくなったときに、もう片方の試験まで黙って消えないように
function(yac68k_xeij_test name file)
  add_test(NAME ${name} COMMAND sh ${CMAKE_SOURCE_DIR}/tests/m68k/xeij_test.sh $<TARGET_FILE:run_x> yac68030
    ${XEIJ_DIR}/misc/${file} ${ARGN})
  set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77)
endfunction()
if(EXISTS "${XEIJ_DIR}/misc/instructiontest.x")
yac68k_xeij_test(m68030_instructiontest_yac68k_bfins instructiontest.x --tested 8 bfins)
yac68k_xeij_test(m68030_instructiontest_yac68k_bfextu instructiontest.x --tested 8 bfextu)
yac68k_xeij_test(m68030_instructiontest_yac68k_cas2_chk2_pack instructiontest.x --tested 7 cas2.l chk2.l pack unpk rtd)
yac68k_xeij_test(m68030_instructiontest_yac68k_div instructiontest.x --tested 8 divs.l divu.l)
yac68k_xeij_test(m68030_instructiontest_yac68k_mul instructiontest.x --tested 8 mulu.l muls.l)
# 未定義の N と V の違いは easy では出ず、hard で出る
yac68k_xeij_test(m68030_instructiontest_hard_yac68k instructiontest.x --tested 12 hard chk2 cmp2)
set_tests_properties(m68030_instructiontest_yac68k_bfins PROPERTIES COST 90)
endif()
if(EXISTS "${XEIJ_DIR}/misc/fputest.x")
yac68k_xeij_test(m68882_fputest_yac68k_fsin fputest.x --allow 168 --tested 133320 fsin)
yac68k_xeij_test(m68882_fputest_yac68k_fsqrt_fetox_flogn fputest.x --allow 114 --tested 202344 fsqrt fetox flogn)
yac68k_xeij_test(m68882_fputest_yac68k_fmovecr_fbcc fputest.x --allow 64 --tested 2816 fmovecr fbcc)
yac68k_xeij_test(m68882_fputest_hard_yac68k_fsin fputest.x --allow 168 --tested 133320 hard fsinh fsin fsincos)
yac68k_xeij_test(m68882_fputest_hard_yac68k_fcos_ftan fputest.x --allow 108 --tested 172896 hard ftanh fcos ftan)
yac68k_xeij_test(m68882_fputest_hard_yac68k_fetoxm1_fasin_fatanh fputest.x --allow 150 --tested 120552 hard fetoxm1 fasin fatanh)
endif()
# 68060。run_x には 060SP がないので、68060 にない命令はその場で実行する (Cpu020::ASSIST_ALWAYS)
add_test(NAME m68060_instructiontest COMMAND sh ${CMAKE_SOURCE_DIR}/tests/m68k/xeij_test.sh $<TARGET_FILE:run_x> 68060
  ${XEIJ_DIR}/misc/instructiontest.x bfextu bfins cas2.l chk2.l divs.l divu.l mulu.l muls.l movep.l rtd)
set_tests_properties(m68060_instructiontest PROPERTIES SKIP_RETURN_CODE 77 COST 100) # 長いので先に始める (ctest -j)
# 水準 hard の chk / div。68060 の未定義のフラグ (CHK の Z / V / C、DIVx のゼロ除算とあふれの N / Z) は hard で出る
add_test(NAME m68060_instructiontest_hard COMMAND sh ${CMAKE_SOURCE_DIR}/tests/m68k/xeij_test.sh $<TARGET_FILE:run_x> 68060
  ${XEIJ_DIR}/misc/instructiontest.x hard chk.w chk.l divs.w divu.w divs.l divu.l divsl.l divul.l)
set_tests_properties(m68060_instructiontest_hard PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME m68060_fputest COMMAND sh ${CMAKE_SOURCE_DIR}/tests/m68k/xeij_test.sh $<TARGET_FILE:run_x> 68060
  ${XEIJ_DIR}/misc/fputest.x --allow 4158 fsqrt fadd fmul fdiv fsadd fdmul fbcc fscc fmove.l)
set_tests_properties(m68060_fputest PROPERTIES SKIP_RETURN_CODE 77)
endif()
# Musashi との差分テスト (tests/m68k/musashi_diff.cpp)。Musashi はリポジトリに入れない。
# tools/fetch_musashi.sh で MUSASHI_DIR に Musashi を置き、m68kops.c を作っておくとビルドしてテストに足す。
# 既知の違い (tests/m68k/musashi_expected.txt) より多く違えば失敗する
set(MUSASHI_DIR "$ENV{HOME}/.cache/pix68k/musashi" CACHE PATH "Musashi の場所 (m68kops.c を作ったもの)。なければビルドしない")
if(PIX68K_BUILD_CPU020 AND MUSASHI_DIR AND EXISTS "${MUSASHI_DIR}/m68kops.c")
  enable_language(C)
  add_library(musashi STATIC ${MUSASHI_DIR}/m68kcpu.c ${MUSASHI_DIR}/m68kops.c ${MUSASHI_DIR}/m68kdasm.c
    ${MUSASHI_DIR}/softfloat/softfloat.c)
  target_include_directories(musashi PUBLIC ${MUSASHI_DIR})
  target_compile_definitions(musashi PUBLIC M68K_EMULATE_PMMU=0)
  # Musashi のビットフィールドの命令には符号付きの桁あふれ (未定義動作) があり、最適化の度合いで結果が変わる。
  # -fwrapv で 2 の補数の回り込みに決め、ビルドの種類 (Release / サニタイザ入りの Debug) によらず同じ結果にする
  target_compile_options(musashi PRIVATE -w -fwrapv)
  add_executable(musashi_diff tests/m68k/musashi_diff.cpp)
  target_link_libraries(musashi_diff m68k musashi)
  add_test(NAME musashi_diff COMMAND musashi_diff -n 200000 -v 2 -e ${CMAKE_SOURCE_DIR}/tests/m68k/musashi_expected.txt)
endif()

add_executable(bench tests/bench/bench.cpp)
target_link_libraries(bench m68k)
# 68030 / 68060 のコアだけの速さを測る (テストではない)
if(PIX68K_BUILD_CPU020)
add_executable(cpu020_bench tests/bench/cpu020_bench.cpp)
target_link_libraries(cpu020_bench m68k)
endif()

# X68000 本体 (メモリマップと周辺機器)。コアと同じく例外と RTTI なしでビルドする

# MT-32 の音源 Munt (external/munt/mt32emu、LGPL 2.1 以降)。ソースは変えずに静的ライブラリにする。
# config.h は external/munt/config に手で書いたもの。Munt の中の警告は出さない (Munt のソースは直さない)。
# ホスト版は出力の周波数が 48kHz とは限らないので、標本化周波数の変換 (srchelper) も入れる。
# srchelper の ResamplerModel.cpp は dynamic_cast を使うので、このライブラリは RTTI ありでビルドする
# (ベアメタル版は srchelper を入れない。baremetal/Makefile)
set(MUNT_SRC ${CMAKE_SOURCE_DIR}/external/munt/mt32emu/src)
add_library(mt32emu STATIC
  ${MUNT_SRC}/Analog.cpp ${MUNT_SRC}/BReverbModel.cpp ${MUNT_SRC}/Display.cpp ${MUNT_SRC}/File.cpp
  ${MUNT_SRC}/LA32FloatWaveGenerator.cpp ${MUNT_SRC}/LA32Ramp.cpp ${MUNT_SRC}/LA32WaveGenerator.cpp
  ${MUNT_SRC}/MidiStreamParser.cpp ${MUNT_SRC}/Part.cpp ${MUNT_SRC}/Partial.cpp ${MUNT_SRC}/PartialManager.cpp
  ${MUNT_SRC}/Poly.cpp ${MUNT_SRC}/ROMInfo.cpp ${MUNT_SRC}/Synth.cpp ${MUNT_SRC}/Tables.cpp ${MUNT_SRC}/TVA.cpp
  ${MUNT_SRC}/TVF.cpp ${MUNT_SRC}/TVP.cpp ${MUNT_SRC}/sha1/sha1.cpp ${MUNT_SRC}/SampleRateConverter.cpp
  ${MUNT_SRC}/srchelper/InternalResampler.cpp ${MUNT_SRC}/srchelper/srctools/src/FIRResampler.cpp
  ${MUNT_SRC}/srchelper/srctools/src/SincResampler.cpp ${MUNT_SRC}/srchelper/srctools/src/IIR2xResampler.cpp
  ${MUNT_SRC}/srchelper/srctools/src/LinearResampler.cpp ${MUNT_SRC}/srchelper/srctools/src/ResamplerModel.cpp)
target_include_directories(mt32emu PUBLIC ${MUNT_SRC} ${CMAKE_SOURCE_DIR}/external/munt/config)
target_compile_definitions(mt32emu PRIVATE MT32EMU_WITH_INTERNAL_RESAMPLER=1)
target_compile_options(mt32emu PRIVATE -w -fno-exceptions)
# Munt は負の数の左シフト (C++17 では未定義、C++20 からは定義された動作。GCC と Clang は算術シフトとして扱う) を
# 音の計算に使うので、UBSan のビルドでもこれだけは調べない (Munt のソースは直さない)
if(CMAKE_CXX_FLAGS MATCHES "undefined")
  target_compile_options(mt32emu PRIVATE -fno-sanitize=shift-base)
endif()

# SC-55mkII の音源 Nuked-SC55 (external/nuked-sc55、GPL 2 以降)。SDL の部分を除いたもの (external/nuked-sc55 の
# ファイルの先頭に変えたところを書いた)。SDL のヘッダのかわりに src/platform/sc55_shim を使う。
# Nuked-SC55 の中の警告は出さず、printf は nuked_quiet.h で黙らせる。重いので -O3 にする (Pi 5 で 1.6 倍が 1.9 倍になった)
set(NUKED_SRC ${CMAKE_SOURCE_DIR}/external/nuked-sc55/src)
add_library(nukedsc55 STATIC ${NUKED_SRC}/mcu.cpp ${NUKED_SRC}/mcu_interrupt.cpp ${NUKED_SRC}/mcu_opcodes.cpp
  ${NUKED_SRC}/mcu_timer.cpp ${NUKED_SRC}/pcm.cpp ${NUKED_SRC}/submcu.cpp)
target_include_directories(nukedsc55 PUBLIC ${NUKED_SRC} ${CMAKE_SOURCE_DIR}/src/platform/sc55_shim)
target_compile_options(nukedsc55 PRIVATE -w -O3 -fno-exceptions -fno-rtti
  -include ${CMAKE_SOURCE_DIR}/src/platform/sc55_shim/nuked_quiet.h)
# Nuked-SC55 は負の数の左シフトを計算に使う (Munt と同じく、UBSan のビルドでもこれだけは調べない)
if(CMAKE_CXX_FLAGS MATCHES "undefined")
  target_compile_options(nukedsc55 PRIVATE -fno-sanitize=shift-base)
endif()

# MIDI の音源: SoundFont (TinySoundFont、external/tinysoundfont)、MT-32 (Munt)、SC-55mkII (Nuked-SC55)。
# x68k と同じく例外と RTTI なしでビルドする
add_library(midisynth STATIC src/platform/sf2_synth.cpp src/platform/mt32_synth.cpp src/platform/sc55_synth.cpp)
target_include_directories(midisynth PUBLIC src)
target_compile_options(midisynth PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
target_link_libraries(midisynth mt32emu nukedsc55)

# MIDI ボード (YM3802) と音源。ステートの書き換えと乱数の差分試験は、未定義の動作でも止まるビルドでも確かめる:
#   cmake -S . -B build/san -DCMAKE_BUILD_TYPE=Debug \
#     "-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all" \
#     "-DCMAKE_C_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all" \
#     -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined
#   cmake --build build/san --target midi_test && build/san/midi_test
add_executable(midi_test tests/unit/midi_test.cpp)
target_link_libraries(midi_test x68k midisynth Threads::Threads)
target_compile_options(midi_test PRIVATE -Wall -Wextra)
add_test(NAME midi_test COMMAND midi_test)
# MT-32 の音源 (Munt)。ROM がなくても通る。本物の ROM で鳴ることも見るときは、環境変数で ROM を渡す:
#   PIX68K_MT32_CTRL=mt32_ctrl_1_07.rom PIX68K_MT32_PCM=mt32_pcm.rom
#   PIX68K_CM32L_CTRL=cm32l_ctrl_1_02.rom PIX68K_CM32L_PCM=cm32l_pcm.rom build/mt32_test
# midi_test と同じく、ASan / UBSan のビルド (上の手順) でも確かめる。midi_test と mt32_test には、ログ用の数をほかのスレッドから
# 読む試験があるので、-DCMAKE_CXX_FLAGS=-fsanitize=thread のビルドでも確かめる
add_executable(mt32_test tests/unit/mt32_test.cpp)
target_link_libraries(mt32_test x68k midisynth Threads::Threads)
target_compile_options(mt32_test PRIVATE -Wall -Wextra)
add_test(NAME mt32_test COMMAND mt32_test)
# SC-55mkII の音源 (Nuked-SC55)。ROM がなくても通る。本物の ROM で鳴ることも見るときは、ROM のディレクトリを渡す:
#   PIX68K_SC55_ROM=sc55mk2 build/sc55_test
# midi_test と同じく、ASan / UBSan のビルド (上の手順) でも確かめる。非同期で pump() を別のスレッドから呼ぶ試験があるので、
# ROM を渡して -DCMAKE_CXX_FLAGS=-fsanitize=thread のビルドでも確かめる
add_executable(sc55_test tests/unit/sc55_test.cpp)
target_link_libraries(sc55_test x68k midisynth Threads::Threads)
target_compile_options(sc55_test PRIVATE -Wall -Wextra)
add_test(NAME sc55_test COMMAND sc55_test)
# UART から実機の MIDI 音源に送る部分 (platform/uart_midi.h)。midi_test と同じく、ASan / UBSan のビルドでも確かめる
add_executable(uart_midi_test tests/unit/uart_midi_test.cpp)
target_include_directories(uart_midi_test PRIVATE src)
target_link_libraries(uart_midi_test Threads::Threads)
target_compile_options(uart_midi_test PRIVATE -Wall -Wextra)
add_test(NAME uart_midi_test COMMAND uart_midi_test)
set_tests_properties(uart_midi_test PROPERTIES TIMEOUT 300) # スレッドが進まなくなっても、止まらない
# USB MIDI の機器に送る部分 (platform/usb_midi.h、#649): バイト列からパケットへの変換、速さ、抜き差し。USB の転送は偽物
add_executable(usb_midi_test tests/unit/usb_midi_test.cpp)
target_include_directories(usb_midi_test PRIVATE src)
target_link_libraries(usb_midi_test Threads::Threads)
target_compile_options(usb_midi_test PRIVATE -Wall -Wextra)
add_test(NAME usb_midi_test COMMAND usb_midi_test)
set_tests_properties(usb_midi_test PROPERTIES TIMEOUT 600) # 同じ。混んだ機械では、正しく動いていても 2 分ほどかかる (#746)
# 外の音源に送る MIDI が、音のバッファの増減と音切れに付いていくか (platform/playout_clock.h、#649)。音は本物の Sound で作る
add_executable(midi_follow_test tests/unit/midi_follow_test.cpp)
target_link_libraries(midi_follow_test x68k)
target_compile_options(midi_follow_test PRIVATE -Wall -Wextra)
add_test(NAME midi_follow_test COMMAND midi_follow_test)
# ベアメタル版で Munt が使う数学の関数など (baremetal/munt_libc.cpp) をホストの libm と比べ、Munt の表が同じになるかを
# 見る。munt_libc.cpp は AArch64 の命令を使うので、AArch64 のホストだけ
if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64|ARM64")
  add_executable(munt_libc_test tests/unit/munt_libc_test.cpp tests/unit/munt_libc_host.cpp tests/unit/munt_libc_tables.cpp)
  target_link_libraries(munt_libc_test mt32emu)
  # 表は baremetal/shim_munt の <cmath> でビルドする
  set_source_files_properties(tests/unit/munt_libc_tables.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/baremetal/shim_munt" COMPILE_OPTIONS "-w")
  add_test(NAME munt_libc_test COMMAND munt_libc_test)
endif()
# ベアメタル版の memcpy() / memset() (baremetal/mem_fast.cpp) を、名前を変えてホストでビルドして試験する
add_executable(mem_fast_test tests/unit/mem_fast_test.cpp)
target_compile_options(mem_fast_test PRIVATE -Wall -Wextra)
add_test(NAME mem_fast_test COMMAND mem_fast_test)
# ベアメタル版のビルドの最後の検査 (tools/baremetal_hot_mem.sh) を、逆アセンブルの例を渡して試験する
add_test(NAME baremetal_hot_mem_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/baremetal_hot_mem_test.sh
  ${CMAKE_SOURCE_DIR}/tools/baremetal_hot_mem.sh)

add_executable(x68k_test tests/unit/x68k_test.cpp)
target_link_libraries(x68k_test x68k)
add_test(NAME x68k_test COMMAND x68k_test)
# X68030 の構成のメモリマップ、CPU の選び方、バスエラー
add_executable(x68030_map_test tests/unit/x68030_map_test.cpp)
target_link_libraries(x68030_map_test x68k)
add_test(NAME x68030_map_test COMMAND x68030_map_test)
add_test(NAME x68030_map_test_yac68k COMMAND x68030_map_test --yac68k)
add_executable(boards_test tests/unit/boards_test.cpp)
target_link_libraries(boards_test x68k)
add_test(NAME boards_test COMMAND boards_test)
# 68030 / 68060 で、MFP と OPM のタイマの割り込みが、要求の出た命令の切れ目で届くこと
add_executable(timer_irq_test tests/unit/timer_irq_test.cpp)
target_link_libraries(timer_irq_test x68k)
target_compile_options(timer_irq_test PRIVATE -Wall -Wextra)
add_test(NAME timer_irq_test COMMAND timer_irq_test)
set_tests_properties(timer_irq_test PROPERTIES SKIP_RETURN_CODE 77) # 68030 / 68060 のコアがないビルド
add_test(NAME timer_irq_test_yac68k COMMAND timer_irq_test --yac68k)
set_tests_properties(timer_irq_test_yac68k PROPERTIES SKIP_RETURN_CODE 77)
add_executable(bus_wait_test tests/unit/bus_wait_test.cpp)
target_link_libraries(bus_wait_test x68k)
target_compile_options(bus_wait_test PRIVATE -Wall -Wextra)
add_test(NAME bus_wait_test COMMAND bus_wait_test)
add_executable(neptune_test tests/unit/neptune_test.cpp)
target_link_libraries(neptune_test x68k Threads::Threads)
target_compile_options(neptune_test PRIVATE -Wall -Wextra)
target_compile_definitions(neptune_test PRIVATE PIX68K_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME neptune_test COMMAND neptune_test)

add_executable(video_test tests/unit/video_test.cpp)
target_link_libraries(video_test x68k)
add_test(NAME video_test COMMAND video_test)
add_executable(video_regs_test tests/unit/video_regs_test.cpp)
target_link_libraries(video_regs_test x68k)
add_test(NAME video_regs_test COMMAND video_regs_test)
add_executable(crtc_op_test tests/unit/crtc_op_test.cpp)
target_link_libraries(crtc_op_test x68k)
add_test(NAME crtc_op_test COMMAND crtc_op_test)
add_executable(gvram_word_test tests/unit/gvram_word_test.cpp)
target_link_libraries(gvram_word_test x68k)
add_test(NAME gvram_word_test COMMAND gvram_word_test)

add_executable(line_listener_test tests/unit/line_listener_test.cpp)
target_link_libraries(line_listener_test x68k)
target_compile_options(line_listener_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME line_listener_test COMMAND line_listener_test)
add_executable(contrast_test tests/unit/contrast_test.cpp)
target_link_libraries(contrast_test x68k)
target_compile_definitions(contrast_test PRIVATE PIX68K_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(contrast_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME contrast_test COMMAND contrast_test)
# 立体視端子のシャッター ($E8E003 の bit1-0、#541): 書き込みが Video と合成するコアに届くこと
add_executable(stereo_port_test tests/unit/stereo_port_test.cpp)
target_link_libraries(stereo_port_test x68k)
target_compile_options(stereo_port_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME stereo_port_test COMMAND stereo_port_test)

# 画面の合成 (Renderer) だけの速さを測る (テストではない)。場面は tests/bench/video_bench.cpp の先頭の表
set(VIDEO_BENCH_SOURCES tests/bench/video_bench.cpp)
add_executable(video_bench ${VIDEO_BENCH_SOURCES})
target_link_libraries(video_bench PRIVATE x68k)

# X68000 全体の速さと内訳を測る (テストではない)。Pi では tests/bench/machine_bench.cpp の先頭の手順でビルドする
find_package(Threads REQUIRED)
add_executable(machine_bench tests/bench/machine_bench.cpp)
target_link_libraries(machine_bench x68k Threads::Threads)
target_compile_options(machine_bench PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
# -s の値が正しくなければ、ROM を読む前に止まる (止まらずに動き続けないか)
foreach(v 0 -1 abc inf nan 1x 1e-9)
  add_test(NAME machine_bench_bad_seconds_${v} COMMAND machine_bench -s ${v} idle)
  set_tests_properties(machine_bench_bad_seconds_${v} PROPERTIES PASS_REGULAR_EXPRESSION "-s: want seconds" TIMEOUT 10)
endforeach()

# SoundFont の MIDI 音源の速さを測る (テストではない)。Pi では tests/bench/midi_bench.cpp の先頭の手順でビルドする
add_executable(midi_bench tests/bench/midi_bench.cpp)
target_link_libraries(midi_bench midisynth)
# MT-32 の音源 (Munt) の速さを測る (テストではない。ROM を渡す)。Pi では tests/bench/mt32_bench.cpp の先頭の手順でビルドする
add_executable(mt32_bench tests/bench/mt32_bench.cpp)
target_link_libraries(mt32_bench midisynth)
# SC-55mkII の音源 (Nuked-SC55) の速さを測る (テストではない。ROM のディレクトリを渡す)。Pi では
# tests/bench/sc55_bench.cpp の先頭の手順でビルドする
add_executable(sc55_bench tests/bench/sc55_bench.cpp)
target_link_libraries(sc55_bench midisynth)

# OPM の合成の速さを測る (テストではない)。Pi では tests/bench/opm_bench.cpp の先頭の手順でビルドする
add_executable(opm_bench tests/bench/opm_bench.cpp)
target_link_libraries(opm_bench x68k)
# まーきゅりーゆにっとの YMF288 の合成の速さを測る (テストではない)
add_executable(opn3_bench tests/bench/opn3_bench.cpp)
target_link_libraries(opn3_bench x68k)

add_executable(fdc_test tests/unit/fdc_test.cpp)
target_link_libraries(fdc_test x68k)
add_test(NAME fdc_test COMMAND fdc_test)
# FUK (USB でつなぐ実物の FDC と FDD。x68k/fuk.h) を、手順を真似る偽物の装置 (tests/unit/fuk_fake.h) で確かめる
add_executable(fuk_test tests/unit/fuk_test.cpp)
target_link_libraries(fuk_test x68k Threads::Threads)
target_compile_options(fuk_test PRIVATE -Wall -Wextra)
add_test(NAME fuk_test COMMAND fuk_test)
add_executable(fuk_reader_test tests/unit/fuk_reader_test.cpp)
target_link_libraries(fuk_reader_test x68k)
target_compile_options(fuk_reader_test PRIVATE -Wall -Wextra)
add_test(NAME fuk_reader_test COMMAND fuk_reader_test)
add_executable(keyboard_test tests/unit/keyboard_test.cpp)
target_link_libraries(keyboard_test x68k)
add_test(NAME keyboard_test COMMAND keyboard_test)
add_executable(sram_file_test tests/unit/sram_file_test.cpp)
target_link_libraries(sram_file_test x68k)
add_test(NAME sram_file_test COMMAND sram_file_test)
add_executable(opm_test tests/unit/opm_test.cpp)
target_link_libraries(opm_test x68k)
add_test(NAME opm_test COMMAND opm_test)
# OPM の LFO とノイズの波形、周波数、深さ
add_executable(opm_lfo_test tests/unit/opm_lfo_test.cpp)
target_link_libraries(opm_lfo_test x68k)
add_test(NAME opm_lfo_test COMMAND opm_lfo_test)
add_executable(opn3_test tests/unit/opn3_test.cpp)
target_link_libraries(opn3_test x68k)
add_test(NAME opn3_test COMMAND opn3_test)
add_executable(adpcm_test tests/unit/adpcm_test.cpp)
target_link_libraries(adpcm_test x68k)
add_test(NAME adpcm_test COMMAND adpcm_test)
add_executable(audio_trim_test tests/unit/audio_trim_test.cpp)
target_link_libraries(audio_trim_test x68k)
add_test(NAME audio_trim_test COMMAND audio_trim_test)
add_executable(audio_discard_test tests/unit/audio_discard_test.cpp)
target_link_libraries(audio_discard_test x68k)
add_test(NAME audio_discard_test COMMAND audio_discard_test)
foreach(t scc_test mouse_test ppi_test)
  add_executable(${t} tests/unit/${t}.cpp)
  target_link_libraries(${t} x68k)
  target_compile_options(${t} PRIVATE -Wall -Wextra)
  add_test(NAME ${t} COMMAND ${t})
endforeach()
# ホスト版の RS-232C の TCP (SDL2 は使わないので、ホスト版を作らないときも試す)。Windows は Winsock (ws2_32) を使う
add_executable(host_serial_test tests/unit/host_serial_test.cpp host/host_serial.cpp)
target_include_directories(host_serial_test PRIVATE host src)
target_link_libraries(host_serial_test x68k Threads::Threads)
if(WIN32)
  target_link_libraries(host_serial_test ws2_32)
endif()
target_compile_options(host_serial_test PRIVATE -Wall -Wextra)
add_test(NAME host_serial_test COMMAND host_serial_test)
set_tests_properties(host_serial_test PROPERTIES TIMEOUT 300) # 失敗したときの待ちが積み重なっても、止まらない
# ホスト版の MIDI の行き先 midi_out=host (host/host_midi.cpp) が使う OS の MIDI の API: Windows は WinMM (midiOut*、
# timeBeginPeriod)、macOS は CoreMIDI、Linux は ALSA のシーケンサ (libasound がなければ、使えないと知らせるだけになる)
if(NOT WIN32 AND NOT APPLE)
  find_package(ALSA)
endif()
function(pix68k_host_midi target)
  if(WIN32)
    target_link_libraries(${target} winmm)
  elseif(APPLE)
    target_link_libraries(${target} "-framework CoreMIDI" "-framework CoreFoundation")
  elseif(ALSA_FOUND)
    target_compile_definitions(${target} PRIVATE PIX68K_HAVE_ALSA)
    target_include_directories(${target} PRIVATE ${ALSA_INCLUDE_DIRS})
    target_link_libraries(${target} ${ALSA_LIBRARIES})
  endif()
endfunction()
# デバイスは偽物に差し替えて試す
add_executable(host_midi_test tests/unit/host_midi_test.cpp host/host_midi.cpp)
target_include_directories(host_midi_test PRIVATE host src tests/unit)
target_link_libraries(host_midi_test Threads::Threads)
pix68k_host_midi(host_midi_test)
target_compile_options(host_midi_test PRIVATE -Wall -Wextra)
add_test(NAME host_midi_test COMMAND host_midi_test)
# ホスト版のファイルの道具 (あれば失敗する名前の変更。「Save as new」で使う)
add_executable(host_file_test tests/unit/host_file_test.cpp host/host_file.cpp)
target_include_directories(host_file_test PRIVATE host tests/unit)
target_compile_options(host_file_test PRIVATE -Wall -Wextra)
add_test(NAME host_file_test COMMAND host_file_test)
# ホスト版の FUK のシリアルポートの口 (pty、Windows では名前付きパイプの先に偽物の装置を置く) と、ベアメタル版のリング
add_executable(host_fuk_test tests/unit/host_fuk_test.cpp host/host_fuk.cpp)
target_include_directories(host_fuk_test PRIVATE host src tests/unit)
target_link_libraries(host_fuk_test x68k Threads::Threads)
target_compile_options(host_fuk_test PRIVATE -Wall -Wextra)
add_test(NAME host_fuk_test COMMAND host_fuk_test)
# USB の CYBER STICK (platform/cyber_usb.h。#591)
add_executable(cyber_usb_test tests/unit/cyber_usb_test.cpp)
target_include_directories(cyber_usb_test PRIVATE src ${YAC68K_INCLUDE_DIRS} tests/unit)
target_compile_options(cyber_usb_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME cyber_usb_test COMMAND cyber_usb_test)
# ホスト版の Neptune-X の NAT (SDL2 は使わない)
add_executable(host_nat_test tests/unit/host_nat_test.cpp host/host_nat.cpp)
target_include_directories(host_nat_test PRIVATE host src)
target_link_libraries(host_nat_test x68k)
if(WIN32)
  target_link_libraries(host_nat_test ws2_32 iphlpapi) # Winsock と、DNS サーバを調べる GetNetworkParams()
endif()
target_compile_options(host_nat_test PRIVATE -Wall -Wextra)
add_test(NAME host_nat_test COMMAND host_nat_test)
set_tests_properties(host_nat_test PROPERTIES TIMEOUT 120) # 試験が失敗してソケットを待ち続けても、止まらない
add_executable(input_map_test tests/unit/input_map_test.cpp)
target_include_directories(input_map_test PRIVATE src ${YAC68K_INCLUDE_DIRS})
target_compile_options(input_map_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME input_map_test COMMAND input_map_test)
# USB の記述子の読み取り
add_executable(usb_hid_parse_test tests/unit/usb_hid_parse_test.cpp)
target_include_directories(usb_hid_parse_test PRIVATE src ${YAC68K_INCLUDE_DIRS})
target_compile_options(usb_hid_parse_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME usb_hid_parse_test COMMAND usb_hid_parse_test)
# テスト画面のキーのログ (platform/key_log.h。#360)
add_executable(key_log_test tests/unit/key_log_test.cpp)
target_include_directories(key_log_test PRIVATE src)
target_compile_options(key_log_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME key_log_test COMMAND key_log_test)
add_executable(pad_map_test tests/unit/pad_map_test.cpp)
target_include_directories(pad_map_test PRIVATE src ${YAC68K_INCLUDE_DIRS})
target_compile_options(pad_map_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME pad_map_test COMMAND pad_map_test)
add_executable(pad_setup_test tests/unit/pad_setup_test.cpp)
target_include_directories(pad_setup_test PRIVATE src ${YAC68K_INCLUDE_DIRS})
target_compile_options(pad_setup_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME pad_setup_test COMMAND pad_setup_test)
add_executable(interval_handoff_test tests/unit/interval_handoff_test.cpp)
target_include_directories(interval_handoff_test PRIVATE src)
target_link_libraries(interval_handoff_test Threads::Threads)
target_compile_options(interval_handoff_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME interval_handoff_test COMMAND interval_handoff_test)
# 合成するコアが使った時間の統計の受け渡し (ベアメタル版の 10 秒ごとのログの core 2 / core 3 の行)
add_executable(core_work_test tests/unit/core_work_test.cpp)
target_include_directories(core_work_test PRIVATE src)
target_link_libraries(core_work_test Threads::Threads)
target_compile_options(core_work_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME core_work_test COMMAND core_work_test)
add_executable(vsync_lock_test tests/unit/vsync_lock_test.cpp)
target_include_directories(vsync_lock_test PRIVATE src)
target_compile_options(vsync_lock_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME vsync_lock_test COMMAND vsync_lock_test)
# HDMI の周期の切り替え (hdmi_rate=auto、#504): timings の計算と、切り替えるかの判定
add_executable(hdmi_rate_test tests/unit/hdmi_rate_test.cpp)
target_include_directories(hdmi_rate_test PRIVATE src)
target_compile_options(hdmi_rate_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME hdmi_rate_test COMMAND hdmi_rate_test)
# Pi 5 で HDMI のモードを pix68k が設定するときの計算
add_executable(hdmi_mode_test tests/unit/hdmi_mode_test.cpp)
target_include_directories(hdmi_mode_test PRIVATE src)
target_compile_definitions(hdmi_mode_test PRIVATE PIX68K_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(hdmi_mode_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME hdmi_mode_test COMMAND hdmi_mode_test)
# そのときの、フレームバッファ 2 枚の切り替え
add_executable(hdmi_flip_test tests/unit/hdmi_flip_test.cpp)
target_include_directories(hdmi_flip_test PRIVATE src)
target_compile_options(hdmi_flip_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME hdmi_flip_test COMMAND hdmi_flip_test)
add_executable(scdc_watch_test tests/unit/scdc_watch_test.cpp)
target_include_directories(scdc_watch_test PRIVATE src)
target_compile_options(scdc_watch_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME scdc_watch_test COMMAND scdc_watch_test)
add_executable(flip_stop_test tests/unit/flip_stop_test.cpp)
target_include_directories(flip_stop_test PRIVATE src)
target_compile_options(flip_stop_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME flip_stop_test COMMAND flip_stop_test)
add_executable(firmware_query_test tests/unit/firmware_query_test.cpp)
target_include_directories(firmware_query_test PRIVATE src)
target_compile_options(firmware_query_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME firmware_query_test COMMAND firmware_query_test)
# Pi 5 の HDMI の周期を変える手順 (レジスタと時刻は偽物)
add_executable(hdmi_period_pi5_test tests/unit/hdmi_period_pi5_test.cpp)
target_include_directories(hdmi_period_pi5_test PRIVATE src)
target_compile_options(hdmi_period_pi5_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME hdmi_period_pi5_test COMMAND hdmi_period_pi5_test)
add_executable(frame_handoff_test tests/unit/frame_handoff_test.cpp)
target_include_directories(frame_handoff_test PRIVATE src)
target_link_libraries(frame_handoff_test Threads::Threads)
target_compile_options(frame_handoff_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME frame_handoff_test COMMAND frame_handoff_test)
# 比べる 2 つのバッファの番地を離す計算 (#713)
add_executable(buffer_spread_test tests/unit/buffer_spread_test.cpp)
target_include_directories(buffer_spread_test PRIVATE src)
target_compile_options(buffer_spread_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME buffer_spread_test COMMAND buffer_spread_test)
add_executable(frame_scale_test tests/unit/frame_scale_test.cpp)
target_include_directories(frame_scale_test PRIVATE src)
target_compile_options(frame_scale_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME frame_scale_test COMMAND frame_scale_test)
# 同じ試験を、16 バイトのベクトルを使わない書き方で (NEON のない Raspberry Pi Zero / Pi 1 の ARM1176 と同じコードを確かめる。#432)
add_executable(frame_scale_scalar_test tests/unit/frame_scale_test.cpp)
target_include_directories(frame_scale_scalar_test PRIVATE src)
target_compile_definitions(frame_scale_scalar_test PRIVATE PIX68K_FRAME_NO_VECTOR)
target_compile_options(frame_scale_scalar_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME frame_scale_scalar_test COMMAND frame_scale_scalar_test)
# 左右の目の絵を左右に並べる (stereo=sbs、#541)
add_executable(stereo_sbs_test tests/unit/stereo_sbs_test.cpp)
target_include_directories(stereo_sbs_test PRIVATE src ${YAC68K_INCLUDE_DIRS})
target_compile_options(stereo_sbs_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME stereo_sbs_test COMMAND stereo_sbs_test)
add_executable(crt_effect_test tests/unit/crt_effect_test.cpp)
target_include_directories(crt_effect_test PRIVATE src)
target_compile_options(crt_effect_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME crt_effect_test COMMAND crt_effect_test)
# 同じ試験を、NEON の命令を使わない書き方で (aarch64 のホストでも、ほかの CPU と同じコードを確かめる)
add_executable(crt_effect_scalar_test tests/unit/crt_effect_test.cpp)
target_include_directories(crt_effect_scalar_test PRIVATE src)
target_compile_definitions(crt_effect_scalar_test PRIVATE PIX68K_CRT_NO_NEON)
target_compile_options(crt_effect_scalar_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME crt_effect_scalar_test COMMAND crt_effect_scalar_test)

# video_filter=arcade_crt (platform/crt_arcade.h)。aarch64 では FP16 の命令があればそれを使う版、x86_64 では CPU が対応して
# いれば AVX2 の版、scalar は固定小数の版
# Windows の GCC は、AVX の値をスタックに退避するときの揃え (32 バイト) を守らないことがあるので、揃えを要らない命令にする。
# 使えないアセンブラ (binutils 2.38 より前など) では、AVX2 の版を入れない (arcade_crt は選べないまま)
if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag(-Wa,-muse-unaligned-vector-move PIX68K_HAS_UNALIGNED_VECTOR_MOVE)
  if(PIX68K_HAS_UNALIGNED_VECTOR_MOVE)
    set(PIX68K_AVX_OPTIONS -Wa,-muse-unaligned-vector-move)
  else()
    set(PIX68K_AVX_OPTIONS -DPIX68K_ARCADE_CRT_NO_AVX2)
  endif()
endif()
add_executable(crt_arcade_test tests/unit/crt_arcade_test.cpp)
target_include_directories(crt_arcade_test PRIVATE src)
target_compile_options(crt_arcade_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti ${PIX68K_AVX_OPTIONS})
target_link_libraries(crt_arcade_test Threads::Threads)
add_test(NAME crt_arcade_test COMMAND crt_arcade_test)
# AVX2、FMA、F16C のどれかがない CPU と、OS が AVX に対応していない (OSXSAVE が 0 の) ときは固定小数の版になり、AVX の命令を
# 1 つも使わない。QEMU は、持たない命令を実行すると止まる。QEMU のユーザーモードがあるときだけ試す
# (QEMU が AVX2 を実行できるのは 7.2 から。クロスビルドでは、動かすのに要るライブラリがないことがあるので試さない)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64" AND NOT CMAKE_CROSSCOMPILING)
  find_program(PIX68K_QEMU_X86_64 qemu-x86_64)
  set(qemu_version 0)
  if(PIX68K_QEMU_X86_64)
    execute_process(COMMAND ${PIX68K_QEMU_X86_64} --version OUTPUT_VARIABLE qemu_out ERROR_QUIET)
    if(qemu_out MATCHES "version ([0-9]+\\.[0-9]+)")
      set(qemu_version ${CMAKE_MATCH_1})
    endif()
  endif()
  if(qemu_version VERSION_GREATER_EQUAL 7.2)
    add_test(NAME crt_arcade_cpu_test COMMAND sh -c "set -e; t='$<TARGET_FILE:crt_arcade_test>'; '${PIX68K_QEMU_X86_64}' -cpu Haswell \"$t\" floating; for c in Nehalem Haswell,-avx2 Haswell,-fma Haswell,-f16c Haswell,-xsave; do echo \"== $c\"; '${PIX68K_QEMU_X86_64}' -cpu $c \"$t\" fixed; done")
  endif()
endif()
# 1 枚の絵に掛けて PPM に出す道具 (見た目と時間を見る。試験では動かさない)
add_executable(crt_arcade_ppm tools/crt_arcade_ppm.cpp)
target_include_directories(crt_arcade_ppm PRIVATE src)
target_compile_options(crt_arcade_ppm PRIVATE ${PIX68K_AVX_OPTIONS})
target_link_libraries(crt_arcade_ppm Threads::Threads)
# ほかの CPU では crt_arcade_test が同じ固定小数の版になるので、作らない
if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64|x86_64|AMD64")
  add_executable(crt_arcade_scalar_test tests/unit/crt_arcade_test.cpp)
  target_include_directories(crt_arcade_scalar_test PRIVATE src)
  target_compile_definitions(crt_arcade_scalar_test PRIVATE PIX68K_CRT_NO_NEON PIX68K_ARCADE_CRT_NO_AVX2)
  target_compile_options(crt_arcade_scalar_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
  target_link_libraries(crt_arcade_scalar_test Threads::Threads)
  add_test(NAME crt_arcade_scalar_test COMMAND crt_arcade_scalar_test)
endif()
add_executable(bezel_test tests/unit/bezel_test.cpp)
target_include_directories(bezel_test PRIVATE src)
target_compile_options(bezel_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME bezel_test COMMAND bezel_test)

# Linux のホスト版の midi_out=host の時刻の計算 (host/alsa_midi_clock.h)。ALSA は使わない
add_executable(alsa_midi_clock_test tests/unit/alsa_midi_clock_test.cpp)
target_compile_options(alsa_midi_clock_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME alsa_midi_clock_test COMMAND alsa_midi_clock_test)

add_executable(osd_test tests/unit/osd_test.cpp)
target_include_directories(osd_test PRIVATE src)
target_compile_options(osd_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME osd_test COMMAND osd_test)

# 画面の右下の、各コアとメモリの使用率のバー (platform/osd_bars.h。#239)
add_executable(osd_bars_test tests/unit/osd_bars_test.cpp)
target_include_directories(osd_bars_test PRIVATE src)
target_compile_options(osd_bars_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME osd_bars_test COMMAND osd_bars_test)

# 音の DMA の割り込みで、バッファを埋めるかを決める所 (platform/dma_refill.h、#296)
add_executable(dma_refill_test tests/unit/dma_refill_test.cpp)
target_include_directories(dma_refill_test PRIVATE src)
target_compile_options(dma_refill_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME dma_refill_test COMMAND dma_refill_test)

# USB の音の出力の、機種によらない部分 (platform/usb_audio.h、#650)
add_executable(usb_audio_test tests/unit/usb_audio_test.cpp)
target_include_directories(usb_audio_test PRIVATE src)
target_compile_options(usb_audio_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME usb_audio_test COMMAND usb_audio_test)
# 同じ試験を ASan / UBSan で動かす (ディスクリプタを乱数で壊す試験は、範囲の外を読まないことをこれで確かめる)
# ASan を使えない環境と、全体を -fsanitize= でビルドするときは作らない
include(CheckCXXSourceRuns)
set(CMAKE_REQUIRED_FLAGS "-fsanitize=address,undefined")
if(NOT CMAKE_CROSSCOMPILING AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=")
  check_cxx_source_runs("int main() { return 0; }" PIX68K_HAS_ASAN)
endif()
unset(CMAKE_REQUIRED_FLAGS)
if(PIX68K_HAS_ASAN)
  add_executable(usb_audio_asan_test tests/unit/usb_audio_test.cpp)
  target_include_directories(usb_audio_asan_test PRIVATE src)
  target_compile_options(usb_audio_asan_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti -g -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_link_options(usb_audio_asan_test PRIVATE -fsanitize=address,undefined)
  add_test(NAME usb_audio_asan_test COMMAND usb_audio_asan_test)
endif()
# 壊れた pix68k.cfg と profile.sel を読ませる試験。上と同じく ASan / UBSan でも動かす
add_executable(config_garbage_test tests/unit/config_garbage_test.cpp)
target_link_libraries(config_garbage_test x68k)
target_compile_options(config_garbage_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME config_garbage_test COMMAND config_garbage_test)
if(PIX68K_HAS_ASAN)
  add_executable(config_garbage_asan_test tests/unit/config_garbage_test.cpp)
  target_link_libraries(config_garbage_asan_test x68k)
  target_compile_options(config_garbage_asan_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti -g -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_link_options(config_garbage_asan_test PRIVATE -fsanitize=address,undefined)
  add_test(NAME config_garbage_asan_test COMMAND config_garbage_asan_test)
endif()
# 起動にかかわる書き換えの警告 (platform/boot_warn.h)
add_executable(boot_warn_test tests/unit/boot_warn_test.cpp)
target_include_directories(boot_warn_test PRIVATE src)
target_link_libraries(boot_warn_test x68k)
target_compile_options(boot_warn_test PRIVATE -Wall -Wextra)
add_test(NAME boot_warn_test COMMAND boot_warn_test)

# 画面の左上のメッセージ (platform/osd_message.h。POST /message)
add_executable(osd_message_test tests/unit/osd_message_test.cpp)
target_include_directories(osd_message_test PRIVATE src)
target_compile_options(osd_message_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME osd_message_test COMMAND osd_message_test)
add_executable(fan_curve_test tests/unit/fan_curve_test.cpp)
target_include_directories(fan_curve_test PRIVATE src)
target_compile_options(fan_curve_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME fan_curve_test COMMAND fan_curve_test)
# コアのスタックの使用量 (#723)
add_executable(stack_watch_test tests/unit/stack_watch_test.cpp)
target_include_directories(stack_watch_test PRIVATE src)
target_compile_options(stack_watch_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME stack_watch_test COMMAND stack_watch_test)
# カウンタの us への換算 (#571): Circle の元の式があふれる約 95 時間 (54MHz) を過ぎても正しく、単調に増えること
add_executable(counter_ticks_test tests/unit/counter_ticks_test.cpp)
target_include_directories(counter_ticks_test PRIVATE src)
target_compile_options(counter_ticks_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME counter_ticks_test COMMAND counter_ticks_test)
add_executable(event_stream_test tests/unit/event_stream_test.cpp)
target_include_directories(event_stream_test PRIVATE src)
target_compile_options(event_stream_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME event_stream_test COMMAND event_stream_test)
add_executable(sample_clock_test tests/unit/sample_clock_test.cpp)
target_include_directories(sample_clock_test PRIVATE src)
target_compile_options(sample_clock_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME sample_clock_test COMMAND sample_clock_test)
add_executable(key_tracker_test tests/unit/key_tracker_test.cpp)
target_include_directories(key_tracker_test PRIVATE src)
target_compile_options(key_tracker_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME key_tracker_test COMMAND key_tracker_test)

add_executable(key_remap_test tests/unit/key_remap_test.cpp)
target_link_libraries(key_remap_test x68k)
target_include_directories(key_remap_test PRIVATE src)
target_compile_options(key_remap_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME key_remap_test COMMAND key_remap_test)
add_executable(zuiki_kbd_test tests/unit/zuiki_kbd_test.cpp)
target_link_libraries(zuiki_kbd_test x68k)
target_include_directories(zuiki_kbd_test PRIVATE src)
target_compile_options(zuiki_kbd_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME zuiki_kbd_test COMMAND zuiki_kbd_test)

# 何台かの USB キーボードを合わせる処理と、Ctrl + Alt + Delete (ベアメタル版の再起動) の見分け方
add_executable(key_merge_test tests/unit/key_merge_test.cpp)
target_link_libraries(key_merge_test x68k)
target_include_directories(key_merge_test PRIVATE src)
target_compile_options(key_merge_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
# GCC (15 で確かめた) は、slot が 0 と決まった KeyMerger<2>::set() と KeyMerger<4>::set() の中身が同じになるので
# 1 つにまとめ (-fipa-icf)、KeyMerger<4> の関数が KeyMerger<2> の変数を触るとして -Warray-bounds の警告を出す。
# 触るのは slots_[0] だけで、範囲の外は読み書きしない (ASan / UBSan のビルドでも通る)。この試験だけ、まとめるのをやめる
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  target_compile_options(key_merge_test PRIVATE -fno-ipa-icf)
endif()
add_test(NAME key_merge_test COMMAND key_merge_test)

# tools/fetch_musashi.sh: 同時に動いても壊れない、失敗しても作りかけを残さない (通信はしない。にせの curl を使う)
add_test(NAME fetch_musashi_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/fetch_musashi_test.sh ${CMAKE_SOURCE_DIR}/tools/fetch_musashi.sh)

# ベアメタル版が、USB メモリのときの制限 (platform/boot_drive.h) を決まった入口から呼んでいること (ソースを見る)
add_test(NAME usb_guard_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/usb_guard_test.sh ${CMAKE_SOURCE_DIR})
# 実物のフロッピーディスクに書かないための仕組み (#286): Circle の USB-FDD のドライバの書き換え (tools/circle_ufd_patch.sh) の
# 結果と、ホスト版が読み取り専用で開いて書き戻さないこと
add_test(NAME real_floppy_guard_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/real_floppy_guard_test.sh ${CMAKE_SOURCE_DIR})
# Circle の USB シリアルのドライバの書き換え (tools/circle_fuk_patch.sh。#295): 足した関数が入ること、書き換える行がなければ失敗すること
# 配布物の README に書く「書き換える Circle のファイル」の一覧が、tools/build_baremetal.sh と同じか
add_test(NAME release_circle_list_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/release_circle_list_test.sh ${CMAKE_SOURCE_DIR})
add_test(NAME circle_fuk_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_fuk_patch_test.sh ${CMAKE_SOURCE_DIR})
# 音の DMA の割り込み処理の書き換え (tools/circle_dma_patch.sh、#296) が、狙った所に 1 回ずつ入ること
# (submodule の external/circle がなければ飛ばす)
add_test(NAME circle_dma_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_dma_patch_test.sh ${CMAKE_SOURCE_DIR})
set_tests_properties(circle_dma_patch_test PROPERTIES SKIP_RETURN_CODE 77)
# xHCI のアイソクロナス転送の書き換え (tools/circle_iso_patch.sh、#650)。足した関数を、偽物の Circle と合わせて動かす
add_test(NAME circle_iso_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_iso_patch_test.sh ${CMAKE_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
set_tests_properties(circle_iso_patch_test PROPERTIES SKIP_RETURN_CODE 77)
# 失敗する USB の装置 (#797): Argon ONE UP の USB 2.0 の口の書き換え (tools/circle_dwc2.patch) が、断られた要求で止まらないこと
add_test(NAME circle_dwc2_control_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_dwc2_control_test.sh ${CMAKE_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
set_tests_properties(circle_dwc2_control_test PROPERTIES SKIP_RETURN_CODE 77)
# 同じ書き換えの、DMA のバッファと、USB マウスのレポートの範囲
add_test(NAME circle_dwc2_transfer_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_dwc2_transfer_test.sh ${CMAKE_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
set_tests_properties(circle_dwc2_transfer_test PROPERTIES SKIP_RETURN_CODE 77)
# Pi 3 までの USB (#830): キーボードやゲームパッドの答えを、ハブが捨てる前に取りに行くこと (tools/circle_dwhci_patch.sh)
add_test(NAME circle_dwhci_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_dwhci_patch_test.sh ${CMAKE_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
set_tests_properties(circle_dwhci_patch_test PROPERTIES SKIP_RETURN_CODE 77)
# あとからつないだ USB の装置 (#308): Circle の書き換え (tools/circle_hotplug_patch.sh) が、つないでから待って探し直すこと
add_test(NAME circle_hotplug_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_hotplug_patch_test.sh ${CMAKE_SOURCE_DIR})
add_test(NAME circle_genet_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_genet_patch_test.sh ${CMAKE_SOURCE_DIR})
# ZUIKI X68000 Z のキーボード (#565): Circle の書き換え (tools/circle_kbd_patch.sh) が、つないだときの SetLEDs() を Z にだけ送らないこと
# FatFs の f_read() の書き換え (tools/fatfs_run_patch.sh、#801) が、f_read() だけに当たり、行が変わったら失敗すること
add_test(NAME fatfs_run_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/fatfs_run_patch_test.sh ${CMAKE_SOURCE_DIR})
add_test(NAME circle_kbd_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_kbd_patch_test.sh ${CMAKE_SOURCE_DIR})
# キーボードの音量のホットキー (#805): Circle の書き換え (tools/circle_hid_patch.sh) が当たること
add_test(NAME circle_hid_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_hid_patch_test.sh ${CMAKE_SOURCE_DIR})
# DualSense と DualShock 4 のタッチパッド (#736): Circle の書き換え (tools/circle_gamepad_patch.sh) で、レポートをそのまま読めること
add_test(NAME circle_gamepad_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_gamepad_patch_test.sh ${CMAKE_SOURCE_DIR})
# hdmi_mode=: Circle の書き換え (tools/circle_fb_patch.sh) が、pix68k の用意したフレームバッファを使うこと
add_test(NAME circle_fb_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_fb_patch_test.sh ${CMAKE_SOURCE_DIR})
# USB MIDI のドライバの書き換え (tools/circle_usbmidi_patch.sh。#649): 待たずに送る関数が入ること、書き換える行がなければ失敗すること
add_test(NAME circle_usbmidi_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_usbmidi_patch_test.sh ${CMAKE_SOURCE_DIR})
# 起動から約 95 時間で時刻が戻る (#571): Circle の書き換え (tools/circle_timer_patch.sh) が、AArch64 の時刻の換算を
# src/platform/counter_ticks.h に置き換えること。換算そのものは counter_ticks_test で確かめる
add_test(NAME circle_timer_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_timer_patch_test.sh ${CMAKE_SOURCE_DIR})
add_test(NAME circle_wlan_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_wlan_patch_test.sh ${CMAKE_SOURCE_DIR})
set_tests_properties(circle_wlan_patch_test PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME circle_xhci_cmd_patch_test COMMAND sh ${CMAKE_SOURCE_DIR}/tests/tools/circle_xhci_cmd_patch_test.sh ${CMAKE_SOURCE_DIR})
# 日本語を含むパスを、ホスト版と同じ C の関数で扱えること (Windows ではマニフェストで UTF-8 にしてある)
add_executable(utf8_path_test tests/unit/utf8_path_test.cpp)
target_include_directories(utf8_path_test PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_compile_options(utf8_path_test PRIVATE -Wall -Wextra)
pix68k_utf8(utf8_path_test)
add_test(NAME utf8_path_test COMMAND utf8_path_test)
add_executable(host_real_floppy_test tests/unit/host_real_floppy_test.cpp host/real_floppy_dev.cpp)
target_include_directories(host_real_floppy_test PRIVATE ${CMAKE_SOURCE_DIR}/host ${CMAKE_SOURCE_DIR}/tests/unit ${CMAKE_SOURCE_DIR}/src)
target_compile_options(host_real_floppy_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME host_real_floppy_test COMMAND host_real_floppy_test)

# pix68k.cfg の読み書きと項目の表 (platform/config_text.h、settings.h)、設定メニュー (platform/menu.h)、
# ベアメタル版のネットワークの口の部品 (platform/net_*.h、key_type.h)、読み書きするドライブの選び方 (platform/boot_drive.h)、
# 起動の組み合わせ (platform/boot_profile.h)、実物のフロッピーディスクドライブからの読み出し (platform/real_floppy.h)、
# Bluetooth の HID ホスト (platform/bt_host.h、bt_h4.h、bt_ds4.h、bt_dualsense.h。#525、#548)、内蔵のチップにファームウェアを読ませる手順 (platform/bt_bcm.h)
foreach(t config_test menu_test file_replace_test state_files_test net_test boot_drive_test boot_profile_test real_floppy_test display_select_test ts6bga_output_test sha256_test ufi_disk_test ufd_driver_test floppy_restore_test floppy_write_text_test wifi_config_test wifi_menu_test
          config_kernel_test update_rollback_test floppy_image_save_test mixer_test zip_entry_test ota_release_test ota_apply_test vnc_test bt_host_test bt_bcm_test bt_menu_test bt_keys_test sony_pad_test pad_ports_test touch_mouse_test ptp_mouse_test usb_load_test key_reread_test input_log_test volume_keys_test osd_volume_test output_volume_test)
  add_executable(${t} tests/unit/${t}.cpp)
  target_link_libraries(${t} x68k)
  target_compile_options(${t} PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
  add_test(NAME ${t} COMMAND ${t})
endforeach()

# Pi だけで更新する機能 (#438) のコードを PC で動かす ota_probe (tools/ota_probe/main.cpp)。ベアメタル版と同じ
# src/platform/ota_fetch.cpp、https_get.cpp と BearSSL (external/bearssl、MIT) を使い、TCP だけ POSIX のソケットにする。
# GitHub につなぐので、テストには足さない (ビルドだけして、コンパイルが通ることを確かめる)
if(NOT WIN32)
  enable_language(C)
  set(BEARSSL_DIR ${CMAKE_SOURCE_DIR}/external/bearssl)
  file(GLOB BEARSSL_SOURCES ${BEARSSL_DIR}/src/*.c ${BEARSSL_DIR}/src/*/*.c)
  add_library(bearssl STATIC ${BEARSSL_SOURCES})
  target_include_directories(bearssl PUBLIC ${BEARSSL_DIR}/inc PRIVATE ${BEARSSL_DIR}/src)
  target_compile_options(bearssl PRIVATE -w)
  add_executable(ota_probe tools/ota_probe/main.cpp src/platform/ota_fetch.cpp src/platform/https_get.cpp)
  target_include_directories(ota_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(ota_probe bearssl)
  target_compile_options(ota_probe PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
endif()

# Bluetooth のスタック (platform/bt_host.h、#525) を Linux の HCI のソケットにつないで、本物のゲームパッドで確かめる
# bt_probe (tools/bt_probe/main.cpp)。root の権限と Bluetooth のコントローラが要るので、テストには足さない (ビルドだけ)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(bt_probe tools/bt_probe/main.cpp)
  target_include_directories(bt_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_compile_options(bt_probe PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
endif()

# mDNS の答え方 (platform/mdns.h、#421) と Host: の .local
add_executable(mdns_test tests/unit/mdns_test.cpp)
target_link_libraries(mdns_test x68k)
target_compile_options(mdns_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME mdns_test COMMAND mdns_test)

# ベアメタル版の FatFs の設定 (tools/ffconf_patch.sh) で、日本語のファイル名を UTF-8 で読み書きできるか。
# Circle の FatFs をホストで動かす (submodule の external/circle がなければ作らない)
# (Windows では ff.h が windows.h を読み、そのマクロが pix68k のヘッダの名前とぶつかる。試験は ff.h を直接読まず、
# マクロを消す tests/unit/ff_host.h を通して読む)
set(FATFS_DIR ${CMAKE_SOURCE_DIR}/external/circle/addon/fatfs)
if(EXISTS ${FATFS_DIR}/ff.c)
  enable_language(C)
  # ff.h と ff.c は同じディレクトリの ffconf.h を先に読むので、写してから使う (ffconf.h は tests/unit/fatfs_names の
  # もの。ベアメタル版と同じ設定の ffconf_base.h を読み、ホストで要る所だけ変える)
  set(FATFS_COPY ${CMAKE_BINARY_DIR}/fatfs_names)
  # ff.c は tools/fatfs_run_patch.sh で書き換える (これもベアメタル版と同じ)
  set(FATFS_FILES ff.h ffunicode.c diskio.h)
  set(FATFS_OUTPUTS ${FATFS_COPY}/ffconf_base.h ${FATFS_COPY}/ffconf.h ${FATFS_COPY}/ff.c)
  set(FATFS_SOURCES ${FATFS_DIR}/ff.c)
  foreach(f ${FATFS_FILES})
    list(APPEND FATFS_OUTPUTS ${FATFS_COPY}/${f})
    list(APPEND FATFS_SOURCES ${FATFS_DIR}/${f})
  endforeach()
  add_custom_command(OUTPUT ${FATFS_OUTPUTS}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${FATFS_COPY}
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ffconf_patch.sh ${FATFS_DIR}/ffconf.h ${FATFS_COPY}/ffconf_base.h
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/fatfs_run_patch.sh ${FATFS_DIR}/ff.c ${FATFS_COPY}/ff.c
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/tests/unit/fatfs_names/ffconf.h ${FATFS_COPY}/ffconf.h
    COMMAND ${CMAKE_COMMAND} -E chdir ${FATFS_DIR} ${CMAKE_COMMAND} -E copy ${FATFS_FILES} ${FATFS_COPY}
    DEPENDS ${FATFS_DIR}/ffconf.h ${CMAKE_SOURCE_DIR}/tools/ffconf_patch.sh ${CMAKE_SOURCE_DIR}/tools/fatfs_run_patch.sh
      ${CMAKE_SOURCE_DIR}/tests/unit/fatfs_names/ffconf.h ${FATFS_SOURCES})
  add_executable(fatfs_names_test tests/unit/fatfs_names_test.cpp ${FATFS_COPY}/ff.c ${FATFS_COPY}/ffunicode.c
    ${FATFS_COPY}/ffconf.h ${FATFS_COPY}/ffconf_base.h)
  target_include_directories(fatfs_names_test PRIVATE ${FATFS_COPY} ${CMAKE_SOURCE_DIR}/tests/unit)
  target_link_libraries(fatfs_names_test x68k)
  set_source_files_properties(${FATFS_COPY}/ff.c ${FATFS_COPY}/ffunicode.c PROPERTIES COMPILE_OPTIONS "-w")
  add_test(NAME fatfs_names_test COMMAND fatfs_names_test)
  # 更新 (#369) の途中で電源が切れても、起動に使うファイルが残るか (同じ FatFs を使う)
  add_executable(update_cut_test tests/unit/update_cut_test.cpp ${FATFS_COPY}/ff.c ${FATFS_COPY}/ffunicode.c
    ${FATFS_COPY}/ffconf.h ${FATFS_COPY}/ffconf_base.h)
  target_include_directories(update_cut_test PRIVATE ${FATFS_COPY} ${CMAKE_SOURCE_DIR}/tests/unit)
  target_link_libraries(update_cut_test x68k)
  add_test(NAME update_cut_test COMMAND update_cut_test)
  add_dependencies(update_cut_test fatfs_names_test) # 写した FatFs を 2 つのターゲットが同時に作らないように
  # Pi だけで更新する機能 (#438) の、試してから切り替える手順の途中で電源が切れたとき (同じ FatFs を使う)
  add_executable(ota_apply_cut_test tests/unit/ota_apply_cut_test.cpp ${FATFS_COPY}/ff.c ${FATFS_COPY}/ffunicode.c
    ${FATFS_COPY}/ffconf.h ${FATFS_COPY}/ffconf_base.h)
  target_include_directories(ota_apply_cut_test PRIVATE ${FATFS_COPY} ${CMAKE_SOURCE_DIR}/tests/unit)
  target_link_libraries(ota_apply_cut_test x68k)
  add_test(NAME ota_apply_cut_test COMMAND ota_apply_cut_test)
  add_dependencies(ota_apply_cut_test fatfs_names_test)
  # 続いているクラスタを 1 回で読む書き換え (tools/fatfs_run_patch.sh、#801) で、中身が変わらず、読み込みの回数が減ること
  add_executable(fatfs_run_test tests/unit/fatfs_run_test.cpp ${FATFS_COPY}/ff.c ${FATFS_COPY}/ffunicode.c
    ${FATFS_COPY}/ffconf.h ${FATFS_COPY}/ffconf_base.h)
  target_include_directories(fatfs_run_test PRIVATE ${FATFS_COPY} ${CMAKE_SOURCE_DIR}/tests/unit)
  target_link_libraries(fatfs_run_test x68k)
  add_test(NAME fatfs_run_test COMMAND fatfs_run_test)
  add_dependencies(fatfs_run_test fatfs_names_test)
else()
  message(WARNING "external/circle がないので fatfs_names_test を作らない (git submodule update --init で取る)")
endif()

# ディスクのイメージの書き戻し (x68k/dirty_map.h、platform/disk_sync.h)。2 つのスレッドで受け渡しも動かす
add_executable(disk_sync_test tests/unit/disk_sync_test.cpp)
target_link_libraries(disk_sync_test x68k Threads::Threads)
target_compile_options(disk_sync_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME disk_sync_test COMMAND disk_sync_test)

# SASI のハードディスク (x68k/sasi.h) と、内蔵 / 外付け SCSI の SPC (x68k/spc.h)。どちらも CPU を使わずに
# レジスタを読み書きして確かめる
foreach(t sasi_test spc_test)
  add_executable(${t} tests/unit/${t}.cpp)
  target_link_libraries(${t} x68k)
  add_test(NAME ${t} COMMAND ${t})
endforeach()
# SCSI の CD-ROM 装置: CUE シート、MODE SENSE のページ、媒体の入れ替え、オーディオの再生と音の出力
add_executable(cdrom_test tests/unit/cdrom_test.cpp)
target_link_libraries(cdrom_test x68k)
target_compile_options(cdrom_test PRIVATE -Wall -Wextra)
add_test(NAME cdrom_test COMMAND cdrom_test)

# 実行状態の保存と復元 (x68k/state.h)。テスト用の IPL ROM で動かすものと、ROM と起動ディスクがあるときだけ動かす
# Human68k の起動の途中で保存するもの
add_executable(state_test tests/unit/state_test.cpp)
target_link_libraries(state_test x68k)
target_compile_options(state_test PRIVATE -Wall -Wextra)
target_compile_definitions(state_test PRIVATE PIX68K_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME state_test COMMAND state_test)
# 壊れたステートを読ませる試験が、終わらない繰り返しに入っていないか (試験の中でも 1 回ごとに 60 秒で打ち切る。
# Windows には alarm() がないので、試験の中の打ち切りはなく、この 600 秒だけ)
set_tests_properties(state_test PROPERTIES TIMEOUT 600)

# 本物の IPL ROM で起動して画面を書き出す。ROM (~/.cache/pix68k/rom) がなければテストは飛ばす
add_executable(x68k_boot tests/x68k/boot_ipl.cpp host/host_fuk.cpp)
target_include_directories(x68k_boot PRIVATE host)
target_link_libraries(x68k_boot x68k Threads::Threads)
add_test(NAME x68k_boot_no_disk COMMAND x68k_boot -f 600 -o "" --check-no-disk)
set_tests_properties(x68k_boot_no_disk PROPERTIES SKIP_RETURN_CODE 77)
# Human68k を起動し、キーボードから DIR を打って一覧が出るかを見る。ROM か起動ディスクがなければ飛ばす
set(HUMAN68K_DISK "$ENV{HOME}/.cache/pix68k/disk/HUMAN302.XDF" CACHE FILEPATH "Human68k 3.02 の起動ディスク (XDF)")
# 公開された IPL ROM (書庫 X68BIOSE / X68BIOSX / X68BIOSC.LZH の中身) が、内蔵 SCSI の ROM なしで起動すること
set(SHARP_IPL_DIR "${XEIJ_DIR}/data" CACHE PATH "IPLROM.DAT、IPLROMXV.DAT、IPLROMCO.DAT のディレクトリ")
foreach(ipl IPLROM:8ead1d0f4ebb9c59a7fa118596f819e191c310442a00c56ab5ec5e9e7a189677
            IPLROMXV:743436ba571b73ba7d9e12cde2767d05f2885e1ec275fbc3cd0904994675b79a
            IPLROMCO:02ee212ef089924e760056dd5a481dc634da614a5c377899f1e379cec87b2e22)
  string(REPLACE ":" ";" ipl ${ipl})
  list(GET ipl 0 ipl_name)
  list(GET ipl 1 ipl_sha)
  foreach(mode disk nodisk)
    add_test(NAME x68k_ipl_fc_${ipl_name}_${mode} COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/ipl_fc.sh $<TARGET_FILE:x68k_boot>
      ${SHARP_IPL_DIR}/${ipl_name}.DAT ${ipl_sha} ${mode})
    set_tests_properties(x68k_ipl_fc_${ipl_name}_${mode} PROPERTIES SKIP_RETURN_CODE 77)
  endforeach()
endforeach()
add_test(NAME x68k_boot_type_dir COMMAND x68k_boot -0 ${HUMAN68K_DISK} -f 900 -o "" --type "dir\\n"
  --expect "A>dir" --expect "COMMAND            X")
set_tests_properties(x68k_boot_type_dir PROPERTIES SKIP_RETURN_CODE 77)
# FUK (x68k/fuk.h) の先の偽物の装置に入れたディスクから Human68k が起動し、DIR が打てて、ファイルを書けること
add_test(NAME x68k_boot_fuk COMMAND x68k_boot --fuk ${HUMAN68K_DISK} -f 1500 -o "" --type "copy command.x fuktest.x\\ndir fuktest.x\\n"
  --after 900 --expect "A>dir" --expect "fuktest            x")
set_tests_properties(x68k_boot_fuk PROPERTIES SKIP_RETURN_CODE 77)
# 同じことを、途中で何度も X68000 を止めてディスクを読み出しながら (x68k/fuk_reader.h)
add_test(NAME x68k_boot_fuk_read COMMAND x68k_boot --fuk ${HUMAN68K_DISK} -f 1500 -o "" --type "copy command.x fuktest.x\\ndir fuktest.x\\n"
  --after 900 --fuk-read-every 47 --expect "A>dir" --expect "fuktest            x")
set_tests_properties(x68k_boot_fuk_read PROPERTIES SKIP_RETURN_CODE 77)
# 10MHz (初代〜SUPER) の設定でも Human68k が起動して DIR が打てること
add_test(NAME x68k_boot_10mhz COMMAND x68k_boot --clock 10 -0 ${HUMAN68K_DISK} -f 900 -o "" --type "dir\\n"
  --expect "A>dir" --expect "COMMAND            X")
set_tests_properties(x68k_boot_10mhz PROPERTIES SKIP_RETURN_CODE 77)
# X68030 (68030 25MHz、68882、IPL ROM 1.3) で Human68k が起動して DIR が打てること。IPLROM30.DAT がなければ飛ばす
set(X68030_IPLROM "${XEIJ_DIR}/data/IPLROM30.DAT" CACHE FILEPATH "X68030 の IPL ROM (IPLROM30.DAT)")
add_test(NAME x68k_boot_x68030 COMMAND x68k_boot --cpu 68030 --ipl ${X68030_IPLROM} -0 ${HUMAN68K_DISK} -f 900 -o ""
  --type "dir\\n" --expect "A>dir" --expect "COMMAND            X")
set_tests_properties(x68k_boot_x68030 PROPERTIES SKIP_RETURN_CODE 77)
# yac68k の 68030 / 68060 が読み終えた命令を置くメモリの有無で変わらないこと (乱数のプログラム。長く動かすときは
# tests/bench/block_lockstep.cpp の説明を参照)。動かすのは下で、ROM とディスクがあるときだけ
if(PIX68K_BUILD_CPU020)
  add_executable(block_lockstep tests/bench/block_lockstep.cpp)
  target_link_libraries(block_lockstep x68k)
  target_compile_options(block_lockstep PRIVATE -Wall -Wextra)
endif()
# yac68k の 68030 (#723)。ROM とディスクがなければ、上の x68k_boot_x68030 が飛ばされて分かるので、こちらは登録しない
if(EXISTS "${X68030_IPLROM}" AND EXISTS "${HUMAN68K_DISK}")
  add_test(NAME x68k_boot_x68030_yac68k COMMAND x68k_boot --cpu 68030 --yac68k --ipl ${X68030_IPLROM} -0 ${HUMAN68K_DISK} -f 900 -o ""
    --type "dir\\n" --expect "A>dir" --expect "COMMAND            X")
  set_tests_properties(x68k_boot_x68030_yac68k PROPERTIES SKIP_RETURN_CODE 77)
  if(TARGET block_lockstep)
  foreach(args "68030;on" "68030;off" "68060;on")
    list(GET args 0 cpu)
    list(GET args 1 cache)
    add_test(NAME yac68k_block_lockstep_${cpu}_cache_${cache} COMMAND block_lockstep --cpu ${cpu} --cache ${cache} --seconds 0.5 --programs 3000
      --ipl ${X68030_IPLROM} -0 ${HUMAN68K_DISK})
    set_tests_properties(yac68k_block_lockstep_${cpu}_cache_${cache} PROPERTIES SKIP_RETURN_CODE 77)
  endforeach()
  endif()
endif()
# 060turbo (68060)。IPL ROM は ~/.cache/pix68k/rom/IPLROM060.DAT (68060 で動く IPL ROM) と ROM30_060.DAT が両方あれば
# IPLROM060.DAT を、なければ X68030 の IPL ROM を使う (テストを動かすときに tests/x68k/boot_060turbo.sh が決める)
set(TURBO060_SYS "$ENV{HOME}/.cache/pix68k/060turbo/060TURBO.SYS" CACHE FILEPATH "060turbo.sys (060turbo の配布物)")
add_test(NAME x68k_boot_060turbo_plain COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo.sh $<TARGET_FILE:x68k_boot>
  ${X68030_IPLROM} ${HUMAN68K_DISK} -)
set_tests_properties(x68k_boot_060turbo_plain PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME x68k_boot_060turbo_sys COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo.sh $<TARGET_FILE:x68k_boot>
  ${X68030_IPLROM} ${HUMAN68K_DISK} ${TURBO060_SYS})
set_tests_properties(x68k_boot_060turbo_sys PROPERTIES SKIP_RETURN_CODE 77)
# yac68k の 68060 で (#723)。登録の条件は x68k_boot_x68030_yac68k と同じ (CI では、飛ばした試験の数に上限がある)
if(EXISTS "${X68030_IPLROM}" AND EXISTS "${HUMAN68K_DISK}" AND EXISTS "${TURBO060_SYS}")
foreach(name plain sys xm xm_dv 100mhz)
  set(opt "")
  set(extra "--yac68k")
  set(sys ${TURBO060_SYS})
  if(name STREQUAL "plain")
    set(sys "-")
  elseif(name STREQUAL "xm")
    set(opt "-xm")
  elseif(name STREQUAL "xm_dv")
    set(opt "-xm -dv")
  elseif(name STREQUAL "100mhz")
    set(extra "--clock 100 --yac68k")
  endif()
  add_test(NAME x68k_boot_060turbo_${name}_yac68k COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo.sh $<TARGET_FILE:x68k_boot>
    ${X68030_IPLROM} ${HUMAN68K_DISK} ${sys} "${opt}" "${extra}")
  set_tests_properties(x68k_boot_060turbo_${name}_yac68k PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME x68k_boot_060turbo_xm_scsi_yac68k COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo_scsi.sh
  $<TARGET_FILE:x68k_boot> ${X68030_IPLROM} ${HUMAN68K_DISK} ${TURBO060_SYS} ${CMAKE_SOURCE_DIR}/tools "" --yac68k)
set_tests_properties(x68k_boot_060turbo_xm_scsi_yac68k PROPERTIES SKIP_RETURN_CODE 77)
endif()
# 060turbo.sys の拡張モード (-xm)。COMMAND.X の読み込み先がローカルメモリになる。フロッピーディスクからと、
# 内蔵 SCSI のハードディスク (tests/x68k/make_scsi_hds.py で作る) からの両方で起動する
add_test(NAME x68k_boot_060turbo_xm COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo.sh $<TARGET_FILE:x68k_boot>
  ${X68030_IPLROM} ${HUMAN68K_DISK} ${TURBO060_SYS} "-xm")
add_test(NAME x68k_boot_060turbo_xm_scsi COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo_scsi.sh
  $<TARGET_FILE:x68k_boot> ${X68030_IPLROM} ${HUMAN68K_DISK} ${TURBO060_SYS} ${CMAKE_SOURCE_DIR}/tools)
set_tests_properties(x68k_boot_060turbo_xm_scsi PROPERTIES SKIP_RETURN_CODE 77)
# 同じことを、68060 で動く IPL ROM 1.6 (IPLROM060.DAT) と、組で使う SCSI の ROM (ROM30_060.DAT) で。その SCSI IOCS は
# DMA で転送するので、DMAC のチャネル 1 をローカルメモリへ届ける互換の処理がないと止まる (#167)。ROM がなければ飛ばす
set(IPL16_ROM_DIR "$ENV{HOME}/.cache/pix68k/rom" CACHE PATH "IPLROM060.DAT と ROM30_060.DAT のディレクトリ")
add_test(NAME x68k_boot_060turbo_xm_scsi_iplrom16 COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo_scsi.sh
  $<TARGET_FILE:x68k_boot> ${IPL16_ROM_DIR}/IPLROM060.DAT ${HUMAN68K_DISK} ${TURBO060_SYS} ${CMAKE_SOURCE_DIR}/tools
  ${IPL16_ROM_DIR}/ROM30_060.DAT)
set_tests_properties(x68k_boot_060turbo_xm_scsi_iplrom16 PROPERTIES SKIP_RETURN_CODE 77)
if(EXISTS "${IPL16_ROM_DIR}/IPLROM060.DAT" AND EXISTS "${IPL16_ROM_DIR}/ROM30_060.DAT")
add_test(NAME x68k_boot_060turbo_xm_scsi_iplrom16_yac68k COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo_scsi.sh
  $<TARGET_FILE:x68k_boot> ${IPL16_ROM_DIR}/IPLROM060.DAT ${HUMAN68K_DISK} ${TURBO060_SYS} ${CMAKE_SOURCE_DIR}/tools
  ${IPL16_ROM_DIR}/ROM30_060.DAT --yac68k)
set_tests_properties(x68k_boot_060turbo_xm_scsi_iplrom16_yac68k PROPERTIES SKIP_RETURN_CODE 77)
endif()
set_tests_properties(x68k_boot_060turbo_xm PROPERTIES SKIP_RETURN_CODE 77)
# -xm -dv: デバイスドライバの転送を 060turbo.sys の転送バッファ経由にする (ローカルメモリのバッファへの転送を、
# DMA の届く転送バッファで中継する経路を動かす)
add_test(NAME x68k_boot_060turbo_xm_dv COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo.sh $<TARGET_FILE:x68k_boot>
  ${X68030_IPLROM} ${HUMAN68K_DISK} ${TURBO060_SYS} "-xm -dv")
set_tests_properties(x68k_boot_060turbo_xm_dv PROPERTIES SKIP_RETURN_CODE 77)
# 060turbo を 75MHz (実機の 060turbo をオーバークロックした構成) にして、060turbo.sys なしとありで起動する
add_test(NAME x68k_boot_060turbo_75mhz_plain COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo.sh $<TARGET_FILE:x68k_boot>
  ${X68030_IPLROM} ${HUMAN68K_DISK} - "" "--clock 75")
set_tests_properties(x68k_boot_060turbo_75mhz_plain PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME x68k_boot_060turbo_75mhz_sys COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo.sh $<TARGET_FILE:x68k_boot>
  ${X68030_IPLROM} ${HUMAN68K_DISK} ${TURBO060_SYS} "" "--clock 75")
set_tests_properties(x68k_boot_060turbo_75mhz_sys PROPERTIES SKIP_RETURN_CODE 77)
# 印字できる ASCII をすべて打ち、プロンプトの行にそのまま出るかを見る (SHIFT の要る文字の対応の確認)
set(TYPE_LINE1 [=[ !"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ]=])
set(TYPE_LINE2 [=[[\]^_`abcdefghijklmnopqrstuvwxyz{|}~]=])
# 2 行は別々に起動して打つ (続けて打つと、1 行目のコマンドが終わってプロンプトに戻る瞬間に届いた SHIFT が
# Human68k に無視されることがある。キー入力の先打ちのタイミングによる)
foreach(n 1 2)
  add_test(NAME x68k_boot_type_ascii${n} COMMAND x68k_boot -0 ${HUMAN68K_DISK} -f 900 -o "" --after 200
    --type "${TYPE_LINE${n}}" --expect "A>${TYPE_LINE${n}}")
  set_tests_properties(x68k_boot_type_ascii${n} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
# SASI のディスクからの起動: Human68k のシステムディスクから make_sasi_hdf.py で HDF を作り、
# フロッピーディスクなしで起動して「A>」が出るのを待つ (システムディスクか ROM がなければ飛ばす)
add_test(NAME x68k_boot_sasi
  COMMAND sh -c
  "test -f '${HUMAN68K_DISK}' || exit 77; python3 -I '${CMAKE_SOURCE_DIR}/tools/make_sasi_hdf.py' '${HUMAN68K_DISK}' '${CMAKE_BINARY_DIR}/human302.hdf' || exit 1; '${CMAKE_BINARY_DIR}/x68k_boot' -f 900 -o '' -h '${CMAKE_BINARY_DIR}/human302.hdf' --expect 'A>'")
set_property(TEST x68k_boot_sasi PROPERTY SKIP_RETURN_CODE 77) # ディスクがないときは 77
# SxSI で、SASI ポートにつないだ SCSI のハードディスク (HDS) を初期化し、SRAM の起動プログラムで起動する (#589)。
# 起動ディスク (SXSI_DISK。SxSI の入った Human68k のディスク) か ROM がなければ飛ばす。手順は tests/x68k/sxsi.sh
set(SXSI_DISK "$ENV{HOME}/.cache/pix68k/disk/MasterDisk_V3.xdf" CACHE FILEPATH "SxSI の入った Human68k の起動ディスク")
add_test(NAME x68k_boot_sxsi_sasi COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/sxsi.sh $<TARGET_FILE:x68k_boot>
  ${SXSI_DISK} ${CMAKE_BINARY_DIR}/sxsi-test)
set_tests_properties(x68k_boot_sxsi_sasi PROPERTIES SKIP_RETURN_CODE 77)
# キー入力の確認プログラム KEYCHK.R (#491、tools/keycheck)。組み直したものがコミットしてある KEYCHK.R と同じか
# (m68k の GNU as がなければ飛ばす) と、Human68k の上で動かしてキーを送り、スキャンコードと文字コードが出るか
add_test(NAME keycheck_build COMMAND sh ${CMAKE_SOURCE_DIR}/tools/keycheck/build.sh ${CMAKE_BINARY_DIR}/keycheck)
set_tests_properties(keycheck_build PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME x68k_boot_keycheck COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/keycheck.sh $<TARGET_FILE:x68k_boot>
  ${HUMAN68K_DISK} ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR}/keycheck-test)
set_tests_properties(x68k_boot_keycheck PROPERTIES SKIP_RETURN_CODE 77)
# 画面の周期と音の高さの確認プログラム RATECHK.R (#508、tools/ratecheck)。組み直したものがコミットしてある RATECHK.R と同じか
# (アセンブラがなければ飛ばす) と、ホスト版で動かして画面に出るもの (ROM と起動ディスクがなければ飛ばす)
add_test(NAME ratecheck_build COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ratecheck/build.sh ${CMAKE_BINARY_DIR}/ratecheck)
set_tests_properties(ratecheck_build PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME x68k_boot_ratecheck COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/ratecheck.sh $<TARGET_FILE:x68k_boot>
  ${HUMAN68K_DISK} ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR}/ratecheck-test)
set_tests_properties(x68k_boot_ratecheck PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME state_test_human68k COMMAND state_test -0 ${HUMAN68K_DISK})
set_tests_properties(state_test_human68k PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME state_test_human68k_x68030 COMMAND state_test -0 ${HUMAN68K_DISK} --cpu 68030 --ipl ${X68030_IPLROM})
set_tests_properties(state_test_human68k_x68030 PROPERTIES SKIP_RETURN_CODE 77)
# 68030 を yac68k のコアで動かすとき (#723)。登録の条件は x68k_boot_x68030_yac68k と同じ
if(EXISTS "${X68030_IPLROM}" AND EXISTS "${HUMAN68K_DISK}")
  add_test(NAME state_test_human68k_x68030_yac68k COMMAND state_test -0 ${HUMAN68K_DISK} --cpu 68030 --ipl ${X68030_IPLROM} --core yac68k)
  set_tests_properties(state_test_human68k_x68030_yac68k PROPERTIES SKIP_RETURN_CODE 77)
endif()
# 060turbo で、060turbo.sys を組み込んだ Human68k (ディスクは boot_060turbo.sh と同じ作り方)
add_test(NAME state_test_human68k_060turbo COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/state_060turbo.sh $<TARGET_FILE:state_test>
  ${X68030_IPLROM} ${HUMAN68K_DISK} ${TURBO060_SYS})
set_tests_properties(state_test_human68k_060turbo PROPERTIES SKIP_RETURN_CODE 77)
if(EXISTS "${X68030_IPLROM}" AND EXISTS "${HUMAN68K_DISK}" AND EXISTS "${TURBO060_SYS}")
  add_test(NAME state_test_human68k_060turbo_yac68k COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/state_060turbo.sh $<TARGET_FILE:state_test>
    ${X68030_IPLROM} ${HUMAN68K_DISK} ${TURBO060_SYS} yac68k)
  set_tests_properties(state_test_human68k_060turbo_yac68k PROPERTIES SKIP_RETURN_CODE 77)
endif()
# 060turbo.sys が組み込んだ 060SP の上で、許可した INEX の例外を試す (#663)
add_test(NAME x68k_boot_060turbo_inex COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_060turbo_inex.sh $<TARGET_FILE:x68k_boot>
  ${X68030_IPLROM} ${HUMAN68K_DISK} ${TURBO060_SYS} ${CMAKE_SOURCE_DIR}/tests/x68k/make_inex060.py)
set_tests_properties(x68k_boot_060turbo_inex PROPERTIES SKIP_RETURN_CODE 77)
# 数値演算プロセッサボードを、システムディスクの FLOAT3.X から使う (tests/x68k/boot_float3.sh)
add_test(NAME x68k_boot_float3 COMMAND sh ${CMAKE_SOURCE_DIR}/tests/x68k/boot_float3.sh $<TARGET_FILE:x68k_boot>
  ${HUMAN68K_DISK} ${CMAKE_BINARY_DIR}/human302_float3.xdf)
set_tests_properties(x68k_boot_float3 PROPERTIES SKIP_RETURN_CODE 77)

# X-BASIC で PRINT CHR$(7) を実行し、ベル (BEEP.SYS の ADPCM を DMAC のチャネル 3 で再生する) が鳴るかを見る
add_test(NAME x68k_boot_beep COMMAND x68k_boot -0 ${HUMAN68K_DISK} -f 900 -o "" --after 120
  --type "basic2\\basic\\n\\pprint chr$(7)\\n" --expect "print chr$(7)" --expect-sound 4000)
set_tests_properties(x68k_boot_beep PROPERTIES SKIP_RETURN_CODE 77)
# --time で時刻を固定すれば、2 回動かして書いた WAV (ベルの音) が同じになる
add_test(NAME x68k_boot_fixed_time COMMAND sh -c
  "for n in 1 2; do $<TARGET_FILE:x68k_boot> --time 1767225600 -0 '${HUMAN68K_DISK}' -f 600 -o '' --after 120 \
     --type 'basic2\\basic\\n\\pprint chr$(7)\\n' --expect 'print chr$(7)' --expect-sound 4000 \
     --wav fixed_time_$n.wav || exit $?; done; \
   cmp fixed_time_1.wav fixed_time_2.wav")
set_tests_properties(x68k_boot_fixed_time PROPERTIES SKIP_RETURN_CODE 77)
foreach(v abc -1 1x)
  add_test(NAME x68k_boot_bad_time_${v} COMMAND x68k_boot --time ${v})
  set_tests_properties(x68k_boot_bad_time_${v} PROPERTIES PASS_REGULAR_EXPRESSION "--time: want seconds" TIMEOUT 10)
endforeach()
# --time の値の検査 (先頭の空白や +、桁あふれを断り、0 と int64_t の最大は受け付ける。pix68k と同じ試験)
add_test(NAME x68k_boot_time_args COMMAND sh ${CMAKE_SOURCE_DIR}/tests/host/time_args_test.sh $<TARGET_FILE:x68k_boot> 1 "cannot read .*IPLROM.DAT" -f 1)
# tools/qemu_human68k.sh が見る video_scale=、video_filter= と前の書き方 (scale=、crt=、scanline=) のログの期待 (tools/qemu_crt_expect.sh) を確かめる
add_test(NAME qemu_crt_expect COMMAND sh ${CMAKE_SOURCE_DIR}/tests/host/qemu_crt_expect_test.sh)

# Human68k を起動し、RAM に置いたプログラムから IOCS のマウスの呼び出しを使い、ホストのマウスの動きと
# ボタンが届くかを見る。ROM か起動ディスクがなければ飛ばす
add_executable(mouse_iocs tests/x68k/mouse_iocs.cpp)
target_link_libraries(mouse_iocs x68k)
add_test(NAME x68k_mouse_iocs COMMAND mouse_iocs -0 ${HUMAN68K_DISK})
set_tests_properties(x68k_mouse_iocs PROPERTIES SKIP_RETURN_CODE 77)

# 外付け SCSI ボード (CZ-6BS1 相当) の ROM の SCSI IOCS から、CD-ROM 装置 (テスト用に作ったイメージ) が読めるか。
# SCSI の ROM はリポジトリに入れない。SCSI_EX_ROM に置いたファイル ($EA0000 / $EA0020 からの ROM) を使い、
# なければ飛ばす。Human68k の起動ディスクと IPL ROM がなくても飛ばす
set(SCSI_EX_ROM "$ENV{HOME}/.cache/pix68k/rom/SCSIEXROM.DAT" CACHE FILEPATH "外付け SCSI ボードの ROM")
add_executable(scsi_iocs tests/x68k/scsi_iocs.cpp)
target_link_libraries(scsi_iocs x68k)
add_test(NAME x68k_scsi_ex_cdrom COMMAND scsi_iocs --scsi-ex-rom ${SCSI_EX_ROM} -0 ${HUMAN68K_DISK})
set_tests_properties(x68k_scsi_ex_cdrom PROPERTIES SKIP_RETURN_CODE 77)
# 060turbo (68060 + ローカルメモリ) で、X68030 の IPL ROM の SCSI IOCS がローカルメモリのバッファを読み書きできるか
# (DMAC はローカルメモリに届かないので、ソフト転送にする。x68k/machine.cpp の patchIplFor060)。ROM がなければ飛ばす
add_executable(scsi_local_mem tests/x68k/scsi_local_mem.cpp)
target_link_libraries(scsi_local_mem x68k)
add_test(NAME x68k_scsi_local_mem COMMAND scsi_local_mem --ipl ${X68030_IPLROM})
set_tests_properties(x68k_scsi_local_mem PROPERTIES SKIP_RETURN_CODE 77)
# 同じことを、スーパーバイザスタックもローカルメモリに置いて行う
add_test(NAME x68k_scsi_local_mem_stack COMMAND scsi_local_mem --ipl ${X68030_IPLROM} --local-stack)
set_tests_properties(x68k_scsi_local_mem_stack PROPERTIES SKIP_RETURN_CODE 77)
# 同じことを、DMA の転送をまとめずに行う (既定ではまとめた転送でローカルメモリへ読む)
add_test(NAME x68k_scsi_local_mem_bytes COMMAND scsi_local_mem --ipl ${X68030_IPLROM} --no-dma-block)
set_tests_properties(x68k_scsi_local_mem_bytes PROPERTIES SKIP_RETURN_CODE 77)
# 060turbo で X68030 の IPL ROM を使うときの、IPL ROM が CACR に書く値の読み替え (起動時、IOCS _SYS_STAT の設定と取得、
# IOCS _MS_ONTM の待ちの間)
add_executable(iocs_wait060 tests/x68k/iocs_wait060.cpp)
target_link_libraries(iocs_wait060 x68k)
# 待ちの長さ: 1000 単位が 950ms から 1050ms (決まりの長さは 1 単位 1ms。x68k/machine.cpp の patchIplFor060 が、
# 待ちのループの回数を 68060 のサイクル数に合わせて書き換える)
add_test(NAME x68k_iocs_wait060 COMMAND iocs_wait060 --ipl ${X68030_IPLROM} --min 950 --max 1050)
set_tests_properties(x68k_iocs_wait060 PROPERTIES SKIP_RETURN_CODE 77)
if(EXISTS "${X68030_IPLROM}")
foreach(mhz 25 50 61 75 100 196)
  add_test(NAME x68k_iocs_wait060_${mhz}mhz_yac68k COMMAND iocs_wait060 --ipl ${X68030_IPLROM} --min 950 --max 1050 --clock ${mhz} --yac68k)
  set_tests_properties(x68k_iocs_wait060_${mhz}mhz_yac68k PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
endif()
# 75MHz でも同じ長さになる ($0CB8 をクロックに比例させ、待ちのループの回数はそこから決まる)
add_test(NAME x68k_iocs_wait060_75mhz COMMAND iocs_wait060 --ipl ${X68030_IPLROM} --min 950 --max 1050 --clock 75)
set_tests_properties(x68k_iocs_wait060_75mhz PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME x68k_iocs_wait060_100mhz COMMAND iocs_wait060 --ipl ${X68030_IPLROM} --min 950 --max 1050 --clock 100)
set_tests_properties(x68k_iocs_wait060_100mhz PROPERTIES SKIP_RETURN_CODE 77)
# 好きなクロック (clock=60、clock=61) と下限の 25MHz でも同じ長さになる
add_test(NAME x68k_iocs_wait060_25mhz COMMAND iocs_wait060 --ipl ${X68030_IPLROM} --min 950 --max 1050 --clock 25)
set_tests_properties(x68k_iocs_wait060_25mhz PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME x68k_iocs_wait060_60mhz COMMAND iocs_wait060 --ipl ${X68030_IPLROM} --min 950 --max 1050 --clock 60)
set_tests_properties(x68k_iocs_wait060_60mhz PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME x68k_iocs_wait060_61mhz COMMAND iocs_wait060 --ipl ${X68030_IPLROM} --min 950 --max 1050 --clock 61)
set_tests_properties(x68k_iocs_wait060_61mhz PROPERTIES SKIP_RETURN_CODE 77)
# 上限の 196MHz ($0CB8 = 32666。16 ビットの符号付きに入る最大のクロック。Config::CLOCK060_MAX)
add_test(NAME x68k_iocs_wait060_196mhz COMMAND iocs_wait060 --ipl ${X68030_IPLROM} --min 950 --max 1050 --clock 196)
set_tests_properties(x68k_iocs_wait060_196mhz PROPERTIES SKIP_RETURN_CODE 77)
# 68060 で動く IPL ROM 1.6 は書き換えないので、1 単位は 1ms にならない (待ちのループの間はデータキャッシュが無効で、
# 1 周に本体の RAM を 9 回読む。50MHz で 1000 単位 約 2171ms。docs/060turbo.md の「68060 のサイクル数」と #123)。
# 本体のメモリの読み出しの時間 (Cpu020 の MISS060_MAIN) や、ループの間の CACR ($20808000。EDC が 0 でデータキャッシュは無効) が変わったら
# 分かるように、長さの範囲と CACR を確かめる。ROM がなければ飛ばす
set(IPLROM060 "$ENV{HOME}/.cache/pix68k/rom/IPLROM060.DAT" CACHE FILEPATH "68060 で動く IPL ROM (IPL ROM 1.6)")
set(ROM30_060 "$ENV{HOME}/.cache/pix68k/rom/ROM30_060.DAT" CACHE FILEPATH "IPL ROM 1.6 と組にする $FC0000 からの ROM")
add_test(NAME x68k_iocs_wait060_rom16 COMMAND iocs_wait060 --ipl ${IPLROM060} --rom30 ${ROM30_060} --any-rom
  --loop-cacr 20808000 --min 2050 --max 2300)
set_tests_properties(x68k_iocs_wait060_rom16 PROPERTIES SKIP_RETURN_CODE 77)
# IPL ROM 1.6 で上限の 196MHz: $0CB8 は 32653 で 16 ビットの符号付きに入る。待ちのループの回数は書き換えないので、1 単位は
# クロックに比例して長くなる (1000 単位 約 7.69 秒)
add_test(NAME x68k_iocs_wait060_rom16_196mhz COMMAND iocs_wait060 --ipl ${IPLROM060} --rom30 ${ROM30_060} --any-rom
  --loop-cacr 20808000 --min 7300 --max 8100 --clock 196)
set_tests_properties(x68k_iocs_wait060_rom16_196mhz PROPERTIES SKIP_RETURN_CODE 77)
# 外付け SCSI のハードディスク (SCSI_EX_HDS。Human68k を入れた HDS) から、SASI の機種 (68000) が ROM 起動するか。
# SRAM の起動デバイスを ROM 起動 ($EA0020、ID 0) にして起動し、プロンプトが出るかを見る。イメージか ROM がなければ飛ばす
set(SCSI_EX_HDS "$ENV{HOME}/.cache/pix68k/disk/HUMAN302.HDS" CACHE FILEPATH "Human68k を入れた SCSI のハードディスクのイメージ")
add_test(NAME x68k_boot_scsi_ex COMMAND x68k_boot --scsi-ex-rom ${SCSI_EX_ROM} --se ${SCSI_EX_HDS} --boot-rom EA0020
  -f 1500 -o "" --expect "A>")
set_tests_properties(x68k_boot_scsi_ex PROPERTIES SKIP_RETURN_CODE 77)
# X68030 の内蔵 SCSI の ID 0 の HDS (SCSI30_HDS。Human68k を入れたもの) から、ベアメタル版の大きなイメージと同じく
# チャンクのキャッシュを通して (--stream。チャンクの読み込みは最大 1 フレーム待つ) 起動し、プロンプトが出るか。
# IPL ROM (IPLROM30.DAT) がなければ飛ばす。イメージがなければテストを作らない
set(SCSI30_HDS "$ENV{HOME}/.cache/pix68k/disk/HUMAN30.HDS" CACHE FILEPATH "X68030 で起動する Human68k を入れた SCSI のハードディスクのイメージ")
if(EXISTS "${SCSI30_HDS}")
  add_test(NAME x68k_boot_scsi30_stream COMMAND x68k_boot --cpu 68030 -s ${SCSI30_HDS} --stream -f 900 -o "" --expect "A>")
  add_test(NAME x68k_boot_scsi30_stream_yac68k COMMAND x68k_boot --cpu 68030 --yac68k -s ${SCSI30_HDS} --stream -f 900 -o "" --expect "A>")
  set_tests_properties(x68k_boot_scsi30_stream x68k_boot_scsi30_stream_yac68k PROPERTIES SKIP_RETURN_CODE 77)
endif()
# X68030 の内蔵 SCSI の ID 6 に CD-ROM (中身が 0 の 64 セクタのイメージ) をつないでも、IPL ROM の起動の処理が進んで
# フロッピーディスクの Human68k が起動するか。IPLROM30.DAT か起動ディスクがなければ飛ばす
add_test(NAME x68k_boot_x68030_cdrom COMMAND sh -c
  "head -c 131072 /dev/zero > x68030_cdrom.iso && '$<TARGET_FILE:x68k_boot>' --cpu 68030 --ipl '${X68030_IPLROM}' --cd x68030_cdrom.iso -0 '${HUMAN68K_DISK}' -f 900 -o '' --expect 'A>'")
set_tests_properties(x68k_boot_x68030_cdrom PROPERTIES SKIP_RETURN_CODE 77)

# 画面の合成を別のスレッドで行っても (x68k/video_replay.h)、フレームごとの画面が 1 つのスレッドのときと同じになるか。
# Human68k の起動と machine_bench の gfx の場面で調べる。ROM か起動ディスクがなければ飛ばす。
# -DCMAKE_CXX_FLAGS=-fsanitize=thread でビルドすると、スレッドの間のデータの競合も調べられる
add_executable(render_thread_test tests/x68k/render_thread_test.cpp)
target_link_libraries(render_thread_test x68k Threads::Threads)
target_compile_options(render_thread_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME render_thread_test COMMAND render_thread_test -0 ${HUMAN68K_DISK})
set_tests_properties(render_thread_test PROPERTIES SKIP_RETURN_CODE 77)

# 音の合成を別のスレッドで行っても (x68k/sound_replay.h)、作る音が 1 つのスレッドのときと同じになるか。
# Human68k の起動、machine_bench の gfx の場面 (OPM 8 チャネル)、ADPCM の再生で調べる。ROM か起動ディスクがなければ飛ばす
add_executable(sound_thread_test tests/x68k/sound_thread_test.cpp)
target_link_libraries(sound_thread_test x68k Threads::Threads)
target_compile_options(sound_thread_test PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
add_test(NAME sound_thread_test COMMAND sound_thread_test -0 ${HUMAN68K_DISK})
set_tests_properties(sound_thread_test PROPERTIES SKIP_RETURN_CODE 77)

# RetroArch 用の入口。SDL2 版と独立してビルドできる。
option(PIX68K_LIBRETRO "libretro コアをビルドする (開発中)" OFF)
if(PIX68K_LIBRETRO)
  configure_file(libretro/pix68k_libretro.info pix68k_libretro.info COPYONLY)
  set_target_properties(m68k x68k PROPERTIES POSITION_INDEPENDENT_CODE ON)
  add_library(pix68k_libretro SHARED libretro/core.cpp libretro/media.cpp libretro/state.cpp libretro/render_worker.cpp libretro/audio_worker.cpp)
  target_include_directories(pix68k_libretro PRIVATE external/libretro)
  target_compile_options(pix68k_libretro PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
  target_link_libraries(pix68k_libretro PRIVATE x68k Threads::Threads)
  set_target_properties(pix68k_libretro PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
  if(WIN32)
    # RetroArch のフォルダにある libstdc++-6.dll などを読み込まないように静的にリンクする
    target_link_options(pix68k_libretro PRIVATE -static-libgcc -static-libstdc++ -static)
  endif()
  if(UNIX)
    # 1 往復も進まなければ、試験が 10〜20 秒で知らせる (tests/libretro/worker_stress.h)。TIMEOUT はその外側の保険
    add_executable(libretro_audio_worker_test tests/libretro/audio_worker_test.cpp libretro/audio_worker.cpp)
    target_include_directories(libretro_audio_worker_test PRIVATE libretro tests/unit)
    target_compile_options(libretro_audio_worker_test PRIVATE -fno-exceptions -fno-rtti)
    target_link_libraries(libretro_audio_worker_test PRIVATE x68k Threads::Threads)
    add_test(NAME libretro_audio_worker COMMAND libretro_audio_worker_test)
    set_tests_properties(libretro_audio_worker PROPERTIES TIMEOUT 60)
    add_executable(libretro_render_worker_test tests/libretro/render_worker_test.cpp libretro/render_worker.cpp)
    target_include_directories(libretro_render_worker_test PRIVATE libretro tests/unit)
    target_compile_options(libretro_render_worker_test PRIVATE -fno-exceptions -fno-rtti)
    target_link_libraries(libretro_render_worker_test PRIVATE x68k Threads::Threads)
    add_test(NAME libretro_render_worker COMMAND libretro_render_worker_test)
    set_tests_properties(libretro_render_worker PROPERTIES TIMEOUT 60)
    add_executable(libretro_bench tests/bench/libretro_bench.cpp)
    target_include_directories(libretro_bench PRIVATE external/libretro tests/libretro)
    target_link_libraries(libretro_bench PRIVATE ${CMAKE_DL_LIBS})
    target_compile_options(libretro_bench PRIVATE -Wall -Wextra)
    add_dependencies(libretro_bench pix68k_libretro)
  endif()
  add_executable(libretro_media_test tests/libretro/media_test.cpp libretro/media.cpp)
  target_include_directories(libretro_media_test PRIVATE libretro tests/unit)
  target_link_libraries(libretro_media_test PRIVATE x68k)
  target_compile_options(libretro_media_test PRIVATE -Wall -Wextra)
  add_test(NAME libretro_media COMMAND libretro_media_test)
  set_tests_properties(libretro_media PROPERTIES TIMEOUT 30)
  add_executable(libretro_api_test tests/libretro/api_test.cpp)
  target_include_directories(libretro_api_test PRIVATE external/libretro tests/unit)
  target_compile_options(libretro_api_test PRIVATE -Wall -Wextra)
  target_link_libraries(libretro_api_test PRIVATE ${CMAKE_DL_LIBS})
  add_dependencies(libretro_api_test pix68k_libretro)
  add_test(NAME libretro_api COMMAND libretro_api_test $<TARGET_FILE:pix68k_libretro>)
  add_executable(libretro_runtime_test tests/libretro/runtime_test.cpp)
  target_include_directories(libretro_runtime_test PRIVATE external/libretro tests/unit)
  target_compile_options(libretro_runtime_test PRIVATE -Wall -Wextra)
  target_link_libraries(libretro_runtime_test PRIVATE x68k ${CMAKE_DL_LIBS})
  add_dependencies(libretro_runtime_test pix68k_libretro)
  add_test(NAME libretro_runtime COMMAND libretro_runtime_test $<TARGET_FILE:pix68k_libretro>)
  add_test(NAME libretro_human68k COMMAND libretro_runtime_test $<TARGET_FILE:pix68k_libretro>
    $ENV{HOME}/.cache/pix68k/rom ${HUMAN68K_DISK})
  set_tests_properties(libretro_api PROPERTIES TIMEOUT 15)
  set_tests_properties(libretro_runtime PROPERTIES TIMEOUT 240)
  set_tests_properties(libretro_human68k PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
endif()

# ホスト版 (SDL2)。SDL2 がなければ作らない
option(PIX68K_HOST "SDL2 のホスト版をビルドする" ON)
if(PIX68K_HOST)
  option(PIX68K_REQUIRE_SDL2 "SDL2 がなければエラーにする (CI 用)" OFF)
  if(PIX68K_REQUIRE_SDL2)
    find_package(SDL2 CONFIG REQUIRED)
  else()
    find_package(SDL2 CONFIG)
  endif()
  if(SDL2_FOUND)
    add_executable(pix68k host/main.cpp host/host_ether.cpp host/host_nat.cpp host/host_file.cpp host/host_serial.cpp host/host_fuk.cpp host/host_midi.cpp host/alsa_midi.cpp host/fuk_read.cpp host/real_floppy_dev.cpp)
    target_include_directories(pix68k PRIVATE src)
    target_compile_options(pix68k PRIVATE -Wall -Wextra ${PIX68K_AVX_OPTIONS})
    if(WIN32 AND TARGET SDL2::SDL2main)
      # SDL2main の WinMain から main() を呼ぶ。-mconsole で、コマンドプロンプトに出力が出るようにする
      target_link_libraries(pix68k SDL2::SDL2main)
      target_link_options(pix68k PRIVATE -mconsole)
    endif()
    target_link_libraries(pix68k x68k midisynth SDL2::SDL2 Threads::Threads)
    pix68k_utf8(pix68k)
    if(WIN32)
      # MSYS2 の UCRT64: libgcc、libstdc++、winpthread を静的にリンクする (実行には SDL2.dll だけ要る)
      target_link_options(pix68k PRIVATE -static-libgcc -static-libstdc++ -static)
      # RS-232C の TCP と Neptune-X の nat は Winsock を、nat は DNS サーバを調べるのに iphlpapi も使う
      target_link_libraries(pix68k ws2_32 iphlpapi)
    endif()
    pix68k_host_midi(pix68k)
    # Neptune-X の neptune_link=pcap:IF に使う。なければ pcap の口なしで作る
    # (Windows は Npcap の wpcap.dll を実行するときに読む (host/host_ether.cpp) ので、ここでは探さない。ビルドに
    # Npcap の SDK は要らない)
    if(NOT WIN32)
      find_path(PCAP_INCLUDE_DIR pcap.h)
      find_library(PCAP_LIBRARY pcap)
    endif()
    if(NOT WIN32 AND PCAP_INCLUDE_DIR AND PCAP_LIBRARY)
      target_compile_definitions(pix68k PRIVATE PIX68K_HAVE_PCAP)
      target_include_directories(pix68k PRIVATE ${PCAP_INCLUDE_DIR})
      target_link_libraries(pix68k ${PCAP_LIBRARY})
    endif()
    # ROM があれば X68000 を、なければテストパターンを 3 フレーム動かす。SRAM のファイルは読み書きしない
    add_test(NAME host_smoke COMMAND pix68k --frames 3 --no-sram)
    add_test(NAME host_smoke_pattern COMMAND pix68k --test-pattern --frames 3)
    # --config: ファイル名のキーの空の値 (sc6=、cd=) は指定しなかったことになり、ID の重なりのエラーにならない
    add_test(NAME host_config_empty_values COMMAND sh -c
      "printf 'sc6=\\ncd=\\nscsi_ex_rom=\\n' > host_config_empty.cfg && '$<TARGET_FILE:pix68k>' --config host_config_empty.cfg --frames 3 --no-sram --no-audio")
    # Neptune-X: 試験用の口 (echo) で起動する。知らない口と使えない MAC アドレスはエラーで終わる
    add_test(NAME host_neptune COMMAND pix68k --frames 3 --no-sram --no-audio --neptune)
    add_test(NAME host_neptune_bad_link COMMAND pix68k --frames 3 --no-sram --no-audio --neptune-link bogus)
    add_test(NAME host_neptune_bad_mac COMMAND pix68k --frames 3 --no-sram --no-audio --neptune --neptune-mac 01:00:00:00:00:00)
    # 誤りのメッセージで終わること (異常終了で通らないよう、終了コードではなくメッセージを見る)
    set_tests_properties(host_neptune_bad_link PROPERTIES PASS_REGULAR_EXPRESSION "neptune: bad link 'bogus'")
    set_tests_properties(host_neptune_bad_mac PROPERTIES PASS_REGULAR_EXPRESSION "neptune: bad MAC address 01:00:00:00:00:00")
    # TS-6BGA の --ts6bga と --ts6bga-screenshot: 値の誤り、一緒に使えない指定、書き出しと終了コード (ROM があれば)
    add_test(NAME host_ts6bga_args COMMAND sh ${CMAKE_SOURCE_DIR}/tests/host/ts6bga_args_test.sh $<TARGET_FILE:pix68k>)
    add_test(NAME host_ts6bga_shot COMMAND sh ${CMAKE_SOURCE_DIR}/tests/host/ts6bga_args_test.sh $<TARGET_FILE:pix68k> rom)
    set_tests_properties(host_ts6bga_shot PROPERTIES SKIP_RETURN_CODE 77)
    # MIDI ボード: つないで起動する。読めない SoundFont は、知らせて音源なしで続ける
    # (ROM がなければテストパターンになるので飛ばす)
    add_test(NAME host_midi COMMAND sh -c
      "test -f \"$HOME/.cache/pix68k/rom/IPLROM.DAT\" || exit 77; '$<TARGET_FILE:pix68k>' --frames 3 --no-sram --wav host_midi.wav --midi --midi-sf2 /nonexistent.sf2")
    # (Windows の sh は /nonexistent.sf2 を C:/.../nonexistent.sf2 にして渡すので、前に何が付いてもよい)
    set_tests_properties(host_midi PROPERTIES PASS_REGULAR_EXPRESSION "midi: cannot load the SoundFont .*/nonexistent.sf2"
      SKIP_RETURN_CODE 77 ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    # MT-32 の音源: 読めない ROM (ないファイル、大きさの違うファイル) は、知らせて音源なしで続ける
    add_test(NAME host_midi_mt32 COMMAND sh -c
      "test -f \"$HOME/.cache/pix68k/rom/IPLROM.DAT\" || exit 77; '$<TARGET_FILE:pix68k>' --frames 3 --no-sram --wav host_midi_mt32.wav --midi-mt32-ctrl /nonexistent.rom --midi-mt32-pcm '${CMAKE_SOURCE_DIR}/LICENSE'")
    set_tests_properties(host_midi_mt32 PROPERTIES
      PASS_REGULAR_EXPRESSION "midi: cannot load the MT-32 ROMs .*/nonexistent.rom and .*LICENSE: the CONTROL ROM is not"
      SKIP_RETURN_CODE 77 ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    # SC-55mkII の音源: ROM のないディレクトリは、知らせて音源なしで続ける
    add_test(NAME host_midi_sc55 COMMAND sh -c
      "test -f \"$HOME/.cache/pix68k/rom/IPLROM.DAT\" || exit 77; '$<TARGET_FILE:pix68k>' --frames 3 --no-sram --wav host_midi_sc55.wav --midi-sc55 '${CMAKE_SOURCE_DIR}/external'")
    set_tests_properties(host_midi_sc55 PROPERTIES
      PASS_REGULAR_EXPRESSION "midi: .*external: no rom1.bin \\(R15199858, 32768 bytes\\); MIDI is not played"
      SKIP_RETURN_CODE 77 ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    # ホスト OS の MIDI デバイス (midi_out=host): 開けないデバイスは、知らせて音源なしで続ける (ないデバイスの番号を断る。
    # libasound なしでビルドした Linux 版は、使えないと知らせる)
    add_test(NAME host_midi_host_bad_port COMMAND sh -c
      "test -f \"$HOME/.cache/pix68k/rom/IPLROM.DAT\" || exit 77; '$<TARGET_FILE:pix68k>' --frames 3 --no-sram --no-audio --midi-host-port 9999")
    set_tests_properties(host_midi_host_bad_port PROPERTIES
      PASS_REGULAR_EXPRESSION "midi: .*; MIDI is not played"
      SKIP_RETURN_CODE 77 ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    # UART の出力 (ホスト版はファイルに書く): 電源を入れたときのリセットで、16 のチャネルの音を止めるバイト (80 バイト) を書く
    add_test(NAME host_midi_uart COMMAND sh -c
      "test -f \"$HOME/.cache/pix68k/rom/IPLROM.DAT\" || exit 77; '$<TARGET_FILE:pix68k>' --frames 3 --no-sram --no-audio --midi --midi-out uart --midi-dump host_midi_uart.bin && echo \"dump size $(wc -c < host_midi_uart.bin | tr -d ' ')\"")
    set_tests_properties(host_midi_uart PROPERTIES PASS_REGULAR_EXPRESSION "MIDI: UART bytes to host_midi_uart.bin \\(gs\\).*dump size 80"
      SKIP_RETURN_CODE 77 ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    add_test(NAME host_neptune_eth COMMAND pix68k --frames 3 --no-sram --no-audio --neptune-link eth)
    set_tests_properties(host_neptune_eth PROPERTIES PASS_REGULAR_EXPRESSION "link eth is for the bare metal build; using echo"
      ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    # NAT の口で起動する (ROM がなければテストパターンになり、口を開かないので飛ばす)
    add_test(NAME host_neptune_nat COMMAND sh -c
      "test -f \"$HOME/.cache/pix68k/rom/IPLROM.DAT\" || exit 77; '$<TARGET_FILE:pix68k>' --frames 3 --no-sram --no-audio --neptune-link nat; echo \"exit=[$?]\"")
    set_tests_properties(host_neptune_nat PROPERTIES PASS_REGULAR_EXPRESSION "neptune: nat: X68000 10.0.2.15/24.*link nat.*exit=\\[0\\]"
      SKIP_RETURN_CODE 77 ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    set_tests_properties(host_smoke host_smoke_pattern host_config_empty_values host_neptune host_neptune_bad_link
      host_neptune_bad_mac PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    # SRAM のファイル: 大きさの違うファイルを無視すること、一時ファイルと rename で書き戻すこと、次の起動で読むこと
    # 日本語を含むパスの設定ファイルを読む (ROM は要らない)
    add_test(NAME host_utf8_config COMMAND sh ${CMAKE_SOURCE_DIR}/tests/host/utf8_config_test.sh $<TARGET_FILE:pix68k>)
    add_test(NAME host_sram COMMAND sh ${CMAKE_SOURCE_DIR}/tests/host/sram_test.sh $<TARGET_FILE:pix68k>)
    set_tests_properties(host_sram PROPERTIES SKIP_RETURN_CODE 77)
    # --time: Human68k の time コマンドが決めた時刻を出し、同じ時刻なら画面も WAV も同じになる (#149)
    add_test(NAME host_time COMMAND sh ${CMAKE_SOURCE_DIR}/tests/host/time_test.sh $<TARGET_FILE:pix68k> ${HUMAN68K_DISK})
    set_tests_properties(host_time PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    # --time の値の検査 (ROM なしで動く)
    add_test(NAME host_time_args COMMAND sh ${CMAKE_SOURCE_DIR}/tests/host/time_args_test.sh $<TARGET_FILE:pix68k> 0 "showing the test pattern" --frames 1 --no-sram --no-audio)
    # --profile: ほかのオプションの値 (--type "--profile") を拾わない。組み合わせのファイルがなければ終了コード 2 (#231)
    add_test(NAME host_profile_args COMMAND sh ${CMAKE_SOURCE_DIR}/tests/host/profile_args_test.sh $<TARGET_FILE:pix68k>)
    add_test(NAME host_menu COMMAND sh ${CMAKE_SOURCE_DIR}/tests/host/menu_test.sh $<TARGET_FILE:pix68k> "$<$<BOOL:${PIX68K_BUILD_CPU020}>:${X68030_IPLROM}>"
      $<$<NOT:$<BOOL:${PIX68K_BUILD_FPU_BOARD}>>:no-fpu-board>)
    set_tests_properties(host_menu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    # CUE シートの CD-ROM のイメージをつなぎ、メニューで媒体を入れ替える (X68030 の IPL ROM がなければ飛ばす)。X68030 の内蔵 SCSI を使うので、68030 のコアがなければ登録しない
    if(PIX68K_BUILD_CPU020)
    add_test(NAME host_cdrom COMMAND sh ${CMAKE_SOURCE_DIR}/tests/host/cdrom_test.sh $<TARGET_FILE:pix68k> ${X68030_IPLROM})
    set_tests_properties(host_cdrom PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    endif()
  else()
    message(STATUS "SDL2 が見つからないので、ホスト版 (pix68k) はビルドしない")
  endif()
endif()

add_executable(ts6bga_test tests/unit/ts6bga_test.cpp)
target_link_libraries(ts6bga_test x68k Threads::Threads)
target_compile_options(ts6bga_test PRIVATE -Wall -Wextra)
add_test(NAME ts6bga_test COMMAND ts6bga_test)

add_executable(ts6bga_blt_test tests/unit/ts6bga_blt_test.cpp)
target_link_libraries(ts6bga_blt_test x68k)
target_compile_options(ts6bga_blt_test PRIVATE -Wall -Wextra)
add_test(NAME ts6bga_blt_test COMMAND ts6bga_blt_test)
