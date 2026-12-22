#!/bin/sh
# Build the bundled DXVK d3d8 and d3d9 native libraries (SDL3 WSI) for flatlift.
set -eu
FL="${FLATLIFT_ROOT:-$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)}"
SRC="$FL/third_party/dxvk"
BUILD="$FL/build/dxvk"
DEST="$FL/build/dxvk-out"
PATCHES="$FL/third_party/dxvk-patches"

# third_party/dxvk is the pinned upstream submodule; apply flatlift's changes.
[ -f "$SRC/meson.build" ] || { echo "Run: git submodule update --init --recursive third_party/dxvk" >&2; exit 1; }
for p in "$PATCHES"/*.patch; do
    if git -C "$SRC" apply --reverse --check "$p" 2>/dev/null; then
        continue  # already applied
    fi
    git -C "$SRC" apply "$p"
    echo "Applied $(basename "$p")"
done

set -- \
    -Denable_d3d8=true \
    -Denable_d3d9=true \
    -Denable_d3d10=false \
    -Denable_d3d11=false \
    -Denable_dxgi=false \
    -Dnative_sdl2=disabled \
    -Dnative_sdl3=enabled \
    -Dnative_glfw=disabled

if [ -f "$BUILD/build.ninja" ]; then
    # Apply the options to an existing build too (e.g. one made without d3d8).
    meson configure "$BUILD" "$@"
else
    meson setup "$BUILD" "$SRC" --buildtype=release "$@"
fi
ninja -C "$BUILD"
mkdir -p "$DEST"
for api in d3d8 d3d9; do
    find "$BUILD/src/$api" -maxdepth 1 \( -type f -o -type l \) -name "libdxvk_$api.so*" \
        -exec cp -P {} "$DEST/" \;
    echo "Built $DEST/libdxvk_$api.so"
done
