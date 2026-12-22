#!/bin/sh
# Cross-build a port's Windows launcher from Linux and package it:
# <Game>-windows-x86_64.zip with <Game>Launcher.exe, flatlift-tools.exe, SDL3.dll,
# SDL3_ttf.dll, fonts, the port's theme and source/ (port-build.ini, config/,
# overrides/), licenses and a README. curl (Schannel), libarchive, zlib and the
# C++ runtime are linked statically.
#
# Usage: tools/port/windows-launcher.sh PORT_DIR [OUT_DIR]
# Needs: tools/port/windows-runtime.sh run first (LLVM-MinGW, SDL3/SDL3_ttf devel
# packages), cmake, ninja. OUT_DIR defaults to build/release.
set -eu
FL="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
PORT="$(CDPATH= cd -- "${1:?usage: windows-launcher.sh PORT_DIR [OUT_DIR]}" && pwd)"
OUT="${2:-$FL/build/release}"
SDK="$FL/build/windows-sdk"
P="$SDK/prefix"
LLVM_MINGW=llvm-mingw-20261020-ucrt-ubuntu-22.04-x86_64
SDL=3.4.22
SDL_TTF=3.2.2
ZLIB=1.3.1
CURL=8.18.0
LIBARCHIVE=3.8.2
SDL_DIR="$SDK/src/SDL3-$SDL/x86_64-w64-mingw32"
TTF_DIR="$SDK/src/SDL3_ttf-$SDL_TTF/x86_64-w64-mingw32"
[ -d "$SDL_DIR" ] && [ -d "$TTF_DIR" ] && [ -d "$SDK/src/$LLVM_MINGW" ] ||
    { echo "Run tools/port/windows-runtime.sh first" >&2; exit 1; }
[ -f "$PORT/port-build.ini" ] && [ -f "$PORT/config/game.c" ] || { echo "$PORT is not a port (port-build.ini, config/game.c)" >&2; exit 1; }
mkdir -p "$SDK/src" "$P" "$OUT"
cd "$SDK"

fetch() { # url sha256 file
    if [ ! -f "$3" ]; then
        curl -fL --retry 3 -o "$3.part" "$1"
        mv "$3.part" "$3"
    fi
    echo "$2  $3" | sha256sum -c --quiet -
    [ -d "src/${3%.tar.*}" ] || tar -xf "$3" -C src
}
fetch "https://github.com/madler/zlib/releases/download/v$ZLIB/zlib-$ZLIB.tar.xz" \
    38ef96b8dfe510d42707d9c781877914792541133e1870841463bfa73f883e32 "zlib-$ZLIB.tar.xz"
fetch "https://github.com/curl/curl/releases/download/curl-$(echo "$CURL" | tr . _)/curl-$CURL.tar.xz" \
    40df79166e74aa20149365e11ee4c798a46ad57c34e4f68fd13100e2c9a91946 "curl-$CURL.tar.xz"
fetch "https://github.com/libarchive/libarchive/releases/download/v$LIBARCHIVE/libarchive-$LIBARCHIVE.tar.xz" \
    db0dee91561cbd957689036a3a71281efefd131d35d1d98ebbc32720e4da58e2 "libarchive-$LIBARCHIVE.tar.xz"

CC_DIR="$SDK/src/$LLVM_MINGW"
cat > windows.cmake <<EOF
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER "$CC_DIR/bin/x86_64-w64-mingw32-clang")
set(CMAKE_CXX_COMPILER "$CC_DIR/bin/x86_64-w64-mingw32-clang++")
set(CMAKE_RC_COMPILER "$CC_DIR/bin/x86_64-w64-mingw32-windres")
set(CMAKE_FIND_ROOT_PATH "$CC_DIR/x86_64-w64-mingw32" "$P")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
EOF
cm() { # source build [options]
    s="$1" b="$2"; shift 2
    cmake -S "$s" -B "$b" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$SDK/windows.cmake" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$P" -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF "$@"
    cmake --build "$b" --target install
}
ZLIB_A="$P/lib/libzlibstatic.a"
[ -f "$ZLIB_A" ] || cm "src/zlib-$ZLIB" "build-zlib-$ZLIB" -DZLIB_BUILD_EXAMPLES=OFF
[ -f "$P/lib/libcurl.a" ] || cm "src/curl-$CURL" "build-curl-$CURL" \
    -DBUILD_CURL_EXE=OFF -DCURL_USE_SCHANNEL=ON -DCURL_USE_OPENSSL=OFF -DCURL_USE_LIBPSL=OFF -DCURL_ZLIB=OFF \
    -DCURL_USE_LIBSSH2=OFF -DCURL_DISABLE_LDAP=ON -DCURL_DISABLE_LDAPS=ON
[ -f "$P/lib/libarchive.a" ] || cm "src/libarchive-$LIBARCHIVE" "build-libarchive-$LIBARCHIVE" \
    -DENABLE_TEST=OFF -DENABLE_TAR=OFF -DENABLE_CPIO=OFF -DENABLE_CAT=OFF -DENABLE_WERROR=OFF \
    -DENABLE_OPENSSL=OFF -DENABLE_MBEDTLS=OFF -DENABLE_NETTLE=OFF -DENABLE_LIBXML2=OFF -DENABLE_EXPAT=OFF \
    -DENABLE_LZMA=OFF -DENABLE_LZ4=OFF -DENABLE_ZSTD=OFF -DENABLE_BZip2=OFF -DENABLE_ICONV=OFF -DENABLE_ZLIB=ON \
    -DZLIB_LIBRARY="$ZLIB_A" -DZLIB_INCLUDE_DIR="$P/include"

# The launcher, for this port.
NAME="$(sed -n 's/.*fl_game_name *= *"\([^"]*\)".*/\1/p' "$PORT/config/game.c")"
[ -n "$NAME" ] || { echo "No fl_game_name in $PORT/config/game.c" >&2; exit 1; }
SLUG="$(printf '%s' "$NAME" | tr -c 'A-Za-z0-9_.-' '-')"
B="$SDK/build-launcher-$SLUG"
rm -rf "$B/assets/port" # copied fresh from the port
cmake -S "$FL/launcher" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$SDK/windows.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$P;$SDL_DIR;$TTF_DIR" -DSDL3_DIR="$SDL_DIR/lib/cmake/SDL3" \
    -DSDL3_ttf_DIR="$TTF_DIR/lib/cmake/SDL3_ttf" -DCURL_DIR="$P/lib/cmake/CURL" \
    -DZLIB_LIBRARY="$ZLIB_A" -DZLIB_INCLUDE_DIR="$P/include" \
    -DLibArchive_LIBRARY="$P/lib/libarchive.a" -DLibArchive_INCLUDE_DIR="$P/include" \
    -DCMAKE_EXE_LINKER_FLAGS=-static -DBUILD_TESTING=OFF \
    -DPORT_GAME_CONFIG="$PORT/config/game.c" -DPORT_LAUNCHER_THEME="$PORT/assets/launcher/theme.ini" \
    -DPORT_SOURCE_DIR="$PORT" -DPORT_LAUNCHER_NAME="${SLUG}Launcher"
cmake --build "$B" --target port-launcher flatlift-tools

# Release folder and zip.
R="$OUT/$SLUG-windows-x86_64"
rm -rf "$R" "$R.zip"; mkdir -p "$R/licenses"
cp "$B/${SLUG}Launcher.exe" "$B/flatlift-tools.exe" "$B/SDL3.dll" "$B/SDL3_ttf.dll" "$R/"
cp -r "$B/assets" "$R/"
# source/ straight from the port, so removed overrides never linger.
mkdir -p "$R/source"; cp "$PORT/port-build.ini" "$R/source/"
for d in config overrides; do [ -d "$PORT/$d" ] && cp -r "$PORT/$d" "$R/source/"; done
cp "$SDK/src/SDL3-$SDL/LICENSE.txt" "$R/licenses/SDL3.txt"
cp "$SDK/src/SDL3_ttf-$SDL_TTF/LICENSE.txt" "$R/licenses/SDL3_ttf.txt"
cp "$SDK/src/curl-$CURL/COPYING" "$R/licenses/curl.txt"
cp "$SDK/src/libarchive-$LIBARCHIVE/COPYING" "$R/licenses/libarchive.txt"
cp "$SDK/src/zlib-$ZLIB/LICENSE" "$R/licenses/zlib.txt"
cp "$CC_DIR/LICENSE.TXT" "$R/licenses/LLVM-MinGW.txt"
[ -d "$PORT/licenses" ] && cp "$PORT"/licenses/* "$R/licenses/"
[ -f "$PORT/LICENSE" ] && cp "$PORT/LICENSE" "$R/licenses/$SLUG-port.txt"
[ -f "$PORT/THIRD_PARTY_NOTICES.md" ] && cp "$PORT/THIRD_PARTY_NOTICES.md" "$R/"
cat > "$R/README.txt" <<EOF
$NAME launcher - Windows x86_64

Extract the whole folder and run ${SLUG}Launcher.exe.
If Windows says "Windows protected your PC", the launcher is just not
code-signed: click More info, then Run anyway.

1. Setup: choose your $NAME folder; its disc image is found automatically
   (Add disc if it is elsewhere).
2. Download the build tools when asked (about 200 MiB, once; shared with
   other Flatlift ports under %LOCALAPPDATA%\\Flatlift).
3. Build, then Play game.

Builds, logs and saves go to the data folder: a build subfolder beside the
launcher unless you choose another in Setup. Your game files are never changed.

No game files are included. Licenses: licenses\\ and THIRD_PARTY_NOTICES.md.
EOF
(cd "$OUT" && cmake -E tar cf "$SLUG-windows-x86_64.zip" --format=zip "$SLUG-windows-x86_64")
(cd "$OUT" && sha256sum "$SLUG-windows-x86_64.zip" > "$SLUG-windows-x86_64.zip.sha256")
echo "$OUT/$SLUG-windows-x86_64.zip"
