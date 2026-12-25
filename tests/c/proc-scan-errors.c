/* Exercise the process-list and count collectors' shared /proc directory
 * scan. Inject failures only during enumeration, before processing PID files. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <statgrab.h>

enum fault { NONE, FIRST_BLOCK, DIRENT, NEXT_BLOCK, OPEN_DIR, READ_FIRST, READ_AFTER, READ_CHAIN };
static enum fault fault;
static int armed, blocks, dirents, opened, closed, injected, emitted;
static long page_size;
static DIR *scan_dir;
static void *live[16];

void *__real_malloc(size_t);
void *__real_calloc(size_t, size_t);
void __real_free(void *);
DIR *__real_opendir(const char *);
int __real_closedir(DIR *);
int __real_readdir_r(DIR *, struct dirent *, struct dirent **);

static void track(void *p)
{
	if (!p)
		abort();
	for (size_t i = 0; i < sizeof(live) / sizeof(live[0]); ++i)
		if (!live[i]) {
			live[i] = p;
			return;
		}
	abort();
}

void *__wrap_malloc(size_t size)
{
	if (armed && size == (size_t)page_size && (!opened || scan_dir)) {
		++blocks;
		if ((fault == FIRST_BLOCK && blocks == 1) ||
			(fault == NEXT_BLOCK && blocks == 2)) {
			++injected;
			errno = ENOMEM;
			return NULL;
		}
		void *p = __real_malloc(size);
		track(p);
		return p;
	}
	return __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size)
{
	if (armed && !opened && blocks == 1 && count == 1 &&
		size == sizeof(struct dirent) - sizeof(((struct dirent *)0)->d_name) + PATH_MAX + 1) {
		++dirents;
		if (fault == DIRENT) {
			++injected;
			errno = ENOMEM;
			return NULL;
		}
		void *p = __real_calloc(count, size);
		track(p);
		return p;
	}
	return __real_calloc(count, size);
}

void __wrap_free(void *p)
{
	if (p)
		for (size_t i = 0; i < sizeof(live) / sizeof(live[0]); ++i)
			if (live[i] == p)
				live[i] = NULL;
	__real_free(p);
}

DIR *__wrap_opendir(const char *path)
{
	if (!armed || strcmp(path, "/proc") != 0)
		return __real_opendir(path);
	++opened;
	if (fault == OPEN_DIR) {
		++injected;
		errno = EACCES;
		return NULL;
	}
	scan_dir = __real_opendir(path);
	if (!scan_dir)
		abort();
	return scan_dir;
}

int __wrap_closedir(DIR *dir)
{
	if (dir == scan_dir) {
		++closed;
		scan_dir = NULL;
	}
	return __real_closedir(dir);
}

int __wrap_readdir_r(DIR *dir, struct dirent *entry, struct dirent **result)
{
	if (dir != scan_dir)
		return __real_readdir_r(dir, entry, result);
	int limit = (fault == READ_FIRST) ? 0 : (fault == READ_AFTER) ? 1 :
		(fault == NEXT_BLOCK || fault == READ_CHAIN) ? (int)(page_size / sizeof(pid_t) + 1) : 1;
	if (emitted == limit) {
		*result = NULL;
		if (fault == READ_FIRST || fault == READ_AFTER || fault == READ_CHAIN) {
			++injected;
			errno = EAGAIN; /* readdir_r returns the error, independently of errno */
			return EIO;
		}
		return 0;
	}
	memset(entry, 0, sizeof(*entry));
	snprintf(entry->d_name, sizeof(entry->d_name), "%ld", (long)getpid());
	*result = entry;
	++emitted;
	return 0;
}

int main(int argc, char **argv)
{
	if (argc != 3)
		return 2;
	int api = atoi(argv[1]);
	fault = atoi(argv[2]);
	if (api < 0 || api > 3 || fault < NONE || fault > READ_CHAIN)
		return 2;
	page_size = sysconf(_SC_PAGESIZE);
	if (page_size <= 0 || sg_init(1) != SG_ERROR_NONE)
		return 2;

	size_t entries = 0, count = 0;
	void *stats = NULL;
	armed = 1;
	if (api < 2) {
		sg_process_stats *p = api == 0 ? sg_get_process_stats_r(&entries) : sg_get_process_stats(&entries);
		stats = p;
		count = entries;
		if (fault == NONE && (!p || entries != 1 || p[0].pid != getpid()))
			return 1;
	} else {
		sg_process_count *p = sg_get_process_count_of(api == 2 ? sg_entire_process_count : sg_last_process_count);
		stats = p;
		count = p ? p->total : 0;
	}
	armed = 0;
	sg_error error = sg_get_error();
	int saved_errno = sg_get_error_errno();
	size_t remaining = 0;
	for (size_t i = 0; i < sizeof(live) / sizeof(live[0]); ++i)
		remaining += live[i] != NULL;
	sg_error expected = fault == NONE ? SG_ERROR_NONE : fault <= NEXT_BLOCK ? SG_ERROR_MALLOC :
		fault == OPEN_DIR ? SG_ERROR_OPENDIR : SG_ERROR_READDIR;
	int expected_errno = fault == NONE ? 0 : fault <= NEXT_BLOCK ? ENOMEM :
		fault == OPEN_DIR ? EACCES : EIO;
	int expected_closed = fault == FIRST_BLOCK || fault == DIRENT || fault == OPEN_DIR ? 0 : 1;
	int expected_blocks = fault == NEXT_BLOCK || fault == READ_CHAIN ? 2 : 1;
	int expected_dirents = fault == FIRST_BLOCK ? 0 : 1;
	int expected_opened = fault == FIRST_BLOCK || fault == DIRENT ? 0 : 1;
	int ok = remaining == 0 && blocks == expected_blocks && dirents == expected_dirents &&
		opened == expected_opened && closed == expected_closed &&
		injected == (fault != NONE) && error == expected &&
		(fault == NONE ? stats != NULL && count == 1 :
		 stats == NULL && count == 0 && saved_errno == expected_errno);
	printf("%s api=%d fault=%d returned=%d count=%zu error=%d errno=%d allocated_remaining=%zu blocks=%d dirents=%d closed=%d injected=%d\n",
		ok ? "PASS" : "FAIL", api, fault, stats != NULL, count, error, saved_errno, remaining, blocks, dirents, closed, injected);
	if (api == 0 && stats)
		sg_free_process_stats(stats);
	sg_shutdown();
	return !ok;
}
