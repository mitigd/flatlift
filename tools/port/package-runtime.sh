#!/bin/sh
# Packages what a player's launcher needs from Flatlift to build a game on one host,
# for a Flatlift GitHub release:
#
#   build/<host>/        flatlift CLI, runtime libraries, SDL3/FreeType/Vulkan link files
#                        (tools/port/linux-runtime.sh or windows-runtime.sh)
#   winedll/build/bin/   the Wine PE32 DLLs ports lift (see winedll/README.md)
#   runtime/             runtime sources: headers the generated code includes, and the
#                        API tables flatlift reads to check a game's imports
#   licenses/, SOURCE.md
#
# The layout matches a Flatlift checkout, so the launcher uses the installed copy as
# its Flatlift folder. It rebuilds its inputs (incrementally) before packaging.
#
#   sh tools/port/package-runtime.sh VERSION linux|windows
#
# Prints the archive, its sha256 and size for the launcher's pin
# (ToolchainSpec::runtimeForHost in launcher/Toolchain.cpp).
set -eu

FL="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
VERSION="${1:?usage: package-runtime.sh VERSION linux|windows}"
HOST="${2:?usage: package-runtime.sh VERSION linux|windows}"
case "$HOST" in
    linux) PREPARED=build/linux; CLI=flatlift; EXT=tar.xz ;;
    windows) PREPARED=build/windows; CLI=flatlift.exe; EXT=zip ;;
    *) echo "host must be linux or windows" >&2; exit 2 ;;
esac
NAME="flatlift-runtime-$VERSION-$HOST-x86_64"
OUT="$FL/build/release"
cd "$FL"

# A release is built from committed sources, so its SOURCE.md can name them.
# FLATLIFT_TEST_PACKAGE=1 packages uncommitted sources for a local test; never publish it.
if ! git diff --quiet --ignore-submodules=dirty HEAD -- runtime winedll src meson.build tools third_party ||
   [ -n "$(git ls-files --others --exclude-standard -- runtime winedll src tools third_party)" ]; then
    if [ "${FLATLIFT_TEST_PACKAGE:-}" != 1 ]; then
        echo "runtime, winedll, src, meson.build, tools or third_party has uncommitted changes" >&2
        exit 1
    fi
    echo "warning: packaging uncommitted sources for a local test" >&2
fi
# Rebuild every input from these sources (each step is incremental), so the archive
# matches the commit SOURCE.md names.
# Wine DLLs: import libraries from the runtime's API tables, then the DLLs. The
# generator also writes a minimal msvcrt import library; replace it with the full one.
sh tools/patch-wine.sh
ninja -C build flatlift-gen-importlibs
./build/flatlift-gen-importlibs runtime winedll/build/implib
rm -f winedll/build/implib/libmsvcrt.a winedll/build/implib/msvcrt.def
[ -f winedll/build/build.ninja ] ||
    cmake -S winedll -B winedll/build -G Ninja -DCMAKE_TOOLCHAIN_FILE=winedll/toolchain-i686.cmake
ninja -C winedll/build msvcrt_implib
# The DLLs ports may declare (winedll/CMakeLists.txt also has unfinished ones).
rm -f winedll/build/bin/*.dll
ninja -C winedll/build msasn1 kernelbase kernel32 wine_advapi32 winmm msvfw32 dsound msvcrt \
    mmdevapi hid cfgmgr32 dinput dinput8 lz32
sh "tools/port/$HOST-runtime.sh"
COMMIT_TIME=$(git log -1 --format=%ct)

STAGE="$OUT/$NAME"
rm -rf "$STAGE"; mkdir -p "$STAGE/build" "$STAGE/winedll/build/bin" "$STAGE/licenses"
cp -a "$PREPARED" "$STAGE/build/"
cp winedll/build/bin/*.dll "$STAGE/winedll/build/bin/"
find runtime -type f \( -name '*.h' -o -name '*.hpp' -o -name '*.inc' -o -name '*.c' -o -name '*.cpp' \) \
    -exec cp --parents {} "$STAGE/" \;

# Licenses of everything in the archive.
cp LICENSE "$STAGE/licenses/Flatlift-MIT.txt"
cp third_party/wine/COPYING.LIB "$STAGE/licenses/Wine-LGPL-2.1.txt"
cp third_party/wine/LICENSE "$STAGE/licenses/Wine-LICENSE.txt"
if [ "$HOST" = linux ]; then SRC=build/linux-sdk/src; else SRC=build/windows-sdk/src; fi
cp "$SRC"/SDL3-3.4.*/LICENSE.txt "$STAGE/licenses/SDL3-zlib.txt"
cp "$SRC"/SDL3_ttf-3.*/LICENSE.txt "$STAGE/licenses/SDL3_ttf-zlib.txt"
cp "$SRC"/freetype-*/docs/FTL.TXT "$STAGE/licenses/FreeType-FTL.txt"
cp "$SRC"/capstone-*/LICENSE.TXT "$STAGE/licenses/Capstone-BSD.txt"
cp "$SRC"/capstone-*/LICENSE_LLVM.TXT "$STAGE/licenses/Capstone-LLVM.txt"

WINE_COMMIT=$(git -C third_party/wine rev-parse HEAD)
cat > "$STAGE/SOURCE.md" <<EOF
# Flatlift runtime $VERSION ($HOST x86_64)

Built from Flatlift commit $(git rev-parse HEAD):
https://github.com/mitigd/flatlift/tree/$(git rev-parse HEAD)

The Wine DLLs in \`winedll/build/bin/\` are built from Wine commit $WINE_COMMIT
(the \`third_party/wine\` submodule of that Flatlift commit) with Flatlift's \`winedll/\`
sources, under the GNU LGPL 2.1 (\`licenses/Wine-LGPL-2.1.txt\`). Their complete
corresponding source is that Wine commit plus that Flatlift commit.

Also included: SDL3 and SDL3_ttf (zlib), FreeType (FreeType License), Capstone (BSD),
Vulkan headers (Apache-2.0 or MIT). See \`licenses/\`.
EOF

ARCHIVE="$OUT/$NAME.$EXT"
rm -f "$ARCHIVE"
# Fixed order and times, so the same inputs give the same archive.
if [ "$EXT" = tar.xz ]; then
    tar -C "$OUT" --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$COMMIT_TIME" \
        -cf - "$NAME" | xz -9 -T0 > "$ARCHIVE"
else
    python3 -I - "$OUT" "$NAME" "$ARCHIVE" "$COMMIT_TIME" <<'PY'
import os, sys, time, zipfile
root, name, archive, stamp = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
date = time.gmtime(stamp)[:6]
with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for folder, dirs, files in sorted(os.walk(os.path.join(root, name))):
        dirs.sort()
        for f in sorted(files):
            path = os.path.join(folder, f)
            info = zipfile.ZipInfo(os.path.relpath(path, root).replace(os.sep, "/"), date)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = (os.stat(path).st_mode & 0o777) << 16
            with open(path, "rb") as data: z.writestr(info, data.read())
PY
fi
rm -rf "$STAGE"
echo "Archive: $ARCHIVE"
echo "sha256:  $(sha256sum "$ARCHIVE" | cut -d' ' -f1)"
echo "bytes:   $(stat -c %s "$ARCHIVE")"
