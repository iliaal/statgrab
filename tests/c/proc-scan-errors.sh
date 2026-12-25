#!/bin/sh
# Run directory-scan fault cases against the instrumented bundled archive.
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
if test "$(uname -s)" != Linux; then
    echo 'SKIP: /proc interposition requires Linux'
    exit 0
fi
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$lib" "$src/tests/c/proc-scan-errors.c" -o "$work/proc-scan-errors" \
    -Wl,--wrap=malloc,--wrap=calloc,--wrap=free,--wrap=opendir,--wrap=closedir,--wrap=readdir_r \
    "$lib/.libs/libstatgrab.a" -lpthread
result=0
for api in 0 1 2 3; do
    for fault in 0 1 2 3 4 5 6 7; do
        ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
        UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
            "$work/proc-scan-errors" "$api" "$fault" || result=1
    done
done
exit "$result"
