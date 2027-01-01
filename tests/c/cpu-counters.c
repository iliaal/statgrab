/* Exercise the public CPU collector, diff and percentages with deterministic
 * Linux /proc/stat rows. */
#define _GNU_SOURCE
#include <math.h>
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

typedef struct {
	unsigned long long user, nice, kernel, idle, iowait;
} ticks;

/* A percentage of no ticks at all is 0 / 0. */
static int percent_is(double got, unsigned long long part, unsigned long long total)
{
	return total ? isfinite(got) && got == (double)part / (double)total * 100 : isnan(got);
}

/* Each sample is compared with the one before it. */
static int check_diffs(void)
{
	static const struct {
		const char *label;
		ticks now, want;
	} steps[] = {
		{"every field rises", {110, 12, 53, 1040, 205}, {10, 2, 3, 40, 5}},
		{"no field changes", {110, 12, 53, 1040, 205}, {0, 0, 0, 0, 0}},
		{"iowait drops by one", {120, 12, 60, 1123, 204}, {10, 0, 7, 83, 0}},
		{"iowait drops below the other ticks", {121, 12, 60, 1123, 4}, {1, 0, 0, 0, 0}},
		{"idle drops by one", {126, 13, 64, 1122, 14}, {5, 1, 4, 0, 10}},
		{"idle drops by more than the rest rise", {128, 13, 65, 1022, 15}, {2, 0, 1, 0, 1}},
		{"idle and iowait drop", {130, 14, 66, 1000, 5}, {2, 1, 1, 0, 0}},
		{"idle rises again", {131, 14, 66, 1030, 6}, {1, 0, 0, 30, 1}},
		{"user drops", {130, 15, 68, 1040, 7}, {0, 1, 2, 10, 1}},
		{"nice drops", {132, 14, 69, 1050, 8}, {2, 0, 1, 10, 1}},
		{"kernel drops", {133, 15, 68, 1060, 9}, {1, 1, 0, 10, 1}},
		{"every field drops", {1, 1, 1, 1, 1}, {0, 0, 0, 0, 0}},
	};
	char text[256];
	int failed = 0;
	sample = "cpu 100 10 50 1000 200\nintr 40\nctxt 60\nsoftirq 80\n";
	if (sg_get_cpu_stats(NULL) == NULL) {
		fputs("FAIL: diff baseline\n", stderr);
		return 1;
	}
	for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i) {
		const ticks *now = &steps[i].now, *want = &steps[i].want;
		unsigned long long total = want->user + want->nice + want->kernel + want->idle;
		size_t count = 0;
		snprintf(text, sizeof(text), "cpu %llu %llu %llu %llu %llu\nintr %zu\nctxt %zu\nsoftirq %zu\n",
			now->user, now->nice, now->kernel, now->idle, now->iowait,
			40 + 2 * (i + 1), 60 + 3 * (i + 1), 80 + 4 * (i + 1));
		sample = text;
		const sg_cpu_stats *row = sg_get_cpu_stats_diff(&count);
		if (!row || count != 1 || row->user != want->user || row->nice != want->nice
		    || row->kernel != want->kernel || row->idle != want->idle
		    || row->iowait != want->iowait || row->swap != 0 || row->total != total
		    || row->interrupts != 2 || row->context_switches != 3 || row->soft_interrupts != 4) {
			fprintf(stderr, "FAIL: diff, %s: user %lld nice %lld kernel %lld idle %lld iowait %lld total %lld\n",
				steps[i].label, row ? (long long)row->user : -1, row ? (long long)row->nice : -1,
				row ? (long long)row->kernel : -1, row ? (long long)row->idle : -1,
				row ? (long long)row->iowait : -1, row ? (long long)row->total : -1);
			failed = 1;
		}
		const sg_cpu_percents *percent = sg_get_cpu_percents_of(sg_last_diff_cpu_percent, &count);
		if (!percent || !percent_is(percent->user, want->user, total)
		    || !percent_is(percent->nice, want->nice, total)
		    || !percent_is(percent->kernel, want->kernel, total)
		    || !percent_is(percent->idle, want->idle, total)
		    || !percent_is(percent->iowait, want->iowait, total)) {
			fprintf(stderr, "FAIL: percent, %s: user %g nice %g kernel %g idle %g iowait %g\n",
				steps[i].label, percent ? percent->user : -1, percent ? percent->nice : -1,
				percent ? percent->kernel : -1, percent ? percent->idle : -1,
				percent ? percent->iowait : -1);
			failed = 1;
		}
	}
	return failed;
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
		{"only aggregate; optional rows absent", "cpu 11 2 13 31 17\n",
		  11, 17, 0, 0, 0, 0, 1, 0},
		{"duplicate aggregate", "cpu 1 2 13 31 17\ncpu 11 2 13 31 17\nintr 43\nctxt 47\nsoftirq 53\n",
		  11, 17, 43, 47, 53, 0, 5, 0},
		{"duplicate interrupts", "cpu 11 2 13 31 17\nintr 1\nintr 43\nctxt 47\nsoftirq 53\n",
		  11, 17, 43, 47, 53, 0, 5, 0},
		{"duplicate context switches", "cpu 11 2 13 31 17\nintr 43\nctxt 1\nctxt 47\nsoftirq 53\n",
		  11, 17, 43, 47, 53, 0, 5, 0},
		{"duplicate soft interrupts", "cpu 11 2 13 31 17\nsoftirq 1\nsoftirq 53\nintr 43\nctxt 47\n",
		  11, 17, 43, 47, 53, 0, 5, 0},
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
	failed |= check_diffs();
	sg_shutdown();
	if (!failed) {
		puts("PASS: Linux CPU counters use the expected parser, and one that drops adds no ticks to a diff");
	}
	return failed;
}
