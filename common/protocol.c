/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "protocol.h"
#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *runtime_path(const char *case_dir, const char *name)
{
    char *runtime = path_join(case_dir, "runtime");
    char *path = path_join(runtime, name);
    free(runtime);
    return path;
}

int protocol_send_event(const char *case_dir, const char *actor,
                        const char *event, const char *subject,
                        const char *detail)
{
    char act[128], evt[96], subj[128], det[1024];
    sanitize_field(act, sizeof(act), actor);
    sanitize_field(evt, sizeof(evt), event);
    sanitize_field(subj, sizeof(subj), subject);
    sanitize_field(det, sizeof(det), detail);

    char line[2048];
    int n = snprintf(line, sizeof(line), "EVENT|%s|%s|%s|%s\n",
                     act, evt, subj, det);
    if (n < 0 || (size_t)n >= sizeof(line))
        return -1;

    char *fifo = runtime_path(case_dir, ALETHEIA_FIFO_CUSTODY);
    int rc = send_fifo_line(fifo, line, 400);
    free(fifo);
    return rc;
}

int protocol_format_evidence(char *out, size_t cap, const char *case_dir,
                             const char *case_id, const char *id,
                             const char *image, uint64_t size,
                             const char *sha256, const char *status)
{
    char cdir[1024], cid[64], eid[64], img[1024], sha[80], st[32];
    sanitize_field(cdir, sizeof(cdir), case_dir);
    sanitize_field(cid, sizeof(cid), case_id);
    sanitize_field(eid, sizeof(eid), id);
    sanitize_field(img, sizeof(img), image);
    sanitize_field(sha, sizeof(sha), sha256);
    sanitize_field(st, sizeof(st), status);
    int n = snprintf(out, cap, "EVIDENCE|%s|%s|%s|%s|%llu|%s|%s\n",
                     cdir, cid, eid, img, (unsigned long long)size, sha, st);
    return (n < 0 || (size_t)n >= cap) ? -1 : 0;
}

int protocol_send_evidence(const char *case_dir, const char *case_id,
                           const char *id, const char *image, uint64_t size,
                           const char *sha256, const char *status,
                           int timeout_ms)
{
    char line[4096];
    if (protocol_format_evidence(line, sizeof(line), case_dir, case_id, id,
                                 image, size, sha256, status) != 0)
        return -1;
    char *fifo = runtime_path(case_dir, ALETHEIA_FIFO_EVIDENCE);
    int rc = send_fifo_line(fifo, line, timeout_ms);
    free(fifo);
    return rc;
}
