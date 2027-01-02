/* Linux regression driver for sg_get_fs_stats(): every setmntent() fails
 * through --wrap=setmntent, and the failure must stay readable through
 * sg_get_error() after the call returns NULL. A second fixture confirms that
 * excluded mounts do not even reach device lookup, and a third that device
 * names without a leading '/' are not resolved against the working
 * directory. Allocation fault injection also checks filesystem-filter
 * replacement and recovery. */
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

/* Real getmntent_r() consumes this stream; only mount-table I/O is injected. */
static const char mount_rows[] =
    "dev-a / samplefs rw 0 0\n"
    "excluded / ignoredfs rw 0 0\n"
    "dev-b / samplefs rw 0 0\n";
static const char *stream_data = mount_rows;
static size_t stream_pos, stream_end;
static int stream_fault, stream_read_errno, stream_close_errno;
static int stream_opened, stream_closed, stream_hits;
static void *mount_buffer;
static int mount_buffer_fail, mount_buffer_hits, mount_buffer_allocs, mount_buffer_frees;

void *__real_malloc(size_t size);
void *__wrap_malloc(size_t size)
{
    if (serve_fixture != 3 || size != 8 * PATH_MAX + 4096)
        return __real_malloc(size);
    if (mount_buffer_fail) {
        ++mount_buffer_hits;
        errno = ENOMEM;
        return NULL;
    }
    if (mount_buffer) abort();
    mount_buffer = __real_malloc(size);
    if (mount_buffer) ++mount_buffer_allocs;
    return mount_buffer;
}

static ssize_t mount_read(void *cookie, char *buf, size_t len)
{
    (void)cookie;
    if (stream_pos == stream_end && (stream_fault == 1 || (stream_fault == 2 && !stream_hits))) {
        ++stream_hits;
        errno = stream_read_errno;
        return -1;
    }
    if (len > stream_end - stream_pos)
        len = stream_end - stream_pos;
    memcpy(buf, stream_data + stream_pos, len);
    stream_pos += len;
    return (ssize_t)len;
}

static int mount_close(void *cookie)
{
    (void)cookie;
    ++stream_closed;
    /* A successful close is allowed to change errno. */
    errno = stream_close_errno;
    return 0;
}

static FILE *mount_stream(const char *mode)
{
    cookie_io_functions_t io = { .read = mount_read, .close = mount_close };
    stream_pos = 0;
    FILE *f = fopencookie(NULL, mode, io);
    if (f)
        ++stream_opened;
    return f;
}

static sg_fs_stats *mount_collect(int api, size_t *count)
{
    if (api == 1)
        return sg_get_fs_stats_r(count);
    if (api == 2)
        return sg_get_fs_stats_diff(count);
    return sg_get_fs_stats(count);
}

static int mount_valid(const sg_fs_stats *fs, size_t count)
{
    if (!fs || count != 2)
        return 0;
    int a = 0, b = 0;
    for (size_t i = 0; i < count; ++i) {
        a += strcmp(fs[i].device_name, "dev-a") == 0;
        b += strcmp(fs[i].device_name, "dev-b") == 0;
        if (strcmp(fs[i].fs_type, "samplefs") || strcmp(fs[i].mnt_point, "/"))
            return 0;
    }
    return a == 1 && b == 1;
}

static int mount_check(int api, int fault, size_t end, int read_error, int close_error)
{
    stream_fault = fault;
    stream_end = end;
    stream_read_errno = read_error;
    stream_close_errno = close_error;
    stream_opened = stream_closed = stream_hits = 0;
    size_t count = 99;
    sg_fs_stats *fs = mount_collect(api, &count);
    sg_error err = sg_get_error();
    int saved_errno = sg_get_error_errno();
    int expected = read_error ? read_error : EIO;
    int ok = stream_opened == 1 && stream_closed == 1 && !mount_buffer &&
        mount_buffer_allocs == mount_buffer_frees &&
        (fault ? stream_hits > 0 && !fs && !count &&
                 err == SG_ERROR_DISKINFO && saved_errno == expected
               : !stream_hits && mount_valid(fs, count) && err == SG_ERROR_NONE);
    printf("%s mount stream api=%d fault=%d cutoff=%zu read=%d close=%d error=%d errno=%d rows=%zu\n",
        ok ? "PASS" : "FAIL", api, fault, end, read_error, close_error, err, saved_errno, count);
    if (api == 1 && fs)
        sg_free_stats_buf(fs);
    return !ok;
}

static int check_mount_stream_errors(void)
{
    size_t end = sizeof(mount_rows) - 1;
    const size_t cuts[] = {0, sizeof("dev-a / samplefs rw 0 0\n") - 1,
        sizeof("dev-a / samplefs rw 0 0\nexcluded / ignoredfs rw 0 0\n") - 1, end - 2, end};
    int bad = 0;
    serve_fixture = 3;
    for (int api = 0; api < 3; ++api) {
        bad |= mount_check(api, 0, end, 0, 0);
        bad |= mount_check(api, 0, end, 0, EINVAL);
        for (size_t pos = 0; pos < sizeof(cuts) / sizeof(cuts[0]); ++pos) {
            bad |= mount_check(api, 1, cuts[pos], EIO, 0);
            bad |= mount_check(api, 1, cuts[pos], ENOSPC, EINVAL);
            bad |= mount_check(api, 1, cuts[pos], 0, 0);
            bad |= mount_check(api, 0, end, 0, 0);
        }
    }
    /* glibc may return the parsed prefix of a long mount line even after
     * discarding its tail fails. Fail once, then report EOF, so clearing
     * errno while processing that entry would hide the original EINTR. */
    const size_t long_options[] = {8200, 8 * PATH_MAX + 8192};
    for (size_t shape = 0; shape < sizeof(long_options) / sizeof(long_options[0]); ++shape) {
        size_t end_of_options = long_options[shape];
        char *oversized = malloc(end_of_options + 100);
        if (!oversized) abort();
        for (int excluded = 0; excluded <= 1; ++excluded) {
            const char *prefix = excluded ? "excluded / ignoredfs rw,lowerdir=" :
                "dev-a / samplefs rw,lowerdir=";
            size_t n = strlen(prefix);
            memcpy(oversized, prefix, n);
            memset(oversized + n, 'x', end_of_options - n);
            const char *tail = excluded ? "\ndev-a / samplefs rw 0 0\ndev-b / samplefs rw 0 0\n" :
                "\ndev-b / samplefs rw 0 0\n";
            memcpy(oversized + end_of_options, tail, strlen(tail));
            size_t full = end_of_options + strlen(tail);
            size_t cut = shape ? 8 * PATH_MAX + 4095 : 4095;
            stream_data = oversized;
            for (int api = 0; api < 3; ++api) {
                bad |= mount_check(api, 0, full, 0, 0);
                bad |= mount_check(api, 2, cut, EINTR, 0);
                bad |= mount_check(api, 2, cut, EINTR, EINVAL);
                bad |= mount_check(api, 2, cut, 0, 0);
                bad |= mount_check(api, 0, full, 0, 0);
            }
            stream_data = mount_rows;
        }
        free(oversized);
    }
    return bad;
}


static int check_mount_buffer_allocation(void)
{
    int bad = 0;
    serve_fixture = 3;
    stream_data = mount_rows;
    stream_end = sizeof(mount_rows) - 1;
    stream_fault = stream_read_errno = 0;
    stream_close_errno = EINVAL;
    for (int api = 0; api < 3; ++api) {
        stream_opened = stream_closed = stream_hits = mount_buffer_hits = 0;
        mount_buffer_fail = 1;
        size_t count = 99;
        sg_fs_stats *rows = mount_collect(api, &count);
        mount_buffer_fail = 0;
        int ok = !rows && count == 0 && sg_get_error() == SG_ERROR_MALLOC &&
            sg_get_error_errno() == ENOMEM && mount_buffer_hits == 1 &&
            stream_opened == 1 && stream_closed == 1 && !stream_hits && !mount_buffer;
        printf("%s mount buffer allocation api=%d hit=%d\n", ok ? "PASS" : "FAIL", api, mount_buffer_hits);
        if (api == 1 && rows) sg_free_stats_buf(rows);
        bad |= !ok;
        bad |= mount_check(api, 0, stream_end, 0, EINVAL);
    }
    for (int count = 200; count <= 400; count *= 2) {
        int before = mount_buffer_allocs;
        for (int i = 0; i < count; ++i) {
            size_t rows_count = 0;
            const sg_fs_stats *rows = sg_get_fs_stats(&rows_count);
            if (!mount_valid(rows, rows_count) || mount_buffer) bad = 1;
        }
        int ok = !mount_buffer && mount_buffer_allocs - before == count && mount_buffer_allocs == mount_buffer_frees;
        printf("%s mount buffer lifetime %d calls (%d allocs, %d outstanding)\n",
            ok ? "PASS" : "FAIL", count, mount_buffer_allocs - before, mount_buffer_allocs - mount_buffer_frees);
        bad |= !ok;
    }
    return bad;
}


/* The kernel escapes spaces, tabs, newlines and backslashes in mount paths.
 * Use real statvfs-able directories rather than mocking the filesystem query. */
static int check_long_mount_paths(void)
{
    char path[PATH_MAX] = "/tmp/statgrab-mount-XXXXXX";
    size_t levels[32], depth = 0;
    if (!mkdtemp(path)) return 1;
    size_t len = strlen(path);
    int bad = 0;
    for (int level = 0; level < 17; ++level) {
        size_t component = PATH_MAX - len - 2;
        if (component > 240) component = 240;
        levels[depth++] = len;
        path[len++] = '/';
        for (size_t i = 0; i < component; ++i)
            path[len++] = i % 4 == 0 ? ' ' : i % 4 == 1 ? '\\' : i % 8 == 2 ? '\t' : i % 4 == 2 ? '\n' : ' ';
        path[len] = 0;
        if (mkdir(path, 0700)) {
            path[levels[--depth]] = 0;
            bad = 1;
            break;
        }
        if (level != 0 && level != 6 && level != 16) continue;
        for (int shape = 0; shape < 3; ++shape) {
            const char *device = shape == 1 ? "dev-long" : path;
            const char *mount = shape == 0 ? "/" : path;
            char *encoded = NULL;
            size_t encoded_len = 0;
            FILE *output = open_memstream(&encoded, &encoded_len);
            if (!output) abort();
            struct mntent entry = {(char *)device, (char *)mount, "samplefs", "rw", 0, 0};
            struct mntent first = {"dev-a", "/", "samplefs", "rw", 0, 0};
            struct mntent last = {"dev-b", "/", "samplefs", "rw", 0, 0};
            if (addmntent(output, &first) || addmntent(output, &entry) ||
                addmntent(output, &last) || fclose(output)) abort();
            stream_data = encoded;
            stream_end = encoded_len;
            stream_fault = stream_read_errno = stream_close_errno = 0;
            serve_fixture = 3;
            for (int api = 0; api < 3; ++api) {
                stream_opened = stream_closed = stream_hits = 0;
                size_t count = 99;
                sg_fs_stats *rows = mount_collect(api, &count);
                int named = 0, controls = 0;
                for (size_t i = 0; rows && i < count; ++i) {
                    const sg_fs_stats *row = &rows[i];
                    if (strcmp(row->fs_type, "samplefs")) continue;
                    named += !strcmp(row->device_name, device) &&
                        !strcmp(row->device_canonical, device) && !strcmp(row->mnt_point, mount);
                    controls |= !strcmp(row->mnt_point, "/") && !strcmp(row->device_name, "dev-a") ? 1 : 0;
                    controls |= !strcmp(row->mnt_point, "/") && !strcmp(row->device_name, "dev-b") ? 2 : 0;
                }
                int ok = rows && count == 3 && named == 1 && controls == 3 &&
                    sg_get_error() == SG_ERROR_NONE && stream_opened == 1 && stream_closed == 1 &&
                    !stream_hits && !mount_buffer && mount_buffer_allocs == mount_buffer_frees;
                printf("%s escaped mount level=%d shape=%d api=%d bytes=%zu rows=%zu\n",
                    ok ? "PASS" : "FAIL", level, shape, api, encoded_len, count);
                if (api == 1 && rows) sg_free_stats_buf(rows);
                bad |= !ok;
            }
            free(encoded);
            stream_data = mount_rows;
        }
    }
    while (depth) {
        if (rmdir(path)) bad = 1;
        path[levels[--depth]] = 0;
    }
    if (rmdir(path)) bad = 1;
    return bad;
}


/* Track only allocations made during the attempted replacement. The
 * library's existing filter and ordinary mount fixtures are not armed. */
static int alloc_armed, alloc_step, alloc_fail_at;
static void *replacement_allocs[4];
static int replacement_live;

void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *ptr, size_t size);
void __real_free(void *ptr);

static int fail_allocation(void)
{
	if (alloc_armed && alloc_step++ == alloc_fail_at) {
		errno = ENOMEM;
		return 1;
	}
	return 0;
}

static void *track_replacement(void *ptr)
{
	if (alloc_armed && ptr != NULL) {
		for (size_t i = 0; i < sizeof(replacement_allocs) / sizeof(replacement_allocs[0]); ++i) {
			if (replacement_allocs[i] == NULL) {
				replacement_allocs[i] = ptr;
				++replacement_live;
				return ptr;
			}
		}
		abort();
	}
	return ptr;
}

void *__wrap_calloc(size_t count, size_t size)
{
	return fail_allocation() ? NULL : track_replacement(__real_calloc(count, size));
}

void *__wrap_realloc(void *ptr, size_t size)
{
	/* The setter copies each string into a fresh NULL destination. */
	if (alloc_armed && ptr != NULL)
		abort();
	return fail_allocation() ? NULL : track_replacement(__real_realloc(ptr, size));
}

void __wrap_free(void *ptr)
{
    if (ptr && ptr == mount_buffer) {
        mount_buffer = NULL;
        ++mount_buffer_frees;
    }
	if (ptr != NULL) {
		for (size_t i = 0; i < sizeof(replacement_allocs) / sizeof(replacement_allocs[0]); ++i) {
			if (replacement_allocs[i] == ptr) {
				replacement_allocs[i] = NULL;
				--replacement_live;
				break;
			}
		}
	}
	__real_free(ptr);
}

static int check_filter_allocation_failures(void)
{
	const char *replacement[] = {"new-z", "new-a", "new-m", NULL};
	size_t old_count;
	const char **old = sg_get_valid_filesystems(&old_count);
	int bad = 0;
	if (old == NULL || old_count != 1 || strcmp(old[0], "samplefs") != 0)
		return 1;

	/* Cover the pointer array and every successive string copy, including
	 * failure after earlier strings have been allocated. */
	for (int fail = 0; fail < 4; ++fail) {
		size_t count = 0;
		sg_error_details det = {0};
		alloc_step = 0;
		alloc_fail_at = fail;
		alloc_armed = 1;
		sg_error result = sg_set_valid_filesystems(replacement);
		alloc_armed = 0;
		sg_error error = sg_get_error();
		sg_get_error_details(&det);
		const char **current = sg_get_valid_filesystems(&count);
		if (result != SG_ERROR_MALLOC || error != SG_ERROR_MALLOC
				|| det.errno_value != ENOMEM || alloc_step != fail + 1
				|| replacement_live != 0 || current != old
				|| count != old_count || strcmp(current[0], "samplefs") != 0) {
			fprintf(stderr, "FAIL: filter allocation %d: live=%d calls=%d rc=%d errno=%d\n",
				fail, replacement_live, alloc_step, (int)result, det.errno_value);
			bad = 1;
		} else {
			printf("PASS: filter allocation %d preserved the old filter and freed temporary allocations\n", fail);
		}
		/* Clean up an allocation left by a broken implementation so every
		 * fault position is exercised in the same process. */
		for (size_t i = 0; i < sizeof(replacement_allocs) / sizeof(replacement_allocs[0]); ++i) {
			if (replacement_allocs[i] != NULL)
				__wrap_free(replacement_allocs[i]);
		}
		if (current != old)
			return 1;
	}

	/* A subsequent normal replacement sorts and installs all entries. */
	if (sg_set_valid_filesystems(replacement) != SG_ERROR_NONE)
		return 1;
	size_t count;
	const char **current = sg_get_valid_filesystems(&count);
	if (current == NULL || count != 3 || strcmp(current[0], "new-a")
			|| strcmp(current[1], "new-m") || strcmp(current[2], "new-z")
			|| current[3] != NULL) {
		fprintf(stderr, "FAIL: replacement after allocation failures\n");
		bad = 1;
	} else {
		puts("PASS: replacement after allocation failures");
	}
	const char *restore[] = {"samplefs", NULL};
	if (sg_set_valid_filesystems(restore) != SG_ERROR_NONE)
		bad = 1;
	return bad;
}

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
	if (serve_fixture == 3)
		return mount_stream(mode);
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
		if (check_filter_allocation_failures())
			rc = 1;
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
	if (sg_set_valid_filesystems(selected) != SG_ERROR_NONE || check_mount_stream_errors())
		rc = 1;
	if (check_mount_buffer_allocation())
		rc = 1;
	if (check_long_mount_paths())
		rc = 1;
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
