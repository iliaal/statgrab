/* Linux filesystem discovery allocation failures, scoped to its synthetic
 * /proc/filesystems file. Each process runs one failure or normal control. */
#define _GNU_SOURCE
#include <errno.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <statgrab.h>

static FILE *proc_file;
static int opened, closed, active, fallback, regex_failed;
static int fail_at, calls, injected, rows, read_failed, await_fallback;
static char read_input[512];
static size_t read_length, read_offset;

static ssize_t interrupted_read(void *cookie, char *buffer, size_t size)
{
	(void)cookie;
	if (read_offset == read_length) {
		++read_failed;
		errno = EIO;
		return -1;
	}
	if (size > read_length - read_offset)
		size = read_length - read_offset;
	memcpy(buffer, read_input + read_offset, size);
	read_offset += size;
	return (ssize_t)size;
}
static void *live[100];

#ifndef FS_DISCOVERY_FOPEN
#define FS_DISCOVERY_FOPEN fopen
#endif
#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define WRAP(f) CAT(__wrap_, f)
#define REAL(f) CAT(__real_, f)
FILE *REAL(FS_DISCOVERY_FOPEN)(const char *, const char *);
int __real_fclose(FILE *);
void *__real_calloc(size_t, size_t);
void *__real_realloc(void *, size_t);
void __real_free(void *);
int __real_sg_regcomp(regex_t *, const char *, int);

static int index_of(void *ptr)
{
	if (ptr)
		for (int i = 0; i < 100; ++i)
			if (live[i] == ptr)
				return i;
	return -1;
}

static void remember(void *ptr)
{
	if (!ptr)
		return;
	for (int i = 0; i < 100; ++i)
		if (!live[i]) {
			live[i] = ptr;
			return;
		}
	abort();
}

static int fail_allocation(void)
{
	if (active && ++calls == fail_at) {
		active = 0;
		injected++;
		errno = ENOMEM;
		return 1;
	}
	return 0;
}

FILE *WRAP(FS_DISCOVERY_FOPEN)(const char *path, const char *mode)
{
	if (strcmp(path, "/proc/filesystems"))
		return REAL(FS_DISCOVERY_FOPEN)(path, mode);
	++opened;
	if (fallback == 2) {
		active = 1;
		errno = EACCES;
		return NULL;
	}
	if (fallback == 3) {
		if (rows < 0 || rows > 32) abort();
		for (int i = rows; i > 0; --i)
			read_length += (size_t)snprintf(read_input + read_length,
				sizeof(read_input) - read_length, "\tfs%03d\n", i);
		cookie_io_functions_t io = { .read = interrupted_read };
		proc_file = fopencookie(NULL, mode, io);
		if (!proc_file) abort();
		active = 1;
		return proc_file;
	}
	proc_file = tmpfile();
	if (!proc_file)
		abort();
	for (int i = rows; i > 0; --i)
		fprintf(proc_file, "%s\tfs%03d\n", i % 2 ? "nodev" : "", i);
	rewind(proc_file);
	active = 1;
	return proc_file;
}

int __wrap_fclose(FILE *f)
{
	if (f == proc_file) {
		++closed;
		proc_file = NULL;
		/* Regex and stream failures switch to the built-in array after
		 * closing the file. Keep tracking until an allocation fails. */
		active = regex_failed && !injected;
		await_fallback = read_failed && !injected;
	}
	return __real_fclose(f);
}

int __wrap_sg_regcomp(regex_t *re, const char *pattern, int flags)
{
	if (fallback == 1 && active && strcmp(pattern, "^([[:alnum:]]+)?[[:blank:]]+([[:alnum:]][^[:space:]]*)") == 0) {
		regex_failed++;
		return REG_ESPACE;
	}
	return __real_sg_regcomp(re, pattern, flags);
}

void *__wrap_calloc(size_t count, size_t size)
{
	if (await_fallback) {
		/* Only arm the fallback's initial array, not another component
		 * if the interrupted-read path is missing. */
		active = count == 35 && size == sizeof(char *);
		await_fallback = 0;
	}
	int track = active && size == sizeof(char *);
	void *ptr;
	if (track && fail_allocation())
		return NULL;
	ptr = __real_calloc(count, size);
	if (track)
		remember(ptr);
	return ptr;
}

void *__wrap_realloc(void *ptr, size_t size)
{
	/* The old path shrinks the partial array instead of falling back. */
	await_fallback = 0;
	int index = index_of(ptr), track = active;
	void *result;
	if (track && fail_allocation())
		return NULL;
	result = __real_realloc(ptr, size);
	if (result && index >= 0)
		live[index] = result;
	else if (result && track)
		remember(result);
	return result;
}

void __wrap_free(void *ptr)
{
	int index = index_of(ptr);
	if (index >= 0)
		live[index] = NULL;
	__real_free(ptr);
}

static int count_live(void)
{
	int count = 0;
	for (int i = 0; i < 100; ++i)
		count += live[i] != NULL;
	return count;
}

int main(int argc, char **argv)
{
	size_t count;
	const char **fs;
	sg_error rc;
	int bad = 0;

	if (argc != 4)
		return 2;
	fallback = atoi(argv[1]);
	rows = atoi(argv[2]);
	fail_at = atoi(argv[3]);
	rc = sg_init(1);
	active = 0;
	fs = sg_get_valid_filesystems(&count);
	if (fail_at) {
		/* The disk component failed, but other components can initialize. */
		if (rc != SG_ERROR_INITIALISATION || sg_get_error() != SG_ERROR_MALLOC ||
		    sg_get_error_errno() != ENOMEM || fs != NULL || count != 0 || count_live() != 0 || injected != 1) {
			fprintf(stderr, "FAIL: allocation %d: rc=%d error=%d count=%zu list=%s live=%d injected=%d\n",
			        fail_at, rc, sg_get_error(), count, fs ? "present" : "NULL", count_live(), injected);
			bad = 1;
		}
	} else {
		if (rc != SG_ERROR_NONE || count != (size_t)rows || !fs || fs[count] != NULL)
			bad = 1;
		for (size_t i = 0; !bad && i < count; ++i) {
			char name[16];
			snprintf(name, sizeof(name), "fs%03zu", i + 1);
			if (strcmp(name, fs[i]))
				bad = 1;
		}
	}
	if (opened != 1 || closed != (fallback != 2) || regex_failed != (fallback == 1) ||
	    (fallback == 3 && !read_failed))
		bad = 1;
	sg_shutdown();
	if (count_live() != 0)
		bad = 1;
	if (!bad)
		printf("PASS: fallback=%d rows=%d allocation=%d; list and cleanup correct\n", fallback, rows, fail_at);
	return bad;
}
