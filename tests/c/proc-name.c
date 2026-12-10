/* Linux regression driver for process names in sg_get_process_stats().
 * The kernel writes /proc/PID/stat as "pid (name) state ...", and the name
 * may hold ')', whitespace and newlines. Each row sets this process's name
 * with PR_SET_NAME, then checks that its own row carries that name and that
 * the fields after it (state, parent, group) still parse. The kernel keeps
 * the first 15 bytes of a name. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <statgrab.h>

static const char *const names[] = {
	"plain",
	"p q",
	"a)b",
	"(sd-pam)",
	"foo)bar baz",
	")) ((",
	"()",
	") S 1 2 3",
	"x\nS)",
	" a b c d e f g ",   /* 8 runs of whitespace */
	"abcdefghijklm)",    /* 14 bytes */
	"abcdefghijklmn)",   /* 15 bytes, the kernel's limit */
	"abcdefghijklmno)",  /* 16 bytes, kept as the first 15 */
	"",
};

static void show(const char *s)
{
	putchar('"');
	for (; *s; s++) {
		if (*s == '\n') {
			fputs("\\n", stdout);
		} else {
			putchar(*s);
		}
	}
	putchar('"');
}

int main(void)
{
	size_t i, j, n;
	int failed = 0;

	if (sg_init(0) != SG_ERROR_NONE) {
		printf("FAIL: sg_init: %s\n", sg_str_error(sg_get_error()));
		return 1;
	}
	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		char want[16];
		const sg_process_stats *ps, *row = NULL;

		snprintf(want, sizeof(want), "%s", names[i]);
		if (prctl(PR_SET_NAME, names[i], 0, 0, 0) != 0) {
			perror("prctl");
			return 1;
		}
		ps = sg_get_process_stats(&n);
		if (ps == NULL) {
			printf("FAIL: sg_get_process_stats: %s\n", sg_str_error(sg_get_error()));
			return 1;
		}
		for (j = 0; j < n; j++) {
			if (ps[j].pid == getpid()) {
				row = &ps[j];
				break;
			}
		}
		if (row == NULL) {
			fputs("FAIL ", stdout);
			show(want);
			puts(": no row for this process");
			failed = 1;
			continue;
		}
		if (strcmp(row->process_name ? row->process_name : "(null)", want) != 0
				|| row->state != SG_PROCESS_STATE_RUNNING
				|| row->parent != getppid() || row->pgid != getpgrp()) {
			fputs("FAIL ", stdout);
			show(want);
			fputs(": got ", stdout);
			show(row->process_name ? row->process_name : "(null)");
			printf(" state=%d parent=%d pgid=%d\n",
				(int)row->state, (int)row->parent, (int)row->pgid);
			failed = 1;
			continue;
		}
		fputs("ok ", stdout);
		show(want);
		putchar('\n');
	}
	sg_shutdown();
	return failed;
}
