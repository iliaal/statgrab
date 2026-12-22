/* Predictable login rows for the external-libstatgrab integration test. */
#include <statgrab.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define USER_ROWS 128

sg_user_stats *sg_get_user_stats(size_t *entries)
{
    static sg_user_stats rows[USER_ROWS];
    static char login[] = "inventory";
    static char terminal[] = "pts/42";
    static char hostname[] = "inventory.example";
    static char logins[USER_ROWS][32], terminals[USER_ROWS][32], hosts[USER_ROWS][64];
    const char *mode = getenv("STATGRAB_USER_ROWS_MODE");
    int grouped = mode && strcmp(mode, "grouped") == 0;
    int unique = mode && strcmp(mode, "unique") == 0;
    int login_grouped = mode && strcmp(mode, "login-grouped") == 0;
    int host_grouped = mode && strcmp(mode, "host-grouped") == 0;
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
        if (grouped || unique || login_grouped || host_grouped) {
            snprintf(logins[i], sizeof(logins[i]), "operator-%03zu", grouped || login_grouped ? i / 16 : i);
            snprintf(terminals[i], sizeof(terminals[i]), "pts/%zu", i + 10);
            snprintf(hosts[i], sizeof(hosts[i]), "bastion-%03zu.example.net", grouped || host_grouped ? i / 32 : i);
            rows[i].login_name = i == 0 ? NULL : logins[i];
            rows[i].device = i == 1 ? NULL : terminals[i];
            rows[i].hostname = i == 2 ? NULL : hosts[i];
        }
        rows[i].pid = (pid_t)(1000 + i);
        rows[i].login_time = (time_t)(1700000000 + i);
        rows[i].systime = (time_t)(1700000999 + i);
        rows[i].record_id = i == 3 ? NULL : id;
        rows[i].record_id_size = i == 4 ? 0 : sizeof(id);
    }
    *entries = count && strcmp(count, "1") == 0 ? 1 : USER_ROWS;
    return rows;
}
