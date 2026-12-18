/* Linux regression driver for sg_get_fs_stats(): every setmntent() fails
 * through --wrap=setmntent, and the failure must stay readable through
 * sg_get_error() after the call returns NULL. A second fixture confirms that
 * excluded mounts do not even reach device lookup, and a third that device
 * names without a leading '/' are not resolved against the working
 * directory. */
#define _GNU_SOURCE
#include <errno.h>
#include <mntent.h>
#include <stdio.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <statgrab.h>

static int serve_fixture;
static int accepted_lookups;
static int excluded_lookups;
static int relative_lookups;
static char abs_device[64];

int __real_lstat(const char *path, struct stat *st);
int __wrap_lstat(const char *path, struct stat *st)
{
	if (strcmp(path, "/fixture/include") == 0) {
		accepted_lookups++;
	} else if (strcmp(path, "/fixture/exclude") == 0) {
		excluded_lookups++;
	} else if (path[0] != '/') {
		relative_lookups++;
	}
	return __real_lstat(path, st);
}

FILE *__wrap_setmntent(const char *file, const char *mode)
{
	if (serve_fixture == 2) {
		FILE *stream = tmpfile();
		if (stream != NULL) {
			fprintf(stream, "reldev / samplefs rw 0 0\n"
				"host:/export / samplefs rw 0 0\n"
				"%s / samplefs rw 0 0\n", abs_device);
			rewind(stream);
		}
		return stream;
	}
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
	/* Symlinks named like the fixture's device names sit in the working
	 * directory; neither may be followed. */
	char dir[] = "/tmp/fs-setmntent-XXXXXX";
	char target[sizeof(dir) + 8];
	char resolved[PATH_MAX];
	if (mkdtemp(dir) == NULL || chdir(dir) != 0) {
		fprintf(stderr, "FAIL: cannot make a working directory\n");
		return 1;
	}
	snprintf(target, sizeof(target), "%s/target", dir);
	snprintf(abs_device, sizeof(abs_device), "%s/abslink", dir);
	FILE *t = fopen(target, "w");
	if (t != NULL) {
		fclose(t);
	}
	if (t == NULL || mkdir("host:", 0700) != 0 || symlink(target, "reldev") != 0
			|| symlink(target, "host:/export") != 0 || symlink(target, abs_device) != 0
			|| realpath(target, resolved) == NULL
			|| sg_set_valid_filesystems(selected) != SG_ERROR_NONE) {
		fprintf(stderr, "FAIL: cannot make fixture symlinks\n");
		rc = 1;
	} else {
		serve_fixture = 2;
		fs = sg_get_fs_stats(&entries);
		if (fs == NULL || entries != 3
				|| strcmp(fs[0].device_canonical, "reldev") != 0
				|| strcmp(fs[1].device_canonical, "host:/export") != 0
				|| strcmp(fs[2].device_name, abs_device) != 0
				|| strcmp(fs[2].device_canonical, resolved) != 0
				|| relative_lookups != 0) {
			fprintf(stderr, "FAIL: relative device names must stay unresolved"
				" (entries=%zu first=%s second=%s lookups=%d)\n", entries,
				fs != NULL && entries > 0 ? fs[0].device_canonical : "-",
				fs != NULL && entries > 1 ? fs[1].device_canonical : "-",
				relative_lookups);
			rc = 1;
		} else {
			puts("PASS: kept relative device names without a lookup, resolved the absolute one");
		}
	}
	unlink(abs_device);
	unlink("host:/export");
	rmdir("host:");
	unlink("reldev");
	unlink(target);
	if (chdir("/") != 0 || rmdir(dir) != 0) {
		fprintf(stderr, "FAIL: cannot remove %s\n", dir);
		rc = 1;
	}
	sg_shutdown();
	return rc;
}
