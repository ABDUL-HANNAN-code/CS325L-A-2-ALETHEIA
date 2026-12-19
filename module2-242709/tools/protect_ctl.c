/* SPDX-License-Identifier: GPL-3.0-or-later */
/* protect_ctl: userspace side of the ALETHEIA evidence write-protection flag.
 *
 * The optional Linux block-layer patch (extra-feature/kernel) exports
 *   /sys/block/<disk>/aletheia_protected   (0 = unprotected, 1 = protected)
 * and rejects writes to a protected gendisk. This tool flips the attribute,
 * reports its state, and optionally records the state and an audit event in
 * a case database.
 *
 *   protect_ctl [--db PATH --case ID] <device> on|off|status
 */
#include "common.h"
#include "db.h"
#include "protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Resolve /dev/sdb1 or /dev/sdb to the whole-disk sysfs attribute path. */
static int protection_attr(const char *device, char *disk_out, size_t disk_cap,
                           char *path_out, size_t path_cap)
{
    const char *base = strrchr(device, '/');
    base = base ? base + 1 : device;
    snprintf(disk_out, disk_cap, "%s", base);
    snprintf(path_out, path_cap, "/sys/block/%s/" ALETHEIA_PROTECT_ATTR, base);
    if (access(path_out, R_OK) == 0)
        return 0;

    /* A partition has no attribute of its own; use the parent disk. */
    char link[PATH_MAX], resolved[PATH_MAX];
    snprintf(link, sizeof(link), "/sys/class/block/%s/partition", base);
    if (access(link, R_OK) == 0) {
        snprintf(link, sizeof(link), "/sys/class/block/%s/..", base);
        if (realpath(link, resolved)) {
            const char *parent = strrchr(resolved, '/');
            if (parent && parent[1]) {
                snprintf(disk_out, disk_cap, "%s", parent + 1);
                snprintf(path_out, path_cap, "/sys/block/%s/" ALETHEIA_PROTECT_ATTR,
                         parent + 1);
                return 0;
            }
        }
    }
    return -1;
}

static int read_state(const char *attr, char *out, size_t cap)
{
    char buf[32];
    if (read_file(attr, buf, sizeof(buf)) < 0)
        return -1;
    char *nl = strpbrk(buf, "\r\n");
    if (nl)
        *nl = '\0';
    if (strcmp(buf, "1") == 0)
        snprintf(out, cap, "protected");
    else if (strcmp(buf, "0") == 0)
        snprintf(out, cap, "unprotected");
    else
        snprintf(out, cap, "unknown");
    return 0;
}

static int write_state(const char *attr, const char *value)
{
    int fd = open(attr, O_WRONLY);
    if (fd < 0)
        return -1;
    int rc = write_all(fd, value, strlen(value));
    int saved = errno;
    close(fd);
    errno = saved;
    return rc;
}

static void record_state(const char *db_path, const char *case_id,
                         const char *device, const char *state, int audit)
{
    if (!db_path || !case_id || !*db_path)
        return;
    Db db;
    if (db_open(&db, db_path) != 0)
        return;
    const char *base = strrchr(device, '/');
    base = base ? base + 1 : device;
    db_protection_set(&db, base, state);
    if (audit) {
        char detail[256];
        snprintf(detail, sizeof(detail), "device=%s;state=%s;mechanism=block-layer",
                 device, state);
        const char *event = strcmp(state, "protected") == 0
                                ? "DEVICE_PROTECTED" : "DEVICE_UNPROTECTED";
        /* Prefer the custody FIFO when the daemon owns the journal. */
        char detail2[256];
        snprintf(detail2, sizeof(detail2), "%s", detail);
        char detail_san[256];
        sanitize_field(detail_san, sizeof(detail_san), detail2);
        char line[512];
        snprintf(line, sizeof(line), "EVENT|protect_ctl|%s|%s|%s\n",
                 event, base, detail_san);
        /* Find the case runtime directory from the database location. */
        char *slash = strrchr((char *)db_path, '/');
        char cdir[PATH_MAX];
        snprintf(cdir, sizeof(cdir), "%.*s", slash ? (int)(slash - db_path) : 1,
                 slash ? db_path : ".");
        char fifo[PATH_MAX];
        snprintf(fifo, sizeof(fifo), "%s/runtime/" ALETHEIA_FIFO_CUSTODY, cdir);
        if (send_fifo_line(fifo, line, 200) != 0)
            db_append_event(&db, case_id, "protect_ctl", event, base, detail_san, NULL);
    }
    db_close(&db);
}

int main(int argc, char **argv)
{
    const char *db_path = NULL, *case_id = NULL;
    const char *pos[2] = { NULL, NULL };
    int npos = 0;

    for (int i = 1; i < argc && npos < 2; i++) {
        if (strcmp(argv[i], "--db") == 0 && i + 1 < argc)
            db_path = argv[++i];
        else if (strcmp(argv[i], "--case") == 0 && i + 1 < argc)
            case_id = argv[++i];
        else
            pos[npos++] = argv[i];
    }
    if (npos < 2)
        die("usage: protect_ctl [--db PATH --case ID] <device> on|off|status");

    char disk[128], attr[PATH_MAX];
    int found = protection_attr(pos[0], disk, sizeof(disk), attr, sizeof(attr)) == 0;
    const char *action = pos[1];

    if (strcmp(action, "status") == 0) {
        if (!found) {
            printf("PROTECT|%s|unsupported|%s\n", disk, ALETHEIA_PROTECT_ATTR " not present");
            return 1;
        }
        char state[32] = "unknown";
        if (read_state(attr, state, sizeof(state)) != 0) {
            printf("PROTECT|%s|error|%s\n", disk, strerror(errno));
            return 1;
        }
        record_state(db_path, case_id, pos[0], state, 0);
        printf("PROTECT|%s|%s|attribute=%s\n", disk, state, attr);
        return 0;
    }

    if (strcmp(action, "on") != 0 && strcmp(action, "off") != 0)
        die("second argument must be on, off or status");
    if (!found) {
        printf("PROTECT|%s|unsupported|%s\n", disk, ALETHEIA_PROTECT_ATTR " not present");
        return 1;
    }

    const char *value = strcmp(action, "on") == 0 ? "1" : "0";
    const char *state = strcmp(action, "on") == 0 ? "protected" : "unprotected";
    if (write_state(attr, value) != 0) {
        printf("PROTECT|%s|error|%s\n", disk, strerror(errno));
        return 1;
    }
    record_state(db_path, case_id, pos[0], state, 1);
    printf("PROTECT|%s|%s|attribute=%s\n", disk, state, attr);
    return 0;
}
