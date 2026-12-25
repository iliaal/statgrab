#!/bin/sh
# Run the Linux process cpu_percent driver against a built libstatgrab archive
# (LIBSTATGRAB_DIR, default: the in-tree vendor/libstatgrab).
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
if test "$(uname -s)" != Linux; then
    echo 'SKIP: /proc/uptime and /proc/PID/stat require Linux'
    exit 0
fi
if test ! -r "$lib/.libs/libstatgrab.a" || test ! -r "$lib/statgrab.h"; then
    echo "FAIL: no built libstatgrab under $lib" >&2
    exit 1
fi
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$lib" "$src/tests/c/proc-cpu.c" -o "$work/proc-cpu" \
    -Wl,--wrap=fopen,--wrap=sysconf "$lib/.libs/libstatgrab.a" -lpthread -lm
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
    "$work/proc-cpu"
