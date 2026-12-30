/* Linux disk/network collectors must reject incomplete reads and disk-name allocation failures. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <net/if.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <statgrab.h>

#ifndef IO_FOPEN
#define IO_FOPEN fopen
#endif
#define CAT2(a,b) a##b
#define CAT(a,b) CAT2(a,b)
#define WRAP(f) CAT(__wrap_,f)
#define REAL(f) CAT(__real_,f)

enum { NET, DISK, IFACE };
static int armed, kind, fault, opened, closed, faults, sockets, socket_closes, sock = -1;
static int name_copies, disk_fixture_active;
static void *disk_names[16];
static size_t live_names;
static unsigned long long sample;
static char input[1024];
static size_t length, offset, cutoff;

FILE *REAL(IO_FOPEN)(const char *, const char *);
int __real_socket(int, int, int);
int __real_close(int);
int __real_ioctl(int, unsigned long, ...);
void *__real_realloc(void *, size_t);
void __real_free(void *);

void *__wrap_realloc(void *ptr, size_t size)
{
    /* disk0/disk1/disk2 each need six bytes including their NUL. Vector
     * allocations are larger; restrict the fault to the actual open sample. */
    if (disk_fixture_active && size == 6) {
        if (++name_copies == fault - 5) {
            ++faults;
            errno = ENOMEM;
            return NULL;
        }
        size_t i = 0;
        while (i < live_names && disk_names[i] != ptr) ++i;
        void *result = __real_realloc(ptr, size);
        if (result) {
            if (i == live_names) {
                if (live_names == sizeof(disk_names) / sizeof(disk_names[0])) abort();
                ++live_names;
            }
            disk_names[i] = result;
        }
        return result;
    }
    return __real_realloc(ptr, size);
}

void __wrap_free(void *ptr)
{
    for (size_t i = 0; i < live_names; ++i) {
        if (disk_names[i] == ptr) {
            disk_names[i] = disk_names[--live_names];
            break;
        }
    }
    __real_free(ptr);
}

static ssize_t read_fixture(void *cookie, char *buffer, size_t size)
{
    (void)cookie;
    if (fault && fault <= 5 && offset == cutoff) {
        ++faults;
        errno = EIO;
        return -1;
    }
    size_t end = fault && fault <= 5 ? cutoff : length;
    if (size > end - offset)
        size = end - offset;
    memcpy(buffer, input + offset, size);
    offset += size;
    return (ssize_t)size;
}

static int close_fixture(void *cookie)
{
    (void)cookie;
    ++closed;
    disk_fixture_active = 0;
    errno = EINVAL;
    return 0;
}

FILE *WRAP(IO_FOPEN)(const char *path, const char *mode)
{
    if (!armed || strcmp(path, kind == DISK ? "/proc/diskstats" : "/proc/net/dev"))
        return REAL(IO_FOPEN)(path, mode);
    size_t header = 0, first = 0;
    if (kind != DISK)
        header = (size_t)snprintf(input, sizeof(input), "heading1\nheading2\n");
    length = header;
    for (int i = 0; i < 3; ++i) {
        int n;
        if (kind == DISK)
            n = snprintf(input + length, sizeof(input) - length,
                "%s8 %d disk%d 1 2 %llu 4 5 6 %llu 8 9 10 11\n",
                i == 1 ? " +" : " ", i, i, sample + i, sample * 2 + i);
        else
            n = snprintf(input + length, sizeof(input) - length,
                "if%d%s: %llu 10 0 0 0 0 0 0 %llu 20 0 0 0 0 0 0\n",
                i, kind == NET && i == 1 ? "@peer" : "", sample + i, sample * 2 + i);
        if (n < 0 || (size_t)n >= sizeof(input) - length) abort();
        length += (size_t)n;
        if (i == 0) first = length;
    }
    /* Before data, after either network heading, after one row, after all rows. */
    size_t cuts[] = {0, 0, kind == DISK ? 1 : strlen("heading1\n"), header, first, length};
    cutoff = fault <= 5 ? cuts[fault] : length;
    offset = 0;
    cookie_io_functions_t io = { .read = read_fixture, .close = close_fixture };
    FILE *f = fopencookie(NULL, mode, io);
    if (!f) abort();
    ++opened;
    disk_fixture_active = kind == DISK;
    name_copies = 0;
    return f;
}

int __wrap_socket(int domain, int type, int protocol)
{
    if (!armed || kind != IFACE || domain != AF_INET)
        return __real_socket(domain, type, protocol);
    if (sock != -1) abort();
    sock = open("/dev/null", O_RDONLY);
    if (sock < 0) abort();
    ++sockets;
    return sock;
}

int __wrap_close(int fd)
{
    int selected = sock >= 0 && fd == sock;
    int rc = __real_close(fd);
    if (selected) {
        ++socket_closes;
        sock = -1;
        errno = EINVAL;
    }
    return rc;
}

int __wrap_ioctl(int fd, unsigned long request, ...)
{
    va_list args;
    va_start(args, request);
    void *arg = va_arg(args, void *);
    va_end(args);
    if (sock < 0 || fd != sock)
        return __real_ioctl(fd, request, arg);
    if (request == SIOCGIFFLAGS) {
        ((struct ifreq *)arg)->ifr_flags = IFF_UP;
        return 0;
    }
    errno = EOPNOTSUPP;
    return -1;
}

static void *collect(int api, size_t *count)
{
    if (kind == NET) {
        if (api == 0) return sg_get_network_io_stats(count);
        if (api == 1) return sg_get_network_io_stats_r(count);
        return sg_get_network_io_stats_diff(count);
    }
    if (kind == DISK) {
        if (api == 0) return sg_get_disk_io_stats(count);
        if (api == 1) return sg_get_disk_io_stats_r(count);
        return sg_get_disk_io_stats_diff(count);
    }
    return api == 1 ? sg_get_network_iface_stats_r(count) : sg_get_network_iface_stats(count);
}

static int valid(const void *stats, size_t count, unsigned long long expected, int indexed)
{
    if (!stats || count != 3) return 0;
    for (int i = 0; i < 3; ++i) {
        char name[16];
        snprintf(name, sizeof(name), kind == DISK ? "disk%d" :
            kind == NET && i == 1 ? "if%d@peer" : "if%d", i);
        int found = 0;
        unsigned long long extra = indexed ? (unsigned)i : 0;
        for (size_t j = 0; j < count; ++j) {
            if (kind == NET) {
                const sg_network_io_stats *r = (const sg_network_io_stats *)stats + j;
                if (r->interface_name && !strcmp(r->interface_name, name))
                    found = r->rx == expected + extra && r->tx == 2 * expected + extra;
            } else if (kind == DISK) {
                const sg_disk_io_stats *r = (const sg_disk_io_stats *)stats + j;
                if (r->disk_name && !strcmp(r->disk_name, name))
                    found = r->read_bytes == (expected + extra) * 512 &&
                        r->write_bytes == (2 * expected + extra) * 512;
            } else {
                const sg_network_iface_stats *r = (const sg_network_iface_stats *)stats + j;
                if (r->interface_name && !strcmp(r->interface_name, name))
                    found = r->up == SG_IFACE_UP && r->speed == 0;
            }
            if (found) break;
        }
        if (!found) return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    kind = atoi(argv[1]);
    int api = atoi(argv[2]), selected_fault = atoi(argv[3]);
    if (kind < NET || kind > IFACE || api < 0 || api > (kind == IFACE ? 1 : 3) ||
        selected_fault < 0 || selected_fault > (kind == DISK ? 8 : 5) || !setlocale(LC_ALL, "") ||
        sg_init(1) != SG_ERROR_NONE) return 2;
    armed = 1;
    size_t count = 99;
    sample = 100;
    void *initial = api == 3 ? NULL : collect(0, &count);
    if (api != 3 && !valid(initial, count, sample, 1)) {
        fputs("initial sample failed\n", stderr);
        sg_shutdown();
        return 2;
    }
    sample = 200;
    fault = selected_fault;
    count = 99;
    void *rows = collect(api, &count);
    sg_error_details error = {0};
    sg_get_error_details(&error);
    int ok = opened == closed && sock == -1 && sockets == socket_closes;
    if (fault > 5)
        ok &= faults == 1 && !rows && !count && error.error == SG_ERROR_MALLOC &&
            error.errno_value == ENOMEM && live_names == (api == 1 ? 3u : 0u);
    else if (fault)
        ok &= faults == 1 && !rows && !count && error.error == SG_ERROR_PARSE &&
            error.errno_value == EIO && error.error_arg &&
            !strcmp(error.error_arg, kind == DISK ? "/proc/diskstats" : "/proc/net/dev");
    else
        ok &= !faults && error.error == SG_ERROR_NONE && valid(rows, count, api == 2 ? 100 : 200, api != 2);
    if (api == 1 && rows) sg_free_stats_buf(rows);
    if (!ok) {
        fprintf(stderr, "FAIL kind=%d api=%d fault=%d count=%zu error=%d errno=%d faults=%d closed=%d/%d\n",
            kind, api, fault, count, error.error, error.errno_value, faults, closed, opened);
        sg_shutdown();
        return 1;
    }
    /* A failed borrowed sample cannot be a diff baseline; an owned failure
     * must leave the independent borrowed baseline intact. */
    sample = 300;
    fault = 0;
    count = 99;
    rows = collect(kind == IFACE ? 0 : 2, &count);
    int fresh = selected_fault && api != 1;
    ok &= opened == closed && sockets == socket_closes && sg_get_error() == SG_ERROR_NONE &&
        valid(rows, count, kind == IFACE || fresh ? 300 : api == 1 ? 200 : 100, kind == IFACE || fresh);
    sg_shutdown();
    ok &= live_names == 0;
    if (!ok) {
        fprintf(stderr, "FAIL recovery kind=%d api=%d fault=%d\n", kind, api, selected_fault);
        return 1;
    }
    printf("PASS kind=%d api=%d fault=%d\n", kind, api, selected_fault);
    return 0;
}
