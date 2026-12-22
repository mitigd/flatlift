#!/bin/sh
# Cross-build the Windows x64 runtime from Linux and stage what the launcher's
# Windows game build needs in build/windows/:
#   flatlift.exe, libflatlift_win32_rt.a, libflatlift_menu.a,
#   sdk/include, sdk/lib (import libs), sdk/bin (DLLs shipped beside the game).
# With a DEST argument it also writes a complete Flatlift bundle there
# (runtime/, winedll/build/bin/, build/windows/) for a launcher's flatlift/ folder.
#
# Usage: tools/port/windows-runtime.sh [DEST]
# Needs: curl, cmake, ninja, meson, pkg-config, Vulkan headers in /usr/include.
set -eu
FL="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
SDK="$FL/build/windows-sdk"
LLVM_MINGW=llvm-mingw-20261020-ucrt-ubuntu-22.04-x86_64
SDL=3.4.22
SDL_TTF=3.2.2
FREETYPE=2.13.3
CAPSTONE=5.0.6

mkdir -p "$SDK/src" "$SDK/prefix/include" "$SDK/prefix/lib/pkgconfig"
cd "$SDK"

fetch() { # url sha256 file
    if [ ! -f "$3" ]; then
        curl -fL --retry 3 -o "$3.part" "$1"
        mv "$3.part" "$3"
    fi
    echo "$2  $3" | sha256sum -c --quiet -
}
fetch "https://github.com/mstorsjo/llvm-mingw/releases/download/20261020/$LLVM_MINGW.tar.xz" \
    55064b60b991a1e1e8090b8c2f84e82b22cfe5903d12c159d65064cf5e8ae335 "$LLVM_MINGW.tar.xz"
fetch "https://github.com/libsdl-org/SDL/releases/download/release-$SDL/SDL3-devel-$SDL-mingw.tar.gz" \
    ae41d22d9ce52214e9d691415caaa1205d9e3eedd0a903a87b0202dba73975c0 "SDL3-devel-$SDL-mingw.tar.gz"
fetch "https://github.com/libsdl-org/SDL_ttf/releases/download/release-$SDL_TTF/SDL3_ttf-devel-$SDL_TTF-mingw.tar.gz" \
    bb57f26787d6a2e108158562feb061fcdf6f68a110f9c8cf9af42ff343d4e41c "SDL3_ttf-devel-$SDL_TTF-mingw.tar.gz"
fetch "https://download.savannah.gnu.org/releases/freetype/freetype-$FREETYPE.tar.xz" \
    0550350666d427c74daeb85d5ac7bb353acba5f76956395995311a9c6f063289 "freetype-$FREETYPE.tar.xz"
fetch "https://github.com/capstone-engine/capstone/archive/refs/tags/$CAPSTONE.tar.gz" \
    240ebc834c51aae41ca9215d3190cc372fd132b9c5c8aa2d5f19ca0c325e28f9 "capstone-$CAPSTONE.tar.gz"

[ -d "src/$LLVM_MINGW" ]       || tar -xf "$LLVM_MINGW.tar.xz" -C src
[ -d "src/SDL3-$SDL" ]         || tar -xf "SDL3-devel-$SDL-mingw.tar.gz" -C src
[ -d "src/SDL3_ttf-$SDL_TTF" ] || tar -xf "SDL3_ttf-devel-$SDL_TTF-mingw.tar.gz" -C src
[ -d "src/freetype-$FREETYPE" ] || tar -xf "freetype-$FREETYPE.tar.xz" -C src
[ -d "src/capstone-$CAPSTONE" ] || tar -xf "capstone-$CAPSTONE.tar.gz" -C src

BIN="$SDK/src/$LLVM_MINGW/bin"
P="$SDK/prefix"
SDL_DIR="$SDK/src/SDL3-$SDL/x86_64-w64-mingw32"
TTF_DIR="$SDK/src/SDL3_ttf-$SDL_TTF/x86_64-w64-mingw32"

cat > windows.cmake <<EOF
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER "$BIN/x86_64-w64-mingw32-clang")
set(CMAKE_CXX_COMPILER "$BIN/x86_64-w64-mingw32-clang++")
set(CMAKE_RC_COMPILER "$BIN/x86_64-w64-mingw32-windres")
set(CMAKE_FIND_ROOT_PATH "$SDK/src/$LLVM_MINGW/x86_64-w64-mingw32" "$P")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
EOF

# SDL3_ttf's .pc names the machine it was built on.
sed -i 's|^prefix=.*|prefix=${pcfiledir}/../..|' "$TTF_DIR/lib/pkgconfig/sdl3-ttf.pc"

if [ ! -f "$P/lib/libfreetype.a" ]; then
    cmake -S "src/freetype-$FREETYPE" -B build-freetype -G Ninja -DCMAKE_TOOLCHAIN_FILE="$SDK/windows.cmake" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$P" -DBUILD_SHARED_LIBS=OFF \
        -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON
    cmake --build build-freetype --target install
fi
if [ ! -f "$P/lib/libcapstone.a" ]; then
    cmake -S "src/capstone-$CAPSTONE" -B build-capstone -G Ninja -DCMAKE_TOOLCHAIN_FILE="$SDK/windows.cmake" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$P" -DCAPSTONE_BUILD_SHARED=OFF \
        -DCAPSTONE_BUILD_TESTS=OFF -DCAPSTONE_BUILD_CSTOOL=OFF -DCAPSTONE_ARCHITECTURE_DEFAULT=OFF -DCAPSTONE_X86_SUPPORT=ON
    cmake --build build-capstone --target install
fi
# flatlift includes <capstone/capstone.h>; capstone.pc only adds include/capstone.
ln -sfn . "$P/include/capstone/capstone"

# Vulkan: headers from the host, an import library for the Windows loader.
cp -r /usr/include/vulkan /usr/include/vk_video "$P/include/"
{ echo "LIBRARY vulkan-1.dll"; echo EXPORTS
  grep -hoE "VKAPI_CALL vk[A-Za-z0-9]+\(" /usr/include/vulkan/vulkan_core.h /usr/include/vulkan/vulkan_win32.h |
      sed 's/VKAPI_CALL //; s/(//' | sort -u; } > vulkan-1.def
"$BIN/llvm-dlltool" -m i386:x86-64 -d vulkan-1.def -l "$P/lib/libvulkan-1.a"
cat > "$P/lib/pkgconfig/vulkan.pc" <<EOF
prefix=$P
Name: vulkan
Description: Vulkan loader import library
Version: 1.4.0
Libs: -L\${prefix}/lib -lvulkan-1
Cflags: -I\${prefix}/include
EOF

cat > cross-mingw.ini <<EOF
[binaries]
c = '$BIN/x86_64-w64-mingw32-clang'
cpp = '$BIN/x86_64-w64-mingw32-clang++'
ar = '$BIN/llvm-ar'
strip = '$BIN/llvm-strip'
windres = '$BIN/x86_64-w64-mingw32-windres'
pkg-config = 'pkg-config'

[properties]
pkg_config_libdir = ['$P/lib/pkgconfig', '$SDL_DIR/lib/pkgconfig', '$TTF_DIR/lib/pkgconfig']

[host_machine]
system = 'windows'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF

cd "$FL"
[ -f build/windows-rt/build.ninja ] ||
    meson setup build/windows-rt --cross-file "$SDK/cross-mingw.ini" --buildtype=release
ninja -C build/windows-rt flatlift.exe libflatlift_win32_rt.a libflatlift_menu.a

OUT="$FL/build/windows"
rm -rf "$OUT"
mkdir -p "$OUT/sdk/include" "$OUT/sdk/lib" "$OUT/sdk/bin"
cp build/windows-rt/flatlift.exe "$OUT/"
# Meson's link_whole archives are thin (they name objects in the build tree);
# write self-contained copies.
for lib in libflatlift_win32_rt.a libflatlift_menu.a; do
    printf 'create %s\naddlib %s\nsave\nend\n' "$OUT/$lib" "build/windows-rt/$lib" | "$BIN/llvm-ar" -M
done
cp -r "$SDL_DIR/include/SDL3" "$TTF_DIR/include/SDL3_ttf" "$P/include/freetype2" "$P/include/vulkan" "$P/include/vk_video" "$OUT/sdk/include/"
cp "$SDL_DIR/lib/libSDL3.dll.a" "$TTF_DIR/lib/libSDL3_ttf.dll.a" "$P/lib/libfreetype.a" "$P/lib/libvulkan-1.a" "$OUT/sdk/lib/"
cp "$SDL_DIR/bin/SDL3.dll" "$TTF_DIR/bin/SDL3_ttf.dll" "$OUT/sdk/bin/"
echo "Staged $OUT"

if [ $# -gt 0 ]; then
    DEST="$1"
    mkdir -p "$DEST/build" "$DEST/winedll/build"
    rm -rf "$DEST/runtime" "$DEST/build/windows" "$DEST/winedll/build/bin"
    cp -r runtime "$DEST/runtime"
    cp -r winedll/build/bin "$DEST/winedll/build/bin"
    cp -r "$OUT" "$DEST/build/windows"
    echo "Bundled Flatlift in $DEST"
fi
