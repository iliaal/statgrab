/*
  +----------------------------------------------------------------------+
  | Copyright (c) The PHP Group                                          |
  +----------------------------------------------------------------------+
  | This source file is subject to version 3.01 of the PHP license,      |
  | that is bundled with this package in the file LICENSE, and is        |
  | available through the world-wide-web at the following url:           |
  | https://www.php.net/license/3_01.txt                                 |
  +----------------------------------------------------------------------+
  | Author: Ilia Alshanetsky <ilia@ilia.ws>                              |
  +----------------------------------------------------------------------+
*/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <statgrab.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

#include "php.h"
#include "SAPI.h"
#include "ext/standard/info.h"
#include "Zend/zend_exceptions.h"
#include "php_statgrab.h"
#include "statgrab_arginfo.h"

static int sg_initialized = 0;

/* libstatgrab keeps the last error per thread until a later call on that
 * thread succeeds, so without this flag sg_error_details() would report an
 * error left by an earlier request served on the same thread. */
ZEND_TLS bool php_sg_request_error = false;

/* libstatgrab keeps the valid-filesystems list in an unlocked process-global
 * that sg_set_valid_filesystems() frees and replaces, while
 * sg_get_fs_stats() reads it and sg_get_valid_filesystems() returns it
 * live. Readers share the lock so one slow statvfs() does not queue every
 * other thread's walk behind it; only the setter excludes them. glibc's
 * default rwlock prefers readers, so a setter queued behind a hung walk does
 * not block later readers. The locked regions make no Zend calls, so a
 * bailout cannot leave the lock held. */
#ifdef ZTS
# include <pthread.h>
static pthread_rwlock_t php_sg_fs_lock = PTHREAD_RWLOCK_INITIALIZER;
# define PHP_SG_FS_RDLOCK() pthread_rwlock_rdlock(&php_sg_fs_lock)
# define PHP_SG_FS_WRLOCK() pthread_rwlock_wrlock(&php_sg_fs_lock)
# define PHP_SG_FS_UNLOCK() pthread_rwlock_unlock(&php_sg_fs_lock)
#else
# define PHP_SG_FS_RDLOCK()
# define PHP_SG_FS_WRLOCK()
# define PHP_SG_FS_UNLOCK()
#endif

/* Any local user controls their own argv, which libstatgrab reads in full,
 * so cap each proc_title copied into PHP memory. */
#define PHP_SG_PROC_TITLE_MAX 4096
#define PHP_SG_PROC_TITLE_CACHE_SIZE 4

/* Engines with ZEND_HAS_OOM() queue the memory-limit error instead of
 * bailing out of the allocation that crosses memory_limit, then terminate
 * the process with _exit() at the hard limit (twice memory_limit by
 * default). Row loops stop once the error is queued so the engine can
 * report it. */
#ifdef ZEND_HAS_OOM
# define PHP_SG_HAS_OOM() ZEND_HAS_OOM()
#else
# define PHP_SG_HAS_OOM() false
#endif

static void php_sg_emit_error(void)
{
	sg_error code = sg_get_error();
	php_sg_request_error = true;
	php_error_docref(NULL, E_WARNING, "libstatgrab: %s (code %d)",
		sg_str_error(code), (int)code);
}

#define PHP_SG_ADD_DOUBLE(arr, key, val) \
	add_assoc_double_ex((arr), (key), sizeof(key) - 1, (double)(val))
#define PHP_SG_ADD_LONG(arr, key, val) \
	add_assoc_long_ex((arr), (key), sizeof(key) - 1, (zend_long)(val))
#define PHP_SG_ADD_BOOL(arr, key, val) \
	add_assoc_bool_ex((arr), (key), sizeof(key) - 1, (val) ? 1 : 0)
#define PHP_SG_ADD_STRING_OR_EMPTY(arr, key, val) do {                       \
	const char *_v = (val);                                                  \
	add_assoc_string_ex((arr), (key), sizeof(key) - 1, (char *)(_v ? _v : "")); \
} while (0)

/* A zero-tick diff makes libstatgrab divide 0 by 0. Keep CPU samples
 * usable as numbers (including JSON) without changing finite percentages. */
static double php_sg_finite_cpu_percent(double value)
{
	return zend_finite(value) ? value : 0.0;
}

static void php_sg_cpu_percent(zval *return_value, zend_long source)
{
	size_t entries = 0;
	sg_cpu_percents *cpu = NULL;
	int cpu_owned = 0;

	switch (source) {
	case sg_entire_cpu_percent: {
		/* Explicit sampling avoids first-call NULL; _r returns owned memory. */
		sg_cpu_stats *stats = sg_get_cpu_stats(&entries);
		if (stats == NULL || entries == 0) {
			php_sg_emit_error();
			RETVAL_FALSE;
			return;
		}
		cpu = sg_get_cpu_percents_r(stats, &entries);
		cpu_owned = 1;
		break;
	}
	case sg_last_diff_cpu_percent:
	case sg_new_diff_cpu_percent:
		cpu = sg_get_cpu_percents_of((sg_cpu_percent_source)source, &entries);
		if (cpu != NULL && entries == 0) {
			/* Before the diff vector exists, libstatgrab returns one row
			 * but reports the empty diff vector's count. */
			entries = 1;
		}
		break;
	default:
		php_error_docref(NULL, E_WARNING,
			"invalid CPU percent source " ZEND_LONG_FMT, source);
		RETVAL_FALSE;
		return;
	}

	if (cpu == NULL || entries == 0) {
		if (cpu_owned && cpu) {
			sg_free_stats_buf(cpu);
		}
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	/* The entire-CPU sample owns a libc allocation. Copy its scalar fields
	 * and release it before any Zend allocation can bail out. Diff samples
	 * are borrowed from libstatgrab and must not be freed. */
	sg_cpu_percents snapshot;
	if (cpu_owned) {
		snapshot = *cpu;
		sg_free_stats_buf(cpu);
		cpu = &snapshot;
	}

	array_init(return_value);
	PHP_SG_ADD_DOUBLE(return_value, "user",         php_sg_finite_cpu_percent(cpu[0].user));
	PHP_SG_ADD_DOUBLE(return_value, "kernel",       php_sg_finite_cpu_percent(cpu[0].kernel));
	PHP_SG_ADD_DOUBLE(return_value, "idle",         php_sg_finite_cpu_percent(cpu[0].idle));
	PHP_SG_ADD_DOUBLE(return_value, "iowait",       php_sg_finite_cpu_percent(cpu[0].iowait));
	PHP_SG_ADD_DOUBLE(return_value, "swap",         php_sg_finite_cpu_percent(cpu[0].swap));
	PHP_SG_ADD_DOUBLE(return_value, "nice",         php_sg_finite_cpu_percent(cpu[0].nice));
	PHP_SG_ADD_LONG  (return_value, "previous_run", cpu[0].time_taken);
}

static void php_sg_cpu_stats(zval *return_value, int diff)
{
	size_t entries = 0;
	sg_cpu_stats *cpu = diff
		? sg_get_cpu_stats_diff(&entries)
		: sg_get_cpu_stats(&entries);

	if (cpu == NULL || entries == 0) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	PHP_SG_ADD_LONG(return_value, "user",                          cpu[0].user);
	PHP_SG_ADD_LONG(return_value, "kernel",                        cpu[0].kernel);
	PHP_SG_ADD_LONG(return_value, "idle",                          cpu[0].idle);
	PHP_SG_ADD_LONG(return_value, "iowait",                        cpu[0].iowait);
	PHP_SG_ADD_LONG(return_value, "swap",                          cpu[0].swap);
	PHP_SG_ADD_LONG(return_value, "nice",                          cpu[0].nice);
	PHP_SG_ADD_LONG(return_value, "total",                         cpu[0].total);
	PHP_SG_ADD_LONG(return_value, "context_switches",              cpu[0].context_switches);
	PHP_SG_ADD_LONG(return_value, "voluntary_context_switches",    cpu[0].voluntary_context_switches);
	PHP_SG_ADD_LONG(return_value, "involuntary_context_switches",  cpu[0].involuntary_context_switches);
	PHP_SG_ADD_LONG(return_value, "syscalls",                      cpu[0].syscalls);
	PHP_SG_ADD_LONG(return_value, "interrupts",                    cpu[0].interrupts);
	PHP_SG_ADD_LONG(return_value, "soft_interrupts",               cpu[0].soft_interrupts);
	PHP_SG_ADD_LONG(return_value, "previous_run",                  cpu[0].systime);
}

/* Multipath/LVM can repeat names; preserve duplicate rows with numeric keys.
 * Normalize numeric names once and insert only when the key is absent. */
static void php_sg_add_named_row(zval *return_value, const char *name, zval *row)
{
	HashTable *rows = Z_ARRVAL_P(return_value);
	if (name) {
		size_t len = strlen(name);
		zend_ulong index;
		zval *added = ZEND_HANDLE_NUMERIC_STR(name, len, index)
			? zend_hash_index_add(rows, index, row)
			: zend_hash_str_add(rows, name, len, row);
		if (added) {
			return;
		}
	}
	if (add_next_index_zval(return_value, row) == FAILURE) {
		/* A numeric name may occupy PHP_INT_MAX, exhausting append keys.
		 * Start at the row count and find a free non-negative integer key. */
		zend_ulong key = zend_hash_num_elements(rows);
		while (zend_hash_index_exists(rows, key)) {
			key++;
		}
		zend_hash_index_add_new(rows, key, row);
	}
}

static void php_sg_diskio(zval *return_value, int diff)
{
	size_t entries = 0;
	sg_disk_io_stats *dst = diff
		? sg_get_disk_io_stats_diff(&entries)
		: sg_get_disk_io_stats(&entries);

	if (dst == NULL) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	if (entries == 0 || PHP_SG_HAS_OOM()) {
		return;
	}

	/* All rows retain the same request-local field-name strings. */
	zend_string *read_key = zend_string_init(ZEND_STRL("read"), 0);
	zend_string *written_key = zend_string_init(ZEND_STRL("written"), 0);
	zend_string *time_key = zend_string_init(ZEND_STRL("time_frame"), 0);

	for (size_t i = 0; i < entries && !PHP_SG_HAS_OOM(); i++) {
		zval row, value;
		array_init(&row);
		ZVAL_LONG(&value, (zend_long) dst[i].read_bytes);
		zend_hash_add_new(Z_ARRVAL(row), read_key, &value);
		ZVAL_LONG(&value, (zend_long) dst[i].write_bytes);
		zend_hash_add_new(Z_ARRVAL(row), written_key, &value);
		ZVAL_LONG(&value, (zend_long) dst[i].systime);
		zend_hash_add_new(Z_ARRVAL(row), time_key, &value);

		php_sg_add_named_row(return_value, dst[i].disk_name, &row);
	}
	zend_string_release(time_key);
	zend_string_release(written_key);
	zend_string_release(read_key);
}

/* Keep filesystem field order and value types in one list. */
#define PHP_SG_FS_FIELDS(X) \
	X(device_name, STRING, mount->device_name ? mount->device_name : "") \
	X(device_canonical, STRING, mount->device_canonical ? mount->device_canonical : "") \
	X(fs_type, STRING, mount->fs_type ? mount->fs_type : "") \
	X(mnt_point, STRING, mount->mnt_point ? mount->mnt_point : "") \
	X(device_type, LONG, (zend_long) mount->device_type) \
	X(size, LONG, (zend_long) mount->size) \
	X(used, LONG, (zend_long) mount->used) \
	X(free, LONG, (zend_long) mount->free) \
	X(avail, LONG, (zend_long) mount->avail) \
	X(total_inodes, LONG, (zend_long) mount->total_inodes) \
	X(used_inodes, LONG, (zend_long) mount->used_inodes) \
	X(free_inodes, LONG, (zend_long) mount->free_inodes) \
	X(avail_inodes, LONG, (zend_long) mount->avail_inodes) \
	X(io_size, LONG, (zend_long) mount->io_size) \
	X(block_size, LONG, (zend_long) mount->block_size) \
	X(total_blocks, LONG, (zend_long) mount->total_blocks) \
	X(free_blocks, LONG, (zend_long) mount->free_blocks) \
	X(used_blocks, LONG, (zend_long) mount->used_blocks) \
	X(avail_blocks, LONG, (zend_long) mount->avail_blocks) \
	X(systime, LONG, (zend_long) mount->systime)

static void php_sg_fs(zval *return_value)
{
	size_t entries = 0;

	/* libstatgrab checks each mount against the list between statvfs()
	 * calls, so the whole walk runs under the lock. The returned vector is
	 * thread-local and safe to read after unlocking. */
	PHP_SG_FS_RDLOCK();
	sg_fs_stats *fs = sg_get_fs_stats(&entries);
	PHP_SG_FS_UNLOCK();

	if (fs == NULL) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	if (entries == 0 || PHP_SG_HAS_OOM()) {
		return;
	}

	/* Allocate each field name once; result rows retain their references. */
#define PHP_SG_FS_KEY(name, kind, value) zend_string_init(#name, sizeof(#name) - 1, 0),
	zend_string *keys[] = { PHP_SG_FS_FIELDS(PHP_SG_FS_KEY) };
#undef PHP_SG_FS_KEY

	for (size_t i = 0; i < entries && !PHP_SG_HAS_OOM(); i++) {
		const sg_fs_stats *mount = &fs[i];
		size_t field = 0;
		zval row;
		array_init_size(&row, sizeof(keys) / sizeof(keys[0]));
#define PHP_SG_FS_CELL(name, kind, value) do { \
			zval cell; \
			ZVAL_ ## kind(&cell, value); \
			zend_hash_add_new(Z_ARRVAL(row), keys[field++], &cell); \
		} while (0);
		PHP_SG_FS_FIELDS(PHP_SG_FS_CELL)
#undef PHP_SG_FS_CELL
		add_next_index_zval(return_value, &row);
	}
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		zend_string_release(keys[i]);
	}
}
#undef PHP_SG_FS_FIELDS

static void php_sg_host(zval *return_value)
{
	size_t entries = 0;
	sg_host_info *h = sg_get_host_info(&entries);

	if (h == NULL || entries == 0) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	PHP_SG_ADD_STRING_OR_EMPTY(return_value, "os_name",    h[0].os_name);
	PHP_SG_ADD_STRING_OR_EMPTY(return_value, "os_release", h[0].os_release);
	PHP_SG_ADD_STRING_OR_EMPTY(return_value, "os_version", h[0].os_version);
	PHP_SG_ADD_STRING_OR_EMPTY(return_value, "platform",   h[0].platform);
	PHP_SG_ADD_STRING_OR_EMPTY(return_value, "hostname",   h[0].hostname);
	PHP_SG_ADD_LONG(return_value, "bitwidth",   h[0].bitwidth);
	PHP_SG_ADD_LONG(return_value, "host_state", h[0].host_state);
	PHP_SG_ADD_LONG(return_value, "ncpus",      h[0].ncpus);
	PHP_SG_ADD_LONG(return_value, "maxcpus",    h[0].maxcpus);
	PHP_SG_ADD_LONG(return_value, "uptime",     h[0].uptime);
	PHP_SG_ADD_LONG(return_value, "systime",    h[0].systime);
}

static void php_sg_load(zval *return_value)
{
	size_t entries = 0;
	sg_load_stats *l = sg_get_load_stats(&entries);

	if (l == NULL || entries == 0) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	PHP_SG_ADD_DOUBLE(return_value, "min1",    l[0].min1);
	PHP_SG_ADD_DOUBLE(return_value, "min5",    l[0].min5);
	PHP_SG_ADD_DOUBLE(return_value, "min15",   l[0].min15);
	PHP_SG_ADD_LONG  (return_value, "systime", l[0].systime);
}

static void php_sg_mem(zval *return_value)
{
	size_t entries = 0;
	sg_mem_stats *m = sg_get_mem_stats(&entries);

	if (m == NULL || entries == 0) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	PHP_SG_ADD_LONG(return_value, "total",   m[0].total);
	PHP_SG_ADD_LONG(return_value, "free",    m[0].free);
	PHP_SG_ADD_LONG(return_value, "used",    m[0].used);
	PHP_SG_ADD_LONG(return_value, "cache",   m[0].cache);
	PHP_SG_ADD_LONG(return_value, "systime", m[0].systime);
}

static void php_sg_swap(zval *return_value)
{
	size_t entries = 0;
	sg_swap_stats *s = sg_get_swap_stats(&entries);

	if (s == NULL || entries == 0) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	PHP_SG_ADD_LONG(return_value, "total",   s[0].total);
	PHP_SG_ADD_LONG(return_value, "free",    s[0].free);
	PHP_SG_ADD_LONG(return_value, "used",    s[0].used);
	PHP_SG_ADD_LONG(return_value, "systime", s[0].systime);
}

#define PHP_SG_NETWORK_FIELDS(X) \
	X(sent, tx) \
	X(received, rx) \
	X(packets_received, ipackets) \
	X(packets_transmitted, opackets) \
	X(receive_errors, ierrors) \
	X(transmit_errors, oerrors) \
	X(collisions, collisions) \
	X(time_frame, systime)

static void php_sg_network(zval *return_value, int diff)
{
	size_t entries = 0;
	sg_network_io_stats *ns = diff
		? sg_get_network_io_stats_diff(&entries)
		: sg_get_network_io_stats(&entries);

	if (ns == NULL) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	if (entries == 0 || PHP_SG_HAS_OOM()) {
		return;
	}

	/* All rows retain the same request-local field-name strings. */
#define PHP_SG_NETWORK_KEY(name, member) zend_string_init(#name, sizeof(#name) - 1, 0),
	zend_string *keys[] = { PHP_SG_NETWORK_FIELDS(PHP_SG_NETWORK_KEY) };
#undef PHP_SG_NETWORK_KEY

	for (size_t i = 0; i < entries && !PHP_SG_HAS_OOM(); i++) {
		zval row, cell;
		size_t field = 0;
		array_init_size(&row, sizeof(keys) / sizeof(keys[0]));
#define PHP_SG_NETWORK_VALUE(name, member) do { \
			ZVAL_LONG(&cell, (zend_long) ns[i].member); \
			zend_hash_add_new(Z_ARRVAL(row), keys[field++], &cell); \
		} while (0);
		PHP_SG_NETWORK_FIELDS(PHP_SG_NETWORK_VALUE)
#undef PHP_SG_NETWORK_VALUE

		php_sg_add_named_row(return_value, ns[i].interface_name, &row);
	}

	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		zend_string_release(keys[i]);
	}
}

#undef PHP_SG_NETWORK_FIELDS

#define PHP_SG_IFACE_FIELDS(X) \
	/* Linux ethtool uses (__u32)-1 for unknown link speed. */ \
	X(LONG, speed, ifs[i].speed == 0xFFFFFFFFULL ? 0 : (zend_long) ifs[i].speed) \
	X(LONG, factor, (zend_long) ifs[i].factor) \
	X(LONG, duplex, (zend_long) ifs[i].duplex) \
	X(BOOL, active, ifs[i].up == SG_IFACE_UP) \
	X(LONG, systime, (zend_long) ifs[i].systime)

static void php_sg_iface(zval *return_value)
{
	size_t entries = 0;
	sg_network_iface_stats *ifs = sg_get_network_iface_stats(&entries);

	if (ifs == NULL) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	if (entries == 0 || PHP_SG_HAS_OOM()) {
		return;
	}

	/* Each row retains the same request-local field-name strings. */
#define PHP_SG_IFACE_KEY(type, name, value) zend_string_init(#name, sizeof(#name) - 1, 0),
	zend_string *keys[] = { PHP_SG_IFACE_FIELDS(PHP_SG_IFACE_KEY) };
#undef PHP_SG_IFACE_KEY

	for (size_t i = 0; i < entries && !PHP_SG_HAS_OOM(); i++) {
		zval row, cell;
		size_t field = 0;
		array_init_size(&row, sizeof(keys) / sizeof(keys[0]));
#define PHP_SG_IFACE_VALUE(type, name, value) do { \
			ZVAL_##type(&cell, value); \
			zend_hash_add_new(Z_ARRVAL(row), keys[field++], &cell); \
		} while (0);
		PHP_SG_IFACE_FIELDS(PHP_SG_IFACE_VALUE)
#undef PHP_SG_IFACE_VALUE

		php_sg_add_named_row(return_value, ifs[i].interface_name, &row);
	}

	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		zend_string_release(keys[i]);
	}
}

#undef PHP_SG_IFACE_FIELDS

static void php_sg_pages(zval *return_value, int diff)
{
	size_t entries = 0;
	sg_page_stats *ps = diff
		? sg_get_page_stats_diff(&entries)
		: sg_get_page_stats(&entries);

	if (ps == NULL || entries == 0) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	PHP_SG_ADD_LONG(return_value, "pages_in",   ps[0].pages_pagein);
	PHP_SG_ADD_LONG(return_value, "pages_out",  ps[0].pages_pageout);
	PHP_SG_ADD_LONG(return_value, "time_frame", ps[0].systime);
}

static void php_sg_process_count(zval *return_value)
{
	sg_process_count *pc = sg_get_process_count();

	if (pc == NULL) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	PHP_SG_ADD_LONG(return_value, "total",    pc->total);
	PHP_SG_ADD_LONG(return_value, "running",  pc->running);
	PHP_SG_ADD_LONG(return_value, "sleeping", pc->sleeping);
	PHP_SG_ADD_LONG(return_value, "stopped",  pc->stopped);
	PHP_SG_ADD_LONG(return_value, "zombie",   pc->zombie);
	PHP_SG_ADD_LONG(return_value, "unknown",  pc->unknown);
	PHP_SG_ADD_LONG(return_value, "systime",  pc->systime);
}

static zend_string *php_sg_copy_proc_text(const char *text)
{
	return text ? zend_string_init(text, strlen(text), 0) : ZSTR_EMPTY_ALLOC();
}

static zend_string *php_sg_copy_proc_title(const char *title, zend_string *recent[PHP_SG_PROC_TITLE_CACHE_SIZE])
{
	size_t len = 0;

	if (title) {
		len = strnlen(title, PHP_SG_PROC_TITLE_MAX + 1);
		if (len > PHP_SG_PROC_TITLE_MAX) {
			len = PHP_SG_PROC_TITLE_MAX;
			/* Step back over at most three UTF-8 continuation bytes so the
			 * cut does not split a multibyte sequence. */
			for (int i = 0; i < 3 && len > 0
					&& ((unsigned char)title[len] & 0xC0) == 0x80; i++) {
				len--;
			}
		}
	}
	/* Earlier rows own these strings until the result is returned. */
	for (size_t i = 0; title && i < PHP_SG_PROC_TITLE_CACHE_SIZE; i++) {
		zend_string *cached = recent[i];
		if (cached && ZSTR_LEN(cached) == len
				&& memcmp(ZSTR_VAL(cached), title, len) == 0) {
			for (size_t j = i; j > 0; j--) {
				recent[j] = recent[j - 1];
			}
			recent[0] = cached;
			return zend_string_copy(cached);
		}
	}
	for (size_t i = PHP_SG_PROC_TITLE_CACHE_SIZE - 1; i > 0; i--) {
		recent[i] = recent[i - 1];
	}
	recent[0] = title ? zend_string_init(title, len, 0) : ZSTR_EMPTY_ALLOC();
	return recent[0];
}

/* Keep names, value types and field order in one list. */
#define PHP_SG_PROCESS_FIELDS(X) \
	X(process_name, STR, php_sg_copy_proc_text(p->process_name)) \
	X(proc_title, STR, php_sg_copy_proc_title(p->proctitle, recent_titles)) \
	X(pid, LONG, (zend_long) p->pid) \
	X(parent_pid, LONG, (zend_long) p->parent) \
	X(leader_pid, LONG, (zend_long) p->pgid) \
	X(session_id, LONG, (zend_long) p->sessid) \
	X(uid, LONG, (zend_long) p->uid) \
	X(gid, LONG, (zend_long) p->gid) \
	X(euid, LONG, (zend_long) p->euid) \
	X(egid, LONG, (zend_long) p->egid) \
	X(size, LONG, (zend_long) p->proc_size) \
	X(size_in_mem, LONG, (zend_long) p->proc_resident) \
	X(start_time, LONG, (zend_long) p->start_time) \
	X(time_spent, LONG, (zend_long) p->time_spent) \
	X(cpu_percent, DOUBLE, p->cpu_percent) \
	X(nice, LONG, (zend_long) p->nice) \
	X(state, LONG, (zend_long) p->state) \
	X(context_switches, LONG, (zend_long) p->context_switches) \
	X(voluntary_context_switches, LONG, (zend_long) p->voluntary_context_switches) \
	X(involuntary_context_switches, LONG, (zend_long) p->involuntary_context_switches) \
	X(systime, LONG, (zend_long) p->systime)

static void php_sg_build_process_rows(zval *return_value, const sg_process_stats *ps, zend_long limit)
{
	array_init(return_value);
	if (limit == 0 || PHP_SG_HAS_OOM()) {
		return;
	}

	/* Each result row retains the same request-local field-name strings. */
#define PHP_SG_PROCESS_KEY(name, kind, value) zend_string_init(#name, sizeof(#name) - 1, 0),
	zend_string *keys[] = { PHP_SG_PROCESS_FIELDS(PHP_SG_PROCESS_KEY) };
#undef PHP_SG_PROCESS_KEY

	zend_string *recent_titles[PHP_SG_PROC_TITLE_CACHE_SIZE] = {NULL};
	for (zend_long i = 0; i < limit && !PHP_SG_HAS_OOM(); i++) {
		const sg_process_stats *p = &ps[i];
		size_t field = 0;
		zval row;
		array_init_size(&row, sizeof(keys) / sizeof(keys[0]));

#define PHP_SG_PROCESS_VALUE(name, kind, value) do { \
			zval cell; \
			ZVAL_ ## kind(&cell, value); \
			zend_hash_add_new(Z_ARRVAL(row), keys[field++], &cell); \
		} while (0);
		PHP_SG_PROCESS_FIELDS(PHP_SG_PROCESS_VALUE)
#undef PHP_SG_PROCESS_VALUE

		add_next_index_zval(return_value, &row);
	}

	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		zend_string_release(keys[i]);
	}
}

#undef PHP_SG_PROCESS_FIELDS

/* Takes ownership of ps, which is libc heap: a memory_limit bailout while
 * building rows must not leak it. */
static void php_sg_add_process_rows(zval *return_value, sg_process_stats *ps, zend_long limit)
{
	zend_try {
		php_sg_build_process_rows(return_value, ps, limit);
	} zend_catch {
		sg_free_stats_buf(ps);
		zend_bailout();
	} zend_end_try();
	sg_free_stats_buf(ps);
}

static void php_sg_process_stats_impl(zval *return_value, zend_long sort_order, zend_long num_entries, int sort_given)
{
	/* Reject invalid arguments before collecting or sorting process stats. */
	int (*cmp)(const void *, const void *) = NULL;
	if (sort_given) {
		switch (sort_order) {
			case 0: cmp = sg_process_compare_name; break;
			case 1: cmp = sg_process_compare_pid;  break;
			case 2: cmp = sg_process_compare_uid;  break;
			case 3: cmp = sg_process_compare_gid;  break;
			case 4: cmp = sg_process_compare_size; break;
			case 5: cmp = sg_process_compare_res;  break;
			case 6: cmp = sg_process_compare_cpu;  break;
			case 7: cmp = sg_process_compare_time; break;
			default:
				php_error_docref(NULL, E_WARNING,
					"'" ZEND_LONG_FMT "' is not a supported sorting mode", sort_order);
				RETVAL_FALSE;
				return;
		}
	}

	if (num_entries < 0) {
		zend_argument_value_error(2, "must be greater than or equal to 0");
		RETURN_THROWS();
	}

	size_t entries = 0;
	/* _r returns an owned copy so sorting never mutates the library vector. */
	sg_process_stats *ps = sg_get_process_stats_r(&entries);

	if (ps == NULL) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	/* On Linux, a system libstatgrab divides by whole-second uptime minus
	 * tick-based start time, so processes younger than one second yield NaN,
	 * infinite, or negative percentages (the bundled copy keeps the
	 * hundredths). NaN also breaks qsort's ordering contract. */
	for (size_t i = 0; i < entries; i++) {
		if (!zend_finite(ps[i].cpu_percent) || ps[i].cpu_percent < 0.0) {
			ps[i].cpu_percent = 0.0;
		}
	}

	if (cmp != NULL) {
		qsort(ps, entries, sizeof(*ps), cmp);
	}

	zend_long limit = num_entries;
	if (limit == 0 || (zend_ulong)limit > entries) {
		limit = (zend_long)entries;
	}

	php_sg_add_process_rows(return_value, ps, limit);
}

/* Earlier login rows own these strings until the result is returned. */
static zend_string *php_sg_user_text(const char *text, zend_string *recent[2])
{
	if (!text || !*text) {
		return ZSTR_EMPTY_ALLOC();
	}
	size_t len = strlen(text);
	for (size_t i = 0; i < 2; i++) {
		zend_string *cached = recent[i];
		if (cached && ZSTR_LEN(cached) == len
				&& memcmp(ZSTR_VAL(cached), text, len) == 0) {
			if (i != 0) {
				recent[1] = recent[0];
				recent[0] = cached;
			}
			return zend_string_copy(cached);
		}
	}
	recent[1] = recent[0];
	recent[0] = zend_string_init(text, len, 0);
	return recent[0];
}

static void php_sg_users(zval *return_value)
{
	size_t entries = 0;
	sg_user_stats *us = sg_get_user_stats(&entries);

	if (us == NULL) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	if (entries == 0 || PHP_SG_HAS_OOM()) {
		return;
	}

	/* Keep one copy of each field name for all login rows in this result. */
	zend_string *keys[] = {
		zend_string_init(ZEND_STRL("login_name"), 0),
		zend_string_init(ZEND_STRL("device"), 0),
		zend_string_init(ZEND_STRL("hostname"), 0),
		zend_string_init(ZEND_STRL("pid"), 0),
		zend_string_init(ZEND_STRL("login_time"), 0),
		zend_string_init(ZEND_STRL("systime"), 0),
		zend_string_init(ZEND_STRL("record_id"), 0),
	};

	zend_string *recent_logins[2] = {NULL, NULL};
	zend_string *recent_hosts[2] = {NULL, NULL};

	for (size_t i = 0; i < entries && !PHP_SG_HAS_OOM(); i++) {
		zval row, cell;
		array_init(&row);

		ZVAL_STR(&cell, php_sg_user_text(us[i].login_name, recent_logins));
		zend_hash_add_new(Z_ARRVAL(row), keys[0], &cell);
		ZVAL_STRING(&cell, us[i].device ? us[i].device : "");
		zend_hash_add_new(Z_ARRVAL(row), keys[1], &cell);
		ZVAL_STR(&cell, php_sg_user_text(us[i].hostname, recent_hosts));
		zend_hash_add_new(Z_ARRVAL(row), keys[2], &cell);
		ZVAL_LONG(&cell, (zend_long) us[i].pid);
		zend_hash_add_new(Z_ARRVAL(row), keys[3], &cell);
		ZVAL_LONG(&cell, (zend_long) us[i].login_time);
		zend_hash_add_new(Z_ARRVAL(row), keys[4], &cell);
		ZVAL_LONG(&cell, (zend_long) us[i].systime);
		zend_hash_add_new(Z_ARRVAL(row), keys[5], &cell);

		/* record_id is binary. */
		if (us[i].record_id && us[i].record_id_size > 0) {
			ZVAL_STRINGL(&cell, us[i].record_id, us[i].record_id_size);
		} else {
			ZVAL_EMPTY_STRING(&cell);
		}
		zend_hash_add_new(Z_ARRVAL(row), keys[6], &cell);
		add_next_index_zval(return_value, &row);
	}
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		zend_string_release(keys[i]);
	}
}

static void php_sg_build_string_list(zval *return_value, char **list, size_t count)
{
	array_init_size(return_value, (uint32_t)count);
	for (char **p = list; *p && !PHP_SG_HAS_OOM(); p++) {
		add_next_index_string(return_value, *p);
	}
}

/* Takes ownership of list, a single malloc'd block: a memory_limit bailout
 * must not leak it. */
static void php_sg_add_string_list(zval *return_value, char **list, size_t count)
{
	zend_try {
		php_sg_build_string_list(return_value, list, count);
	} zend_catch {
		free(list);
		zend_bailout();
	} zend_end_try();
	free(list);
}

static void php_sg_valid_filesystems(zval *return_value)
{
	size_t entries = 0, count = 0, bytes = 0;
	char **copy = NULL;
	int alloc_failed = 0;

	/* Copy into one malloc'd block so no library-owned pointer outlives
	 * the lock; emalloc here could bail out with the lock held. */
	PHP_SG_FS_RDLOCK();
	const char **fs = sg_get_valid_filesystems(&entries);
	if (fs != NULL) {
		for (size_t i = 0; i < entries; i++) {
			if (fs[i]) {
				count++;
				bytes += strlen(fs[i]) + 1;
			}
		}
		copy = malloc((count + 1) * sizeof(char *) + bytes);
		if (copy == NULL) {
			alloc_failed = 1;
		} else {
			char *p = (char *)(copy + count + 1);
			size_t n = 0;
			for (size_t i = 0; i < entries; i++) {
				if (fs[i]) {
					size_t len = strlen(fs[i]) + 1;
					memcpy(p, fs[i], len);
					copy[n++] = p;
					p += len;
				}
			}
			copy[n] = NULL;
		}
	}
	PHP_SG_FS_UNLOCK();

	if (alloc_failed) {
		php_error_docref(NULL, E_WARNING,
			"unable to copy the valid filesystems list: out of memory");
		RETURN_FALSE;
	}
	if (copy == NULL) {
		php_sg_emit_error();
		RETURN_FALSE;
	}

	php_sg_add_string_list(return_value, copy, count);
}

static void php_sg_set_valid_filesystems(zval *return_value, zval *zfs)
{
	HashTable *ht = Z_ARRVAL_P(zfs);
	size_t n = zend_hash_num_elements(ht);

	if (n == 0) {
		zend_argument_value_error(1,
			"array must not be empty: an empty list would clear the "
			"valid filesystems set and make sg_fs_stats() fail");
		RETURN_THROWS();
	}

	/* libstatgrab copies the strings from this NULL-terminated array. */
	const char **buf = (const char **)safe_emalloc(sizeof(const char *), n + 1, 0);
	size_t i = 0;

	zval *entry;
	ZEND_HASH_FOREACH_VAL(ht, entry) {
		ZVAL_DEREF(entry);
		if (Z_TYPE_P(entry) != IS_STRING) {
			efree(buf);
			zend_argument_type_error(1,
				"array entries must be strings, %s given at offset %zu",
				zend_zval_type_name(entry), i);
			RETURN_THROWS();
		}
		if (memchr(Z_STRVAL_P(entry), '\0', Z_STRLEN_P(entry))) {
			efree(buf);
			zend_argument_value_error(1,
				"array entries must not contain NUL bytes (offset %zu)", i);
			RETURN_THROWS();
		}
		buf[i++] = Z_STRVAL_P(entry);
	} ZEND_HASH_FOREACH_END();
	buf[i] = NULL;

	PHP_SG_FS_WRLOCK();
	sg_error rc = sg_set_valid_filesystems(buf);
	PHP_SG_FS_UNLOCK();
	efree(buf);

	if (rc != SG_ERROR_NONE) {
		php_sg_emit_error();
		RETURN_FALSE;
	}
	RETURN_TRUE;
}

static void php_sg_do_snapshot(zval *return_value)
{
	if (sg_snapshot() != SG_ERROR_NONE) {
		php_sg_emit_error();
		RETURN_FALSE;
	}
	RETURN_TRUE;
}

static void php_sg_error_details(zval *return_value)
{
	sg_error_details det;
	memset(&det, 0, sizeof det);

	if (!php_sg_request_error) {
		RETVAL_FALSE;
		return;
	}

	/* rc describes the fetch; det.error holds the pending error. */
	sg_error rc = sg_get_error_details(&det);
	if (rc != SG_ERROR_NONE) {
		php_sg_emit_error();
		RETVAL_FALSE;
		return;
	}
	if (det.error == SG_ERROR_NONE) {
		RETVAL_FALSE;
		return;
	}

	array_init(return_value);
	PHP_SG_ADD_LONG(return_value, "code",  det.error);
	PHP_SG_ADD_LONG(return_value, "errno", det.errno_value);
	add_assoc_string_ex(return_value, "message", sizeof("message") - 1,
		(char *)sg_str_error(det.error));
	if (det.error_arg) {
		add_assoc_string_ex(return_value, "arg", sizeof("arg") - 1,
			(char *)det.error_arg);
	} else {
		add_assoc_null_ex(return_value, "arg", sizeof("arg") - 1);
	}
}

#define PHP_SG_PROC_NOARGS(name, body)                          \
	PHP_FUNCTION(name)                                          \
	{                                                           \
		ZEND_PARSE_PARAMETERS_NONE();                           \
		body;                                                   \
	}

PHP_FUNCTION(sg_cpu_percent_usage)
{
	zend_long source = sg_entire_cpu_percent;
	ZEND_PARSE_PARAMETERS_START(0, 1)
		Z_PARAM_OPTIONAL
		Z_PARAM_LONG(source)
	ZEND_PARSE_PARAMETERS_END();
	php_sg_cpu_percent(return_value, source);
}

PHP_SG_PROC_NOARGS(sg_cpu_totals,         php_sg_cpu_stats(return_value, 0))
PHP_SG_PROC_NOARGS(sg_cpu_diff,           php_sg_cpu_stats(return_value, 1))
PHP_SG_PROC_NOARGS(sg_diskio_stats,       php_sg_diskio(return_value, 0))
PHP_SG_PROC_NOARGS(sg_diskio_stats_diff,  php_sg_diskio(return_value, 1))
PHP_SG_PROC_NOARGS(sg_fs_stats,           php_sg_fs(return_value))
PHP_SG_PROC_NOARGS(sg_general_stats,      php_sg_host(return_value))
PHP_SG_PROC_NOARGS(sg_load_stats,         php_sg_load(return_value))
PHP_SG_PROC_NOARGS(sg_memory_stats,       php_sg_mem(return_value))
PHP_SG_PROC_NOARGS(sg_swap_stats,         php_sg_swap(return_value))
PHP_SG_PROC_NOARGS(sg_network_stats,      php_sg_network(return_value, 0))
PHP_SG_PROC_NOARGS(sg_network_stats_diff, php_sg_network(return_value, 1))
PHP_SG_PROC_NOARGS(sg_page_stats,         php_sg_pages(return_value, 0))
PHP_SG_PROC_NOARGS(sg_page_stats_diff,    php_sg_pages(return_value, 1))
PHP_SG_PROC_NOARGS(sg_process_count,      php_sg_process_count(return_value))
PHP_SG_PROC_NOARGS(sg_user_stats,         php_sg_users(return_value))
PHP_SG_PROC_NOARGS(sg_network_iface_stats, php_sg_iface(return_value))
PHP_SG_PROC_NOARGS(sg_valid_filesystems,  php_sg_valid_filesystems(return_value))
PHP_SG_PROC_NOARGS(sg_snapshot,           php_sg_do_snapshot(return_value))
PHP_SG_PROC_NOARGS(sg_error_details,      php_sg_error_details(return_value))

PHP_FUNCTION(sg_set_valid_filesystems)
{
	zval *zfs;
	ZEND_PARSE_PARAMETERS_START(1, 1)
		Z_PARAM_ARRAY(zfs)
	ZEND_PARSE_PARAMETERS_END();
	php_sg_set_valid_filesystems(return_value, zfs);
}

PHP_FUNCTION(sg_process_stats)
{
	zend_long sort_order = 0, num_entries = 0;
	zend_bool sort_is_null = 1;

	ZEND_PARSE_PARAMETERS_START(0, 2)
		Z_PARAM_OPTIONAL
		Z_PARAM_LONG_OR_NULL(sort_order, sort_is_null)
		Z_PARAM_LONG(num_entries)
	ZEND_PARSE_PARAMETERS_END();

	php_sg_process_stats_impl(return_value, sort_order, num_entries, sort_is_null ? 0 : 1);
}

PHP_METHOD(Statgrab, __construct)
{
	ZEND_PARSE_PARAMETERS_NONE();
}

#define PHP_SG_METHOD_NOARGS(method, body)                      \
	PHP_METHOD(Statgrab, method)                                \
	{                                                           \
		ZEND_PARSE_PARAMETERS_NONE();                           \
		body;                                                   \
	}

PHP_METHOD(Statgrab, cpu)
{
	zend_long source = sg_entire_cpu_percent;
	ZEND_PARSE_PARAMETERS_START(0, 1)
		Z_PARAM_OPTIONAL
		Z_PARAM_LONG(source)
	ZEND_PARSE_PARAMETERS_END();
	php_sg_cpu_percent(return_value, source);
}

PHP_SG_METHOD_NOARGS(cpuStats,     php_sg_cpu_stats(return_value, 0))
PHP_SG_METHOD_NOARGS(cpuDiff,      php_sg_cpu_stats(return_value, 1))
PHP_SG_METHOD_NOARGS(filesystems,  php_sg_fs(return_value))
PHP_SG_METHOD_NOARGS(host,         php_sg_host(return_value))
PHP_SG_METHOD_NOARGS(load,         php_sg_load(return_value))
PHP_SG_METHOD_NOARGS(memory,       php_sg_mem(return_value))
PHP_SG_METHOD_NOARGS(swap,         php_sg_swap(return_value))
PHP_SG_METHOD_NOARGS(processCount, php_sg_process_count(return_value))
PHP_SG_METHOD_NOARGS(users,             php_sg_users(return_value))
PHP_SG_METHOD_NOARGS(interfaces,        php_sg_iface(return_value))
PHP_SG_METHOD_NOARGS(validFilesystems,  php_sg_valid_filesystems(return_value))
PHP_SG_METHOD_NOARGS(snapshot,          php_sg_do_snapshot(return_value))
PHP_SG_METHOD_NOARGS(errorDetails,      php_sg_error_details(return_value))

PHP_METHOD(Statgrab, setValidFilesystems)
{
	zval *zfs;
	ZEND_PARSE_PARAMETERS_START(1, 1)
		Z_PARAM_ARRAY(zfs)
	ZEND_PARSE_PARAMETERS_END();
	php_sg_set_valid_filesystems(return_value, zfs);
}

#define PHP_SG_METHOD_DIFF(method, body)                        \
	PHP_METHOD(Statgrab, method)                                \
	{                                                           \
		zend_bool diff = 0;                                     \
		ZEND_PARSE_PARAMETERS_START(0, 1)                       \
			Z_PARAM_OPTIONAL                                    \
			Z_PARAM_BOOL(diff)                                  \
		ZEND_PARSE_PARAMETERS_END();                            \
		body;                                                   \
	}

PHP_SG_METHOD_DIFF(disks,   php_sg_diskio(return_value,  diff ? 1 : 0))
PHP_SG_METHOD_DIFF(network, php_sg_network(return_value, diff ? 1 : 0))
PHP_SG_METHOD_DIFF(pages,   php_sg_pages(return_value,   diff ? 1 : 0))

PHP_METHOD(Statgrab, processes)
{
	zend_long sort_order = 0, num_entries = 0;
	zend_bool sort_is_null = 1;

	ZEND_PARSE_PARAMETERS_START(0, 2)
		Z_PARAM_OPTIONAL
		Z_PARAM_LONG_OR_NULL(sort_order, sort_is_null)
		Z_PARAM_LONG(num_entries)
	ZEND_PARSE_PARAMETERS_END();

	php_sg_process_stats_impl(return_value, sort_order, num_entries, sort_is_null ? 0 : 1);
}

static int (*php_sg_orig_sapi_activate)(void) = NULL;

/* FrankenPHP worker mode runs RINIT only when the worker script starts, but
 * calls sapi_activate() at the start of every HTTP request. Worker code
 * between two frankenphp_handle_request() calls runs after the previous
 * request's sapi_deactivate(), so the reset belongs at activation. */
static int php_sg_sapi_activate(void)
{
	php_sg_request_error = false;
	return php_sg_orig_sapi_activate ? php_sg_orig_sapi_activate() : SUCCESS;
}

#define REGISTER_SG_BC_CONSTANT(c) \
	REGISTER_LONG_CONSTANT(#c, c, CONST_CS | CONST_PERSISTENT)

PHP_MINIT_FUNCTION(statgrab)
{
#if defined(ZTS) && defined(RTLD_NODELETE)
	/* A system libstatgrab registers a pthread key destructor and never
	 * deletes the key, so a thread that used it and exits after the library
	 * is unloaded would jump into unmapped code. Keep that library mapped
	 * until exit; it does not depend on PHP, so PHP itself can still be
	 * unloaded. The bundled copy, linked into this module, deletes its key
	 * in sg_shutdown() instead. */
	Dl_info lib, self;
	if (dladdr((void *)&sg_init, &lib) != 0 && lib.dli_fname != NULL
			&& dladdr((void *)&statgrab_module_entry, &self) != 0
			&& lib.dli_fbase != self.dli_fbase) {
		(void)dlopen(lib.dli_fname, RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE);
	}
#endif

	if (sg_init(1) == SG_ERROR_NONE) {
		sg_initialized = 1;

		/* In bundled libstatgrab only the Windows backend does work here; on
		 * Unix this is a no-op. CPU and *_diff baselines are per thread, so
		 * nothing done on the MINIT thread would reach request threads. */
		if (sg_snapshot() != SG_ERROR_NONE) {
			php_error_docref(NULL, E_NOTICE,
				"libstatgrab: sg_snapshot failed: %s",
				sg_str_error(sg_get_error()));
		}

		/* Non-fatal: Linux stats remain usable without setuid privileges. */
		if (sg_drop_privileges() != SG_ERROR_NONE) {
			php_error_docref(NULL, E_NOTICE,
				"libstatgrab: sg_drop_privileges failed: %s",
				sg_str_error(sg_get_error()));
		}
	} else {
		/* Register the class and constants even on failure: procedural functions
		 * are already exposed, and stat calls return false with a warning. */
		php_error_docref(NULL, E_WARNING,
			"libstatgrab init failed: %s", sg_str_error(sg_get_error()));
	}

	zend_class_entry *statgrab_ce = register_class_Statgrab();
#ifdef ZEND_ACC_NOT_SERIALIZABLE
	/* PHP 8.0 lacks this flag; serializing a stateless instance is harmless. */
	statgrab_ce->ce_flags |= ZEND_ACC_NOT_SERIALIZABLE;
#endif

	/* BC: keep the global SG_* longs from the 2006 API. */
	REGISTER_LONG_CONSTANT("SG_FULL_DUPLEX",    SG_IFACE_DUPLEX_FULL,    CONST_CS | CONST_PERSISTENT);
	REGISTER_LONG_CONSTANT("SG_HALF_DUPLEX",    SG_IFACE_DUPLEX_HALF,    CONST_CS | CONST_PERSISTENT);
	REGISTER_LONG_CONSTANT("SG_UNKNOWN_DUPLEX", SG_IFACE_DUPLEX_UNKNOWN, CONST_CS | CONST_PERSISTENT);

	REGISTER_LONG_CONSTANT("SG_PS_SORT_NAME", 0, CONST_CS | CONST_PERSISTENT);
	REGISTER_LONG_CONSTANT("SG_PS_SORT_PID",  1, CONST_CS | CONST_PERSISTENT);
	REGISTER_LONG_CONSTANT("SG_PS_SORT_UID",  2, CONST_CS | CONST_PERSISTENT);
	REGISTER_LONG_CONSTANT("SG_PS_SORT_GID",  3, CONST_CS | CONST_PERSISTENT);
	REGISTER_LONG_CONSTANT("SG_PS_SORT_SIZE", 4, CONST_CS | CONST_PERSISTENT);
	REGISTER_LONG_CONSTANT("SG_PS_SORT_RES",  5, CONST_CS | CONST_PERSISTENT);
	REGISTER_LONG_CONSTANT("SG_PS_SORT_CPU",  6, CONST_CS | CONST_PERSISTENT);
	REGISTER_LONG_CONSTANT("SG_PS_SORT_TIME", 7, CONST_CS | CONST_PERSISTENT);

	REGISTER_SG_BC_CONSTANT(SG_PROCESS_STATE_RUNNING);
	REGISTER_SG_BC_CONSTANT(SG_PROCESS_STATE_SLEEPING);
	REGISTER_SG_BC_CONSTANT(SG_PROCESS_STATE_STOPPED);
	REGISTER_SG_BC_CONSTANT(SG_PROCESS_STATE_ZOMBIE);
	REGISTER_SG_BC_CONSTANT(SG_PROCESS_STATE_UNKNOWN);

	/* A module loaded with dl() is unloaded at request end, which would
	 * leave a later wrapper chained to unmapped code. */
	if (type == MODULE_PERSISTENT) {
		php_sg_orig_sapi_activate = sapi_module.activate;
		sapi_module.activate = php_sg_sapi_activate;
	}

	return SUCCESS;
}

PHP_MSHUTDOWN_FUNCTION(statgrab)
{
	if (sapi_module.activate == php_sg_sapi_activate) {
		sapi_module.activate = php_sg_orig_sapi_activate;
	}
	if (sg_initialized) {
		sg_shutdown();
		sg_initialized = 0;
	}
	return SUCCESS;
}

PHP_RINIT_FUNCTION(statgrab)
{
#if defined(ZTS) && defined(COMPILE_DL_STATGRAB)
	ZEND_TSRMLS_CACHE_UPDATE();
#endif
	php_sg_request_error = false;
	return SUCCESS;
}

PHP_MINFO_FUNCTION(statgrab)
{
	php_info_print_table_start();
	php_info_print_table_header(2, "statgrab support",  "enabled");
	php_info_print_table_row(2,    "Extension version", PHP_STATGRAB_VERSION);
	php_info_print_table_row(2,    "libstatgrab",       sg_initialized ? "initialized" : "init failed");
#ifdef HAVE_STATGRAB_BUNDLED
	php_info_print_table_row(2,    "libstatgrab source", "bundled");
#else
	php_info_print_table_row(2,    "libstatgrab source", "external");
#endif
	php_info_print_table_end();
}

zend_module_entry statgrab_module_entry = {
	STANDARD_MODULE_HEADER,
	"statgrab",
	ext_functions,
	PHP_MINIT(statgrab),
	PHP_MSHUTDOWN(statgrab),
	PHP_RINIT(statgrab),
	NULL,
	PHP_MINFO(statgrab),
	PHP_STATGRAB_VERSION,
	STANDARD_MODULE_PROPERTIES
};

#ifdef COMPILE_DL_STATGRAB
# ifdef ZTS
ZEND_TSRMLS_CACHE_DEFINE()
# endif
ZEND_GET_MODULE(statgrab)
#endif
