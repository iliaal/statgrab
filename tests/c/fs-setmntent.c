/* Linux regression driver for sg_get_fs_stats(): every setmntent() fails
 * through --wrap=setmntent, and the failure must stay readable through
 * sg_get_error() after the call returns NULL. A second fixture confirms that
 * excluded mounts do not even reach device lookup. */
#define _GNU_SOURCE
#include <errno.h>
#include <mntent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <statgrab.h>

static int serve_fixture;
static int accepted_lookups;
static int excluded_lookups;

int __real_lstat(const char *path, struct stat *st);
int __wrap_lstat(const char *path, struct stat *st)
{
	if (strcmp(path, "/fixture/include") == 0) {
		accepted_lookups++;
	} else if (strcmp(path, "/fixture/exclude") == 0) {
		excluded_lookups++;
	}
	return __real_lstat(path, st);
}

FILE *__wrap_setmntent(const char *file, const char *mode)
{
	if (serve_fixture) {
		FILE *stream = tmpfile();
		if (stream != NULL) {
			fputs("/fixture/exclude / ignoredfs rw 0 0\n"
				"/fixture/include / samplefs rw 0 0\n", stream);
			rewind(stream);
		}
		return stream;
	}
	(void)file;
	(void)mode;
	errno = EACCES;
	return NULL;
}

int main(void)
{
	size_t entries = 99;
	sg_error_details det = { 0 };
	int rc = 0;

	if (sg_init(1) != SG_ERROR_NONE) {
		fprintf(stderr, "sg_init failed\n");
		return 1;
	}
	sg_fs_stats *fs = sg_get_fs_stats(&entries);
	sg_error err = sg_get_error();
	sg_get_error_details(&det);
	printf("fs=%s entries=%zu error=%s (%d) errno=%d\n", fs ? "non-NULL" : "NULL",
		entries, sg_str_error(err), (int)err, det.errno_value);
	if (fs != NULL || entries != 0 || err != SG_ERROR_SETMNTENT || det.errno_value != EACCES) {
		printf("FAIL: expected NULL, 0 entries, SG_ERROR_SETMNTENT and EACCES\n");
		rc = 1;
	} else {
		printf("PASS\n");
	}
	const char *selected[] = {"samplefs", NULL};
	serve_fixture = 1;
	if (sg_set_valid_filesystems(selected) != SG_ERROR_NONE) {
		fprintf(stderr, "FAIL: cannot set fixture filesystem filter\n");
		rc = 1;
	} else {
		fs = sg_get_fs_stats(&entries);
		if (fs == NULL || entries != 1 || strcmp(fs[0].fs_type, "samplefs") != 0
				|| strcmp(fs[0].device_canonical, "/fixture/include") != 0
				|| accepted_lookups != 1 || excluded_lookups != 0) {
			fprintf(stderr, "FAIL: expected one selected mount and no excluded device lookup"
				" (entries=%zu accepted=%d excluded=%d)\n",
				entries, accepted_lookups, excluded_lookups);
			rc = 1;
		} else {
			puts("PASS: skipped the excluded mount before device lookup");
		}
		const char *unmatched[] = {"not-in-fixture", NULL};
		if (sg_set_valid_filesystems(unmatched) != SG_ERROR_NONE
				|| sg_get_fs_stats(&entries) != NULL || entries != 0
				|| accepted_lookups != 1 || excluded_lookups != 0) {
			fprintf(stderr, "FAIL: an unmatched filter should return no mounts or lookups\n");
			rc = 1;
		}
	}
	sg_shutdown();
	return rc;
}
