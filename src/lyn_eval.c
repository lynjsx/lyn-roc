#define _POSIX_C_SOURCE 200809L
#include "lyn_eval.h"
#include "lyn_http.h"
#include "lyn_core.h"
#include "lyn_draw.h"
#include "lyn_roc.h"
#include "lyn_crypto.h"
#include "lyn_runtime.h"
#include "lyn_runtime_files.h"
#include "lyn_devtools.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* =========================================================================
 * Request Lifecycle & Auth Refresh
 * ========================================================================= */

static void refresh_user(LynReqCtx *rc);

void lyn_req_init(LynReqCtx *rc, LynApp *app, LynVal *req_obj) {
    memset(rc, 0, sizeof(*rc));
    rc->app = app;
    rc->req = req_obj ? req_obj : lyn_obj();
    lyn_page_init(&rc->page);
    lyn_ctx_init(&rc->ctx);
    rc->used_comps = lyn_obj();
    if (app) rc->live_from = lyn_live_latest(&app->live);

    const char *cname = app && app->config ? lyn_obj_get_str(app->config, "sessionCookie", "lyn_session") : "lyn_session";
    const char *secret = app ? lyn_env_app_key(&app->env) : "";
    bool secure = app ? lyn_env_is_prod(&app->env) : false;
    lyn_session_init(&rc->session, cname, secret, secure);
    if (app && app->db) lyn_session_use_store(&rc->session, app->db);

    LynVal *cookies = lyn_obj_get(rc->req, "cookies");
    if (cookies) {
        const char *cval = lyn_obj_get_str(cookies, cname, "");
        if (cval && *cval) lyn_session_load(&rc->session, cval);
    }
    LynVal *su = lyn_session_get(&rc->session, "_user");
    if (su && su->type == LYN_OBJ) {
        rc->user = lyn_clone(su);
        /* The quick sign-in of the Admin Console asks for no password: its sessions work only where it does. Those from before
         * v0.3.1 don't say how they were made: while developing they end too */
        const char *by = lyn_obj_get_str(rc->session.data, "_by", "");
        if (strcmp(by, "quick") == 0 ? !lyn_http_quick_sign_in(app, rc->req) : !*by && app && !lyn_env_is_prod(&app->env)) {
            lyn_session_del(&rc->session, "_lyn_impersonator_id");
            lyn_session_del(&rc->session, "_lyn_impersonator");
            lyn_req_logout(rc);
        } else refresh_user(rc);
    }
}

static void password_mark(const LynVal *row, char out[17]);

/* "id" is what the configured key column has, also in a table with a column "id" that is something else */
static void key_as_id(LynVal *row, const char *col) {
    if (row && strcmp(col, "id") != 0 && lyn_obj_has(row, col)) lyn_obj_set(row, "id", lyn_clone(lyn_obj_get(row, col)));
}

static LynVal *user_row(LynReqCtx *rc, const LynVal *id) {
    LynVal *cfg = rc->app && rc->app->config ? lyn_obj_get(rc->app->config, "auth") : NULL;
    const char *table = lyn_obj_get_str(cfg, "table", "");
    const char *col = lyn_obj_get_str(cfg, "id", "id");
    if (!*table || !rc->app->db || !id) return NULL;
    char sql[256];
    snprintf(sql, sizeof(sql), "SELECT * FROM \"%s\" WHERE \"%s\" = ?", table, col);
    LynVal *p = lyn_arr();
    lyn_arr_push(p, lyn_clone(id));
    LynVal *row = lyn_db_query_one(rc->app->db, sql, p);
    lyn_free(p);
    key_as_id(row, col);
    return row;
}

static bool has_user_table(const LynReqCtx *rc) {
    LynVal *cfg = rc->app && rc->app->config ? lyn_obj_get(rc->app->config, "auth") : NULL;
    return *lyn_obj_get_str(cfg, "table", "") != '\0';
}

LynVal *lyn_account_row(LynApp *app, const LynVal *id, char mark[17]) {
    char table[97], sql[256];
    if (mark) mark[0] = '\0';
    if (!id || !lyn_app_accounts_table(app, table)) return NULL;
    const char *col = lyn_obj_get_str(lyn_obj_get(app->config, "auth"), "id", "id");
    snprintf(sql, sizeof(sql), "SELECT * FROM \"%s\" WHERE \"%s\" = ?", table, col);
    LynVal *p = lyn_arr();
    lyn_arr_push(p, lyn_clone(id));
    LynVal *row = lyn_db_query_one(app->db, sql, p);
    lyn_free(p);
    if (row && mark) password_mark(row, mark);
    key_as_id(row, col);
    return row;
}

static void password_mark(const LynVal *row, char out[17]) {
    out[0] = '\0';
    for (size_t i = 0; row && i < row->u.o.len; i++) {
        if (lyn_strncasecmp(row->u.o.entries[i].key, "password", 8) != 0) continue;
        const char *h = lyn_as_str(row->u.o.entries[i].val, "");
        char hex[65];
        lyn_sha256_hex((const uint8_t *)h, strlen(h), hex);
        memcpy(out, hex, 16); out[16] = '\0';
        return;
    }
}

static void refresh_user(LynReqCtx *rc) {
    if (!has_user_table(rc)) return;
    LynVal *row = user_row(rc, lyn_obj_get(rc->user, "id"));
    char mark[17];
    password_mark(row, mark);
    if (!row || strcmp(mark, lyn_obj_get_str(rc->session.data, "_pwm", "")) != 0) {
        lyn_free(row);
        lyn_req_logout(rc);
        return;
    }
    for (size_t i = 0; i < rc->user->u.o.len; i++) {
        LynKV *kv = &rc->user->u.o.entries[i];
        LynVal *now = lyn_obj_get(row, kv->key);
        if (now) { lyn_free(kv->val); kv->val = lyn_clone(now); }
    }
    lyn_free(row);
}

bool lyn_req_login(LynReqCtx *rc, const LynVal *user) {
    LynVal *id = user && user->type == LYN_OBJ ? lyn_obj_get(user, "id") : NULL;
    if (!id || (id->type != LYN_INT && (id->type != LYN_STR || !id->u.s.len))) return false;
    LynVal *u = lyn_clone(user);
    lyn_db_drop_secrets(u);
    lyn_session_regenerate(&rc->session);
    lyn_session_del(&rc->session, "_lyn_admin_pwm"); /* the Admin Console asks again */
    if (has_user_table(rc)) {
        LynVal *row = user_row(rc, id);
        if (!row) { lyn_free(u); return false; }
        char mark[17];
        password_mark(row, mark);
        lyn_session_set(&rc->session, "_pwm", lyn_str(mark));
        lyn_free(row);
    }
    lyn_session_set(&rc->session, "_user", lyn_clone(u));
    lyn_session_set(&rc->session, "_by", lyn_str("login"));
    lyn_free(rc->user);
    rc->user = u;
    return true;
}

void lyn_req_logout(LynReqCtx *rc) {
    lyn_session_del(&rc->session, "_user");
    lyn_session_del(&rc->session, "_pwm");
    lyn_session_del(&rc->session, "_by");
    lyn_session_del(&rc->session, "_lyn_admin_pwm");
    lyn_session_regenerate(&rc->session);
    lyn_free(rc->user);
    rc->user = NULL;
}

int lyn_app_accounts(const LynApp *app, char out[97]) {
    out[0] = '\0';
    if (!app || !app->db) return LYN_ACCOUNTS_NONE;
    const char *set = app->config ? lyn_obj_get_str(lyn_obj_get(app->config, "auth"), "table", "") : "";
    LynVal *tables = lyn_db_try(app->db, "SELECT name FROM sqlite_master WHERE type = 'table' ORDER BY name", NULL);
    bool unread = !tables;
    for (size_t i = 0; i < lyn_arr_len(tables); i++) {
        const char *t = lyn_obj_get_str(lyn_arr_get(tables, i), "name", "");
        bool it = *set ? strcmp(t, set) == 0 : strcmp(t, "users") == 0 || (strcmp(t, "members") == 0 && !out[0]);
        if (it && strlen(t) < 97) snprintf(out, 97, "%s", t);
    }
    lyn_free(tables);
    if (!unread && out[0]) { /* a table that is there and can't be read says nothing about who is an administrator */
        char *name = lyn_db_name(out), *sql = malloc(strlen(name) + 32);
        sprintf(sql, "SELECT 1 FROM %s LIMIT 1", name);
        LynVal *one = lyn_db_try(app->db, sql, NULL);
        unread = !one;
        lyn_free(one);
        free(sql); free(name);
    }
    return unread ? LYN_ACCOUNTS_UNKNOWN : out[0] ? LYN_ACCOUNTS_THERE : LYN_ACCOUNTS_NONE;
}

bool lyn_app_accounts_table(const LynApp *app, char out[97]) { return lyn_app_accounts(app, out) == LYN_ACCOUNTS_THERE; }

static const LynVal *ann_args(const LynVal *anns, const char *name) {
    return lyn_obj_get(lyn_obj_get(anns, name), "_args");
}

int lyn_guard(LynReqCtx *rc, const LynVal *anns, const char *what, char *err, size_t cap) {
    if (!anns) return 0;
    if (lyn_obj_has(anns, "RateLimit")) {
        const LynVal *a = ann_args(anns, "RateLimit");
        int max = (int)lyn_as_int(lyn_arr_get(a, 0), 0);
        int win = (int)lyn_as_int(lyn_arr_get(a, 1), 60);
        char who[64];
        LynBuf b; lynbuf_init(&b);
        lyn_visitor_key(lyn_obj_get_str(rc->req, "ip", ""), who);
        lynbuf_appendf(&b, "%s|%s", what ? what : "", who);
        int retry = 0;
        bool ok = max > 0 && win > 0 && lyn_rl_allow(&rc->app->rl, b.data, max, win, &retry);
        lynbuf_free(&b);
        if (!ok) {
            rc->retry_after = retry;
            snprintf(err, cap, "Too many requests. Try again in %d seconds.", retry > 0 ? retry : 1);
            return 429;
        }
    }
    if (lyn_obj_has(anns, "Auth")) {
        if (!rc->user) { snprintf(err, cap, "Sign in first"); return 401; }
        const LynVal *roles = ann_args(anns, "Auth");
        const char *role = lyn_obj_get_str(rc->user, "role", "");
        bool ok = lyn_arr_len(roles) == 0;
        for (size_t i = 0; i < lyn_arr_len(roles); i++) {
            if (*role && strcmp(lyn_as_str(lyn_arr_get(roles, i), ""), role) == 0) ok = true;
        }
        if (!ok) { snprintf(err, cap, "You may not do this"); return 403; }
    }
    if (lyn_obj_has(anns, "Permission")) {
        if (!rc->user) { snprintf(err, cap, "Sign in first"); return 401; }
        if (!lyn_req_can(rc, lyn_as_str(lyn_arr_get(ann_args(anns, "Permission"), 0), ""))) {
            snprintf(err, cap, "You may not do this");
            return 403;
        }
    }
    return 0;
}

bool lyn_req_can(LynReqCtx *rc, const char *perm) {
    if (!rc->user || !rc->app || !rc->app->perms || !perm || !*perm) return false;
    char *uid = lyn_to_cstr_alloc(lyn_obj_get(rc->user, "id"));
    lyn_perms_own_role(rc->user);
    bool ok = *uid && lyn_perms_can(rc->app->perms, uid, perm);
    lyn_perms_own_role(NULL);
    free(uid);
    return ok;
}

void lyn_req_free(LynReqCtx *rc) {
    if (!rc) return;
    /* they may hold each other: first what is in them, then themselves */
    for (size_t i = 0; i < rc->pool_val_len; i++) lyn_drop_contents(rc->pool_vals[i]);
    for (size_t i = 0; i < rc->pool_val_len; i++) free(rc->pool_vals[i]);
    free(rc->pool_vals);
    for (size_t i = 0; i < rc->pool_str_len; i++) free(rc->pool_strs[i]);
    free(rc->pool_strs);
    lyn_page_free(&rc->page);
    lyn_session_free(&rc->session);
    lyn_ctx_free(&rc->ctx);
    lyn_free(rc->user);
    lyn_free(rc->used_comps);
    lyn_free(rc->route_info);
    lyn_free(rc->err_fields);
    memset(rc, 0, sizeof(*rc));
}

/* =========================================================================
 * Functions, Endpoints, Jobs, Components & HTML Document
 * ========================================================================= */

static void no_error(LynReqCtx *rc) {
    rc->err_status = 0;
    rc->err_msg[0] = '\0';
    rc->err_file = NULL;
    rc->err_line = 0;
    lyn_free(rc->err_fields);
    rc->err_fields = NULL;
}

static bool check_param_type(const LynVal *p, const LynVal *v) {
    const char *t = lyn_obj_get_str(p, "type", "any");
    if (strcmp(t, "any") == 0) return true;
    if (!v) return lyn_obj_get_bool(p, "optional", false); /* it has a default */
    if (v->type == LYN_NULL && lyn_obj_get_bool(p, "nullable", false)) return true;
    if (strcmp(t, "float") == 0)  return v->type == LYN_INT || v->type == LYN_DOUBLE;
    if (strcmp(t, "string") == 0) return v->type == LYN_STR;
    if (strcmp(t, "bool") == 0)   return v->type == LYN_BOOL;
    if (v->type != LYN_INT) return false;
    int bits = (int)lyn_obj_get_int(p, "bits", 64);
    bool uns = lyn_obj_get_bool(p, "unsigned", false);
    int64_t max = bits >= 64 ? INT64_MAX : ((int64_t)1 << (bits - !uns)) - 1;
    return v->u.i <= max && v->u.i >= (uns ? 0 : -max - 1);
}

static LynVal *lyn_call_args(const LynVal *params, const LynVal *named) {
    LynVal *out = lyn_arr();
    for (size_t i = 0; i < lyn_arr_len(params); i++) {
        const LynVal *p = lyn_arr_get(params, i), *v = lyn_obj_get(named, lyn_obj_get_str(p, "name", ""));
        /* NULL in the list: not sent, and the function has a value of its own for it (int days = 30) */
        lyn_arr_push(out, v ? lyn_clone(v) : lyn_null());
        if (!v && lyn_obj_get_bool(p, "optional", false)) { lyn_free(out->u.a.items[i]); out->u.a.items[i] = NULL; }
    }
    return out;
}

LynVal *lyn_call_function(LynReqCtx *rc, const char *fn_name, const LynVal *args,
                          int from, int *http_status_out, char *err_buf, size_t err_cap) {
    if (http_status_out) *http_status_out = 200;
    if (!rc || !rc->app || !fn_name || !*fn_name) {
        if (http_status_out) *http_status_out = 404;
        snprintf(err_buf, err_cap, "Unknown function");
        return NULL;
    }

    const char *real_name = fn_name;
    if (from == LYN_CALL_BROWSER) {
        LynVal *mapped = lyn_obj_get(rc->app->rpc, fn_name);
        if (!mapped) {
            if (http_status_out) *http_status_out = 404;
            snprintf(err_buf, err_cap, "Unknown function");
            return NULL;
        }
        real_name = lyn_as_str(mapped, fn_name);
    }

    LynVal *meta = lyn_obj_get(rc->app->functions, real_name);
    if (!meta) {
        if (http_status_out) *http_status_out = 404;
        snprintf(err_buf, err_cap, "Unknown function");
        return NULL;
    }

    LynVal *anns = lyn_obj_get(meta, "annotations");
    if (from == LYN_CALL_BROWSER) {
        int st = lyn_guard(rc, anns, real_name, err_buf, err_cap);
        if (st) { if (http_status_out) *http_status_out = st; return NULL; }
    }

    /* H-24: the browser sends what the parameters of the C function take */
    LynVal *params = lyn_obj_get(meta, "params");
    LynVal *by_name = NULL;
    if (from != LYN_CALL_SERVER && args && args->type == LYN_OBJ && !lyn_obj_get_bool(meta, "takesAll", false)) { /* a form of the console: {"name": value} */
        args = by_name = lyn_call_args(params, args);
        LynReqCtx *now = lyn_cur_rc();
        lyn_set_cur_rc(rc);
        lyn_p(by_name); /* let go with the request */
        lyn_set_cur_rc(now);
    }
    if (from != LYN_CALL_SERVER && lyn_arr_len(args) > lyn_arr_len(params)) {
        if (http_status_out) *http_status_out = 422;
        snprintf(err_buf, err_cap, "Too many values");
        return NULL;
    }
    if (from != LYN_CALL_SERVER && lyn_arr_len(params) > 0) {
        for (size_t i = 0; i < lyn_arr_len(params); i++) {
            LynVal *ps = lyn_arr_get(params, i);
            if (!check_param_type(ps, lyn_arr_get(args, i))) {
                if (http_status_out) *http_status_out = 422;
                const char *t = lyn_obj_get_str(ps, "type", "");
                snprintf(err_buf, err_cap, "%s has to be %s", lyn_obj_get_str(ps, "name", "?"),
                         strcmp(t, "int") == 0 ? "a whole number" : strcmp(t, "float") == 0 ? "a number" : strcmp(t, "bool") == 0 ? "true or false" : "text");
                return NULL;
            }
        }
    }

    LynReqCtx *prev = lyn_cur_rc();
    no_error(rc);
    lyn_set_cur_rc(rc);
    LynVal *empty_args = args ? NULL : lyn_arr();
    LynVal *res = lyn_roc_fn(rc, real_name, args ? args : empty_args);
    lyn_free(empty_args);
    lyn_set_cur_rc(prev);

    if (rc->err_status != 0) {
        if (http_status_out) *http_status_out = rc->err_status;
        if (from == LYN_CALL_SERVER) snprintf(err_buf, err_cap, "%s", rc->err_msg[0] ? rc->err_msg : "Server error");
        else lyn_error_text(rc, rc->err_status, real_name, rc->err_msg, err_buf, err_cap);
        lyn_free(res);
        return NULL;
    }
    if (!res) res = lyn_null();
    if (from == LYN_CALL_BROWSER || from == LYN_CALL_ADMIN) lyn_db_drop_secrets(res);
    return res;
}

/* What an error says to who asked. From 500 on it is the app's own trouble (a crash, SQL that is wrong): the log has it,
 * and only the developer at this computer reads it in the answer. Below 500 the app wrote it for the visitor. */
void lyn_error_text(LynReqCtx *rc, int status, const char *what, const char *msg, char *out, size_t cap) {
    size_t n = strlen(what);
    if (msg && strncmp(msg, what, n) == 0 && strncmp(msg + n, ": ", 2) == 0) msg += n + 2; /* a crash says it already */
    if (status >= 500) {
        char at[300] = "";
        if (rc->err_line) snprintf(at, sizeof(at), " (%s:%d)", rc->err_file, rc->err_line);
        fprintf(stderr, "[lyn] %s: %s%s\n", what, msg && *msg ? msg : "failed", at);
        if (!rc->app || !rc->req || !lyn_http_dev_allowed(rc->app, rc->req, NULL)) msg = NULL;
    }
    snprintf(out, cap, "%s", msg && *msg ? msg : "Something went wrong on the server");
}

LynVal *lyn_eval_function(LynReqCtx *rc, const char *fn_name, const LynVal *args,
                          bool is_rpc, int *http_status_out, char *err_buf, size_t err_cap) {
    return lyn_call_function(rc, fn_name, args, is_rpc ? LYN_CALL_BROWSER : LYN_CALL_SERVER,
                             http_status_out, err_buf, err_cap);
}

LynVal *lyn_eval_endpoint(LynReqCtx *rc, const LynVal *ep_ast, int *status, char *err, size_t cap) {
    if (status) *status = 200;
    const char *fn_name = lyn_obj_get_str(ep_ast, "fn", "");
    LynVal *anns = lyn_obj_get(ep_ast, "annotations");
    int st = lyn_guard(rc, anns, fn_name, err, cap);
    if (st) { if (status) *status = st; return NULL; }

    LynReqCtx *prev = lyn_cur_rc();
    no_error(rc);
    lyn_set_cur_rc(rc);
    LynVal *res = lyn_roc_endpoint(rc, fn_name);
    lyn_set_cur_rc(prev);
    if (rc->err_status) {
        if (status) *status = rc->err_status;
        lyn_error_text(rc, rc->err_status, fn_name, rc->err_msg, err, cap);
        lyn_free(res);
        return NULL;
    }
    return res ? res : lyn_null();
}

LynVal *lyn_run_job(LynReqCtx *rc, const LynVal *job, char *err, size_t cap) {
    const char *jtype = lyn_obj_get_str(job, "type", "");
    const char *fn_name = lyn_obj_get_str(rc->app->jobs, jtype, jtype);
    if (!lyn_obj_has(rc->app->jobs, jtype)) {
        snprintf(err, cap, "No @Job handler for %s", jtype);
        return NULL;
    }
    if (lyn_obj_get_bool(job, "unreadable", false)) {
        snprintf(err, cap, "What was queued with this job can't be read: its payload isn't JSON");
        return NULL;
    }
    LynReqCtx *prev = lyn_cur_rc();
    no_error(rc);
    lyn_set_cur_rc(rc);
    LynVal *res = lyn_roc_job(rc, fn_name, lyn_obj_get(job, "payload"), lyn_obj_get_int(job, "id", 0), lyn_obj_get_str(job, "lease", ""));
    lyn_set_cur_rc(prev);
    if (rc->err_status) {
        snprintf(err, cap, "%s", rc->err_msg[0] ? rc->err_msg : "Job failed");
        lyn_free(res);
        return NULL;
    }
    return res ? res : lyn_obj();
}

static char *render_comp_inner(LynReqCtx *rc, const char *comp_name, const LynVal *props,
                               const char *children_html, bool check_guards) {
    if (!rc || !rc->app || !comp_name || !*comp_name) return lyn_strdup("");
    if (rc->depth > 32) { rc->too_deep = true; return lyn_strdup(""); }

    LynVal *meta = lyn_obj_get(rc->app->components, comp_name);
    if (check_guards && meta) {
        char err[256] = "";
        int st = lyn_guard(rc, lyn_obj_get(meta, "annotations"), comp_name, err, sizeof(err));
        if (st) return lyn_strdup("");
    }

    if (!meta) return lyn_strdup("");

    rc->depth++;
    LynReqCtx *prev = lyn_cur_rc();
    lyn_set_cur_rc(rc);
    LynVal *empty_props = props ? NULL : lyn_obj();
    rc->err_status = 0; rc->err_msg[0] = '\0';
    char *html = lyn_roc_comp(rc, comp_name, props ? props : empty_props, children_html ? children_html : "");
    if (rc->err_status && !rc->draw_status) {
        rc->draw_status = rc->err_status;
        snprintf(rc->draw_msg, sizeof(rc->draw_msg), "%s", rc->err_msg);
    }
    lyn_free(empty_props);
    lyn_set_cur_rc(prev);
    rc->depth--;
    return html ? html : lyn_strdup("");
}

char *lyn_render_component(LynReqCtx *rc, const char *comp_name, const LynVal *props, const char *children_html) {
    return render_comp_inner(rc, comp_name, props, children_html, true);
}

char *lyn_render_page(LynReqCtx *rc, const char *comp_name, const LynVal *props, const char *children_html) {
    return render_comp_inner(rc, comp_name, props, children_html, false);
}

char *lyn_app_css_version(const LynApp *app) {
    if (!app || !app->root_dir) return lyn_strdup("0");
    char pub[PATH_MAX + 16];
    snprintf(pub, sizeof(pub), "%s/style.css", app->paths ? app->paths->public_dir : app->root_dir);
    struct stat st;
    if (stat(pub, &st) == 0) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%lld-%lld", (long long)st.st_mtime, (long long)st.st_size);
        return lyn_strdup(buf);
    }
    return lyn_strdup("0");
}

bool lyn_app_is_spa(const LynApp *app) {
    return app && app->paths && strcmp(app->paths->navigation, "spa") == 0;
}

static void script_tag(const LynReqCtx *rc, LynBuf *b, const char *file) {
    const LynRuntimeFile *f = rc->inline_js ? lyn_runtime_file(file) : NULL;
    if (f) {
        lynbuf_puts(b, "\n<script data-lyn-runtime>\n");
        const char *p = (const char *)f->data, *end = p + f->len, *hit;
        while (p < end && (hit = strstr(p, "</script"))) { lynbuf_append(b, p, (size_t)(hit - p)); lynbuf_puts(b, "<\\/script"); p = hit + 8; }
        if (p < end) lynbuf_append(b, p, (size_t)(end - p));
        lynbuf_puts(b, "\n</script>");
        return;
    }
    lynbuf_appendf(b, "\n<script src=\"/_lyn/assets/%s?v=%s\" data-lyn-runtime></script>", file, lyn_runtime_version());
}

char *lyn_render_document(LynReqCtx *rc, const char *body_html) {
    const char *body = body_html ? body_html : "";
    if (lyn_strncasecmp(body, "<!doctype", 9) == 0 || lyn_strncasecmp(body, "<html", 5) == 0) return lyn_strdup(body);
    LynBuf b; lynbuf_init(&b);
    const char *title = (rc->page.title && rc->page.title[0]) ? rc->page.title
                      : (rc->app && rc->app->config ? lyn_obj_get_str(rc->app->config, "name", "Lyn app") : "Lyn app");
    const char *lang = rc->app && rc->app->config ? lyn_obj_get_str(rc->app->config, "lang", "en") : "en";
    lynbuf_puts(&b, "<!DOCTYPE html>\n<html lang=\"");
    lyn_html_escape_into(lang, strlen(lang), &b);
    lynbuf_puts(&b, "\">\n<head>\n<meta charset=\"utf-8\" />\n"
                    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\" />\n<title>");
    lyn_html_escape_into(title, strlen(title), &b);
    lynbuf_puts(&b, "</title>\n");
    if (rc->dev) lynbuf_puts(&b, "<meta name=\"lyn-hmr\" content=\"/_lyn/hmr\" />\n");
    bool spa = lyn_app_is_spa(rc->app);
    if (spa) { /* a link changes the page without loading it anew: the layout and its state stay */
        lynbuf_appendf(&b, "<meta name=\"lyn-navigation\" content=\"spa\">\n<meta name=\"lyn-version\" content=\"%s\">\n", lyn_runtime_version());
        if (rc->app->layout_comp) lynbuf_appendf(&b, "<meta name=\"lyn-layouts\" content=\"%s\">\n", rc->app->layout_comp);
        lynbuf_puts(&b, "<style>lyn-slot{display:contents}</style>\n");
    }
    for (size_t i = 0; i < lyn_arr_len(rc->page.stylesheets); i++) {
        char *safe = lyn_safe_attr_url("href", lyn_as_str(lyn_arr_get(rc->page.stylesheets, i), ""));
        lynbuf_puts(&b, "<link rel=\"stylesheet\" href=\"");
        lyn_html_escape_into(safe, strlen(safe), &b);
        lynbuf_puts(&b, "\" />\n");
        free(safe);
    }
    for (size_t i = 0; i < lyn_arr_len(rc->page.head_tags); i++) {
        lynbuf_puts(&b, lyn_as_str(lyn_arr_get(rc->page.head_tags, i), ""));
        lynbuf_putc(&b, '\n');
    }
    lynbuf_puts(&b, "</head>\n<body>\n");
    lynbuf_puts(&b, body);

    /* A page without interactive parts gets no JavaScript; others get the files they use */
    if (rc->needs_lyn || rc->dev || spa) script_tag(rc, &b, "lyn.js");
    /* with "spa" the next page comes without its files, so here are all of them */
    if (rc->needs_blocks || spa)  script_tag(rc, &b, "blocks.js");
    if (rc->needs_context || spa) script_tag(rc, &b, "context.js");
    if (rc->needs_server || spa)  script_tag(rc, &b, "server.js");
    if (rc->needs_live || spa)    script_tag(rc, &b, "live.js");
    if (rc->dev || spa) script_tag(rc, &b, "nav.js");
    if (rc->dev) script_tag(rc, &b, "hmr.js");
    if (rc->needs_lyn || spa) script_tag(rc, &b, "roc.js");
    if (rc->needs_lyn) {
        lynbuf_puts(&b, "\n<script data-lyn-components>\n");
        for (size_t i = 0; i < rc->used_comps->u.o.len; i++) lynbuf_puts(&b, lyn_as_str(rc->used_comps->u.o.entries[i].val, ""));
        lynbuf_puts(&b, "</script>");
    }
    for (size_t i = 0; i < lyn_arr_len(rc->page.scripts); i++) {
        char *safe = lyn_safe_attr_url("href", lyn_as_str(lyn_arr_get(rc->page.scripts, i), ""));
        lynbuf_puts(&b, "\n<script src=\"");
        lyn_html_escape_into(safe, strlen(safe), &b);
        lynbuf_puts(&b, "\"></script>");
        free(safe);
    }
    lynbuf_puts(&b, "\n</body>\n</html>\n");
    return lynbuf_steal(&b);
}
