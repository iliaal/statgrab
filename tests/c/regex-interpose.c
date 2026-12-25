/* Linux regression driver: the program exports its own regcomp(),
 * regexec(), and regfree(), as PHP does when it links oniguruma's libonig.
 * libstatgrab must still parse /proc/net/dev and /proc/filesystems with
 * glibc's regex. */
#define _GNU_SOURCE
#include <errno.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <statgrab.h>

static int foreign_calls;

int regcomp(regex_t *preg, const char *regex, int cflags)
{
	(void)preg;
	(void)regex;
	(void)cflags;
	foreign_calls++;
	return REG_ESPACE;
}

int regexec(const regex_t *preg, const char *string, size_t nmatch, regmatch_t pmatch[], int eflags)
{
	(void)preg;
	(void)string;
	(void)nmatch;
	(void)pmatch;
	(void)eflags;
	foreign_calls++;
	return REG_NOMATCH;
}

void regfree(regex_t *preg)
{
	(void)preg;
	foreign_calls++;
}

/* Run each discovery case in a fresh process: the filesystem list is global.
 * Only /proc/filesystems and its own regex are intercepted. */
static int discovery_mode, fixture_count, discovery_opens, regex_failures;

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode)
{
	if (!discovery_mode || strcmp(path, "/proc/filesystems") != 0) {
		return __real_fopen(path, mode);
	}
	++discovery_opens;
	if (discovery_mode == 1) {
		errno = EACCES;
		return NULL;
	}
	FILE *stream = tmpfile();
	if (stream != NULL) {
		for (int i = fixture_count; i > 0; --i) {
			fprintf(stream, "%s\tfs%03d\n", i % 2 ? "nodev" : "", i);
		}
		rewind(stream);
	}
	return stream;
}

int __real_sg_regcomp(regex_t *preg, const char *pattern, int flags);
int __wrap_sg_regcomp(regex_t *preg, const char *pattern, int flags)
{
	if (discovery_mode == 2 && strcmp(pattern, "^([[:alnum:]]+)?[[:blank:]]+([[:alnum:]]+)") == 0) {
		++regex_failures;
		return REG_ESPACE;
	}
	return __real_sg_regcomp(preg, pattern, flags);
}

static int check_discovery(void)
{
	const char *expected[] = {
		"adfs", "affs", "befs", "bfs", "btrfs", "cifs", "efs", "ext2", "ext3", "ext4",
		"hfs", "hfsplus", "hpfs", "jffs", "jffs2", "jfs", "minix", "msdos", "nfs", "ntfs",
		"ocfs", "qnx4", "ramfs", "reiserfs", "rootfs", "sysv", "tmpfs", "udf", "ufs",
		"umsdos", "v7", "vfat", "vxfs", "xfs"
	};
	size_t count = 0;
	if (sg_init(1) != SG_ERROR_NONE) {
		fputs("FAIL: sg_init failed\n", stderr);
		return 1;
	}
	const char **fs = sg_get_valid_filesystems(&count);
	const size_t wanted = discovery_mode == 3 ? (size_t)fixture_count : sizeof(expected) / sizeof(*expected);
	int ok = discovery_opens == 1 && regex_failures == (discovery_mode == 2)
		&& foreign_calls == 0 && fs != NULL && count == wanted && fs[count] == NULL;
	printf("discovery=%d entries=%zu opens=%d regex_failures=%d\n",
		discovery_mode, count, discovery_opens, regex_failures);
	for (size_t i = 0; fs != NULL && i < count; ++i) {
		printf("%s\n", fs[i] ? fs[i] : "(null)");
		if (ok) {
			char name[32];
			snprintf(name, sizeof(name), "fs%03zu", i + 1);
			ok = fs[i] && strcmp(fs[i], discovery_mode == 3 ? name : expected[i]) == 0;
		}
	}
	sg_shutdown();
	puts(ok ? "PASS: filesystem discovery" : "FAIL: filesystem discovery");
	return !ok;
}

int main(int argc, char **argv)
{
	if (argc == 3) {
		discovery_mode = atoi(argv[1]);
		fixture_count = atoi(argv[2]);
		if (discovery_mode < 1 || discovery_mode > 3 || fixture_count < 0 || fixture_count > 999) {
			return 2;
		}
		return check_discovery();
	}
	if (argc != 1) {
		return 2;
	}
	size_t ifaces = 0, fs_types = 0;
	int rc = 0;

	sg_init(1);
	sg_get_network_io_stats(&ifaces);
	sg_get_valid_filesystems(&fs_types);
	printf("network rows=%zu valid filesystems=%zu foreign regex calls=%d\n",
		ifaces, fs_types, foreign_calls);
	if (ifaces == 0 || fs_types == 0 || foreign_calls != 0) {
		printf("FAIL: libstatgrab used the program's regex functions\n");
		rc = 1;
	} else {
		printf("PASS\n");
	}
	sg_shutdown();
	return rc;
}
