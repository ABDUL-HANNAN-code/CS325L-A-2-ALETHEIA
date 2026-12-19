/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "db.h"

#include "blake2b.h"
#include "common.h"
#include "sha256.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int db_execf(Db *db, const char *fmt, ...)
{
    char sql[32768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(sql, sizeof(sql), fmt, ap);
    va_end(ap);
    return db_exec(db, sql);
}

static int db_open_flags(Db *db, const char *path, int flags)
{
    db->h = NULL;
    if (sqlite3_open_v2(path, &db->h, flags, NULL) != 0) {
        vlog("ERROR", "cannot open database %s: %s", path,
             db->h ? sqlite3_errmsg(db->h) : "unknown error");
        if (db->h)
            sqlite3_close(db->h);
        db->h = NULL;
        return -1;
    }
    sqlite3_busy_timeout(db->h, 10000);
    if ((flags & 0x2) != 0) { /* read-write */
        if (db_exec(db, "PRAGMA journal_mode=WAL;") != 0 ||
            db_exec(db, "PRAGMA synchronous=FULL;") != 0) {
            db_close(db);
            return -1;
        }
    }
    if (db_exec(db, "PRAGMA foreign_keys=ON;") != 0) {
        db_close(db);
        return -1;
    }
    return 0;
}

int db_open(Db *db, const char *path)
{
    return db_open_flags(db, path, SQLITE_OPEN_READWRITE | 0x00000004);
}

int db_open_ro(Db *db, const char *path)
{
    return db_open_flags(db, path, SQLITE_OPEN_READONLY);
}

void db_close(Db *db)
{
    if (db && db->h) {
        sqlite3_close(db->h);
        db->h = NULL;
    }
}

int db_exec(Db *db, const char *sql)
{
    char *err = NULL;
    if (sqlite3_exec(db->h, sql, NULL, NULL, &err) != 0) {
        vlog("ERROR", "sqlite: %s", err ? err : "unknown error");
        sqlite3_free(err);
        return -1;
    }
    return 0;
}

char *db_quote(const char *s)
{
    if (!s)
        s = "";
    size_t n = 3;
    for (const char *p = s; *p; p++)
        n += (*p == '\'') ? 2 : 1;
    char *out = xmalloc(n);
    char *w = out;
    *w++ = '\'';
    for (const char *p = s; *p; p++) {
        if (*p == '\'')
            *w++ = '\'';
        *w++ = *p;
    }
    *w++ = '\'';
    *w = '\0';
    return out;
}

int db_init_schema(Db *db)
{
    return db_exec(db,
        "CREATE TABLE IF NOT EXISTS cases("
        " case_id TEXT PRIMARY KEY,"
        " examiner TEXT NOT NULL,"
        " created_at TEXT NOT NULL,"
        " root TEXT NOT NULL,"
        " chain_algo TEXT NOT NULL DEFAULT 'A');"
        "CREATE TABLE IF NOT EXISTS evidence("
        " case_id TEXT NOT NULL,"
        " id TEXT NOT NULL,"
        " label TEXT NOT NULL DEFAULT '',"
        " source TEXT NOT NULL DEFAULT '',"
        " dest TEXT NOT NULL DEFAULT '',"
        " size INTEGER NOT NULL DEFAULT 0,"
        " status TEXT NOT NULL DEFAULT 'pending',"
        " sha256 TEXT NOT NULL DEFAULT '',"
        " verified_sha256 TEXT NOT NULL DEFAULT '',"
        " blake2b TEXT NOT NULL DEFAULT '',"
        " acquired_at TEXT NOT NULL DEFAULT '',"
        " verified_at TEXT NOT NULL DEFAULT '',"
        " source_identity TEXT NOT NULL DEFAULT '',"
        " protection TEXT NOT NULL DEFAULT '',"
        " PRIMARY KEY(case_id, id));"
        "CREATE TABLE IF NOT EXISTS custody("
        " seq INTEGER PRIMARY KEY AUTOINCREMENT,"
        " case_id TEXT NOT NULL,"
        " ts TEXT NOT NULL,"
        " actor TEXT NOT NULL,"
        " event TEXT NOT NULL,"
        " subject TEXT NOT NULL DEFAULT '',"
        " detail TEXT NOT NULL DEFAULT '',"
        " prev_hash TEXT NOT NULL,"
        " hash TEXT NOT NULL,"
        " algo TEXT NOT NULL DEFAULT 'A');"
        "CREATE INDEX IF NOT EXISTS idx_custody_case ON custody(case_id, seq);"
        "CREATE TABLE IF NOT EXISTS checkpoints("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " case_id TEXT NOT NULL,"
        " ts TEXT NOT NULL,"
        " entries INTEGER NOT NULL DEFAULT 0,"
        " chain_hash TEXT NOT NULL,"
        " result TEXT NOT NULL);"
        "CREATE TABLE IF NOT EXISTS protection("
        " device TEXT PRIMARY KEY,"
        " state TEXT NOT NULL,"
        " updated_at TEXT NOT NULL);");
}

/* ------------------------------------------------------------------ */
/* Hashing                                                             */
/* ------------------------------------------------------------------ */

void db_hash(const char *algo, const void *data, size_t len, char out[65])
{
    if (algo && algo[0] == 'B')
        blake2b_hex(data, len, out);
    else
        sha256_hex(data, len, out);
}

void db_chain_hash(const char *algo, const char *prev, const char *ts,
                   const char *actor, const char *event, const char *subject,
                   const char *detail, char out[65])
{
    char *buf = xasprintf("%s|%s|%s|%s|%s|%s",
                          prev ? prev : "", ts ? ts : "",
                          actor ? actor : "", event ? event : "",
                          subject ? subject : "", detail ? detail : "");
    db_hash(algo, buf, strlen(buf), out);
    free(buf);
}

/* ------------------------------------------------------------------ */
/* Cases                                                               */
/* ------------------------------------------------------------------ */

int db_case_init(Db *db, const char *case_id, const char *examiner,
                 const char *root, const char *chain_algo)
{
    char ts[32];
    now_iso(ts);
    const char *algo = (chain_algo && chain_algo[0] == 'B') ? "B" : "A";

    char *q_id = db_quote(case_id);
    char *q_ex = db_quote(examiner ? examiner : "");
    char *q_ts = db_quote(ts);
    char *q_root = db_quote(root ? root : "");
    char *q_algo = db_quote(algo);
    int rc = db_execf(db,
        "INSERT OR IGNORE INTO cases(case_id, examiner, created_at, root, chain_algo)"
        " VALUES(%s,%s,%s,%s,%s);", q_id, q_ex, q_ts, q_root, q_algo);
    free(q_id); free(q_ex); free(q_ts); free(q_root); free(q_algo);
    if (rc != 0)
        return -1;

    if (db_count(db, case_id, "custody") == 0) {
        char detail[256];
        snprintf(detail, sizeof(detail), "examiner=%s;chain_algo=%s",
                 examiner ? examiner : "", algo);
        if (db_append_event(db, case_id, examiner ? examiner : "system",
                            "CASE_OPENED", case_id, detail, NULL) != 0)
            return -1;
    }
    return 0;
}

int db_case_exists(Db *db, const char *case_id)
{
    return db_count(db, case_id, "cases") > 0;
}

typedef struct {
    CaseInfo *info;
    int found;
} CaseRow;

static int case_cb(void *arg, int argc, char **argv, char **cols)
{
    (void)cols;
    CaseRow *row = arg;
    if (argc < 5)
        return 0;
    snprintf(row->info->case_id, sizeof(row->info->case_id), "%s", argv[0] ? argv[0] : "");
    snprintf(row->info->examiner, sizeof(row->info->examiner), "%s", argv[1] ? argv[1] : "");
    snprintf(row->info->created_at, sizeof(row->info->created_at), "%s", argv[2] ? argv[2] : "");
    snprintf(row->info->root, sizeof(row->info->root), "%s", argv[3] ? argv[3] : "");
    snprintf(row->info->chain_algo, sizeof(row->info->chain_algo), "%s", argv[4] ? argv[4] : "A");
    row->found = 1;
    return 0;
}

int db_case_get(Db *db, const char *case_id, CaseInfo *out)
{
    memset(out, 0, sizeof(*out));
    char *q = db_quote(case_id);
    char sql[512];
    snprintf(sql, sizeof(sql),
             "SELECT case_id, examiner, created_at, root, chain_algo"
             " FROM cases WHERE case_id=%s;", q);
    free(q);

    CaseRow row = { .info = out, .found = 0 };
    char *err = NULL;
    if (sqlite3_exec(db->h, sql, case_cb, &row, &err) != 0) {
        sqlite3_free(err);
        return -1;
    }
    return row.found ? 0 : -1;
}

int db_chain_algo(Db *db, const char *case_id, char out[8])
{
    snprintf(out, 8, "A");
    char *q = db_quote(case_id);
    char sql[512];
    snprintf(sql, sizeof(sql), "SELECT chain_algo FROM cases WHERE case_id=%s;", q);
    free(q);
    char *v = db_scalar(db, sql);
    if (v) {
        if (v[0] == 'B')
            snprintf(out, 8, "B");
        free(v);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Custody journal                                                     */
/* ------------------------------------------------------------------ */

int db_tail_hash(Db *db, const char *case_id, char out[65])
{
    memset(out, '0', 64);
    out[64] = '\0';
    char *q = db_quote(case_id);
    char sql[512];
    snprintf(sql, sizeof(sql),
             "SELECT hash FROM custody WHERE case_id=%s ORDER BY seq DESC LIMIT 1;", q);
    free(q);
    char *value = db_scalar(db, sql);
    if (value && strlen(value) == 64)
        memcpy(out, value, 65);
    free(value);
    return 0;
}

int db_append_event(Db *db, const char *case_id, const char *actor,
                    const char *event, const char *subject, const char *detail,
                    char out_hash[65])
{
    if (db_exec(db, "BEGIN IMMEDIATE;") != 0)
        return -1;

    char prev[65], hash[65], ts[32], algo[8] = "A";
    db_chain_algo(db, case_id, algo);
    db_tail_hash(db, case_id, prev);
    now_iso(ts);
    db_chain_hash(algo, prev, ts, actor ? actor : "", event ? event : "",
                  subject ? subject : "", detail ? detail : "", hash);

    char *q_case = db_quote(case_id);
    char *q_ts = db_quote(ts);
    char *q_actor = db_quote(actor ? actor : "");
    char *q_event = db_quote(event ? event : "");
    char *q_subject = db_quote(subject ? subject : "");
    char *q_detail = db_quote(detail ? detail : "");
    char *q_prev = db_quote(prev);
    char *q_hash = db_quote(hash);
    char *q_algo = db_quote(algo);

    int rc = db_execf(db,
        "INSERT INTO custody(case_id, ts, actor, event, subject, detail, prev_hash, hash, algo)"
        " VALUES(%s,%s,%s,%s,%s,%s,%s,%s,%s);",
        q_case, q_ts, q_actor, q_event, q_subject, q_detail, q_prev, q_hash, q_algo);

    free(q_case); free(q_ts); free(q_actor); free(q_event);
    free(q_subject); free(q_detail); free(q_prev); free(q_hash); free(q_algo);

    if (rc != 0 || db_exec(db, "COMMIT;") != 0) {
        db_exec(db, "ROLLBACK;");
        return -1;
    }
    if (out_hash)
        memcpy(out_hash, hash, 65);
    return 0;
}

typedef struct {
    ChainStatus *out;
    int broken;
} ChainCtx;

static int chain_verify_cb(void *arg, int argc, char **argv, char **cols)
{
    (void)cols;
    ChainCtx *c = arg;
    if (argc < 8)
        return 0;
    const char *seq_s = argv[0] ? argv[0] : "0";
    const char *ts = argv[1] ? argv[1] : "";
    const char *actor = argv[2] ? argv[2] : "";
    const char *event = argv[3] ? argv[3] : "";
    const char *subject = argv[4] ? argv[4] : "";
    const char *detail = argv[5] ? argv[5] : "";
    const char *prev = argv[6] ? argv[6] : "";
    const char *hash = argv[7] ? argv[7] : "";
    const char *algo = c->out->algo;

    c->out->entries++;
    if (strcmp(prev, c->out->tail) != 0) {
        c->broken = 1;
        c->out->valid = 0;
        c->out->broken_seq = atol(seq_s);
        snprintf(c->out->expected, sizeof(c->out->expected), "%s", c->out->tail);
        snprintf(c->out->found, sizeof(c->out->found), "%s", hash);
        return 1;
    }
    char expect[65];
    db_chain_hash(algo, prev, ts, actor, event, subject, detail, expect);
    if (strcmp(expect, hash) != 0) {
        c->broken = 1;
        c->out->valid = 0;
        c->out->broken_seq = atol(seq_s);
        snprintf(c->out->expected, sizeof(c->out->expected), "%s", expect);
        snprintf(c->out->found, sizeof(c->out->found), "%s", hash);
        return 1;
    }
    snprintf(c->out->tail, sizeof(c->out->tail), "%s", hash);
    return 0;
}

int db_chain_verify(Db *db, const char *case_id, const char *algo_override,
                    ChainStatus *out)
{
    memset(out, 0, sizeof(*out));
    out->valid = 1;
    out->entries = 0;
    out->broken_seq = 0;
    memset(out->tail, '0', 64);
    out->tail[64] = '\0';
    if (algo_override && (algo_override[0] == 'A' || algo_override[0] == 'B'))
        snprintf(out->algo, sizeof(out->algo), "%c", algo_override[0]);
    else
        db_chain_algo(db, case_id, out->algo);

    char *q = db_quote(case_id);
    char sql[1024];
    snprintf(sql, sizeof(sql),
             "SELECT seq, ts, actor, event, subject, detail, prev_hash, hash, algo"
             " FROM custody WHERE case_id=%s ORDER BY seq ASC;", q);
    free(q);

    ChainCtx ctx = { .out = out, .broken = 0 };
    char *err = NULL;
    int rc = sqlite3_exec(db->h, sql, chain_verify_cb, &ctx, &err);
    if (rc != 0 && !ctx.broken) {
        vlog("ERROR", "chain query failed: %s", err ? err : "unknown");
        sqlite3_free(err);
        return -1;
    }
    sqlite3_free(err);
    if (ctx.broken)
        out->valid = 0;
    return 0;
}

typedef struct {
    CustodyEvent *ev;
    int n, cap;
} CustodyList;

static int custody_list_cb(void *arg, int argc, char **argv, char **cols)
{
    (void)cols;
    CustodyList *l = arg;
    if (argc < 10)
        return 0;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        l->ev = realloc(l->ev, (size_t)l->cap * sizeof(*l->ev));
        if (!l->ev)
            die("out of memory");
    }
    CustodyEvent *e = &l->ev[l->n++];
    memset(e, 0, sizeof(*e));
    e->seq = atoll(argv[0] ? argv[0] : "0");
    snprintf(e->ts, sizeof(e->ts), "%s", argv[1] ? argv[1] : "");
    snprintf(e->actor, sizeof(e->actor), "%s", argv[2] ? argv[2] : "");
    snprintf(e->event, sizeof(e->event), "%s", argv[3] ? argv[3] : "");
    snprintf(e->subject, sizeof(e->subject), "%s", argv[4] ? argv[4] : "");
    snprintf(e->detail, sizeof(e->detail), "%s", argv[5] ? argv[5] : "");
    snprintf(e->prev_hash, sizeof(e->prev_hash), "%s", argv[6] ? argv[6] : "");
    snprintf(e->hash, sizeof(e->hash), "%s", argv[7] ? argv[7] : "");
    snprintf(e->algo, sizeof(e->algo), "%s", argv[8] ? argv[8] : "A");
    return 0;
}

int db_custody_list(Db *db, const char *case_id, CustodyEvent **out, int *n)
{
    CustodyList l = {0};
    char *q = db_quote(case_id);
    char sql[1024];
    snprintf(sql, sizeof(sql),
             "SELECT seq, ts, actor, event, subject, detail, prev_hash, hash, algo, case_id"
             " FROM custody WHERE case_id=%s ORDER BY seq ASC;", q);
    free(q);
    char *err = NULL;
    if (sqlite3_exec(db->h, sql, custody_list_cb, &l, &err) != 0) {
        sqlite3_free(err);
        free(l.ev);
        return -1;
    }
    *out = l.ev;
    *n = l.n;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Evidence                                                            */
/* ------------------------------------------------------------------ */

int db_evidence_add(Db *db, const char *case_id, const Evidence *ev)
{
    char *q_case = db_quote(case_id);
    char *q_id = db_quote(ev->id);
    char *q_label = db_quote(ev->label);
    char *q_source = db_quote(ev->source);
    char *q_dest = db_quote(ev->dest);
    char *q_status = db_quote(ev->status);
    char *q_sha = db_quote(ev->sha256);
    char *q_blake = db_quote(ev->blake2b);
    char *q_time = db_quote(ev->acquired_at);
    char *q_ident = db_quote(ev->source_identity);
    char *q_prot = db_quote(ev->protection);
    int rc = db_execf(db,
        "INSERT INTO evidence"
        "(case_id,id,label,source,dest,size,status,sha256,blake2b,"
        " acquired_at,source_identity,protection)"
        " VALUES(%s,%s,%s,%s,%s,%llu,%s,%s,%s,%s,%s,%s);",
        q_case, q_id, q_label, q_source, q_dest,
        (unsigned long long)ev->size, q_status, q_sha, q_blake,
        q_time, q_ident, q_prot);
    free(q_case); free(q_id); free(q_label); free(q_source); free(q_dest);
    free(q_status); free(q_sha); free(q_blake); free(q_time);
    free(q_ident); free(q_prot);
    return rc;
}

typedef struct {
    Evidence *ev;
    int found;
} EvidenceRow;

static void fill_evidence(Evidence *ev, char **argv)
{
    memset(ev, 0, sizeof(*ev));
    snprintf(ev->id, sizeof(ev->id), "%s", argv[0] ? argv[0] : "");
    snprintf(ev->label, sizeof(ev->label), "%s", argv[1] ? argv[1] : "");
    snprintf(ev->source, sizeof(ev->source), "%s", argv[2] ? argv[2] : "");
    snprintf(ev->dest, sizeof(ev->dest), "%s", argv[3] ? argv[3] : "");
    ev->size = (uint64_t)strtoull(argv[4] ? argv[4] : "0", NULL, 10);
    snprintf(ev->status, sizeof(ev->status), "%s", argv[5] ? argv[5] : "");
    snprintf(ev->sha256, sizeof(ev->sha256), "%s", argv[6] ? argv[6] : "");
    snprintf(ev->blake2b, sizeof(ev->blake2b), "%s", argv[7] ? argv[7] : "");
    snprintf(ev->acquired_at, sizeof(ev->acquired_at), "%s", argv[8] ? argv[8] : "");
    snprintf(ev->verified_at, sizeof(ev->verified_at), "%s", argv[9] ? argv[9] : "");
    snprintf(ev->source_identity, sizeof(ev->source_identity), "%s", argv[10] ? argv[10] : "");
    snprintf(ev->protection, sizeof(ev->protection), "%s", argv[11] ? argv[11] : "");
    snprintf(ev->verified_sha256, sizeof(ev->verified_sha256), "%s", argv[12] ? argv[12] : "");
}

static int evidence_cb(void *arg, int argc, char **argv, char **cols)
{
    (void)cols;
    EvidenceRow *row = arg;
    if (argc < 13)
        return 0;
    fill_evidence(row->ev, argv);
    row->found = 1;
    return 0;
}

int db_evidence_get(Db *db, const char *case_id, const char *id, Evidence *out)
{
    memset(out, 0, sizeof(*out));
    char *q_case = db_quote(case_id);
    char *q_id = db_quote(id);
    char sql[1024];
    snprintf(sql, sizeof(sql),
             "SELECT id,label,source,dest,size,status,sha256,blake2b,acquired_at,"
             " verified_at,source_identity,protection,verified_sha256"
             " FROM evidence WHERE case_id=%s AND id=%s;", q_case, q_id);
    free(q_case); free(q_id);

    EvidenceRow row = { .ev = out, .found = 0 };
    char *err = NULL;
    if (sqlite3_exec(db->h, sql, evidence_cb, &row, &err) != 0) {
        sqlite3_free(err);
        return -1;
    }
    return row.found ? 0 : -1;
}

int db_evidence_set_verified(Db *db, const char *case_id, const char *id,
                             const char *status, const char *actual_sha256,
                             const char *blake2b, const char *verified_at)
{
    char *q_case = db_quote(case_id);
    char *q_id = db_quote(id);
    char *q_status = db_quote(status);
    char *q_actual = db_quote(actual_sha256);
    char *q_blake = db_quote(blake2b);
    char *q_time = db_quote(verified_at);
    /* blake2b is the reference digest. The first successful verification sets
     * it; a later mismatch or failure must not replace it, or the restored
     * image could never verify again. The digest of a mismatching image is
     * kept in its VERIFICATION_MISMATCH custody event. */
    int rc = db_execf(db,
        "UPDATE evidence SET status=%s, verified_sha256=%s, verified_at=%s,"
        " blake2b=CASE WHEN blake2b='' AND %s='verified' THEN %s ELSE blake2b END"
        " WHERE case_id=%s AND id=%s;",
        q_status, q_actual, q_time, q_status, q_blake, q_case, q_id);
    free(q_case); free(q_id); free(q_status); free(q_actual); free(q_blake); free(q_time);
    return rc;
}

typedef struct {
    Evidence *ev;
    int n, cap;
} EvidenceList;

static int evidence_list_cb(void *arg, int argc, char **argv, char **cols)
{
    (void)cols;
    EvidenceList *l = arg;
    if (argc < 13)
        return 0;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 16;
        l->ev = realloc(l->ev, (size_t)l->cap * sizeof(*l->ev));
        if (!l->ev)
            die("out of memory");
    }
    fill_evidence(&l->ev[l->n++], argv);
    return 0;
}

int db_evidence_list(Db *db, const char *case_id, Evidence **out, int *n)
{
    EvidenceList l = {0};
    char *q = db_quote(case_id);
    char sql[1024];
    snprintf(sql, sizeof(sql),
             "SELECT id,label,source,dest,size,status,sha256,blake2b,acquired_at,"
             " verified_at,source_identity,protection,verified_sha256"
             " FROM evidence WHERE case_id=%s ORDER BY id;", q);
    free(q);
    char *err = NULL;
    if (sqlite3_exec(db->h, sql, evidence_list_cb, &l, &err) != 0) {
        sqlite3_free(err);
        free(l.ev);
        return -1;
    }
    *out = l.ev;
    *n = l.n;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Checkpoints / protection                                            */
/* ------------------------------------------------------------------ */

int db_checkpoint_add(Db *db, const char *case_id, const char *chain_hash,
                      const char *result)
{
    char ts[32];
    now_iso(ts);
    int entries = db_count(db, case_id, "custody");
    char *q_case = db_quote(case_id);
    char *q_ts = db_quote(ts);
    char *q_hash = db_quote(chain_hash);
    char *q_result = db_quote(result);
    int rc = db_execf(db,
        "INSERT INTO checkpoints(case_id, ts, entries, chain_hash, result)"
        " VALUES(%s,%s,%d,%s,%s);", q_case, q_ts, entries, q_hash, q_result);
    free(q_case); free(q_ts); free(q_hash); free(q_result);
    return rc;
}

typedef struct {
    Checkpoint *cp;
    int n, cap;
} CheckpointList;

static int checkpoint_list_cb(void *arg, int argc, char **argv, char **cols)
{
    (void)cols;
    CheckpointList *l = arg;
    if (argc < 5)
        return 0;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 16;
        l->cp = realloc(l->cp, (size_t)l->cap * sizeof(*l->cp));
        if (!l->cp)
            die("out of memory");
    }
    Checkpoint *c = &l->cp[l->n++];
    memset(c, 0, sizeof(*c));
    c->id = atoll(argv[0] ? argv[0] : "0");
    snprintf(c->ts, sizeof(c->ts), "%s", argv[1] ? argv[1] : "");
    c->entries = atoi(argv[2] ? argv[2] : "0");
    snprintf(c->chain_hash, sizeof(c->chain_hash), "%s", argv[3] ? argv[3] : "");
    snprintf(c->result, sizeof(c->result), "%s", argv[4] ? argv[4] : "");
    return 0;
}

int db_checkpoint_list(Db *db, const char *case_id, Checkpoint **out, int *n)
{
    CheckpointList l = {0};
    char *q = db_quote(case_id);
    char sql[512];
    snprintf(sql, sizeof(sql),
             "SELECT id, ts, entries, chain_hash, result FROM checkpoints"
             " WHERE case_id=%s ORDER BY id ASC;", q);
    free(q);
    char *err = NULL;
    if (sqlite3_exec(db->h, sql, checkpoint_list_cb, &l, &err) != 0) {
        sqlite3_free(err);
        free(l.cp);
        return -1;
    }
    *out = l.cp;
    *n = l.n;
    return 0;
}

int db_protection_set(Db *db, const char *device, const char *state)
{
    char ts[32];
    now_iso(ts);
    char *q_dev = db_quote(device);
    char *q_state = db_quote(state);
    char *q_ts = db_quote(ts);
    int rc = db_execf(db,
        "INSERT OR REPLACE INTO protection(device, state, updated_at) VALUES(%s,%s,%s);",
        q_dev, q_state, q_ts);
    free(q_dev); free(q_state); free(q_ts);
    return rc;
}

typedef struct {
    ProtectionRow *p;
    int n, cap;
} ProtectionList;

static int protection_cb(void *arg, int argc, char **argv, char **cols)
{
    (void)cols;
    ProtectionList *l = arg;
    if (argc < 3)
        return 0;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->p = realloc(l->p, (size_t)l->cap * sizeof(*l->p));
        if (!l->p)
            die("out of memory");
    }
    ProtectionRow *p = &l->p[l->n++];
    memset(p, 0, sizeof(*p));
    snprintf(p->device, sizeof(p->device), "%s", argv[0] ? argv[0] : "");
    snprintf(p->state, sizeof(p->state), "%s", argv[1] ? argv[1] : "");
    snprintf(p->updated_at, sizeof(p->updated_at), "%s", argv[2] ? argv[2] : "");
    return 0;
}

int db_protection_list(Db *db, ProtectionRow **out, int *n)
{
    ProtectionList l = {0};
    char *err = NULL;
    if (sqlite3_exec(db->h,
                     "SELECT device, state, updated_at FROM protection ORDER BY device;",
                     protection_cb, &l, &err) != 0) {
        sqlite3_free(err);
        free(l.p);
        return -1;
    }
    *out = l.p;
    *n = l.n;
    return 0;
}

int db_protection_state(Db *db, const char *device, char *out, size_t cap)
{
    if (cap)
        out[0] = '\0';
    char *q = db_quote(device);
    char sql[768];
    snprintf(sql, sizeof(sql), "SELECT state FROM protection WHERE device=%s;", q);
    free(q);
    char *v = db_scalar(db, sql);
    if (v) {
        snprintf(out, cap, "%s", v);
        free(v);
        return 0;
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Counting / scalar helpers                                           */
/* ------------------------------------------------------------------ */

int db_count(Db *db, const char *case_id, const char *table)
{
    char sql[512];
    char *q = db_quote(case_id);
    if (strcmp(table, "cases") == 0)
        snprintf(sql, sizeof(sql), "SELECT COUNT(*) FROM cases WHERE case_id=%s;", q);
    else if (strcmp(table, "evidence") == 0 || strcmp(table, "custody") == 0 ||
             strcmp(table, "checkpoints") == 0)
        snprintf(sql, sizeof(sql), "SELECT COUNT(*) FROM %s WHERE case_id=%s;", table, q);
    else {
        free(q);
        return -1;
    }
    free(q);
    char *value = db_scalar(db, sql);
    int n = value ? atoi(value) : 0;
    free(value);
    return n;
}

typedef struct {
    char *value;
} ScalarRow;

static int scalar_cb(void *arg, int argc, char **argv, char **cols)
{
    (void)cols;
    ScalarRow *row = arg;
    if (argc > 0 && argv[0] && !row->value)
        row->value = xstrdup(argv[0]);
    return 0;
}

char *db_scalar(Db *db, const char *sql)
{
    ScalarRow row = { .value = NULL };
    char *err = NULL;
    if (sqlite3_exec(db->h, sql, scalar_cb, &row, &err) != 0) {
        sqlite3_free(err);
        free(row.value);
        return NULL;
    }
    return row.value;
}
