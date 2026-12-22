#!/bin/sh
# Build the Linux runtime with the Flatlift Linux SDK and stage what the launcher's
# Linux game build needs in build/linux/:
#   flatlift, libflatlift_win32_rt.a, libflatlift_menu.a,
#   sdk/include, sdk/lib (static SDL3, SDL3_ttf, FreeType; a link stub for libvulkan.so.1).
# Games link these statically: a build is one executable that needs only glibc and
# the GPU driver's Vulkan loader. With a DEST argument it also writes a complete
# Flatlift bundle there (runtime/, winedll/build/bin/, build/linux/).
#
# Usage: tools/port/linux-runtime.sh [DEST]
# Needs: the SDK from tools/port/linux-sdk.sh (or FLATLIFT_SDK=DIR), curl, cmake,
# ninja, meson, pkg-config, python3, wayland-scanner, Vulkan headers in /usr/include.
set -eu
FL="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
W="$FL/build/linux-sdk"
SDK="${FLATLIFT_SDK:-$W/flatlift-sdk-21.1.8-1-linux-x86_64}"
SYSROOT="$SDK/sysroot"
P="$W/prefix"
SDL=3.4.22
SDL_TTF=3.2.2
FREETYPE=2.13.3
CAPSTONE=5.0.6
[ -x "$SDK/bin/clang" ] || { echo "No SDK at $SDK; run tools/port/linux-sdk.sh" >&2; exit 1; }
mkdir -p "$W/downloads" "$W/src" "$P/lib/pkgconfig" "$P/include"
cd "$W"

fetch() { # url sha256 file
    if [ ! -f "downloads/$3" ]; then
        curl -fL --retry 3 -o "downloads/$3.part" "$1"
        mv "downloads/$3.part" "downloads/$3"
    fi
    echo "$2  downloads/$3" | sha256sum -c --quiet -
}
fetch "https://github.com/libsdl-org/SDL/releases/download/release-$SDL/SDL3-$SDL.tar.gz" \
    60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427 "SDL3-$SDL.tar.gz"
fetch "https://github.com/libsdl-org/SDL_ttf/releases/download/release-$SDL_TTF/SDL3_ttf-$SDL_TTF.tar.gz" \
    63547d58d0185c833213885b635a2c0548201cc8f301e6587c0be1a67e1e045d "SDL3_ttf-$SDL_TTF.tar.gz"
fetch "https://download.savannah.gnu.org/releases/freetype/freetype-$FREETYPE.tar.xz" \
    0550350666d427c74daeb85d5ac7bb353acba5f76956395995311a9c6f063289 "freetype-$FREETYPE.tar.xz"
fetch "https://github.com/capstone-engine/capstone/archive/refs/tags/$CAPSTONE.tar.gz" \
    240ebc834c51aae41ca9215d3190cc372fd132b9c5c8aa2d5f19ca0c325e28f9 "capstone-$CAPSTONE.tar.gz"
for a in "SDL3-$SDL.tar.gz" "SDL3_ttf-$SDL_TTF.tar.gz" "freetype-$FREETYPE.tar.xz" "capstone-$CAPSTONE.tar.gz"; do
    d="src/${a%.tar.*}"; [ -d "$d" ] || tar -xf "downloads/$a" -C src
done

# The SDK's clang already defaults to its sysroot, libc++, compiler-rt and lld.
cat > linux.cmake <<EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER "$SDK/bin/clang")
set(CMAKE_CXX_COMPILER "$SDK/bin/clang++")
set(CMAKE_AR "$SDK/bin/llvm-ar")
set(CMAKE_RANLIB "$SDK/bin/llvm-ranlib")
set(CMAKE_SYSROOT "$SYSROOT")
set(CMAKE_FIND_ROOT_PATH "$SYSROOT" "$P")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
EOF
cm() { # source build [options]
    s="$1" b="$2"; shift 2
    cmake -S "$s" -B "$b" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$W/${TOOLCHAIN:-linux.cmake}" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$P" -DCMAKE_PREFIX_PATH="$P" -DBUILD_SHARED_LIBS=OFF "$@"
    cmake --build "$b" --target install
}

[ -f "$P/lib/libfreetype.a" ] || cm "src/freetype-$FREETYPE" build-freetype \
    -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON
[ -f "$P/lib/libcapstone.a" ] || cm "src/capstone-$CAPSTONE" build-capstone \
    -DCAPSTONE_BUILD_SHARED=OFF -DCAPSTONE_BUILD_TESTS=OFF -DCAPSTONE_BUILD_CSTOOL=OFF \
    -DCAPSTONE_ARCHITECTURE_DEFAULT=OFF -DCAPSTONE_X86_SUPPORT=ON
# flatlift includes <capstone/capstone.h>; capstone.pc only adds include/capstone.
ln -sfn . "$P/include/capstone/capstone"

# SDL3: its X11, Wayland, PulseAudio, ALSA and udev backends load their libraries at
# run time. To do that instead of linking them, its configure step must find each
# real library and read its versioned name (libwayland-client.so.0 ...), so SDL3 is
# configured against a copy of the sysroot with those runtime libraries added. The
# copy is only for this step; nothing from it ends up in the SDK or a game.
SDL_SYSROOT="$W/sdl-sysroot"
if [ ! -f "$P/lib/libSDL3.a" ]; then
    rm -rf "$SDL_SYSROOT"; cp -a "$SYSROOT" "$SDL_SYSROOT"
    while read -r repo pkg sha; do
        [ -n "$repo" ] || continue
        file="$(basename "$pkg")"
        fetch "https://vault.almalinux.org/8.9/$repo/x86_64/os/$pkg" "$sha" "$file"
        (cd "$SDL_SYSROOT" && rpm2cpio "$W/downloads/$file" | cpio -idm --quiet)
    done <<'EOF'
AppStream Packages/libX11-1.6.8-6.el8.x86_64.rpm 7d4c397a89bdd60e82f46737d485ac8ac5005b83c09235e7749c995c76f9bdd4
AppStream Packages/libX11-xcb-1.6.8-6.el8.x86_64.rpm f299da9fa9c269057fe68189ed00113c658e003698d160c797020935854edcfb
AppStream Packages/libxcb-1.13.1-1.el8.x86_64.rpm bf18a9ee30ac538bee0a737f91aaaf160e8570be11e1795ecf5082032ee14fdc
AppStream Packages/libXau-1.0.9-3.el8.x86_64.rpm 09c85c9941434b51302e2818d1739931219342e21a62803ca2a221ac4be0caec
AppStream Packages/libXext-1.3.4-1.el8.x86_64.rpm b03e8d7031242d901ff9d39144e720d2a417d45cb82eb1feced1d99138c10178
AppStream Packages/libXcursor-1.1.15-3.el8.x86_64.rpm 95d697c6ef50f9ac5ba6ddea5daf0996b5147407c37bb5a3472ea1e4be59ed58
AppStream Packages/libXi-1.7.10-1.el8.x86_64.rpm fcef12e42c86d9b57aebe8d0f8f6cefe7c9ef6f89642182bed835c16cb61d455
AppStream Packages/libXfixes-5.0.3-7.el8.x86_64.rpm 969af8d997a567f590472cf28086838fd5a17cdb7eb2d69fe948a735bc8ee5df
AppStream Packages/libXrandr-1.5.2-1.el8.x86_64.rpm 6e74e9e0b2daa00dfbb0ece5b43733bd962fc3c1eb44b4edcd9f899fdd66e932
AppStream Packages/libXrender-0.9.10-7.el8.x86_64.rpm 5a586c37e5b097e7894eef3bd74e9f8cafba05dbfbd2443f2a5b046430d648e9
AppStream Packages/libXScrnSaver-1.2.3-1.el8.x86_64.rpm 38109a2d7b01bdf956f5f31e91b703ff1c9445831eae5c8535db6a127769587c
AppStream Packages/libXtst-1.2.3-7.el8.x86_64.rpm b98d2dfe19ed3ea7ea78926b03fc9fbcddc71ae8eba2e99423ee0881a4546368
AppStream Packages/libxkbcommon-0.9.1-1.el8.x86_64.rpm 9ba313c55750dc3c0faee5f706dd0d051ffd06d1a544544b425ddb7c8c33f905
AppStream Packages/libwayland-client-1.21.0-1.el8.x86_64.rpm 16c44ab640f10510f1e94b00631334520bffa9e7fab2a33eb841302a2878f4d3
AppStream Packages/libwayland-cursor-1.21.0-1.el8.x86_64.rpm c96e1cbd48628deac27c0ae52e5288d0ae743b7a06fb6ce564bea285cae81230
AppStream Packages/libwayland-egl-1.21.0-1.el8.x86_64.rpm 230408ce9857f17041530db92cfc9056830c4dce72a388b908abf17b5f881fb5
AppStream Packages/pulseaudio-libs-14.0-4.el8.x86_64.rpm 0759effeea606a6cec803335bb267a56098f454f1c60a6dd90692ed5864789d6
AppStream Packages/alsa-lib-1.2.9-1.el8.x86_64.rpm a616a850966c22d916bf325bb073cc236cb83b0d6802a80143b1b4dc7ef96ab4
BaseOS Packages/systemd-libs-239-78.el8.x86_64.rpm 52c45328cac95817074ead0abcfe117508b6aa7e82d68d847ce49d683400a07b
BaseOS Packages/dbus-libs-1.12.8-26.el8.x86_64.rpm 123d60cc39e619871274dc793985cf03b227408bb5a37fee17e5d2cf4f379c79
AppStream Packages/libglvnd-egl-1.3.4-1.el8.x86_64.rpm f2777d3553de6276db11a032547613cb0e267b6fd7b131cdc27b7eb42a41f423
AppStream Packages/libglvnd-1.3.4-1.el8.x86_64.rpm 1d4d67b3f2226d6814dabc3e5e051727cf7dc81e74361f62306849d458be5625
EOF
    # The development links (libX11.so -> libX11.so.6) that find_library looks for.
    for lib in "$SDL_SYSROOT"/usr/lib64/lib*.so.[0-9]*; do
        link="${lib%%.so.*}.so"; [ -e "$link" ] || ln -s "$(basename "$lib")" "$link"
    done
    rm -rf build-sdl3
    sed "s|$SYSROOT|$SDL_SYSROOT|g" linux.cmake > sdl.cmake
    TOOLCHAIN=sdl.cmake \
    PKG_CONFIG_SYSROOT_DIR="$SDL_SYSROOT" \
    PKG_CONFIG_LIBDIR="$SDL_SYSROOT/usr/lib64/pkgconfig:$SDL_SYSROOT/usr/share/pkgconfig" \
    cm "src/SDL3-$SDL" build-sdl3 -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF \
        -DSDL_X11=ON -DSDL_WAYLAND=ON -DSDL_PULSEAUDIO=ON -DSDL_ALSA=ON -DSDL_PIPEWIRE=OFF \
        -DSDL_JACK=OFF -DSDL_SNDIO=OFF -DSDL_LIBURING=OFF -DSDL_KMSDRM=OFF -DSDL_X11_XTEST=OFF -DSDL_DEPS_SHARED=ON
fi
# Its backends' libraries are loaded at run time, never linked: drop them from the
# .pc file, which otherwise demands their own .pc files.
sed -i '/^Requires.private:/d' "$P/lib/pkgconfig/sdl3.pc"
[ -f "$P/lib/libSDL3_ttf.a" ] || cm "src/SDL3_ttf-$SDL_TTF" build-sdl3-ttf \
    -DSDLTTF_VENDORED=OFF -DSDLTTF_HARFBUZZ=OFF -DSDLTTF_PLUTOSVG=OFF -DSDLTTF_SAMPLES=OFF

# Vulkan: headers from the host, and a link stub carrying the loader's soname. The
# game records libvulkan.so.1 as needed; the GPU driver install provides it.
cp -r /usr/include/vulkan /usr/include/vk_video "$P/include/"
grep -hoE "VKAPI_CALL vk[A-Za-z0-9]+\(" /usr/include/vulkan/vulkan_core.h |
    sed 's/VKAPI_CALL \(vk[A-Za-z0-9]*\)(/void \1(void){}/' | sort -u > vulkan-stub.c
"$SDK/bin/clang" -shared -fPIC -nostdlib -Wl,-soname,libvulkan.so.1 vulkan-stub.c -o "$P/lib/libvulkan.so"
cat > "$P/lib/pkgconfig/vulkan.pc" <<EOF
prefix=$P
Name: vulkan
Description: Vulkan loader link stub
Version: 1.4.0
Libs: -L\${prefix}/lib -lvulkan
Cflags: -I\${prefix}/include
EOF

cat > cross-linux.ini <<EOF
[binaries]
c = '$SDK/bin/clang'
cpp = '$SDK/bin/clang++'
ar = '$SDK/bin/llvm-ar'
pkg-config = 'pkg-config'

[properties]
pkg_config_libdir = ['$P/lib/pkgconfig']
needs_exe_wrapper = false

[built-in options]
cpp_link_args = ['-static-libstdc++']

[host_machine]
system = 'linux'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF

cd "$FL"
[ -f build/linux-rt/build.ninja ] ||
    meson setup build/linux-rt --cross-file "$W/cross-linux.ini" --buildtype=release
ninja -C build/linux-rt flatlift libflatlift_win32_rt.a libflatlift_menu.a

OUT="$FL/build/linux"
rm -rf "$OUT"
mkdir -p "$OUT/sdk/include" "$OUT/sdk/lib"
cp build/linux-rt/flatlift "$OUT/"
# Meson's link_whole archives are thin; write self-contained copies.
for lib in libflatlift_win32_rt.a libflatlift_menu.a; do
    printf 'create %s\naddlib %s\nsave\nend\n' "$OUT/$lib" "build/linux-rt/$lib" | "$SDK/bin/llvm-ar" -M
done
cp -r "$P/include/SDL3" "$P/include/SDL3_ttf" "$P/include/freetype2" "$P/include/vulkan" "$P/include/vk_video" "$OUT/sdk/include/"
cp "$P/lib/libSDL3.a" "$P/lib/libSDL3_ttf.a" "$P/lib/libfreetype.a" "$P/lib/libvulkan.so" "$OUT/sdk/lib/"
echo "Staged $OUT"

if [ $# -gt 0 ]; then
    DEST="$1"
    mkdir -p "$DEST/build" "$DEST/winedll/build"
    rm -rf "$DEST/runtime" "$DEST/build/linux" "$DEST/winedll/build/bin"
    cp -r runtime "$DEST/runtime"
    cp -r winedll/build/bin "$DEST/winedll/build/bin"
    cp -r "$OUT" "$DEST/build/linux"
    echo "Bundled Flatlift in $DEST"
fi
