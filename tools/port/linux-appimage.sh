#!/bin/sh
# Build a port's Linux launcher as an AppImage: <Game>-x86_64.AppImage.
#
# The launcher is built with the Flatlift Linux SDK (old glibc sysroot, static
# libc++) against static SDL3, SDL3_ttf, FreeType, curl, OpenSSL, libarchive, xz
# and zlib, so it needs only glibc and the libraries SDL loads at run time (X11,
# Wayland, PulseAudio, ALSA, the GPU driver). Nothing else is bundled. The AppImage
# holds the launcher, its fonts and the port's source/ (port-build.ini, config/,
# overrides/, the launcher theme).
#
# Usage: tools/port/linux-appimage.sh PORT_DIR [OUT_DIR]
# Needs: tools/port/linux-runtime.sh run first (SDK, static SDL3/SDL3_ttf/FreeType),
# perl (OpenSSL), cmake, ninja, appimagetool. OUT_DIR defaults to build/release.
set -eu
FL="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
PORT="$(CDPATH= cd -- "${1:?usage: linux-appimage.sh PORT_DIR [OUT_DIR]}" && pwd)"
OUT="${2:-$FL/build/release}"
W="$FL/build/linux-sdk"
SDK="${FLATLIFT_SDK:-$W/flatlift-sdk-21.1.8-1-linux-x86_64}"
P="$W/prefix"
ZLIB=1.3.1
XZ=5.8.1
OPENSSL=3.5.4
CURL=8.17.0
LIBARCHIVE=3.8.2
[ -f "$W/linux.cmake" ] && [ -f "$P/lib/libSDL3.a" ] || { echo "Run tools/port/linux-runtime.sh first" >&2; exit 1; }
[ -f "$PORT/port-build.ini" ] && [ -f "$PORT/config/game.c" ] || { echo "$PORT is not a port (port-build.ini, config/game.c)" >&2; exit 1; }
command -v appimagetool >/dev/null || { echo "appimagetool not found" >&2; exit 1; }
mkdir -p "$W/downloads" "$W/src" "$OUT"
cd "$W"

fetch() { # url sha256 file
    if [ ! -f "downloads/$3" ]; then
        curl -fL --retry 3 -o "downloads/$3.part" "$1"
        mv "downloads/$3.part" "downloads/$3"
    fi
    echo "$2  downloads/$3" | sha256sum -c --quiet -
}
fetch "https://zlib.net/fossils/zlib-$ZLIB.tar.gz" \
    9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23 "zlib-$ZLIB.tar.gz"
fetch "https://github.com/tukaani-project/xz/releases/download/v$XZ/xz-$XZ.tar.xz" \
    0b54f79df85912504de0b14aec7971e3f964491af1812d83447005807513cd9e "xz-$XZ.tar.xz"
fetch "https://github.com/openssl/openssl/releases/download/openssl-$OPENSSL/openssl-$OPENSSL.tar.gz" \
    967311f84955316969bdb1d8d4b983718ef42338639c621ec4c34fddef355e99 "openssl-$OPENSSL.tar.gz"
fetch "https://curl.se/download/curl-$CURL.tar.xz" \
    955f6e729ad6b3566260e8fef68620e76ba3c31acf0a18524416a185acf77992 "curl-$CURL.tar.xz"
fetch "https://github.com/libarchive/libarchive/releases/download/v$LIBARCHIVE/libarchive-$LIBARCHIVE.tar.xz" \
    db0dee91561cbd957689036a3a71281efefd131d35d1d98ebbc32720e4da58e2 "libarchive-$LIBARCHIVE.tar.xz"
for a in "zlib-$ZLIB.tar.gz" "xz-$XZ.tar.xz" "openssl-$OPENSSL.tar.gz" "curl-$CURL.tar.xz" "libarchive-$LIBARCHIVE.tar.xz"; do
    d="src/${a%.tar.*}"; [ -d "$d" ] || tar -xf "downloads/$a" -C src
done

cm() { # source build [options]
    s="$1" b="$2"; shift 2
    cmake -S "$s" -B "$b" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$W/linux.cmake" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$P" -DCMAKE_PREFIX_PATH="$P" -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF "$@"
    cmake --build "$b" --target install
}
JOBS="$(nproc)"

# zlib: its configure, for a static-only install.
if [ ! -f "$P/lib/libz.a" ]; then
    rm -rf build-zlib; cp -a "src/zlib-$ZLIB" build-zlib
    (cd build-zlib && CC="$SDK/bin/clang" AR="$SDK/bin/llvm-ar" RANLIB="$SDK/bin/llvm-ranlib" CFLAGS="-O2 -fPIC" \
        ./configure --static --prefix="$P" && make -j"$JOBS" install)
fi
[ -f "$P/lib/liblzma.a" ] || cm "src/xz-$XZ" build-xz \
    -DXZ_NLS=OFF -DXZ_DOXYGEN=OFF -DXZ_TOOL_XZ=OFF -DXZ_TOOL_XZDEC=OFF -DXZ_TOOL_LZMADEC=OFF \
    -DXZ_TOOL_LZMAINFO=OFF -DXZ_TOOL_SCRIPTS=OFF -DXZ_TOOL_SYMLINKS=OFF -DXZ_TOOL_SYMLINKS_LZMA=OFF
# OpenSSL: libraries only. Its default certificate paths are /etc/ssl (cert.pem,
# certs/); the launcher also looks for the distribution's CA bundle.
if [ ! -f "$P/lib/libcrypto.a" ]; then
    rm -rf build-openssl; cp -a "src/openssl-$OPENSSL" build-openssl
    (cd build-openssl && CC="$SDK/bin/clang" AR="$SDK/bin/llvm-ar" RANLIB="$SDK/bin/llvm-ranlib" \
        ./Configure linux-x86_64 no-shared no-tests no-docs no-apps no-module \
        --prefix="$P" --libdir=lib --openssldir=/etc/ssl &&
     make -j"$JOBS" build_libs && make install_dev)
fi
# curl: HTTPS downloads only.
[ -f "$P/lib/libcurl.a" ] || cm "src/curl-$CURL" build-curl \
    -DBUILD_CURL_EXE=OFF -DBUILD_STATIC_LIBS=ON -DHTTP_ONLY=ON -DCURL_USE_OPENSSL=ON -DOPENSSL_USE_STATIC_LIBS=ON \
    -DCURL_USE_LIBPSL=OFF -DUSE_LIBIDN2=OFF -DUSE_NGHTTP2=OFF -DCURL_USE_LIBSSH2=OFF -DCURL_BROTLI=OFF \
    -DCURL_ZSTD=OFF -DCURL_DISABLE_LDAP=ON -DCURL_CA_BUNDLE=none -DCURL_CA_PATH=none -DCURL_CA_FALLBACK=ON \
    -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF -DCURL_USE_PKGCONFIG=OFF
# libarchive: tar.xz and zip extraction.
[ -f "$P/lib/libarchive.a" ] || cm "src/libarchive-$LIBARCHIVE" build-libarchive \
    -DENABLE_TAR=OFF -DENABLE_CPIO=OFF -DENABLE_CAT=OFF -DENABLE_UNZIP=OFF -DENABLE_TEST=OFF \
    -DENABLE_OPENSSL=OFF -DENABLE_MBEDTLS=OFF -DENABLE_NETTLE=OFF -DENABLE_CNG=OFF -DENABLE_LIBB2=OFF \
    -DENABLE_LZ4=OFF -DENABLE_ZSTD=OFF -DENABLE_BZip2=OFF -DENABLE_LIBXML2=OFF -DENABLE_EXPAT=OFF \
    -DENABLE_PCREPOSIX=OFF -DENABLE_PCRE2POSIX=OFF -DENABLE_ICONV=OFF -DENABLE_ACL=OFF -DENABLE_XATTR=OFF \
    -DENABLE_LZMA=ON -DENABLE_ZLIB=ON
rm -f "$P"/lib/libarchive.so* # only the static library is linked

# The launcher, for this port.
NAME="$(sed -n 's/.*fl_game_name *= *"\([^"]*\)".*/\1/p' "$PORT/config/game.c")"
[ -n "$NAME" ] || { echo "No fl_game_name in $PORT/config/game.c" >&2; exit 1; }
SLUG="$(printf '%s' "$NAME" | tr -c 'A-Za-z0-9_.-' '-')"
B="$W/build-launcher-$SLUG"
cmake -S "$FL/launcher" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$W/linux.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$P" -DOPENSSL_ROOT_DIR="$P" -DOPENSSL_USE_STATIC_LIBS=ON -DBUILD_TESTING=OFF \
    -DPORT_GAME_CONFIG="$PORT/config/game.c" -DPORT_LAUNCHER_THEME="$PORT/assets/launcher/theme.ini" \
    -DPORT_SOURCE_DIR="$PORT" -DPORT_LAUNCHER_NAME="$SLUG"
cmake --build "$B" --target port-launcher

# AppDir: the launcher looks for assets/ and source/ beside its executable.
A="$B/AppDir"
rm -rf "$A"; mkdir -p "$A/usr/bin"
cp "$B/$SLUG" "$A/usr/bin/"
cp -r "$B/assets" "$A/usr/bin/"
# source/ straight from the port, so removed overrides never linger.
mkdir -p "$A/usr/bin/source"; cp "$PORT/port-build.ini" "$A/usr/bin/source/"
for d in config overrides; do [ -d "$PORT/$d" ] && cp -r "$PORT/$d" "$A/usr/bin/source/"; done
cat > "$A/AppRun" <<EOF
#!/bin/sh
# Builds go beside the .AppImage (launcher/main.cpp); children drop these variables.
export FLATLIFT_APPIMAGE=1
exec "\$(dirname "\$(readlink -f "\$0")")/usr/bin/$SLUG" "\$@"
EOF
chmod +x "$A/AppRun"
ICON="$PORT/assets/launcher/icon.png"
if [ ! -f "$ICON" ]; then
    ICON="$PORT/assets/launcher/$(sed -n 's/^artwork=//p' "$PORT/assets/launcher/theme.ini")"
    echo "note: no assets/launcher/icon.png; using $ICON as the AppImage icon" >&2
fi
cp "$ICON" "$A/$SLUG.png"
cat > "$A/$SLUG.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=$NAME
Comment=$NAME launcher (Flatlift native port)
Exec=$SLUG
Icon=$SLUG
Categories=Game;
Terminal=false
EOF
mkdir -p "$A/usr/share/licenses"
cp "$W/src/curl-$CURL/COPYING" "$A/usr/share/licenses/curl.txt"
cp "$W/src/openssl-$OPENSSL/LICENSE.txt" "$A/usr/share/licenses/OpenSSL.txt"
cp "$W/src/libarchive-$LIBARCHIVE/COPYING" "$A/usr/share/licenses/libarchive.txt"
cp "$W/src/xz-$XZ/COPYING" "$A/usr/share/licenses/xz.txt"
cp "$W/src/zlib-$ZLIB/LICENSE" "$A/usr/share/licenses/zlib.txt"
for f in "$W/src/SDL3-"*/LICENSE.txt; do cp "$f" "$A/usr/share/licenses/SDL3.txt"; done
for f in "$W/src/SDL3_ttf-"*/LICENSE.txt; do cp "$f" "$A/usr/share/licenses/SDL3_ttf.txt"; done
for f in "$W/src/freetype-"*/docs/FTL.TXT; do cp "$f" "$A/usr/share/licenses/FreeType.txt"; done
[ -d "$PORT/licenses" ] && cp "$PORT"/licenses/* "$A/usr/share/licenses/"
[ -f "$PORT/LICENSE" ] && cp "$PORT/LICENSE" "$A/usr/share/licenses/$SLUG-port.txt"

IMAGE="$OUT/$SLUG-x86_64.AppImage"
ARCH=x86_64 appimagetool --no-appstream "$A" "$IMAGE"
echo "$IMAGE"
