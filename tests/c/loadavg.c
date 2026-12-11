/* Exercise the getloadavg() result-count contract, including recovery. */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <statgrab.h>

static int sample_count = 3;

int __wrap_getloadavg(double samples[], int count)
{
	if (count != 3) {
		abort();
	}
	/* Use initialized values even when simulating an incomplete read. */
	samples[0] = 0.5;
	samples[1] = 1.5;
	samples[2] = 2.5;
	return sample_count;
}

static int check_samples(sg_load_stats *(*get)(size_t *), int reentrant)
{
	const int counts[] = {3, -1, 0, 1, 2, 3};
	int failed = 0;
	for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i) {
		size_t entries = 99;
		sample_count = counts[i];
		sg_load_stats *load = get(&entries);
		if (sample_count == 3) {
			if (load == NULL || entries != 1 || load->min1 != 0.5 ||
			    load->min5 != 1.5 || load->min15 != 2.5) {
				fputs("expected the three supplied samples\n", stderr);
				failed = 1;
			}
		} else {
			sg_error_details error = {0};
			sg_get_error_details(&error);
			if (load != NULL || entries != 0 || error.error != SG_ERROR_PARSE ||
			    error.error_arg == NULL || strcmp(error.error_arg, "getloadavg") != 0) {
				fprintf(stderr, "expected no sample and SG_ERROR_PARSE (getloadavg), count=%d\n",
				        sample_count);
				failed = 1;
			}
		}
		if (reentrant && load != NULL) {
			sg_free_load_stats(load);
		}
	}
	return failed;
}

int main(void)
{
	if (sg_init(1) != SG_ERROR_NONE) {
		fputs("sg_init failed\n", stderr);
		return 1;
	}
	int failed = check_samples(sg_get_load_stats, 0);
	failed |= check_samples(sg_get_load_stats_r, 1);
	sg_shutdown();
	return failed;
}
