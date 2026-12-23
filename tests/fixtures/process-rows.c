/* Deterministic process rows for the external-libstatgrab integration test. */
#define _GNU_SOURCE
#include <statgrab.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROCESS_ROWS 48
#define TITLE_BYTES 1536
static sg_process_stats process_rows[PROCESS_ROWS];

sg_process_stats *sg_get_process_stats_r(size_t *entries)
{
    static char titles[PROCESS_ROWS][TITLE_BYTES + 1];
    static char capped_a[4101], capped_b[4101];
    static const size_t promotion[] = {0, 1, 2, 3, 0, 4, 0};
    const char *mode = getenv("STATGRAB_PROCESS_ROWS_MODE");
    size_t groups = PROCESS_ROWS;
    size_t count = PROCESS_ROWS;
    int promote = mode && strcmp(mode, "promote") == 0;
    int edges = mode && strcmp(mode, "edges") == 0;
    int prefix_only = mode && strcmp(mode, "prefix") == 0;
    if (mode && strlen(mode) == 1 && *mode >= '1' && *mode <= '5') {
        groups = (size_t)(*mode - '0');
    }
    if (promote) count = sizeof(promotion) / sizeof(promotion[0]);
    if (edges) count = 8;
    if (prefix_only) count = 3;
    memset(capped_a, 'c', sizeof(capped_a) - 1);
    memset(capped_b, 'c', sizeof(capped_b) - 1);
    /* A UTF-8 pair straddles the cap; suffixes differ outside it. */
    capped_a[4095] = capped_b[4095] = (char)0xc3;
    capped_a[4096] = capped_b[4096] = (char)0xa9;
    capped_b[4097] = 'd';

    for (size_t i = 0; i < count; i++) {
        size_t group = promote ? promotion[i] : i % groups;
        size_t prefix = (size_t)snprintf(titles[i], sizeof(titles[i]), "service-role-%03zu", group);
        memset(titles[i] + prefix, 'x', TITLE_BYTES - prefix);
        titles[i][TITLE_BYTES] = '\0';
        process_rows[i] = (sg_process_stats){0};
        process_rows[i].process_name = "worker";
        process_rows[i].proctitle = titles[i];
        process_rows[i].pid = (pid_t)(1000 + i);
        process_rows[i].start_time = 1700000000;
        process_rows[i].systime = 1700001000;
    }
    if (edges) {
        char *edge_titles[] = {NULL, "", "prefix A", "prefix B", "prefix ", "prefix A", capped_a, capped_b};
        for (size_t i = 0; i < count; i++) process_rows[i].proctitle = edge_titles[i];
    }
    if (prefix_only) {
        process_rows[0].proctitle = "prefix A";
        process_rows[1].proctitle = "prefix B";
        process_rows[2].proctitle = "prefix ";
    }
    *entries = count;
    return process_rows;
}

sg_error sg_free_stats_buf(void *data)
{
    if (data == process_rows) return SG_ERROR_NONE;
    sg_error (*next_free)(void *) = dlsym(RTLD_NEXT, "sg_free_stats_buf");
    if (!next_free) abort();
    return next_free(data);
}
