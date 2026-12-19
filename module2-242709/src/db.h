/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ALETHEIA_DB_H
#define ALETHEIA_DB_H

#include <stddef.h>
#include <stdint.h>

#if defined(__has_include)
#  if __has_include(<sqlite3.h>)
#    include <sqlite3.h>
#    define ALETHEIA_HAVE_SQLITE3_H 1
#  endif
#endif

#ifndef ALETHEIA_HAVE_SQLITE3_H
typedef struct sqlite3 sqlite3;
typedef int (*sqlite3_callback)(void *, int, char **, char **);
extern int sqlite3_open(const char *, sqlite3 **);
extern int sqlite3_open_v2(const char *, sqlite3 **, int, const char *);
extern int sqlite3_close(sqlite3 *);
extern int sqlite3_exec(sqlite3 *, const char *, sqlite3_callback, void *, char **);
extern void sqlite3_free(void *);
extern const char *sqlite3_errmsg(sqlite3 *);
extern int sqlite3_busy_timeout(sqlite3 *, int);
#define SQLITE_OPEN_READONLY 0x00000001
#define SQLITE_OPEN_READWRITE 0x00000002
#endif

typedef struct {
    sqlite3 *h;
} Db;

typedef struct {
    char case_id[64];
    char examiner[128];
    char created_at[32];
    char root[512];
    char chain_algo[8];
} CaseInfo;

typedef struct {
    char id[64];
    char label[128];
    char source[512];
    char dest[512];
    char status[32];
    char sha256[65];
    char blake2b[65];
    char acquired_at[32];
    char verified_at[32];
    char verified_sha256[65];
    char source_identity[1024];
    char protection[64];
    uint64_t size;
} Evidence;

typedef struct {
    long long seq;
    char ts[32];
    char actor[128];
    char event[96];
    char subject[128];
    char detail[1024];
    char prev_hash[65];
    char hash[65];
    char algo[8];
} CustodyEvent;

typedef struct {
    long long id;
    char ts[32];
    int entries;
    char chain_hash[65];
    char result[32];
} Checkpoint;

typedef struct {
    char device[512];
    char state[32];
    char updated_at[32];
} ProtectionRow;

typedef struct {
    int valid;
    int entries;
    long long broken_seq;
    char expected[65];
    char found[65];
    char tail[65];
    char algo[8];
} ChainStatus;

/* Lifecycle ------------------------------------------------------------ */
int db_open(Db *db, const char *path);
int db_open_ro(Db *db, const char *path);
void db_close(Db *db);
int db_init_schema(Db *db);
int db_exec(Db *db, const char *sql);
char *db_quote(const char *s);
char *db_scalar(Db *db, const char *sql);
int db_count(Db *db, const char *case_id, const char *table);

/* Cases ---------------------------------------------------------------- */
int db_case_init(Db *db, const char *case_id, const char *examiner,
                 const char *root, const char *chain_algo);
int db_case_exists(Db *db, const char *case_id);
int db_case_get(Db *db, const char *case_id, CaseInfo *out);
int db_chain_algo(Db *db, const char *case_id, char out[8]);

/* Hashing -------------------------------------------------------------- */
void db_hash(const char *algo, const void *data, size_t len, char out[65]);
void db_chain_hash(const char *algo, const char *prev, const char *ts,
                   const char *actor, const char *event, const char *subject,
                   const char *detail, char out[65]);

/* Custody journal ------------------------------------------------------ */
int db_tail_hash(Db *db, const char *case_id, char out[65]);
int db_append_event(Db *db, const char *case_id, const char *actor,
                    const char *event, const char *subject, const char *detail,
                    char out_hash[65]);
int db_chain_verify(Db *db, const char *case_id, const char *algo_override,
                    ChainStatus *out);
int db_custody_list(Db *db, const char *case_id, CustodyEvent **out, int *n);

/* Evidence ------------------------------------------------------------- */
int db_evidence_add(Db *db, const char *case_id, const Evidence *ev);
int db_evidence_get(Db *db, const char *case_id, const char *id, Evidence *out);
int db_evidence_set_verified(Db *db, const char *case_id, const char *id,
                             const char *status, const char *actual_sha256,
                             const char *blake2b, const char *verified_at);
int db_evidence_list(Db *db, const char *case_id, Evidence **out, int *n);

/* Checkpoints / protection -------------------------------------------- */
int db_checkpoint_add(Db *db, const char *case_id, const char *chain_hash,
                      const char *result);
int db_checkpoint_list(Db *db, const char *case_id, Checkpoint **out, int *n);
int db_protection_set(Db *db, const char *device, const char *state);
int db_protection_list(Db *db, ProtectionRow **out, int *n);
int db_protection_state(Db *db, const char *device, char *out, size_t cap);

#endif /* ALETHEIA_DB_H */
