# Changelog

All notable changes to this project are documented here. The format is
based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and
this project adheres to [Semantic Versioning](https://semver.org).

## [Unreleased]

### Performance

- Bundled libstatgrab skips already-matched leading rows when matching network,
  disk and filesystem counter diffs, preserving first-unmatched duplicate
  pairing. On a synthetic Linux host with 1,024 stable-order veth interfaces
  or device-mapper disks, the PHP diff APIs used 63.5% and 69.5% less CPU,
  respectively (median paired reductions over 400 polls per process, seven
  alternating pairs, PHP 8.4.28, AMD EPYC 9V74 Linux x86-64). Eight-row controls showed no reliable change. External builds
  are unchanged.
- `sg_user_stats()` and `Statgrab::users()` read 38 login records in 17 µs instead of
  139 µs (median of 60 runs, PHP 8.3, Intel Xeon 2.80GHz Linux x86-64) with bundled
  libstatgrab on 64-bit glibc.

### Fixed

- Bundled libstatgrab on Linux keeps mounts with long escaped device or
  mount paths in `sg_fs_stats()` and `Statgrab::filesystems()`. The bounded
  mount-table buffer accommodates both paths up to `PATH_MAX` before escaping;
  external library builds are unchanged.

- `sg_set_valid_filesystems()` and `Statgrab::setValidFilesystems()` leave
  the previous filesystem filter intact when PHP queues a memory-limit
  error while allocating the input pointer array, in bundled and external builds.
- Bundled libstatgrab on Linux/Cygwin requires both distinct paging counters
  in `/proc/vmstat`. Repeated `pgpgin` or `pgpgout` rows no longer publish
  an incomplete snapshot or replace the last good diff baseline. The legacy
  `/proc/stat` fallback and external builds are unchanged.

- Bundled libstatgrab on Linux/Cygwin rejects a CPU snapshot with no aggregate
  tick row instead of returning zero ticks and replacing the last good sample.
  Duplicate rows no longer end the scan before the other counters are read;
  missing ancillary counters remain optional. External builds are unchanged.

- Bundled libstatgrab on Linux skips process rows whose present Uid, Gid or
  context-switch status fields do not supply the required conversions. The
  previous fallback could publish a zero or partially parsed identifier or
  counter. Existing accepted conversions and absent optional counters are
  unchanged; external library builds are unaffected.
- Bundled libstatgrab on Linux rejects incomplete mount-table reads instead of
  returning partial filesystem rows from `sg_fs_stats()` or `Statgrab::filesystems()`.
  Read errors retain their errno across stream closure; clean EOF is not turned
  into an error by cleanup. External library builds are unchanged.
- Bundled libstatgrab closes mount-table resources and frees temporary rows
  on filesystem sample allocation failure. Failed result copies make
  `sg_fs_stats()` and `Statgrab::filesystems()` return false instead of
  incomplete rows; external library builds are unchanged.
- An alarm set with `pcntl_alarm()` expires while a script calls `sg_user_stats()` or
  `Statgrab::users()` several times a second; each call rounded its remaining time to
  whole seconds. This needs bundled libstatgrab on 64-bit glibc Linux.
- Bundled libstatgrab on Linux/Cygwin rejects incomplete memory and swap
  samples from `/proc/meminfo` rather than publishing stale or missing counters.
  Repeated swap keys do not satisfy both required counters, and failed reads
  preserve the previous sample. Linux requires the Cached row; Cygwin
  retains the optional cache fallback. External library builds are unchanged.
- Bundled libstatgrab on Linux keeps command-line arguments following
  single-byte or empty arguments in `proc_title` from `sg_process_stats()`
  and `Statgrab::processes()`. Trailing NUL padding and the PHP title cap
  are unchanged; external library builds are unaffected.
- Bundled libstatgrab on Linux discards incomplete disk I/O samples when
  allocating a device name fails. `sg_diskio_stats()` and
  `sg_diskio_stats_diff()` (including `Statgrab::disks()`) return false on
  the failure, and the next diff starts with fresh totals instead of
  crashing. External library builds are unchanged.

## [2.4.0] - 2026-12-28

### Added

- `php --ri statgrab` reports whether the extension was built with bundled or external libstatgrab, separately from its initialization status.
- Bundled libstatgrab on Linux reports the kernel session ID instead of 0
  in `session_id` for both `sg_process_stats()` and `Statgrab::processes()`.
  External library builds are unchanged.

### Fixed

- Bundled libstatgrab on Linux converts `/proc/PID/stat` RSS pages directly
  to bytes instead of adding three obsolete administrative pages, so
  `size_in_mem` in `sg_process_stats()` and `Statgrab::processes()` drops by
  three pages (12,288 bytes on 4 KiB-page hosts) and zombies report 0 instead
  of 12,288. External library builds are unchanged.
- Bundled libstatgrab on Linux keeps complete filesystem names from
  `/proc/filesystems` in the procedural and object-oriented valid-filesystem
  lists and mount filters. For example, `binfmt_misc` previously became
  `binfmt`, so mounts with the real type were excluded. External library
  builds are unchanged.
- Bundled libstatgrab on Linux/Cygwin: CPU and paging statistics report
  failed reads of `/proc/stat` and `/proc/vmstat` with their original errno
  instead of returning partial counters or losing the last valid diff
  baseline. A missing legacy `page` row reports a parse error. External
  library builds are unchanged.

- Bundled libstatgrab on Linux: network counters, interface information and
  disk I/O report a read error from `/proc/net/dev` or `/proc/diskstats`
  instead of returning partial samples. The read errno is preserved, and
  the next borrowed counter diff returns fresh totals rather than using
  an incomplete baseline. External library builds are unchanged.
- Bundled libstatgrab on Linux: `sg_network_stats()`, `sg_network_stats_diff()`,
  `Statgrab::network()` and `Statgrab::network(true)` return false on
  interface-name allocation failure instead of publishing a nameless row
  or crashing in a counter comparison. The next diff returns fresh totals
  rather than comparing with an incomplete sample. External builds are unchanged.
- `sg_cpu_percent_usage()` and `Statgrab::cpu()` release their owned entire-CPU
  sample before allocating the PHP result, so a PHP allocation bailout cannot
  strand the native sample. Diff samples remain library-owned.

- Bundled libstatgrab on Linux: when the kernel reports less idle or I/O wait time than on the last read, `sg_cpu_diff()` and `Statgrab::cpuDiff()` count 0 ticks instead of a negative number, and the `CPU_PERCENT_NEW_DIFF` and `CPU_PERCENT_LAST_DIFF` percentages no longer reach values such as 1.8e19.
- Bundled libstatgrab on Linux uses the complete built-in filesystem list
  when `/proc/filesystems` cannot be opened or its parser regex cannot
  be compiled, instead of an empty or truncated list. External builds
  and successful proc-file discovery are unchanged.
- Bundled libstatgrab on Linux also falls back to the complete built-in
  filesystem list when reading `/proc/filesystems` fails after opening it.
  Both valid-filesystem APIs and mount filtering avoid a partial list.
  Clean EOF, successful discovery and external library builds are unchanged.
- Bundled libstatgrab on 64-bit Linux: when a network interface or disk is recreated under the same name, `sg_network_stats_diff()`, `sg_diskio_stats_diff()`, `Statgrab::network(true)` and `Statgrab::disks(true)` return the new value of a counter that dropped, instead of up to 4 GiB of false traffic or a negative number. An interface whose driver keeps a 32-bit counter now reads low when it wraps: going from 4294967290 to 10 gives 10, where it gave the correct 16 before.
- Bundled libstatgrab on Linux/Cygwin: host information and Linux process
  statistics reject failed reads of `/proc/uptime`, preserving the read
  errno instead of publishing a partially converted uptime or CPU age.
  Clean EOF and the Linux count-only path are unchanged.
- Bundled libstatgrab reports process directory allocation and enumeration
  errors instead of returning an empty or incomplete process list or count.
  Linux `sg_process_stats()`, `sg_process_count()`, `Statgrab::processes()`
  and `Statgrab::processCount()` now return false and report the native error.
- Bundled libstatgrab: `sg_fs_stats()` and `Statgrab::filesystems()` no longer resolve device names without a leading `/` (`tmpfs`, `cgroup`) against the working directory, where a same-named symlink replaced `device_canonical`.
- Bundled libstatgrab: `sg_set_valid_filesystems()` and
  `Statgrab::setValidFilesystems()` free the temporary replacement array
  when copying one of its filesystem names fails. The previous filter and
  allocation error are preserved. External library builds are unchanged.
- Bundled libstatgrab reports an error from `sg_load_stats()` and
  `Statgrab::load()` when `getloadavg()` returns fewer than three samples.
- Bundled libstatgrab on Linux reports an allocation error instead of
  continuing after a failed initial filesystem discovery allocation, and
  frees the partially built filesystem list if growth or copying a name
  fails. This also clears a partial built-in fallback list; external
  library builds are unchanged.
- Bundled libstatgrab on Linux: `sg_process_stats()` and `Statgrab::processes()` divide `cpu_percent` by the process's age with the hundredths in `/proc/uptime`. Whole seconds overstated it, most for young processes (29.5 instead of 20 for one 2.95 s old), and gave 0.0 for one started within the current second of uptime.
- Bundled libstatgrab on Linux: `sg_process_stats()` and `Statgrab::processes()` calculate `cpu_percent` using the reported clock-tick rate instead of assuming 100 ticks per second. Hosts using 100 ticks per second and external library builds are unchanged.
- `sg_network_iface_stats()` and `Statgrab::interfaces()` return `speed` 0 instead of 4294967295 for a Linux interface whose driver reports an unknown link speed.
- Bundled libstatgrab propagates vector allocation errors for compound item
  counts instead of continuing with a null vector. Linux process-list
  allocation failures also release pending PID blocks and close only live
  streams, preserving the original error. External libraries are unchanged.
- Bundled libstatgrab on Linux: `sg_process_stats()` and `Statgrab::processes()` keep a process name that holds `)` after its first character (`(sd-pam)` came back as `sd-pam`), and list processes whose names hold a newline or more than seven runs of whitespace instead of skipping them, which `sg_process_count()` now counts too. Reading names from `/proc/PID/stat` also skips a file per process: with 83 processes, `sg_process_stats()` took 830 µs instead of 994 µs and `sg_process_count()` 792 µs instead of 948 µs (median of 21 runs, Linux x86-64, Intel Xeon @ 2.30GHz).
- Bundled libstatgrab on Linux: process listings and counts skip a process
  whose `/proc/PID/stat` read fails even when a prefix parses successfully.
  Full listings also skip a process if its `/proc/PID/status` retry fails
  rather than returning partial context-switch counters. Clean EOF, successful
  retries, count-only status independence and external library builds are unchanged.

- Bundled libstatgrab on Linux: `sg_process_count()`, `sg_process_stats()`, `Statgrab::processCount()` and `Statgrab::processes()` report idle kernel threads (state `I`, used by kernel workers since Linux 4.14) as sleeping and processes stopped by a tracer (`t`) as stopped, instead of unknown.
- Bundled libstatgrab on Linux and Cygwin: memory and swap statistics
  report read errors from `/proc/meminfo` with the original errno.
  Memory reads no longer return partial counters after an I/O error.
  External library builds are unchanged.

### Changed

- Disk I/O, network I/O and interface result builders insert each non-null
  device name with a single normalized-key add, then use the existing numeric
  fallback for duplicate names. With 128 replayed `dm-*` disk rows from a
  deterministic stats supplier, PHP row assembly took 37.24 µs instead of 54.47 µs per poll
  (15 paired runs, AMD EPYC 9V74 Linux x86-64, PHP 8.4.28, external
  libstatgrab 0.92.2). Full diskstats parsing and assembly showed no clear
  time difference; returned keys, row order and values are unchanged.

- Bundled libstatgrab: with 128 replayed devices in unchanged order, `sg_network_stats_diff()` took 39.8 µs instead of 67.5 µs and `sg_diskio_stats_diff()` 32.4 µs instead of 60.2 µs (median of 7 processes, Linux x86-64, Intel Xeon @ 2.30GHz). Rows that share a name are now each compared with their own previous row.
- `sg_process_stats()` and `Statgrab::processes()` reuse matching non-null
  process titles from the four most recently used cached titles in each
  result, after the existing UTF-8-aware cap. Polling 48 local workers with
  four alternating 1.5 KiB titles used 99,952 instead of 178,800 bytes of
  incremental peak PHP memory (AMD EPYC 9V74 Linux x86-64, PHP 8.4.28,
  external-link libstatgrab 0.92.2). A deterministic replay of 48 such
  workers used 74,976 instead of 153,824 bytes. Five distinct titles cycling
  in order, or all unique titles, showed no memory gain; poll time showed
  no clear change. Polling 48 bundled libstatgrab workers with two
  alternating 1.5 KiB titles used 81,488 instead
  of 163,904 bytes on the same architecture; 48 workers sharing one command
  line used 82,352 instead of 131,376 bytes on Linux x86-64 (PHP 8.4.28).
- Bundled libstatgrab on Linux converts network I/O counters while scanning
  ordinary `/proc/net/dev` rows, when counters are unsigned decimal fields
  of up to 18 digits. Longer counters retain the previous number conversion;
  other row formats retain regex parsing. On Linux x86-64 (AMD EPYC 9V74,
  PHP 8.4.28), a replay of 128 container interfaces through
  `sg_network_stats()` fell from 33.61 to 24.41 µs per poll, with identical
  counters. A live single-interface poll showed no clear change.
- Bundled libstatgrab on Linux reads the `/proc/PID/stat` fields after the process name without scanf when they have the kernel's usual form. With 85 processes, `sg_process_stats()` took 689 µs instead of 809 µs and `sg_process_count()` 673 µs instead of 778 µs (median of 21 runs, Linux x86-64, Intel Xeon @ 2.30GHz).
- Bundled libstatgrab on Linux reads `/proc/PID/status` in one read when it is shorter than 4,095 bytes, and its uid, gid and context-switch values without scanf when they have the kernel's usual form. With 85 processes, `sg_process_stats()` took 997 µs instead of 1,113 µs and `sg_process_count()` 961 µs instead of 1,078 µs (median of 41 runs of 400 calls, Linux x86-64, Intel Xeon @ 2.10GHz).
- Bundled libstatgrab on Linux counts processes from `/proc/PID/stat` alone. With 86 processes, `sg_process_count()` and `Statgrab::processCount()` took 178 µs instead of 626 µs (median of 21 runs of 1,000 calls, Linux x86-64, Intel Xeon @ 2.30GHz).
- Bundled libstatgrab on Linux and Cygwin parses the aggregate CPU and first
  interrupt, context-switch and soft-interrupt counters directly when they
  use whitespace-delimited unsigned decimal fields of up to 19 digits.
  On Linux x86-64 (AMD EPYC 9V74), `sg_cpu_totals()` fell from 7.17 to
  6.31 µs per live poll. Unusual rows still use the original parser.
- Bundled libstatgrab scans only the needed memory and swap rows in `/proc/meminfo` on Linux and Cygwin. On Linux x86-64, `sg_memory_stats()` fell from 9.18 to 4.68 µs and `sg_swap_stats()` from 5.18 to 3.98 µs per poll. Counters are unchanged.
- Bundled libstatgrab reads Linux disk counters faster by scanning ordinary
  `/proc/diskstats` rows directly. Device names and byte counts are unchanged.
- Bundled libstatgrab on Linux skips copying mount strings and resolving
  device paths for mounts excluded by the filesystem filter. With 10 ext4
  mounts selected out of 59, `sg_fs_stats()` took 59.62 µs instead of
  91.98 µs on AMD EPYC 9V74 Linux x86-64 (PHP 8.4.28). Mount records are
  unchanged; a poll selecting all mounts showed no clear gain.
- When returning disk I/O rows, `sg_diskio_stats()`, `sg_diskio_stats_diff()`
  and `Statgrab::disks()` share the three field names within each result.
  A 29-device totals poll used 13,272 instead of 16,184 bytes of peak PHP
  memory on Linux x86-64 (AMD EPYC 9V74, PHP 8.4.28, bundled libstatgrab).
- `sg_network_stats()`, `sg_network_stats_diff()` and `Statgrab::network()`
  share field names across interface I/O rows in each result. A replay of
  128 interface totals used 60,800 instead of 102,456 bytes of incremental
  peak PHP memory on AMD EPYC 9V74 Linux x86-64 (PHP 8.4.28, bundled
  libstatgrab). Row keys and counters are unchanged.
- Bundled libstatgrab scans ordinary Linux `/proc/net/dev` rows directly.
  On x86-64, network totals went from 18.81 to 5.02 µs per call and diffs
  from 22.23 to 6.12 µs with one interface. On a 128-interface replay, totals
  went from 1,042 to 49 µs and diffs from 1,110 to 104 µs. Interface names
  and counters are unchanged.
- `sg_fs_stats()` and `Statgrab::filesystems()` reuse field names across
  mount rows in each result. Peak PHP memory for a 59-mount poll fell
  from 133,080 to 89,464 bytes on Linux x86-64 (AMD EPYC 9V74, PHP 8.4.28,
  bundled libstatgrab). Row keys and values are unchanged.

- Bundled libstatgrab checks field names before parsing numbers when reading
  Linux or Cygwin paging counters from `/proc/vmstat`. On Linux x86-64,
  `Statgrab::pages()` fell from 14.00 to 8.45 µs per poll and
  `Statgrab::pages(true)` fell from 14.41 to 8.23 µs per poll.
- `sg_process_stats()` and `Statgrab::processes()` reuse field names across
  rows in each result. A 69-process poll used 160,160 bytes of peak PHP
  memory before and 105,216 bytes after on Linux x86-64 (AMD EPYC 9V74,
  PHP 8.4.28, bundled libstatgrab). Row keys and values are unchanged.
- `sg_user_stats()` and `Statgrab::users()` share field names across login
  rows in each result. Polling 128 replayed login records used 70,368 instead
  of 102,944 bytes of incremental peak PHP memory on AMD EPYC 9V74 Linux
  x86-64 (PHP 8.4.28, external libstatgrab 0.92.1). Rows are unchanged.
- `sg_user_stats()` and `Statgrab::users()` reuse either of the two most
  recently used nonempty login names and hostnames, in separate caches within
  one result. Replaying 128 login records with alternating accounts and
  bastion hosts and distinct terminals used 59,304 instead of 70,080 bytes of
  incremental peak PHP memory (AMD EPYC 9V74 Linux x86-64, PHP 8.4.28,
  external-link build using the bundled libstatgrab 0.92.2 sources as a
  shared library). With grouped login records, incremental peak PHP memory
  fell from 70,368 to 59,640 bytes. Rows are unchanged.
- `sg_network_iface_stats()` and `Statgrab::interfaces()` share field names
  across interface rows in each result. A replay of 128 interfaces used
  61,656 instead of 81,976 bytes of incremental peak PHP memory on AMD EPYC
  9V74 Linux x86-64 (PHP 8.4.28, external libstatgrab 0.92.1).
  Field order and values are unchanged.

## [2.3.3] - 2026-11-27

### Security

- Bundled libstatgrab: `sg_network_stats_diff()` and `sg_diskio_stats_diff()` (and `Statgrab::network(true)` / `Statgrab::disks(true)`) used freed memory after a poll that found no interfaces or disks, or failed to read them, and wrote past a heap buffer when the count then grew from zero to one. Fixed by updating to libstatgrab 0.92.2 (GHSA-89gf-hjq6-43hf, GHSA-p29q-x496-4gjf).

### Changed

- Bundled libstatgrab is now 0.92.2. The four local patches it released upstream are dropped; four local-only patches remain.
- Bundled libstatgrab: a diff call whose counter refresh fails now returns the error instead of a diff against the cleared sample, and the next call returns totals, as a first call does.

## [2.3.2] - 2026-11-20

### Fixed

- ZTS: an `sg_fs_stats()` call stalled on a hung mount no longer blocks other threads' `sg_fs_stats()` and `sg_valid_filesystems()` calls on glibc; `sg_set_valid_filesystems()` still waits for it.
- ZTS: a thread that used statgrab no longer crashes on exit when the host unloaded the extension first; libphp and the extension still unload normally.
- `sg_error_details()` no longer reports an error from an earlier request on the same thread, including an earlier HTTP request in FrankenPHP worker mode.
- Bundled libstatgrab: `sg_fs_stats()` now reports a mount-table open failure instead of `no error (code 0)`.
- Bundled libstatgrab: with PHP linked against oniguruma (the official Docker `php` images), `sg_network_stats()` returned no rows and the default filesystem filter was empty; libstatgrab now always uses glibc's regex.
- PHP 8.5.12+ and 8.6: a stat call whose result outgrows `memory_limit` now ends with the usual memory-limit fatal error instead of the process exiting with status 137.

## [2.3.1] - 2026-10-14

### Security

- Bundled libstatgrab: a process whose command line starts with crafted bytes could make `sg_process_stats()` and `sg_process_count()` (and `Statgrab::processes()` / `Statgrab::processCount()`) read and write past a heap buffer on Linux. Carried as a local patch from libstatgrab/libstatgrab#146.

## [2.3.0] - 2026-10-13

### Changed

- `proc_title` in `sg_process_stats()` rows is now capped at 4096 bytes, cut on a UTF-8 boundary, so processes run by other local users with very large argument lists can no longer exhaust `memory_limit`.

### Fixed

- Bundled build: `make clean` followed by `make` silently linked the system libstatgrab instead of the bundled copy, dropping its local patches. The bundled archive is now linked by path, and `make` fails with instructions if it is missing.
- Bundled libstatgrab: `session_id` in `sg_process_stats()` rows returned uninitialised heap bytes on Linux; it is now 0. Carried as a local patch from libstatgrab/libstatgrab#147.
- Bundled libstatgrab: two undefined signed shifts (the `BIT_*` bitmap macros and the ethtool link-speed decode) no longer trip UBSan.
- `sg_process_stats()` and `sg_valid_filesystems()` no longer leak libstatgrab's result buffer when a `memory_limit` error interrupts building the array.
- Disk and network results preserve every row when numeric device/interface names collide with earlier names or fallback keys, including after a name fills `PHP_INT_MAX`.
- CPU percentage samples return `0.0` instead of non-finite values when consecutive diff samples contain no CPU ticks, keeping both APIs safe to JSON-encode.
- Custom-prefix configure checks now reject a libstatgrab library missing `sg_get_error_details` even when its header declares the API, preventing an extension with an unresolved required symbol.
- `./configure --with-statgrab=<prefix>` ran its libstatgrab header and link checks against the system paths instead of the given prefix, so a valid custom install failed unless CPPFLAGS and LDFLAGS were set by hand; the checks now use the prefix and `--with-libdir`.
- `sg_process_stats()` reports `cpu_percent` as `0.0` instead of NaN, infinity, or a negative value for processes younger than one second on Linux, and `SG_PS_SORT_CPU` ordering no longer breaks on those rows.

### Security

- Under a threaded (ZTS) SAPI, concurrent `sg_fs_stats()`, `sg_valid_filesystems()`, and `sg_set_valid_filesystems()` calls (and their `Statgrab` methods) could use freed memory or double free libstatgrab's process-wide valid-filesystems list. These calls are now serialized across threads.
- Bundled libstatgrab: the network and disk diff getters (`sg_network_stats_diff()`, `sg_diskio_stats_diff()`, and `Statgrab::network(true)` / `Statgrab::disks(true)`) read and wrote past a stack buffer when the number of interfaces or disks dropped across a multiple of 32 between calls. Carried as a local patch from libstatgrab/libstatgrab#148.

## [2.2.2] - 2026-09-03

### Fixed

- Stub-declared `Statgrab::ERROR_UNSUPPORTED` was 41 (`SG_ERROR_MACHCALL`); now 44 to match libstatgrab's `sg_error` enum, with all ERROR_* constant values pinned by test.
- Duplicate device/interface names in diskio, network, and iface results no longer overwrite the earlier row; collisions fall back to numeric keys.
- `sg_error_details()` always returned false; it now returns the code/errno/message/arg array when a libstatgrab error is pending.
- `sg_process_stats()` with a sort mode sorted libstatgrab's shared vector in place; it now sorts a caller-owned copy.
- `sg_process_stats()` with a negative limit silently returned every process; it now throws a ValueError (0 still means all).
- Cold `sg_cpu_percent_usage()` diff-source calls returned false with a misleading "no error" warning; they now return the first sample row.
- `Statgrab::cpu()` reflection showed a bare 0 default; it now shows `Statgrab::CPU_PERCENT_ENTIRE`.
- A failed initial `sg_snapshot()` at startup now emits a notice naming the libstatgrab error instead of failing silently far from the cause.

## [2.2.1] - 2026-07-03

### Fixed
- Build on PHP 8.0: the `ZEND_ACC_NOT_SERIALIZABLE` guard is now gated to 8.1+ where the flag exists.
- Free the CPU-percent result buffer on the zero-entries early return in `Statgrab::cpu()`.
- Bundled-build instructions now pass `--with-pic`; without it the static libstatgrab failed to link into the extension on x86_64.
- Register the `Statgrab` class and `SG_*` constants even when `sg_init()` fails, so a libstatgrab init error no longer leaves the class and constants missing while the procedural functions stay live.

### Security
- Harden the object boundary: reject embedded NUL bytes in `setValidFilesystems()`, use overflow-safe allocation for the filesystem array on 32-bit, and mark `Statgrab` non-serializable to close a future type-confusion surface.

## [2.2.0] - 2026-04-27

### Added

- Vendored libstatgrab 0.92.1 source tree under `vendor/libstatgrab/`,
  carrying one local patch (LGPL 2.1+, source-reviewable, with full
  diff under `vendor/libstatgrab/patches/`).
- `--with-statgrab=bundled` configure option. Statically links the
  patched libstatgrab into the extension `.so`, removing the runtime
  `libstatgrab.so` dependency and shipping the leak fix without
  waiting on system packages. Pre-build the lib first
  (`(cd vendor/libstatgrab && ./configure --enable-static --disable-shared --without-ncurses --with-pic && make)`),
  then `./configure --with-statgrab=bundled`. System libstatgrab
  remains the default.
- `LICENSE.libstatgrab` (LGPL 2.1 text) at the repo root, sitting next
  to our PHP-3.01 `LICENSE`. Two licenses, neither infects the other:
  the libstatgrab tree under `vendor/` stays LGPL, our extension code
  stays PHP-3.01.
- PIE install support: `composer.json` declares `type: php-ext`
  with the full `php-ext` block (configure options, NTS support flag),
  so `pie install iliaal/statgrab` works once the package is registered
  on Packagist. PECL `pecl install statgrab` continues to work
  unchanged.

### Fixed

- libstatgrab leak at process exit: `sg_destroy_globals` walked the
  component table with `size_t i = lengthof(comp_info) - 1; while (i--)`,
  starting body iterations at `i = N-2` so the last component
  (`sg_user_init`) never had its `cleanup_fn` invoked. Net effect:
  the user-stats vector and every owned string (login_name, device,
  hostname, record_id) leaked at every process exit, ~1.1 KB. Patch
  shipped as `vendor/libstatgrab/patches/0001-fix-sg-destroy-globals-off-by-one.patch`
  and submitted upstream.
- Our own leak: `sg_get_cpu_percents_r` returns owned memory; we
  weren't calling `sg_free_stats_buf` on it. 144 bytes per call to
  `sg_cpu_percent_usage()` /  `Statgrab::cpu()`. Now freed.

### Changed

- Tests no longer require `ASAN_OPTIONS=detect_leaks=0` when run
  against the bundled libstatgrab. The env var is still set in
  `.release-config` and CI for safety against system libstatgrab
  shipping the unpatched library.

[Unreleased]: https://github.com/iliaal/statgrab/compare/2.4.0...HEAD
[2.4.0]: https://github.com/iliaal/statgrab/releases/tag/2.4.0
[2.3.3]: https://github.com/iliaal/statgrab/releases/tag/2.3.3
[2.3.2]: https://github.com/iliaal/statgrab/releases/tag/2.3.2
[2.3.1]: https://github.com/iliaal/statgrab/releases/tag/2.3.1
[2.3.0]: https://github.com/iliaal/statgrab/releases/tag/2.3.0
[2.2.2]: https://github.com/iliaal/statgrab/releases/tag/2.2.2
[2.2.1]: https://github.com/iliaal/statgrab/releases/tag/2.2.1
[2.2.0]: https://github.com/iliaal/statgrab/releases/tag/2.2.0

## [2.1.0] - 2026-04-27

Feature-additive, BC-preserving. Exposes libstatgrab 0.92 features that
2.0.0 left out.

### Added

- `sg_valid_filesystems()` / `Statgrab::validFilesystems()` query the
  list of fs types libstatgrab considers "real" (the default ~39-entry
  Linux list excludes nothing automatic, callers can narrow it).
- `sg_set_valid_filesystems(array)` / `Statgrab::setValidFilesystems()`
  override that list. Subsequent `sg_fs_stats()` calls only return
  mounts whose `fs_type` is in the configured set. Throws `TypeError`
  on a non-string array entry.
- `sg_snapshot()` / `Statgrab::snapshot()` re-seed libstatgrab's
  internal counters explicitly. Useful before a sliding-window cpu /
  diff sample in a long-running worker.
- `sg_error_details()` / `Statgrab::errorDetails()` return the
  libstatgrab error code, message, errno, and arg as an array (or
  `false` if no error pending). Pair with the `false` return from any
  stat function for a richer diagnostic.
- `sg_cpu_percent_usage(int $source = Statgrab::CPU_PERCENT_ENTIRE)`
  / `Statgrab::cpu(int $source = ...)` let callers choose between
  `CPU_PERCENT_ENTIRE` (cumulative since boot, default), `LAST_DIFF`
  (since previous internal snapshot), and `NEW_DIFF` (since this call).
  The default keeps the 2.0 behavior.
- New struct fields exposed in returns:
  - `sg_memory_stats`, `sg_load_stats`, `sg_swap_stats`: `systime`
  - `sg_process_stats`: `context_switches`,
    `voluntary_context_switches`, `involuntary_context_switches`,
    `systime`
- New class constants:
  - `Statgrab::CPU_PERCENT_ENTIRE | LAST_DIFF | NEW_DIFF`
  - `Statgrab::HOST_STATE_UNKNOWN | PHYSICAL | VIRTUAL_MACHINE |
    PARAVIRTUAL_MACHINE | HARDWARE_VIRTUALIZED` interpret the
    `host_state` field on `sg_general_stats()`.
  - `Statgrab::FS_UNKNOWN | REGULAR | SPECIAL | LOOPBACK | REMOTE |
    LOCAL | ALLTYPES`: bitmask values for the `device_type` field on
    `sg_fs_stats()`.
  - `Statgrab::ERROR_NONE | INVALID_ARGUMENT | OPEN | OPENDIR |
    PERMISSION | UNSUPPORTED`: common libstatgrab error codes to
    match on.

[2.1.0]: https://github.com/iliaal/statgrab/releases/tag/2.1.0

## [2.0.0] - 2026-04-27

Full modernization of the 2006 PECL release. PHP 8.0–8.5 floor,
libstatgrab 0.92+ floor.

### Added

- `Statgrab` final class with method-style accessors (`->cpu()`,
  `->cpuStats()`, `->cpuDiff()`, `->disks(bool $diff = false)`,
  `->filesystems()`, `->host()`, `->load()`, `->memory()`, `->swap()`,
  `->network(bool $diff = false)`, `->pages(bool $diff = false)`,
  `->processes(?int $sort = null, int $limit = 0)`, `->processCount()`,
  `->users()`, `->interfaces()`).
- Class constants `Statgrab::DUPLEX_FULL/HALF/UNKNOWN`,
  `Statgrab::SORT_NAME/PID/UID/GID/SIZE/RES/CPU/TIME`,
  `Statgrab::STATE_RUNNING/SLEEPING/STOPPED/ZOMBIE/UNKNOWN`.
- `sg_general_stats()`: new fields `bitwidth`, `host_state`, `ncpus`,
  `maxcpus`, `systime` (in addition to the 2006 set).
- `sg_cpu_totals()` / `sg_cpu_diff()`: new fields `context_switches`,
  `voluntary_context_switches`, `involuntary_context_switches`,
  `syscalls`, `interrupts`, `soft_interrupts`.
- `sg_fs_stats()`: new fields `device_canonical`, `device_type`, `free`,
  `systime`.
- `sg_network_iface_stats()`: new fields `factor`, `systime`.
- `sg_process_count()`: new fields `unknown`, `systime`.
- `sg_process_stats()`: new field `session_id`.
- `MSHUTDOWN` calls `sg_shutdown()` (the 2006 release leaked init state).

### Changed

- PHP floor is 8.0+. PHP 4/5/7 are not supported.
- libstatgrab floor is 0.92+. The conditional `HAVE_OLD_STATGRAB`
  paths are gone.
- All number-of-bytes fields now return `int` instead of `string`.
  In 2006 we formatted them via `snprintf("%lld")` because PHP couldn't
  represent 64-bit ints on 32-bit platforms; on a modern 64-bit build
  `zend_long` covers TB/PB just fine. Callers comparing string totals
  will break.
- `sg_user_stats()` now returns an array of per-user records with
  fields `login_name`, `device`, `hostname`, `pid`, `login_time`,
  `record_id`, `systime`. The 2006 release returned a flat array of
  username strings derived from `name_list`; libstatgrab no longer
  exposes that field.
- `config.m4` resolves libstatgrab via `pkg-config` first, falling back
  to the legacy include/lib path probe. `--with-statgrab=DIR` still
  works.
- `php_statgrab.h` no longer ships `PHP_FUNCTION` declarations; they
  live in `statgrab_arginfo.h` (generated from `statgrab.stub.php`).
- Errors from libstatgrab now emit `E_WARNING` with both a code and a
  string from `sg_str_error`. The 2006 release used `%d: %s`; the new
  format reads `libstatgrab: <reason> (code N)`.
- `sg_drop_privileges()` failure now emits `E_NOTICE` instead of
  aborting via `E_ERROR`. The 2006 path was a hard kill on systems
  where the binary had no setuid bit to drop.
- `sg_cpu_percent_usage()` now samples cpu_stats and computes percents
  via `sg_get_cpu_percents_r` to avoid the NULL-on-first-call behavior
  of `sg_get_cpu_percents()` in 0.92.

### Fixed

- `sg_page_stats()` and `sg_page_stats_diff()` were swapped in the
  2006 release: `sg_page_stats` returned diff-since-last-call data and
  `sg_page_stats_diff` returned cumulative-since-boot. Now correct.
- `sg_process_stats()` fields `gid` / `egid` returned `uid` / `euid`
  in 2006. Now report the actual gid and egid.
- `add_assoc_*_ex` calls passed `sizeof("key")` (including NUL) as the
  key length, putting trailing NUL bytes into the array key. Now use
  `sizeof("key") - 1`.
- `MAKE_STD_ZVAL` and the `int dup` 4th arg of `add_assoc_string` (both
  removed in PHP 7) replaced with stack zvals and the modern signatures.
- `sg_user_stats` no longer uses the removed `php_explode` zval-arg
  signature.
- All `TSRMLS_CC` / `TSRMLS_DC` macros removed (PHP 8 dropped them).

### Removed

- The conditional `HAVE_OLD_STATGRAB` / `HAVE_STATGRAB_09` build paths.
  Anything older than 0.92 is no longer supported.

### Known issues

- libstatgrab 0.92.1 leaks ~1KB of internal state on process exit
  (Ubuntu jammy package, not fixed upstream as of this writing). Not
  a per-call leak; harmless in practice. Tests run with
  `ASAN_OPTIONS=detect_leaks=0` to keep CI green.

[2.0.0]: https://github.com/iliaal/statgrab/releases/tag/2.0.0
