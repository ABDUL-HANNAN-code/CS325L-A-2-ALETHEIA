/* SPDX-License-Identifier: GPL-3.0-or-later */
/* custodyd: Member 2 chain-of-custody service.
 *
 *   - listener thread reads runtime/custody.fifo and queues EVENT lines
 *   - main thread appends queued events to the hash-linked SQLite journal
 *   - detached checkpoint thread periodically forks/execs chain_check and
 *     reads its verdict from pipe P3
 *   - SIGTERM/SIGINT: close the FIFO to new senders, journal everything that
 *     was already sent, then write a final checkpoint
 *   - SIGUSR1: log the current journal tail and entry count
 *   - SIGPIPE: ignored; a closed FIFO is reported as an error code
 */
#include "common.h"
#include "db.h"
#include "protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define QUEUE_CAP 1024
#define EVENT_LINE_MAX 2048
#define DRAIN_LIMIT_MS 3000 /* a sender that never closes cannot block exit */

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_status = 0;

static Db g_db;
static char g_dbpath[PATH_MAX];
static char g_case[64];
static char g_algo[8] = "A";
static int g_interval = 30;
static pthread_mutex_t g_db_lock = PTHREAD_MUTEX_INITIALIZER;
static sem_t g_pending; /* queued events (M5) */
static sem_t g_qspace;  /* free queue slots */
static sem_t g_ck_done; /* checkpoint thread finished */
static sem_t g_ls_done; /* listener thread finished */

static char g_queue[QUEUE_CAP][EVENT_LINE_MAX];
static int g_qhead, g_qtail, g_qcount;
static pthread_mutex_t g_q_lock = PTHREAD_MUTEX_INITIALIZER;

static void on_signal(int sig)
{
    if (sig == SIGUSR1)
        g_status = 1;
    else
        g_stop = 1;
}

/* ------------------------------------------------------------------ */
/* Pipe P3: chain_check -> custodyd                                    */
/* ------------------------------------------------------------------ */

static int run_chain_check(char *out, size_t cap, int *entries_out)
{
    int p3[2];
    if (pipe(p3) != 0)
        return -1;
    char *checker = sibling_bin("chain_check");
    pid_t pid = fork();
    if (pid < 0) {
        close(p3[0]);
        close(p3[1]);
        free(checker);
        return -1;
    }
    if (pid == 0) {
        close(p3[0]);
        dup2(p3[1], STDOUT_FILENO);
        close(p3[1]);
        char *args[] = { checker, "--db", g_dbpath, "--case", g_case,
                         "--algo", g_algo, NULL };
        execv(checker, args);
        _exit(127);
    }
    free(checker);
    close(p3[1]);

    size_t used = 0;
    ssize_t r;
    while ((r = read(p3[0], out + used, cap - 1 - used)) > 0) {
        used += (size_t)r;
        if (used >= cap - 1)
            break;
    }
    out[used] = '\0';
    close(p3[0]);

    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
        ;

    if (entries_out) {
        /* CHAIN|valid|<entries>|<tail>|algo=.. */
        *entries_out = -1;
        char copy[512];
        snprintf(copy, sizeof(copy), "%s", out);
        char *f[6];
        int n = parse_fields(copy, f, 6);
        if (n >= 3 && strcmp(f[0], "CHAIN") == 0)
            *entries_out = atoi(f[2]);
    }
    if (WIFEXITED(st))
        return WEXITSTATUS(st);
    return -1;
}

static void do_checkpoint(void)
{
    char tail[65];
    pthread_mutex_lock(&g_db_lock);
    db_tail_hash(&g_db, g_case, tail);
    pthread_mutex_unlock(&g_db_lock);

    char out[512] = "";
    int entries = -1;
    int rc = run_chain_check(out, sizeof(out), &entries);
    const char *result = rc == 0 ? "valid" : (rc == 1 ? "broken" : "error");

    pthread_mutex_lock(&g_db_lock);
    if (db_checkpoint_add(&g_db, g_case, tail, result) != 0)
        vlog("ERROR", "cannot persist checkpoint");
    pthread_mutex_unlock(&g_db_lock);

    if (rc == 0)
        vlog("INFO", "checkpoint: valid entries=%d tail=%.16s...", entries, tail);
    else
        vlog("WARN", "checkpoint: %s entries=%d tail=%.16s... %s",
             result, entries, tail, out);
}

static void *checkpoint_thread(void *arg)
{
    (void)arg;
    while (!g_stop) {
        struct timespec slice = { .tv_sec = 0, .tv_nsec = 200 * 1000 * 1000L };
        int waited_ms = 0;
        while (!g_stop && waited_ms < g_interval * 1000) {
            nanosleep(&slice, NULL);
            waited_ms += 200;
        }
        if (g_stop)
            break;
        do_checkpoint();
    }
    sem_post(&g_ck_done);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Event queue and listener thread                                     */
/* ------------------------------------------------------------------ */

static void enqueue_line(const char *line)
{
    while (sem_wait(&g_qspace) != 0) {
        if (errno != EINTR) {
            vlog("ERROR", "event queue wait failed");
            return;
        }
        /* Interrupted by a signal: keep waiting. The main thread empties the
         * queue until this thread has finished, so a slot always frees up. */
    }
    pthread_mutex_lock(&g_q_lock);
    snprintf(g_queue[g_qtail], EVENT_LINE_MAX, "%s", line);
    g_qtail = (g_qtail + 1) % QUEUE_CAP;
    g_qcount++;
    pthread_mutex_unlock(&g_q_lock);
    sem_post(&g_pending);
}

static int dequeue_line(char *out, size_t cap)
{
    pthread_mutex_lock(&g_q_lock);
    if (g_qcount == 0) {
        pthread_mutex_unlock(&g_q_lock);
        return 0;
    }
    snprintf(out, cap, "%s", g_queue[g_qhead]);
    g_qhead = (g_qhead + 1) % QUEUE_CAP;
    g_qcount--;
    pthread_mutex_unlock(&g_q_lock);
    sem_post(&g_qspace);
    return 1;
}

typedef struct {
    int fd;
    const char *path;
} Fifo;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Queue every complete line in buf; return the bytes of a trailing fragment. */
static size_t split_lines(char *buf, size_t used)
{
    buf[used] = '\0';
    char *start = buf;
    char *nl;
    while ((nl = strchr(start, '\n')) != NULL) {
        *nl = '\0';
        if (*start)
            enqueue_line(start);
        start = nl + 1;
    }
    size_t left = strlen(start);
    memmove(buf, start, left);
    return left;
}

/* Stop accepting events without losing any. The daemon holds the FIFO O_RDWR,
 * so it counts as a writer and would never see end-of-file. Replace that
 * descriptor with a read-only one and unlink the name: new senders then fail
 * to open it and append to the journal themselves, and read() returns 0 once
 * the last existing sender has closed and the pipe is empty. */
static void drain_fifo(Fifo *f, char *buf, size_t cap, size_t used)
{
    int rd = open(f->path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (rd >= 0) {
        unlink(f->path);
        close(f->fd);
        f->fd = rd;
    }
    long long deadline = now_ms() + DRAIN_LIMIT_MS;
    while (now_ms() < deadline) {
        ssize_t r = read(f->fd, buf + used, cap - 1 - used);
        if (r > 0) {
            used = split_lines(buf, used + (size_t)r);
            continue;
        }
        if (r == 0)
            return; /* every sender has closed: nothing is left behind */
        if (errno == EINTR)
            continue;
        if (errno != EAGAIN)
            break;
        if (rd < 0)
            return; /* still O_RDWR: an empty pipe is the best we can see */
        struct pollfd pfd = { .fd = f->fd, .events = POLLIN };
        poll(&pfd, 1, 50);
    }
    vlog("WARN", "a sender kept custody.fifo open during shutdown");
}

static void *listener_thread(void *arg)
{
    Fifo *f = arg;
    static char buf[65536];
    size_t used = 0;

    while (!g_stop) {
        struct pollfd pfd = { .fd = f->fd, .events = POLLIN };
        int pr = poll(&pfd, 1, 200);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (pr == 0)
            continue;

        ssize_t r = read(f->fd, buf + used, sizeof(buf) - 1 - used);
        if (r < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            vlog("ERROR", "custody fifo read failed: %s", strerror(errno));
            break;
        }
        if (r > 0)
            used = split_lines(buf, used + (size_t)r);
    }
    drain_fifo(f, buf, sizeof(buf), used);
    sem_post(&g_ls_done);
    return NULL;
}

static void handle_event_line(char *line)
{
    /* EVENT|<actor>|<event>|<subject>|<detail> */
    char *f[6];
    int n = parse_fields(line, f, 6);
    if (n < 4 || strcmp(f[0], "EVENT") != 0) {
        vlog("WARN", "ignoring malformed custody line");
        return;
    }
    const char *actor = trim(f[1]);
    const char *event = trim(f[2]);
    const char *subject = trim(f[3]);
    const char *detail = n >= 5 ? trim(f[4]) : "";

    pthread_mutex_lock(&g_db_lock);
    int rc = db_append_event(&g_db, g_case, actor, event, subject, detail, NULL);
    pthread_mutex_unlock(&g_db_lock);
    if (rc != 0)
        vlog("ERROR", "cannot append custody event %s", event);
}

static void drain_queue(void)
{
    char line[EVENT_LINE_MAX];
    while (dequeue_line(line, sizeof(line)))
        handle_event_line(line);
}

static int wait_pending(int timeout_ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += (long)timeout_ms * 1000 * 1000L;
    while (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    int rc;
    do {
        rc = sem_timedwait(&g_pending, &ts);
    } while (rc != 0 && errno == EINTR && !g_stop);
    return rc == 0 ? 0 : -1;
}

int main(int argc, char **argv)
{
    const char *fifo = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--db") == 0 && i + 1 < argc)
            snprintf(g_dbpath, sizeof(g_dbpath), "%s", argv[++i]);
        else if (strcmp(argv[i], "--case") == 0 && i + 1 < argc)
            snprintf(g_case, sizeof(g_case), "%s", argv[++i]);
        else if (strcmp(argv[i], "--fifo") == 0 && i + 1 < argc)
            fifo = argv[++i];
        else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc)
            g_interval = atoi(argv[++i]);
        else if (strcmp(argv[i], "--algo") == 0 && i + 1 < argc) {
            const char *a = argv[++i];
            if (a[0] == 'A' || a[0] == 'B')
                snprintf(g_algo, sizeof(g_algo), "%c", a[0]);
        }
    }
    if (!fifo || !g_dbpath[0] || !g_case[0])
        die("usage: custodyd --db PATH --case ID --fifo PATH [--interval SECONDS]");
    if (g_interval < 1)
        g_interval = 1;

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGUSR1, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    if (ensure_fifo(fifo, 0660) != 0)
        die("cannot create custody fifo %s: %s", fifo, strerror(errno));
    /* One daemon per case: two listeners would split the events between them. */
    char lockpath[PATH_MAX + 8];
    snprintf(lockpath, sizeof(lockpath), "%s.lock", fifo);
    int lockfd = open(lockpath, O_RDWR | O_CREAT | O_CLOEXEC, 0660);
    if (lockfd < 0 || flock(lockfd, LOCK_EX | LOCK_NB) != 0)
        die("custodyd is already running for case %s", g_case);
    Fifo listen_fifo = { .fd = open_fifo_reader(fifo), .path = fifo };
    if (listen_fifo.fd < 0)
        die("cannot open custody fifo %s: %s", fifo, strerror(errno));

    if (db_open(&g_db, g_dbpath) != 0 || db_init_schema(&g_db) != 0)
        die("cannot open case database");
    CaseInfo info;
    if (db_case_get(&g_db, g_case, &info) != 0)
        die("unknown case: %s", g_case);
    /* The journal algorithm is fixed when the case is created. */
    snprintf(g_algo, sizeof(g_algo), "%s", info.chain_algo[0] == 'B' ? "B" : "A");

    sem_init(&g_pending, 0, 0);
    sem_init(&g_qspace, 0, QUEUE_CAP);
    sem_init(&g_ck_done, 0, 0);
    sem_init(&g_ls_done, 0, 0);

    pthread_t listener;
    if (pthread_create(&listener, NULL, listener_thread, &listen_fifo) != 0)
        die("cannot start listener thread");

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    /* Non-default: the checkpoint thread is detached. */
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_t checkpoint;
    if (pthread_create(&checkpoint, &attr, checkpoint_thread, NULL) != 0)
        die("cannot start checkpoint thread");
    pthread_attr_destroy(&attr);

    vlog("INFO", "custodyd ready: case=%s algo=%s interval=%ds fifo=%s",
         g_case, g_algo, g_interval, fifo);

    char line[EVENT_LINE_MAX];
    while (!g_stop) {
        if (wait_pending(250) == 0) {
            while (dequeue_line(line, sizeof(line)))
                handle_event_line(line);
        }
        if (g_status) {
            g_status = 0;
            pthread_mutex_lock(&g_db_lock);
            char tail[65];
            db_tail_hash(&g_db, g_case, tail);
            int entries = db_count(&g_db, g_case, "custody");
            pthread_mutex_unlock(&g_db_lock);
            vlog("INFO", "SIGUSR1: journal entries=%d tail=%.16s...",
                 entries, tail);
        }
    }

    /* The listener is now emptying the FIFO into the queue. Keep journaling
     * until it has finished, then write the final checkpoint. */
    while (sem_trywait(&g_ls_done) != 0) {
        wait_pending(50);
        drain_queue();
    }
    pthread_join(listener, NULL);
    drain_queue();
    while (sem_wait(&g_ck_done) != 0 && errno == EINTR)
        ;
    do_checkpoint();
    vlog("INFO", "final checkpoint written; shutting down");

    db_close(&g_db);
    close(listen_fifo.fd);
    ensure_fifo(fifo, 0660); /* put the name back for the next start */
    close(lockfd);
    sem_destroy(&g_pending);
    sem_destroy(&g_qspace);
    sem_destroy(&g_ck_done);
    sem_destroy(&g_ls_done);
    return 0;
}
