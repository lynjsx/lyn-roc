#ifndef LYN_RUNTIME_H
#define LYN_RUNTIME_H

#include "lyn_eval.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Active thread-local request context */
void       lyn_set_cur_rc(LynReqCtx *rc);
LynReqCtx *lyn_cur_rc(void);

/* Request-scoped pool allocation helpers (automatically freed at end of request) */
LynVal *lyn_p(LynVal *v);
char   *lyn_pstr(char *s);
char   *lyn_fmt(const char *fmt, ...);

/* Page metadata helpers */
void        Page_title(const char *title);
void        Page_head(const char *html);
void        Page_stylesheet(const char *href);
void        Page_raw(int status, const char *ctype, const void *data, size_t len);

/* Request helpers */
const char *req_param(const char *name);
const char *req_query(const char *name);
const char *req_header(const char *name);
LynVal     *req_body(void);

/* Auth & RBAC helpers */
bool        is_allowed(const char *perm);
bool        is_dev(void);   /* a request from this computer while developing: never on a live site */
void        lyn_throw(int status, const char *msg);
void        lyn_throw_invalid(const LynVal *fields);    /* 422 with {field: message}, shown beside each field */
void        admin_group(const char *name, const char *icon, int order, const char *description); /* how a tab of the Admin Console looks */

/* DB helpers (using active app's SQLite DB) */
LynVal     *db_query(const char *sql, const LynVal *params);

/* Passwords: auth_hash gives what is stored; auth_verify(password, NULL) takes as long as with an account that exists */
const char *auth_hash(const char *password);
bool        auth_verify(const char *password, const char *hash);
void        auth_end_sessions(const char *user_id);   /* signs an account out everywhere */

/* Small things about one visitor, also without an account */
LynVal     *session_get(const char *key);
void        session_set(const char *key, LynVal *val);
void        session_del(const char *key);

/* Cache, mail, and the files in storage/ */
LynVal     *cache_get(const char *key);                                  /* NULL: not there */
bool        cache_set(const char *key, const LynVal *val, int seconds);
bool        cache_del(const char *key);
bool        mail_send(const char *to, const char *subject, const char *text);
bool        storage_put(const char *path, const void *data, size_t len);
char       *storage_get(const char *path, size_t *len);                  /* NULL: not there; len may be NULL */
bool        storage_del(const char *path);
const char *storage_url(const char *path, int seconds);                  /* an address that works for so long */

/* Rows of a query as a CSV file the browser saves */
void        Page_csv(const char *filename, const LynVal *rows);

/* Dates as text, 2026-12-30, in the time zone of the server */
const char *date_today(void);
const char *date_add(const char *date, int days);                        /* "" when date isn't one */

/* Live, Queue & Context helpers */
void        live_allow(const char *channel, const char *policy);
int64_t     live_emit(const char *channel, const LynVal *payload);
int64_t     queue_push(const char *job_type, const LynVal *payload, int priority, const char *owner_id);
LynVal     *queue_get(int64_t job_id);
void        queue_progress(int64_t job_id, const char *lease, int percent, const char *message);

#ifdef __cplusplus
}
#endif

#endif /* LYN_RUNTIME_H */
