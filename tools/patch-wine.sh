#!/bin/sh
# third_party/wine is the pinned upstream submodule (wine-11.22); apply Flatlift's
# changes from third_party/wine-patches/ to its working tree. Safe to rerun.
set -eu
FL="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
SRC="$FL/third_party/wine"
for p in "$FL"/third_party/wine-patches/*.patch; do
    if git -C "$SRC" apply --reverse --check "$p" 2>/dev/null; then
        echo "already applied: $(basename "$p")"; continue
    fi
    git -C "$SRC" apply "$p"
    echo "applied: $(basename "$p")"
done
