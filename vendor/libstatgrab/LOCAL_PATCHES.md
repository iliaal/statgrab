# Local patches against vendored libstatgrab 0.92.2

Pristine source is `libstatgrab-0.92.2.tar.gz` from
https://github.com/libstatgrab/libstatgrab/releases/tag/LIBSTATGRAB_0_92_2
(SHA-256 of release tarball, recorded for tamper detection: see
`patches/SHA256SUMS`; the detached `.asc` signatures by keys
`4AD86566CAD03297A9804702A12F416AA37F3BD7` and
`4BD95F908A5040E8D26CD6816C226B37FDF38D55` verified on 2026-11-27).
The tracked tree is that tarball minus its generated autotools output
(`configure`, `aclocal.m4`, `config.h.in`, `install-sh`,
`ltmain.sh`, `missing`), with the patches below applied in order.

Modifications below are required at LGPL 2.1 §2(a) "carry prominent
notices stating that you changed the files and the date of any change."
The patched files retain their LGPL 2.1+ headers; the patch chunks
themselves are also LGPL 2.1+.

## Active patches

### 0004-unsigned-bit-and-ethtool-speed-shifts.patch (2026-10-13)

`src/libstatgrab/tools.h` — `BIT_SET`, `BIT_ISSET`, and `BIT_GET`
shifted a signed `1`, so bit 31 of each `unsigned` word evaluated
`1 << 31`, which overflows `int`. Every caller uses `unsigned` arrays,
so `1u` keeps the same bit layout. Hit by `sg_get_fs_stats()` on hosts
with 32 or more mounts and by the diff getters with 32 or more items.

`src/libstatgrab/network_stats.c` — the Linux interface-speed path
called `ethtool_cmd_speed()` from `<linux/ethtool.h>`, which shifts the
16-bit `speed_hi` after promotion to `int`. For `SPEED_UNKNOWN`
(`0xFFFF`) the shift overflows. The speed is now computed in place
with `speed_hi` cast to `__u32` first, giving the same value.

Reproducer: build the bundled library and extension with
`-fsanitize=address,undefined` and run the PHPT suite with
`UBSAN_OPTIONS=halt_on_error=1`. Before the patch, `009-fs`,
`011-iface`, `016-oo-class`, and `023-tier-c-constants` abort with
`left shift of 1 by 31 places` (`disk_stats.c`) or `left shift of 65535
by 16 places` (`ethtool.h`); after it they pass.

Local only; not submitted upstream.

### 0006-fs-stats-keep-mount-table-error.patch (2026-11-19)

`src/libstatgrab/disk_stats.c` — when `sg_get_fs_list_int()` failed (on
Linux, `setmntent()` could open none of `/proc/mounts`, `/etc/mnttab`,
`/etc/mtab`), `sg_get_fs_stats_int()` still resized the result vector
to the 0 valid entries it had found. `sg_vector_resize()` with a count of
0 frees the vector and calls `sg_clear_error()`, so `sg_get_fs_stats()`
returned NULL with `sg_get_error()` reporting `SG_ERROR_NONE`. In PHP,
`sg_fs_stats()` warned `libstatgrab: no error (code 0)` and
`sg_error_details()` returned `false`.

Fix: return the list error, after freeing the partial list, before the
resize.

Reproducer: `tests/c/fs-setmntent.sh` fails every `setmntent()` through
`--wrap=setmntent`. With this patch reverted it prints `error=no error
(0)` and fails; with the patch it reports `setmntent failed (33)` with
errno `EACCES`.

Local only; not submitted upstream.

### 0007-globals-delete-tls-key-on-last-destroy.patch (2026-11-19)

`src/libstatgrab/globals.c` — the per-thread storage key was created
once with `pthread_once()` and never deleted, with `sg_destroy_globals()`
as its destructor. A thread that used the library and exited after the
host unloaded it (an embed host shutting PHP down while worker threads are
alive) ran that destructor from unmapped code and crashed.

Fix: create the key on the first `sg_comp_init()` and delete it on the
last `sg_comp_destroy()`, after freeing the calling thread's storage.
Deleted keys run no destructors. The created flag is read without the
lock in `sg_comp_get_tls()`, so it is accessed with acquire/release
atomics. Storage of other threads still alive at
that point is leaked, once per unload. `sg_comp_get_tls()` returns NULL
while no key exists.

Reproducer: `tests/zts-unload.sh` against an ASan ZTS embed PHP. Without
the patch the worker thread dies with an ASan SEGV at an unmapped pc after
`php_embed_shutdown()`; with it all 6 ok lines print. The extension used
to pin itself with `RTLD_NODELETE` instead, which also kept libphp mapped
for hosts that `dlclose()` PHP.

Local only; not submitted upstream.

### 0007a-vmstat-select-page-counters.patch (2026-12-09)

`src/libstatgrab/page_stats.c` — check the field name before scanning a
number from `/proc/vmstat` on Linux and Cygwin. Both paging totals and
diffs use this reader. The older `/proc/stat` fallback is unchanged.

Reproducer: `tests/c/vmstat.sh` compares paging totals and errors on
fixed inputs and counts scans to detect visits to unrelated fields.

Local only; not submitted upstream.

### 0008-tools-resolve-regex-in-glibc.patch (2026-11-19)

`src/libstatgrab/tools.h`, `src/libstatgrab/tools.c` — on glibc, the
library's `regcomp()`/`regexec()`/`regfree()` calls now go through
wrappers that look the functions up in libc with `dlopen(LIBC_SO,
RTLD_NOLOAD)` and `dlsym()`. A program that exports other functions
under those names (PHP linked against oniguruma's `libonig`, as in the
official Docker `php` images) otherwise receives the library's unversioned
references, so the `/proc/net/dev` and `/proc/filesystems` patterns never
matched: `sg_get_network_io_stats()` returned no rows and the default
valid-filesystems list was empty. Other C libraries keep the plain calls;
with musl (FrankenPHP's Alpine image, which also links `libonig`) the
library already gets musl's regex. `configure.ac` adds
`AC_SEARCH_LIBS(dlopen, [dl])` because glibc before 2.34 keeps
`dlopen()` in libdl.

Reproducer: `tests/c/regex-interpose.sh` links a program that defines its
own failing regex functions. Without the patch it reports `network
rows=0` and 18 foreign regex calls; with it, real rows and 0 foreign calls.

Local only; not submitted upstream.

### 0008a-meminfo-select-fields-before-scanning.patch (2026-12-09)

`src/libstatgrab/memory_stats.c` and `swap_stats.c` check the field name
before using the existing numeric scanner on Linux and Cygwin. Values,
units, duplicate handling and swap errors are unchanged.
`tests/c/meminfo.sh` verifies both the results and which rows are scanned
on the bundled Linux build.

Local only; not submitted upstream.

### 0009-linux-diskstats-decimal-scan.patch (2026-12-06)

`src/libstatgrab/disk_stats.c` — decode conventional Linux `/proc/diskstats`
records without repeatedly invoking scanf for fields that are only skipped.
Unusual formatting and counters with 20 or more digits still use the
original scanner. Both total and diff reads use this path; other platforms
and system libstatgrab builds are unchanged. `tests/c/diskstats.sh` exercises
the ordinary and fallback records through the public libstatgrab reader.

Local only; not submitted upstream.

### 0009a-linux-filter-mounts-before-device-lookup.patch (2026-12-17)

`src/libstatgrab/disk_stats.c` — on Linux, reject excluded mount types
before copying mount strings or resolving the device path. The filter and
mount order do not change, and the existing mount-table error path remains.

`tests/c/fs-setmntent.sh` checks the mount-table error and, with a fixed
mount list, verifies that accepted mounts still reach device lookup and excluded
mounts never reach the device lookup.

Local only; not submitted upstream.

### 0010-linux-network-counter-scan.patch (2026-12-08)

`src/libstatgrab/network_stats.c` scans conventional Linux `/proc/net/dev`
rows before trying the existing regex. Totals and diffs share the reader.
Other name and whitespace forms still go through the regex, and captured
counters use the same number conversion. `tests/c/netdev.sh` checks both
the values and the scanner-versus-regex path through the public reader.

Local only; not submitted upstream.

### 0011-linux-process-name-from-stat.patch (2026-12-09)

`src/libstatgrab/process_stats.c` — on Linux, `sg_get_process_stats()`
read `/proc/PID/comm` and built a scanf format with one `%*s` per run of
whitespace in the name to skip it in `/proc/PID/stat`. It then cut the
name at the first `)` after its first byte and dropped that first byte,
so `(sd-pam)` became `sd-pam` and `a)b` became empty. A name with a
newline, or with more than seven runs of whitespace (which did not fit the
32-byte format piece), failed the scan and the process was left out.

Fix: read `/proc/PID/stat` once, take the name from between the first `(`
and the last `)`, and scan the remaining fields after it. `/proc/PID/comm`
is no longer opened. `tests/c/proc-name.sh` sets the calling process's
name with `PR_SET_NAME` and checks its row for each of these cases.

Local only; not submitted upstream.

### 0012-check-getloadavg-result.patch (2026-12-10)

`src/libstatgrab/load_stats.c` — the `getloadavg()` path requires all three
samples before publishing load averages. An unavailable or incomplete sample
reports `SG_ERROR_PARSE` with the `getloadavg` error argument. Other platform
paths are unchanged. The bundled Linux regression is `tests/c/loadavg.sh`.

Local only; not submitted upstream.

### 0013-linux-process-session-id.patch (2026-12-10)

`src/libstatgrab/process_stats.c` — read field 6 of `/proc/PID/stat`
into `sessid` after the parent and process group, rather than always
reporting 0 for Linux processes. Other backends retain their behavior.

Reproducer: `tests/c/proc-name.sh` runs in a distinct process group and
checks the session against `getsid(0)` with ordinary and unusual names.
`tests/033-process-session-id.phpt` checks both bundled PHP entry points.

Local only; not submitted upstream.

### 0014-linux-process-cpu-percent-uptime-hundredths.patch (2026-12-11)

`src/libstatgrab/process_stats.c` — on Linux, `sg_get_process_stats()`
read `/proc/uptime` as whole seconds and divided CPU ticks by
`uptime * 100 - starttime`. That age came out up to 100 ticks short, so
`cpu_percent` was overstated (29.5 instead of 20 for a process 2.95 s old)
and was negative, infinite or NaN for one started within the current
second.

Fix: also read the hundredths after the decimal point (a file with none
still parses) and report 0.0 when the age is not above zero. `start_time`
still uses whole seconds. `tests/c/proc-cpu.sh` serves `/proc/uptime` and
the driver's own `/proc/PID/stat` from fixed text through `--wrap=fopen`.

Local only; not submitted upstream.

### 0015-linux-proc-stat-field-scan.patch (2026-12-13)

`src/libstatgrab/process_stats.c` reads the fields after the name in
Linux `/proc/PID/stat` directly when the record has the kernel's form:
one space before the state and before each field, a sign only on
signed fields, and few enough digits that no kept value wraps. Any
other record still goes through the original scanf format. Values and
skipped processes are unchanged. `tests/c/proc-stat.sh` checks the row
and the parser path for each form.

Local only; not submitted upstream.

### 0016-proc-cpu-counter-scan.patch (2026-12-14)

`src/libstatgrab/cpu_stats.c` — on Linux and Cygwin, scan ordinary
whitespace-delimited decimal counters on the aggregate CPU, interrupt,
context-switch and soft-interrupt lines in `/proc/stat`. Keep scanf for
other forms, including the older four-column aggregate, signed syntax and
20-digit counters. Totals, diffs and percentage calls share the collector.

Reproducer: `tests/c/cpu-counters.sh` against an instrumented bundled
archive. The fixture checks counters and counts scanf fallbacks for ordinary
and unusual samples; live PHP polling measures the complete call.

Local only; not submitted upstream.

### 0017-linux-proc-status-read.patch (2026-12-15)

`src/libstatgrab/process_stats.c` — on Linux, `sg_get_process_stats()`
reads `/proc/PID/status` with one `fread()` when the file is shorter than
the 4,095-byte read buffer and finds the `Uid:`, `Gid:` and two
context-switch lines in memory, in the same order as before. It reads
those values directly when each is one tab and a decimal of up to 9
digits (IDs) or 19 digits (counts); any other form still goes through
the original scanf format. A file that fills the buffer, or a read
error, is read again from the start line by line as before. Values and
skipped processes are unchanged, except that a read that fails once and
then succeeds now keeps the process's row.

Reproducer: `tests/c/proc-status.sh` against an instrumented bundled
archive. It checks the row, the scanf fallbacks and which reader ran for
29 forms, including files one byte under, at and over the buffer.

Local only; not submitted upstream.

### 0018-linux-network-counter-conversion.patch (2026-12-16)

Linux network I/O now converts the seven exported counters during the
decimal scan in src/libstatgrab/network_stats.c, rather than converting
them in a second pass. Up to 18 digits fit the previous signed
conversion; longer fields and rows that require the regex retain it.
tests/c/netdev.sh covers long and overflowing counters, leading zeros,
unusual names and separators, and rejected incomplete rows.

Local only; not submitted upstream.

### 0019-linux-process-count-stat-only.patch (2026-12-16)

`src/libstatgrab/process_stats.c` — on Linux, `sg_get_process_count()`
(`sg_entire_process_count`) reads each process's `/proc/PID/stat` alone
instead of building the full process list, which also opens
`/proc/PID/status` and `/proc/PID/cmdline` and reads `/proc/uptime`.
A process counts when its stat record parses as `sg_get_process_stats()`
requires, so the tally by state matches the list's rows. Three
differences: a process whose stat record parses but whose `status` or
`cmdline` the list cannot use is still counted; an unreadable
`/proc/uptime` no longer fails the count; and a full count no longer
refreshes the stored list that `sg_last_process_count` reads (neither the
extension nor the vendored `statgrab` and `saidar` tools ask for
`sg_last_process_count`).

The first difference covers a live process as well as one that exits
between the reads. `sg_get_process_stats()` skips the row when `status`
cannot be opened, when it has no `Uid:` or `Gid:` line, or when `cmdline`
cannot be opened or read (`process_stats.c`, the `continue` after each of
those reads), and the count includes it. Each such process makes the
count one higher than the number of rows, in its state's tally and in
`total`.

Reproducer: `tests/c/proc-count.sh` against an instrumented bundled
archive. It serves a fake `/proc` of 23 process directories and checks
the tally against `sg_get_process_stats()` and that no status or cmdline
file is opened. Two of them have a valid stat record and no `status` or
no `cmdline` file: the list has 15 rows and the count 17.

Local only; not submitted upstream.

### 0020-fs-resolve-absolute-device-paths.patch (2026-12-18)

`src/libstatgrab/disk_stats.c` — `sg_get_fs_stats()` follows a mount's
device name to its target for `device_canonical` only when the name starts
with `/`. Names such as `tmpfs`, `cgroup` or `host:/export` used to go to
`lstat()` as relative paths, so a symlink with that name in the caller's
working directory replaced `device_canonical` with its target. Absolute
device names resolve as before.

`tests/c/fs-setmntent.sh` serves `reldev`, `host:/export` and an absolute
symlink from a fixed mount list, with same-named symlinks in the working
directory. Before the patch both relative names came back as the symlink
target after two lookups; after it they stay as written, with no lookup,
and the absolute one still resolves.

Local only; not submitted upstream.

### 0021-vector-diff-one-match-per-item.patch (2026-12-21)

`src/libstatgrab/vector.c` — `sg_vector_compute_diff()` kept searching the
last sample after it had matched an item. Each item was compared with every
unmatched last item, and when two last items had the same name, both were
subtracted from the first current one and a second current one kept its
totals. The search now ends at the first match.

`tests/c/diff-shrink.sh` checks repeated, added, lost and reordered names,
and that a poll of 40 interfaces in the same order makes 40 name comparisons
(820 before the patch).

Local only; not submitted upstream.

### 0022-io-diff-restarted-counters.patch (2026-12-22)

`src/libstatgrab/network_stats.c`, `src/libstatgrab/disk_stats.c` — an
interface or disk recreated under the same name counts from zero again.
`transfer_diff()` took a lower network counter for 32-bit wraparound and
added 2^32, which gave about 4 GiB for a small earlier value and a number
that PHP shows as negative after a drop of more than 4 GiB. The disk diff
subtracted without a check. A lower counter now returns its new value.

Linux prints network counters as 64-bit numbers and its common counters are
at least `long` wide, so a Linux build with a 64-bit `long` no longer
assumes wraparound. If a driver reports a 32-bit hardware counter that
wraps, its new value is returned too. A 32-bit Linux build and the other
platforms that assumed wraparound still add 2^32 when the earlier value was
below it. Platforms that subtracted network counters without a check now
return the new value as well.

`tests/c/diff-shrink.sh` lowers network counters around 2^32 and
`tests/c/diskstats.sh` restarts a disk's counters.

Local only; not submitted upstream.

### 0022a-linux-network-name-allocation-errors.patch (2026-12-26)

`src/libstatgrab/network_stats.c` — the Linux counter collector ignored
`sg_get_string_match()` returning NULL after an interface-name allocation
failure. It published the nameless row, which a subsequent diff could pass
to a string comparison. Free the incomplete vector, close the stream and
return the original libstatgrab error. A failed borrowed collection
invalidates the cached sample; an owned collection leaves it untouched.

`tests/c/net-name-alloc.sh` injects allocation failures on the direct
scanner and regex path and across vector growth, checks borrowed, owned
and diff APIs, then verifies two successful subsequent diff collections.
External library builds are unchanged.

Local only; not submitted upstream.

### 0023-linux-cpu-diff-backward-ticks.patch (2026-12-23)

`src/libstatgrab/cpu_stats.c` — on Linux, the idle and iowait fields of
`/proc/stat` can be lower than on the last read (the kernel says so in
`Documentation/filesystems/proc.rst` and above `get_cpu_idle_time_us()`).
The CPU diff subtracted without a check, so such a field, and `total` when
idle fell by more than the other fields rose, wrapped to almost 2^64, and
the percentages of that diff with them. On Linux and Cygwin a user, nice,
kernel, idle or iowait value that went back now counts as 0 ticks, and the
diff's `total` is the sum of its user, nice, kernel and idle ticks, the
fields the collector adds up. The lower value is the start of the next
diff. Other platforms still subtract without a check.

`tests/c/cpu-counters.sh` lowers each field in turn and checks the diff and
its percentages.

Local only; not submitted upstream.

### 0024-linux-process-cpu-clock-rate.patch (2026-12-24)

`src/libstatgrab/process_stats.c` — convert the sampled seconds and
hundredths in `/proc/uptime` to the clock-tick rate reported by
`sysconf(_SC_CLK_TCK)` before subtracting the process start tick. With
100 ticks per second the calculation is unchanged; when sysconf fails
the historical 100 Hz estimate remains. External library builds are
unchanged.

Reproducer: `tests/c/proc-cpu.sh` supplies fixed proc records and clock
rates of 100, 250, 1000 and 1024, including the same-tick and future-start
boundaries and an unavailable clock rate.

Local only; not submitted upstream.

### 0025-linux-idle-and-traced-states.patch (2026-12-24)

`src/libstatgrab/process_stats.c` — Linux reports an idle kernel thread as
state `I` and a process stopped by a tracer as `t`. The process list and
the process count knew neither letter and gave both as unknown. Kernel
worker threads wait in `TASK_IDLE` since Linux 4.14; before that they
showed as `S` and counted as sleeping. `I` is now sleeping again, and `t`
is stopped like `T`. The dead (`X`) and parked (`P`) states stay unknown,
and `D` stays stopped.

`tests/c/proc-count.sh` checks both letters in the list and in the count.

Local only; not submitted upstream.

### 0026-free-failed-filesystem-filter-replacement.patch (2026-12-25)

`src/libstatgrab/disk_stats.c` — `sg_set_valid_filesystems()` already
freed copied names on error but left the replacement pointer array
allocated. Free that array as well before returning the original
allocation error; the installed filter is unchanged. This covers the
runtime setter shared by both PHP APIs. Startup filesystem discovery is
a separate path and is not changed.

`tests/c/fs-setmntent.sh` injects failures at the array allocation and each
of three string allocations, verifies the original filter and error, counts
all temporary allocations, and then installs another filter successfully.

Local only; not submitted upstream.

### 0027-linux-filesystem-fallback-count.patch (2026-12-25)

`src/libstatgrab/disk_stats.c` — initialize the size of the Linux
built-in filesystem array from that array when opening `/proc/filesystems`
or compiling its regex fails. The first failure formerly used the initial
zero count; the second used the 15-entry discovery allocation size.
The ordinary proc-file reader and runtime filter replacement are unchanged.

Reproducer: `tests/c/regex-interpose.sh` serves synthetic proc data,
forces each fallback separately, checks all 34 sorted built-in names,
and checks normal discovery across the allocation growth boundaries.

Local only; not submitted upstream.

### 0028-linux-filesystem-discovery-allocation-cleanup.patch (2026-12-25)

`src/libstatgrab/disk_stats.c` — Linux filesystem discovery now checks
its initial allocation, frees all copied names on failed growth or a
failed name copy, and clears the count and pointer on failed fallback
allocation or name copying. The original allocation error is retained.
Non-Linux discovery paths and runtime filter replacement are unchanged.

Reproducer: `tests/c/fs-discovery-alloc.sh` fails the initial allocation,
first and later copies, growth, post-growth copy, and built-in fallback
allocations. It checks the error, stream closure, count, pointer and
remaining tracked allocations before shutdown, plus ordinary discovery.

Local only; not submitted upstream.

### 0029-proc-directory-scan-errors.patch (2026-12-25)

`src/libstatgrab/process_stats.c` — the shared proc-directory scanner
now sets SG_ERROR_MALLOC on failed PID-block and directory-entry
allocations, and discards a partial PID list on readdir_r failure
while retaining SG_ERROR_READDIR and its returned errno. Successful
enumeration and per-PID disappearing-file handling are unchanged.

Reproducer: `tests/c/proc-scan-errors.sh` injects initial and subsequent
PID-block allocation failures, directory-entry allocation failure,
opendir failure and read failures before/after entries and across PID
blocks, exercising borrowed/owned process lists and entire/last counts
on Linux. It verifies the error, closure and temporary allocations.

Local only; not submitted upstream.

### 0030-vector-update-count-and-process-cleanup.patch (2026-12-25)

`src/libstatgrab/vector.h` — parenthesize the requested item count in
VECTOR_UPDATE's zero-count test. A failed resize for compound expressions
such as num_users + 1 is an allocation error, not a zero-count success.

`src/libstatgrab/process_stats.c` — proc-list allocation failures now
release any remaining PID blocks and close a live stream only. This also
covers name/command-line allocation failures and preserves the errno from
a failed empty-title format. Solaris's process-list cleanup frees its
remaining PID blocks; other platform collectors retain their existing
error cleanup.

Reproducers: `tests/c/vector-collector-alloc.sh` fails vector growth in
Linux filesystem, disk I/O, network I/O, utmpx and utmp collectors, with
empty and 17-row controls. `tests/c/proc-collector-alloc.sh` exercises
initial/row/next-block vector resize, name, command line and fallback-title
allocation failures in the borrowed and owned process-list APIs.

Local only; not submitted upstream.

### 0030a-linux-proc-pid-read-errors.patch (2026-12-27)

`src/libstatgrab/process_stats.c` — skip a Linux process when reading its
`/proc/PID/stat` record actually fails, even if the returned prefix parses
successfully. Applies to both the full list (stdio) and count-only (raw
read) collectors. A failed `/proc/PID/status` line-by-line retry also skips
the full row rather than treating missing or partial context-switch values
as valid; a successful rewind/retry and clean EOF with absent optional
counters retain their existing behavior. Count-only still ignores status
and cmdline. The existing buffer limit and clean-EOF parsing are unchanged.

Reproducer: `tests/c/proc-count.sh` injects EIO before stat data and after
parseable fast-path and scanf records, during small and full-buffer status
fallbacks, with rewind recovery, clean EOF and valid-process controls.

Local only; not submitted upstream.

### 0031-meminfo-read-errors.patch (2026-12-25)

`src/libstatgrab/memory_stats.c` and `swap_stats.c` — on Linux and Cygwin,
distinguish a stream read error from EOF when reading `/proc/meminfo`.
Return `SG_ERROR_PARSE` with the read errno preserved across close,
rather than publishing incomplete memory counters or losing the swap
read errno. A completed swap scan still stops after both counters.

Reproducer: `tests/c/meminfo.sh` supplies a failing stream before data,
after partial rows and after all memory counters, checks reentrant and
thread-local readers, and verifies cleanup, recovery and swap early exit.

Local only; not submitted upstream.

### 0032-linux-io-stream-read-errors.patch (2026-12-26)

`src/libstatgrab/network_stats.c` and `disk_stats.c` — on Linux, reject
read errors from both `/proc/net/dev` collectors and `/proc/diskstats`
instead of returning partial samples. Preserve the original read errno
across stream/socket close, and discard incomplete counter buffers so
the next borrowed diff starts from fresh totals. Owned failures do not
invalidate a separate borrowed sample. Ordinary EOF remains unchanged.

Reproducer: `tests/c/io-read-errors.sh` supplies EIO before data, after
headings and after complete or partial rows; checks borrowed/owned and
initial/seeded diff APIs, socket/stream closure and recovery.

Local only; not submitted upstream.

### 0032a-proc-uptime-read-errors.patch (2026-12-27)

`src/libstatgrab/os_info.c` (Linux/Cygwin) and `process_stats.c` (Linux):
`fscanf` can return a successful conversion count even if reading the
rest of the number failed. Check the stream error before using that
count; preserve the original errno across close. Clean EOF and previously
accepted values are unchanged. Linux count-only does not read uptime.

Reproducer: `tests/c/uptime-read-errors.sh` injects EIO into the uptime
conversion and exercises borrowed and owned host/process samples,
normal EOF, completed scans and count-only independence.

Local only; not submitted upstream.

### 0033-proc-cpu-page-read-errors.patch (2026-12-27)

`src/libstatgrab/cpu_stats.c`, `page_stats.c` and `globals.h` — on Linux/Cygwin,
preserve the original read errno even when a partial line precedes an
I/O error. CPU and paging collectors publish their scalar sample only
after successful collection, so failed reads do not replace a valid
borrowed diff baseline. Newly allocated CPU/page sample or diff vectors
are discarded when their first collection fails; previously valid vectors
and other collectors are unchanged. The legacy `/proc/stat` paging fallback rejects
a missing page row instead of using a stale error. Completed scans
still stop after the expected rows.

Reproducer: `tests/c/cpu-page-read-errors.sh` injects failed reads before
and amid CPU, vmstat and legacy page data; checks borrowed, owned and
diff reads, errno, stream closure, recovery and early exit.

Local only; not submitted upstream.

### 0034-linux-filesystem-name-tokens.patch (2026-12-27)

`src/libstatgrab/disk_stats.c` — retain the whole non-whitespace filesystem
name after the existing alphanumeric initial character, rather than
truncating at punctuation. The exact names are the default mount filter.
The discovery prefix, separator, leading-character requirement, sort
order, fallback and allocation behavior are unchanged.

Reproducer: `tests/c/regex-interpose.sh` supplies actual `binfmt_misc`
and `rpc_pipefs` names alongside hyphen/dot/underscore controls, formerly
accepted alphanumeric names, malformed lines and synthetic mounts with real
and truncated types. It checks discovery and filtering in both the C locale
and German UTF-8 when installed. The regex and allocation fault fixtures
also match the new expression.

Local only; not submitted upstream.

### 0035-linux-process-resident-pages.patch (2026-12-27)

`src/libstatgrab/process_stats.c` converts the Linux `/proc/PID/stat` RSS
field directly from pages to bytes. The old addition of three administrative
pages overstated every process's resident memory, including zombies with
zero RSS, by three pages (12,288 bytes on a 4 KiB-page host). External
library builds and other platforms are unchanged.

`tests/039-process-resident.phpt` creates an unreaped child, verifies its
kernel RSS is zero, and checks both PHP process APIs. `tests/c/proc-stat.sh`
checks the exact page conversion across ordinary and fallback parser inputs.

Local only; not submitted upstream.

### 0036-linux-filesystem-read-fallback.patch (2026-12-28)

`src/libstatgrab/disk_stats.c` — distinguish an interrupted
`/proc/filesystems` read from clean EOF, release all discovered names and
use the existing built-in filter. This avoids installing an incomplete
list or filtering out mounted filesystems after a successful open.
Successful reads and existing open/regex/allocation handling are unchanged.

Reproducer: `tests/c/regex-interpose.sh` injects EIO before data, after
complete rows (including array growth) and after a partial name, verifies
closure, every built-in name and actual mount filtering.
`tests/c/fs-discovery-alloc.sh` also exercises allocation failures during
the fallback after array growth and verifies no partial allocations survive.

Local only; not submitted upstream.

### 0037-linux-command-line-arguments.patch (2026-12-28)

`src/libstatgrab/process_stats.c` — join the bounded Linux command line
without stopping at a single-byte argument or an empty argument.
Interior NUL separators become spaces; trailing NUL padding is still
omitted. Other platform layouts are unchanged.

Reproducers: `tests/040-process-title-arguments.phpt` checks real Linux
processes through both PHP APIs. `tests/c/cmdline-title.sh` also covers
empty argv[0], unterminated data and all-NUL padding in the native reader.

Local only; not submitted upstream.

### 0038-meminfo-complete-samples.patch (2026-12-28)

`src/libstatgrab/memory_stats.c` and `swap_stats.c` — collect fresh
Linux/Cygwin samples before publishing. Linux requires successfully parsed
MemTotal, MemFree and Cached rows; Cygwin requires the first two and retains
the optional cache fallback (zero if absent). Swap requires both distinct
keys and still stops after both have been read. Duplicate memory rows and
duplicates before the final distinct swap key retain the last successful
value. An incomplete sample reports SG_ERROR_PARSE; I/O errors retain errno.
Previously published borrowed rows are not changed on failure.

Reproducer: `tests/c/meminfo.sh` injects clean incomplete streams,
unparseable rows, repeated swap keys and I/O errors after valid samples;
checks both native getter forms, preservation and recovery. The failure
inputs are synthetic procfs readings, not claimed kernel-originated failures.

Local only; not submitted upstream.

### 0039-filesystem-result-allocation-errors.patch (2026-12-29)

`src/libstatgrab/disk_stats.c` — release mount-table resources on
allocation errors while copying names and resolving symbolic links.
Free the temporary collection if allocating the final result vector
fails. If a row copy fails, discard both vectors and propagate the
original allocation error instead of publishing an incomplete row or
using it for a subsequent native diff.

Reproducer: `tests/c/fs-result-alloc.sh` injects failures during
collection, output-vector resize, and each copied string in the first
two published rows. It checks borrowed and owned samples, native
diffs, preserved ENOMEM, closed streams, allocation ownership, recovery,
and deterministic valid rows including excluded and vanished mounts.

#### Follow-up: 0039a-linux-disk-name-allocation.patch (2026-12-30)

`src/libstatgrab/disk_stats.c` — when copying a name from Linux
`/proc/diskstats` fails, discard the incomplete counter vector before
returning the allocation error. The next borrowed diff starts from fresh
totals instead of comparing a missing or partially initialized name.
Owned failures leave the independent borrowed sample intact.

Reproducer: `tests/c/io-read-errors.sh` fails each of three name
allocations, including the sscanf fallback, in direct, owned and
initial/seeded diff reads. It checks ENOMEM after cleanup, stream closure,
name allocation ownership and recovery.

Local only; not submitted upstream.

### 0043-linux-utmp-single-lock.patch (2026-12-31)

`src/libstatgrab/user_stats.c` — read the login records on 64-bit glibc
Linux with one lock and `pread()` of up to 32 records at a time. glibc's
`getutxent()` locks the file for each record and calls `alarm(0)`,
`alarm(10)` and `alarm(previous)` around the lock, which rounds the
caller's remaining time to whole seconds, so an alarm did not expire
while a program called `sg_get_user_stats()` several times a second. When
another process holds a write lock, or `/var/run/utmpx` exists,
`getutxent()` still reads the records, with its ten-second wait. A file
chosen with `utmpname()` is no longer followed. Other platforms are
unchanged.

Reproducer: `tests/c/utmp-users.sh` compares both getter forms with
`getutxent()` for 0 to 100 records with full-width fields, incomplete last
records, a missing file, a read error, a `utmpx` file and a busy lock.
It also checks the alarm, the lock count, and the cleanup after each
failed allocation.

Local only; not submitted upstream.

### 0040-vector-diff-skip-matched-prefix.patch (2026-12-30)

`src/libstatgrab/vector.c` — maintain the first unmatched index when
searching the previous sample. Stable-order diffs walk the consumed bitmap
linearly instead of revisiting its entire prefix for every row; when rows
are reordered, added or removed, the search still picks the earliest
unmatched equal row. Duplicate pairing and output order are unaffected.

Reproducers: `tests/c/diff-shrink.sh` compares borrowed and owned-between
network and disk diffs with a naive matching oracle across stable, reordered,
duplicate and new-name input shapes. `tests/c/fs-result-alloc.sh` also
checks native filesystem diffs and owned-between results.

Local only; not submitted upstream.

### 0041-linux-mount-table-read-errors.patch (2026-12-31)

`src/libstatgrab/disk_stats.c` — capture the Linux mount-table read error
before closing the stream, treating a set stream error indicator without
errno as EIO. Restore the captured errno after closing so cleanup cannot
hide an interrupted read or misreport clean EOF. If getmntent_r() returns
a parsed prefix with the error flag set after discarding a long line, stop
before row processing can clear errno. The failed temporary
mount list never reaches the borrowed, owned or diff filesystem result.

Reproducer: `tests/c/fs-setmntent.sh` drives the real mount-table parser
with clean streams and errors before, between, within and after rows,
including filtered entries, read errors without errno and close callbacks
that change errno; long selected and excluded lines exercise one-shot
EINTR and error-without-errno after the parser buffer fills. Checks both
getter forms, native diffs, closure and
recovery.

Local only; not submitted upstream.

### 0042-linux-process-status-incomplete-fields.patch (2026-12-31)

`src/libstatgrab/process_stats.c` — the whole-file and line readers fall
back to the original scanf formats for unusual UID, GID or context-switch
values. Require both stored IDs and one stored value for present optional
counts, or skip that process as for an unreadable record. Keep partial
format matches that successfully convert all exposed values, absent optional
fields and existing parser behavior. The stat-only process-count path
does not read these fields and is unchanged.

Reproducer: `tests/c/proc-status.sh` interposes complete and malformed status
records for borrowed and owned native getters on both input-size paths;
20 incomplete-field cases previously produced rows. The 29 existing
accepted and omitted controls retain their expected results. No claim that
an unmodified Linux kernel emits malformed records.

Local only; not submitted upstream.

### 0044-proc-cpu-aggregate-row.patch (2027-01-01)

`src/libstatgrab/cpu_stats.c` — a clean EOF without the aggregate CPU
row no longer publishes zero ticks over a valid borrowed or diff sample.
Track the four distinct row kinds, not the number of matching lines, so
duplicate rows before scan completion cannot hide later counters.
Missing ancillary counters remain optional and the existing numeric
parsers and early exit after all four row kinds are unchanged.

Reproducer: `tests/c/cpu-page-read-errors.sh` supplies ancillary-only
streams to borrowed, owned and diff readers; `tests/c/cpu-counters.sh`
repeats each row before all four are present. These are injected proc
streams, not a claim about an unmodified kernel.

Local only; not submitted upstream.

### 0045-vmstat-distinct-page-counters.patch (2027-01-01)

`src/libstatgrab/page_stats.c` — require successful conversions of both
`pgpgin` and `pgpgout` before publishing the local paging sample. Duplicate
rows seen before both fields are present retain their latest valid value;
the early stop after both are present and legacy `/proc/stat` fallback
are unchanged. An incomplete sample or a read error preserves the
previous borrowed and diff baseline.

Reproducer: `tests/c/cpu-page-read-errors.sh` adds duplicate-only streams
with clean EOF and read faults for borrowed, owned and diff getters
with and without a prior sample. Complete streams check repeated and
malformed duplicates in both orders, and trailing rows after both
counters are present. These are injected proc streams, not a claim
about an unmodified Linux kernel.

Local only; not submitted upstream.

### 0046-linux-escaped-mount-paths.patch (2027-01-02)

`src/libstatgrab/disk_stats.c` — Linux mount tables escape whitespace and
backslashes as four bytes per character. Size the reentrant mount reader's
buffer for two escaped `PATH_MAX` paths plus filesystem type and initial
options. Allocate the bounded buffer on the heap rather than enlarging the
caller's stack; free it on every initialized exit, preserving the error on
allocation failure and the existing stream-error handling. The collector
still ignores mount options and does not promise to handle paths that cannot
be passed to the OS filesystem query. Non-Linux and external builds are
unchanged.

Reproducer: `tests/c/fs-setmntent.sh` supplies escaped device names and real
nested directories with spaces, backslashes, tabs and newlines. Compare
short, over-4096-byte and near-`PATH_MAX` paths (each field and both together)
through borrowed, owned and diff accessors, with ordinary rows on either
side. Check allocation failure, stream closure, recovery, bounded buffer
lifetime and read errors before and after the enlarged buffer fills.

Local only; not submitted upstream.

## Dropped patches

Released upstream in 0.92.2 with the same code, so dropped when re-vendoring
it on 2026-11-27. The numbers stay retired so references to them in the
CHANGELOG and tests remain unambiguous.

- 0001-fix-sg-destroy-globals-off-by-one: upstream 97885479 (PR #141).
- 0002-vector-size-compute-diff-bitmap-from-last-vector: upstream fb9cf695
  (PR #148). `tests/c/diff-shrink.sh` still covers it.
- 0003-process-stats-initialise-sessid: upstream 3922b3f5 (PR #147).
  Backends without a session field still start at zero; patch 0013
  supplies the kernel value on Linux.
- 0005-process-stats-linux-cmdline-no-pointer: upstream bfb3dab8 (PR #146).
  `tests/c/cmdline-title.sh` still covers it.

0.92.2 also fixes two diff-vector bugs that no local patch carried, both
reachable from `sg_network_stats_diff()` and `sg_diskio_stats_diff()`:
a use-after-free after an empty or failed refresh (319fc05b,
GHSA-89gf-hjq6-43hf) and a heap overflow when a zero-item diff vector grows
to one item (444af296, GHSA-p29q-x496-4gjf). `tests/c/diff-shrink.sh` covers
both.
