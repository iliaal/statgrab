#!/bin/sh
# Run the bundled Linux getloadavg result-count fixture with sanitizers.
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
if test "$(uname -s)" != Linux; then
    echo 'SKIP: getloadavg() interposition requires Linux'
    exit 0
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
symbols=$(nm "$lib/.libs/libstatgrab.a")
if ! printf '%s\n' "$symbols" | grep __asan_report >/dev/null; then
    echo "FAIL: $lib/.libs/libstatgrab.a is not ASan-instrumented" >&2
    exit 1
fi
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$lib" "$src/tests/c/loadavg.c" -o "$work/loadavg" \
    -Wl,--wrap=getloadavg "$lib/.libs/libstatgrab.a" -lpthread
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
    "$work/loadavg"
