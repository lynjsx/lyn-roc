#define _POSIX_C_SOURCE 200809L
#include "lyn_runtime.h"
#include "lyn_core.h"
#include "lyn_crypto.h"
#include "lyn_http.h"
#include "lyn_activity.h"
#include "lyn_project.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* =========================================================================
 * Thread-local active request context & pool allocator
 * ========================================================================= */

static _Thread_local LynReqCtx *g_cur_rc = NULL;

void       lyn_set_cur_rc(LynReqCtx *rc) { g_cur_rc = rc; }
LynReqCtx *lyn_cur_rc(void)              { return g_cur_rc; }

LynVal *lyn_p(LynVal *v) {
    if (!v || !g_cur_rc || (v->own & (LYN_POOLED | LYN_HELD))) return v;
    LynReqCtx *rc = g_cur_rc;
    v->own |= LYN_POOLED;
    if (rc->pool_val_len >= rc->pool_val_cap) {
        size_t nc = rc->pool_val_cap ? rc->pool_val_cap * 2 : 64;
        rc->pool_vals = (LynVal **)realloc(rc->pool_vals, nc * sizeof(LynVal *));
        rc->pool_val_cap = nc;
    }
    rc->pool_vals[rc->pool_val_len++] = v;
    return v;
}

char *lyn_pstr(char *s) {
    if (!s || !g_cur_rc) return s;
    LynReqCtx *rc = g_cur_rc;
    if (rc->pool_str_len >= rc->pool_str_cap) {
        size_t nc = rc->pool_str_cap ? rc->pool_str_cap * 2 : 64;
        rc->pool_strs = (char **)realloc(rc->pool_strs, nc * sizeof(char *));
        rc->pool_str_cap = nc;
    }
    rc->pool_strs[rc->pool_str_len++] = s;
    return s;
}

char *lyn_fmt(const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *buf = (char *)malloc((size_t)(n > 0 ? n : 0) + 1);
    if (n > 0) vsnprintf(buf, (size_t)n + 1, fmt, ap2);
    else buf[0] = '\0';
    va_end(ap2);
    return lyn_pstr(buf);
}

/* =========================================================================
 * Page, Request, Props, Auth, DB, Live, Queue, Context SDK Wrappers
 * ========================================================================= */

void Page_title(const char *title)      { if (g_cur_rc) lyn_page_set_title(&g_cur_rc->page, title); }
void Page_head(const char *html)        { if (g_cur_rc) lyn_page_add_head(&g_cur_rc->page, html); }
void Page_stylesheet(const char *href)  { if (g_cur_rc) lyn_page_add_stylesheet(&g_cur_rc->page, href); }
void Page_raw(int status, const char *ctype, const void *data, size_t len) {
    if (!g_cur_rc) return;
    g_cur_rc->page.is_raw = true;
    g_cur_rc->page.status = status;
    free(g_cur_rc->page.raw_ctype);
    g_cur_rc->page.raw_ctype = lyn_strdup(ctype ? ctype : "text/plain; charset=utf-8");
    free(g_cur_rc->page.raw_body);
    g_cur_rc->page.raw_body = (char *)malloc(len + 1);
    if (data && len) memcpy(g_cur_rc->page.raw_body, data, len);
    g_cur_rc->page.raw_body[len] = '\0';
    g_cur_rc->page.raw_body_len = len;
}
const char *req_param(const char *name)  { return g_cur_rc ? lyn_obj_get_str(lyn_obj_get(g_cur_rc->req, "params"), name, "") : ""; }
const char *req_query(const char *name)  { return g_cur_rc ? lyn_obj_get_str(lyn_obj_get(g_cur_rc->req, "query"), name, "") : ""; }
const char *req_header(const char *name) {
    if (!g_cur_rc) return "";
    LynVal *hdrs = lyn_obj_get(g_cur_rc->req, "headers");
    if (!hdrs || hdrs->type != LYN_OBJ) return "";
    for (size_t i = 0; i < hdrs->u.o.len; i++) {
        if (lyn_strcasecmp(hdrs->u.o.entries[i].key, name) == 0) return lyn_as_str(hdrs->u.o.entries[i].val, "");
    }
    return "";
}
LynVal     *req_body(void)   { return g_cur_rc ? lyn_obj_get(g_cur_rc->req, "body") : NULL; }
bool is_dev(void) { return g_cur_rc && g_cur_rc->app && g_cur_rc->req && lyn_http_dev_allowed(g_cur_rc->app, g_cur_rc->req, NULL); }
bool        is_allowed(const char *perm)    { return g_cur_rc ? lyn_req_can(g_cur_rc, perm) : false; }
void        lyn_throw(int status, const char *msg) {
    LynReqCtx *rc = g_cur_rc;
    if (!rc) return;
    rc->err_status = status ? status : 400;
    /* A fault of the server may quote an address with a password in it: nobody reads that. Hidden before it is cut to length */
    char *said = rc->err_status >= 500 && rc->app && msg ? lyn_mask_message(&rc->app->env, msg) : NULL;
    snprintf(rc->err_msg, sizeof(rc->err_msg), "%s", said ? said : msg ? msg : "Error");
    free(said);
}

/* {field: "message"} or {field: ["message"]} */
void        lyn_throw_invalid(const LynVal *e) {
    if (!g_cur_rc) return;
    LynVal *fields = lyn_obj();
    const char *first = NULL;
    for (size_t i = 0; e && e->type == LYN_OBJ && i < e->u.o.len; i++) {
        const LynVal *v = e->u.o.entries[i].val;
        LynVal *list = v->type == LYN_ARR ? lyn_clone(v) : lyn_arr();
        if (v->type != LYN_ARR) lyn_arr_push(list, lyn_clone(v));
        lyn_obj_set(fields, e->u.o.entries[i].key, list);
    }
    if (fields->u.o.len) first = lyn_as_str(lyn_arr_get(fields->u.o.entries[0].val, 0), NULL);
    char msg[300];
    snprintf(msg, sizeof(msg), "%s%s%s", first ? fields->u.o.entries[0].key : "", first ? ": " : "", first ? first : "The values are not valid");
    lyn_throw(422, msg);
    lyn_free(g_cur_rc->err_fields);
    g_cur_rc->err_fields = fields;
}

/* The tabs of the Admin Console: their order, icon and the line below the name */
void        admin_group(const char *name, const char *icon, int order, const char *description) {
    if (!g_cur_rc || !g_cur_rc->app || !name || !*name) return;
    LynVal *g = lyn_obj();
    lyn_obj_set_str(g, "name", name);
    lyn_obj_set_str(g, "icon", icon ? icon : "");
    lyn_obj_set_int(g, "order", order);
    lyn_obj_set_str(g, "description", description ? description : "");
    char *key = lyn_admin_group_key(name);
    lyn_obj_set(g_cur_rc->app->admin_groups, key, g);
    free(key);
}

LynVal *db_query(const char *sql, const LynVal *params) {
    if (!g_cur_rc || !g_cur_rc->app || !g_cur_rc->app->db) return lyn_p(lyn_arr());
    return lyn_p(lyn_db_query(g_cur_rc->app->db, sql, params));
}
const char *auth_hash(const char *password) { return lyn_pstr(lyn_password_hash(password)); }
bool        auth_verify(const char *password, const char *hash) {
    if (hash && *hash) return lyn_password_verify(password, hash);
    lyn_password_dummy_verify(password);
    return false;
}
void        auth_end_sessions(const char *user_id) { if (g_cur_rc && g_cur_rc->app && g_cur_rc->app->db) lyn_session_end_all(g_cur_rc->app->db, user_id); }

LynVal     *session_get(const char *key) { return g_cur_rc ? lyn_session_get(&g_cur_rc->session, key) : NULL; }
void        session_set(const char *key, LynVal *val) { if (g_cur_rc) lyn_session_set(&g_cur_rc->session, key, lyn_clone(val)); }
void        session_del(const char *key) { if (g_cur_rc) lyn_session_del(&g_cur_rc->session, key); }

static LynApp *cur_app(void) { return g_cur_rc ? g_cur_rc->app : NULL; }
LynVal     *cache_get(const char *key) { LynApp *a = cur_app(); return a ? lyn_p(lyn_cache_get(&a->cache, key)) : NULL; }
bool        cache_set(const char *key, const LynVal *val, int seconds) { LynApp *a = cur_app(); return a && lyn_cache_set(&a->cache, key, val, seconds); }
bool        cache_del(const char *key) { LynApp *a = cur_app(); return a && lyn_cache_del(&a->cache, key); }
bool        mail_send(const char *to, const char *subject, const char *text) {
    LynApp *a = cur_app();
    return a && lyn_mailer_send(&a->mailer, lyn_env_get(&a->env, "MAIL_FROM", "app@localhost"), to, subject, text, false);
}
bool        storage_put(const char *path, const void *data, size_t len) { LynApp *a = cur_app(); return a && lyn_disk_put(&a->disk, path, data, len); }
char       *storage_get(const char *path, size_t *len) { LynApp *a = cur_app(); size_t n; return a ? lyn_pstr(lyn_disk_get(&a->disk, path, len ? len : &n)) : NULL; }
bool        storage_del(const char *path) { LynApp *a = cur_app(); return a && lyn_disk_delete(&a->disk, path); }
const char *storage_url(const char *path, int seconds) { LynApp *a = cur_app(); return a ? lyn_pstr(lyn_disk_signed_url(&a->disk, path, seconds)) : ""; }

void Page_csv(const char *filename, const LynVal *rows) {
    if (!g_cur_rc) return;
    char name[120];
    size_t n = 0;
    for (const char *p = filename ? filename : ""; *p && n < sizeof(name) - 1; p++) if (isalnum((unsigned char)*p) || strchr("._- ", *p)) name[n++] = *p;
    name[n] = '\0';
    char *csv = lyn_csv_from_rows(rows);
    Page_raw(200, "text/csv; charset=utf-8", csv ? csv : "", csv ? strlen(csv) : 0);
    free(csv);
    lyn_page_set_header(&g_cur_rc->page, "Content-Disposition", lyn_fmt("attachment; filename=\"%s\"", n ? name : "data.csv"));
}

const char *date_today(void) {
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    return lyn_fmt("%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
}
const char *date_add(const char *date, int days) {
    int y, m, d, n = 0;
    if (!date || sscanf(date, "%4d-%2d-%2d%n", &y, &m, &d, &n) != 3 || n != 10 || date[10] || y < 1900 || m < 1 || m > 12 || d < 1 || d > 31 || days > 4000000 || days < -4000000) return "";
    static const int LAST[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (d > LAST[m - 1] || (m == 2 && d == 29 && (y % 4 != 0 || (y % 100 == 0 && y % 400 != 0)))) return "";
    struct tm tm = {0};
    tm.tm_year = y - 1900; tm.tm_mon = m - 1; tm.tm_mday = d + days; tm.tm_hour = 12; tm.tm_isdst = -1;
    if (mktime(&tm) == (time_t)-1 || tm.tm_year + 1900 < 0 || tm.tm_year + 1900 > 9999) return "";
    return lyn_fmt("%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
}

void live_allow(const char *channel, const char *policy) {
    if (g_cur_rc && g_cur_rc->app) lyn_live_allow_channel(&g_cur_rc->app->live, channel, policy);
}
int64_t live_emit(const char *channel, const LynVal *payload) {
    if (!g_cur_rc || !g_cur_rc->app) return 0;
    return lyn_live_emit(&g_cur_rc->app->live, channel, payload);
}
int64_t queue_push(const char *job_type, const LynVal *payload, int priority, const char *owner_id) {
    if (!g_cur_rc || !g_cur_rc->app) return 0;
    return lyn_queue_push(&g_cur_rc->app->queue, job_type, payload, priority, 0, NULL, owner_id, 3);
}
LynVal *queue_get(int64_t job_id) {
    if (!g_cur_rc || !g_cur_rc->app) return NULL;
    char *uid = g_cur_rc->user ? lyn_to_cstr_alloc(lyn_obj_get(g_cur_rc->user, "id")) : lyn_strdup("");
    const char *role = g_cur_rc->user ? lyn_obj_get_str(g_cur_rc->user, "role", "") : "";
    bool is_admin = strcmp(role, "admin") == 0 || strcmp(role, "superadmin") == 0;
    LynVal *j = lyn_queue_get_job(&g_cur_rc->app->queue, job_id, uid, is_admin);
    free(uid);
    return lyn_p(j);
}
void queue_progress(int64_t job_id, const char *lease, int percent, const char *message) {
    if (!g_cur_rc || !g_cur_rc->app) return;
    lyn_queue_progress(&g_cur_rc->app->queue, job_id, lease, percent, message);
}
