/* Scoped Linux process-list allocation failures after PID enumeration succeeds. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <statgrab.h>

#ifndef PROC_ALLOC_OPEN
#define PROC_ALLOC_OPEN open
#endif
#ifndef PROC_ALLOC_FOPEN
#define PROC_ALLOC_FOPEN fopen
#endif
#define CAT2(a,b) a##b
#define CAT(a,b) CAT2(a,b)
#define WRAP(f) CAT(__wrap_,f)
#define REAL(f) CAT(__real_,f)

enum fault { NONE, INITIAL_VECTOR, ROW_VECTOR, NEXT_VECTOR, NAME, CMDLINE, EMPTY_TITLE };
static enum fault fault;
static long page_size;
static int armed, blocks, emitted, first_block, scan_closed, stat_opens;
static int injected, bad_close, cmdline_fd = -1, cmdline_closed;
static void *live[8];
static DIR *scan_dir;
static FILE *current_file, *last_file;
static int stat_file;

void *__real_malloc(size_t);
void *__real_realloc(void *, size_t);
void __real_free(void *);
DIR *__real_opendir(const char *);
int __real_closedir(DIR *);
int __real_readdir_r(DIR *, struct dirent *, struct dirent **);
FILE *REAL(PROC_ALLOC_FOPEN)(const char *, const char *);
int __real_fclose(FILE *);
int REAL(PROC_ALLOC_OPEN)(const char *, int, ...);
int __real_close(int);

void *__wrap_malloc(size_t size)
{
	void *p = __real_malloc(size);
	if (armed && !scan_closed && size == (size_t)page_size && p) {
		if (blocks == 1)
			first_block = emitted - 1; /* second block begins with current PID */
		if (blocks >= (int)(sizeof(live) / sizeof(live[0])))
			abort();
		live[blocks++] = p;
	}
	return p;
}

void __wrap_free(void *p)
{
	if (p)
		for (size_t i = 0; i < sizeof(live) / sizeof(live[0]); ++i)
			if (live[i] == p)
				live[i] = NULL;
	__real_free(p);
}

void *__wrap_realloc(void *p, size_t size)
{
	if (armed && scan_closed && !injected) {
		int hit = (fault == INITIAL_VECTOR && !stat_opens) ||
			(fault == ROW_VECTOR && stat_file && size > 1024) ||
			(fault == NEXT_VECTOR && !current_file && first_block > 0 &&
			 stat_opens == first_block) ||
			(fault == NAME && stat_file && size < 1024) ||
			(fault == CMDLINE && cmdline_fd >= 0);
		if (hit) {
			++injected;
			errno = ENOMEM;
			return NULL;
		}
	}
	return __real_realloc(p, size);
}

DIR *__wrap_opendir(const char *path)
{
	DIR *dir = __real_opendir(path);
	if (armed && strcmp(path, "/proc") == 0)
		scan_dir = dir;
	return dir;
}

int __wrap_closedir(DIR *dir)
{
	if (dir == scan_dir) {
		scan_closed = 1;
		scan_dir = NULL;
	}
	return __real_closedir(dir);
}

int __wrap_readdir_r(DIR *dir, struct dirent *entry, struct dirent **result)
{
	if (dir != scan_dir)
		return __real_readdir_r(dir, entry, result);
	int limit = fault == NEXT_VECTOR ? (int)(page_size / sizeof(pid_t)) + 40 :
		(fault == INITIAL_VECTOR || fault == ROW_VECTOR) ? 17 : 1;
	if (emitted == limit) {
		*result = NULL;
		return 0;
	}
	memset(entry, 0, sizeof(*entry));
	snprintf(entry->d_name, sizeof(entry->d_name), "%ld", (long)getpid());
	*result = entry;
	++emitted;
	return 0;
}

static int ends(const char *path, const char *suffix)
{
	size_t n = strlen(path), m = strlen(suffix);
	return n >= m && strcmp(path + n - m, suffix) == 0;
}

FILE *WRAP(PROC_ALLOC_FOPEN)(const char *path, const char *mode)
{
	if (!armed || strncmp(path, "/proc/", 6) != 0)
		return REAL(PROC_ALLOC_FOPEN)(path, mode);
	stat_file = ends(path, "/stat");
	if (stat_file) {
		++stat_opens;
		if (fault == NEXT_VECTOR && stat_opens <= first_block) {
			stat_file = 0;
			errno = ENOENT;
			return NULL;
		}
	}
	if (current_file)
		abort();
	current_file = REAL(PROC_ALLOC_FOPEN)(path, mode);
	return current_file;
}

int __wrap_fclose(FILE *f)
{
	if (armed && f && f == current_file) {
		last_file = f;
		current_file = NULL;
		stat_file = 0;
	} else if (armed && f == last_file) {
		/* Count the original invalid second close instead of passing a
		 * freed FILE to libc; leak accounting can then run as well. */
		++bad_close;
		errno = EINVAL;
		return EOF;
	}
	return __real_fclose(f);
}

int WRAP(PROC_ALLOC_OPEN)(const char *path, int flags, ...)
{
	mode_t mode = 0;
	if (flags & O_CREAT) {
		va_list args;
		va_start(args, flags);
		mode = (mode_t)va_arg(args, int);
		va_end(args);
	}
	int cmdline = armed && strncmp(path, "/proc/", 6) == 0 && ends(path, "/cmdline");
	int fd = REAL(PROC_ALLOC_OPEN)(cmdline && fault == EMPTY_TITLE ? "/dev/null" : path,
		flags, mode);
	if (cmdline)
		cmdline_fd = fd;
	return fd;
}

int __wrap_close(int fd)
{
	if (armed && cmdline_fd >= 0 && fd == cmdline_fd) {
		cmdline_closed = 1;
		cmdline_fd = -1;
	}
	return __real_close(fd);
}

static int fail_title_allocation(char **out)
{
	if (armed && fault == EMPTY_TITLE && cmdline_closed && !injected) {
		++injected;
		*out = NULL;
		errno = ENOMEM;
		return 1;
	}
	return 0;
}

int __wrap_asprintf(char **out, const char *format, ...)
{
	if (fail_title_allocation(out))
		return -1;
	va_list args;
	va_start(args, format);
	int result = vasprintf(out, format, args);
	va_end(args);
	return result;
}

/* Some libc headers redirect fortified calls to this ABI. */
int __wrap___asprintf_chk(char **out, int flag, const char *format, ...)
{
	if (fail_title_allocation(out))
		return -1;
	(void)flag;
	va_list args;
	va_start(args, format);
	int result = vasprintf(out, format, args);
	va_end(args);
	return result;
}

int main(int argc, char **argv)
{
	if (argc != 3)
		return 2;
	int owned = atoi(argv[1]);
	fault = atoi(argv[2]);
	if (owned < 0 || owned > 1 || fault < NONE || fault > EMPTY_TITLE)
		return 2;
	page_size = sysconf(_SC_PAGESIZE);
	if (page_size <= 0 || sg_init(1) != SG_ERROR_NONE)
		return 2;
	size_t entries = 0;
	armed = 1;
	sg_process_stats *stats = owned ? sg_get_process_stats_r(&entries) :
		sg_get_process_stats(&entries);
	armed = 0;
	sg_error error = sg_get_error();
	int saved_errno = sg_get_error_errno();
	size_t remaining = 0;
	for (size_t i = 0; i < sizeof(live) / sizeof(live[0]); ++i)
		remaining += live[i] != NULL;
	sg_error expected = fault == NONE ? SG_ERROR_NONE :
		fault == EMPTY_TITLE ? SG_ERROR_ASPRINTF : SG_ERROR_MALLOC;
	int ok = scan_closed && blocks == (fault == NEXT_VECTOR ? 2 : 1) &&
		remaining == 0 && !current_file && cmdline_fd == -1 && !bad_close &&
		injected == (fault != NONE) && error == expected &&
		(fault == NONE ? stats && entries == 1 && stats[0].pid == getpid() :
		 !stats && !entries && saved_errno == ENOMEM);
	printf("%s owned=%d fault=%d result=%d entries=%zu error=%d errno=%d "
		"blocks=%d remaining=%zu invalid_close=%d file_open=%d fd_open=%d injected=%d\n",
		ok ? "PASS" : "FAIL", owned, fault, stats != NULL, entries, error, saved_errno,
		blocks, remaining, bad_close, current_file != NULL, cmdline_fd >= 0, injected);
	if (owned && stats)
		sg_free_process_stats(stats);
	sg_shutdown();
	return !ok;
}
