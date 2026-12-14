#!/bin/sh
# Run the Linux CPU counter fixture against the instrumented bundled archive.
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
if test "$(uname -s)" != Linux; then
    echo 'SKIP: /proc/stat interposition requires Linux'
    exit 0
fi
if test ! -r "$lib/.libs/libstatgrab.a" || test ! -r "$lib/statgrab.h"; then
    echo "FAIL: no built libstatgrab under $lib" >&2
    exit 1
fi
nm -A "$lib/.libs/libstatgrab.a" > "$work/symbols"
if ! grep __asan_report "$work/symbols" >/dev/null; then
    echo "FAIL: $lib/.libs/libstatgrab.a is not ASan-instrumented" >&2
    exit 1
fi
# Wrap the scanf symbol used by the archive rather than assuming a libc ABI.
scanf_symbol=$(awk '
    /:cpu_stats\.o:/ && $(NF-1) == "U" && $NF ~ /^(sscanf|__isoc(99|23)_sscanf)$/ { print $NF }
' "$work/symbols")
case "$scanf_symbol" in
    sscanf|__isoc99_sscanf|__isoc23_sscanf) ;;
    *) echo 'FAIL: could not identify the cpu-counters scanf fallback symbol' >&2; exit 1 ;;
esac
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DCPU_SCANF_WRAPPER="__wrap_$scanf_symbol" \
    -I"$lib" "$src/tests/c/cpu-counters.c" -o "$work/cpu-counters" \
    -Wl,--wrap=fopen,--wrap="$scanf_symbol" "$lib/.libs/libstatgrab.a" -lpthread
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
    "$work/cpu-counters"
