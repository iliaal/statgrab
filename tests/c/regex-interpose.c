/* Linux regression driver: the program exports its own regcomp(),
 * regexec(), and regfree(), as PHP does when it links oniguruma's libonig.
 * libstatgrab must still parse /proc/net/dev and /proc/filesystems with
 * glibc's regex. */
#define _GNU_SOURCE
#include <errno.h>
#include <locale.h>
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
 * Only /proc/filesystems, its regex, and the name fixture's mount table
 * are intercepted. */
static int discovery_mode, fixture_count, discovery_opens, regex_failures;
static int read_faults, read_closes;
static char read_input[8192];
static size_t read_length, read_offset;

static ssize_t read_interrupted(void *cookie, char *buffer, size_t size)
{
	(void)cookie;
	if (read_offset == read_length) {
		++read_faults;
		errno = EIO;
		return -1;
	}
	if (size > read_length - read_offset)
		size = read_length - read_offset;
	memcpy(buffer, read_input + read_offset, size);
	read_offset += size;
	return (ssize_t)size;
}

static int close_interrupted(void *cookie)
{
	(void)cookie;
	++read_closes;
	return 0;
}

static const char names_fixture[] =
	"nodev\tbinfmt_misc\nnodev\tfoo_bar\n\tfoo\n\t9p\n"
	"nodev \t rpc_pipefs\n\tcustom-fs\n\tfuse.demo  trailing\n\tfs42\r\n"
	"no_separator\nnodev\nnodev\t\nnode-v\treject\n\t_bad\nnodev\rwrong\n"
	"\tlast_name";
static const char *const names_expected[] = {
	"9p", "binfmt_misc", "custom-fs", "foo", "foo_bar", "fs42", "fuse.demo", "last_name", "rpc_pipefs"
};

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
	if (discovery_mode >= 5) {
		for (int i = fixture_count; i > 0; --i)
			read_length += (size_t)snprintf(read_input + read_length,
				sizeof(read_input) - read_length, "\tfs%03d\n", i);
		if (discovery_mode == 6)
			read_length += (size_t)snprintf(read_input + read_length,
				sizeof(read_input) - read_length, "nodev\tpartial");
		cookie_io_functions_t io = { .read = read_interrupted, .close = close_interrupted };
		FILE *f = fopencookie(NULL, mode, io);
		if (!f) abort();
		return f;
	}
	FILE *stream = tmpfile();
	if (stream != NULL) {
		if (discovery_mode == 4) {
			fputs(names_fixture, stream);
		} else {
			for (int i = fixture_count; i > 0; --i) {
				fprintf(stream, "%s\tfs%03d\n", i % 2 ? "nodev" : "", i);
			}
		}
		rewind(stream);
	}
	return stream;
}

FILE *__real_setmntent(const char *path, const char *mode);
FILE *__wrap_setmntent(const char *path, const char *mode)
{
	if (discovery_mode < 4)
		return __real_setmntent(path, mode);
	FILE *stream = tmpfile();
	if (stream != NULL) {
		if (discovery_mode >= 5) {
			fputs("real / ext4 rw 0 0\n"
			      "partial / partial rw 0 0\n"
			      "first / fs001 rw 0 0\n"
			      "tmp / tmpfs rw 0 0\n", stream);
			rewind(stream);
			return stream;
		}
		fputs("correct / binfmt_misc rw 0 0\n"
		      "prefix / binfmt rw 0 0\n"
		      "control / foo rw 0 0\n"
		      "underscore / foo_bar rw 0 0\n"
		      "hyphen / custom-fs rw 0 0\n"
		      "dot / fuse.demo rw 0 0\n"
		      "wrong / fuse rw 0 0\n", stream);
		rewind(stream);
	}
	return stream;
}

int __real_sg_regcomp(regex_t *preg, const char *pattern, int flags);
int __wrap_sg_regcomp(regex_t *preg, const char *pattern, int flags)
{
	if (discovery_mode == 2 && strcmp(pattern, "^([[:alnum:]]+)?[[:blank:]]+([[:alnum:]][^[:space:]]*)") == 0) {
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
	const size_t wanted = discovery_mode == 3 ? (size_t)fixture_count :
		discovery_mode == 4 ? sizeof(names_expected) / sizeof(*names_expected) : sizeof(expected) / sizeof(*expected);
	int ok = discovery_opens == 1 && regex_failures == (discovery_mode == 2)
		&& foreign_calls == 0 && fs != NULL && count == wanted && fs[count] == NULL
		&& (read_faults > 0) == (discovery_mode >= 5) && read_closes == (discovery_mode >= 5);
	printf("discovery=%d entries=%zu opens=%d regex_failures=%d\n",
		discovery_mode, count, discovery_opens, regex_failures);
	for (size_t i = 0; fs != NULL && i < count; ++i) {
		printf("%s\n", fs[i] ? fs[i] : "(null)");
		if (ok) {
			char name[32];
			snprintf(name, sizeof(name), "fs%03zu", i + 1);
			ok = fs[i] && strcmp(fs[i], discovery_mode == 3 ? name :
				discovery_mode == 4 ? names_expected[i] : expected[i]) == 0;
		}
	}
	if (discovery_mode == 4) {
		/* The exact discovery strings are also the mount filter. A fake
		 * mount using a truncated name must not replace its real type. */
		const char *expected_types[] = {"binfmt_misc", "foo", "foo_bar", "custom-fs", "fuse.demo"};
		size_t mounts = 0;
		sg_fs_stats *stats = sg_get_fs_stats(&mounts);
		int mount_ok = stats != NULL && mounts == sizeof(expected_types) / sizeof(*expected_types);
		for (size_t i = 0; stats != NULL && i < mounts; ++i) {
			printf("mount: %s\n", stats[i].fs_type);
			if (mount_ok && strcmp(stats[i].fs_type, expected_types[i]))
				mount_ok = 0;
		}
		ok = ok && mount_ok;
	}
	if (discovery_mode >= 5) {
		size_t mounts = 0;
		sg_fs_stats *stats = sg_get_fs_stats(&mounts);
		ok = ok && stats && mounts == 2 && !strcmp(stats[0].fs_type, "ext4")
			&& !strcmp(stats[1].fs_type, "tmpfs");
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
		if (discovery_mode < 1 || discovery_mode > 6 || fixture_count < 0 || fixture_count > 999 ||
		    (discovery_mode >= 5 && fixture_count > 32)) {
			return 2;
		}
		if (discovery_mode == 4 && setlocale(LC_ALL, "") == NULL) {
			fputs("FAIL: requested locale unavailable\n", stderr);
			return 1;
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
