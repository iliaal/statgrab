#!/bin/sh
# Check allocation failures at compound-count callers of VECTOR_UPDATE.
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
if test "$(uname -s)" != Linux; then
    echo 'SKIP: requires Linux proc and utmp fixtures'
    exit 0
fi
nm -A "$lib/.libs/libstatgrab.a" > "$work/symbols"
fopen_symbol=$(awk '/:network_stats\.o:/ && $(NF-1) == "U" && $NF ~ /^fopen(64)?$/ { print $NF; exit }' "$work/symbols")
case "$fopen_symbol" in fopen|fopen64) ;; *) exit 1 ;; esac
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DCOLLECTOR_FOPEN="$fopen_symbol" -I"$lib" "$src/tests/c/vector-collector-alloc.c" \
    -o "$work/vector-collector-alloc" -Wl,--wrap=realloc,--wrap="$fopen_symbol",--wrap=fclose \
    -Wl,--wrap=access,--wrap=setmntent,--wrap=endmntent,--wrap=setutxent,--wrap=getutxent,--wrap=endutxent \
    -Wl,--wrap=setutent,--wrap=getutent,--wrap=endutent "$lib/.libs/libstatgrab.a" -lpthread
result=0
for collector in 0 1 2 3 4; do
    access="0 1"
    if test "$collector" -le 1; then
        access="0 1 2"
    fi
    for owned in $access; do
        for case in '0 0' '0 17' '1 17'; do
            set -- $case
            ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
            UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
                "$work/vector-collector-alloc" "$collector" "$1" "$2" "$owned" || result=1
        done
    done
done
exit "$result"
