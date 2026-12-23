# statgrab

[![Tests](https://github.com/iliaal/statgrab/actions/workflows/tests.yml/badge.svg?branch=master)](https://github.com/iliaal/statgrab/actions/workflows/tests.yml)
[![Version](https://img.shields.io/github/v/release/iliaal/statgrab)](https://github.com/iliaal/statgrab/releases)
[![License: PHP-3.01](https://img.shields.io/badge/License-PHP--3.01-green.svg)](http://www.php.net/license/3_01.txt)
[![License: LGPL-2.1+ (vendored libstatgrab)](https://img.shields.io/badge/vendored-LGPL--2.1%2B-blue.svg)](LICENSE.libstatgrab)
[![Follow @iliaa](https://img.shields.io/badge/Follow-@iliaa-000000?style=flat&logo=x&logoColor=white)](https://x.com/intent/follow?screen_name=iliaa)

![statgrab](images/statgrab-hero.jpg)

A native PHP extension wrapping [libstatgrab](https://libstatgrab.org), the
cross-platform system-statistics library. Originally released to PECL
in 2006 against libstatgrab 0.6; the 2.0.0 line is a full
modernization for the PHP 8.0+ era against libstatgrab 0.92+.

Supports PHP 8.0 through 8.6 on glibc Linux, musl, macOS, and \*BSD.

## ⚖️ Why native

Without an extension, reading system stats from PHP means one of these:

- Shell out to `top`, `vmstat`, `df`, or `ps` and parse the output. Each call forks a process, which adds up if you poll every few seconds, and the output format drifts between OS releases.
- Parse `/proc` by hand. That's Linux-only, and each file (`/proc/meminfo`, `/proc/loadavg`, `/proc/diskstats`, `/proc/net/dev`) has its own format and edge cases.
- Query a stats daemon or monitoring framework. That adds a network hop and a daemon to deploy, which is overkill if all you need is a CPU number for a health endpoint.

statgrab calls libstatgrab in-process. libstatgrab handles the per-OS path (Linux `/proc`, FreeBSD `kvm`, macOS `host_*` APIs) and is packaged for Debian/Ubuntu, Homebrew, and FreeBSD. The 2006 PECL binding never shipped a PHP 8 build, and its quirks (stringified counters, swapped page-stat keys, a flat `name_list` for users) made it awkward even when you could compile it.

## ✨ Key features

| Feature | Notes |
|---|---|
| Cross-platform | glibc Linux, musl, macOS, FreeBSD |
| Procedural + OO API | 2006 `sg_*` function names preserved; modern `Statgrab` class on top |
| Bundled libstatgrab option | Vendored 0.92.2 with local patches (see `vendor/libstatgrab/LOCAL_PATCHES.md`); resulting `.so` has no runtime dependency on `libstatgrab.so` |
| Modern types | Counters returned as 64-bit `int`, not stringified numbers |
| Modern PHP errors | `E_WARNING` on library failure, `ArgumentCountError` for arg-count violations |
| BC-preserved 2006 names | Drop-in for callers of the original PECL extension, except the 2.0 BC breaks listed below |

## 🚀 Quick start

### PIE (recommended for non-thread-safe PHP)

[PIE](https://github.com/php/pie) is the PHP Foundation's PECL successor.
The [Packagist package](https://packagist.org/packages/iliaal/statgrab)
currently allows PIE installation on non-thread-safe PHP (NTS) only.
For thread-safe PHP (ZTS), use the [bundled source build](#bundled-libstatgrab-statically-linked-leak-fixed)
and its explicit PHP tool paths.

For NTS, install libstatgrab first (package names are under From source), then:

```sh
pie install iliaal/statgrab
```

Then add `extension=statgrab` to your `php.ini`.

### PECL

[PECL](https://pecl.php.net/package/statgrab) has its own release history.
Its latest stable release is 2.2.0, so this command does not install the
current GitHub or Packagist release:

```sh
pecl install statgrab
```

### From source

```sh
sudo apt install libstatgrab-dev   # Debian/Ubuntu
# OR: brew install libstatgrab     # macOS
# OR: pkg install libstatgrab      # FreeBSD

phpize
./configure --with-statgrab
make
sudo make install
```

Then add `extension=statgrab` to your `php.ini`.

With plain `--with-statgrab`, configure tries `pkg-config` first, then
looks under `/usr/local` and `/usr`, in that order. An explicit
`--with-statgrab=<prefix>` skips `pkg-config` and looks for `statgrab.h`
in `<prefix>/include` and the library in `<prefix>/lib` by default.
If the library is in `<prefix>/lib64`, also pass `--with-libdir=lib64`.

### Bundled libstatgrab (statically linked, leak-fixed)

The repo carries a vendored copy of libstatgrab 0.92.2 under
`vendor/libstatgrab/`. It includes the memory-safety fixes that
distribution packages of 0.92.1 still lack, plus local patches (see
`vendor/libstatgrab/LOCAL_PATCHES.md`) for two undefined shifts, a
lost mount-table error, a crash when a thread exits after the extension
unloads, network and filesystem stats that come back empty when PHP
links oniguruma, and some Linux process names that hold `)` or a newline.
The bundled build also reads Linux disk counters and process stats faster.
Its Linux process rows
report the kernel session ID from `/proc/PID/stat` in `session_id`.
External builds use the linked library's behavior (upstream 0.92.2
returns 0 for that field on Linux).
A Git checkout does not include the generated
libstatgrab `configure` script, so generate it with `autoreconf` first.
This requires Autoconf, Automake, and Libtool in addition to the usual
C compiler, Make, and PHP development tools (on Debian/Ubuntu, install
`autoconf automake libtool php-dev build-essential pkg-config`). To use it:

```sh
(cd vendor/libstatgrab && autoreconf -fiv && \
  ./configure --enable-static --disable-shared --without-ncurses --with-pic && make)
phpize
./configure --with-statgrab=bundled
make
```

For a non-default PHP installation, including ZTS when an NTS PHP is on
`PATH`, build the bundled library as above, then select both PHP tools from
the target installation. Replace `/tmp/php-zts` with that installation's
prefix; this example uses the prefix and configure flags from the ZTS CI job:

```sh
/tmp/php-zts/bin/phpize
./configure --with-statgrab=bundled --with-php-config=/tmp/php-zts/bin/php-config
make
```

The resulting `.so` has no `libstatgrab.so` runtime dependency.
`php --ri statgrab` reports `libstatgrab source` as `bundled` for this
build and `external` for system or custom-prefix builds, even if the
external library is linked statically. The separate `libstatgrab` row
still reports whether initialization succeeded.
PHP's `make clean` also deletes the bundled `libstatgrab.a`; after it,
run `make -C vendor/libstatgrab` before `make`, or the build stops.

The vendored libstatgrab tree stays LGPL 2.1+ (see `LICENSE.libstatgrab`);
the extension code stays PHP-3.01 (see `LICENSE`). Dynamic-link or
static-link, neither license infects the other.

On glibc, a PHP binary linked against oniguruma's `libonig`, as in the
official Docker `php` images that FrankenPHP builds on, exports its own
`regcomp()` and `regexec()`. The bundled copy always calls glibc's
regex functions. A system libstatgrab binds to oniguruma's instead, and
then `sg_network_stats()` returns no rows and the default
`sg_valid_filesystems()` list is empty, so `sg_fs_stats()` returns
`false`. Build with `--with-statgrab=bundled` for those PHP binaries.
The bundled copy also returns rows on the musl-based Alpine images, which
link `libonig` too.

## API

### Procedural

The 2006 function names are preserved.

```php
sg_cpu_percent_usage(int $source = Statgrab::CPU_PERCENT_ENTIRE): array|false
//   $source: CPU_PERCENT_ENTIRE (cumulative since boot, default),
//            CPU_PERCENT_LAST_DIFF (reuse the latest diff; collect one if absent),
//            CPU_PERCENT_NEW_DIFF (collect a new diff from the previous CPU sample)
sg_cpu_totals(): array|false              // cumulative jiffies + ctx switches/syscalls/IRQs
sg_cpu_diff(): array|false                // jiffies since the previous CPU sample; see below
sg_diskio_stats(): array|false            // [diskname => [read, written, time_frame]]
sg_diskio_stats_diff(): array|false
sg_fs_stats(): array|false                // mounted filesystems with size/used/inodes/...
sg_general_stats(): array|false           // os_name, hostname, uptime, ncpus, ...
sg_load_stats(): array|false              // min1, min5, min15
sg_memory_stats(): array|false            // total, free, used, cache (bytes)
sg_swap_stats(): array|false              // total, free, used (bytes)
sg_network_stats(): array|false           // [ifname => sent/received/packets/...]
sg_network_stats_diff(): array|false
sg_page_stats(): array|false              // pages_in, pages_out (cumulative)
sg_page_stats_diff(): array|false
sg_process_count(): array|false           // total, running, sleeping, stopped, zombie
sg_process_stats(?int $sort_order = null, int $num_entries = 0): array|false  // $num_entries 0 or > count returns all entries; negative throws ValueError
sg_user_stats(): array|false              // [{login_name, device, pid, login_time, ...}]
sg_network_iface_stats(): array|false     // [ifname => {speed, factor, duplex, active}]; speed * factor = bits/s, speed 0 = unknown
// 2.1 additions:
sg_valid_filesystems(): array|false       // list of fs-type strings libstatgrab treats as "real"
sg_set_valid_filesystems(array $filesystems): bool  // subsequent sg_fs_stats() only returns these fs_type values
sg_snapshot(): bool                       // backend snapshot hook; see CPU sampling below
sg_error_details(): array|false           // [code, errno, message, arg] for the pending libstatgrab error, or false if none
```

### CPU sampling and timing

With bundled libstatgrab 0.92.2 on the supported Unix platforms, CPU
results carry the legacy `previous_run` key with these meanings (in whole
seconds). The corresponding `Statgrab` methods use the same behavior:

- `sg_cpu_totals()` / `cpuStats()` and
  `sg_cpu_percent_usage(CPU_PERCENT_ENTIRE)` / `cpu(CPU_PERCENT_ENTIRE)`:
  the Unix timestamp when the current cumulative sample was collected.
- `sg_cpu_diff()` / `cpuDiff()` and
  `sg_cpu_percent_usage(CPU_PERCENT_NEW_DIFF)` / `cpu(CPU_PERCENT_NEW_DIFF)`:
  collect a new CPU sample and report elapsed wall-clock seconds since
  the previous CPU sample. If no baseline exists yet, the first call
  returns cumulative data and its collection timestamp instead.
- `sg_cpu_percent_usage(CPU_PERCENT_LAST_DIFF)` / `cpu(CPU_PERCENT_LAST_DIFF)`:
  reuse the most recently computed diff and its elapsed seconds without
  collecting another sample. If no diff exists, collect one using the
  same first-call behavior as `CPU_PERCENT_NEW_DIFF`.

The `CPU_PERCENT_*` names above are `Statgrab` class constants. CPU
sampling state is shared by both APIs within the calling thread:
cumulative CPU calls also replace its baseline. Whole-second wall-clock differences may be zero for rapid
samples and can be affected by system clock adjustments.

To measure a fresh interval, call `sg_cpu_totals()`, wait for the desired
interval, then call `sg_cpu_percent_usage(Statgrab::CPU_PERCENT_NEW_DIFF)`.
Avoid other CPU sampling calls between them. `sg_snapshot()` is a no-op
in bundled libstatgrab on Unix; it does not seed or reset these counters.
System-linked builds use the installed libstatgrab's backend behavior.

Rapid consecutive CPU diff samples can contain no elapsed CPU ticks. In
that case CPU percentages are `0.0` rather than NaN, so samples remain
JSON-encodable; wait between samples to measure meaningful utilization.

Linux can report less idle or I/O wait time than on the last read. With
bundled libstatgrab, a field that went back counts as 0 ticks in the diff
and as `0.0` in its percentages.

`sg_diskio_stats()` / `sg_diskio_stats_diff()`, `sg_network_stats()` /
`sg_network_stats_diff()`, and `sg_network_iface_stats()` key rows by
device/interface name; a duplicate name (multipath/LVM can repeat one)
falls back to a numeric key instead of overwriting the earlier row.

A device or interface recreated under the same name starts counting from
zero. On 64-bit Linux with bundled libstatgrab, a diff counter that is lower
than in the previous sample is returned as its new value. A counter that has
already passed its old value cannot be told apart, so it is subtracted as usual.

`proc_title` from `sg_process_stats()` / `processes()` holds at most 4096
bytes of each process's command line. Any local user controls their own
argv, so the cap keeps a few huge command lines from exhausting
`memory_limit`. libstatgrab still reads each full command line into the
C heap while it collects the list, so that memory is used transiently
outside `memory_limit`. When the cut lands inside a UTF-8 sequence, the
title ends before that sequence, so a truncated title can be up to 3 bytes
shorter.

The valid-filesystems filter is process-wide in libstatgrab, not
per-request. In NTS builds it persists across requests in long-lived
workers such as FPM. Under a threaded (ZTS) SAPI,
`sg_set_valid_filesystems()` in one request also changes the
`sg_fs_stats()` filter for every other thread. The extension guards these calls with a
reader-writer lock so concurrent calls are memory-safe: `sg_fs_stats()` and
`sg_valid_filesystems()` (and their `Statgrab` methods) run concurrently,
while `sg_set_valid_filesystems()` waits for every `sg_fs_stats()` call in
flight. A hung mount therefore blocks each `sg_fs_stats()` call that reaches
it, and blocks `sg_set_valid_filesystems()` in every thread until that walk
returns. With glibc's default reader-preferring lock, it does not delay
`sg_valid_filesystems()` or queue other threads' walks behind it; where
the platform's lock prefers writers, a setter waiting behind the hung walk
also blocks those later calls. With glibc's lock, while `sg_fs_stats()` calls keep overlapping, `sg_set_valid_filesystems()`
can wait indefinitely for a gap between them.

When the filter matches no mounted filesystem, `sg_fs_stats()` and
`Statgrab::filesystems()` return `false` with the warning
`libstatgrab: no error (code 0)`, and `sg_error_details()` returns
`false`: libstatgrab treats the empty result as success but returns no
list. Under ZTS this can happen in a thread that never called the setter,
after another thread's `sg_set_valid_filesystems()` call.

### Object-oriented

```php
$sg = new Statgrab();
$sg->cpu();                                // cpu(int $source = Statgrab::CPU_PERCENT_ENTIRE): array|false
$sg->cpuStats();                           // array|false: cumulative jiffies, as sg_cpu_totals()
$sg->cpuDiff();                            // array|false: jiffies since the previous CPU sample, as sg_cpu_diff()
$sg->host();
$sg->memory();
$sg->processes(Statgrab::SORT_CPU, 10);    // processes(?int $sort_order = null, int $num_entries = 0): array|false
$sg->disks(diff: true);
$sg->filesystems();                        // array|false: mounted filesystems, as sg_fs_stats()
$sg->load();                               // load(): array|false
$sg->swap();                               // swap(): array|false
$sg->network(diff: true);                  // network(bool $diff = false): array|false
$sg->pages(diff: true);                    // pages(bool $diff = false): array|false
$sg->processCount();                       // processCount(): array|false
$sg->users();                              // users(): array|false
$sg->interfaces();                         // interfaces(): array|false
$sg->validFilesystems();                   // array|false: list of fs-type strings
$sg->setValidFilesystems(['ext4']);        // bool: subsequent filesystems() only returns these fs_type values
$sg->snapshot();                           // bool: backend snapshot hook; see CPU sampling above
$sg->errorDetails();                       // array|false: [code, errno, message, arg], or false if none pending
```

Class constants:

- `Statgrab::DUPLEX_FULL | DUPLEX_HALF | DUPLEX_UNKNOWN`
- `Statgrab::SORT_NAME | PID | UID | GID | SIZE | RES | CPU | TIME`
- `Statgrab::STATE_RUNNING | SLEEPING | STOPPED | ZOMBIE | UNKNOWN`
- `Statgrab::CPU_PERCENT_ENTIRE | LAST_DIFF | NEW_DIFF`: `$source` modes for `cpu()` / `sg_cpu_percent_usage()`
- `Statgrab::HOST_STATE_UNKNOWN | PHYSICAL | VIRTUAL_MACHINE | PARAVIRTUAL_MACHINE | HARDWARE_VIRTUALIZED`: interprets the `host_state` field on `host()` / `sg_general_stats()`
- `Statgrab::FS_UNKNOWN | REGULAR | SPECIAL | LOOPBACK | REMOTE | LOCAL | ALLTYPES`: bitmask values for the `device_type` field on `filesystems()` / `sg_fs_stats()`
- `Statgrab::ERROR_NONE | INVALID_ARGUMENT | OPEN | OPENDIR | PERMISSION | UNSUPPORTED`: common libstatgrab error codes to match on

## Errors

Library-side errors emit `E_WARNING` with the libstatgrab error string
and code, and the function returns `false`. The OO surface follows the
same convention. Argument-count violations on no-arg functions throw
`ArgumentCountError`.

An unsupported `$source` for `sg_cpu_percent_usage()` / `Statgrab::cpu()`
(anything but the three `CPU_PERCENT_*` values) or `$sort_order` for
`sg_process_stats()` / `Statgrab::processes()` (anything but `null` and
the eight `SORT_*` values) also emits `E_WARNING` and returns `false`. The
sort check runs before the `$num_entries` check. These are not libstatgrab
errors, so they leave `sg_error_details()` / `Statgrab::errorDetails()`
unchanged.

`sg_set_valid_filesystems()` and `Statgrab::setValidFilesystems()` throw
instead of warning on bad input: `ValueError` on an empty array or an
entry containing NUL bytes, `TypeError` on a non-string entry. A
libstatgrab runtime failure from the setter (or any other stat call)
takes the usual warning and `false` path. Call `sg_error_details()` /
`Statgrab::errorDetails()` after a `false` return for the code, message,
errno, and arg. It returns `false` until a stat call fails in the current
request, so an error left by an earlier request on the same thread or
worker process is not reported. In FrankenPHP worker mode each HTTP request
starts with no error, including one left by worker code that ran between
two `frankenphp_handle_request()` calls.

## Privileges

At module startup the extension calls libstatgrab's `sg_drop_privileges()`.
On Linux that sets the effective group and user IDs of the whole process to
its real IDs (`setegid(getgid())`, then `seteuid(getuid())`). It changes
nothing when they already match, as in FPM, Apache, FrankenPHP, or the CLI
run normally. In a setuid or setgid PHP binary, everything after module
startup, including other extensions and every thread, runs with the real
IDs. The saved set-user-ID is kept, so code in the process can switch back.
A failure is reported as an `E_NOTICE` at startup and is not fatal.

## Notable 2.0 BC breaks

- `sg_user_stats()` returns per-user records, not a flat array of
  usernames. The underlying `name_list` field was removed from
  libstatgrab 0.91+. Migrate callers to read `login_name` from each
  record.
- Numeric counters (memory totals, fs sizes, jiffies) are returned as
  `int` instead of stringified numbers. The 2006 release stringified
  via `snprintf("%lld")` because 32-bit PHP couldn't hold them; modern
  64-bit `zend_long` does. On 32-bit PHP builds these fields still
  truncate above 2^31, so use a 64-bit build.
- `sg_page_stats()` / `sg_page_stats_diff()` were swapped in 2006 and
  are now correct.
- `sg_process_stats()` fields `gid` and `egid` are now distinct from
  `uid` and `euid` (2006 had a copy-paste bug returning uid/euid for
  both).

See `CHANGELOG.md` for the full list.

## 🔗 Native PHP extensions

Companion native PHP extensions:

- **[php_excel](https://github.com/iliaal/php_excel)**: native Excel I/O via LibXL. 7-10× faster than PhpSpreadsheet, full XLS/XLSX with formulas, formatting, and styling.
- **[mdparser](https://github.com/iliaal/mdparser)**: native CommonMark + GFM markdown parser via md4c.
- **[php_clickhouse](https://github.com/iliaal/php_clickhouse)**: native ClickHouse client speaking the wire protocol directly. Picks up where SeasClick left off.
- **[pdo_duckdb](https://github.com/iliaal/pdo_duckdb)**: PDO driver for DuckDB, analytical SQL in your PHP stack.
- **[fastjson](https://github.com/iliaal/fastjson)**: drop-in faster `ext/json`, backed by yyjson. 6× encode, 2.7× decode, 5× validate.
- **[phpser](https://github.com/iliaal/phpser)**: decoder-optimized binary serializer for cache workloads. Faster than igbinary on packed numerics and DTO batches.
- **[fast_uuid](https://github.com/iliaal/fast_uuid)**: high-throughput UUID generation (v1/v4/v7), batched CSPRNG and SIMD hex formatter, ramsey-compatible API.
- **[fastchart](https://github.com/iliaal/fastchart)**: native chart-rendering extension. 38 chart types behind one fluent OO API, SVG-canonical with PNG/JPG/WebP and optional PDF output.
- **[phonetic](https://github.com/iliaal/phonetic)**: native phonetic name matching (Double Metaphone, Beider-Morse, Daitch-Mokotoff, NYSIIS, Match Rating), the encoders PHP core lacks.

## License

[PHP License 3.01](LICENSE).

---

[Follow @iliaa on X](https://x.com/iliaa) • [Blog](https://ilia.ws)

If this saved you from parsing /proc by hand, ⭐ star it!
