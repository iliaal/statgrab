#!/bin/sh
# Fail Linux disk/network streams and each disk-name allocation.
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
fopen_symbol=$(awk '/:(network|disk)_stats\.o:/ && $(NF-1) == "U" && $NF ~ /^fopen(64)?$/ { print $NF }' "$work/symbols" | sort -u)
case "$fopen_symbol" in fopen|fopen64) ;; *) exit 1 ;; esac
if ! grep __asan_report "$work/symbols" >/dev/null; then
    echo 'FAIL: libstatgrab archive is not ASan-instrumented' >&2
    exit 1
fi
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DIO_FOPEN="$fopen_symbol" -I"$lib" "$src/tests/c/io-read-errors.c" \
    -o "$work/io-read-errors" -Wl,--wrap="$fopen_symbol",--wrap=socket,--wrap=close,--wrap=ioctl,--wrap=realloc,--wrap=free \
    "$lib/.libs/libstatgrab.a" -lpthread
result=0
for kind in 0 1 2; do
    apis='0 1 2 3'
    faults='0 1 2 3 4 5'
    if test "$kind" = 1; then faults='0 1 2 4 5 6 7 8'; fi
    if test "$kind" = 2; then apis='0 1'; fi
    for api in $apis; do
        for fault in $faults; do
            ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
            UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
                "$work/io-read-errors" "$kind" "$api" "$fault" || result=1
        done
    done
done
exit "$result"
