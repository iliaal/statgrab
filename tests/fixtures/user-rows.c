/* Predictable login rows for the external-libstatgrab integration test. */
#include <statgrab.h>
#include <stdlib.h>
#include <string.h>

#define USER_ROWS 128

sg_user_stats *sg_get_user_stats(size_t *entries)
{
    static sg_user_stats rows[USER_ROWS];
    static char login[] = "inventory";
    static char terminal[] = "pts/42";
    static char hostname[] = "inventory.example";
    static char id[] = {'N', '\0', 'M'};
    const char *count = getenv("STATGRAB_USER_ROWS_COUNT");
    if (count && strcmp(count, "0") == 0) {
        *entries = 0;
        return rows;
    }

    for (size_t i = 0; i < USER_ROWS; i++) {
        rows[i].login_name = i == 0 ? NULL : login;
        rows[i].device = i == 1 ? NULL : terminal;
        rows[i].hostname = i == 2 ? NULL : hostname;
        rows[i].pid = (pid_t)(1000 + i);
        rows[i].login_time = (time_t)(1700000000 + i);
        rows[i].systime = (time_t)(1700000999 + i);
        rows[i].record_id = i == 3 ? NULL : id;
        rows[i].record_id_size = i == 4 ? 0 : sizeof(id);
    }
    *entries = count && strcmp(count, "1") == 0 ? 1 : USER_ROWS;
    return rows;
}
