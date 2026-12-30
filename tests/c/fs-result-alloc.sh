#!/bin/sh
# Check mount and result allocation failures with tracked native allocations.
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
if test "$(uname -s)" != Linux; then
    echo 'SKIP: requires Linux mount-table fixtures'
    exit 0
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$lib" "$src/tests/c/fs-result-alloc.c" -o "$work/fs-result-alloc" \
    -Wl,--wrap=realloc,--wrap=free,--wrap=setmntent,--wrap=endmntent \
    -Wl,--wrap=statvfs,--wrap=statvfs64,--wrap=time "$lib/.libs/libstatgrab.a" -lpthread
run_case() {
    ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
    UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
        "$work/fs-result-alloc" "$1" "$2"
}
result=0
for owned in 0 1; do
    for fault in 0 -1 -2 -3 -4 -5 -6 1 2 3 4 5 6 7 8; do
        run_case "$fault" "$owned" || result=1
    done
done
for fault in 0 1 2 3 4 5 6 7 8; do
    run_case "$fault" 2 || result=1
done
exit "$result"
