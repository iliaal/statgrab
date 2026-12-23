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
    int alternating = mode && strcmp(mode, "alternating") == 0;
    int login_alternating = mode && strcmp(mode, "login-alternating") == 0;
    int host_alternating = mode && strcmp(mode, "host-alternating") == 0;
    int three_cycle = mode && strcmp(mode, "three-cycle") == 0;
    int mru = mode && strcmp(mode, "mru") == 0;
    int prefix = mode && strcmp(mode, "prefix") == 0;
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
        if (grouped || unique || login_grouped || host_grouped ||
                alternating || login_alternating || host_alternating || three_cycle || mru) {
            size_t login_index = grouped || login_grouped ? i / 16 :
                alternating || login_alternating ? i % 2 : three_cycle ? i % 3 : i;
            size_t host_index = grouped || host_grouped ? i / 32 :
                alternating || host_alternating ? i % 2 : three_cycle ? i % 3 : i;
            if (mru) {
                /* A, B, A, C, A, B: A is promoted before the C miss. */
                static const size_t pattern[] = {0, 1, 0, 2, 0, 1};
                login_index = host_index = pattern[i % 6];
            }
            snprintf(logins[i], sizeof(logins[i]), "operator-%03zu", login_index);
            snprintf(terminals[i], sizeof(terminals[i]), "pts/%zu", i + 10);
            snprintf(hosts[i], sizeof(hosts[i]), "bastion-%03zu.example.net", host_index);
            rows[i].login_name = i == 0 && !mru ? NULL : logins[i];
            rows[i].device = i == 1 ? NULL : terminals[i];
            rows[i].hostname = i == 2 && !mru ? NULL : hosts[i];
            if (alternating && i == 7) {
                rows[i].login_name = rows[i].hostname = "";
            }
        }
        if (prefix) {
            rows[i].login_name = i == 0 ? "operator-extra" : "operator";
            rows[i].hostname = i == 0 ? "bastion.example.net-extra" : "bastion.example.net";
        }
        rows[i].pid = (pid_t)(1000 + i);
        rows[i].login_time = (time_t)(1700000000 + i);
        rows[i].systime = (time_t)(1700000999 + i);
        rows[i].record_id = i == 3 ? NULL : id;
        rows[i].record_id_size = i == 4 ? 0 : sizeof(id);
    }
    *entries = count && strcmp(count, "1") == 0 ? 1 : mru ? 6 : prefix ? 2 : USER_ROWS;
    return rows;
}
