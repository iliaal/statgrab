/* sg_get_user_stats() must return what getutxent() returns for the same utmp
 * file, without touching the caller's alarm. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utmp.h>
#include <utmpx.h>
#include <statgrab.h>

#if !defined(__GLIBC__) || __WORDSIZE != 64
int main(void)
{
	puts("SKIP: 64-bit glibc only");
	return 0;
}
#else

enum { MAX_ROWS = 100 };

static char utmp_path[512], utmpx_path[512], held_path[512];
static const char *redirect;
static int utmpx_exists, armed, libc_calls, locks, last_fd = -1, bad_calls, fail_at, allocs, failures;

int __real_open(const char *, int, ...);
int __real_open64(const char *, int, ...);
int __real_access(const char *, int);
int __real_fcntl(int, int, ...);
int __real_fcntl64(int, int, ...);
void __real_setutxent(void);
struct utmpx *__real_getutxent(void);
int __real_close(int);
void *__real_realloc(void *, size_t);

static mode_t mode_arg(int flags, va_list ap)
{
	return flags & O_CREAT ? (mode_t)va_arg(ap, int) : 0;
}

#define WRAP_OPEN(name) \
int __wrap_##name(const char *path, int flags, ...) \
{ \
	va_list ap; \
	va_start(ap, flags); \
	mode_t mode = mode_arg(flags, ap); \
	va_end(ap); \
	if (!armed || strcmp(path, _PATH_UTMP)) \
		return __real_##name(path, flags, mode); \
	bad_calls += !(flags & O_CLOEXEC); \
	return last_fd = __real_##name(redirect, flags, mode); \
}
WRAP_OPEN(open)
WRAP_OPEN(open64)

#define WRAP_FCNTL(name) \
int __wrap_##name(int fd, int cmd, ...) \
{ \
	va_list ap; \
	va_start(ap, cmd); \
	void *arg = va_arg(ap, void *); \
	va_end(ap); \
	if (armed && fd == last_fd) \
		++locks; \
	return __real_##name(fd, cmd, arg); \
}
WRAP_FCNTL(fcntl)
WRAP_FCNTL(fcntl64)

int __wrap_access(const char *path, int mode)
{
	if (armed && !strcmp(path, _PATH_UTMP "x"))
		return utmpx_exists ? 0 : (errno = ENOENT, -1);
	return __real_access(path, mode);
}

void __wrap_setutxent(void)
{
	++libc_calls;
	__real_setutxent();
}

struct utmpx *__wrap_getutxent(void)
{
	++libc_calls;
	return __real_getutxent();
}

int __wrap_close(int fd)
{
	bad_calls += armed && fd == -1;
	return __real_close(fd);
}

void *__wrap_realloc(void *ptr, size_t size)
{
	if (armed && fail_at && ++allocs == fail_at) {
		errno = ENOMEM;
		return NULL;
	}
	return __real_realloc(ptr, size);
}

static void check(int ok, const char *what, int rows, int tail)
{
	if (!ok) {
		printf("FAIL: %s (%d records, %d extra bytes)\n", what, rows, tail);
		++failures;
	}
}

static int descriptor_open(void)
{
	return last_fd != -1 && __real_fcntl(last_fd, F_GETFD) != -1;
}

static void make_record(struct utmpx *u, int i, const char *tag)
{
	static const short types[] = { BOOT_TIME, USER_PROCESS, DEAD_PROCESS, USER_PROCESS, LOGIN_PROCESS };
	memset(u, 0, sizeof(*u));
	u->ut_type = types[i % 5];
	u->ut_pid = 1000 + i;
	u->ut_tv.tv_sec = 1700000000 + i;
	if (i == 3) {
		/* Full-width fields have no terminating NUL. */
		memset(u->ut_user, 'u', sizeof(u->ut_user));
		memset(u->ut_host, 'h', sizeof(u->ut_host));
		memset(u->ut_line, 'l', sizeof(u->ut_line));
		memcpy(u->ut_id, "a\0b\377", sizeof(u->ut_id));
		return;
	}
	snprintf(u->ut_user, sizeof(u->ut_user), "%s%d", tag, i);
	snprintf(u->ut_line, sizeof(u->ut_line), "pts/%d", i);
	snprintf(u->ut_host, sizeof(u->ut_host), i % 2 ? "10.0.0.%d" : "", i);
	snprintf(u->ut_id, sizeof(u->ut_id), "%d", i);
}

static void write_file(const char *path, int rows, int tail, const char *tag, int only)
{
	FILE *f = fopen(path, "w");
	if (!f)
		abort();
	for (int i = 0; i < rows + (tail > 0); ++i) {
		struct utmpx u;
		make_record(&u, i, tag);
		if (only)
			u.ut_type = (short)only;
		if (fwrite(&u, i < rows ? sizeof(u) : (size_t)tail, 1, f) != 1)
			abort();
	}
	fclose(f);
}

/* Both native forms against getutxent() on the file that utmpxname() names. */
static void compare(int rows, int tail, int direct)
{
	static struct utmpx want[MAX_ROWS + 1];
	size_t expected = 0;
	struct utmpx *u;

	__real_setutxent();
	while ((u = __real_getutxent()) != NULL)
		if (u->ut_type == USER_PROCESS)
			want[expected++] = *u;
	endutxent();

	for (int owned = 0; owned < 2; ++owned) {
		size_t entries = 12345;
		struct itimerval timer = { { 0, 0 }, { 100, 600000 } }, left;

		libc_calls = locks = bad_calls = 0;
		last_fd = -1;
		setitimer(ITIMER_REAL, &timer, NULL);
		armed = 1;
		sg_user_stats *got = owned ? sg_get_user_stats_r(&entries) : sg_get_user_stats(&entries);
		armed = 0;
		getitimer(ITIMER_REAL, &left);
		alarm(0);

		check(got != NULL && entries == expected, "row count", rows, tail);
		check(!descriptor_open() && !bad_calls, "descriptor handling", rows, tail);
		if (direct) {
			/* alarm() rounds 100.6 seconds up to 101. */
			check(left.it_value.tv_sec < 100 || (left.it_value.tv_sec == 100 && left.it_value.tv_usec <= 600000),
				"the caller's alarm was moved", rows, tail);
			check(libc_calls == 0 && locks <= 1, "one lock for the whole file", rows, tail);
		} else {
			check(libc_calls > 0, "getutxent() reads the records", rows, tail);
		}
		for (size_t i = 0; got && i < entries && i < expected; ++i) {
			const struct utmpx *w = &want[i];
			char user[sizeof(w->ut_user) + 1] = "", host[sizeof(w->ut_host) + 1] = "", line[sizeof(w->ut_line) + 1] = "";
			memcpy(user, w->ut_user, sizeof(w->ut_user));
			memcpy(host, w->ut_host, sizeof(w->ut_host));
			memcpy(line, w->ut_line, sizeof(w->ut_line));
			check(!strcmp(got[i].login_name, user) && !strcmp(got[i].hostname, host)
				&& !strcmp(got[i].device, line) && got[i].pid == w->ut_pid
				&& got[i].login_time == w->ut_tv.tv_sec
				&& got[i].record_id_size == sizeof(w->ut_id)
				&& !memcmp(got[i].record_id, w->ut_id, sizeof(w->ut_id)), "row", rows, tail);
		}
		if (owned)
			sg_free_stats_buf(got);
	}
}

static void test_busy_lock(void)
{
	int ready[2];
	char byte;
	write_file(held_path, 10, 0, "old", 0);
	if (pipe(ready))
		abort();
	pid_t child = fork();
	if (child == 0) {
		int fd = __real_open(held_path, O_RDWR);
		struct flock lock = { .l_type = F_WRLCK, .l_whence = SEEK_SET };
		if (fd < 0 || __real_fcntl(fd, F_SETLK, &lock) || write(ready[1], "x", 1) != 1)
			_exit(1);
		usleep(300000);
		for (int i = 0; i < 10; ++i) {
			struct utmpx u;
			make_record(&u, i, "new");
			if (pwrite(fd, &u, sizeof(u), (off_t)(i * sizeof(u))) != sizeof(u))
				_exit(1);
		}
		_exit(0); /* releases the lock */
	}
	if (read(ready[0], &byte, 1) != 1)
		abort();
	redirect = held_path;
	utmpxname(held_path);
	size_t entries = 0;
	libc_calls = 0;
	armed = 1;
	sg_user_stats *got = sg_get_user_stats(&entries);
	armed = 0;
	check(libc_calls > 0 && entries == 4 && !strcmp(got[0].login_name, "new1"), "records of the writer that held the lock", 10, 0);
	check(!descriptor_open(), "descriptor left open", 10, 0);
	int status = 1;
	waitpid(child, &status, 0);
	check(status == 0, "writer", 10, 0);
}

/* Every allocation of a sample fails once: no descriptor or mutex stays held. */
static void test_allocation_failures(void)
{
	int failed = 0;
	write_file(utmp_path, 40, 0, "user", 0);
	redirect = utmp_path;
	utmpxname(utmp_path);
	for (int at = 1; ; ++at) {
		size_t entries = 0;
		fail_at = at;
		allocs = 0;
		armed = 1;
		sg_user_stats *got = sg_get_user_stats_r(&entries);
		armed = 0;
		fail_at = 0;
		if (got) {
			sg_free_stats_buf(got);
			break;
		}
		++failed;
		check(!descriptor_open(), "descriptor left open", 40, at);
		compare(40, 0, 1);
	}
	check(failed > 16 * 4, "allocation failures were injected", 40, failed);
}

int main(int argc, char **argv)
{
	/* The reader takes 32 records at a time. */
	static const int sizes[] = { 0, 1, 2, 31, 32, 33, 63, 64, 65, MAX_ROWS };
	static const int tails[] = { 0, 1, sizeof(struct utmpx) - 1 };

	if (argc != 2)
		return 2;
	snprintf(utmp_path, sizeof(utmp_path), "%s/utmp", argv[1]);
	snprintf(utmpx_path, sizeof(utmpx_path), "%s/utmpx", argv[1]);
	snprintf(held_path, sizeof(held_path), "%s/held", argv[1]);
	if (sg_init(1) != SG_ERROR_NONE)
		return 2;

	redirect = utmp_path;
	utmpxname(utmp_path);
	compare(-1, 0, 1); /* no file */
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
		for (size_t j = 0; j < sizeof(tails) / sizeof(tails[0]); ++j) {
			write_file(utmp_path, sizes[i], tails[j], "user", 0);
			compare(sizes[i], tails[j], 1);
		}
	write_file(utmp_path, 40, 0, "user", DEAD_PROCESS);
	compare(40, 0, 1);

	redirect = argv[1]; /* a directory opens and fails to read */
	utmpxname(argv[1]);
	compare(-2, 0, 1);

	/* glibc reads the utmpx file when there is one. */
	write_file(utmp_path, 10, 0, "user", 0);
	write_file(utmpx_path, 25, 0, "other", 0);
	redirect = utmp_path;
	utmpxname(utmpx_path);
	utmpx_exists = 1;
	compare(25, 0, 0);
	utmpx_exists = 0;

	test_busy_lock();
	test_allocation_failures();

	sg_shutdown();
	if (failures)
		return 1;
	puts("PASS: login records match getutxent() and leave the alarm alone");
	return 0;
}
#endif
