#ifndef LYN_DB_H
#define LYN_DB_H

#include "lyn_val.h"
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*LynDbTableHook)(const char *table, bool is_write, void *userdata);

typedef struct {
    void           *sqlite_handle; /* sqlite3* */
    char           *path;
    pthread_mutex_t mu;
    LynDbTableHook  hook;
    void           *hook_ud;
    LynVal         *query_log;     /* profiler ring buffer (dev) */
    bool            log_queries;
    char         *(*mask)(const void *with, const char *text); /* what the terminal gets of a message: without secrets (to free) */
    const void     *mask_with;
    bool            quiet;         /* no log line for a failing statement (tests that mean it to fail) */
    char            last_err[512];
    int64_t         file[2], wal[2]; /* device and inode of what is open; the path may lead to something else by now */
    bool            away;          /* it does: statements fail, since what they write would be in a file nobody finds */
    bool            unseen;        /* another request began: the first statement looks whether the file is still the one that is open */
    size_t          query_count; /* all that were logged; query_log keeps the last ones. Both under mu: other threads add to them */
} LynDb;

LynDb  *lyn_db_open(const char *path);
void    lyn_db_close(LynDb *db);
/* What stands at the path now: 0 the file that is open, 1 another one (a copy was put back), -1 none. seen: its size and time
 * mixed, so that two looks tell whether it is still being written (may be NULL). */
int     lyn_db_look(const LynDb *db, uint64_t *seen);
/* Before each request, job and task, under the app's lock: while another file or none is there, statements fail and say so.
 * lynroc serve and queue:work start again with the other file; when the same one is back, it goes on. */
void    lyn_db_follow(LynDb *db);
void    lyn_db_follow_later(LynDb *db); /* at the first statement: a request without one looks at no file */
void    lyn_db_set_hook(LynDb *db, LynDbTableHook hook, void *ud);

/* Parameterized Queries */
LynVal *lyn_db_query(LynDb *db, const char *sql, const LynVal *params);
/* The same, but NULL when it fails: for a list whose absence decides something, as one of denials does */
LynVal *lyn_db_try(LynDb *db, const char *sql, const LynVal *params);
LynVal *lyn_db_query_one(LynDb *db, const char *sql, const LynVal *params);
int64_t lyn_db_exec(LynDb *db, const char *sql, const LynVal *params);
bool    lyn_db_exec_script(LynDb *db, const char *sql);
int64_t lyn_db_last_insert_id(LynDb *db);
bool    lyn_db_end_request(LynDb *db);
bool    lyn_db_is_secret_column(const char *name);
/* INSERT INTO accounts VALUES (?, ?): it names no column, and one of the table's is a secret. Not in the query log. */
size_t  lyn_db_logged(LynDb *db);
/* The first `most` of the statements that were logged after `from`, how many there were in all, and the time of all */
LynVal *lyn_db_log_since(LynDb *db, size_t from, size_t most, size_t *made, double *ms);
bool    lyn_db_fills_a_secret(LynDb *db, const char *sql);
bool    lyn_db_names_a_secret(const char *sql); /* a column or table whose values the profiler doesn't show */
/* SELECT 1 WHERE (SELECT * FROM accounts) = ?: it doesn't name the column either, and its values may be the secret's. Not in
 * the query log. SELECT * FROM accounts WHERE id = ? says what its value is for. */
bool    lyn_db_reads_a_secret(LynDb *db, const char *sql);
void    lyn_db_drop_secrets(LynVal *row_or_rows);
bool    lyn_db_begin(LynDb *db);
bool    lyn_db_commit(LynDb *db);
bool    lyn_db_rollback(LynDb *db);
LynVal *lyn_db_tables(LynDb *db);
/* Studio's profiler shows so many characters of a statement. A little more is kept: secrets are taken out before it is cut. */
#define LYN_SQL_SHOWN 100000
/* The bytes that the first so many characters of a text have */
size_t  lyn_utf8_bytes(const char *s, size_t len, size_t characters);
/* No file of SQLite, a schema with a mistake, a disk that fails: db->last_err says why. An empty database can be read. */
bool    lyn_db_unreadable(LynDb *db);
LynVal *lyn_db_table_info(LynDb *db, const char *table);
/* A table's or column's name as SQL takes it: users stays, order-items and order (a word of SQL) get quotes (free it) */
char   *lyn_db_name(const char *name);

/* Migrations */
bool    lyn_migrator_init(LynDb *db);
/* The files *.sql of a folder, in the order of their names. What stands after a line "-- down" undoes a file.
 * Runs what hasn't run yet, or undoes the last batch. Gives the names, or NULL (db->last_err): then nothing has changed. */
LynVal *lyn_migrate_dir(LynDb *db, const char *dir, bool back);
/* [{migration, status: "ran"|"pending", batch, ran_at}] */
LynVal *lyn_migrate_dir_status(LynDb *db, const char *dir);
/* One statement that only reads (SELECT, WITH, VALUES, EXPLAIN, a PRAGMA without =), or NULL with why. *refused: it
 * isn't one, so nothing was run; otherwise it has a mistake or takes too long. The first keep rows; count: of all. */
LynVal *lyn_db_query_readonly(LynDb *db, const char *sql, size_t keep, int64_t *count, char *why, size_t cap, bool *refused);
/* Any SQL, one statement or more; *affected: the rows it changed */
bool    lyn_db_run_sql(LynDb *db, const char *sql, int64_t *affected, char *why, size_t cap);


#ifdef __cplusplus
}
#endif

#endif /* LYN_DB_H */
