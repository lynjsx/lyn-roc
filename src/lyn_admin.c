/* The Admin Console (/_lyn/admin): the pages every Lyn port serves (runtime/ui/admin*.html, the same files as
 * lyn-php's) and their API, as lyn-php's docs/studio-api.md says. What it shows are the functions and endpoints with
 * # @Admin, and those that look like they are for administrators. The Access
 * Control tab is in lyn_admin_rbac.c. */
#define _POSIX_C_SOURCE 200809L
#include "lyn_admin.h"
#include "lyn_activity.h"
#include "lyn_core.h"
#include "lyn_crypto.h"
#include "lyn_devtools.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* =========================================================================
 * Answers
 * ========================================================================= */

static void sec_headers(LynHttpResponse *resp) {
    lyn_obj_set_str(resp->headers, "Cache-Control", "no-store");
    lyn_obj_set_str(resp->headers, "X-Content-Type-Options", "nosniff");
    lyn_obj_set_str(resp->headers, "X-Frame-Options", "DENY");
    lyn_obj_set_str(resp->headers, "Content-Security-Policy", "frame-ancestors 'none'");
    lyn_obj_set_str(resp->headers, "Cross-Origin-Resource-Policy", "same-origin");
    lyn_obj_set_str(resp->headers, "Referrer-Policy", "no-referrer");
}

void lyn_admin_reply(LynHttpResponse *resp, int status, LynVal *v) { lyn_dev_reply(resp, status, v); }

void lyn_admin_fail(LynHttpResponse *resp, int status, const char *msg) {
    LynVal *e = lyn_obj();
    char *m = lyn_mask_message(NULL, msg); /* (one of the app or the database is masked with the app's secrets before) */
    lyn_obj_set_bool(e, "ok", false);
    lyn_obj_set_str(e, "error", m);
    free(m);
    lyn_admin_reply(resp, status, e);
}

bool lyn_admin_method(LynReqCtx *rc, LynHttpResponse *resp, const char *allow) {
    const char *m = lyn_obj_get_str(rc->req, "method", "GET");
    size_t n = strlen(m);
    for (const char *p = allow; *p;) { /* "POST, DELETE" */
        size_t l = strcspn(p, ",");
        if (l == n && strncmp(p, m, n) == 0) return true;
        p += l;
        while (*p == ',' || *p == ' ') p++;
    }
    lyn_obj_set_str(resp->headers, "Allow", allow);
    lyn_admin_fail(resp, 405, "Method Not Allowed");
    return false;
}

static LynVal *ok_obj(void) {
    LynVal *o = lyn_obj();
    lyn_obj_set_bool(o, "ok", true);
    return o;
}

static LynVal *text_or_null(const char *s) { return s && *s ? lyn_str(s) : lyn_null(); }

/* =========================================================================
 * Names
 * ========================================================================= */

void lyn_admin_slug(const char *in, char *out, size_t cap) {
    size_t w = 0;
    bool dash = false;
    for (const char *p = in ? in : ""; *p && w + 2 < cap; p++) {
        if (!isalnum((unsigned char)*p)) { dash = w > 0; continue; }
        if (dash) out[w++] = '-';
        dash = false;
        out[w++] = (char)tolower((unsigned char)*p);
    }
    out[w] = '\0';
    if (!w) snprintf(out, cap, "general");
}

/* One tab for "Users" and "users". To free */
char *lyn_admin_group_key(const char *name) {
    char *k = lyn_strdup(name);
    for (char *p = k; *p; p++) *p = (char)tolower((unsigned char)*p);
    return k;
}

/* "list_users", "adminKpis" -> "List Users", "Admin Kpis" */
void lyn_admin_label(const char *in, char *out, size_t cap) {
    size_t w = 0;
    bool up = true;
    for (const char *p = in ? in : ""; *p && w + 2 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '_' || c == '-' || c == '.' || c == ' ' || c == ':') { up = true; continue; }
        if (isupper(c) && p > in && islower((unsigned char)p[-1])) up = true;
        if (up && w) out[w++] = ' ';
        out[w++] = (char)(up ? toupper(c) : tolower(c));
        up = false;
    }
    out[w] = '\0';
}

static const char *short_name(const char *fn) {
    const char *dot = strrchr(fn, '.');
    return dot ? dot + 1 : fn;
}

/* Is one of the words of "a|b|c" in s (whole: s begins with it)? */
static bool has_word(const char *s, const char *words, bool begins) {
    char w[40];
    for (const char *p = words; *p;) {
        size_t n = strcspn(p, "|");
        snprintf(w, sizeof(w), "%.*s", (int)(n < 39 ? n : 39), p);
        if (begins ? strncmp(s, w, strlen(w)) == 0 : strstr(s, w) != NULL) return true;
        p += p[n] ? n + 1 : n;
    }
    return false;
}

/* =========================================================================
 * Who is in the console
 * ========================================================================= */

static const char *env_text(LynApp *app, const char *key) {
    const char *v = lyn_env_get(&app->env, key, "");
    return v && *v ? v : NULL;
}

static bool env_credentials(LynApp *app) { return env_text(app, "LYN_ADMIN_PASSWORD_HASH") || env_text(app, "LYN_ADMIN_PASSWORD"); }

/* With accounts that can't be read nobody is let in who needs one, the developer included */
static const char *const UNREADABLE = "The database can't be read, so Lyn can't tell who may come in here. The server's terminal or log has the details.";

static const char *env_user(LynApp *app) {
    const char *u = env_text(app, "LYN_ADMIN_EMAIL");
    if (!u) u = env_text(app, "LYN_ADMIN_USER");
    return u ? u : "admin";
}

/* Tells one set of LYN_ADMIN_* credentials from another without keeping them in the session: "salt:hash", salted and
 * slow (some milliseconds), because LYN_ADMIN_PASSWORD is the password itself. */
static void env_mark(LynApp *app, const char *salt, char out[100]) {
    static char last_in[65], last_out[100]; /* (one request at a time) */
    const char *pw = env_text(app, "LYN_ADMIN_PASSWORD_HASH");
    if (!pw) pw = env_text(app, "LYN_ADMIN_PASSWORD");
    LynBuf b;
    lynbuf_init(&b);
    lynbuf_appendf(&b, "%s|%s|%s", salt, env_user(app), pw ? pw : "");
    char key[65];
    lyn_sha256_hex((const uint8_t *)b.data, b.len, key);
    if (strcmp(key, last_in) != 0) {
        uint8_t dk[32];
        lyn_pbkdf2_sha256((const uint8_t *)b.data, b.len, (const uint8_t *)salt, strlen(salt), 20000, dk, sizeof(dk));
        char *hex = lyn_hex_encode(dk, sizeof(dk));
        snprintf(last_out, sizeof(last_out), "%s:%s", salt, hex);
        snprintf(last_in, sizeof(last_in), "%s", key);
        free(hex);
    }
    lynbuf_free(&b);
    snprintf(out, 100, "%s", last_out);
}

/* {id, name, email, role} of the account in LYN_ADMIN_*, when this session signed in with it and it is still the same */
static LynVal *env_session(LynApp *app, LynReqCtx *rc) {
    const char *mark = lyn_as_str(lyn_session_get(&rc->session, "_lyn_admin_mark"), "");
    if (!*mark) return NULL;
    char salt[40], now[100];
    snprintf(salt, sizeof(salt), "%.*s", (int)strcspn(mark, ":"), mark);
    if (env_credentials(app)) env_mark(app, salt, now); else now[0] = '\0';
    if (!*now || !lyn_ct_equal(now, strlen(now), mark, strlen(mark))) {
        lyn_session_del(&rc->session, "_lyn_admin_mark");
        return NULL;
    }
    LynVal *u = lyn_obj();
    lyn_obj_set_str(u, "id", "env-admin");
    lyn_obj_set_str(u, "name", env_user(app));
    lyn_obj_set_str(u, "email", env_user(app));
    lyn_obj_set_str(u, "role", "admin");
    return u;
}

/* The roles that make an account an administrator's, in any case */
static const char *const ADMIN_ROLES[] = {"admin", "super", "superadmin", "super_admin", "owner", NULL};
static bool admin_role(const char *role) {
    char *r = lyn_trim_alloc(role ? role : "");
    bool ok = false;
    for (int i = 0; ADMIN_ROLES[i]; i++) ok = ok || lyn_strcasecmp(ADMIN_ROLES[i], r) == 0;
    free(r);
    return ok;
}

static bool account_can(LynApp *app, const LynVal *account, const char *permission) {
    char *id = lyn_to_cstr_alloc(lyn_obj_get(account, "id"));
    lyn_perms_own_role(account); /* the "role" of its row counts as one of its roles */
    bool ok = app->perms && *id && *permission && lyn_perms_can(app->perms, id, permission);
    lyn_perms_own_role(NULL);
    free(id);
    return ok;
}

/* The permission that lets an account in, beside the roles: "admin": {"permission": "..."} in lyn.json */
static const char *console_permission(const LynApp *app) {
    const char *p = lyn_obj_get_str(lyn_obj_get(app->config, "admin"), "permission", "");
    return *p ? p : "admin.access";
}

static bool is_administrator(LynApp *app, const LynVal *account) {
    return account && (admin_role(lyn_obj_get_str(account, "role", "")) || account_can(app, account, console_permission(app)));
}

/* {id, name, email, role} of an account, and nothing else of its row */
static LynVal *account_of(const LynVal *row) {
    static const char *const NAME[] = {"name", "full_name", "username", "email", NULL};
    LynVal *u = lyn_obj();
    const LynVal *id = lyn_obj_get(row, "id");
    lyn_obj_set(u, "id", id ? lyn_clone(id) : lyn_null());
    const char *name = "";
    for (int i = 0; NAME[i] && !*name; i++) name = lyn_obj_get_str(row, NAME[i], "");
    lyn_obj_set(u, "name", text_or_null(name));
    lyn_obj_set(u, "email", text_or_null(lyn_obj_get_str(row, "email", "")));
    lyn_obj_set(u, "role", text_or_null(lyn_obj_get_str(row, "role", "")));
    return u;
}

/* The account signed in to the app as its table says now (its role may have changed since), or NULL. What the session
 * remembers of it doesn't count when the table is there and doesn't have it, or can't be read. */
static LynVal *app_account(LynApp *app, LynReqCtx *rc) {
    if (!rc->user) return NULL;
    char mark[17];
    LynVal *row = lyn_account_row(app, lyn_obj_get(rc->user, "id"), mark);
    if (!row && app->db && app->db->last_err[0]) return NULL;
    if (row) {
        const char *was = lyn_as_str(lyn_session_get(&rc->session, "_lyn_admin_pwm"), "");
        if (*was && strcmp(was, mark) != 0) { /* another password since it signed in here */
            lyn_free(row);
            lyn_req_logout(rc);
            return NULL;
        }
        LynVal *u = account_of(row);
        if (!lyn_obj_has(row, "role")) lyn_obj_set(u, "role", text_or_null(lyn_obj_get_str(rc->user, "role", "")));
        lyn_free(row);
        return u;
    }
    char table[97];
    bool named = *lyn_obj_get_str(lyn_obj_get(app->config, "auth"), "table", "") != '\0';
    int there = lyn_app_accounts(app, table);
    if (there == LYN_ACCOUNTS_UNKNOWN || (named && there == LYN_ACCOUNTS_THERE)) return NULL; /* the account is gone */
    return account_of(rc->user);
}

static bool good_token(LynApp *app, LynReqCtx *rc) {
    const char *tok = lyn_env_get(&app->env, "LYN_ADMIN_TOKEN", "");
    const char *got = lyn_http_header(lyn_obj_get(rc->req, "headers"), "X-Lyn-Admin-Token");
    return got && strlen(tok) >= 32 && lyn_ct_equal(got, strlen(got), tok, strlen(tok));
}

/* =========================================================================
 * Guards
 * ========================================================================= */

/* A call of the console's own page: X-Lyn-Admin: 1, which another site can't add without a preflight that is never
 * answered, and nothing says that it came from elsewhere */
static bool admin_call(LynReqCtx *rc, LynHttpResponse *resp) {
    const LynVal *hdrs = lyn_obj_get(rc->req, "headers");
    const char *x = lyn_http_header(hdrs, "X-Lyn-Admin"), *site = lyn_http_header(hdrs, "Sec-Fetch-Site");
    if (!x || strcmp(x, "1") != 0) { lyn_admin_fail(resp, 403, "Missing X-Lyn-Admin header"); return false; }
    if (site && lyn_strcasecmp(site, "same-origin") != 0 && lyn_strcasecmp(site, "none") != 0) {
        lyn_admin_fail(resp, 403, "Cross-site requests to Lyn Admin are not allowed");
        return false;
    }
    if (lyn_origin_mismatch(rc->req)) { lyn_admin_fail(resp, 403, "Cross-origin requests to Lyn Admin are not allowed"); return false; }
    if (!lyn_body_is_object(rc->req)) { lyn_admin_fail(resp, 400, "Send a JSON object"); return false; }
    return true;
}

/* In production the names in LYN_ADMIN_HOSTS, when there are any. In development always: a password doesn't change that
 * another site's DNS can point its name at this computer. Who sends LYN_ADMIN_TOKEN is no browser. */
static bool host_ok(LynApp *app, LynReqCtx *rc, bool token, LynHttpResponse *resp) {
    const char *host = lyn_http_header(lyn_obj_get(rc->req, "headers"), "Host");
    bool open = token || lyn_env_is_prod(&app->env);
    if (!host || !*host || (open && !env_text(app, "LYN_ADMIN_HOSTS"))) return true;
    char name[256], msg[420];
    lyn_host_name(host, name, sizeof(name));
    if (lyn_host_in_env_list(app, "LYN_ADMIN_HOSTS", name) || (!open && lyn_host_is_local_name(name))) return true;
    snprintf(msg, sizeof(msg), "Lyn Admin does not answer to Host '%.120s'. Add LYN_ADMIN_HOSTS=%.120s to .env.", name, name);
    lyn_admin_fail(resp, 403, msg);
    return false;
}

/* =========================================================================
 * The pages
 * ========================================================================= */

static void console_title(const LynApp *app, char *out, size_t cap) {
    const char *own = lyn_obj_get_str(lyn_obj_get(app->config, "admin"), "title", ""), *name = lyn_obj_get_str(app->config, "name", "");
    if (*own) snprintf(out, cap, "%s", own);
    else if (*name) snprintf(out, cap, "%s Admin", name);
    else snprintf(out, cap, "Lyn Admin");
}

/* What login names an account of the app that is an administrator's, for one click; only on this computer */
static LynVal *dev_accounts(LynApp *app, const LynAdminWho *w) {
    LynVal *out = lyn_arr();
    if (!w->quick) return out;
    LynVal *all = lyn_accounts_with(app, "role", ADMIN_ROLES, 50); /* (also those behind a thousand customers) */
    for (size_t i = 0; i < lyn_arr_len(all); i++) {
        LynVal *a = lyn_arr_get(all, i);
        if (!admin_role(lyn_obj_get_str(a, "role", ""))) continue;
        LynVal *u = account_of(a);
        char *id = lyn_to_cstr_alloc(lyn_obj_get(u, "id"));
        lyn_obj_set_str(u, "id", id);
        free(id);
        lyn_arr_push(out, u);
    }
    lyn_free(all);
    return out;
}

static void serve_page(LynApp *app, LynReqCtx *rc, const LynAdminWho *w, LynHttpResponse *resp, int status, const char *file, const char *reason) {
    char title[200];
    console_title(app, title, sizeof(title));
    LynVal *login = lyn_obj();
    lyn_obj_set(login, "studioUrl", w->dev ? lyn_str("/_lyn/studio") : lyn_null());
    lyn_obj_set(login, "devAccounts", dev_accounts(app, w));
    char table[97];
    if (w->dev && !w->guarded && !w->quick && lyn_app_accounts_table(app, table)) lyn_obj_set_bool(login, "openAtLocalhost", true);
    char *t = lyn_html_escape(title), *lj = lyn_script_json(login), *r = lyn_html_escape(reason ? reason : "");
    lyn_free(login);
    /* the last of each page isn't in the others, and then nothing is put in for it */
    const char *const K[] = {"__BASE_JSON__", "__ADMIN_TITLE__", "__ADMIN_PREFIX__", "__LOGIN_JSON__", "__REASON__"};
    const char *const V[] = {"\"/_lyn/admin\"", t, "/_lyn/admin", lj, r};
    size_t len = 0;
    char *html = lyn_ui_page(file, K, V, 5, &len);
    bool head = strcmp(lyn_obj_get_str(rc->req, "method", "GET"), "HEAD") == 0;
    lyn_http_resp_set_body(resp, html ? status : 500, "text/html; charset=utf-8", html && !head ? html : "", html && !head ? len : 0);
    free(html); free(t); free(lj); free(r);
}

/* =========================================================================
 * Signing in
 * ========================================================================= */

static void too_many(LynHttpResponse *resp, int retry) {
    char wait[16], msg[80];
    if (retry < 1) retry = 1;
    snprintf(wait, sizeof(wait), "%d", retry);
    snprintf(msg, sizeof(msg), "Too many login attempts. Try again in %ds.", retry);
    lyn_obj_set_str(resp->headers, "Retry-After", wait);
    lyn_admin_fail(resp, 429, msg);
}

static LynVal *row_where(LynApp *app, const char *table, const char *column, const char *value) {
    char sql[300];
    snprintf(sql, sizeof(sql), "SELECT * FROM \"%s\" WHERE \"%s\" = ? LIMIT 1", table, column);
    LynVal *a = lyn_arr();
    lyn_arr_push(a, lyn_str(value));
    LynVal *row = lyn_db_query_one(app->db, sql, a);
    lyn_free(a);
    return row;
}

/* The account with this email address (as it is or in small letters) or user name */
static LynVal *find_account(LynApp *app, const char *table, const char *identity) {
    LynVal *cols = lyn_db_table_info(app->db, table), *row = NULL;
    bool email = false, username = false;
    for (size_t i = 0; i < lyn_arr_len(cols); i++) {
        const char *c = lyn_obj_get_str(lyn_arr_get(cols, i), "name", "");
        email = email || lyn_strcasecmp(c, "email") == 0;
        username = username || lyn_strcasecmp(c, "username") == 0;
    }
    lyn_free(cols);
    char *low = lyn_strdup(identity);
    for (char *p = low; *p; p++) *p = (char)tolower((unsigned char)*p);
    if (email) row = row_where(app, table, "email", low);
    if (!row && email && strcmp(low, identity) != 0) row = row_where(app, table, "email", identity);
    if (!row && username) row = row_where(app, table, "username", identity);
    free(low);
    return row;
}

static void api_login(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    if (!lyn_admin_method(rc, resp, "POST")) return;
    char ip[64];
    lyn_visitor_key(lyn_obj_get_str(rc->req, "ip", ""), ip);
    char bucket[200], account[120], known[320], hex[65];
    int retry = 0;
    snprintf(bucket, sizeof(bucket), "admin-login|%s", ip);
    if (!lyn_rl_allow(&app->rl, bucket, 10, 60, &retry)) { too_many(resp, retry); return; }

    const LynVal *body = lyn_body(rc->req), *who = lyn_obj_get(body, "email");
    char wrong[160] = "";
    char *identity = lyn_body_text(body, who && who->type != LYN_NULL ? "email" : "username", wrong, sizeof(wrong));
    const char *password = lyn_obj_get_str(body, "password", "");
    if (*wrong || !*identity || !*password) { free(identity); lyn_admin_fail(resp, 422, *wrong ? wrong : "Email/username and password are required."); return; }

    /* Per account too: the limit per address alone lets many addresses guess one password between them. An address that
     * has signed in to the account isn't held up by the others, so they can't lock its owner out. */
    char *low = lyn_strdup(identity);
    for (char *p = low; *p; p++) *p = (char)tolower((unsigned char)*p);
    lyn_sha256_hex((const uint8_t *)low, strlen(low), hex);
    snprintf(account, sizeof(account), "admin-account|%s", hex);
    snprintf(known, sizeof(known), "keep|admin-known|%s|%s", hex, ip);
    if (!lyn_rl_hits(&app->rl, known, 30 * 86400) && !lyn_rl_allow(&app->rl, account, 20, 300, &retry)) {
        free(low); free(identity);
        too_many(resp, retry);
        return;
    }

    LynVal *user = NULL;
    char table[97];
    int status = 401, there = env_credentials(app) ? LYN_ACCOUNTS_NONE : lyn_app_accounts(app, table);
    const char *why = "Invalid email/username or password.";
    if (env_credentials(app)) {
        const char *hash = env_text(app, "LYN_ADMIN_PASSWORD_HASH"), *plain = env_text(app, "LYN_ADMIN_PASSWORD");
        char *want = lyn_strdup(env_user(app));
        for (char *p = want; *p; p++) *p = (char)tolower((unsigned char)*p);
        bool user_ok = lyn_ct_equal(want, strlen(want), low, strlen(low));
        bool pass_ok = hash ? lyn_password_verify(password, hash) : lyn_ct_equal(plain, strlen(plain), password, strlen(password));
        free(want);
        if (user_ok && pass_ok) {
            char mark[100], *salt = lyn_random_hex(8);
            env_mark(app, salt, mark);
            free(salt);
            lyn_req_logout(rc); /* (a new session id) */
            lyn_session_set(&rc->session, "_lyn_admin_mark", lyn_str(mark));
            user = env_session(app, rc);
        }
    } else if (there == LYN_ACCOUNTS_UNKNOWN) {
        status = 503;
        why = UNREADABLE;
    } else if (there == LYN_ACCOUNTS_THERE) {
        LynVal *row = find_account(app, table, identity);
        const char *hash = lyn_obj_get_str(row, "password_hash", lyn_obj_get_str(row, "password", ""));
        if (!*hash) lyn_password_dummy_verify(password); /* as long as for an account that exists */
        else if (lyn_password_verify(password, hash)) {
            const char *idc = lyn_obj_get_str(lyn_obj_get(app->config, "auth"), "id", "id");
            if (strcmp(idc, "id") != 0 && lyn_obj_has(row, idc)) lyn_obj_set(row, "id", lyn_clone(lyn_obj_get(row, idc)));
            if (!is_administrator(app, row)) {
                status = 403;
                why = "This account isn't an administrator's (a role of admin, super, superadmin, super_admin, owner, or the permission admin.access).";
            } else {
                char mark[17];
                lyn_free(lyn_account_row(app, lyn_obj_get(row, "id"), mark));
                if (lyn_req_login(rc, row)) {
                    lyn_session_del(&rc->session, "_lyn_admin_mark");
                    lyn_session_set(&rc->session, "_lyn_admin_pwm", lyn_str(mark));
                    user = account_of(row);
                }
            }
        }
        lyn_free(row);
    } else {
        lyn_password_dummy_verify(password);
        status = 400;
        why = "No authentication backend configured. Give the app a database with a users table (\"auth\" in lyn.json names another one), or set LYN_ADMIN_PASSWORD.";
    }
    free(low); free(identity);
    if (!user) { lyn_admin_fail(resp, status, why); return; }

    /* (the address's count stays: signing in to an account of your own must not buy more guesses at another) */
    lyn_rl_clear(&app->rl, account);
    lyn_rl_clear(&app->rl, known);
    lyn_rl_allow(&app->rl, known, 1, 30 * 86400, NULL);
    LynVal *ok = ok_obj();
    lyn_obj_set(ok, "user", user);
    lyn_admin_reply(resp, 200, ok);
}

static void api_logout(LynReqCtx *rc, LynHttpResponse *resp) {
    if (!lyn_admin_method(rc, resp, "POST")) return;
    lyn_session_del(&rc->session, "_lyn_admin_mark");
    lyn_req_logout(rc);
    lyn_admin_reply(resp, 200, ok_obj());
}

static void api_dev_login(LynApp *app, LynReqCtx *rc, const LynAdminWho *w, LynHttpResponse *resp) {
    if (!lyn_admin_method(rc, resp, "POST")) return;
    if (!w->quick) { lyn_admin_fail(resp, 403, "Quick admin picker is only available on localhost in development"); return; }
    char wrong[160] = "", *id = lyn_body_text(lyn_body(rc->req), "id", wrong, sizeof(wrong));
    if (!*id) { free(id); lyn_admin_fail(resp, 422, *wrong ? wrong : "Specify an admin account id"); return; }
    char table[97];
    if (lyn_app_accounts(app, table) == LYN_ACCOUNTS_UNKNOWN) { free(id); lyn_admin_fail(resp, 503, UNREADABLE); return; }
    LynVal *all = lyn_accounts_with(app, NULL, (const char *const[]){id, NULL}, 50), *user = NULL;
    for (size_t i = 0; i < lyn_arr_len(all) && !user; i++) {
        LynVal *a = lyn_arr_get(all, i);
        char *aid = lyn_to_cstr_alloc(lyn_obj_get(a, "id")), mark[17];
        if (strcmp(aid, id) == 0 && admin_role(lyn_obj_get_str(a, "role", ""))) {
            lyn_free(lyn_account_row(app, lyn_obj_get(a, "id"), mark));
            if (lyn_req_login(rc, a)) {
                lyn_session_del(&rc->session, "_lyn_admin_mark");
                lyn_session_set(&rc->session, "_lyn_admin_pwm", lyn_str(mark));
                lyn_session_set(&rc->session, "_by", lyn_str("quick")); /* (see lyn_req_init) */
                user = account_of(a);
            }
        }
        free(aid);
    }
    lyn_free(all);
    free(id);
    if (!user) { lyn_admin_fail(resp, 403, "Admin account not found or does not have an admin role"); return; }
    LynVal *ok = ok_obj();
    lyn_obj_set(ok, "user", user);
    lyn_admin_reply(resp, 200, ok);
}

/* =========================================================================
 * What is in the console
 * ========================================================================= */

typedef struct {
    LynVal       *item;   /* what the page gets */
    const LynVal *meta;   /* of app->endpoints or app->functions */
} Item;
typedef struct { Item *v; size_t n; } Items;

static void items_free(Items *it) {
    for (size_t i = 0; i < it->n; i++) lyn_free(it->v[i].item);
    free(it->v);
}

/* "/users/{id}", "/users/:id" and "/users/[id]" are the same address; the page fills in {id} */
static char *path_with_braces(const char *path, LynVal *names) {
    LynBuf b;
    lynbuf_init(&b);
    lynbuf_puts(&b, "");
    for (const char *p = path; *p;) {
        size_t n = strcspn(p + 1, "/") + 1; /* "/segment" */
        const char *s = p + 1;
        size_t l = n - 1;
        const char *name = NULL;
        size_t nl = 0;
        if (l > 1 && s[0] == ':') { name = s + 1; nl = l - 1; }
        else if (l > 2 && ((s[0] == '{' && s[l - 1] == '}') || (s[0] == '[' && s[l - 1] == ']'))) { name = s + 1; nl = l - 2; }
        if (name) { lynbuf_appendf(&b, "/{%.*s}", (int)nl, name); lyn_arr_push(names, lyn_strn(name, nl)); }
        else lynbuf_append(&b, p, n);
        p += n;
    }
    return lynbuf_steal(&b);
}

static bool is_read(const char *type) { return has_word(type, "table|stats|log|detail|chart", true); }

/* The names of older apps for the nine types of the page */
static const char *type_of(const char *t) {
    static const char *const M[][2] = {{"kv", "detail"}, {"timeline", "log"}, {"cards", "custom"}, {"json", "custom"}, {"markdown", "custom"}, {"html", "custom"}, {NULL, NULL}};
    for (int i = 0; M[i][0]; i++) if (strcmp(M[i][0], t) == 0) return M[i][1];
    return t;
}

static const char *input_for(const char *name, const char *type) {
    if (strcmp(type, "bool") == 0) return "checkbox";
    if (strcmp(type, "int") == 0 || strcmp(type, "float") == 0) return "number";
    if (strcmp(type, "array") == 0) return "json";
    char low[96];
    size_t n = 0;
    for (; name[n] && n + 1 < sizeof(low); n++) low[n] = (char)tolower((unsigned char)name[n]);
    low[n] = '\0';
    if (has_word(low, "password|passwd|secret|token", false)) return "password";
    if (strstr(low, "email")) return "email";
    if (strcmp(low, "date") == 0 || (n > 5 && strcmp(low + n - 5, "_date") == 0)) return "date";
    if (strcmp(low, "url") == 0 || (n > 4 && strcmp(low + n - 4, "_url") == 0) || has_word(low, "website|endpoint|webhook", false)) return "url";
    if (has_word(low, "body|content|description|notes|bio|message|reason|sql|json|payload|markdown|html", false)) return "textarea";
    return "text";
}

/* ["a", "b"], {"a": "Label"} or [{"value": "a", "label": "Label"}] */
/* What a <select> holds is text, whatever the app wrote */
static LynVal *as_text(const LynVal *v) {
    char *s = v ? lyn_to_cstr_alloc(v) : NULL;
    LynVal *t = lyn_str(s ? s : "");
    free(s);
    return t;
}

static LynVal *options_of(const LynVal *v) {
    LynVal *out = lyn_arr();
    size_t n = !v ? 0 : v->type == LYN_ARR ? v->u.a.len : v->type == LYN_OBJ ? v->u.o.len : 0;
    for (size_t i = 0; i < n; i++) {
        const LynVal *x = v->type == LYN_ARR ? lyn_arr_get(v, i) : v->u.o.entries[i].val;
        LynVal *o = lyn_obj();
        if (v->type == LYN_OBJ) {
            lyn_obj_set_str(o, "value", v->u.o.entries[i].key);
            lyn_obj_set(o, "label", as_text(x));
        } else if (x->type == LYN_OBJ) {
            const LynVal *val = lyn_obj_get(x, "value"), *lab = lyn_obj_get(x, "label");
            lyn_obj_set(o, "value", as_text(val));
            lyn_obj_set(o, "label", as_text(lab ? lab : val));
        } else {
            lyn_obj_set(o, "value", as_text(x));
            lyn_obj_set(o, "label", as_text(x));
        }
        lyn_arr_push(out, o);
    }
    return out;
}

static LynVal *zero_of(const char *type) {
    return strcmp(type, "int") == 0 ? lyn_int(0) : strcmp(type, "float") == 0 ? lyn_double(0) : strcmp(type, "bool") == 0 ? lyn_bool(false)
         : strcmp(type, "array") == 0 ? lyn_null() : lyn_str("");
}

/* One field of the form. type: int float bool string any, or NULL (an endpoint: the field says it). */
static LynVal *param_of(const char *name, const char *type, const char *source, const LynVal *field, const char *item_type, const LynVal *takes) {
    char label[128], step[8] = "";
    const char *in = lyn_obj_get_str(field, "type", ""), *input, *vt = type ? (strcmp(type, "any") == 0 ? "array" : type) : NULL;
    const LynVal *opts = lyn_obj_get(field, "options"), *v;
    if (!vt) {
        const LynVal *st = lyn_obj_get(field, "step");
        vt = strcmp(in, "checkbox") == 0 ? "bool" : strcmp(in, "json") == 0 ? "array" : strcmp(in, "number") != 0 ? "string"
           : !st || st->type == LYN_INT ? "int" : "float";
    }
    if (*in) input = in;
    else if (opts) input = "select";
    else input = input_for(name, vt);
    if (strcmp(vt, "int") == 0) snprintf(step, sizeof(step), "1");
    else if (strcmp(vt, "float") == 0) snprintf(step, sizeof(step), "any");
    lyn_admin_label(name, label, sizeof(label));

    if (!(v = lyn_obj_get(field, "default"))) v = lyn_obj_get(takes, "default"); /* int days = 30 */
    bool nullable = lyn_obj_get_bool(takes, "nullable", false), own = nullable || lyn_obj_get_bool(takes, "optional", false);
    bool has_default = v && v->type != LYN_NULL, path = strcmp(source, "path") == 0, file = strcmp(input, "file") == 0;
    bool required = lyn_obj_has(field, "required") ? lyn_obj_get_bool(field, "required", false)
                  : path || (!has_default && !own && strcmp(vt, "bool") != 0 && !is_read(item_type) && strcmp(source, "query") != 0);
    LynVal *p = lyn_obj();
    lyn_obj_set_str(p, "name", name);
    lyn_obj_set_str(p, "label", lyn_obj_get_str(field, "label", label));
    lyn_obj_set_str(p, "valueType", vt);
    lyn_obj_set_str(p, "input", input);
    lyn_obj_set_str(p, "source", file ? "file" : source);
    lyn_obj_set_bool(p, "required", required);
    lyn_obj_set_bool(p, "nullable", nullable);
    lyn_obj_set(p, "default", has_default ? lyn_clone(v) : required || file || own ? lyn_null() : zero_of(vt));
    lyn_obj_set_str(p, "placeholder", lyn_obj_get_str(field, "placeholder", ""));
    lyn_obj_set_str(p, "help", lyn_obj_get_str(field, "help", ""));
    lyn_obj_set(p, "options", options_of(opts));
    static const char *const LIM[] = {"min", "max", NULL};
    for (int i = 0; LIM[i]; i++) lyn_obj_set(p, LIM[i], (v = lyn_obj_get(field, LIM[i])) ? lyn_clone(v) : lyn_null());
    lyn_obj_set(p, "step", (v = lyn_obj_get(field, "step")) ? lyn_clone(v) : text_or_null(step));
    lyn_obj_set_int(p, "rows", lyn_obj_get_int(field, "rows", 3));
    return p;
}

/* What @Admin leaves out, from the name, the method and the parameters */
static void infer(LynVal *a, const char *fn, const char *method, const char *path, bool has_params) {
    char low[160], word[128];
    const char *s = short_name(fn);
    size_t n = 0;
    for (; s[n] && n + 1 < sizeof(low); n++) low[n] = (char)tolower((unsigned char)s[n]);
    low[n] = '\0';
    if (!*lyn_obj_get_str(a, "group", "")) {
        const char *g = NULL;
        size_t gl = 0;
        if (path) { /* the first part of the address that isn't api, admin or a placeholder */
            for (const char *p = path; *p && !g;) {
                size_t l = strcspn(p + 1, "/");
                bool skip = !l || strchr("{:[", p[1]) || (l == 3 && lyn_strncasecmp(p + 1, "api", 3) == 0) || (l == 5 && lyn_strncasecmp(p + 1, "admin", 5) == 0);
                if (!skip) { g = p + 1; gl = l; }
                p += l + 1;
            }
        } else if (s > fn) { /* the last word of the namespace */
            const char *e = s - 1, *b = e;
            while (b > fn && b[-1] != '.') b--;
            static const char *const SKIP[] = {"ui", "api", "actions", "admin", "app", "components", "pages", NULL};
            bool skip = false;
            for (int i = 0; SKIP[i]; i++) skip = skip || ((size_t)(e - b) == strlen(SKIP[i]) && lyn_strncasecmp(b, SKIP[i], (size_t)(e - b)) == 0);
            if (!skip) { g = b; gl = (size_t)(e - b); }
        }
        char raw[128];
        snprintf(raw, sizeof(raw), "%.*s", (int)(gl < 127 ? gl : 127), g ? g : "General");
        lyn_admin_label(raw, word, sizeof(word));
        lyn_obj_set_str(a, "group", *word ? word : "General");
    }
    bool get = method && strcmp(method, "GET") == 0, del = method && strcmp(method, "DELETE") == 0;
    if (!*lyn_obj_get_str(a, "type", "")) {
        const char *t = has_word(low, "import_|csv_import|bulk_import", true) ? "import"
            : has_word(low, "stats|metrics|kpi|summary|overview|counts", false) ? "stats"
            : has_word(low, "audit|log|logs|activity|activities|events|feed|history", false) ? "log"
            : has_word(low, "chart|breakdown|series|trend|distribution", false) ? "chart"
            : has_word(low, "health|status|info|config|detail|inspect|get_|show_", false) ? "detail"
            : get || has_word(low, "list_|all_|search_|find_|browse_|fetch_", true) ? "table"
            : del || has_word(low, "delete_|remove_|purge_|prune_|clear_|reset_|flush_|run_|trigger_|dispatch_|revoke_|suspend_|ban_", true) ? "action"
            : has_params ? "form" : "action";
        lyn_obj_set_str(a, "type", t);
    }
    if (!lyn_obj_has(a, "danger") && (del || has_word(low, "delete|remove|purge|prune|flush|revoke|reset|drop|destroy|ban|suspend", false))) {
        char msg[200];
        lyn_admin_label(s, word, sizeof(word));
        snprintf(msg, sizeof(msg), "Are you sure you want to run %s?", word);
        lyn_obj_set_bool(a, "danger", true);
        if (!lyn_obj_has(a, "confirm")) lyn_obj_set_str(a, "confirm", msg);
    }
}

/* Looks like it is for administrators, although it has no @Admin */
static bool by_convention(const char *fn, const char *path, const LynVal *anns) {
    char low[600];
    if (path) {
        size_t n = 0;
        for (; path[n] && n + 1 < sizeof(low); n++) low[n] = (char)tolower((unsigned char)path[n]);
        low[n] = '\0';
        if (strcmp(low, "/admin") == 0 || strcmp(low, "/api/admin") == 0 || strstr(low, "/admin/")) return true;
    }
    if (lyn_strncasecmp(short_name(fn), "admin_", 6) == 0) return true;
    size_t n = 0;
    for (; fn[n] && n + 1 < sizeof(low); n++) low[n] = (char)tolower((unsigned char)fn[n]);
    low[n] = '\0';
    if (strstr(low, ".admin.") || strncmp(low, "admin.", 6) == 0) return true;
    static const char *const WHO[] = {"Auth", "Permission", NULL};
    for (int w = 0; WHO[w]; w++) {
        const LynVal *args = lyn_obj_get(lyn_obj_get(anns, WHO[w]), "_args");
        for (size_t i = 0; i < lyn_arr_len(args); i++) {
            const char *a = lyn_as_str(lyn_arr_get(args, i), "");
            for (; *a; a++) if (lyn_strncasecmp(a, "admin", 5) == 0) return true;
        }
    }
    return false;
}

/* What it asks for: ability= of @Admin, else the roles of @Auth ("a|b") or the permission of @Permission */
static LynVal *ability_of(const LynVal *a, const LynVal *anns) {
    const char *own = lyn_obj_get_str(a, "ability", "");
    if (*own) return lyn_str(own);
    const LynVal *roles = lyn_obj_get(lyn_obj_get(anns, "Auth"), "_args"), *perm = lyn_obj_get(lyn_obj_get(anns, "Permission"), "_args");
    if (lyn_arr_len(roles)) {
        LynBuf b;
        lynbuf_init(&b);
        for (size_t i = 0; i < lyn_arr_len(roles); i++) lynbuf_appendf(&b, "%s%s", i ? "|" : "", lyn_as_str(lyn_arr_get(roles, i), ""));
        LynVal *v = lyn_strn(b.data, b.len);
        lynbuf_free(&b);
        return v;
    }
    return lyn_arr_len(perm) ? lyn_clone(lyn_arr_get(perm, 0)) : lyn_null();
}

static LynVal *columns_of(const char *text) {
    LynVal *out = lyn_arr();
    for (const char *p = text; *p;) {
        size_t n = strcspn(p, ",");
        char *raw = lyn_strndup(p, n), *c = lyn_trim_alloc(raw);
        if (*c) lyn_arr_push(out, lyn_str(c));
        free(c); free(raw);
        p += p[n] ? n + 1 : n;
    }
    return out;
}

static void add_item(Items *items, LynApp *app, const char *kind, const char *fn, const LynVal *meta, const char *discovery) {
    const LynVal *anns = lyn_obj_get(meta, "annotations"), *given = lyn_obj_get(anns, "Admin");
    if (lyn_obj_get_bool(given, "hidden", false)) return;
    const char *method = strcmp(kind, "endpoint") == 0 ? lyn_obj_get_str(meta, "method", "GET") : NULL;
    LynVal *ph = lyn_arr(), *a = given ? lyn_clone(given) : lyn_obj(), *params = lyn_arr();
    char *path = method ? path_with_braces(lyn_obj_get_str(meta, "path", "/"), ph) : NULL;
    const LynVal *takes = lyn_obj_get(meta, "params"), *fields = lyn_obj_get(given, "fields");
    /* names of older apps */
    if (!lyn_obj_has(a, "title") && lyn_obj_has(a, "label")) lyn_obj_set_str(a, "title", lyn_obj_get_str(a, "label", ""));
    if (!lyn_obj_has(a, "type")) lyn_obj_set_str(a, "type", lyn_obj_get_str(a, "renderer", lyn_obj_get_str(a, "kind", "")));
    if (given && !*lyn_obj_get_str(a, "type", "") && !method) lyn_obj_set_str(a, "type", "table"); /* as @Admin always did */
    if (given && !*lyn_obj_get_str(a, "group", "")) lyn_obj_set_str(a, "group", "General");
    if (given && !lyn_obj_has(a, "danger")) lyn_obj_set_bool(a, "danger", false);
    infer(a, fn, method, path, lyn_arr_len(takes) || lyn_arr_len(ph) || (fields && fields->u.o.len));
    const char *type = type_of(lyn_obj_get_str(a, "type", "action"));

    for (size_t i = 0; i < lyn_arr_len(ph); i++) {
        const char *name = lyn_as_str(lyn_arr_get(ph, i), "");
        lyn_arr_push(params, param_of(name, NULL, "path", lyn_obj_get(fields, name), type, NULL));
    }
    for (size_t i = 0; i < lyn_arr_len(takes); i++) {
        const LynVal *t = lyn_arr_get(takes, i);
        const char *name = lyn_obj_get_str(t, "name", "");
        lyn_arr_push(params, param_of(name, lyn_obj_get_str(t, "type", "string"), "arg", lyn_obj_get(fields, name), type, t));
    }
    if (method || lyn_obj_get_bool(meta, "takesAll", false)) { /* no parameters to look at here: the fields say what it reads */
        const char *src = !method ? "arg" : strcmp(method, "GET") == 0 || strcmp(method, "DELETE") == 0 ? "query" : "body";
        for (size_t i = 0; fields && i < fields->u.o.len; i++) {
            const char *name = fields->u.o.entries[i].key;
            bool there = false;
            for (size_t k = 0; k < lyn_arr_len(ph); k++) there = there || strcmp(lyn_as_str(lyn_arr_get(ph, k), ""), name) == 0;
            if (!there) lyn_arr_push(params, param_of(name, NULL, src, fields->u.o.entries[i].val, type, NULL));
        }
    }
    bool upload = false, must = false;
    for (size_t i = 0; i < lyn_arr_len(params); i++) {
        const LynVal *p = lyn_arr_get(params, i), *d = lyn_obj_get(p, "default");
        upload = upload || strcmp(lyn_obj_get_str(p, "input", ""), "file") == 0;
        must = must || (lyn_obj_get_bool(p, "required", false) && (d->type == LYN_NULL || (d->type == LYN_STR && !d->u.s.len)));
    }

    char id[900], title[160], src[4300] = "";
    if (method) snprintf(id, sizeof(id), "endpoint:%s:%s", method, path);
    else snprintf(id, sizeof(id), "%s:%s", kind, fn);
    lyn_admin_label(short_name(fn), title, sizeof(title));
    snprintf(src, sizeof(src), "%s:%d", lyn_paths_rel(app->paths, lyn_obj_get_str(meta, "file", "")), (int)lyn_obj_get_int(meta, "line", 1));
    const char *own_title = lyn_obj_get_str(a, "title", ""), *label = lyn_obj_get_str(a, "submitLabel", "");
    if (!*label) label = strcmp(type, "table") == 0 || strcmp(type, "log") == 0 ? "Load" : is_read(type) ? "Fetch" : strcmp(type, "form") == 0 ? "Submit"
                       : strcmp(type, "action") == 0 ? "Run Action" : strcmp(type, "import") == 0 ? "Import CSV" : "Execute";

    LynVal *it = lyn_obj(), *go = lyn_obj_get(a, "groupOrder");
    lyn_obj_set_str(it, "id", id);
    lyn_obj_set_str(it, "kind", kind);
    lyn_obj_set_str(it, "group", lyn_obj_get_str(a, "group", "General"));
    lyn_obj_set_str(it, "groupSlug", ""); /* known when all tabs are: name_tabs() */
    lyn_obj_set(it, "groupOrder", go ? lyn_clone(go) : lyn_null());
    lyn_obj_set_str(it, "type", type);
    lyn_obj_set_str(it, "title", *own_title ? own_title : title);
    lyn_obj_set_str(it, "description", lyn_obj_get_str(a, "description", lyn_obj_get_str(meta, "doc", "")));
    lyn_obj_set_str(it, "icon", lyn_obj_get_str(a, "icon", ""));
    lyn_obj_set_int(it, "order", lyn_obj_get_int(a, "order", 100));
    lyn_obj_set(it, "ability", ability_of(a, anns));
    lyn_obj_set_str(it, "method", method ? method : "POST");
    lyn_obj_set(it, "path", path ? lyn_str(path) : lyn_null());
    /* what the browser calls it (@Rpc gives another name) */
    lyn_obj_set_str(it, "fn", strcmp(kind, "rpc") == 0 ? lyn_obj_get_str(meta, "wire", fn) : fn);
    lyn_obj_set(it, "placeholders", ph);
    lyn_obj_set_bool(it, "hasUpload", upload);
    lyn_obj_set(it, "params", params);
    lyn_obj_set(it, "columns", columns_of(lyn_obj_get_str(a, "columns", "")));
    lyn_obj_set(it, "attributes", lyn_describe_annotations(anns));
    lyn_obj_set_str(it, "source", src);
    lyn_obj_set(it, "confirm", text_or_null(lyn_obj_get_str(a, "confirm", "")));
    lyn_obj_set_bool(it, "danger", lyn_obj_get_bool(a, "danger", false));
    lyn_obj_set_bool(it, "autoLoad", lyn_obj_has(a, "autoLoad") ? lyn_obj_get_bool(a, "autoLoad", false) : is_read(type) && !must);
    lyn_obj_set_str(it, "submitLabel", label);
    lyn_obj_set_str(it, "discovery", discovery);
    lyn_free(a);
    free(path);
    items->v = (Item *)realloc(items->v, (items->n + 1) * sizeof(Item));
    items->v[items->n++] = (Item){.item = it, .meta = meta};
}

static int by_order(const void *x, const void *y) {
    const LynVal *a = ((const Item *)x)->item, *b = ((const Item *)y)->item;
    int64_t oa = lyn_obj_get_int(a, "order", 100), ob = lyn_obj_get_int(b, "order", 100);
    if (oa != ob) return oa < ob ? -1 : 1;
    int c = lyn_strcasecmp(lyn_obj_get_str(a, "title", ""), lyn_obj_get_str(b, "title", ""));
    return c ? c : strcmp(lyn_obj_get_str(a, "id", ""), lyn_obj_get_str(b, "id", ""));
}

static Items discover(LynApp *app) {
    Items items = {NULL, 0};
    const LynVal *cfg = lyn_obj_get(app->config, "admin");
    bool guess = lyn_obj_get_bool(cfg, "autoDiscover", true), all = lyn_obj_get_bool(cfg, "includeAll", false);
    for (size_t i = 0; i < lyn_arr_len(app->endpoints); i++) {
        const LynVal *e = lyn_arr_get(app->endpoints, i), *anns = lyn_obj_get(e, "annotations");
        const char *fn = lyn_obj_get_str(e, "fn", "");
        bool said = lyn_obj_has(anns, "Admin"), guessed = guess && by_convention(fn, lyn_obj_get_str(e, "path", ""), anns);
        if (said || all || guessed) add_item(&items, app, "endpoint", fn, e, said ? "attribute" : guessed ? "convention" : "all");
    }
    for (size_t i = 0; app->functions && i < app->functions->u.o.len; i++) {
        const char *fn = app->functions->u.o.entries[i].key;
        const LynVal *f = app->functions->u.o.entries[i].val, *anns = lyn_obj_get(f, "annotations");
        if (lyn_obj_has(anns, "Route")) continue;
        bool said = lyn_obj_has(anns, "Admin"), browser = lyn_obj_get_bool(f, "browser", false);
        bool guessed = browser && guess && by_convention(fn, NULL, anns); /* a function no browser calls is never guessed */
        if (said || guessed || (browser && all)) add_item(&items, app, browser ? "rpc" : "admin_rpc", fn, f, said ? "attribute" : guessed ? "convention" : "all");
    }
    if (items.n > 1) qsort(items.v, items.n, sizeof(Item), by_order);
    return items;
}

/* May who is here use it? The function's own guards are asked again when it runs. */
static bool may_use(LynApp *app, LynReqCtx *rc, const LynAdminWho *w, const Item *it) {
    const char *ability = lyn_obj_get_str(it->item, "ability", "");
    if (!*ability) return true;
    if (!w->account) return true; /* LYN_ADMIN_PASSWORD, the token, or this computer while developing: no account to ask about */
    const LynVal *anns = lyn_obj_get(it->meta, "annotations"), *own = lyn_obj_get(anns, "Admin");
    const char *role = lyn_obj_get_str(w->account, "role", ""), *said = lyn_obj_get_str(own, "ability", "");
    if (*said && strcmp(said, role) != 0 && !account_can(app, w->account, said)) return false;
    const LynVal *roles = lyn_obj_get(lyn_obj_get(anns, "Auth"), "_args"), *perm = lyn_obj_get(lyn_obj_get(anns, "Permission"), "_args");
    bool ok = lyn_arr_len(roles) == 0;
    for (size_t i = 0; i < lyn_arr_len(roles); i++) ok = ok || (*role && strcmp(lyn_as_str(lyn_arr_get(roles, i), ""), role) == 0);
    if (ok && lyn_arr_len(perm)) ok = account_can(app, w->account, lyn_as_str(lyn_arr_get(perm, 0), ""));
    (void)rc;
    return ok;
}

/* =========================================================================
 * GET api/schema
 * ========================================================================= */

static int group_order(const void *x, const void *y) {
    const LynVal *a = *(LynVal *const *)x, *b = *(LynVal *const *)y;
    int64_t oa = lyn_obj_get_int(a, "order", 100), ob = lyn_obj_get_int(b, "order", 100);
    if (oa != ob) return oa < ob ? -1 : 1;
    return lyn_strcasecmp(lyn_obj_get_str(a, "name", ""), lyn_obj_get_str(b, "name", ""));
}

/* The addresses of the tabs. No two are the same, and none is one of the console's own: "R&D" and "R D", or two names without
 * a Latin letter, would come to the same one. */
static void name_tabs(LynVal *groups, LynVal *items) {
    LynVal *taken = lyn_obj(), *slug_of = lyn_obj();
    static const char *const OWN[] = {"overview", "rbac", "docs", NULL};
    for (int i = 0; OWN[i]; i++) lyn_obj_set_bool(taken, OWN[i], true);
    for (size_t i = 0; i < lyn_arr_len(groups); i++) {
        LynVal *g = lyn_arr_get(groups, i);
        char base[128], slug[160];
        lyn_admin_slug(lyn_obj_get_str(g, "name", ""), base, sizeof(base));
        snprintf(slug, sizeof(slug), "%s", base);
        for (int n = 2; lyn_obj_has(taken, slug); n++) snprintf(slug, sizeof(slug), "%s-%d", base, n);
        lyn_obj_set_bool(taken, slug, true);
        lyn_obj_set_str(g, "slug", slug);
        lyn_obj_set_str(slug_of, lyn_obj_get_str(g, "_key", ""), slug);
        lyn_obj_del(g, "_key");
    }
    for (size_t i = 0; i < lyn_arr_len(items); i++) {
        char *key = lyn_admin_group_key(lyn_obj_get_str(lyn_arr_get(items, i), "group", ""));
        lyn_obj_set_str(lyn_arr_get(items, i), "groupSlug", lyn_obj_get_str(slug_of, key, ""));
        free(key);
    }
    lyn_free(taken);
    lyn_free(slug_of);
}

static void api_schema(LynApp *app, LynReqCtx *rc, const LynAdminWho *w, LynHttpResponse *resp) {
    char title[200], table[97];
    Items items = discover(app);
    LynVal *list = lyn_arr(), *by_type = lyn_obj(), *tabs = lyn_obj(), *groups = lyn_arr();
    int64_t kinds[3] = {0, 0, 0};
    for (size_t i = 0; i < items.n; i++) {
        const Item *x = &items.v[i];
        if (!may_use(app, rc, w, x)) continue;
        const char *type = lyn_obj_get_str(x->item, "type", ""), *kind = lyn_obj_get_str(x->item, "kind", "");
        char *key = lyn_admin_group_key(lyn_obj_get_str(x->item, "group", "General"));
        const LynVal *go = lyn_obj_get(x->item, "groupOrder");
        kinds[strcmp(kind, "endpoint") == 0 ? 0 : strcmp(kind, "rpc") == 0 ? 1 : 2]++;
        lyn_obj_set_int(by_type, type, lyn_obj_get_int(by_type, type, 0) + 1);
        int64_t order = lyn_obj_get_int(x->item, "order", 100);
        LynVal *g = lyn_obj_get(tabs, key);
        if (!g) {
            const LynVal *said = lyn_obj_get(app->admin_groups, key);
            g = lyn_obj();
            lyn_obj_set_str(g, "name", lyn_obj_get_str(said, "name", lyn_obj_get_str(x->item, "group", "General")));
            lyn_obj_set_str(g, "slug", "");
            lyn_obj_set_str(g, "_key", key);
            lyn_obj_set_str(g, "icon", lyn_obj_get_str(said, "icon", ""));
            if (said) lyn_obj_set_int(g, "order", lyn_obj_get_int(said, "order", 100));
            lyn_obj_set_str(g, "description", lyn_obj_get_str(said, "description", ""));
            lyn_obj_set_int(g, "count", 0);
            lyn_obj_set(g, "types", lyn_obj());
            lyn_obj_set(tabs, key, g);
        }
        free(key);
        if (go->type == LYN_INT) { const LynVal *was = lyn_obj_get(g, "_go"); if (!was || was->u.i > go->u.i) lyn_obj_set_int(g, "_go", go->u.i); }
        if (!lyn_obj_has(g, "_io") || lyn_obj_get_int(g, "_io", 0) > order) lyn_obj_set_int(g, "_io", order);
        lyn_obj_set_int(g, "count", lyn_obj_get_int(g, "count", 0) + 1);
        LynVal *t = lyn_obj_get(g, "types");
        lyn_obj_set_int(t, type, lyn_obj_get_int(t, type, 0) + 1);
        lyn_arr_push(list, lyn_clone(x->item));
    }
    items_free(&items);
    for (size_t i = 0; i < tabs->u.o.len; i++) { /* admin_group() first, then the lowest groupOrder, then the lowest order */
        LynVal *g = lyn_clone(tabs->u.o.entries[i].val);
        if (!lyn_obj_has(g, "order")) lyn_obj_set_int(g, "order", lyn_obj_get_int(g, "_go", lyn_obj_get_int(g, "_io", 100)));
        lyn_obj_del(g, "_go");
        lyn_obj_del(g, "_io");
        lyn_arr_push(groups, g);
    }
    lyn_free(tabs);
    if (lyn_arr_len(groups) > 1) qsort(groups->u.a.items, groups->u.a.len, sizeof(LynVal *), group_order);
    name_tabs(groups, list);
    console_title(app, title, sizeof(title));

    LynVal *out = ok_obj(), *counts = lyn_obj();
    lyn_obj_set_str(out, "title", title);
    lyn_obj_set_str(out, "prefix", "/_lyn/admin");
    lyn_obj_set(out, "framework", lyn_port_framework(app->paths->ext));
    lyn_obj_set(out, "features", lyn_port_admin_features());
    lyn_obj_set(out, "text", lyn_port_admin_text());
    lyn_obj_set_str(out, "rpcPath", "/_lyn/rpc");
    lyn_obj_set(out, "studioUrl", w->dev ? lyn_str("/_lyn/studio") : lyn_null());
    lyn_obj_set_str(out, "mode", w->guarded ? "guarded" : "dev-loopback");
    lyn_obj_set_bool(out, "loggedIn", w->user != NULL);
    lyn_obj_set_bool(out, "loginAvailable", env_credentials(app) || lyn_app_accounts_table(app, table));
    lyn_obj_set(out, "user", w->user ? lyn_clone(w->user) : lyn_null());
    lyn_obj_set(out, "rbacSummary", lyn_admin_rbac_summary(app));
    lyn_obj_set_int(counts, "total", (int64_t)lyn_arr_len(list));
    lyn_obj_set_int(counts, "groups", (int64_t)lyn_arr_len(groups));
    lyn_obj_set_int(counts, "endpoints", kinds[0]);
    lyn_obj_set_int(counts, "rpcs", kinds[1]);
    lyn_obj_set_int(counts, "adminRpcs", kinds[2]);
    lyn_obj_set(counts, "byType", by_type);
    lyn_obj_set(out, "counts", counts);
    lyn_obj_set(out, "groups", groups);
    lyn_obj_set(out, "items", list);
    lyn_admin_reply(resp, 200, out);
}

/* =========================================================================
 * POST api/invoke
 * ========================================================================= */

static void field_error(LynVal *errors, const char *name, const char *msg) {
    LynVal *l = lyn_arr();
    lyn_arr_push(l, lyn_str(msg));
    lyn_obj_set(errors, name, l);
}

/* The value a function gets for one field: what came, the default, or an error */
static LynVal *value_of(const LynVal *p, const LynVal *v, LynVal *errors) {
    const char *name = lyn_obj_get_str(p, "name", ""), *t = lyn_obj_get_str(p, "valueType", "string");
    const LynVal *d = lyn_obj_get(p, "default");
    char msg[200];
    if (!v || v->type == LYN_NULL || (v->type == LYN_STR && !v->u.s.len && (strcmp(t, "string") != 0 || lyn_obj_get_bool(p, "required", false)))) {
        if (d && d->type != LYN_NULL) return lyn_clone(d);
        if (lyn_obj_get_bool(p, "nullable", false)) return lyn_null();
        if (!lyn_obj_get_bool(p, "required", false)) return zero_of(t);
        snprintf(msg, sizeof(msg), "%s is required.", lyn_obj_get_str(p, "label", name));
        field_error(errors, name, msg);
        return lyn_null();
    }
    bool ok = strcmp(t, "int") == 0 ? v->type == LYN_INT : strcmp(t, "float") == 0 ? v->type == LYN_INT || v->type == LYN_DOUBLE
            : strcmp(t, "bool") == 0 ? v->type == LYN_BOOL : strcmp(t, "string") == 0 ? v->type == LYN_STR : true;
    if (ok) return lyn_clone(v);
    snprintf(msg, sizeof(msg), "%s has to be %s.", lyn_obj_get_str(p, "label", name),
             strcmp(t, "int") == 0 ? "a whole number" : strcmp(t, "float") == 0 ? "a number" : strcmp(t, "bool") == 0 ? "true or false" : "text");
    field_error(errors, name, msg);
    return lyn_null();
}

/* Runs an endpoint as if its address had been asked for with these values */
static LynVal *run_endpoint(LynReqCtx *rc, const LynVal *item, const LynVal *meta, const LynVal *args, int *status, char *err, size_t cap) {
    /* In a request of its own: others hold on to texts of the real one (its path, for the profiler) */
    LynVal *real = rc->req, *req = lyn_clone(real), *query = lyn_obj(), *body = lyn_obj(), *in_path = lyn_obj();
    const LynVal *params = lyn_obj_get(item, "params");
    for (size_t i = 0; i < args->u.o.len; i++) {
        const char *k = args->u.o.entries[i].key, *src = "";
        const LynVal *v = args->u.o.entries[i].val;
        for (size_t j = 0; j < lyn_arr_len(params); j++)
            if (strcmp(lyn_obj_get_str(lyn_arr_get(params, j), "name", ""), k) == 0) src = lyn_obj_get_str(lyn_arr_get(params, j), "source", "");
        if (strcmp(src, "body") == 0) { lyn_obj_set(body, k, lyn_clone(v)); continue; }
        char *text = v->type == LYN_NULL ? lyn_strdup("") : lyn_to_cstr_alloc(v); /* an address holds text */
        lyn_obj_set_str(strcmp(src, "path") == 0 ? in_path : query, k, text);
        free(text);
    }
    lyn_obj_set(req, "query", query);
    lyn_obj_set(req, "body", body);
    lyn_obj_set(req, "params", in_path);
    lyn_obj_set_str(req, "method", lyn_obj_get_str(item, "method", "GET"));
    lyn_obj_set_str(req, "path", lyn_obj_get_str(item, "path", "/"));
    rc->req = req;
    LynVal *res = lyn_eval_endpoint(rc, meta, status, err, cap), *own = res ? lyn_clone(res) : NULL;
    lyn_free(res);
    if (own) { /* a file, another status or a redirect */
        *status = rc->page.status ? rc->page.status : 200;
        if (rc->page.is_raw) {
            lyn_free(own);
            own = rc->page.raw_body ? lyn_json_parse(rc->page.raw_body, NULL, 0) : NULL;
            if (!own) own = lyn_strn(rc->page.raw_body ? rc->page.raw_body : "", rc->page.raw_body_len);
        } else if (rc->page.redirect_url) { lyn_free(own); own = lyn_obj(); lyn_obj_set_str(own, "redirect", rc->page.redirect_url); }
        lyn_db_drop_secrets(own);
    }
    /* (what the endpoint said about its page isn't about ours) */
    lyn_page_free(&rc->page);
    lyn_page_init(&rc->page);
    rc->req = real;
    lyn_free(req);
    return own;
}

static void api_invoke(LynApp *app, LynReqCtx *rc, const LynAdminWho *w, LynHttpResponse *resp) {
    if (!lyn_admin_method(rc, resp, "POST")) return;
    const LynVal *body = lyn_body(rc->req), *given = lyn_obj_get(body, "args");
    char wrong[160] = "", *id = lyn_body_text(body, "id", wrong, sizeof(wrong));
    if (!*wrong && given && given->type != LYN_NULL && given->type != LYN_OBJ && !(given->type == LYN_ARR && !lyn_arr_len(given))) snprintf(wrong, sizeof(wrong), "\"args\" has to be an object, a value for each name");
    if (*wrong || !*id) { free(id); lyn_admin_fail(resp, *wrong ? 422 : 400, *wrong ? wrong : "Specify an admin item id"); return; }
    Items items = discover(app);
    const Item *it = NULL;
    for (size_t i = 0; i < items.n && !it; i++) if (strcmp(lyn_obj_get_str(items.v[i].item, "id", ""), id) == 0) it = &items.v[i];
    if (!it) {
        char msg[300];
        snprintf(msg, sizeof(msg), "Unknown admin action '%.200s'", id);
        lyn_admin_fail(resp, 404, msg);
        goto out;
    }
    if (!may_use(app, rc, w, it)) { lyn_admin_fail(resp, 403, "Forbidden"); goto out; }

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    const LynVal *sent = lyn_obj_get(body, "args"), *params = lyn_obj_get(it->item, "params"), *anns = lyn_obj_get(it->meta, "annotations");
    LynVal *args = lyn_obj(), *errors = lyn_obj(), *res = NULL;
    int status = 200;
    char err[512] = "";
    bool endpoint = strcmp(lyn_obj_get_str(it->item, "kind", ""), "endpoint") == 0;
    /* the guards of the function itself: who is here is an administrator of the console, not of everything in the app */
    if (!endpoint && anns && (status = lyn_guard(rc, anns, lyn_obj_get_str(it->item, "fn", ""), err, sizeof(err)))) goto done;
    status = 200;
    for (size_t i = 0; i < lyn_arr_len(params); i++) {
        const LynVal *p = lyn_arr_get(params, i);
        const char *name = lyn_obj_get_str(p, "name", "");
        const LynVal *takes = lyn_obj_get(it->meta, "params"), *v = lyn_obj_get(sent, name), *d = lyn_obj_get(p, "default");
        bool empty = !v || v->type == LYN_NULL || (v->type == LYN_STR && !v->u.s.len), own = false;
        for (size_t k = 0; empty && !lyn_obj_get_bool(p, "required", false) && d->type == LYN_NULL && k < lyn_arr_len(takes); k++)
            own = own || (strcmp(lyn_obj_get_str(lyn_arr_get(takes, k), "name", ""), name) == 0 && lyn_obj_get_bool(lyn_arr_get(takes, k), "optional", false));
        if (!own) lyn_obj_set(args, name, value_of(p, v, errors)); /* else the function says itself what it is */
    }
    if (errors->u.o.len) {
        status = 422;
        snprintf(err, sizeof(err), "%s", lyn_as_str(lyn_arr_get(errors->u.o.entries[0].val, 0), "The values are not valid"));
        goto done;
    }
    if (endpoint) res = run_endpoint(rc, it->item, it->meta, args, &status, err, sizeof(err));
    else {
        if (lyn_obj_get_bool(it->meta, "takesAll", false) && sent && sent->type == LYN_OBJ) /* fields or not, it gets them all */
            for (size_t i = 0; i < sent->u.o.len; i++) if (!lyn_obj_has(args, sent->u.o.entries[i].key)) lyn_obj_set(args, sent->u.o.entries[i].key, lyn_clone(sent->u.o.entries[i].val));
        res = lyn_call_function(rc, lyn_obj_get_str(it->meta, "name", ""), args, LYN_CALL_ADMIN, &status, err, sizeof(err));
        if (res) status = 200;
    }
    if (!res && rc->err_fields && status == 422) { lyn_free(errors); errors = lyn_clone(rc->err_fields); }

done:;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    LynVal *out = lyn_obj();
    if (!res && status < 400) status = 500;
    lyn_obj_set_bool(out, "ok", res && status < 400);
    lyn_obj_set_int(out, "status", status);
    if (res && status >= 400) { /* Page_status(422) and an answer: {"error": ...}, or lyn_validate's errors by field */
        const LynVal *by = lyn_obj_get(res, "errors");
        bool fields = res->type == LYN_OBJ && res->u.o.len > 0;
        for (size_t i = 0; fields && i < res->u.o.len; i++) fields = res->u.o.entries[i].val->type == LYN_ARR;
        if (!by && fields) by = res;
        if (!*err) snprintf(err, sizeof(err), "%s", lyn_obj_get_str(res, "error", lyn_as_str(res, "")));
        if (by && by->type == LYN_OBJ) {
            lyn_free(errors);
            errors = lyn_clone(by);
            if (!*err && errors->u.o.len) snprintf(err, sizeof(err), "%s", lyn_as_str(lyn_arr_get(errors->u.o.entries[0].val, 0), ""));
        }
        if (!*err) snprintf(err, sizeof(err), "The endpoint answered %d", status);
        lyn_free(res);
        res = NULL;
    }
    if (res) lyn_obj_set(out, "result", res);
    else {
        char *m = lyn_mask_message(&app->env, *err ? err : "The function failed");
        lyn_obj_set_str(out, "error", m);
        free(m);
        if (errors->u.o.len) lyn_obj_set(out, "errors", lyn_clone(errors));
    }
    lyn_obj_set_double(out, "durationMs", (double)(int64_t)(ms * 100 + 0.5) / 100);
    if (status == 429) {
        char wait[16];
        snprintf(wait, sizeof(wait), "%d", rc->retry_after > 0 ? rc->retry_after : 1);
        lyn_obj_set_str(resp->headers, "Retry-After", wait);
    }
    lyn_free(args);
    lyn_free(errors);
    lyn_admin_reply(resp, status >= 400 ? status : 200, out);
out:
    free(id);
    items_free(&items);
}

/* =========================================================================
 * /_lyn/admin
 * ========================================================================= */

static const char *const NO_BACKEND = "In production the Admin Console opens for the app's administrators (a users table, or \"auth\" in lyn.json) "
                                      "or with LYN_ADMIN_PASSWORD_HASH, and this app has neither.";

static void route(LynApp *app, LynReqCtx *rc, LynAdminWho *w, LynHttpResponse *resp) {
    const char *path = lyn_obj_get_str(rc->req, "path", ""), *method = lyn_obj_get_str(rc->req, "method", "GET");
    bool prod = lyn_env_is_prod(&app->env), token = good_token(app, rc);
    char table[97];
    path += strlen("/_lyn/admin");
    if (strcmp(path, "/") == 0) path = "";
    w->guarded = token || prod || env_credentials(app);

    /* 1. Host, against DNS rebinding; 2. while developing this computer only, not through a proxy or from another site */
    if (!host_ok(app, rc, token, resp)) return;
    const char *why = "";
    char no[480];
    w->dev = !prod && lyn_http_is_this_computer_as(app, "LYN_ADMIN_HOSTS", rc->req, &why);
    if (!w->guarded) {
        if (!w->dev) {
            snprintf(no, sizeof(no), "Lyn Admin is restricted to localhost while developing, until LYN_ADMIN_PASSWORD is set: %s", why);
            lyn_admin_fail(resp, 403, no);
            return;
        }
        if (lyn_http_is_cross_site(rc->req)) {
            lyn_admin_fail(resp, 403, "Lyn dev tools do not answer requests from other sites. Open the URL directly.");
            return;
        }
    }
    w->quick = !w->guarded && lyn_http_quick_sign_in(app, rc->req);

    /* 3. and 4. signing in needs no session */
    if (strcmp(path, "/login") == 0) {
        if (lyn_admin_method(rc, resp, "GET, HEAD")) serve_page(app, rc, w, resp, 200, "admin-login.html", NULL);
        return;
    }
    bool in = strcmp(path, "/api/login") == 0, off = strcmp(path, "/api/logout") == 0, quick = strcmp(path, "/api/dev-login") == 0;
    if (in || off || quick) {
        if (!admin_call(rc, resp)) return;
        if (in) api_login(app, rc, resp);
        else if (off) api_logout(rc, resp);
        else api_dev_login(app, rc, w, resp);
        return;
    }

    /* 5. who */
    int there = env_credentials(app) ? LYN_ACCOUNTS_THERE : lyn_app_accounts(app, table);
    bool api = strncmp(path, "/api/", 5) == 0, backend = there == LYN_ACCOUNTS_THERE;
    LynVal *account = app_account(app, rc);
    w->user = env_session(app, rc);
    if (!w->user && account && is_administrator(app, account)) { w->user = account; w->account = account; account = NULL; }
    if (!w->user && token) {
        w->user = lyn_obj();
        lyn_obj_set_str(w->user, "id", "token");
        lyn_obj_set_str(w->user, "name", "LYN_ADMIN_TOKEN");
        lyn_obj_set(w->user, "email", lyn_null());
        lyn_obj_set_str(w->user, "role", "admin");
    }
    bool member = account != NULL;
    lyn_free(account);
    if (!w->user && there == LYN_ACCOUNTS_UNKNOWN) { /* only LYN_ADMIN_TOKEN needs none of them */
        if (api) lyn_admin_fail(resp, 503, UNREADABLE);
        else serve_page(app, rc, w, resp, 403, "admin-forbidden.html", UNREADABLE);
        return;
    }
    if (!w->user && (backend || prod)) {
        if (api) lyn_admin_fail(resp, member || !backend ? 403 : 401, member || !backend ? "Forbidden" : "Unauthenticated");
        else if (strcmp(method, "GET") != 0 && strcmp(method, "HEAD") != 0) lyn_admin_method(rc, resp, "GET, HEAD");
        else if (!backend) serve_page(app, rc, w, resp, 403, "admin-forbidden.html", NO_BACKEND);
        else if (member) serve_page(app, rc, w, resp, 403, "admin-forbidden.html", "The account you are signed in with is no administrator's.");
        else serve_page(app, rc, w, resp, 200, "admin-login.html", NULL);
        return;
    }
    w->unlimited = !w->account || admin_role(lyn_obj_get_str(w->account, "role", "")) || account_can(app, w->account, "*");

    /* 6. the console */
    if (!*path) {
        if (lyn_admin_method(rc, resp, "GET, HEAD")) serve_page(app, rc, w, resp, 200, "admin.html", NULL);
        return;
    }
    if (!api) { lyn_http_resp_set_body(resp, 404, "text/plain; charset=utf-8", "Not Found", 9); return; }
    if (!admin_call(rc, resp)) return;
    const char *action = path + 5;
    if (strcmp(action, "schema") == 0) { if (lyn_admin_method(rc, resp, "GET")) api_schema(app, rc, w, resp); }
    else if (strcmp(action, "invoke") == 0) api_invoke(app, rc, w, resp);
    else if (strcmp(action, "docs") == 0) {
        if (!lyn_admin_method(rc, resp, "GET")) return;
        LynVal *d = lyn_port_admin_docs();
        lyn_obj_set_bool(d, "ok", true);
        lyn_admin_reply(resp, 200, d);
    } else if (strcmp(action, "rbac") == 0 || strncmp(action, "rbac/", 5) == 0) {
        if (!w->unlimited && !account_can(app, w->account, "admin.rbac"))
            lyn_admin_fail(resp, 403, "Access Control is for administrators and accounts with the 'admin.rbac' permission.");
        else lyn_admin_rbac(app, rc, w, action, resp);
    } else lyn_admin_fail(resp, 404, "Unknown admin API endpoint");
}

bool lyn_admin_handle(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    LynAdminWho w = {0};
    sec_headers(resp);
    if (app) route(app, rc, &w, resp);
    else lyn_admin_fail(resp, 404, "Not Found");
    lyn_free(w.user); /* (w.account is the same) */
    return true;
}
