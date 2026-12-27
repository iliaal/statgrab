#!/bin/sh
# Run the Linux process count driver against the instrumented bundled archive.
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
if test "$(uname -s)" != Linux; then
    echo 'SKIP: /proc interposition requires Linux'
    exit 0
fi
if test ! -r "$lib/.libs/libstatgrab.a" || test ! -r "$lib/statgrab.h"; then
    echo "FAIL: no built libstatgrab under $lib" >&2
    exit 1
fi
nm -A "$lib/.libs/libstatgrab.a" > "$work/symbols"
# Wrap the open and fopen symbols used by the archive (open64 and fopen64
# under large-file builds) rather than assuming a libc ABI.
pick() {
    awk -v want="$1" '
        /:process_stats\.o:/ && $(NF-1) == "U" && $NF ~ ("^" want "(64)?$") { print $NF; exit }
    ' "$work/symbols"
}
open_symbol=$(pick open)
fopen_symbol=$(pick fopen)
case "$open_symbol:$fopen_symbol" in
    open:fopen|open64:fopen64|open:fopen64|open64:fopen) ;;
    *) echo 'FAIL: could not identify the process_stats open and fopen symbols' >&2; exit 1 ;;
esac
# Fortified glibc may lower read calls to __read_chk. Wrap that symbol
# as well when the collector references it; non-glibc builds need no shim.
set --
if awk '/:process_stats\.o:/ && $(NF-1) == "U" && $NF == "__read_chk" { found=1 }
        END { exit !found }' "$work/symbols"; then
    set -- -DPROC_COUNT_READ_CHK -Wl,--wrap=__read_chk
fi
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DPROC_COUNT_OPEN="$open_symbol" -DPROC_COUNT_FOPEN="$fopen_symbol" "$@" \
    -I"$lib" "$src/tests/c/proc-count.c" -o "$work/proc-count" \
    -Wl,--wrap=opendir,--wrap=read,--wrap="$open_symbol",--wrap="$fopen_symbol" "$lib/.libs/libstatgrab.a" -lpthread
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
    "$work/proc-count"
