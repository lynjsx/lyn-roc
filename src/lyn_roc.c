#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "lyn_roc.h"
#include "lyn_core.h"
#include "lyn_crypto.h"
#include "lyn_draw.h"
#include "lyn_http.h"
#include "lyn_runtime.h"

#include <dlfcn.h>
#include <setjmp.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ================= Memory of the app =================
 * Roc counts its references, so it frees what it no longer needs. What a call leaves behind (after a crash, or a
 * value the host was given) goes when the call is over. */

typedef struct Piece { struct Piece *prev, *next; size_t size; void *base; } Piece;
static Piece  g_all = {&g_all, &g_all, 0, NULL};
static size_t g_used, g_left;
static const size_t MOST = (size_t)512 * 1024 * 1024;   /* one call; more is a mistake, and it ends that call */

typedef struct { uint8_t *bytes; size_t cap, len; } RocStr;
typedef RocStr (*Dispatch)(RocStr kind, RocStr name, RocStr args, RocStr extra);
struct LynRoc { void *dl; Dispatch call; };

static jmp_buf g_out;
static bool    g_in;
static _Atomic long g_began; /* when the present call began, 0 between calls */
static pthread_t g_who;      /* the thread of the last call */
static char    g_why[2000];
enum { OUT_CRASH = 1, OUT_END };

static void leave(int how) {
    if (g_in) longjmp(g_out, how);
    fprintf(stderr, "[lyn] the app stopped outside of a call: %s\n", g_why);
    abort();
}
static void say_why(const char *what, const uint8_t *s, size_t n) {
    snprintf(g_why, sizeof(g_why), "%s%.*s", what, (int)(n < 1800 ? n : 1800), (const char *)s);
}

static void *r_alloc(size_t size, size_t align) {
    if (align < sizeof(void *)) align = sizeof(void *);
    if (size > MOST || g_used + size > MOST) { snprintf(g_why, sizeof(g_why), "this needs more than %zu MB of memory", MOST >> 20); leave(OUT_CRASH); }
    size_t head = (sizeof(Piece) + align - 1) / align * align;
    if (head % align) head += align;
    void *base = NULL;
    size_t al = align < 16 ? 16 : align;
    if (posix_memalign(&base, al, head + size)) { snprintf(g_why, sizeof(g_why), "out of memory"); leave(OUT_CRASH); }
    char *p = (char *)base + head;
    Piece *x = (Piece *)(void *)(p - sizeof(Piece));
    x->size = size; x->base = base;
    x->next = g_all.next; x->prev = &g_all;
    g_all.next->prev = x; g_all.next = x;
    g_used += size;
    return p;
}
static void drop(Piece *x) {
    x->prev->next = x->next; x->next->prev = x->prev;
    g_used -= x->size;
    free(x->base);
}
static void r_dealloc(void *p, size_t align) { (void)align; if (p) drop((Piece *)(void *)((char *)p - sizeof(Piece))); }
static void *r_realloc(void *p, size_t size, size_t align) {
    if (!p) return r_alloc(size, align);
    size_t old = ((Piece *)(void *)((char *)p - sizeof(Piece)))->size;
    void *q = r_alloc(size, align);
    memcpy(q, p, old < size ? old : size);
    r_dealloc(p, align);
    return q;
}
static void drop_all(void) {
    g_left = 0;
    while (g_all.next != &g_all) { drop(g_all.next); g_left++; }
}
static void r_dbg(const uint8_t *s, size_t n) { fprintf(stderr, "[dbg] %.*s\n", (int)n, (const char *)s); }
static void r_failed(const uint8_t *s, size_t n) { say_why("an expect failed: ", s, n); leave(OUT_CRASH); }
static void r_crashed(const uint8_t *s, size_t n) { say_why("", s, n); leave(OUT_CRASH); }

/* ================= Texts of Roc ================= */

static RocStr give(const char *s, size_t n) {
    RocStr r;
    memset(&r, 0, sizeof(r));
    if (n < sizeof(RocStr)) { /* small texts stand in the value itself */
        if (n) memcpy(&r, s, n);
        ((uint8_t *)&r)[sizeof(RocStr) - 1] = (uint8_t)(0x80 | n);
        return r;
    }
    /* before the bytes stands how many hold them: one */
    size_t *mem = (size_t *)r_alloc(n + 8, 8);
    *mem = 1;
    r.bytes = (uint8_t *)(mem + 1);
    memcpy(r.bytes, s, n);
    r.cap = n << 1;
    r.len = n;
    return r;
}
static const char *text_of(const RocStr *s, size_t *n) {
    uint8_t last = ((const uint8_t *)s)[sizeof(RocStr) - 1];
    if (last & 0x80) { *n = last & 0x7f; return (const char *)s; }
    *n = s->len;
    return (const char *)s->bytes;
}

/* ================= One component while it is drawn ================= */

typedef struct Frame {
    struct Frame *up;
    LynReqCtx  *rc;
    const char *name;
    LynVal     *state, *props, *live;
    size_t      root;
    bool        has_root, marked;
} Frame;
static Frame *g_frame;

static LynVal *A(const LynVal *a, size_t i) { return lyn_arr_get(a, i); }
static const char *S(const LynVal *a, size_t i) { return lyn_as_str(lyn_arr_get(a, i), ""); }

static LynVal *add_state(const char *name, const LynVal *v) {
    LynVal *c = lyn_clone(v);
    lyn_db_drop_secrets(c);
    lyn_obj_set(g_frame->state, name, c);
    return lyn_obj_get(g_frame->state, name);
}

/* ================= What the app asks for ================= */

/* An app never gets the bytes of an upload: it names the file, and the server writes it into the storage */
static LynVal *without_bytes(const LynVal *files) {
    LynVal *l = lyn_p(files ? lyn_clone(files) : lyn_arr());
    for (size_t i = 0; i < lyn_arr_len(l); i++) {
        LynVal *f = lyn_arr_get(l, i);
        lyn_obj_del(f, "data");
        lyn_obj_set_str(f, "name", lyn_obj_get_str(f, "filename", ""));
        lyn_obj_set_str(f, "type", lyn_obj_get_str(f, "mime", ""));
    }
    return l;
}

static LynVal *req_map(void) {
    LynReqCtx *rc = lyn_cur_rc();
    LynVal *o = lyn_p(lyn_obj());
    static const char *const K[] = {"method", "path", "query", "params", "headers", "cookies", "body", "raw_body", "files", "ip", NULL};
    for (int i = 0; K[i]; i++) { const LynVal *v = rc && rc->req ? lyn_obj_get(rc->req, K[i]) : NULL; lyn_obj_set(o, K[i], v ? lyn_clone(strcmp(K[i], "files") == 0 ? without_bytes(v) : v) : lyn_null()); }
    return o;
}

static LynVal *known_only(const LynVal *user) { /* a password hash is no part of who somebody is */
    if (!user) return NULL;
    LynVal *u = lyn_p(lyn_clone(user));
    lyn_db_drop_secrets(u);
    return u;
}

static bool keep_upload(LynApp *app, const LynVal *req, const LynVal *file, const char *name) {
    const LynVal *files = lyn_obj_get(req, "files");
    for (size_t i = 0; i < lyn_arr_len(files); i++) {
        const LynVal *f = lyn_arr_get(files, i), *d = lyn_obj_get(f, "data");
        if (strcmp(lyn_obj_get_str(f, "field", ""), lyn_obj_get_str(file, "field", "?")) != 0 || strcmp(lyn_obj_get_str(f, "filename", ""), lyn_obj_get_str(file, "filename", "?")) != 0) continue;
        (void)app;
        return d && d->type == LYN_STR && lyn_obj_get_bool(f, "safe", false) && storage_put(name, d->u.s.ptr, d->u.s.len);
    }
    return false;
}
static bool is_utf8(const char *s, size_t n) {
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)s[i];
        size_t k = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        if (!k || i + k > n) return false;
        for (size_t j = 1; j < k; j++) if (((unsigned char)s[i + j] & 0xC0) != 0x80) return false;
        unsigned char d = k > 1 ? (unsigned char)s[i + 1] : 0;
        if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F)) return false;
        i += k;
    }
    return true;
}

/* Only the app says what is markup. A value from outside (a request, the database, a cache) that has the field for
 * it is an ordinary map: the field goes. */
static LynVal *no_markup(LynVal *v) {
    if (!v) return v;
    if (v->type == LYN_ARR) for (size_t i = 0; i < v->u.a.len; i++) no_markup(v->u.a.items[i]);
    if (v->type == LYN_OBJ) {
        lyn_obj_del(v, "\1html");
        for (size_t i = 0; i < v->u.o.len; i++) no_markup(v->u.o.entries[i].val);
    }
    return v;
}

/* gives a value of the request (or NULL for null); *end: the call of the app is over */
static LynVal *answer(const char *op, const LynVal *a, bool *end) {
#define IS(x) (strcmp(op, x) == 0)
#define YES(b) lyn_p(lyn_bool(b))
#define TXT(s) lyn_p(lyn_str(s))
#define NUM(n) lyn_p(lyn_int(n))
    LynReqCtx *rc = lyn_cur_rc();
    LynApp *app = rc ? rc->app : NULL;
    if (!rc || !app) return NULL;
    if (!strncmp(op, "db.", 3)) {
        LynDb *db = app->db;
        if (!db) { lyn_throw(500, "This app has no database: set \"database\" in lyn.json"); return NULL; }
        const char *sql = S(a, 0);
        const LynVal *params = A(a, 1);
        LynVal *r = NULL;
        db->last_err[0] = '\0';
        if (IS("db.query")) r = lyn_p(lyn_db_query(db, sql, params));
        else if (IS("db.one")) r = lyn_p(lyn_db_query_one(db, sql, params));
        else if (IS("db.exec")) r = NUM(lyn_db_exec(db, sql, params));
        else if (IS("db.insert")) { int64_t n = lyn_db_exec(db, sql, params); r = NUM(n < 0 ? 0 : lyn_db_last_insert_id(db)); }
        else if (IS("db.begin")) { if (!lyn_db_begin(db)) { lyn_throw(500, "A transaction can't start in a transaction"); return NULL; } }
        else if (IS("db.commit")) lyn_db_commit(db);
        else if (IS("db.rollback")) lyn_db_rollback(db);
        else if (IS("db.try")) { /* the app looks at the error itself */
            int64_t n = lyn_db_exec(db, sql, params);
            r = lyn_p(lyn_obj());
            if (n < 0 || db->last_err[0]) lyn_obj_set_str(r, "error", db->last_err[0] ? db->last_err : "The database refused this"); else lyn_obj_set_int(r, "n", n);
            db->last_err[0] = '\0';
        }
        if (db->last_err[0]) {
            char msg[400];
            snprintf(msg, sizeof(msg), "%s, in: %.150s", db->last_err, sql);
            lyn_throw(500, msg);
            return NULL;
        }
        return r;
    }
    if (IS("state")) {
        if (!g_frame) { lyn_throw(500, "State.use! belongs into a component"); return NULL; }
        return add_state(S(a, 0), A(a, 1));
    }
    if (IS("context")) {
        if (!g_frame) { lyn_throw(500, "State.context! belongs into a component"); return NULL; }
        LynVal *v = lyn_ctx_get(&rc->ctx, S(a, 1));
        if (!v) {
            LynVal *c = lyn_clone(A(a, 2));
            lyn_db_drop_secrets(c);
            lyn_ctx_set(&rc->ctx, S(a, 1), c, LYN_CTX_SAFE);
            v = c;
        }
        return add_state(S(a, 0), v);
    }
    if (IS("live")) {
        if (!g_frame) { lyn_throw(500, "State.live! belongs into a component"); return NULL; }
        LynVal *m = lyn_obj();
        lyn_obj_set_str(m, "channel", S(a, 1));
        lyn_obj_set_int(m, "cursor", rc->live_from); /* from before the values were read: nothing in between is missed */
        if (*S(a, 3)) { /* the name in the app becomes the name for the browser */
            const char *wire = NULL;
            for (size_t i = 0; app->rpc && i < app->rpc->u.o.len; i++) if (strcmp(lyn_as_str(app->rpc->u.o.entries[i].val, ""), S(a, 3)) == 0) wire = app->rpc->u.o.entries[i].key;
            lyn_obj_set_str(m, "rpc", wire ? wire : S(a, 3));
            lyn_obj_set(m, "args", lyn_arr());
        }
        lyn_obj_set(g_frame->live, S(a, 0), m);
        return add_state(S(a, 0), A(a, 2));
    }
    if (IS("auth.user")) return known_only(rc->user);
    if (IS("auth.login")) { if (!lyn_req_login(rc, A(a, 0))) lyn_throw(500, "Auth.login! needs a map with an id"); return NULL; }
    if (IS("auth.logout")) { lyn_req_logout(rc); return NULL; }
    if (IS("auth.end_sessions")) { auth_end_sessions(S(a, 0)); return NULL; }
    if (IS("auth.is_allowed")) return YES(lyn_req_can(rc, S(a, 0)));
    if (IS("auth.require_perm")) { if (!lyn_req_can(rc, S(a, 0))) lyn_throw(rc->user ? 403 : 401, rc->user ? "You may not do this" : "Sign in first"); return NULL; }
    if (IS("auth.grant")) {
        const LynVal *l = A(a, 1);
        if (!app->perms->code) { lyn_throw(500, "Auth.grant! belongs into a function with # @Init: it says what the roles of the app may do"); return NULL; }
        for (size_t i = 0; i < lyn_arr_len(l); i++) lyn_perms_grant_by_code(app->perms, S(a, 0), S(l, i));
        return NULL;
    }
    if (IS("auth.hash")) return TXT(auth_hash(S(a, 0)));
    if (IS("auth.verify")) return YES(auth_verify(S(a, 0), lyn_as_str(A(a, 1), "")));
    if (IS("auth.is_dev")) return YES(is_dev());
    if (IS("session.get")) return session_get(S(a, 0));
    if (IS("session.set")) { session_set(S(a, 0), A(a, 1)); return NULL; }
    if (IS("session.del")) { session_del(S(a, 0)); return NULL; }
    if (IS("jwt.sign")) { char *t = lyn_token_sign(lyn_env_app_key(&app->env), "app", "app", A(a, 0), (int)lyn_as_int(A(a, 1), 3600)); LynVal *v = TXT(t); free(t); return v; }
    if (IS("jwt.verify")) { char why[200]; return lyn_p(lyn_token_verify(lyn_env_app_key(&app->env), S(a, 0), "app", "app", why, sizeof(why))); }
    if (IS("http.req")) return req_map();
    if (IS("http.param")) return TXT(req_param(S(a, 0)));
    if (IS("http.query")) return TXT(req_query(S(a, 0)));
    if (IS("http.header")) return TXT(req_header(S(a, 0)));
    if (IS("http.body")) return req_body();
    if (IS("http.files")) return without_bytes(rc->req ? lyn_obj_get(rc->req, "files") : NULL);
    if (IS("http.cookie")) { /* as encodeURIComponent wrote it in the browser */
        const char *v = rc->req ? lyn_obj_get_str(lyn_obj_get(rc->req, "cookies"), S(a, 0), "") : "";
        char *t = lyn_path_decode(v, strlen(v));
        LynVal *o = is_utf8(t, strlen(t)) ? TXT(t) : TXT("");
        free(t);
        return o;
    }
    if (IS("http.set_header")) { if (!lyn_page_set_header(&rc->page, S(a, 0), S(a, 1))) lyn_throw(500, "This header can't be set"); return NULL; }
    if (IS("http.status")) { int64_t n = lyn_as_int(A(a, 0), 200); if (n < 200 || n > 599) lyn_throw(500, "A status is a number from 200 to 599"); else rc->page.status = (int)n; return NULL; }
    if (IS("http.redirect") || IS("http.redirect_away")) {
        if (!lyn_page_redirect(&rc->page, S(a, 0), 302, IS("http.redirect_away"))) lyn_throw(500, IS("http.redirect") ? "Http.redirect! goes to pages of this site only (\"/...\")" : "This isn't an address to go to");
        *end = true;
        return NULL;
    }
    if (IS("http.respond")) {
        const LynVal *t = A(a, 2);
        int64_t n = lyn_as_int(A(a, 0), 200);
        const char *kind = S(a, 1);
        bool ok = n >= 200 && n <= 599 && strchr(kind, '/');
        for (const char *p = kind; *p; p++) if ((unsigned char)*p < 32) ok = false;
        if (!ok) { lyn_throw(500, "Http.respond! takes a status, a type like \"text/csv\" and a text"); return NULL; }
        Page_raw((int)n, kind, t && t->type == LYN_STR ? t->u.s.ptr : "", t && t->type == LYN_STR ? t->u.s.len : 0);
        *end = true;
        return NULL;
    }
    if (IS("http.csv")) { Page_csv(S(a, 0), A(a, 1)); *end = true; return NULL; }
    if (IS("page.title")) { Page_title(lyn_as_str(a, "")); return NULL; }
    if (IS("page.stylesheet")) { Page_stylesheet(lyn_as_str(a, "")); return NULL; }
    if (IS("page.meta")) {
        LynBuf b; lynbuf_init(&b);
        lynbuf_puts(&b, "<meta name=\"");
        lyn_html_escape_into(S(a, 0), strlen(S(a, 0)), &b);
        lynbuf_puts(&b, "\" content=\"");
        lyn_html_escape_into(S(a, 1), strlen(S(a, 1)), &b);
        lynbuf_puts(&b, "\" />");
        Page_head(b.data);
        lynbuf_free(&b);
        return NULL;
    }
    if (IS("throw")) {
        int64_t n = lyn_as_int(A(a, 0), 500);
        lyn_throw(n >= 400 && n <= 599 ? (int)n : 500, S(a, 1));
        return NULL;
    }
    if (IS("invalid")) { lyn_throw_invalid(A(a, 0)); return NULL; }
    if (IS("admin.group")) { admin_group(S(a, 0), S(a, 1), (int)lyn_as_int(A(a, 2), 100), S(a, 3)); return NULL; }
    if (IS("log")) { char *t = lyn_json_stringify(a); fprintf(stderr, "[app] %s\n", t); free(t); return NULL; } /* as JSON: a line stays a line */
    if (IS("live.allow")) { live_allow(S(a, 0), S(a, 1)); return NULL; }
    if (IS("live.publish")) { LynVal *v = lyn_p(lyn_clone(A(a, 1))); lyn_db_drop_secrets(v); live_emit(S(a, 0), v); return NULL; }
    if (IS("cache.get")) return cache_get(S(a, 0));
    if (IS("cache.set")) { int64_t n = lyn_as_int(A(a, 2), 60); cache_set(S(a, 0), A(a, 1), n < 0 ? 0 : n > 31536000 ? 31536000 : (int)n); return NULL; }
    if (IS("cache.del")) { cache_del(S(a, 0)); return NULL; }
    if (IS("queue.push")) {
        if (!lyn_obj_has(app->jobs, S(a, 0))) { lyn_throw(500, "There is no function with this # @Job"); return NULL; }
        return NUM(queue_push(S(a, 0), A(a, 1), 0, lyn_arr_len(a) > 2 ? S(a, 2) : NULL));
    }
    if (IS("queue.get")) return queue_get(lyn_as_int(A(a, 0), 0));
    if (IS("queue.progress")) {
        if (rc->job_id) queue_progress(rc->job_id, rc->job_lease, (int)lyn_as_int(A(a, 0), 0), S(a, 1));
        return NULL;
    }
    if (IS("mail.send")) return YES(mail_send(S(a, 0), S(a, 1), S(a, 2)));
    if (strncmp(op, "storage.", 8) == 0) { const LynVal *p = A(a, 0); if (!p || p->type != LYN_STR || memchr(p->u.s.ptr, 0, p->u.s.len)) return IS("storage.get") ? NULL : IS("storage.url") ? TXT("") : YES(false); }
    if (IS("storage.put")) { const LynVal *t = A(a, 1); return YES(t && t->type == LYN_STR && storage_put(S(a, 0), t->u.s.ptr, t->u.s.len)); }
    if (IS("storage.put_upload")) return YES(keep_upload(app, rc->req, A(a, 1), S(a, 0)));
    if (IS("storage.get")) { size_t n = 0; char *t = storage_get(S(a, 0), &n); return t && is_utf8(t, n) ? lyn_p(lyn_strn(t, n)) : NULL; }
    if (IS("storage.del")) return YES(storage_del(S(a, 0)));
    if (IS("storage.url")) return TXT(storage_url(S(a, 0), (int)lyn_as_int(A(a, 1), 300)));
    if (IS("crypto.sha256")) { const LynVal *t = A(a, 0); char h[65]; lyn_sha256_hex((const uint8_t *)S(a, 0), t && t->type == LYN_STR ? t->u.s.len : 0, h); return TXT(h); }
    if (IS("crypto.hmac")) { char h[65]; const LynVal *t = A(a, 1); lyn_hmac_sha256_hex((const uint8_t *)S(a, 0), strlen(S(a, 0)), (const uint8_t *)S(a, 1), t && t->type == LYN_STR ? t->u.s.len : 0, h); return TXT(h); }
    if (IS("crypto.random")) { int64_t n = lyn_as_int(A(a, 0), 16); char *t = lyn_random_hex(n < 1 ? 1 : n > 1024 ? 1024 : (size_t)n); LynVal *v = TXT(t); free(t); return v; }
    if (IS("crypto.same")) return YES(lyn_ct_equal(S(a, 0), strlen(S(a, 0)), S(a, 1), strlen(S(a, 1))));
    if (IS("env.get")) return TXT(lyn_env_get(&app->env, S(a, 0), S(a, 1)));
    if (IS("time.now")) return NUM((int64_t)time(NULL));
    if (IS("time.today")) return TXT(date_today());
    if (IS("time.add_days")) { int64_t n = lyn_as_int(A(a, 1), 0); return TXT(n > 4000000 || n < -4000000 ? "" : date_add(S(a, 0), (int)n)); }
    snprintf(g_why, sizeof(g_why), "the server knows no \"%s\"", op);
    lyn_throw(500, g_why);
    return NULL;
#undef IS
}

/* Where the statement stands that runs: "ui/pages/index.lynroc:7" */
static char g_at[256];
static void name_place(LynReqCtx *rc) {
    char *line = strrchr(g_at, ':');
    if (!line) return;
    snprintf(rc->err_at, sizeof(rc->err_at), "%.*s", (int)(line - g_at), g_at);
    rc->err_file = rc->err_at;
    rc->err_line = atoi(line + 1);
}

static RocStr r_call(RocStr name, RocStr args) {
    size_t n, m;
    const char *t = text_of(&name, &n), *j = text_of(&args, &m);
    if (n == 2 && memcmp(t, "at", 2) == 0) { /* before every statement of the app: only noted */
        snprintf(g_at, sizeof(g_at), "%.*s", (int)(m < sizeof(g_at) ? m : sizeof(g_at) - 1), j);
        return give("null", 4);
    }
    char op[40];
    snprintf(op, sizeof(op), "%.*s", (int)(n < 39 ? n : 39), t);
    char *text = lyn_pstr(lyn_strndup(j, m));
    LynVal *a = lyn_p(lyn_json_parse(text, NULL, 0));
    bool end = false;
    LynReqCtx *rc = lyn_cur_rc();
    if (rc) rc->err_status = 0;
    const LynVal *v = answer(op, a, &end);
    if (end || (rc && rc->err_status)) leave(OUT_END);
    if (!v) return give("null", 4);
    bool own = !strcmp(op, "state") || !strcmp(op, "context") || !strcmp(op, "live");
    char *out = lyn_pstr(lyn_json_stringify(own || (v->type != LYN_OBJ && v->type != LYN_ARR) ? v : no_markup(lyn_p(lyn_clone(v)))));
    return give(out, strlen(out));
}

/* ================= Loading and calling ================= */

typedef struct {
    void *(*alloc)(size_t, size_t);
    void  (*dealloc)(void *, size_t);
    void *(*realloc)(void *, size_t, size_t);
    void  (*dbg)(const uint8_t *, size_t);
    void  (*failed)(const uint8_t *, size_t);
    void  (*crashed)(const uint8_t *, size_t);
    RocStr (*call)(RocStr, RocStr);
} Bridge; /* the same in src/lyn_bridge.c */

LynRoc *lyn_roc_open(const char *lib, char *err, size_t cap) {
    void *dl = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
    if (!dl) { const char *w = dlerror(); snprintf(err, cap, "%s", w ? w : "the compiled app can't be loaded"); return NULL; }
    void (*set)(const Bridge *);
    LynRoc r = {.dl = dl};
    *(void **)&set = dlsym(dl, "lyn_bridge_set");
    *(void **)&r.call = dlsym(dl, "roc_dispatch");
    if (!set || !r.call) { snprintf(err, cap, "%s isn't an app of Lyn Roc", lib); dlclose(dl); return NULL; }
    Bridge b = {r_alloc, r_dealloc, r_realloc, r_dbg, r_failed, r_crashed, r_call};
    set(&b);
    LynRoc *o = (LynRoc *)malloc(sizeof(*o));
    if (!o) abort();
    *o = r;
    return o;
}
void lyn_roc_close(LynRoc *r) { if (r) { dlclose(r->dl); free(r); } }

long lyn_roc_busy(void) {
    long t = atomic_load(&g_began);
    return t ? (long)time(NULL) - t : 0;
}

pthread_t lyn_roc_who(void) { return g_who; }

/* The answer belongs to the caller; NULL when the call ended without one */
static char *call(LynReqCtx *rc, const char *kind, const char *name, const char *args, const char *extra, size_t *len) {
    LynRoc *r = rc && rc->app ? rc->app->roc : NULL;
    if (!r) { if (rc) { rc->err_status = 500; snprintf(rc->err_msg, sizeof(rc->err_msg), "The app isn't there"); } return NULL; }
    if (g_in) { rc->err_status = 500; return NULL; } /* can't happen: the app never waits for itself */
    LynReqCtx *prev = lyn_cur_rc();
    lyn_set_cur_rc(rc);
    char *volatile out = NULL;
    g_why[0] = g_at[0] = '\0';
    g_who = pthread_self();
    atomic_store(&g_began, (long)time(NULL));
    int how = setjmp(g_out);
    if (how == 0) {
        g_in = true;
        RocStr a = r->call(give(kind, strlen(kind)), give(name, strlen(name)), give(args, strlen(args)), give(extra, strlen(extra)));
        size_t n;
        const char *t = text_of(&a, &n);
        if (len) *len = n;
        out = lyn_strndup(t, n);
    } else if (how == OUT_CRASH) {
        rc->err_status = 500;
        snprintf(rc->err_msg, sizeof(rc->err_msg), "%s: %s", name, g_why);
    }
    if (how != 0 && rc->err_status >= 500) name_place(rc);
    g_in = false;
    atomic_store(&g_began, 0);
    drop_all();
    lyn_set_cur_rc(prev);
    return out;
}

/* ================= The marks in markup =================
 * \1 kind name \3 ... \2 (platform/Lx.roc): A an attribute, K a value for the browser, X what stands in a <textarea>,
 * S a <select> with what is chosen, C a component with its properties and what stands in it, R the place for
 * attributes of the outer element, M something interactive. */

static size_t mark_end(const char *s, size_t i, size_t n) { /* behind the \2 of the mark at i */
    int d = 0;
    for (; i < n; i++) { if (s[i] == 1) d++; else if (s[i] == 2 && --d == 0) return i + 1; }
    return n;
}

static void finish(Frame *f, const char *s, size_t n, LynBuf *b, bool own);

/* Values from the app: markup in them is finished. In a value of an app markup is {"\1html": text}. */
static void finish_val(Frame *f, LynVal *v) {
    if (!v) return;
    if (v->type == LYN_ARR) { for (size_t i = 0; i < v->u.a.len; i++) finish_val(f, v->u.a.items[i]); return; }
    if (v->type != LYN_OBJ) return;
    if (v->u.o.len == 1 && strcmp(v->u.o.entries[0].key, "\1html") == 0) {
        LynVal *t = v->u.o.entries[0].val;
        if (!t || t->type != LYN_STR) return;
        LynBuf b; lynbuf_init(&b);
        lynbuf_puts(&b, "");
        finish(f, t->u.s.ptr, t->u.s.len, &b, false);
        lyn_obj_set(v, "\1html", lyn_strn(b.data, b.len));
        lynbuf_free(&b);
        return;
    }
    for (size_t i = 0; i < v->u.o.len; i++) finish_val(f, v->u.o.entries[i].val);
}

/* own: this is the markup of the component itself, not of something that stands in another component */
static void finish(Frame *f, const char *s, size_t n, LynBuf *b, bool own) {
    LynReqCtx *rc = lyn_cur_rc();
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (j < n && (unsigned char)(s[j] - 1) > 2) j++;
        lynbuf_append(b, s + i, j - i);
        if (j >= n) return;
        i = j;
        if (s[i] != 1) { i++; continue; }
        size_t e = mark_end(s, i, n), z = e > i ? e - 1 : e; /* z: at the \2 */
        char kind = i + 1 < z ? s[i + 1] : '\0';
        size_t a = i + 2, sep = a;
        while (sep < z && s[sep] != 3) sep++;
        char name[300];
        snprintf(name, sizeof(name), "%.*s", (int)(sep - a < 299 ? sep - a : 299), s + (a < z ? a : z));
        if (kind == 'R') { if (own && f && !f->has_root) { f->root = b->len; f->has_root = true; } }
        else if (kind == 'M') { if (f) f->marked = true; }
        else if (kind && sep < z) {
            size_t p = sep + 1, q = p;
            while (q < z && s[q] != 3 && s[q] != 1) q++;
            char *text = lyn_strndup(s + p, q - p);
            LynVal *v = lyn_p(lyn_json_parse(text, NULL, 0));
            free(text);
            if (kind == 'A') lyn_draw_attr(b, name, v);
            else if (kind == 'X') lyn_draw_textarea(b, v);
            else if (kind == 'K') {
                if (f && !lyn_obj_has(f->props, name)) {
                    finish_val(f, v);
                    LynVal *c = v ? lyn_clone(v) : lyn_null();
                    lyn_db_drop_secrets(c);
                    lyn_obj_set(f->props, name, c);
                }
            } else if (kind == 'S' || kind == 'C') {
                size_t from = q < z && s[q] == 3 ? q + 1 : z;
                if (kind == 'S') {
                    size_t at = b->len;
                    finish(f, s + from, z - from, b, own);
                    lyn_draw_select(b, at, v);
                } else {
                    LynBuf in; lynbuf_init(&in);
                    lynbuf_puts(&in, "");
                    finish(f, s + from, z - from, &in, false);
                    finish_val(f, v);
                    char *h = lyn_render_component(rc, name, v, in.data);
                    lynbuf_puts(b, h);
                    free(h);
                    lynbuf_free(&in);
                }
            }
        }
        i = e;
    }
}

/* The browser code of the component and what it needs, around the component */
static char *with_browser_part(Frame *f, LynBuf *b) {
    LynReqCtx *rc = f->rc;
    LynVal *info = lyn_obj_get(rc->app->comp_js, f->name);
    if (!f->marked || !info) return lynbuf_steal(b);
    rc->needs_lyn = true;
    if (lyn_obj_get_bool(info, "needs_blocks", false))  rc->needs_blocks = true;
    if (lyn_obj_get_bool(info, "needs_context", false)) rc->needs_context = true;
    if (lyn_obj_get_bool(info, "needs_server", false))  rc->needs_server = true;
    if (lyn_obj_get_bool(info, "needs_live", false))    rc->needs_live = true;
    if (!lyn_obj_has(rc->used_comps, f->name)) lyn_obj_set_str(rc->used_comps, f->name, lyn_obj_get_str(info, "js", ""));
    LynVal *pay = lyn_obj();
    lyn_obj_set(pay, "state", f->state);
    lyn_obj_set(pay, "props", f->props);
    if (f->live->u.o.len) lyn_obj_set(pay, "live", f->live); else lyn_free(f->live);
    f->state = f->props = f->live = NULL;
    if (!*rc->island_pre) {
        static _Atomic unsigned pages;
        snprintf(rc->island_pre, sizeof(rc->island_pre), "c%x-", ++pages);
    }
    int id = ++rc->island_seq;
    LynBuf o, at;
    lynbuf_init(&o); lynbuf_init(&at);
    lynbuf_appendf(&at, " data-pe-id=\"%s%d\" data-pe-comp=\"%s\"", rc->island_pre, id, f->name);
    size_t root = f->has_root ? f->root : 0;
    if (!f->has_root) lynbuf_appendf(&o, "<div%s style=\"display:contents\">", at.data);
    else { lynbuf_append(&o, b->data, root); lynbuf_puts(&o, at.data); }
    lynbuf_append(&o, b->data + root, b->len - root);
    if (!f->has_root) lynbuf_puts(&o, "</div>");
    char *j = lyn_json_stringify_safe(pay);
    lynbuf_appendf(&o, "<script type=\"application/json\" data-pe-state=\"%s%d\">", rc->island_pre, id);
    lynbuf_puts(&o, j);
    lynbuf_puts(&o, "</script>");
    free(j);
    lyn_free(pay);
    lynbuf_free(&at);
    lynbuf_free(b);
    return lynbuf_steal(&o);
}

char *lyn_roc_comp(LynReqCtx *rc, const char *name, const LynVal *props, const char *children) {
    LynVal *p = props && props->type == LYN_OBJ ? lyn_clone(props) : lyn_obj();
    if (children && *children) { LynVal *c = lyn_obj(); lyn_obj_set_str(c, "\1html", children); lyn_obj_set(p, "children", c); }
    char *args = lyn_json_stringify(p);
    lyn_free(p);
    Frame f = {.up = g_frame, .rc = rc, .name = name, .state = lyn_obj(), .props = lyn_obj(), .live = lyn_obj()};
    g_frame = &f;
    size_t n = 0;
    char *t = call(rc, "comp", name, args, "", &n), *out = NULL;
    free(args);
    if (t) {
        LynBuf b; lynbuf_init(&b);
        lynbuf_puts(&b, "");
        finish(&f, t, n, &b, true);
        out = with_browser_part(&f, &b);
    }
    free(t);
    g_frame = f.up;
    lyn_free(f.state); lyn_free(f.props); lyn_free(f.live);
    return out;
}

static LynVal *value_of(LynReqCtx *rc, char *t) {
    if (!t) return NULL;
    LynVal *v = lyn_json_parse(t, NULL, 0);
    free(t);
    LynReqCtx *prev = lyn_cur_rc();
    lyn_set_cur_rc(rc);
    finish_val(NULL, v);
    lyn_set_cur_rc(prev);
    return v;
}

LynVal *lyn_roc_fn(LynReqCtx *rc, const char *name, const LynVal *args) {
    LynVal *clean = no_markup(args ? lyn_clone(args) : lyn_arr());
    char *a = lyn_json_stringify(clean);
    lyn_free(clean);
    char *t = call(rc, "fn", name, a, "", NULL);
    free(a);
    return value_of(rc, t);
}
LynVal *lyn_roc_endpoint(LynReqCtx *rc, const char *name) {
    LynReqCtx *prev = lyn_cur_rc();
    lyn_set_cur_rc(rc);
    char *a = lyn_pstr(lyn_json_stringify(no_markup(req_map())));
    lyn_set_cur_rc(prev);
    return value_of(rc, call(rc, "endpoint", name, a, "", NULL));
}
LynVal *lyn_roc_job(LynReqCtx *rc, const char *name, const LynVal *payload, int64_t id, const char *lease) {
    LynVal *clean = no_markup(payload ? lyn_clone(payload) : lyn_null());
    char *a = lyn_json_stringify(clean);
    lyn_free(clean);
    rc->job_id = id;
    rc->job_lease = lease;
    char *t = call(rc, "job", name, a, "", NULL);
    free(a);
    return value_of(rc, t);
}
void lyn_roc_init(LynReqCtx *rc, const char *name) { free(call(rc, "init", name, "[]", "", NULL)); }
