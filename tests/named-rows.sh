#!/bin/sh
# Linux integration test; build the extension against system libstatgrab first.
# The fixture supplies deterministic stats using PHP's real array functions.
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
php=${TEST_PHP_EXECUTABLE:-php}
if test "$(uname -s)" != Linux; then
    echo 'SKIP: named-row interposition requires Linux'
    exit 0
fi
int_size=$("$php" -n -r 'echo PHP_INT_SIZE;')
if test "$int_size" != 8; then
    echo 'SKIP: named-row interposition requires 64-bit PHP'
    exit 0
fi
# Word splitting is intentional for compiler flags supplied by pkg-config.
"${CC:-cc}" -shared -fPIC $(pkg-config --cflags libstatgrab) \
    "$src/tests/fixtures/named-rows.c" "$src/tests/fixtures/user-rows.c" \
    "$src/tests/fixtures/process-rows.c" -o "$work/named-rows.so" -ldl
LD_PRELOAD="$work/named-rows.so${LD_PRELOAD:+:$LD_PRELOAD}" \
    "$php" -n -d "extension=$src/modules/statgrab.so" "$src/tests/fixtures/named-rows.php"
LD_PRELOAD="$work/named-rows.so${LD_PRELOAD:+:$LD_PRELOAD}" \
    "$php" -n -d "extension=$src/modules/statgrab.so" "$src/tests/fixtures/user-rows.php"
LD_PRELOAD="$work/named-rows.so${LD_PRELOAD:+:$LD_PRELOAD}" \
    "$php" -n -d "extension=$src/modules/statgrab.so" "$src/tests/fixtures/process-rows.php"

# The entire-CPU path owns a libc sample. Detect whether it survives the
# first Zend allocation without exhausting memory or relying on ASan timing.
"${CC:-cc}" -shared -fPIC $("${PHP_CONFIG:-php-config}" --includes) \
    $(pkg-config --cflags libstatgrab) "$src/tests/fixtures/cpu-owned.c" \
    -o "$work/cpu-owned.so" -ldl
# Reuse the named-row fixture's dlopen shim for PHP builds using DEEPBIND.
if ! USE_ZEND_ALLOC=1 LD_PRELOAD="$work/cpu-owned.so:$work/named-rows.so${LD_PRELOAD:+:$LD_PRELOAD}" \
    "$php" -n -d "extension=$src/modules/statgrab.so" \
    -r '$sg = new Statgrab(); foreach (["sg_cpu_percent_usage", [$sg, "cpu"]] as $call) {
        if (!is_array($call()) || !is_array($call(Statgrab::CPU_PERCENT_NEW_DIFF))) exit(1);
        putenv("STATGRAB_CPU_OWNED_EMPTY=1");
        if (@$call() !== false) exit(1);
        putenv("STATGRAB_CPU_OWNED_EMPTY");
    }' >"$work/cpu-owned.log" 2>&1; then
    cat "$work/cpu-owned.log"
    exit 1
fi
if test "$(grep -c '^CPU sample released before PHP allocation$' "$work/cpu-owned.log")" -ne 4 ||
    grep '^CPU sample retained through PHP allocation$' "$work/cpu-owned.log" >/dev/null; then
    cat "$work/cpu-owned.log"
    exit 1
fi
echo 'PASS: entire-CPU sample released before PHP allocation'
