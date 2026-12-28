#!/bin/sh
# Exercise allocation failures in the bundled Linux filesystem discovery.
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
if test "$(uname -s)" != Linux; then
    echo 'SKIP: /proc/filesystems discovery requires Linux'
    exit 0
fi
nm -A "$lib/.libs/libstatgrab.a" > "$work/symbols"
grep __asan_report "$work/symbols" >/dev/null
fopen_symbol=$(awk '/:disk_stats\.o:/ && $(NF-1) == "U" && $NF ~ /^fopen(64)?$/ {print $NF; exit}' "$work/symbols")
case "$fopen_symbol" in
    fopen|fopen64) ;;
    *) echo 'FAIL: no filesystem reader symbol' >&2; exit 1 ;;
esac
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DFS_DISCOVERY_FOPEN="$fopen_symbol" \
    -I"$lib" "$src/tests/c/fs-discovery-alloc.c" -o "$work/fs-discovery-alloc" \
    -Wl,--wrap="$fopen_symbol",--wrap=fclose,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=sg_regcomp \
    "$lib/.libs/libstatgrab.a" -lpthread
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1}"
export UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1"
# Normal array, first and later name allocations, growth, first name after growth.
for fail in 1 2 4 17 18; do
    "$work/fs-discovery-alloc" 0 17 "$fail"
done
# Initial open failure and regex failure: both enter the built-in-list path.
"$work/fs-discovery-alloc" 2 17 1
for fail in 2 3 5; do
    "$work/fs-discovery-alloc" 1 17 "$fail"
done
# Ordinary zero, exact initial capacity and growth controls.
for rows in 0 15 17 32; do
    "$work/fs-discovery-alloc" 0 "$rows" 0
done

# A grown partial list must also be freed if its fallback allocation fails.
# For 17 names: initial array, 17 copies, one growth, then fallback array.
for fail in 20 21 24; do
    "$work/fs-discovery-alloc" 3 17 "$fail"
done
