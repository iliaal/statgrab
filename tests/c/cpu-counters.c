/* Exercise the public CPU collector with deterministic Linux /proc/stat rows. */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <statgrab.h>

static const char *sample;
static unsigned scans;

FILE *__real_fopen(const char *path, const char *mode);

FILE *__wrap_fopen(const char *path, const char *mode)
{
	if (strcmp(path, "/proc/stat") == 0) {
		return fmemopen((void *)sample, strlen(sample), mode);
	}
	return __real_fopen(path, mode);
}

int CPU_SCANF_WRAPPER(const char *line, const char *format, ...)
{
	va_list args;
	int parsed;
	++scans;
	va_start(args, format);
	parsed = vsscanf(line, format, args);
	va_end(args);
	return parsed;
}

int main(int argc, char **argv)
{
	const int legacy = argc == 2 && strcmp(argv[1], "--legacy") == 0;
	static const struct {
		const char *label, *input;
		unsigned long long user, iowait, interrupts, ctxt, softirq;
		unsigned fast_scans, legacy_scans;
		int error;
	} cases[] = {
		{"ordinary aggregate, not cpu0",
		 "cpu  11 2 13 31 17 0 0\ncpu0 888 0 321 7 37\nintr 43 8\n"
		 "ctxt\t47\nsoftirq 53 5\n", 11, 17, 43, 47, 53, 0, 4, 0},
		{"four aggregate fields", "cpu 11 2 13 31\nintr 43\nctxt 47\nsoftirq 53\n",
		 11, 0, 43, 47, 53, 1, 4, 0},
		{"wide fields", "cpu 9999999999999999999 2 13 31 00000000000000000017\n"
		 "intr 43\nctxt 18446744073709551615\nsoftirq 53\n",
		 9999999999999999999ULL, 17, 43, 18446744073709551615ULL, 53, 2, 4, 0},
		{"unusual syntax", "cpu 11 +2 13 31 17\nintr \v43\nctxt 47trail\nsoftirq +53\n",
		 11, 17, 43, 47, 53, 4, 4, 0},
		{"missing counter", "cpu 11 2 13 31 17\nintr 43\nctxt \nsoftirq 53\n",
		 0, 0, 0, 0, 0, 1, 3, 1},
	};
	int failed = 0;
	if (sg_init(1) != SG_ERROR_NONE) {
		fputs("FAIL: sg_init\n", stderr);
		return 1;
	}
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
		sample = cases[i].input;
		scans = 0;
		size_t count = 0;
		const sg_cpu_stats *row = sg_get_cpu_stats(&count);
		int valid = cases[i].error
		    ? row == NULL && sg_get_error() == SG_ERROR_PARSE
		    : row && count == 1 && row->user == cases[i].user && row->nice == 2
		      && row->kernel == 13 && row->idle == 31 && row->iowait == cases[i].iowait
		      && row->total == cases[i].user + 46 && row->interrupts == cases[i].interrupts
		      && row->context_switches == cases[i].ctxt && row->soft_interrupts == cases[i].softirq;
		unsigned expected = legacy ? cases[i].legacy_scans : cases[i].fast_scans;
		if (!valid || scans != expected) {
			fprintf(stderr, "FAIL: %s (result match: %d, scanf calls: %u vs %u)\n",
				cases[i].label, valid, scans, expected);
			failed = 1;
		}
	}
	sg_shutdown();
	if (!failed) {
		puts("PASS: Linux CPU aggregate and interrupt counters use the expected parser");
	}
	return failed;
}
