# Linux の上で、Windows (x86_64) のホスト版 (pix68k.exe) を MinGW-w64 でクロスビルドする toolchain ファイル。
# Ubuntu / Debian では g++-mingw-w64-x86-64-posix を入れる (std::thread を使うので、スレッドが posix の版)。
# SDL2 は MinGW 版の開発用ファイル (libsdl-org/SDL のリリースの SDL2-devel-<版>-mingw.tar.gz) を展開し、
# その x86_64-w64-mingw32 のディレクトリを PIX68K_SDL2_MINGW に渡す:
#   cmake -S . -B build-mingw -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake \
#     -DPIX68K_SDL2_MINGW=/opt/SDL2-2.30.9/x86_64-w64-mingw32 -DCMAKE_BUILD_TYPE=Release -DPIX68K_REQUIRE_SDL2=ON
#   cmake --build build-mingw --target pix68k
# 試験 (ctest) は Windows の上でないと動かない (Windows の上でのビルドは docs/build-and-test.md)
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc-posix)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++-posix)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
set(PIX68K_SDL2_MINGW "" CACHE PATH "SDL2 の MinGW 版の x86_64-w64-mingw32 のディレクトリ")
set(CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32 ${PIX68K_SDL2_MINGW})
# (キャッシュに置かず、PIX68K_SDL2_MINGW を変えたら探し直すように、ふつうの変数にする)
if(PIX68K_SDL2_MINGW)
  set(SDL2_DIR ${PIX68K_SDL2_MINGW}/lib/cmake/SDL2)
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
