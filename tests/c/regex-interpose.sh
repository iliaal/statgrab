#!/bin/sh
# Linux regression test: libstatgrab keeps using glibc's regex when the
# program exports its own regcomp()/regexec()/regfree(). LIBSTATGRAB_DIR
# names a configured and built libstatgrab tree (default: the in-tree vendor/libstatgrab), built with
# -fsanitize=address,undefined like the other tests in this directory.
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
lib="${LIBSTATGRAB_DIR:-$src/vendor/libstatgrab}/src/libstatgrab"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
if test "$(uname -s)" != Linux; then
    echo 'SKIP: /proc/net/dev parsing requires Linux'
    exit 0
fi
if test ! -r "$lib/.libs/libstatgrab.a" || test ! -r "$lib/statgrab.h"; then
    echo "FAIL: no built libstatgrab under $lib (see vendor/libstatgrab/LOCAL_PATCHES.md)" >&2
    exit 1
fi
# Reject failed/partial inspection before checking instrumentation.
symbols=$(nm "$lib/.libs/libstatgrab.a")
if ! printf '%s\n' "$symbols" | grep __asan_report >/dev/null; then
    echo "FAIL: $lib/.libs/libstatgrab.a is not ASan-instrumented; rebuild it with" >&2
    echo '  CFLAGS="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer" LDFLAGS="-fsanitize=address,undefined"' >&2
    exit 1
fi
"${CC:-cc}" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$lib" "$src/tests/c/regex-interpose.c" -o "$work/regex-interpose" \
    -Wl,--wrap=fopen,--wrap=setmntent,--wrap=sg_regcomp "$lib/.libs/libstatgrab.a" -lpthread -ldl
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
    "$work/regex-interpose"
# Missing proc file and failure of its own regex must both use every
# built-in filesystem. Confirm ordinary proc discovery, including growth.
check_discovery() {
    ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1} \
    UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}halt_on_error=1" \
        "$work/regex-interpose" "$1" "$2"
}
check_discovery 1 0
check_discovery 2 3
for count in 0 3 15 16 31 32; do
    check_discovery 3 "$count"
done
# Exact name tokens and real mount filtering under both C and an available
# German UTF-8 locale. Do not make locale installation a test precondition.
LC_ALL=C check_discovery 4 0
locale -a > "$work/locales"
if grep -Ei '^de_DE\.(utf8|UTF-8)$' "$work/locales" >/dev/null; then
    LC_ALL=de_DE.UTF-8 check_discovery 4 0
fi

# A read error is not clean EOF, even after valid rows or a partial token.
# Check the initial allocation, grown array and actual mount filter.
for count in 0 1 17 32; do
    check_discovery 5 "$count"
    check_discovery 6 "$count"
done
