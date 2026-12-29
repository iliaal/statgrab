/* Exercise bundled memory/swap reads against the same fixed meminfo rows. */
#define _GNU_SOURCE
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <statgrab.h>

#define OTHER "MemAvailable: 4096 kB\n"
static char meminfo[] =
	"MemTotal: 8192 kB\n"
	"MemFree: unknown kB\n"
	"Cached: 256 kB\n"
	OTHER
	"SwapFree: unavailable kB\n"
	"SwapTotal:\t1024 kB\n"
	"MemFree: 128 kB\n"
	"SwapFree: 512 kB\n"
	"SwapTotal: 2048 kB\n"
	"Cached: 512 kB\n";
static char missing_swap[] = "SwapTotal: 1024 kB\n" OTHER;
static char *snapshot = meminfo;
static unsigned other_scans;
static size_t fault_at, offset;
static int inject_error, fault_reads, fault_closes;

static ssize_t read_meminfo(void *cookie, char *buffer, size_t size)
{
	(void)cookie;
	if (offset >= fault_at) {
		++fault_reads;
		errno = EIO;
		return -1;
	}
	if (size > fault_at - offset)
		size = fault_at - offset;
	memcpy(buffer, snapshot + offset, size);
	offset += size;
	return (ssize_t)size;
}

/* fmemopen(buffer, 0, "r") is rejected on some libc versions.
 * Model a successful open followed by clean EOF explicitly. */
static ssize_t read_empty_meminfo(void *cookie, char *buffer, size_t size)
{
	(void)cookie;
	(void)buffer;
	(void)size;
	return 0;
}

static int close_meminfo(void *cookie)
{
	(void)cookie;
	++fault_closes;
	/* The error must be saved before closing the stream. */
	errno = EINVAL;
	return 0;
}

FILE *__real_fopen(const char *path, const char *mode);

FILE *__wrap_fopen(const char *path, const char *mode)
{
	if (strcmp(path, "/proc/meminfo") == 0) {
		if (inject_error) {
			cookie_io_functions_t io = { .read = read_meminfo, .close = close_meminfo };
			offset = 0;
			return fopencookie(NULL, mode, io);
		}
		if (*snapshot == '\0') {
			cookie_io_functions_t io = { .read = read_empty_meminfo };
			return fopencookie(NULL, mode, io);
		}
		return fmemopen(snapshot, strlen(snapshot), mode);
	}
	return __real_fopen(path, mode);
}

int MEMINFO_SCANF_WRAPPER(const char *line, const char *format, ...)
{
	if (strcmp(line, OTHER) == 0)
		++other_scans;
	va_list args;
	va_start(args, format);
	int parsed = vsscanf(line, format, args);
	va_end(args);
	return parsed;
}

static int check_failure(const char *tag, const void *stats, size_t count)
{
	sg_error_details error = {0};
	sg_get_error_details(&error);
	if (stats || count != 0 || error.error != SG_ERROR_PARSE
	    || error.errno_value != EIO || !error.error_arg
	    || strcmp(error.error_arg, "/proc/meminfo") != 0
	    || fault_reads != 1 || fault_closes != 1) {
		fprintf(stderr, "FAIL: %s: expected EIO, no partial sample, one close (count=%zu, error=%d, errno=%d, reads=%d, closes=%d)\n",
			tag, count, error.error, error.errno_value, fault_reads, fault_closes);
		return 1;
	}
	return 0;
}

static int check_faults(void)
{
	static char complete[] = "MemTotal: 8192 kB\nMemFree: 128 kB\nCached: 512 kB\nSwapTotal: 1024 kB\nSwapFree: 512 kB\n";
	const size_t limits[] = {0, strlen("MemTotal: 8192 kB\n"),
		strlen("MemTotal: 8192 kB\nMemFree: 128 kB\nCached: 512 kB\n"),
		sizeof(complete) - 1};
	int bad = 0;
	snapshot = complete;
	for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); ++i) {
		for (int reentrant = 0; reentrant <= 1; ++reentrant) {
			size_t count = 99;
			sg_mem_stats *previous = sg_get_mem_stats(&count);
			if (!previous || count != 1) return 1;
			sg_mem_stats saved = *previous;
			fault_at = limits[i];
			fault_reads = fault_closes = 0;
			inject_error = 1;
			sg_mem_stats *memory = reentrant ? sg_get_mem_stats_r(&count) : sg_get_mem_stats(&count);
			bad |= check_failure("memory", memory, count);
			if (previous->total != saved.total || previous->free != saved.free ||
			    previous->cache != saved.cache || previous->used != saved.used) {
				fputs("FAIL: memory I/O error replaced previous sample\n", stderr);
				bad = 1;
			}
			if (reentrant && memory)
				sg_free_mem_stats(memory);

			inject_error = 0;
			memory = reentrant ? sg_get_mem_stats_r(&count) : sg_get_mem_stats(&count);
			if (!memory || count != 1 || memory->total != 8192 * 1024ULL ||
			    memory->free != 640 * 1024ULL || memory->cache != 512 * 1024ULL ||
			    memory->used != 7552 * 1024ULL) {
				fputs("FAIL: memory recovery\n", stderr);
				bad = 1;
			}
			if (reentrant && memory)
				sg_free_mem_stats(memory);
		}
	}
	/* Stop after a valid SwapTotal but before SwapFree, or even earlier. */
	const size_t swap_limits[] = {0, sizeof(complete) - 1 - strlen("SwapFree: 512 kB\n")};
	for (size_t i = 0; i < sizeof(swap_limits) / sizeof(swap_limits[0]); ++i) {
		for (int reentrant = 0; reentrant <= 1; ++reentrant) {
			size_t count = 99;
			sg_swap_stats *previous = sg_get_swap_stats(&count);
			if (!previous || count != 1) return 1;
			sg_swap_stats saved = *previous;
			fault_at = swap_limits[i];
			fault_reads = fault_closes = 0;
			inject_error = 1;
			sg_swap_stats *swap = reentrant ? sg_get_swap_stats_r(&count) : sg_get_swap_stats(&count);
			bad |= check_failure("swap", swap, count);
			if (previous->total != saved.total || previous->free != saved.free ||
			    previous->used != saved.used) {
				fputs("FAIL: swap I/O error replaced previous sample\n", stderr);
				bad = 1;
			}
			if (reentrant && swap)
				sg_free_swap_stats(swap);

			/* A swap poll stops after both counters: no extra read is needed. */
			fault_at = sizeof(complete) - 1;
			fault_reads = fault_closes = 0;
			swap = reentrant ? sg_get_swap_stats_r(&count) : sg_get_swap_stats(&count);
			if (!swap || count != 1 || swap->total != 1024 * 1024ULL ||
			    swap->free != 512 * 1024ULL || swap->used != 512 * 1024ULL ||
			    fault_reads != 0 || fault_closes != 1) {
				fputs("FAIL: swap recovery/early exit\n", stderr);
				bad = 1;
			}
			if (reentrant && swap)
				sg_free_swap_stats(swap);
			inject_error = 0;
		}
	}
	return bad;
}

/* Clean EOF with missing counters must not recycle byte-valued data
 * from a previous borrowed poll. Repeated swap keys do not fill two slots. */
static int check_incomplete(void)
{
	static char valid[] = "MemTotal: 8192 kB\nMemFree: 128 kB\nCached: 512 kB\nSwapTotal: 1024 kB\nSwapFree: 512 kB\n";
	static char *missing_mem[] = {
		"",
		"MemFree: 128 kB\nCached: 512 kB\n",
		"MemTotal: 8192 kB\nCached: 512 kB\n",
		"MemTotal: 8192 kB\nMemFree: 128 kB\n",
		"MemTotal: invalid kB\nMemFree: 128 kB\nCached: 512 kB\n",
		"MemTotal: 8192 kB\nMemFree: invalid kB\nCached: 512 kB\n",
		"MemTotal: 8192 kB\nMemFree: 128 kB\nCached: invalid kB\n"
	};
	static char *missing_swap[] = {
		"",
		"SwapTotal: 1024 kB\n",
		"SwapFree: 512 kB\n",
		"SwapTotal: 1024 kB\nSwapTotal: 2048 kB\n",
		"SwapFree: 512 kB\nSwapFree: 256 kB\n",
		"SwapTotal: invalid kB\nSwapFree: 512 kB\n",
		"SwapFree: invalid kB\nSwapTotal: 1024 kB\n"
	};
	static char repeated_swap[] = "SwapTotal: 1024 kB\nSwapTotal: 2048 kB\nSwapFree: 512 kB\nSwapFree: 256 kB\n";
	static char reverse_swap[] = "SwapFree: 512 kB\nSwapFree: 256 kB\nSwapTotal: 1024 kB\n";
	int bad = 0;
	for (int reentrant = 0; reentrant <= 1; ++reentrant) {
		for (size_t i = 0; i < sizeof(missing_mem) / sizeof(missing_mem[0]); ++i) {
			size_t count = 99;
			snapshot = valid;
			sg_mem_stats *previous = sg_get_mem_stats(&count);
			if (!previous || count != 1) return 1;
			sg_mem_stats saved = *previous;
			snapshot = missing_mem[i];
			sg_mem_stats *m = reentrant ? sg_get_mem_stats_r(&count) : sg_get_mem_stats(&count);
			if (m || count != 0 || sg_get_error() != SG_ERROR_PARSE) {
				fprintf(stderr, "FAIL: incomplete memory %zu/%d (count=%zu)\n", i, reentrant, count);
				bad = 1;
			}
			if (reentrant && m) sg_free_mem_stats(m);
			if (previous->total != saved.total || previous->free != saved.free ||
			    previous->cache != saved.cache || previous->used != saved.used) {
				fputs("FAIL: incomplete memory overwrote previous sample\n", stderr);
				bad = 1;
			}
		}
		for (size_t i = 0; i < sizeof(missing_swap) / sizeof(missing_swap[0]); ++i) {
			size_t count = 99;
			snapshot = valid;
			sg_swap_stats *previous = sg_get_swap_stats(&count);
			if (!previous || count != 1) return 1;
			sg_swap_stats saved = *previous;
			snapshot = missing_swap[i];
			sg_swap_stats *s = reentrant ? sg_get_swap_stats_r(&count) : sg_get_swap_stats(&count);
			if (s || count != 0 || sg_get_error() != SG_ERROR_PARSE) {
				fprintf(stderr, "FAIL: incomplete swap %zu/%d (count=%zu)\n", i, reentrant, count);
				bad = 1;
			}
			if (reentrant && s) sg_free_swap_stats(s);
			if (previous->total != saved.total || previous->free != saved.free ||
			    previous->used != saved.used) {
				fputs("FAIL: incomplete swap overwrote previous sample\n", stderr);
				bad = 1;
			}
		}
		char *complete[] = { repeated_swap, reverse_swap, valid };
		unsigned long long totals[] = { 2048, 1024, 1024 }, frees[] = { 512, 256, 512 };
		for (size_t i = 0; i < sizeof(complete) / sizeof(complete[0]); ++i) {
			size_t count = 99;
			snapshot = complete[i];
			sg_swap_stats *s = reentrant ? sg_get_swap_stats_r(&count) : sg_get_swap_stats(&count);
			if (!s || count != 1 || s->total != totals[i] * 1024 ||
			    s->free != frees[i] * 1024 || s->used != (totals[i] - frees[i]) * 1024) {
				fprintf(stderr, "FAIL: distinct swap rows %zu/%d\n", i, reentrant);
				bad = 1;
			}
			if (reentrant && s) sg_free_swap_stats(s);
		}
	}
	return bad;
}

int main(int argc, char **argv)
{
	int check_path = argc < 2 || strcmp(argv[1], "--values-only") != 0;
	size_t count = 0;
	int bad = 0;

	if (sg_init(1) != SG_ERROR_NONE) {
		fputs("FAIL: sg_init\n", stderr);
		return 1;
	}

	const sg_mem_stats *memory = sg_get_mem_stats(&count);
	if (!memory || count != 1 || memory->total != 8192 * 1024ULL ||
	    memory->free != (128 + 512) * 1024ULL || memory->cache != 512 * 1024ULL ||
	    memory->used != (8192 - 128 - 512) * 1024ULL) {
		fputs("FAIL: memory totals, free plus cache, or duplicate cache row\n", stderr);
		bad = 1;
	}
	if (check_path && other_scans != 0) {
		fputs("FAIL: memory reader scanned an unrelated row\n", stderr);
		bad = 1;
	}

	other_scans = 0;
	const sg_swap_stats *swap = sg_get_swap_stats(&count);
	if (!swap || count != 1 || swap->total != 1024 * 1024ULL ||
	    swap->free != 512 * 1024ULL || swap->used != 512 * 1024ULL) {
		fputs("FAIL: swap totals, malformed row or early exit\n", stderr);
		bad = 1;
	}
	if (check_path && other_scans != 0) {
		fputs("FAIL: swap reader scanned an unrelated row\n", stderr);
		bad = 1;
	}

	snapshot = missing_swap;
	if (sg_get_swap_stats(&count) != NULL || sg_get_error() != SG_ERROR_PARSE) {
		fputs("FAIL: missing SwapFree did not report SG_ERROR_PARSE\n", stderr);
		bad = 1;
	}

	bad |= check_faults();
	bad |= check_incomplete();
	sg_shutdown();
	if (!bad)
		puts("PASS: bundled meminfo readers preserve memory and swap results");
	return bad;
}
