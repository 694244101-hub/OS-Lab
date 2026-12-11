#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/types.h>
#include <pwd.h>
#include <errno.h>

#define MAX_NAME 256
#define MAX_CMD 256
#define MAX_LINE 512

typedef struct {
    int pid;
    int ppid;
    char state[32];
    int uid;
    char user[32];
    long rss_kb;
    int threads;
    char name[MAX_NAME];
    char cmd[MAX_CMD];
} ProcInfo;

static int is_number(const char *s) {
    if (s == NULL || *s == '\0') return 0;
    for (const char *p = s; *p; p++) {
        if (!isdigit((unsigned char)*p)) return 0;
    }
    return 1;
}

static void trim_newline(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r')) {
        s[n - 1] = '\0';
        n--;
    }
}

static const char *state_name(char c) {
    switch (c) {
        case 'R': return "Running";
        case 'S': return "Sleeping";
        case 'D': return "DiskSleep";
        case 'Z': return "Zombie";
        case 'T': return "Stopped";
        case 't': return "Tracing";
        case 'X': return "Dead";
        case 'I': return "Idle";
        case 'P': return "Parked";
        default:  return "Unknown";
    }
}

static void uid_to_user(int uid, char *out, size_t out_size) {
    struct passwd *pw = getpwuid((uid_t)uid);
    if (pw && pw->pw_name) {
        strncpy(out, pw->pw_name, out_size - 1);
        out[out_size - 1] = '\0';
    } else {
        snprintf(out, out_size, "%d", uid);
    }
}

static int read_status(const char *pid_str, ProcInfo *p) {
    char path[512];
    snprintf(path, sizeof(path), "/proc/%s/status", pid_str);

    FILE *fp = fopen(path, "r");
    if (!fp) return -1;

    /* defaults */
    p->pid = atoi(pid_str);
    p->ppid = -1;
    p->uid = -1;
    p->rss_kb = 0;
    p->threads = 0;
    strncpy(p->state, "Unknown", sizeof(p->state) - 1);
    p->state[sizeof(p->state) - 1] = '\0';
    p->name[0] = '\0';
    p->user[0] = '\0';

    char line[MAX_LINE];
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "Name:", 5) == 0) {
            char *val = line + 5;
            while (*val == ' ' || *val == '\t') val++;
            trim_newline(val);
            strncpy(p->name, val, sizeof(p->name) - 1);
            p->name[sizeof(p->name) - 1] = '\0';
        } else if (strncmp(line, "State:", 6) == 0) {
            char *val = line + 6;
            while (*val == ' ' || *val == '\t') val++;
            trim_newline(val);
            /* format like "S (sleeping)" */
            char code = val[0];
            const char *sn = state_name(code);
            strncpy(p->state, sn, sizeof(p->state) - 1);
            p->state[sizeof(p->state) - 1] = '\0';
        } else if (strncmp(line, "Pid:", 4) == 0) {
            p->pid = atoi(line + 4);
        } else if (strncmp(line, "PPid:", 5) == 0) {
            p->ppid = atoi(line + 5);
        } else if (strncmp(line, "Uid:", 4) == 0) {
            /* Uid: real effective saved filesystem */
            int real_uid = -1;
            if (sscanf(line + 4, "%d", &real_uid) == 1) {
                p->uid = real_uid;
            }
        } else if (strncmp(line, "VmRSS:", 6) == 0) {
            /* VmRSS:   12345 kB */
            long rss = 0;
            if (sscanf(line + 6, "%ld", &rss) == 1) {
                p->rss_kb = rss;
            }
        } else if (strncmp(line, "Threads:", 8) == 0) {
            p->threads = atoi(line + 8);
        }
    }

    fclose(fp);

    if (p->uid >= 0) {
        uid_to_user(p->uid, p->user, sizeof(p->user));
    } else {
        strncpy(p->user, "-", sizeof(p->user) - 1);
        p->user[sizeof(p->user) - 1] = '\0';
    }

    if (p->name[0] == '\0') {
        strncpy(p->name, "-", sizeof(p->name) - 1);
    }

    return 0;
}

static void read_cmdline(const char *pid_str, char *out, size_t out_size) {
    char path[512];
    snprintf(path, sizeof(path), "/proc/%s/cmdline", pid_str);

    out[0] = '\0';
    FILE *fp = fopen(path, "rb");
    if (!fp) return;

    size_t n = fread(out, 1, out_size - 1, fp);
    fclose(fp);

    if (n == 0) {
        out[0] = '\0';
        return;
    }

    out[n] = '\0';
    /* cmdline arguments are separated by '\0' */
    for (size_t i = 0; i < n; i++) {
        if (out[i] == '\0') {
            /* replace null separators with spaces, except trailing nulls */
            /* check if rest are all nulls */
            int rest_null = 1;
            for (size_t j = i + 1; j < n; j++) {
                if (out[j] != '\0') { rest_null = 0; break; }
            }
            if (rest_null) {
                out[i] = '\0';
                break;
            } else {
                out[i] = ' ';
            }
        }
    }
    /* trim trailing spaces */
    size_t len = strlen(out);
    while (len > 0 && (out[len - 1] == ' ' || out[len - 1] == '\n')) {
        out[len - 1] = '\0';
        len--;
    }
}

static int cmp_pid(const void *a, const void *b) {
    const ProcInfo *pa = (const ProcInfo *)a;
    const ProcInfo *pb = (const ProcInfo *)b;
    if (pa->pid < pb->pid) return -1;
    if (pa->pid > pb->pid) return 1;
    return 0;
}

static void print_table(const ProcInfo *list, size_t count) {
    /* column widths */
    printf("%-7s %-7s %-10s %-10s %-10s %-5s %-20s %s\n",
           "PID", "PPID", "STATE", "USER", "RSS(KB)", "THR", "NAME", "COMMAND");
    printf("%-7s %-7s %-10s %-10s %-10s %-5s %-20s %s\n",
           "-------", "-------", "----------", "----------", "----------", "-----",
           "--------------------", "----------------------------------------");

    for (size_t i = 0; i < count; i++) {
        const ProcInfo *p = &list[i];
        const char *cmd = p->cmd[0] ? p->cmd : p->name;

        /* truncate long command for table readability */
        char cmd_display[80];
        strncpy(cmd_display, cmd, sizeof(cmd_display) - 1);
        cmd_display[sizeof(cmd_display) - 1] = '\0';
        if (strlen(cmd) > sizeof(cmd_display) - 1) {
            /* indicate truncation */
            if (sizeof(cmd_display) > 4) {
                cmd_display[sizeof(cmd_display) - 4] = '.';
                cmd_display[sizeof(cmd_display) - 3] = '.';
                cmd_display[sizeof(cmd_display) - 2] = '.';
                cmd_display[sizeof(cmd_display) - 1] = '\0';
            }
        }

        char name_display[21];
        strncpy(name_display, p->name, sizeof(name_display) - 1);
        name_display[sizeof(name_display) - 1] = '\0';

        printf("%-7d %-7d %-10s %-10s %-10ld %-5d %-20s %s\n",
               p->pid,
               p->ppid,
               p->state,
               p->user,
               p->rss_kb,
               p->threads,
               name_display,
               cmd_display);
    }
}

static void print_summary(const ProcInfo *list, size_t count) {
    size_t running = 0, sleeping = 0, stopped = 0, zombie = 0, other = 0;
    for (size_t i = 0; i < count; i++) {
        const char *s = list[i].state;
        if (strcmp(s, "Running") == 0) running++;
        else if (strcmp(s, "Sleeping") == 0 || strcmp(s, "Idle") == 0 || strcmp(s, "DiskSleep") == 0) sleeping++;
        else if (strcmp(s, "Stopped") == 0 || strcmp(s, "Tracing") == 0) stopped++;
        else if (strcmp(s, "Zombie") == 0) zombie++;
        else other++;
    }
    printf("\nTotal processes: %zu\n", count);
    printf("Running: %zu | Sleeping/Idle: %zu | Stopped: %zu | Zombie: %zu | Other: %zu\n",
           running, sleeping, stopped, zombie, other);
}

int main(int argc, char *argv[]) {
    const char *filter = NULL;
    int show_all = 1;

    /* Simple optional argument: filter by name substring */
    if (argc == 2) {
        if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
            printf("Usage: %s [name-filter]\n", argv[0]);
            printf("  Shows system processes in a table.\n");
            printf("  Optional: provide a substring to filter by process name/command.\n");
            printf("Examples:\n");
            printf("  %s\n", argv[0]);
            printf("  %s bash\n", argv[0]);
            return 0;
        }
        filter = argv[1];
        show_all = 0;
    } else if (argc > 2) {
        fprintf(stderr, "Usage: %s [name-filter]\n", argv[0]);
        return 1;
    }

    DIR *dir = opendir("/proc");
    if (!dir) {
        perror("opendir /proc");
        return 1;
    }

    size_t cap = 256;
    size_t count = 0;
    ProcInfo *list = (ProcInfo *)malloc(cap * sizeof(ProcInfo));
    if (!list) {
        perror("malloc");
        closedir(dir);
        return 1;
    }

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (!is_number(ent->d_name)) continue;

        ProcInfo p;
        memset(&p, 0, sizeof(p));
        if (read_status(ent->d_name, &p) != 0) {
            continue; /* process may have exited */
        }
        read_cmdline(ent->d_name, p.cmd, sizeof(p.cmd));

        if (!show_all && filter) {
            /* case-insensitive simple substring match */
            int match = 0;
            /* match name */
            const char *hay1 = p.name;
            const char *hay2 = p.cmd;
            /* naive case-insensitive search */
            char name_lower[MAX_NAME];
            char cmd_lower[MAX_CMD];
            char filter_lower[256];
            size_t i;
            for (i = 0; i < sizeof(name_lower) - 1 && hay1[i]; i++) name_lower[i] = (char)tolower((unsigned char)hay1[i]);
            name_lower[i] = '\0';
            for (i = 0; i < sizeof(cmd_lower) - 1 && hay2[i]; i++) cmd_lower[i] = (char)tolower((unsigned char)hay2[i]);
            cmd_lower[i] = '\0';
            for (i = 0; i < sizeof(filter_lower) - 1 && filter[i]; i++) filter_lower[i] = (char)tolower((unsigned char)filter[i]);
            filter_lower[i] = '\0';

            if (strstr(name_lower, filter_lower) != NULL || strstr(cmd_lower, filter_lower) != NULL) {
                match = 1;
            }
            if (!match) continue;
        }

        if (count == cap) {
            size_t new_cap = cap * 2;
            ProcInfo *tmp = (ProcInfo *)realloc(list, new_cap * sizeof(ProcInfo));
            if (!tmp) {
                perror("realloc");
                free(list);
                closedir(dir);
                return 1;
            }
            list = tmp;
            cap = new_cap;
        }

        list[count++] = p;
    }

    closedir(dir);

    qsort(list, count, sizeof(ProcInfo), cmp_pid);

    print_table(list, count);
    print_summary(list, count);

    free(list);
    return 0;
}
