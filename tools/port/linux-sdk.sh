#!/bin/sh
# Build the Flatlift Linux SDK: the compiler bundle the launcher downloads to build
# a game on Linux, the counterpart of llvm-mingw on Windows. It contains
#   bin/      clang, clang++, ld.lld, llvm-ar, llvm-ranlib (LLVM 21.1.8)
#   sysroot/  glibc 2.28 + kernel headers, and the X11/Wayland/audio headers SDL3 needs
#   lib/, include/  static libc++, libc++abi, libunwind and clang's resource files
# The compiler binaries are built against the same glibc 2.28 sysroot with libc++
# linked in, so the SDK needs nothing from the host but glibc 2.28 or newer. Its
# clang defaults to that sysroot, libc++, compiler-rt and lld.
#
# Usage: tools/port/linux-sdk.sh            -> build/linux-sdk/flatlift-sdk-<ver>-linux-x86_64.tar.xz
# Needs: curl, cmake, ninja, python3, rpm2cpio, cpio, xz, and about 8 GB of disk
# (the LLVM source and build tree).
# Bootstraps with the host's clang 21.1.8 (BOOTSTRAP_CC/BOOTSTRAP_CXX), ld.lld and
# compiler-rt builtins.
set -eu
FL="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
W="$FL/build/linux-sdk"
LLVM=21.1.8
SDK_VERSION="$LLVM-1"
NAME="flatlift-sdk-$SDK_VERSION-linux-x86_64"
JOBS="${JOBS:-12}"  # LLVM needs about 1 GB per compile job
mkdir -p "$W/downloads" "$W/src"
cd "$W"

fetch() { # url sha256 file
    if [ ! -f "downloads/$3" ]; then
        curl -fL --retry 3 -o "downloads/$3.part" "$1"
        mv "downloads/$3.part" "downloads/$3"
    fi
    echo "$2  downloads/$3" | sha256sum -c --quiet -
}

# --- Sources ------------------------------------------------------------------
fetch "https://github.com/llvm/llvm-project/releases/download/llvmorg-$LLVM/llvm-project-$LLVM.src.tar.xz" \
    4633a23617fa31a3ea51242586ea7fb1da7140e426bd62fc164261fe036aa142 "llvm-project-$LLVM.src.tar.xz"
[ -d "src/llvm-project-$LLVM.src" ] || tar -xf "downloads/llvm-project-$LLVM.src.tar.xz" -C src
SRC="$W/src/llvm-project-$LLVM.src"

# Bootstrap compiler: the maintainer's own clang of the same LLVM version, with lld
# and compiler-rt. It only builds the SDK; nothing of it is shipped except
# compiler-rt's builtins and crt objects (target code).
BOOT_CC="${BOOTSTRAP_CC:-clang}"
BOOT_CXX="${BOOTSTRAP_CXX:-clang++}"
BOOT_AR="${BOOTSTRAP_AR:-ar}"
BOOT_RANLIB="${BOOTSTRAP_RANLIB:-ranlib}"
case "$("$BOOT_CC" --version | head -n 1)" in
    *"clang version $LLVM"*) ;;
    *) echo "Need clang $LLVM to bootstrap (set BOOTSTRAP_CC/BOOTSTRAP_CXX)" >&2; exit 1 ;;
esac
command -v ld.lld >/dev/null || { echo "Need ld.lld" >&2; exit 1; }
BUILTINS="$("$BOOT_CC" --rtlib=compiler-rt -print-libgcc-file-name)"
[ -f "$BUILTINS" ] || { echo "Need compiler-rt builtins for $BOOT_CC" >&2; exit 1; }
echo "Bootstrap compiler: $(command -v "$BOOT_CC")"

# --- Sysroot: AlmaLinux 8.9 (glibc 2.28), from the frozen vault -----------------
SYSROOT="$W/sysroot"
if [ ! -f "$SYSROOT/.complete" ]; then
    rm -rf "$SYSROOT"; mkdir -p "$SYSROOT"
    VAULT=https://vault.almalinux.org/8.9
    while read -r repo pkg sha; do
        [ -n "$repo" ] || continue
        file="$(basename "$pkg")"
        fetch "$VAULT/$repo/x86_64/os/$pkg" "$sha" "$file"
        (cd "$SYSROOT" && rpm2cpio "$W/downloads/$file" | cpio -idm --quiet)
    done <<'EOF'
BaseOS Packages/glibc-2.28-236.el8_9.13.x86_64.rpm 372270ca0753bd9cf00db5aa854b7e0a6c513edf9cb9d1bceea8cec4796e0bbe
BaseOS Packages/glibc-devel-2.28-236.el8_9.13.x86_64.rpm ba78eb42c3a83dec5efb4d70e23532c526a0820ccff8dee31ee783cfcd995185
BaseOS Packages/glibc-headers-2.28-236.el8_9.13.x86_64.rpm 06ca75b82882634be4d21163799b31a74a63328f46e462930cbd0c5f51840680
BaseOS Packages/kernel-headers-4.18.0-513.24.1.el8_9.x86_64.rpm 1da03ae05118d6e42bd26efd5a0770d30362109731cbd5bdaef9e0a4f01a7659
BaseOS Packages/libxcrypt-devel-4.1.1-6.el8.x86_64.rpm c370e6338926c45830f0451be2666da2a2aafca18468d2a30304fc8f20736798
AppStream Packages/libX11-devel-1.6.8-6.el8.x86_64.rpm 706a715e94af0db0cc947b74a783022826a931fb8805b0476749aaa5e5269271
AppStream Packages/xorg-x11-proto-devel-2020.1-3.el8.noarch.rpm 60f8e4e3b1e170f86dea0caa133969d95a581a560fc2ccc261fb8eeb0a75f29a
AppStream Packages/libxcb-devel-1.13.1-1.el8.x86_64.rpm 682e6dd6ff261364718a76a26cb708223b93a0a53aa5b478e871a2994abb82ff
AppStream Packages/libXau-devel-1.0.9-3.el8.x86_64.rpm cc9be7d1b83589c4fa32575f0b9bde52855c50d55928f9ea0c1a6123f55295ba
AppStream Packages/libXext-devel-1.3.4-1.el8.x86_64.rpm 4d3cd2cc19dcaf5bcbcc64760ab66a229c01c3147e4a924ec2bfd42aebf400f6
AppStream Packages/libXrandr-devel-1.5.2-1.el8.x86_64.rpm b9361bde4c9ee04bba44dd5a2bfa546f7cebaa6e237f1ccd0e6d0afb2c08b386
AppStream Packages/libXrender-devel-0.9.10-7.el8.x86_64.rpm f74ec0bca585accbec12264fb994492bfda68d48ffa97febdc1ca238f443630c
AppStream Packages/libXcursor-devel-1.1.15-3.el8.x86_64.rpm 32ca7621a315314c2d82a58be35ae62a9e74b9cd4c5bfe9432538048f5a9a073
AppStream Packages/libXi-devel-1.7.10-1.el8.x86_64.rpm 4c569085343df5b6f05b8b74c1e1f69e92e28446f90785f8eea46a27c0e6c574
AppStream Packages/libXfixes-devel-5.0.3-7.el8.x86_64.rpm 5435482b4805712b4ba4dcfb366770b658ab72f652eb0b1c99f0cacd12eac064
AppStream Packages/libXScrnSaver-devel-1.2.3-1.el8.x86_64.rpm 18aa29d14c6ba33b666c248fe75622e8d3e310aab32baed9f1a4a677ea323a8d
AppStream Packages/libxkbcommon-devel-0.9.1-1.el8.x86_64.rpm 73a1aa357f26dd1dfc91dfef298a0296d80070c13dc23be6cc21e45ce5a5c53a
AppStream Packages/wayland-devel-1.21.0-1.el8.x86_64.rpm 3bee4e328e08d81a043b5f2758a9dae4f080337772986129238a656c6c6d24a8
AppStream Packages/pulseaudio-libs-devel-14.0-4.el8.x86_64.rpm a9b12ecd25fc4a829f712783e0583a817a7186c8343d4c865ac819a4770818bf
AppStream Packages/alsa-lib-devel-1.2.9-1.el8.x86_64.rpm 568481f1ca8e82c59a4f35c443bbd9d6839c245718f6815e6b0a0105e50d6679
AppStream Packages/dbus-devel-1.12.8-26.el8.x86_64.rpm 1fcb32ceb1dab17a038d2f29174539d2cf13de9a7c46148e15cd6f4a0438dd88
BaseOS Packages/systemd-devel-239-78.el8.x86_64.rpm 780c53adf991fe573132fb9db2a9bac50aeebf12fb2e222dfdcaffc0c5863da8
AppStream Packages/libdrm-devel-2.4.115-2.el8.x86_64.rpm 79ed3655fdf1a047014b88d6c0acbf3cd15b4a7eefdb1c61f5c6a4a56700d9fb
PowerTools Packages/mesa-libgbm-devel-23.1.4-1.el8.x86_64.rpm 0e693ee01d3b91d9ce26127e0c01be293f284d368bc6553535daa0d556acc5ea
AppStream Packages/libglvnd-devel-1.3.4-1.el8.x86_64.rpm 583566e78a552e57572c7f4efdd5917540488b4ff2331b8b7f24bd2c449077ed
EOF
    # Keep what compiling and linking need: headers, glibc's libraries and link
    # scripts, pkg-config files. Header-only packages leave dangling .so links to
    # libraries SDL3 loads at run time; drop those so nothing links them.
    rm -rf "$SYSROOT"/etc "$SYSROOT"/var "$SYSROOT"/sbin "$SYSROOT"/usr/sbin "$SYSROOT"/usr/bin \
        "$SYSROOT"/usr/share/doc "$SYSROOT"/usr/share/man "$SYSROOT"/usr/share/info "$SYSROOT"/usr/share/locale \
        "$SYSROOT"/usr/lib64/gconv "$SYSROOT"/usr/libexec "$SYSROOT"/usr/lib/.build-id "$SYSROOT"/lib/.build-id
    find "$SYSROOT" -xtype l -delete
    touch "$SYSROOT/.complete"
fi

# --- Stage 1: static libc++/libc++abi/libunwind against the sysroot -------------
RT="$W/runtimes"
common_flags="--sysroot=$SYSROOT --rtlib=compiler-rt"
if [ ! -f "$RT/.complete" ]; then
    cmake -S "$SRC/runtimes" -B build-runtimes -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$RT" \
        -DCMAKE_C_COMPILER="$BOOT_CC" -DCMAKE_CXX_COMPILER="$BOOT_CXX" \
        -DCMAKE_ASM_COMPILER="$BOOT_CC" -DCMAKE_AR="$(command -v "$BOOT_AR")" -DCMAKE_RANLIB="$(command -v "$BOOT_RANLIB")" \
        -DCMAKE_SYSROOT="$SYSROOT" -DCMAKE_C_COMPILER_TARGET=x86_64-unknown-linux-gnu \
        -DCMAKE_CXX_COMPILER_TARGET=x86_64-unknown-linux-gnu -DCMAKE_ASM_COMPILER_TARGET=x86_64-unknown-linux-gnu \
        -DCMAKE_C_FLAGS="$common_flags" -DCMAKE_CXX_FLAGS="$common_flags" \
        -DCMAKE_EXE_LINKER_FLAGS="-fuse-ld=lld" -DCMAKE_SHARED_LINKER_FLAGS="-fuse-ld=lld" \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
        -DLLVM_ENABLE_RUNTIMES="libcxx;libcxxabi;libunwind" -DLLVM_INCLUDE_TESTS=OFF \
        -DLIBCXX_ENABLE_SHARED=OFF -DLIBCXXABI_ENABLE_SHARED=OFF -DLIBUNWIND_ENABLE_SHARED=OFF \
        -DLIBCXX_USE_COMPILER_RT=ON -DLIBCXXABI_USE_COMPILER_RT=ON -DLIBUNWIND_USE_COMPILER_RT=ON \
        -DLIBCXXABI_USE_LLVM_UNWINDER=ON -DLIBCXXABI_ENABLE_STATIC_UNWINDER=ON \
        -DLIBCXX_ENABLE_STATIC_ABI_LIBRARY=ON -DLIBCXX_INCLUDE_BENCHMARKS=OFF
    ninja -C build-runtimes -j"$JOBS" install-cxx install-cxxabi install-unwind
    touch "$RT/.complete"
fi

# --- Stage 2: clang, lld, llvm-ar against the sysroot, libc++ linked in --------
OUT="$W/$NAME"
cxx_flags="$common_flags -nostdinc++ -isystem $RT/include/c++/v1"
link_flags="-fuse-ld=lld --unwindlib=none -nostdlib++"
# After the objects, so they resolve; by path, so the bootstrap's own libc++ is never
# picked. libc++.a already contains libc++abi and the unwinder.
cxx_libs="$RT/lib/libc++.a -lpthread -ldl -lm"
if [ ! -x "$OUT/bin/clang" ]; then
    cmake -S "$SRC/llvm" -B build-llvm -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$OUT" \
        -DCMAKE_C_COMPILER="$BOOT_CC" -DCMAKE_CXX_COMPILER="$BOOT_CXX" \
        -DCMAKE_AR="$(command -v "$BOOT_AR")" -DCMAKE_RANLIB="$(command -v "$BOOT_RANLIB")" \
        -DCMAKE_SYSROOT="$SYSROOT" -DCMAKE_C_FLAGS="$common_flags" -DCMAKE_CXX_FLAGS="$cxx_flags" \
        -DCMAKE_EXE_LINKER_FLAGS="$link_flags" -DCMAKE_SHARED_LINKER_FLAGS="$link_flags" \
        -DCMAKE_CXX_STANDARD_LIBRARIES="$cxx_libs" \
        -DLLVM_ENABLE_PROJECTS="clang;lld" -DLLVM_TARGETS_TO_BUILD=X86 \
        -DLLVM_HOST_TRIPLE=x86_64-unknown-linux-gnu -DLLVM_DEFAULT_TARGET_TRIPLE=x86_64-unknown-linux-gnu \
        -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF \
        -DLLVM_ENABLE_LIBPFM=OFF -DLLVM_ENABLE_TERMINFO=OFF -DLLVM_ENABLE_BINDINGS=OFF \
        -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_DOCS=OFF \
        -DCLANG_ENABLE_STATIC_ANALYZER=OFF -DCLANG_PLUGIN_SUPPORT=OFF -DLLVM_ENABLE_PLUGINS=OFF \
        -DLLVM_PARALLEL_LINK_JOBS=2 \
        -DDEFAULT_SYSROOT=../sysroot -DCLANG_DEFAULT_CXX_STDLIB=libc++ -DCLANG_DEFAULT_RTLIB=compiler-rt \
        -DCLANG_DEFAULT_UNWINDLIB=libunwind -DCLANG_DEFAULT_LINKER=lld \
        -DLLVM_DISTRIBUTION_COMPONENTS="clang;lld;llvm-ar;llvm-ranlib;clang-resource-headers"
    ninja -C build-llvm -j"$JOBS" install-distribution-stripped
fi

# --- Assemble: sysroot, C++ runtime, compiler-rt --------------------------------
rm -rf "$OUT/sysroot"; cp -a "$SYSROOT" "$OUT/sysroot"; rm -f "$OUT/sysroot/.complete"
mkdir -p "$OUT/lib/x86_64-unknown-linux-gnu" "$OUT/include"
cp "$RT"/lib/libc++.a "$RT"/lib/libc++abi.a "$RT"/lib/libunwind.a "$OUT/lib/x86_64-unknown-linux-gnu/"
rm -rf "$OUT/include/c++"
cp -a "$RT/include/c++" "$OUT/include/"
# compiler-rt builtins and crt objects: target code, from the bootstrap clang of the
# same LLVM version, renamed to the per-target layout the SDK's clang uses.
RES="$OUT/lib/clang/${LLVM%%.*}/lib/x86_64-unknown-linux-gnu"
mkdir -p "$RES"
B="$(dirname "$BUILTINS")"
cp "$BUILTINS" "$RES/libclang_rt.builtins.a"
for crt in crtbegin crtend; do
    if [ -f "$B/clang_rt.$crt.o" ]; then cp "$B/clang_rt.$crt.o" "$RES/"
    else cp "$B/clang_rt.$crt-x86_64.o" "$RES/clang_rt.$crt.o"; fi
done
mkdir -p "$OUT/licenses"
cp "$SRC/llvm/LICENSE.TXT" "$OUT/licenses/LLVM-LICENSE.txt"
cat > "$OUT/licenses/README.txt" <<EOF
Flatlift Linux SDK $SDK_VERSION
LLVM $LLVM (clang, lld, llvm-ar, libc++, libc++abi, libunwind, compiler-rt):
  Apache-2.0 WITH LLVM-exception, see LLVM-LICENSE.txt.
sysroot/: headers and libraries from AlmaLinux 8.9 packages (glibc LGPL-2.1+,
  Linux kernel headers GPL-2.0 WITH Linux-syscall-note, X.Org MIT, Wayland MIT,
  PulseAudio LGPL-2.1+, ALSA LGPL-2.1+, D-Bus AFL-2.1/GPL-2.0, systemd LGPL-2.1+,
  libdrm MIT, Mesa MIT, libglvnd MIT). Sources: https://vault.almalinux.org/8.9/
EOF

# --- Smoke test: the SDK alone, C and C++ ---------------------------------------
T="$W/smoke"; rm -rf "$T"; mkdir -p "$T"
printf '#include <stdio.h>\nint main(void){puts("c ok");return 0;}\n' > "$T/a.c"
printf '#include <iostream>\n#include <string>\nint main(){std::string s="c++ ok";try{throw 1;}catch(int){}std::cout<<s<<"\\n";}\n' > "$T/b.cpp"
env -i PATH=/usr/bin:/bin "$OUT/bin/clang" "$T/a.c" -o "$T/a"
env -i PATH=/usr/bin:/bin "$OUT/bin/clang++" -static-libstdc++ "$T/b.cpp" -o "$T/b"
"$T/a"; "$T/b"

tar -C "$W" -cf - "$NAME" | xz -T0 -6 > "$W/$NAME.tar.xz.part"
mv "$W/$NAME.tar.xz.part" "$W/$NAME.tar.xz"
echo "SDK: $W/$NAME.tar.xz"
echo "sha256: $(sha256sum "$W/$NAME.tar.xz" | cut -d' ' -f1)"
echo "bytes:  $(stat -c %s "$W/$NAME.tar.xz")"
