/* SPDX-License-Identifier: GPL-3.0-or-later */
/* aletheia: command-line orchestrator for ALETHEIA OS.
 *
 * Member 3 owns this CLI. It forks and execs acq_worker for acquisition,
 * publishes evidence requests on evidence.fifo for aletheia-verify, records
 * custody events on custody.fifo, starts custodyd, and exposes status,
 * reports and the local dashboard. */
#include "common.h"
#include "db.h"
#include "identity.h"
#include "protocol.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    char dir[PATH_MAX];
    char db[PATH_MAX];
    char case_id[64];
} Ctx;

static volatile sig_atomic_t g_child = 0;
static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_child_reaped = 0;
static volatile sig_atomic_t g_child_status = 0;

static void forward_signal(int sig)
{
    (void)sig;
    g_stop = 1;
    pid_t child = (pid_t)g_child;
    if (child > 0)
        kill(child, SIGTERM);
}

/* SIGCHLD: the parent reaps the worker and remembers its exit status. */
static void on_sigchld(int sig)
{
    (void)sig;
    pid_t child = (pid_t)g_child;
    if (child > 0) {
        int st = 0;
        pid_t r = waitpid(child, &st, WNOHANG);
        if (r == child) {
            g_child_status = st;
            g_child_reaped = 1;
        }
    }
}

static int safe_token(const char *s)
{
    if (!s || !*s)
        return 0;
    for (const char *p = s; *p; p++) {
        if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_' && *p != '.')
            return 0;
    }
    return strstr(s, "..") == NULL;
}

static int resolve_case(const char *dir, Ctx *ctx, Db *db)
{
    char resolved[PATH_MAX];
    if (!realpath(dir, resolved))
        die("case directory not found: %s", dir);
    snprintf(ctx->dir, sizeof(ctx->dir), "%s", resolved);
    snprintf(ctx->db, sizeof(ctx->db), "%s/case.db", resolved);
    if (access(ctx->db, R_OK) != 0)
        die("%s is not an initialized case (missing case.db)", resolved);
    if (db_open(db, ctx->db) != 0)
        die("cannot open case database");
    if (db_init_schema(db) != 0)
        die("cannot initialize case schema");
    char *id = db_scalar(db, "SELECT case_id FROM cases LIMIT 1;");
    if (!id || !*id) {
        free(id);
        db_close(db);
        die("case database is empty");
    }
    snprintf(ctx->case_id, sizeof(ctx->case_id), "%s", id);
    free(id);
    return 0;
}

static void runtime_paths(const Ctx *ctx, char *custody, char *evidence)
{
    if (custody)
        snprintf(custody, PATH_MAX, "%s/runtime/%s", ctx->dir, ALETHEIA_FIFO_CUSTODY);
    if (evidence)
        snprintf(evidence, PATH_MAX, "%s/runtime/%s", ctx->dir, ALETHEIA_FIFO_EVIDENCE);
}

static int ensure_runtime(const Ctx *ctx)
{
    char runtime[PATH_MAX], custody[PATH_MAX], evidence[PATH_MAX];
    snprintf(runtime, sizeof(runtime), "%s/runtime", ctx->dir);
    if (mkdir_p(runtime, 0750) != 0)
        return -1;
    runtime_paths(ctx, custody, evidence);
    if (ensure_fifo(custody, 0660) != 0)
        return -1;
    if (ensure_fifo(evidence, 0660) != 0)
        return -1;
    return 0;
}

static void write_progress(const Ctx *ctx, const char *id, const char *status,
                           uint64_t bytes, uint64_t total)
{
    char path[PATH_MAX], json[1024], ts[40];
    snprintf(path, sizeof(path), "%s/runtime/progress.json", ctx->dir);
    now_iso_ms(ts);
    double pct = total ? 100.0 * (double)bytes / (double)total : 0.0;
    snprintf(json, sizeof(json),
             "{\"evidence_id\":\"%s\",\"status\":\"%s\",\"bytes\":%llu,"
             "\"total\":%llu,\"percent\":%.1f,\"updated\":\"%s\"}\n",
             id, status, (unsigned long long)bytes, (unsigned long long)total,
             pct, ts);
    if (write_file_atomic(path, json) != 0)
        vlog("WARN", "cannot write progress file %s", path);
}

static void custody_event(const Ctx *ctx, Db *db, const char *actor,
                          const char *event, const char *subject,
                          const char *detail)
{
    if (protocol_send_event(ctx->dir, actor, event, subject, detail) == 0)
        return;
    vlog("WARN", "custody.fifo unavailable; recording %s directly", event);
    if (db_append_event(db, ctx->case_id, actor, event, subject, detail, NULL) != 0)
        vlog("ERROR", "cannot record custody event %s", event);
}

static char *find_script(const char *rel)
{
    char *dir = self_dir();
    char *candidates[5] = { NULL, NULL, NULL, NULL, NULL };
    const char *env = getenv("ALETHEIA_ROOT");
    int n = 0;
    if (env && *env) {
        char *p = path_join(env, rel);
        candidates[n++] = p;
    }
    char *up = path_join(dir, "..");
    candidates[n++] = path_join(up, rel);
    free(up);
    candidates[n++] = path_join(dir, rel);
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)))
        candidates[n++] = path_join(cwd, rel);

    char *found = NULL;
    for (int i = 0; i < n; i++) {
        if (!found && access(candidates[i], R_OK) == 0)
            found = xstrdup(candidates[i]);
        free(candidates[i]);
    }
    free(dir);
    return found;
}

static int spawn_background(char *const argv[], const char *logpath)
{
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        pid_t p2 = fork();
        if (p2 < 0)
            _exit(1);
        if (p2 > 0)
            _exit(0);
        setsid();
        int fd = open(logpath, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if (fd > 2)
                close(fd);
        }
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (devnull > 2)
                close(devnull);
        }
        execv(argv[0], argv);
        execvp(argv[0], argv);
        _exit(127);
    }
    int st = 0;
    wait_pid(pid, &st);
    return 0;
}

/* ------------------------------------------------------------------ */
/* init                                                                */
/* ------------------------------------------------------------------ */

static int cmd_init(int argc, char **argv)
{
    const char *dir = NULL, *case_id = NULL, *examiner = NULL, *algo = "A";
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--case-id") == 0 && i + 1 < argc)
            case_id = argv[++i];
        else if (strcmp(argv[i], "--examiner") == 0 && i + 1 < argc)
            examiner = argv[++i];
        else if (strcmp(argv[i], "--chain-algo") == 0 && i + 1 < argc)
            algo = argv[++i];
        else if (!dir)
            dir = argv[i];
        else
            die("unexpected argument: %s", argv[i]);
    }
    if (!dir || !case_id || !examiner || !safe_token(case_id) ||
        strlen(case_id) >= 64 || (strcmp(algo, "A") != 0 && strcmp(algo, "B") != 0))
        die("usage: aletheia init <case-dir> --case-id ID --examiner NAME "
            "[--chain-algo A|B]");

    if (mkdir_p(dir, 0750) != 0)
        die("cannot create %s: %s", dir, strerror(errno));
    char sub[PATH_MAX];
    const char *parts[] = { "evidence", "runtime", "reports" };
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        snprintf(sub, sizeof(sub), "%s/%s", dir, parts[i]);
        if (mkdir_p(sub, 0750) != 0)
            die("cannot create %s: %s", sub, strerror(errno));
    }

    char resolved[PATH_MAX];
    if (!realpath(dir, resolved))
        die("cannot resolve %s", dir);

    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    snprintf(ctx.dir, sizeof(ctx.dir), "%s", resolved);
    snprintf(ctx.db, sizeof(ctx.db), "%s/case.db", resolved);

    Db db;
    if (db_open(&db, ctx.db) != 0 || db_init_schema(&db) != 0)
        die("cannot initialize case database");
    char *existing = db_scalar(&db, "SELECT case_id FROM cases LIMIT 1;");
    if (existing && strcmp(existing, case_id) != 0) {
        fprintf(stderr, "case directory already belongs to %s\n", existing);
        free(existing);
        db_close(&db);
        return 1;
    }
    int already = existing != NULL;
    free(existing);

    if (!already && db_case_init(&db, case_id, examiner, resolved, algo) != 0) {
        db_close(&db);
        die("cannot write case record");
    }
    db_close(&db);
    snprintf(ctx.case_id, sizeof(ctx.case_id), "%s", case_id);

    if (ensure_runtime(&ctx) != 0)
        die("cannot create runtime FIFOs");
    if (!already)
        write_progress(&ctx, "", "idle", 0, 0);

    printf("CASE|%s|%s|%s|%s\n", already ? "already-initialized" : "initialized",
           case_id, examiner, resolved);
    return 0;
}

/* ------------------------------------------------------------------ */
/* acquire                                                             */
/* ------------------------------------------------------------------ */

/* Return 1 when dest is the same file as src or resolves to the same
 * canonical path, including when dest does not exist yet. */
static int source_is_destination(const char *src_real, const struct stat *src_st,
                                 const char *dest)
{
    struct stat st;
    char resolved[PATH_MAX];

    if (stat(dest, &st) == 0) {
        if (st.st_dev == src_st->st_dev && st.st_ino == src_st->st_ino)
            return 1;
        if (realpath(dest, resolved) && strcmp(resolved, src_real) == 0)
            return 1;
    }

    /* Dest does not exist yet: resolve its parent directory and append the
     * final file name, so a symlinked parent directory is also caught. */
    char parent[PATH_MAX];
    int n = snprintf(parent, sizeof(parent), "%s", dest);
    if (n < 0 || (size_t)n >= sizeof(parent))
        return 0;
    char *slash = strrchr(parent, '/');
    if (!slash)
        return 0;
    *slash = '\0';
    const char *base = slash + 1;
    if (!realpath(*parent ? parent : "/", resolved))
        return 0;
    char candidate[PATH_MAX];
    n = snprintf(candidate, sizeof(candidate), "%s/%s", resolved, base);
    if (n < 0 || (size_t)n >= sizeof(candidate))
        return 0;
    return strcmp(candidate, src_real) == 0;
}

static int cmd_acquire(int argc, char **argv)
{
    const char *dir = NULL, *source = NULL, *id = NULL, *label = "";
    const char *algo = "B";
    int allow_unprotected = 0, no_verify = 0;
    const char *block_size = NULL, *ring_slots = NULL;

    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--id") == 0 && i + 1 < argc)
            id = argv[++i];
        else if (strcmp(argv[i], "--label") == 0 && i + 1 < argc)
            label = argv[++i];
        else if (strcmp(argv[i], "--algo") == 0 && i + 1 < argc)
            algo = argv[++i];
        else if (strcmp(argv[i], "--allow-unprotected") == 0)
            allow_unprotected = 1;
        else if (strcmp(argv[i], "--no-verify") == 0)
            no_verify = 1;
        else if (strcmp(argv[i], "--block-size") == 0 && i + 1 < argc)
            block_size = argv[++i];
        else if (strcmp(argv[i], "--ring-slots") == 0 && i + 1 < argc)
            ring_slots = argv[++i];
        else if (!dir)
            dir = argv[i];
        else if (!source)
            source = argv[i];
        else
            die("unexpected argument: %s", argv[i]);
    }
    if (!dir || !source || !id || !safe_token(id) || strlen(id) >= 64 ||
        (strcmp(algo, "A") != 0 && strcmp(algo, "B") != 0))
        die("usage: aletheia acquire <case-dir> <source> --id ID [--label TEXT] "
            "[--algo A|B] [--allow-unprotected] [--no-verify]");

    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    Db db;
    resolve_case(dir, &ctx, &db);

    /* Resolve the source first so symlinks and relative paths cannot bypass
     * the protection check and the recorded identity is canonical. */
    char src_real[PATH_MAX];
    if (!realpath(source, src_real)) {
        db_close(&db);
        die("cannot resolve source %s: %s", source, strerror(errno));
    }
    struct stat sst;
    if (stat(src_real, &sst) != 0) {
        db_close(&db);
        die("cannot stat source %s: %s", src_real, strerror(errno));
    }
    if (!S_ISREG(sst.st_mode) && !S_ISBLK(sst.st_mode)) {
        db_close(&db);
        die("unsupported source type (not a regular file or block device): %s",
            src_real);
    }
    int is_block = S_ISBLK(sst.st_mode);

    char identity[1024];
    if (identity_capture(src_real, identity, sizeof(identity)) != 0) {
        db_close(&db);
        die("cannot capture source identity for %s", src_real);
    }

    char dest[PATH_MAX], partial[PATH_MAX + 16];
    snprintf(dest, sizeof(dest), "%s/evidence/%s.raw", ctx.dir, id);
    snprintf(partial, sizeof(partial), "%s.partial", dest);

    Evidence existing;
    if (db_evidence_get(&db, ctx.case_id, id, &existing) == 0) {
        db_close(&db);
        die("evidence ID already exists: %s", id);
    }
    /* Check same-file aliases before the generic destination-exists test so
     * symlink and hard-link collisions get a specific error and no copy starts. */
    if (source_is_destination(src_real, &sst, dest)) {
        db_close(&db);
        die("refusing: source resolves to the destination: %s", dest);
    }
    struct stat dst_st;
    if (lstat(dest, &dst_st) == 0 || access(partial, F_OK) == 0) {
        db_close(&db);
        die("destination already exists: %s", dest);
    }
    if (errno != ENOENT) {
        db_close(&db);
        die("cannot check destination %s: %s", dest, strerror(errno));
    }

    char pstate[64];
    int needs_protection = protection_required(src_real, pstate, sizeof(pstate));
    if (needs_protection && !allow_unprotected) {
        db_close(&db);
        die("refusing unprotected block source (%s); protect it first with "
            "'aletheia protect <device> on'; --allow-unprotected is for tests only",
            pstate);
    }
    if (needs_protection && allow_unprotected)
        vlog("WARN", "acquisition from an unprotected block source allowed by flag");

    uint64_t total = 0;
    if (file_size(src_real, &total) != 0) {
        db_close(&db);
        die("cannot determine source size: %s", src_real);
    }

    if (ensure_runtime(&ctx) != 0) {
        db_close(&db);
        die("cannot prepare runtime FIFOs");
    }

    char *worker = sibling_bin("acq_worker");
    if (access(worker, X_OK) != 0) {
        db_close(&db);
        die("acq_worker not found next to aletheia (%s)", worker);
    }

    int p1[2];
    if (pipe(p1) != 0) {
        free(worker);
        db_close(&db);
        die("pipe failed");
    }
    char sizebuf[32];
    snprintf(sizebuf, sizeof(sizebuf), "%llu", (unsigned long long)total);
    char *wargs[16];
    int wa = 0;
    wargs[wa++] = worker;
    wargs[wa++] = "--source";   wargs[wa++] = src_real;
    wargs[wa++] = "--dest";     wargs[wa++] = dest;
    wargs[wa++] = "--size";     wargs[wa++] = sizebuf;
    wargs[wa++] = "--algo";     wargs[wa++] = (char *)algo;
    wargs[wa++] = "--progress-fd"; wargs[wa++] = (char *)"3";
    if (block_size) { wargs[wa++] = "--block-size"; wargs[wa++] = (char *)block_size; }
    if (ring_slots) { wargs[wa++] = "--ring-slots"; wargs[wa++] = (char *)ring_slots; }
    wargs[wa] = NULL;

    g_stop = 0;
    g_child_reaped = 0;
    g_child_status = 0;

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = forward_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    struct sigaction sc;
    memset(&sc, 0, sizeof(sc));
    sc.sa_handler = on_sigchld;
    sc.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sc, NULL);

    pid_t pid = fork();
    if (pid < 0) {
        free(worker);
        db_close(&db);
        die("fork failed");
    }
    if (pid == 0) {
        close(p1[0]);
        if (p1[1] != 3) {
            dup2(p1[1], 3);
            close(p1[1]);
        }
        execv(worker, wargs);
        _exit(127);
    }
    free(worker);
    close(p1[1]);
    g_child = pid;

    write_progress(&ctx, id, "running", 0, total);

    char line[2048];
    char result[16] = "", sha[65] = "", error[256] = "", final_path[PATH_MAX] = "";
    uint64_t copied = 0;
    int last_pct = -1;

    while (read_line(p1[0], line, sizeof(line)) > 0) {
        char *f[8];
        int n = parse_fields(line, f, 8);
        if (n >= 3 && strcmp(f[0], "PROGRESS") == 0) {
            uint64_t b = strtoull(f[1], NULL, 10);
            uint64_t t = strtoull(f[2], NULL, 10);
            if (t == 0)
                t = total;
            copied = b;
            int pct = t ? (int)(100.0 * (double)b / (double)t) : 0;
            if (pct != last_pct) {
                last_pct = pct;
                printf("ACQ %3d%%  %llu / %llu bytes\n", pct,
                       (unsigned long long)b, (unsigned long long)t);
                fflush(stdout);
            }
            write_progress(&ctx, id, "running", b, t);
        } else if (n >= 2 && strcmp(f[0], "RESULT") == 0) {
            if (strcmp(f[1], "OK") == 0 && n >= 5) {
                snprintf(result, sizeof(result), "OK");
                snprintf(sha, sizeof(sha), "%s", f[2]);
                copied = strtoull(f[3], NULL, 10);
                snprintf(final_path, sizeof(final_path), "%s", f[4]);
            } else if (strcmp(f[1], "PARTIAL") == 0 && n >= 5) {
                snprintf(result, sizeof(result), "PARTIAL");
                snprintf(sha, sizeof(sha), "%s", f[2]);
                copied = strtoull(f[3], NULL, 10);
                snprintf(final_path, sizeof(final_path), "%s", f[4]);
            } else {
                snprintf(result, sizeof(result), "FAIL");
                snprintf(error, sizeof(error), "%s", n >= 6 ? f[5] : "worker failed");
            }
        }
    }
    close(p1[0]);

    int st = 0;
    for (int spins = 0; spins < 200; spins++) {
        if (g_child_reaped)
            break;
        pid_t r = waitpid(pid, &st, 0);
        if (r == pid) {
            g_child_status = st;
            g_child_reaped = 1;
            break;
        }
        if (r < 0 && errno == ECHILD)
            break;
        if (r < 0 && errno != EINTR)
            break;
    }
    int exit_code = WIFEXITED(g_child_status) ? WEXITSTATUS(g_child_status) : 128;
    g_child = 0;

    int ok = strcmp(result, "OK") == 0 && exit_code == 0 && sha[0];
    int partial_status = !ok &&
        (strcmp(result, "PARTIAL") == 0 || exit_code == 2 ||
         (g_stop && strcmp(result, "FAIL") != 0));
    const char *status = ok ? "complete" : (partial_status ? "partial" : "failed");

    Evidence ev;
    memset(&ev, 0, sizeof(ev));
    snprintf(ev.id, sizeof(ev.id), "%s", id);
    snprintf(ev.label, sizeof(ev.label), "%s", label);
    snprintf(ev.source, sizeof(ev.source), "%s", src_real);
    if (ok && final_path[0])
        snprintf(ev.dest, sizeof(ev.dest), "%s", final_path);
    else if (access(partial, F_OK) == 0)
        snprintf(ev.dest, sizeof(ev.dest), "%s", partial);
    else
        snprintf(ev.dest, sizeof(ev.dest), "%s", dest);
    ev.size = copied;
    snprintf(ev.status, sizeof(ev.status), "%s", status);
    snprintf(ev.sha256, sizeof(ev.sha256), "%s", sha);
    snprintf(ev.source_identity, sizeof(ev.source_identity), "%s", identity);
    snprintf(ev.protection, sizeof(ev.protection), "%s", pstate);
    now_iso(ev.acquired_at);

    if (db_evidence_add(&db, ctx.case_id, &ev) != 0)
        vlog("ERROR", "cannot record evidence %s", id);

    char detail[PATH_MAX + 2048];
    snprintf(detail, sizeof(detail),
             "sha256=%s;bytes=%llu;algo=%s;source=%s;source_type=%s;"
             "source_size=%llu;source_identity=%s;protection=%s;dest=%s%s",
             sha, (unsigned long long)copied, algo, src_real,
             is_block ? "block-device" : "regular-file",
             (unsigned long long)total, identity, pstate, ev.dest,
             error[0] ? ";error=" : "");
    if (error[0])
        snprintf(detail + strlen(detail), sizeof(detail) - strlen(detail), "%s", error);

    const char *event = ok ? "EVIDENCE_ACQUIRED"
                           : (partial_status ? "ACQUISITION_PARTIAL"
                                             : "ACQUISITION_FAILED");
    custody_event(&ctx, &db, "aletheia", event, id, detail);
    write_progress(&ctx, id, status, copied, total);

    int sent = -1;
    if (ok && !no_verify) {
        /* Member 3 -> Member 1: image path, size and acquisition result. */
        sent = protocol_send_evidence(ctx.dir, ctx.case_id, id, ev.dest,
                                      copied, sha, "complete", 600);
        if (sent == 0)
            vlog("INFO", "evidence request for %s sent on evidence.fifo", id);
        else
            vlog("INFO", "aletheia-verify is not listening; %s awaits verification", id);
    }

    db_close(&db);

    if (ok) {
        printf("ACQUIRED|%s|%s|%llu|%s\n", id, sha,
               (unsigned long long)copied, ev.dest);
        return 0;
    }
    if (partial_status) {
        fprintf(stderr, "acquisition %s: image kept as %s\n", status, ev.dest);
        printf("ACQUIRE-PARTIAL|%s|%s|%llu\n", id, ev.dest,
               (unsigned long long)copied);
        return 2;
    }
    fprintf(stderr, "acquisition failed: %s\n", error[0] ? error : "unknown error");
    printf("ACQUIRE-FAILED|%s|%s\n", id, error[0] ? error : "unknown error");
    return 1;
}

/* ------------------------------------------------------------------ */
/* verify                                                              */
/* ------------------------------------------------------------------ */

static int cmd_verify(int argc, char **argv)
{
    const char *dir = NULL, *id = NULL, *algo = "B";
    int timeout = 300;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--algo") == 0 && i + 1 < argc)
            algo = argv[++i];
        else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc)
            timeout = atoi(argv[++i]);
        else if (!dir)
            dir = argv[i];
        else if (!id)
            id = argv[i];
        else
            die("unexpected argument: %s", argv[i]);
    }
    if (!dir || !id || (strcmp(algo, "A") != 0 && strcmp(algo, "B") != 0))
        die("usage: aletheia verify <case-dir> <evidence-id> [--algo A|B] [--timeout N]");

    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    Db db;
    resolve_case(dir, &ctx, &db);

    Evidence ev;
    if (db_evidence_get(&db, ctx.case_id, id, &ev) != 0) {
        db_close(&db);
        die("unknown evidence id: %s", id);
    }
    if (strcmp(ev.status, "complete") != 0 && strcmp(ev.status, "verified") != 0 &&
        strcmp(ev.status, "mismatch") != 0) {
        db_close(&db);
        die("evidence %s is not complete (status %s)", id, ev.status);
    }
    if (access(ev.dest, R_OK) != 0) {
        db_close(&db);
        die("image not found: %s", ev.dest);
    }

    if (ensure_runtime(&ctx) != 0) {
        db_close(&db);
        die("cannot prepare runtime FIFOs");
    }
    char custody[PATH_MAX], evidence[PATH_MAX];
    runtime_paths(&ctx, custody, evidence);

    char before_verified[40], before_status[32];
    snprintf(before_verified, sizeof(before_verified), "%s", ev.verified_at);
    snprintf(before_status, sizeof(before_status), "%s", ev.status);

    int sent = protocol_send_evidence(ctx.dir, ctx.case_id, id, ev.dest,
                                      ev.size, ev.sha256, "complete", 400);
    if (sent != 0) {
        /* Start the verifier service in the background and retry. */
        char *service = sibling_bin("aletheia-verify");
        if (access(service, X_OK) != 0) {
            db_close(&db);
            die("aletheia-verify not found next to aletheia (%s)", service);
        }
        char logpath[PATH_MAX];
        snprintf(logpath, sizeof(logpath), "%s/runtime/verify.log", ctx.dir);
        char *args[] = { service, "--db", ctx.db, "--case", ctx.case_id,
                         "--evidence-fifo", evidence, "--custody-fifo", custody,
                         "--algo", (char *)algo, NULL };
        spawn_background(args, logpath);
        free(service);
        for (int tries = 0; tries < 25 && sent != 0; tries++) {
            struct timespec ts = { .tv_sec = 0, .tv_nsec = 100 * 1000 * 1000L };
            nanosleep(&ts, NULL);
            sent = protocol_send_evidence(ctx.dir, ctx.case_id, id, ev.dest,
                                          ev.size, ev.sha256, "complete", 200);
        }
    }
    if (sent != 0) {
        db_close(&db);
        die("cannot deliver verification request to aletheia-verify "
            "(see runtime/verify.log)");
    }

    int waited = 0;
    Evidence cur;
    int done = 0;
    while (waited < timeout * 1000) {
        struct timespec ts = { .tv_sec = 0, .tv_nsec = 200 * 1000 * 1000L };
        nanosleep(&ts, NULL);
        waited += 200;
        if (db_evidence_get(&db, ctx.case_id, id, &cur) != 0)
            continue;
        int final_state = strcmp(cur.status, "verified") == 0 ||
                          strcmp(cur.status, "mismatch") == 0 ||
                          strcmp(cur.status, "failed") == 0;
        if (final_state &&
            (strcmp(cur.verified_at, before_verified) != 0 ||
             strcmp(cur.status, before_status) != 0)) {
            done = 1;
            break;
        }
    }

    if (!done) {
        db_close(&db);
        die("verification timed out after %d s (see runtime/verify.log)", timeout);
    }

    printf("VERIFY|%s|%s|expected=%s|actual=%s|blake2b=%s\n",
           id, cur.status, cur.sha256, cur.verified_sha256, cur.blake2b);
    int rc = strcmp(cur.status, "verified") == 0 ? 0
             : (strcmp(cur.status, "mismatch") == 0 ? 1 : 2);
    db_close(&db);
    return rc;
}

/* ------------------------------------------------------------------ */
/* custody daemon / verifier service / custody check                   */
/* ------------------------------------------------------------------ */

static int cmd_custody_check(int argc, char **argv)
{
    const char *dir = NULL, *algo = NULL;
    int json = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--algo") == 0 && i + 1 < argc)
            algo = argv[++i];
        else if (strcmp(argv[i], "--json") == 0)
            json = 1;
        else if (!dir)
            dir = argv[i];
        else
            die("unexpected argument: %s", argv[i]);
    }
    if (!dir)
        die("usage: aletheia custody-check <case-dir> [--algo A|B] [--json]");

    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    Db db;
    resolve_case(dir, &ctx, &db);
    db_close(&db);

    char *checker = sibling_bin("chain_check");
    char *args[10];
    int n = 0;
    args[n++] = checker;
    args[n++] = "--db";   args[n++] = ctx.db;
    args[n++] = "--case"; args[n++] = ctx.case_id;
    if (algo) { args[n++] = "--algo"; args[n++] = (char *)algo; }
    if (json) args[n++] = "--json";
    args[n] = NULL;
    execv(checker, args);
    die("cannot run chain_check: %s", strerror(errno));
    return 1;
}

static int cmd_daemon(int argc, char **argv)
{
    const char *dir = NULL, *algo = NULL;
    int interval = 30;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc)
            interval = atoi(argv[++i]);
        else if (strcmp(argv[i], "--algo") == 0 && i + 1 < argc)
            algo = argv[++i];
        else if (!dir)
            dir = argv[i];
        else
            die("unexpected argument: %s", argv[i]);
    }
    if (!dir || interval < 1)
        die("usage: aletheia daemon <case-dir> [--interval SECONDS] [--algo A|B]");

    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    Db db;
    resolve_case(dir, &ctx, &db);
    db_close(&db);
    if (ensure_runtime(&ctx) != 0)
        die("cannot prepare runtime FIFOs");

    char custody[PATH_MAX];
    runtime_paths(&ctx, custody, NULL);
    char iv[16];
    snprintf(iv, sizeof(iv), "%d", interval);

    char *daemon = sibling_bin("custodyd");
    char *args[12];
    int n = 0;
    args[n++] = daemon;
    args[n++] = "--db";       args[n++] = ctx.db;
    args[n++] = "--case";     args[n++] = ctx.case_id;
    args[n++] = "--fifo";     args[n++] = custody;
    args[n++] = "--interval"; args[n++] = iv;
    if (algo) { args[n++] = "--algo"; args[n++] = (char *)algo; }
    args[n] = NULL;
    execv(daemon, args);
    die("cannot run custodyd: %s", strerror(errno));
    return 1;
}

static int cmd_verify_service(int argc, char **argv)
{
    const char *dir = NULL, *algo = "B";
    int once = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--algo") == 0 && i + 1 < argc)
            algo = argv[++i];
        else if (strcmp(argv[i], "--once") == 0)
            once = 1;
        else if (!dir)
            dir = argv[i];
        else
            die("unexpected argument: %s", argv[i]);
    }
    if (!dir)
        die("usage: aletheia verify-service <case-dir> [--algo A|B] [--once]");

    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    Db db;
    resolve_case(dir, &ctx, &db);
    db_close(&db);
    if (ensure_runtime(&ctx) != 0)
        die("cannot prepare runtime FIFOs");
    char custody[PATH_MAX], evidence[PATH_MAX];
    runtime_paths(&ctx, custody, evidence);

    char *service = sibling_bin("aletheia-verify");
    char *args[14];
    int n = 0;
    args[n++] = service;
    args[n++] = "--db";           args[n++] = ctx.db;
    args[n++] = "--case";         args[n++] = ctx.case_id;
    args[n++] = "--evidence-fifo"; args[n++] = evidence;
    args[n++] = "--custody-fifo";  args[n++] = custody;
    args[n++] = "--algo";         args[n++] = (char *)algo;
    if (once) args[n++] = "--once";
    args[n] = NULL;
    execv(service, args);
    die("cannot run aletheia-verify: %s", strerror(errno));
    return 1;
}

/* ------------------------------------------------------------------ */
/* status                                                              */
/* ------------------------------------------------------------------ */

static void jstr(FILE *out, const char *s)
{
    char *esc = xmalloc(strlen(s ? s : "") * 6 + 8);
    json_escape(s, esc, strlen(s ? s : "") * 6 + 8);
    fputs("\"", out);
    fputs(esc, out);
    fputs("\"", out);
    free(esc);
}

static int cmd_status(int argc, char **argv)
{
    const char *dir = NULL;
    int json = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0)
            json = 1;
        else if (!dir)
            dir = argv[i];
        else
            die("unexpected argument: %s", argv[i]);
    }
    if (!dir)
        die("usage: aletheia status <case-dir> [--json]");

    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    Db db;
    resolve_case(dir, &ctx, &db);

    CaseInfo info;
    db_case_get(&db, ctx.case_id, &info);
    ChainStatus chain;
    db_chain_verify(&db, ctx.case_id, NULL, &chain);
    Evidence *ev = NULL;
    int nev = 0;
    db_evidence_list(&db, ctx.case_id, &ev, &nev);
    CustodyEvent *cu = NULL;
    int ncu = 0;
    db_custody_list(&db, ctx.case_id, &cu, &ncu);
    Checkpoint *cp = NULL;
    int ncp = 0;
    db_checkpoint_list(&db, ctx.case_id, &cp, &ncp);
    ProtectionRow *pr = NULL;
    int npr = 0;
    db_protection_list(&db, &pr, &npr);

    char progress[1024] = "";
    char ppath[PATH_MAX];
    snprintf(ppath, sizeof(ppath), "%s/runtime/progress.json", ctx.dir);
    if (read_file(ppath, progress, sizeof(progress)) < 0)
        snprintf(progress, sizeof(progress), "{\"status\":\"idle\",\"percent\":0}");

    if (json) {
        FILE *o = stdout;
        fputs("{\"ok\":true,\"case\":{", o);
        fputs("\"case_id\":", o); jstr(o, info.case_id);
        fputs(",\"examiner\":", o); jstr(o, info.examiner);
        fputs(",\"created_at\":", o); jstr(o, info.created_at);
        fputs(",\"root\":", o); jstr(o, info.root);
        fputs(",\"chain_algo\":", o); jstr(o, info.chain_algo);
        fputs("},\"chain\":{", o);
        fprintf(o, "\"valid\":%s,\"entries\":%d,\"algo\":", chain.valid ? "true" : "false",
                chain.entries);
        jstr(o, chain.algo);
        fputs(",\"tail\":", o); jstr(o, chain.tail);
        fprintf(o, ",\"broken_seq\":%lld,\"expected\":", chain.broken_seq);
        jstr(o, chain.expected);
        fputs(",\"found\":", o); jstr(o, chain.found);
        fputs("},\"evidence\":[", o);
        for (int i = 0; i < nev; i++) {
            if (i) fputc(',', o);
            fputs("{\"id\":", o); jstr(o, ev[i].id);
            fputs(",\"label\":", o); jstr(o, ev[i].label);
            fputs(",\"source\":", o); jstr(o, ev[i].source);
            fputs(",\"dest\":", o); jstr(o, ev[i].dest);
            fprintf(o, ",\"size\":%llu,\"status\":", (unsigned long long)ev[i].size);
            jstr(o, ev[i].status);
            fputs(",\"sha256\":", o); jstr(o, ev[i].sha256);
            fputs(",\"verified_sha256\":", o); jstr(o, ev[i].verified_sha256);
            fputs(",\"blake2b\":", o); jstr(o, ev[i].blake2b);
            fputs(",\"acquired_at\":", o); jstr(o, ev[i].acquired_at);
            fputs(",\"verified_at\":", o); jstr(o, ev[i].verified_at);
            fputs(",\"source_identity\":", o); jstr(o, ev[i].source_identity);
            fputs(",\"protection\":", o); jstr(o, ev[i].protection);
            fputc('}', o);
        }
        fputs("],\"custody\":[", o);
        for (int i = 0; i < ncu; i++) {
            if (i) fputc(',', o);
            fprintf(o, "{\"seq\":%lld,\"ts\":", cu[i].seq);
            jstr(o, cu[i].ts);
            fputs(",\"actor\":", o); jstr(o, cu[i].actor);
            fputs(",\"event\":", o); jstr(o, cu[i].event);
            fputs(",\"subject\":", o); jstr(o, cu[i].subject);
            fputs(",\"detail\":", o); jstr(o, cu[i].detail);
            fputs(",\"prev_hash\":", o); jstr(o, cu[i].prev_hash);
            fputs(",\"hash\":", o); jstr(o, cu[i].hash);
            fputs(",\"algo\":", o); jstr(o, cu[i].algo);
            fputc('}', o);
        }
        fputs("],\"checkpoints\":[", o);
        for (int i = 0; i < ncp; i++) {
            if (i) fputc(',', o);
            fprintf(o, "{\"id\":%lld,\"ts\":", cp[i].id);
            jstr(o, cp[i].ts);
            fprintf(o, ",\"entries\":%d,\"chain_hash\":", cp[i].entries);
            jstr(o, cp[i].chain_hash);
            fputs(",\"result\":", o); jstr(o, cp[i].result);
            fputc('}', o);
        }
        fputs("],\"protection\":[", o);
        for (int i = 0; i < npr; i++) {
            if (i) fputc(',', o);
            fputs("{\"device\":", o); jstr(o, pr[i].device);
            fputs(",\"state\":", o); jstr(o, pr[i].state);
            fputs(",\"updated_at\":", o); jstr(o, pr[i].updated_at);
            fputc('}', o);
        }
        fputs("],\"progress\":", o);
        char *trimmed = trim(progress);
        if (trimmed[0] == '{')
            fputs(trimmed, o);
        else
            fputs("null", o);
        fputs("}\n", o);
    } else {
        printf("CASE|%s|%s|%s|chain_algo=%s\n", info.case_id, info.examiner,
               info.created_at, info.chain_algo);
        if (chain.valid)
            printf("CHAIN|valid|%d|%s|algo=%s\n", chain.entries, chain.tail, chain.algo);
        else
            printf("CHAIN|broken|%lld|%s|%s\n", chain.broken_seq, chain.expected, chain.found);
        for (int i = 0; i < nev; i++)
            printf("EVIDENCE|%s|%s|%llu|%s|sha256=%s|actual=%s|dest=%s|identity=%s|protection=%s\n",
                   ev[i].id, ev[i].status, (unsigned long long)ev[i].size,
                   ev[i].label, ev[i].sha256, ev[i].verified_sha256, ev[i].dest,
                   ev[i].source_identity, ev[i].protection);
        if (ncp > 0)
            printf("CHECKPOINT|%lld|%s|entries=%d|%s|%s\n", cp[ncp - 1].id,
                   cp[ncp - 1].ts, cp[ncp - 1].entries, cp[ncp - 1].result,
                   cp[ncp - 1].chain_hash);
        for (int i = 0; i < npr; i++)
            printf("PROTECT|%s|%s|%s\n", pr[i].device, pr[i].state, pr[i].updated_at);
        printf("COUNT|custody=%d|checkpoints=%d|evidence=%d\n", ncu, ncp, nev);
    }

    free(ev); free(cu); free(cp); free(pr);
    db_close(&db);
    return 0;
}

/* ------------------------------------------------------------------ */
/* report / dashboard / gui / protect                                  */
/* ------------------------------------------------------------------ */

static int cmd_report(int argc, char **argv)
{
    const char *dir = NULL, *format = "html", *out_path = NULL;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--format") == 0 && i + 1 < argc)
            format = argv[++i];
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            out_path = argv[++i];
        else if (!dir)
            dir = argv[i];
        else
            die("unexpected argument: %s", argv[i]);
    }
    if (!dir)
        die("usage: aletheia report <case-dir> [--format html|json] [--out FILE]");

    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    Db db;
    resolve_case(dir, &ctx, &db);
    db_close(&db);

    char *script = find_script("module1-242757/report/report.py");
    if (!script)
        die("cannot locate module1-242757/report/report.py");
    char *script2 = find_script("module1-242757/dashboard/server.py");
    (void)script2;
    free(script2);

    char *args[12];
    int n = 0;
    args[n++] = "python3";
    args[n++] = script;
    args[n++] = "--case-dir"; args[n++] = ctx.dir;
    args[n++] = "--format";   args[n++] = (char *)format;
    if (out_path) { args[n++] = "--out"; args[n++] = (char *)out_path; }
    args[n] = NULL;

    pid_t pid = fork();
    if (pid < 0)
        die("fork failed");
    if (pid == 0) {
        execvp("python3", args);
        _exit(127);
    }
    int st = 0;
    wait_pid(pid, &st);
    free(script);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

static int cmd_dashboard(int argc, char **argv)
{
    char *script = find_script("module1-242757/dashboard/server.py");
    if (!script)
        die("cannot locate module1-242757/dashboard/server.py");
    char *args[12];
    int n = 0;
    args[n++] = "python3";
    args[n++] = script;
    for (int i = 0; i < argc; i++)
        args[n++] = argv[i];
    args[n] = NULL;
    execvp("python3", args);
    die("cannot start python3: %s", strerror(errno));
    return 1;
}

static int cmd_gui(int argc, char **argv)
{
    char *gui = sibling_bin("aletheia-gui");
    char *args[12];
    int n = 0;
    args[n++] = gui;
    for (int i = 0; i < argc && n < 11; i++)
        args[n++] = argv[i];
    args[n] = NULL;
    execv(gui, args);
    die("cannot start aletheia-gui (build app/ with qmake6 first): %s", strerror(errno));
    return 1;
}

static int cmd_protect(int argc, char **argv)
{
    const char *case_dir = NULL;
    const char *pos[2] = { NULL, NULL };
    int npos = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--case") == 0 && i + 1 < argc)
            case_dir = argv[++i];
        else if (npos < 2)
            pos[npos++] = argv[i];
        else
            die("unexpected argument: %s", argv[i]);
    }
    if (npos < 2)
        die("usage: aletheia protect [--case <case-dir>] <device> on|off|status");

    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    Db db;
    int have_case = 0;
    if (case_dir) {
        resolve_case(case_dir, &ctx, &db);
        db_close(&db);
        have_case = 1;
    }

    char *tool = sibling_bin("protect_ctl");
    char *args[12];
    int n = 0;
    args[n++] = tool;
    if (have_case) {
        args[n++] = "--db";   args[n++] = ctx.db;
        args[n++] = "--case"; args[n++] = ctx.case_id;
    }
    args[n++] = (char *)pos[0];
    args[n++] = (char *)pos[1];
    args[n] = NULL;

    pid_t pid = fork();
    if (pid < 0)
        die("fork failed");
    if (pid == 0) {
        execv(tool, args);
        _exit(127);
    }
    int st = 0;
    wait_pid(pid, &st);
    free(tool);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

static void usage(void)
{
    fprintf(stderr,
        "ALETHEIA OS %s - forensic acquisition, custody and verification\n\n"
        "  aletheia init <case-dir> --case-id ID --examiner NAME [--chain-algo A|B]\n"
        "  aletheia acquire <case-dir> <source> --id ID [--label TEXT] [--algo A|B]\n"
        "                   [--allow-unprotected] [--no-verify]\n"
        "  aletheia verify <case-dir> <evidence-id> [--algo A|B] [--timeout N]\n"
        "  aletheia verify-service <case-dir> [--algo A|B] [--once]\n"
        "  aletheia daemon <case-dir> [--interval SECONDS]\n"
        "  aletheia custody-check <case-dir> [--algo A|B] [--json]\n"
        "  aletheia status <case-dir> [--json]\n"
        "  aletheia report <case-dir> [--format html|json] [--out FILE]\n"
        "  aletheia protect [--case <case-dir>] <device> on|off|status\n"
        "  aletheia dashboard [--cases-root DIR] [--port PORT]\n"
        "  aletheia gui [--cases-root DIR]\n",
        ALETHEIA_VERSION);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 1;
    }
    const char *cmd = argv[1];
    int rest = 2;

    if (strcmp(cmd, "init") == 0)
        return cmd_init(argc - rest, argv + rest);
    if (strcmp(cmd, "acquire") == 0)
        return cmd_acquire(argc - rest, argv + rest);
    if (strcmp(cmd, "verify") == 0)
        return cmd_verify(argc - rest, argv + rest);
    if (strcmp(cmd, "verify-service") == 0)
        return cmd_verify_service(argc - rest, argv + rest);
    if (strcmp(cmd, "daemon") == 0)
        return cmd_daemon(argc - rest, argv + rest);
    if (strcmp(cmd, "custody-check") == 0 || strcmp(cmd, "custody") == 0)
        return cmd_custody_check(argc - rest, argv + rest);
    if (strcmp(cmd, "status") == 0)
        return cmd_status(argc - rest, argv + rest);
    if (strcmp(cmd, "report") == 0)
        return cmd_report(argc - rest, argv + rest);
    if (strcmp(cmd, "dashboard") == 0)
        return cmd_dashboard(argc - rest, argv + rest);
    if (strcmp(cmd, "gui") == 0)
        return cmd_gui(argc - rest, argv + rest);
    if (strcmp(cmd, "protect") == 0)
        return cmd_protect(argc - rest, argv + rest);
    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        printf("aletheia %s\n", ALETHEIA_VERSION);
        return 0;
    }
    usage();
    return 1;
}
