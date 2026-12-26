#!/bin/sh
# Test allocation failures and recovery in the Linux network counter reader.
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
if test "$(uname -s)" != Linux; then
    echo 'SKIP: /proc/net/dev fixtures require Linux'
    exit 0
fi
nm -A "$lib/.libs/libstatgrab.a" > "$work/symbols"
fopen_symbol=$(awk '/:network_stats\.o:/ && $(NF-1) == "U" && $NF ~ /^fopen(64)?$/ { print $NF; exit }' "$work/symbols")
case "$fopen_symbol" in fopen|fopen64) ;; *) exit 1 ;; esac
if ! grep __asan_report "$work/symbols" >/dev/null; then
    echo "FAIL: libstatgrab archive is not ASan-instrumented" >&2
    exit 1
fi
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DNET_FOPEN="$fopen_symbol" -I"$lib" "$src/tests/c/net-name-alloc.c" \
    -o "$work/net-name-alloc" -Wl,--wrap="$fopen_symbol",--wrap=fclose,--wrap=strndup \
    "$lib/.libs/libstatgrab.a" -lpthread
result=0
for api in 0 1 2 3; do
    for fault in 0 1 2 17; do
        ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
        UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
            "$work/net-name-alloc" "$api" "$fault" || result=1
    done
done
exit "$result"
