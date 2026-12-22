#!/bin/sh
# Compile flatlift-generated C only where its content (or runtime headers/flags)
# changed since the last build. Usage:
#   tools/port/compile_lifted.sh <gen_dir> <obj_dir>
# Environment: JOBS (default: min(cores, GiB available)), LIFTED_CC, LIFTED_CFLAGS.
set -eu
FL="${FLATLIFT_ROOT:-$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)}"
GEN="${1:?usage: compile_lifted.sh <gen_dir> <obj_dir>}"
OBJ="${2:?usage: compile_lifted.sh <gen_dir> <obj_dir>}"
# A lifted chunk can take about 1 GiB to compile: by default run no more jobs
# than there are cores or GiB of available memory, so the build does not swap.
if [ -z "${JOBS:-}" ]; then
    JOBS="$(nproc)"
    mem_gib="$(awk '/^MemAvailable:/ {print int($2 / 1048576)}' /proc/meminfo 2>/dev/null || echo 0)"
    [ "${mem_gib:-0}" -ge 1 ] && [ "$mem_gib" -lt "$JOBS" ] && JOBS="$mem_gib"
fi
CC="${LIFTED_CC:-gcc}"
CFLAGS="${LIFTED_CFLAGS:--O1 -w -fno-strict-aliasing}"
INCLUDES="-I$FL/runtime -I$GEN"
mkdir -p "$OBJ"

sources="$(find "$GEN" -maxdepth 1 -name 'guest_*.c' -print | sort)"
[ -f "$GEN/table.c" ] && sources="$sources
$GEN/table.c"

# Drop objects whose generated source no longer exists.
for obj in "$OBJ"/guest_*.o "$OBJ"/table.o; do
    [ -f "$obj" ] || continue
    stem="$(basename "$obj" .o)"
    if ! printf '%s\n' "$sources" | grep -q "/$stem\.c\$"; then
        rm -f "$obj" "$OBJ/$stem.inputs" "$OBJ/$stem.inputs.new"
    fi
done

list="$(mktemp)"
trap 'rm -f "$list"' EXIT
up=0 total=0
old_ifs="$IFS"
IFS='
'
for f in $sources; do
    [ -n "$f" ] || continue
    total=$((total + 1))
    stem="$(basename "$f" .c)"
    key="$({
        cksum "$f" "$FL/runtime/rt.h"
        if [ -f "$GEN/funcs.h" ]; then sed '/^void f_/d' "$GEN/funcs.h" | cksum; fi
        printf '%s\n' "$CC" "$CFLAGS" "$INCLUDES"
    } | cksum | awk '{print $1 " " $2}')"
    if [ -f "$OBJ/$stem.o" ] && [ -f "$OBJ/$stem.inputs" ] &&
       [ "$(cat "$OBJ/$stem.inputs")" = "$key" ]; then
        up=$((up + 1))
        continue
    fi
    printf '%s\n' "$key" > "$OBJ/$stem.inputs.new"
    printf '%s\n' "$f" >> "$list"
done
IFS="$old_ifs"

changed="$(wc -l < "$list" | tr -d ' ')"
if [ "$changed" -gt 0 ]; then
    export FL GEN OBJ CC CFLAGS INCLUDES
    xargs -d '\n' -P "$JOBS" -I{} sh -eu -c '
        f="$1"; stem="$(basename "$f" .c)"
        tmp="$OBJ/.$stem.o.$$"
        $CC $CFLAGS $INCLUDES -c "$f" -o "$tmp"
        mv "$tmp" "$OBJ/$stem.o"
        mv "$OBJ/$stem.inputs.new" "$OBJ/$stem.inputs"
    ' _ {} < "$list"
fi
printf 'compile_lifted: compiled %s, up to date %s (%s generated files)\n' "$changed" "$up" "$total"
