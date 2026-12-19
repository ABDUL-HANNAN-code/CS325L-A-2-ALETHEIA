/* SPDX-License-Identifier: GPL-3.0-or-later */
/* aletheia-verify: Member 1 verification service.
 *
 * Reads EVIDENCE requests from runtime/evidence.fifo, forks and execs one
 * verify_worker per image, reads its result from pipe P2, compares the
 * digests with the acquisition record in the case database, records the
 * result and sends an audit event over runtime/custody.fifo.
 *
 * Signals:
 *   SIGINT/SIGTERM  forward SIGTERM to the running worker; the result is
 *                   saved as an operational failure, never as tamper.
 *   SIGPIPE         ignored; a closed custody.fifo is an operational failure.
 */
#include "common.h"
#include "db.h"
#include "protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_worker = 0;
static Db g_db;
static char g_case[64];
static char g_case_dir[PATH_MAX];
static char g_custody_fifo[PATH_MAX];
static const char *g_algo = "B";

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
    pid_t w = (pid_t)g_worker;
    if (w > 0)
        kill(w, SIGTERM);
}

static void audit_event(const char *actor, const char *event, const char *subject,
                        const char *detail)
{
    if (protocol_send_event(g_case_dir, actor, event, subject, detail) == 0)
        return;
    /* The custody daemon is not listening: record the event directly so
     * the chain stays complete. The next checkpoint covers it. */
    vlog("WARN", "custody.fifo unavailable; recording %s directly", event);
    if (db_append_event(&g_db, g_case, actor, event, subject, detail, NULL) != 0)
        vlog("ERROR", "cannot record audit event %s", event);
}

typedef struct {
    char status[32];
    char sha[65];
    char blake[65];
    char error[192];
    uint64_t bytes;
} VerifyResult;

static int run_verify_worker(const char *image, const char *algo, VerifyResult *out)
{
    memset(out, 0, sizeof(*out));
    int p2[2];
    if (pipe(p2) != 0) {
        snprintf(out->error, sizeof(out->error), "pipe failed: %s", strerror(errno));
        return -1;
    }

    char *worker = sibling_bin("verify_worker");
    pid_t pid = fork();
    if (pid < 0) {
        snprintf(out->error, sizeof(out->error), "fork failed: %s", strerror(errno));
        close(p2[0]);
        close(p2[1]);
        free(worker);
        return -1;
    }
    if (pid == 0) {
        close(p2[0]);
        if (p2[1] != 3) {
            dup2(p2[1], 3);
            close(p2[1]);
        }
        char *args[] = { worker, "--image", (char *)image, "--progress-fd", "3",
                         "--algo", (char *)algo, NULL };
        execv(worker, args);
        _exit(127);
    }
    free(worker);
    close(p2[1]);
    g_worker = pid;

    char line[1024];
    int got_result = 0;
    while (read_line(p2[0], line, sizeof(line)) > 0) {
        char *f[8];
        int n = parse_fields(line, f, 8);
        if (n >= 2 && strcmp(f[0], "RESULT") == 0) {
            got_result = 1;
            if (strcmp(f[1], "OK") == 0 && n >= 5) {
                snprintf(out->status, sizeof(out->status), "OK");
                snprintf(out->sha, sizeof(out->sha), "%s", f[2]);
                snprintf(out->blake, sizeof(out->blake), "%s", f[3]);
                out->bytes = strtoull(f[4], NULL, 10);
            } else {
                snprintf(out->status, sizeof(out->status), "FAIL");
                snprintf(out->error, sizeof(out->error), "%s",
                         n >= 6 ? f[5] : "worker failed");
            }
        }
        /* PROGRESS lines are intentionally ignored here; the CLI polls the
         * case database. The worker remains the single writer of progress. */
    }
    close(p2[0]);

    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
        ;
    g_worker = 0;

    if (g_stop) {
        snprintf(out->status, sizeof(out->status), "INTERRUPTED");
        if (!out->error[0])
            snprintf(out->error, sizeof(out->error), "operational failure: interrupted");
        return -2;
    }
    if (!got_result) {
        snprintf(out->status, sizeof(out->status), "FAIL");
        snprintf(out->error, sizeof(out->error),
                 "worker exited without a result (status %d)", st);
        return -1;
    }
    return strcmp(out->status, "OK") == 0 ? 0 : -1;
}

static int handle_request(char *line)
{
    char *f[10];
    int n = parse_fields(line, f, 10);
    if (n < 8 || strcmp(f[0], "EVIDENCE") != 0)
        return 0;

    const char *req_dir = trim(f[1]);
    const char *req_case = trim(f[2]);
    const char *id = trim(f[3]);
    const char *image = trim(f[4]);
    uint64_t size = strtoull(trim(f[5]), NULL, 10);
    const char *acq_status = trim(f[7]);

    if (strcmp(req_case, g_case) != 0 || strcmp(req_dir, g_case_dir) != 0) {
        vlog("ERROR", "request for unknown case %s in %s", req_case, req_dir);
        return -1;
    }
    if (strcmp(acq_status, "complete") != 0) {
        vlog("ERROR", "refusing verification of %s in status %s", id, acq_status);
        return -1;
    }

    Evidence ev;
    if (db_evidence_get(&g_db, g_case, id, &ev) != 0) {
        vlog("ERROR", "request for unknown evidence id %s", id);
        return -1;
    }
    if (access(image, R_OK) != 0) {
        char detail[512];
        snprintf(detail, sizeof(detail), "operational failure: image missing: %s", image);
        audit_event("aletheia-verify", "VERIFICATION_FAILED", id, detail);
        printf("VERIFY|%s|failed|expected=%s|actual=||%s\n", id, ev.sha256, detail);
        return -1;
    }

    printf("VERIFY-START|%s|%s|algo=%s|size=%llu\n", id, image, g_algo,
           (unsigned long long)size);
    fflush(stdout);

    VerifyResult res;
    int rc = run_verify_worker(image, g_algo, &res);

    char status[32];
    const char *event;
    char detail[1024];
    int exit_code = 0;

    if (rc == -2 || g_stop) {
        snprintf(status, sizeof(status), "failed");
        event = "VERIFICATION_FAILED";
        snprintf(detail, sizeof(detail), "operational failure: interrupted;image=%s", image);
        exit_code = 2;
    } else if (rc != 0) {
        snprintf(status, sizeof(status), "failed");
        event = "VERIFICATION_FAILED";
        snprintf(detail, sizeof(detail), "operational failure: %s",
                 res.error[0] ? res.error : "worker failed");
        exit_code = 1;
    } else {
        int match = strcmp(res.sha, ev.sha256) == 0 && res.bytes == ev.size &&
                    (ev.blake2b[0] == '\0' || strcmp(ev.blake2b, res.blake) == 0);
        snprintf(status, sizeof(status), "%s", match ? "verified" : "mismatch");
        event = match ? "EVIDENCE_VERIFIED" : "VERIFICATION_MISMATCH";
        snprintf(detail, sizeof(detail),
                 "expected=%s;actual=%s;blake2b=%s;bytes=%llu;algo=%s;image=%s",
                 ev.sha256, res.sha, res.blake, (unsigned long long)res.bytes,
                 g_algo, image);
        exit_code = match ? 0 : 1;
    }

    char ts[40];
    now_iso_ms(ts);
    if (db_evidence_set_verified(&g_db, g_case, id, status,
                                 rc == 0 ? res.sha : "", rc == 0 ? res.blake : "",
                                 ts) != 0) {
        vlog("ERROR", "cannot update evidence %s", id);
        exit_code = 1;
    }
    audit_event("aletheia-verify", event, id, detail);

    printf("VERIFY|%s|%s|expected=%s|actual=%s|blake2b=%s|bytes=%llu\n",
           id, status, ev.sha256, rc == 0 ? res.sha : "",
           rc == 0 ? res.blake : "", (unsigned long long)(rc == 0 ? res.bytes : 0));
    fflush(stdout);
    return exit_code;
}

static int process_line(char *line)
{
    char *t = trim(line);
    if (!*t)
        return -1;
    int rc = handle_request(t);
    return rc;
}

int main(int argc, char **argv)
{
    const char *db_path = NULL, *evidence_fifo = NULL, *custody_fifo = NULL;
    int once = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--db") == 0 && i + 1 < argc)
            db_path = argv[++i];
        else if (strcmp(argv[i], "--case") == 0 && i + 1 < argc)
            snprintf(g_case, sizeof(g_case), "%s", argv[++i]);
        else if (strcmp(argv[i], "--evidence-fifo") == 0 && i + 1 < argc)
            evidence_fifo = argv[++i];
        else if (strcmp(argv[i], "--custody-fifo") == 0 && i + 1 < argc)
            custody_fifo = argv[++i];
        else if (strcmp(argv[i], "--algo") == 0 && i + 1 < argc)
            g_algo = argv[++i];
        else if (strcmp(argv[i], "--once") == 0)
            once = 1;
    }
    if (!db_path || !g_case[0] || !evidence_fifo || !custody_fifo)
        die("usage: aletheia-verify --db PATH --case ID --evidence-fifo FIFO "
            "--custody-fifo FIFO [--algo A|B] [--once]");
    if (strcmp(g_algo, "A") != 0 && strcmp(g_algo, "B") != 0)
        die("--algo must be A or B");

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    /* SIGPIPE: a closed custody.fifo gives an error return, not a crash. */
    signal(SIGPIPE, SIG_IGN);

    if (db_open(&g_db, db_path) != 0 || db_init_schema(&g_db) != 0)
        die("cannot open case database");
    CaseInfo info;
    if (db_case_get(&g_db, g_case, &info) != 0)
        die("unknown case: %s", g_case);
    snprintf(g_case_dir, sizeof(g_case_dir), "%s", info.root);
    snprintf(g_custody_fifo, sizeof(g_custody_fifo), "%s", custody_fifo);

    if (ensure_fifo(evidence_fifo, 0660) != 0)
        die("cannot create evidence fifo %s: %s", evidence_fifo, strerror(errno));
    int fd = open_fifo_reader(evidence_fifo);
    if (fd < 0)
        die("cannot open evidence fifo %s: %s", evidence_fifo, strerror(errno));

    vlog("INFO", "aletheia-verify ready: case=%s fifo=%s algo=%s",
         g_case, evidence_fifo, g_algo);

    char buf[16384];
    size_t used = 0;
    int handled = 0;
    int last_rc = 0;

    while (!g_stop) {
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        int pr = poll(&pfd, 1, 250);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (pr > 0) {
            ssize_t r = read(fd, buf + used, sizeof(buf) - 1 - used);
            if (r < 0) {
                if (errno == EINTR || errno == EAGAIN)
                    continue;
                break;
            }
            if (r > 0) {
                used += (size_t)r;
                buf[used] = '\0';
                char *start = buf;
                char *nl;
                while (!g_stop && (nl = strchr(start, '\n')) != NULL) {
                    *nl = '\0';
                    last_rc = process_line(start);
                    handled++;
                    if (once) {
                        close(fd);
                        db_close(&g_db);
                        return last_rc == 0 ? 0 : (last_rc == -2 ? 2 : 1);
                    }
                    start = nl + 1;
                }
                size_t left = strlen(start);
                memmove(buf, start, left);
                used = left;
            }
        }
    }

    close(fd);
    db_close(&g_db);
    vlog("INFO", "aletheia-verify stopped after %d request(s)", handled);
    /* A requested stop is a clean exit, whatever the last image's verdict was;
     * only a last verification that failed or was cut short is reported (2). */
    return last_rc == 2 ? 2 : 0;
}
