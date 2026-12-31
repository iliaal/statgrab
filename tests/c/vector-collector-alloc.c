/* Verify the shared VECTOR_UPDATE allocation-error branch at Linux collectors
 * that pass a sum rather than a bare count. Ordinary and empty results are
 * controls; synthetic rows never depend on the machine's actual logins/disks. */
#define _GNU_SOURCE
#include <errno.h>
#include <mntent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <utmp.h>
#include <utmpx.h>
#include <statgrab.h>

#ifndef COLLECTOR_FOPEN
#define COLLECTOR_FOPEN fopen
#endif
#define CAT2(a,b) a##b
#define CAT(a,b) CAT2(a,b)
#define WRAP(f) CAT(__wrap_,f)
#define REAL(f) CAT(__real_,f)

enum collector { NETWORK, DISK, FILESYSTEM, UTMPX, UTMP };
static enum collector collector;
static int armed, inject, rows, hit, opened, closed, login_active, login_index;
static FILE *fixture;
void *__real_realloc(void *, size_t);
FILE *REAL(COLLECTOR_FOPEN)(const char *, const char *);
int __real_fclose(FILE *);
FILE *__real_setmntent(const char *, const char *);
int __real_endmntent(FILE *);
int __real_access(const char *, int);

void *__wrap_realloc(void *ptr, size_t size)
{
	if (armed && inject && !hit && (fixture || login_active) && size > 1024) {
		++hit;
		errno = ENOMEM;
		return NULL;
	}
	return __real_realloc(ptr, size);
}

FILE *WRAP(COLLECTOR_FOPEN)(const char *path, const char *mode)
{
	if (!armed || !((collector == NETWORK && !strcmp(path, "/proc/net/dev")) ||
			(collector == DISK && !strcmp(path, "/proc/diskstats"))))
		return REAL(COLLECTOR_FOPEN)(path, mode);
	fixture = tmpfile();
	if (!fixture)
		abort();
	++opened;
	if (collector == NETWORK)
		fputs("heading\nheading\n", fixture);
	for (int i = 0; i < rows; ++i) {
		if (collector == NETWORK)
			fprintf(fixture, "if%d: 100 10 0 0 0 0 0 0 200 20 0 0 0 0 0 0\n", i);
		else
			fprintf(fixture, "8 %d sd%d 10 0 100 0 20 0 200 0 0 0 0\n", i, i);
	}
	rewind(fixture);
	return fixture;
}

int __wrap_fclose(FILE *file)
{
	if (file == fixture) {
		++closed;
		fixture = NULL;
	}
	return __real_fclose(file);
}

FILE *__wrap_setmntent(const char *path, const char *mode)
{
	if (!armed || collector != FILESYSTEM)
		return __real_setmntent(path, mode);
	fixture = tmpfile();
	if (!fixture)
		abort();
	++opened;
	for (int i = 0; i < rows; ++i)
		fprintf(fixture, "disk%d / samplefs rw 0 0\n", i);
	rewind(fixture);
	return fixture;
}

int __wrap_endmntent(FILE *file)
{
	if (file == fixture) {
		++closed;
		fixture = NULL;
	}
	return __real_endmntent(file);
}

/* The bundled reader leaves the records to getutxent() when utmpx exists. */
int __wrap_access(const char *path, int mode)
{
	return armed && !strcmp(path, _PATH_UTMP "x") ? 0 : __real_access(path, mode);
}

void __wrap_setutxent(void)
{
	login_active = 1;
	login_index = 0;
	++opened;
}

struct utmpx *__wrap_getutxent(void)
{
	static struct utmpx record;
	if (collector != UTMPX || login_index++ >= rows)
		return NULL;
	memset(&record, 0, sizeof(record));
	record.ut_type = USER_PROCESS;
	snprintf(record.ut_user, sizeof(record.ut_user), "worker%d", login_index);
	return &record;
}

void __wrap_endutxent(void)
{
	login_active = 0;
	++closed;
}

void __wrap_setutent(void)
{
	login_active = 1;
	login_index = 0;
	++opened;
}

struct utmp *__wrap_getutent(void)
{
	static struct utmp record;
	if (collector != UTMP || login_index++ >= rows)
		return NULL;
	memset(&record, 0, sizeof(record));
	record.ut_type = USER_PROCESS;
	snprintf(record.ut_user, sizeof(record.ut_user), "worker%d", login_index);
	return &record;
}

void __wrap_endutent(void)
{
	login_active = 0;
	++closed;
}

int main(int argc, char **argv)
{
	if (argc != 5)
		return 2;
	collector = atoi(argv[1]);
	inject = atoi(argv[2]);
	rows = atoi(argv[3]);
	int owned = atoi(argv[4]);
	if (collector < NETWORK || collector > UTMP || sg_init(1) != SG_ERROR_NONE)
		return 2;
	if (collector == FILESYSTEM) {
		const char *selected[] = {"samplefs", NULL};
		if (sg_set_valid_filesystems(selected) != SG_ERROR_NONE)
			return 2;
	}
	armed = 1;
	size_t entries = 99;
	void *result = NULL;
	switch (collector) {
	case NETWORK:
		result = owned == 2 ? sg_get_network_io_stats_diff(&entries) :
			owned ? sg_get_network_io_stats_r(&entries) : sg_get_network_io_stats(&entries);
		break;
	case DISK:
		result = owned == 2 ? sg_get_disk_io_stats_diff(&entries) :
			owned ? sg_get_disk_io_stats_r(&entries) : sg_get_disk_io_stats(&entries);
		break;
	case FILESYSTEM:
		result = owned ? sg_get_fs_stats_r(&entries) : sg_get_fs_stats(&entries);
		break;
	default:
		result = owned ? sg_get_user_stats_r(&entries) : sg_get_user_stats(&entries);
		break;
	}
	armed = 0;
	sg_error error = sg_get_error();
	int saved_errno = sg_get_error_errno();
	int ok = !fixture && !login_active && opened == closed &&
		(inject ? hit == 1 && !result && !entries && error == SG_ERROR_MALLOC &&
		 saved_errno == ENOMEM : !hit && entries == (size_t)rows && error == SG_ERROR_NONE);
	printf("%s collector=%d owned=%d fault=%d rows=%d entries=%zu error=%d errno=%d opened=%d closed=%d injected=%d\n",
		ok ? "PASS" : "FAIL", collector, owned, inject, rows, entries, error, saved_errno, opened, closed, hit);
	if (owned == 1 && result)
		sg_free_stats_buf(result);
	sg_shutdown();
	return !ok;
}
