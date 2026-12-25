#!/bin/sh
# Run the Linux process collector allocation cases against the bundled archive.
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
if test "$(uname -s)" != Linux; then
    echo 'SKIP: /proc interposition requires Linux'
    exit 0
fi
nm -A "$lib/.libs/libstatgrab.a" > "$work/symbols"
pick() {
    awk -v want="$1" '/:process_stats\.o:/ && $(NF-1) == "U" && $NF ~ ("^" want "(64)?$") { print $NF; exit }' "$work/symbols"
}
open_symbol=$(pick open)
fopen_symbol=$(pick fopen)
case "$open_symbol:$fopen_symbol" in
    open:fopen|open64:fopen64|open:fopen64|open64:fopen) ;;
    *) echo 'FAIL: could not identify the process_stats open and fopen symbols' >&2; exit 1 ;;
esac
asprintf_symbol=$(awk '/:process_stats\.o:/ && $(NF-1) == "U" && $NF ~ /^(asprintf|__asprintf_chk)$/ { print $NF; exit }' "$work/symbols")
case "$asprintf_symbol" in
    asprintf|__asprintf_chk) ;;
    *) echo 'FAIL: could not identify the process_stats asprintf symbol' >&2; exit 1 ;;
esac
echo "Process collector fallback title symbol: $asprintf_symbol"
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DPROC_ALLOC_OPEN="$open_symbol" -DPROC_ALLOC_FOPEN="$fopen_symbol" \
    -I"$lib" "$src/tests/c/proc-collector-alloc.c" -o "$work/proc-collector-alloc" \
    -Wl,--wrap=malloc,--wrap=realloc,--wrap=free,--wrap=opendir,--wrap=closedir,--wrap=readdir_r \
    -Wl,--wrap="$fopen_symbol",--wrap=fclose,--wrap="$open_symbol",--wrap=close,--wrap="$asprintf_symbol" \
    "$lib/.libs/libstatgrab.a" -lpthread
result=0
for owned in 0 1; do
    for fault in 0 1 2 3 4 5 6; do
        ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
        UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
            "$work/proc-collector-alloc" "$owned" "$fault" || result=1
    done
done
exit "$result"
