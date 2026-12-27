#!/bin/sh
# Replay Linux CPU and paging streams that fail before or during a sample.
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
if test "$(uname -s)" != Linux; then
    echo 'SKIP: Linux proc stream fixtures'
    exit 0
fi
nm -A "$lib/.libs/libstatgrab.a" > "$work/symbols"
fopen_symbol=$(awk '/:(cpu|page)_stats\.o:/ && $(NF-1) == "U" && $NF ~ /^fopen(64)?$/ { print $NF }' "$work/symbols" | sort -u)
case "$fopen_symbol" in fopen|fopen64) ;; *) exit 1 ;; esac
if ! grep __asan_report "$work/symbols" >/dev/null; then
    echo 'FAIL: libstatgrab archive is not ASan-instrumented' >&2
    exit 1
fi
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DIO_FOPEN="$fopen_symbol" -I"$lib" "$src/tests/c/cpu-page-read-errors.c" \
    -o "$work/cpu-page-read-errors" -Wl,--wrap="$fopen_symbol" \
    "$lib/.libs/libstatgrab.a" -lpthread
result=0
for kind in 0 1 2; do
    for api in 0 1 2; do
        for cut in 0 1 2 3; do
            for seeded in 0 1; do
                ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
                UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
                    "$work/cpu-page-read-errors" "$kind" "$api" "$cut" "$seeded" || result=1
            done
        done
    done
done
exit "$result"
