/* Exercise bundled memory/swap reads against the same fixed meminfo rows. */
#define _GNU_SOURCE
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

FILE *__real_fopen(const char *path, const char *mode);

FILE *__wrap_fopen(const char *path, const char *mode)
{
	if (strcmp(path, "/proc/meminfo") == 0)
		return fmemopen(snapshot, strlen(snapshot), mode);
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

	sg_shutdown();
	if (!bad)
		puts("PASS: bundled meminfo readers preserve memory and swap results");
	return bad;
}
