#!/bin/sh
# Compare the bundled reader of the login records with glibc's getutxent().
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
if test "$(uname -s)" != Linux; then
    echo 'SKIP: the utmp fixture requires Linux'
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
    -I"$lib" "$src/tests/c/utmp-users.c" -o "$work/utmp-users" \
    -Wl,--wrap=open,--wrap=open64,--wrap=access,--wrap=fcntl,--wrap=fcntl64 \
    -Wl,--wrap=setutxent,--wrap=getutxent,--wrap=close,--wrap=realloc "$lib/.libs/libstatgrab.a" -lpthread
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
    "$work/utmp-users" "$work"
