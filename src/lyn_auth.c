#define _POSIX_C_SOURCE 200809L
#include "lyn_auth.h"
#include "lyn_crypto.h"
#include "lyn_core.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* =========================================================================
 * LynEnv & H-05 APP_KEY Enforcement
 * ========================================================================= */

/* Nothing more, or a comment, is in p */
static bool ends_here(const char *p) {
    const char *q = p + strspn(p, " \t\r\v\f");
    return !*q || (*q == '#' && q > p);
}

/* What stands behind the = of a line: "it # is" # a comment -> it # is */
static char *dotenv_value(const char *raw) {
    char *v = lyn_trim_alloc(raw);
    if (*v == '"' || *v == '\'') { /* to its quote: the first one with nothing but a comment behind it */
        for (char *e = strchr(v + 1, *v); e; e = strchr(e + 1, *v)) {
            if (!ends_here(e + 1)) continue;
            *e = '\0';
            memmove(v, v + 1, (size_t)(e - v));
            return v;
        }
    }
    for (char *c = v; *c; c++) if (*c == '#' && isspace((unsigned char)(c > v ? c[-1] : *raw))) { *c = '\0'; break; }
    char *out = lyn_trim_alloc(v);
    free(v);
    return out;
}

/* False: the file is there and can't be read, or isn't text (as UTF-16 it would be a file without settings) */
static bool parse_dotenv(LynVal *vars, const char *path) {
    size_t len = 0;
    struct stat st;
    char *txt = lyn_read_file_alloc(path, &len);
    if (!txt) return lstat(path, &st) != 0 && (errno == ENOENT || errno == ENOTDIR);
    if (memchr(txt, 0, len)) { free(txt); return false; }
    char *line = strncmp(txt, "\xEF\xBB\xBF", 3) == 0 ? txt + 3 : txt;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p && *p != '#') {
            if (strncmp(p, "export ", 7) == 0) p += 7;
            char *eq = strchr(p, '=');
            if (eq && eq > p) {
                char *kraw = lyn_strndup(p, (size_t)(eq - p));
                char *k = lyn_trim_alloc(kraw);
                char *v = dotenv_value(eq + 1);
                lyn_obj_set_str(vars, k, v);
                free(kraw); free(k); free(v);
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(txt);
    return true;
}

/* LYN_ENV, or else APP_ENV; neither, or both empty: development, or production for an app that `build` made. A name that isn't one of these is a slip in
 * "production" more often than anything else, so it counts as production. */
static bool says_production(const LynEnv *e, bool built) {
    static const char *const DEVELOPMENT[] = {"development", "dev", "local", "test", "testing"}, *const PRODUCTION[] = {"production", "prod"};
    static bool said; /* once, not again in each worker */
    const char *from = "LYN_ENV", *set = lyn_env_get(e, from, "");
    if (!*set) set = lyn_env_get(e, from = "APP_ENV", "");
    if (!*set && built) return true;
    char *name = lyn_trim_alloc(set);
    bool dev = !*set, prod = false;
    for (size_t i = 0; i < sizeof DEVELOPMENT / sizeof *DEVELOPMENT; i++) dev = dev || lyn_strcasecmp(name, DEVELOPMENT[i]) == 0;
    for (size_t i = 0; i < sizeof PRODUCTION / sizeof *PRODUCTION; i++) prod = prod || lyn_strcasecmp(name, PRODUCTION[i]) == 0;
    if (!dev && !prod && !said) {
        said = true;
        fprintf(stderr, "%s is \"%.40s\", which is no name Lyn knows: the app runs as in production. For development write development, dev, local, test or testing\n", from, name);
    }
    free(name);
    return !dev;
}

void lyn_env_init(LynEnv *e, const char *project_dir) { lyn_env_init_in(e, project_dir, NULL); }

void lyn_env_init_in(LynEnv *e, const char *project_dir, const char *cache_dir) {
    memset(e, 0, sizeof(*e));
    e->vars = lyn_obj();
    bool built = false;
    if (project_dir && *project_dir) {
        char p[4200];
        snprintf(p, sizeof(p), "%s/app.json", project_dir);
        built = access(p, R_OK) == 0;
        snprintf(p, sizeof(p), "%s/.env", project_dir);
        e->unreadable = !parse_dotenv(e->vars, p);
    }
    e->is_prod = e->unreadable || says_production(e, built);
    const char *key = lyn_env_get(e, "APP_KEY", "");
    if (key && *key) {
        e->app_key = lyn_strdup(key);
    } else if (!e->is_prod) {
        /* Development without a key: a random one, kept in the project's cache folder so that a
         * restart doesn't sign everybody out. Only this account can read it. */
        char kp[4200] = "";
        if (project_dir && *project_dir) {
            if (cache_dir) snprintf(kp, sizeof(kp), "%s/dev-key", cache_dir);
            else snprintf(kp, sizeof(kp), "%s/.lyn-cache/dev-key", project_dir);
            char *k = lyn_read_file_alloc(kp, NULL);
            if (k && strlen(k) == 64) e->app_key = k; else free(k);
        }
        if (!e->app_key) {
            e->app_key = lyn_random_hex(32);
            if (kp[0]) lyn_write_file_atomic(kp, e->app_key, 64, 0600);
        }
    } else {
        e->app_key = lyn_strdup("");
    }
}

void lyn_env_free(LynEnv *e) {
    if (!e) return;
    lyn_free(e->vars);
    free(e->app_key);
    memset(e, 0, sizeof(*e));
}

const char *lyn_env_get(const LynEnv *e, const char *key, const char *fallback) {
    if (!key) return fallback;
    const char *ev = getenv(key);
    if (ev && *ev) return ev;
    if (e && e->vars && lyn_obj_has(e->vars, key)) {
        return lyn_obj_get_str(e->vars, key, fallback);
    }
    return fallback;
}

bool lyn_env_is_prod(const LynEnv *e) {
    return e ? e->is_prod : false;
}

bool lyn_env_validate_app_key(const LynEnv *e, char *err_buf, size_t err_cap) {
    if (!e) return false;
    if (e->unreadable) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, ".env is there and can't be read: is it text, and may this user read it? Without it the app would run with other settings");
        return false;
    }
    if (e->is_prod) {
        const char *k = lyn_env_get(e, "APP_KEY", "");
        if (!k || strlen(k) < 32) {
            if (err_buf && err_cap) {
                snprintf(err_buf, err_cap, "In production APP_KEY has to be set, in .env or the environment, to 32 characters or more. This makes one: openssl rand -hex 32");
            }
            return false;
        }
    }
    return true;
}

const char *lyn_env_app_key(const LynEnv *e) {
    return (e && e->app_key) ? e->app_key : "";
}

/* =========================================================================
 * LynSession
 *
 * The cookie holds a signed, random session id. What the session knows is in the table lyn_sessions
 * of the app's database, under a hash of that id: signing out deletes the row, so a copied cookie is
 * worth nothing afterwards, and a session ends by itself (SESSION_IDLE without a visit, SESSION_MAX
 * in any case). Without a store (lyn_session_use_store not called) the data itself is in the cookie,
 * signed and with an end date.
 * ========================================================================= */

#define SESSION_IDLE (12 * 3600)
#define SESSION_MAX  (7 * 24 * 3600)

static void ensure_session_meta(LynSession *s) {
    if (!lyn_obj_has(s->data, "_sid")) {
        char *sid = lyn_random_hex(32);
        lyn_obj_set_str(s->data, "_sid", sid);
        free(sid);
        s->dirty = true;
    }
    if (!lyn_obj_has(s->data, "_csrf")) {
        char *csrf = lyn_random_hex(24);
        lyn_obj_set_str(s->data, "_csrf", csrf);
        free(csrf);
        s->dirty = true;
    }
    if (!lyn_obj_has(s->data, "_born")) lyn_obj_set_int(s->data, "_born", (int64_t)time(NULL));
}

void lyn_session_init(LynSession *s, const char *cookie_name, const char *secret, bool secure) {
    memset(s, 0, sizeof(*s));
    s->cookie_name = lyn_strdup(cookie_name && *cookie_name ? cookie_name : "lyn_session");
    s->secret      = lyn_strdup(secret ? secret : "");
    s->secure      = secure;
    s->data        = lyn_obj(); /* its id comes when something is kept in it (lyn_session_cookie_header) */
}

void lyn_session_free(LynSession *s) {
    if (!s) return;
    free(s->cookie_name);
    free(s->secret);
    lyn_free(s->data);
    memset(s, 0, sizeof(*s));
}

bool lyn_session_ensure_schema(LynDb *db) {
    return lyn_db_exec_script(db,
        "CREATE TABLE IF NOT EXISTS lyn_sessions (id TEXT PRIMARY KEY, user_id TEXT NOT NULL DEFAULT '', "
        "data TEXT NOT NULL, born INTEGER NOT NULL, seen INTEGER NOT NULL);"
        "CREATE INDEX IF NOT EXISTS lyn_sessions_user ON lyn_sessions(user_id);");
}

void lyn_session_use_store(LynSession *s, LynDb *db) { s->store = db; }

static LynVal *params1(const char *a) { LynVal *p = lyn_arr(); lyn_arr_push(p, lyn_str(a)); return p; }

/* A database that leaks holds no usable session id */
static void store_key(const char *sid, char out[65]) { lyn_sha256_hex((const uint8_t *)sid, strlen(sid), out); }

/* The Admin Console's own sign-in (LYN_ADMIN_PASSWORD) needs no table, so it must not depend on one
 * either: while the database can't be written, those sessions, and only those, stay in memory. */
#define MEMORY_SESSIONS 32
static struct { char key[65]; char *data; int64_t born, seen; } memory[MEMORY_SESSIONS];

static void memory_delete(const char *key) {
    lyn_rt_lock();
    for (int i = 0; i < MEMORY_SESSIONS; i++)
        if (memory[i].data && !strcmp(memory[i].key, key)) { free(memory[i].data); memory[i].data = NULL; }
    lyn_rt_unlock();
}

static void memory_save(const LynSession *s, const char *key, const char *json, int64_t now) {
    memory_delete(key);
    if (!lyn_obj_has(s->data, "_lyn_admin_mark")) return;
    lyn_rt_lock();
    int at = 0;
    for (int i = 0; i < MEMORY_SESSIONS; i++) {
        if (!memory[i].data) { at = i; break; }
        if (memory[i].seen < memory[at].seen) at = i;
    }
    free(memory[at].data);
    memory[at].data = lyn_strdup(json);
    snprintf(memory[at].key, sizeof memory[at].key, "%s", key);
    memory[at].born = lyn_obj_get_int(s->data, "_born", now);
    memory[at].seen = now;
    lyn_rt_unlock();
}

static LynVal *memory_load(const char *key, int64_t now) {
    LynVal *data = NULL;
    lyn_rt_lock();
    for (int i = 0; i < MEMORY_SESSIONS && !data; i++) {
        if (!memory[i].data || strcmp(memory[i].key, key)) continue;
        if (memory[i].seen < now - SESSION_IDLE || memory[i].born < now - SESSION_MAX) break;
        memory[i].seen = now;
        data = lyn_json_parse(memory[i].data, NULL, 0);
    }
    lyn_rt_unlock();
    return data;
}

static void store_delete(LynSession *s) {
    if (!s->store) return;
    char key[65];
    store_key(lyn_obj_get_str(s->data, "_sid", ""), key);
    memory_delete(key);
    LynVal *p = params1(key);
    lyn_db_exec(s->store, "DELETE FROM lyn_sessions WHERE id = ?", p);
    lyn_free(p);
}

void lyn_session_end_all(LynDb *db, const char *user_id) {
    if (!db || !user_id || !*user_id) return;
    LynVal *p = params1(user_id);
    lyn_db_exec(db, "DELETE FROM lyn_sessions WHERE user_id = ?", p);
    lyn_free(p);
}

static void store_save(LynSession *s) {
    int64_t now = (int64_t)time(NULL);
    char key[65];
    store_key(lyn_obj_get_str(s->data, "_sid", ""), key);
    LynVal *u = lyn_obj_get(s->data, "_user");
    char *uid = u && u->type == LYN_OBJ ? lyn_to_cstr_alloc(lyn_obj_get(u, "id")) : lyn_strdup("");
    char *json = lyn_json_stringify(s->data);
    LynVal *p = lyn_arr();
    lyn_arr_push(p, lyn_str(key)); lyn_arr_push(p, lyn_str(uid)); lyn_arr_push(p, lyn_str(json));
    lyn_arr_push(p, lyn_int(lyn_obj_get_int(s->data, "_born", now))); lyn_arr_push(p, lyn_int(now));
    lyn_db_exec(s->store, "INSERT OR REPLACE INTO lyn_sessions (id, user_id, data, born, seen) VALUES (?, ?, ?, ?, ?)", p);
    if (s->store->last_err[0]) memory_save(s, key, json, now);
    lyn_free(p); free(json); free(uid);
    p = lyn_arr();
    lyn_arr_push(p, lyn_int(now - SESSION_IDLE)); lyn_arr_push(p, lyn_int(now - SESSION_MAX));
    lyn_db_exec(s->store, "DELETE FROM lyn_sessions WHERE seen < ? OR born < ?", p);
    lyn_free(p);
}

static LynVal *store_load(LynSession *s, const char *sid) {
    int64_t now = (int64_t)time(NULL);
    char key[65];
    store_key(sid, key);
    LynVal *p = params1(key);
    LynVal *row = lyn_db_query_one(s->store, "SELECT data, born, seen FROM lyn_sessions WHERE id = ?", p);
    lyn_free(p);
    if (!row && s->store->last_err[0]) return memory_load(key, now);
    LynVal *data = NULL;
    if (row && lyn_obj_get_int(row, "seen", 0) >= now - SESSION_IDLE && lyn_obj_get_int(row, "born", 0) >= now - SESSION_MAX)
        data = lyn_json_parse(lyn_obj_get_str(row, "data", ""), NULL, 0);
    if (data && lyn_obj_get_int(row, "seen", 0) < now - 60) {
        p = lyn_arr(); lyn_arr_push(p, lyn_int(now)); lyn_arr_push(p, lyn_str(key));
        lyn_db_exec(s->store, "UPDATE lyn_sessions SET seen = ? WHERE id = ?", p);
        lyn_free(p);
    }
    lyn_free(row);
    return data;
}

/* The signature covers a purpose, so no other token of this app can pass as a session (H-17) */
static char *session_sign(const LynSession *s, const char *payload) {
    LynBuf m; lynbuf_init(&m);
    lynbuf_appendf(&m, "lyn-session:%s:%s", s->cookie_name, payload);
    uint8_t mac[32];
    lyn_hmac_sha256((const uint8_t *)s->secret, strlen(s->secret), (const uint8_t *)m.data, m.len, mac);
    lynbuf_free(&m);
    return lyn_b64_encode(mac, 32, true);
}

bool lyn_session_load(LynSession *s, const char *cookie_val) {
    if (!s || !cookie_val || !*cookie_val || !*s->secret) return false;
    const char *dot = strchr(cookie_val, '.');
    if (!dot || dot == cookie_val || !dot[1]) return false;
    char *pay_b64 = lyn_strndup(cookie_val, (size_t)(dot - cookie_val));
    char *sig = session_sign(s, pay_b64);
    bool ok = lyn_ct_equal(sig, strlen(sig), dot + 1, strlen(dot + 1));
    free(sig);
    size_t raw_len = 0;
    uint8_t *raw = ok ? lyn_b64_decode(pay_b64, &raw_len) : NULL;
    free(pay_b64);
    if (!raw) return false;
    LynVal *obj = lyn_json_parse_ex((const char *)raw, raw_len, 65536, 16, NULL, 0);
    free(raw);
    int64_t now = (int64_t)time(NULL);
    if (obj && (obj->type != LYN_OBJ || lyn_obj_get_int(obj, "_exp", 0) < now || !lyn_obj_has(obj, "_sid"))) {
        lyn_free(obj);
        obj = NULL;
    }
    if (obj && s->store) {
        LynVal *data = store_load(s, lyn_obj_get_str(obj, "_sid", ""));
        lyn_free(obj);
        obj = data;
    }
    if (!obj || obj->type != LYN_OBJ) { lyn_free(obj); return false; }
    lyn_free(s->data);
    s->data = obj;
    ensure_session_meta(s);
    s->dirty = false;
    return true;
}

char *lyn_session_cookie_header(LynSession *s) {
    ensure_session_meta(s);
    int64_t end = lyn_obj_get_int(s->data, "_born", (int64_t)time(NULL)) + SESSION_MAX;
    LynVal *pay_v = s->store ? lyn_obj() : lyn_clone(s->data);
    if (s->store) {
        store_save(s);
        lyn_obj_set_str(pay_v, "_sid", lyn_obj_get_str(s->data, "_sid", ""));
    }
    lyn_obj_set_int(pay_v, "_exp", end);
    char *json = lyn_json_stringify(pay_v);
    char *pay  = lyn_b64_encode((const uint8_t *)json, strlen(json), true);
    char *sig  = session_sign(s, pay);
    LynBuf b;
    lynbuf_init(&b);
    lynbuf_appendf(&b, "%s=%s.%s; Path=/; HttpOnly; SameSite=Lax%s",
                   s->cookie_name, pay, sig, s->secure ? "; Secure" : "");
    free(json); free(pay); free(sig); lyn_free(pay_v);
    return lynbuf_steal(&b);
}

/* A new id (and a new end date) for the same data: at every sign-in and sign-out */
void lyn_session_regenerate(LynSession *s) {
    store_delete(s);
    char *sid = lyn_random_hex(32);
    char *csrf = lyn_random_hex(24);
    lyn_obj_set_str(s->data, "_sid", sid);
    lyn_obj_set_str(s->data, "_csrf", csrf);
    lyn_obj_set_int(s->data, "_born", (int64_t)time(NULL));
    free(sid); free(csrf);
    s->dirty = true;
}

void lyn_session_set(LynSession *s, const char *key, LynVal *val) {
    lyn_obj_set(s->data, key, val);
    s->dirty = true;
}

LynVal *lyn_session_get(const LynSession *s, const char *key) {
    return lyn_obj_get(s->data, key);
}

void lyn_session_del(LynSession *s, const char *key) {
    if (lyn_obj_del(s->data, key)) s->dirty = true;
}

/* =========================================================================
 * Signed Tokens (typ/aud + FileTokenRevocations, H-17)
 * ========================================================================= */

char *lyn_token_sign(const char *secret, const char *typ, const char *aud,
                     const LynVal *claims, int ttl_seconds) {
    LynVal *hdr = lyn_obj();
    lyn_obj_set_str(hdr, "alg", "HS256");
    lyn_obj_set_str(hdr, "typ", typ ? typ : "access");

    LynVal *pay = claims && claims->type == LYN_OBJ ? lyn_clone(claims) : lyn_obj();
    int64_t now = (int64_t)time(NULL);
    lyn_obj_set_str(pay, "typ", typ ? typ : "access");
    lyn_obj_set_str(pay, "aud", aud ? aud : "lyn-app");
    lyn_obj_set_int(pay, "iat", now);
    lyn_obj_set_int(pay, "exp", now + (ttl_seconds > 0 ? ttl_seconds : 3600));
    if (!lyn_obj_has(pay, "jti")) {
        char *jti = lyn_random_hex(12);
        lyn_obj_set_str(pay, "jti", jti);
        free(jti);
    }

    char *hj = lyn_json_stringify(hdr);
    char *pj = lyn_json_stringify(pay);
    char *hb = lyn_b64_encode((const uint8_t *)hj, strlen(hj), true);
    char *pb = lyn_b64_encode((const uint8_t *)pj, strlen(pj), true);
    free(hj); free(pj); lyn_free(hdr); lyn_free(pay);

    LynBuf msg;
    lynbuf_init(&msg);
    lynbuf_appendf(&msg, "%s.%s", hb, pb);
    uint8_t mac[32];
    lyn_hmac_sha256((const uint8_t *)secret, strlen(secret),
                    (const uint8_t *)msg.data, msg.len, mac);
    char *sb = lyn_b64_encode(mac, 32, true);
    lynbuf_appendf(&msg, ".%s", sb);
    free(hb); free(pb); free(sb);
    return lynbuf_steal(&msg);
}

LynVal *lyn_token_verify(const char *secret, const char *token,
                         const char *expected_typ, const char *expected_aud, char *err_buf, size_t err_cap) {
    if (err_buf && err_cap) err_buf[0] = '\0';
    if (!secret || !token) {
        if (err_buf) snprintf(err_buf, err_cap, "missing token");
        return NULL;
    }
    const char *d1 = strchr(token, '.');
    if (!d1) { if (err_buf) snprintf(err_buf, err_cap, "malformed token"); return NULL; }
    const char *d2 = strchr(d1 + 1, '.');
    if (!d2 || strchr(d2 + 1, '.')) { if (err_buf) snprintf(err_buf, err_cap, "malformed token"); return NULL; }

    size_t signing_len = (size_t)(d2 - token);
    uint8_t mac[32];
    lyn_hmac_sha256((const uint8_t *)secret, strlen(secret),
                    (const uint8_t *)token, signing_len, mac);
    char *exp_sig = lyn_b64_encode(mac, 32, true);
    bool sig_ok = lyn_ct_equal(exp_sig, strlen(exp_sig), d2 + 1, strlen(d2 + 1));
    free(exp_sig);
    if (!sig_ok) { if (err_buf) snprintf(err_buf, err_cap, "invalid signature"); return NULL; }

    char *pay_b64 = lyn_strndup(d1 + 1, (size_t)(d2 - d1 - 1));
    size_t plen = 0;
    uint8_t *praw = lyn_b64_decode(pay_b64, &plen);
    free(pay_b64);
    if (!praw) { if (err_buf) snprintf(err_buf, err_cap, "invalid payload encoding"); return NULL; }

    LynVal *claims = lyn_json_parse_ex((const char *)praw, plen, 65536, 16, err_buf, err_cap);
    free(praw);
    if (!claims || claims->type != LYN_OBJ) { lyn_free(claims); return NULL; }

    int64_t exp = lyn_obj_get_int(claims, "exp", 0);
    if (exp > 0 && (int64_t)time(NULL) > exp) {
        if (err_buf) snprintf(err_buf, err_cap, "token expired");
        lyn_free(claims);
        return NULL;
    }
    if (expected_typ && *expected_typ) {
        const char *t = lyn_obj_get_str(claims, "typ", "");
        if (strcmp(t, expected_typ) != 0) {
            if (err_buf) snprintf(err_buf, err_cap, "invalid token typ");
            lyn_free(claims);
            return NULL;
        }
    }
    if (expected_aud && *expected_aud) {
        const char *a = lyn_obj_get_str(claims, "aud", "");
        if (strcmp(a, expected_aud) != 0) {
            if (err_buf) snprintf(err_buf, err_cap, "invalid token aud");
            lyn_free(claims);
            return NULL;
        }
    }
    return claims;
}

/* =========================================================================
 * OAuth 2.0 PKCE S256 (H-18)
 * ========================================================================= */

/* =========================================================================
 * Granular RBAC Permission Objects (7-table SQLite + Memory Fallback, H-13)
 * ========================================================================= */

static const char *RBAC_SCHEMA_SQL =
    "CREATE TABLE IF NOT EXISTS lyn_roles (name TEXT PRIMARY KEY, description TEXT DEFAULT '');"
    "CREATE TABLE IF NOT EXISTS lyn_permission_groups (name TEXT PRIMARY KEY, description TEXT DEFAULT '');"
    "CREATE TABLE IF NOT EXISTS lyn_permissions (name TEXT PRIMARY KEY, group_name TEXT DEFAULT 'general', description TEXT DEFAULT '');"
    "CREATE TABLE IF NOT EXISTS lyn_role_permissions (role_name TEXT NOT NULL, permission_name TEXT NOT NULL, effect TEXT NOT NULL DEFAULT 'allow', PRIMARY KEY (role_name, permission_name));"
    "CREATE TABLE IF NOT EXISTS lyn_user_roles (user_id TEXT NOT NULL, role_name TEXT NOT NULL, PRIMARY KEY (user_id, role_name));"
    "CREATE TABLE IF NOT EXISTS lyn_user_permissions (user_id TEXT NOT NULL, permission_name TEXT NOT NULL, effect TEXT NOT NULL DEFAULT 'allow', PRIMARY KEY (user_id, permission_name));"
    "CREATE TABLE IF NOT EXISTS lyn_role_ids (id INTEGER PRIMARY KEY AUTOINCREMENT);" /* empty: SQLite remembers which ids were used */
    "CREATE TABLE IF NOT EXISTS lyn_rbac_groups (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, slug TEXT NOT NULL UNIQUE, description TEXT NOT NULL DEFAULT '');"
    "CREATE TABLE IF NOT EXISTS lyn_rbac_group_roles (group_id INTEGER NOT NULL, role_name TEXT NOT NULL, PRIMARY KEY (group_id, role_name));"
    "CREATE TABLE IF NOT EXISTS lyn_rbac_group_members (group_id INTEGER NOT NULL, user_id TEXT NOT NULL, PRIMARY KEY (group_id, user_id));"
    "CREATE TABLE IF NOT EXISTS lyn_permission_audit (id INTEGER PRIMARY KEY AUTOINCREMENT, actor TEXT, action TEXT, target TEXT, detail TEXT, created_at TEXT DEFAULT (datetime('now')));";

LynPermissions *lyn_perms_create(LynDb *db) {
    LynPermissions *p = (LynPermissions *)calloc(1, sizeof(LynPermissions));
    p->db = db;
    p->roles   = lyn_obj();
    p->perms   = lyn_obj();
    p->u_roles = lyn_obj();
    p->u_perms = lyn_obj();
    p->audit   = lyn_arr();
    if (db) lyn_perms_ensure_schema(p);
    return p;
}

void lyn_perms_free(LynPermissions *p) {
    if (!p) return;
    lyn_free(p->roles);
    lyn_free(p->perms);
    lyn_free(p->u_roles);
    lyn_free(p->u_perms);
    lyn_free(p->audit);
    lyn_free(p->code);
    free(p);
}

/* A column that came with a later version, for a table that is there already */
static void add_column(LynDb *db, const char *table, const char *column, const char *type) {
    char sql[200];
    snprintf(sql, sizeof(sql), "SELECT name FROM pragma_table_info('%s') WHERE name = '%s'", table, column);
    LynVal *there = lyn_db_query_one(db, sql, NULL);
    if (!there) {
        snprintf(sql, sizeof(sql), "ALTER TABLE %s ADD COLUMN %s %s", table, column, type);
        lyn_db_exec(db, sql, NULL);
    }
    lyn_free(there);
}

bool lyn_perms_ensure_schema(LynPermissions *p) {
    if (!p || !p->db) return true;
    bool ok = lyn_db_exec_script(p->db, RBAC_SCHEMA_SQL);
    if (ok) { /* what the Access Control tab calls a role or permission, and which ones it made */
        add_column(p->db, "lyn_roles", "label", "TEXT DEFAULT ''");
        add_column(p->db, "lyn_roles", "system", "INTEGER NOT NULL DEFAULT 0"); /* 1: code defines it */
        add_column(p->db, "lyn_permissions", "label", "TEXT DEFAULT ''");
        add_column(p->db, "lyn_permissions", "custom", "INTEGER DEFAULT 0");
    }
    return ok;
}

static void rbac_audit(LynPermissions *p, const char *action, const char *target, const char *detail) {
    if (p->db) {
        LynVal *a = lyn_arr();
        lyn_arr_push(a, lyn_str("system"));
        lyn_arr_push(a, lyn_str(action));
        lyn_arr_push(a, lyn_str(target ? target : ""));
        lyn_arr_push(a, lyn_str(detail ? detail : ""));
        lyn_db_exec(p->db, "INSERT INTO lyn_permission_audit (actor, action, target, detail) VALUES (?,?,?,?)", a);
        lyn_free(a);
    } else {
        LynVal *e = lyn_obj();
        lyn_obj_set_str(e, "action", action);
        lyn_obj_set_str(e, "target", target ? target : "");
        lyn_obj_set_str(e, "detail", detail ? detail : "");
        lyn_arr_push(p->audit, e);
    }
}

static void arr_add_unique(LynVal *arr, const char *s) {
    for (size_t i = 0; i < lyn_arr_len(arr); i++) {
        if (strcmp(lyn_as_str(lyn_arr_get(arr, i), ""), s) == 0) return;
    }
    lyn_arr_push(arr, lyn_str(s));
}

static void arr_remove_str(LynVal *arr, const char *s) {
    for (size_t i = 0; i < arr->u.a.len; i++) {
        if (strcmp(lyn_as_str(arr->u.a.items[i], ""), s) == 0) {
            lyn_free(arr->u.a.items[i]);
            memmove(&arr->u.a.items[i], &arr->u.a.items[i+1], (arr->u.a.len - i - 1) * sizeof(LynVal *));
            arr->u.a.len--;
            return;
        }
    }
}

/* false when the database didn't take it: then nothing was given or taken away, and whoever asked for it has to hear that */
static bool rbac_write(LynPermissions *p, const char *sql, LynVal *args) {
    bool ok = lyn_db_exec(p->db, sql, args) >= 0;
    lyn_free(args);
    return ok;
}

bool lyn_perms_define_role(LynPermissions *p, const char *role, const char *desc) {
    if (!p || !role || !*role) return false;
    bool ok = true;
    if (p->db) {
        LynVal *a = lyn_arr();
        lyn_arr_push(a, lyn_str(role));
        lyn_arr_push(a, lyn_str(desc ? desc : ""));
        /* (not INSERT OR REPLACE: the row, and with it the role's number, stays) */
        ok = rbac_write(p, "INSERT INTO lyn_roles (name, description, system) VALUES (?, ?, 1) ON CONFLICT(name) DO UPDATE SET description = excluded.description, system = 1", a) && ok;
    } else {
        LynVal *r = lyn_obj_get(p->roles, role);
        if (!r) {
            r = lyn_obj();
            lyn_obj_set(r, "allow", lyn_arr());
            lyn_obj_set(r, "deny", lyn_arr());
            lyn_obj_set(p->roles, role, r);
        }
        lyn_obj_set_str(r, "description", desc ? desc : "");
    }
    if (ok) rbac_audit(p, "define_role", role, desc);
    return ok;
}

bool lyn_perms_define_perm(LynPermissions *p, const char *perm, const char *group, const char *desc) {
    if (!p || !perm || !*perm) return false;
    const char *g = (group && *group) ? group : "general";
    bool ok = true;
    if (p->db) {
        LynVal *ga = lyn_arr(); lyn_arr_push(ga, lyn_str(g));
        ok = rbac_write(p, "INSERT OR IGNORE INTO lyn_permission_groups (name, description) VALUES (?, '')", ga) && ok;
        LynVal *a = lyn_arr();
        lyn_arr_push(a, lyn_str(perm)); lyn_arr_push(a, lyn_str(g)); lyn_arr_push(a, lyn_str(desc ? desc : ""));
        ok = rbac_write(p, "INSERT INTO lyn_permissions (name, group_name, description) VALUES (?, ?, ?) "
                           "ON CONFLICT(name) DO UPDATE SET group_name = excluded.group_name, description = excluded.description", a) && ok;
    } else {
        LynVal *o = lyn_obj();
        lyn_obj_set_str(o, "group", g);
        lyn_obj_set_str(o, "description", desc ? desc : "");
        lyn_obj_set(p->perms, perm, o);
    }
    return ok;
}

static bool set_role_perm(LynPermissions *p, const char *role, const char *perm, const char *effect) {
    if (!p || !role || !perm) return false;
    bool ok = true;
    if (p->db) {
        LynVal *ra = lyn_arr(); lyn_arr_push(ra, lyn_str(role));
        ok = rbac_write(p, "INSERT OR IGNORE INTO lyn_roles (name) VALUES (?)", ra) && ok;
        LynVal *pa = lyn_arr(); lyn_arr_push(pa, lyn_str(perm));
        ok = rbac_write(p, "INSERT OR IGNORE INTO lyn_permissions (name) VALUES (?)", pa) && ok;
        LynVal *a = lyn_arr();
        lyn_arr_push(a, lyn_str(role)); lyn_arr_push(a, lyn_str(perm)); lyn_arr_push(a, lyn_str(effect));
        ok = rbac_write(p, "INSERT OR REPLACE INTO lyn_role_permissions (role_name, permission_name, effect) VALUES (?, ?, ?)", a) && ok;
    } else {
        LynVal *r = lyn_obj_get(p->roles, role);
        if (!r) { lyn_perms_define_role(p, role, ""); r = lyn_obj_get(p->roles, role); }
        if (strcmp(effect, "deny") == 0) {
            arr_remove_str(lyn_obj_get(r, "allow"), perm);
            arr_add_unique(lyn_obj_get(r, "deny"), perm);
        } else {
            arr_remove_str(lyn_obj_get(r, "deny"), perm);
            arr_add_unique(lyn_obj_get(r, "allow"), perm);
        }
    }
    if (ok) rbac_audit(p, strcmp(effect, "deny") == 0 ? "deny_role" : "grant_role", role, perm);
    return ok;
}

bool lyn_perms_grant_role(LynPermissions *p, const char *role, const char *perm) {
    return set_role_perm(p, role, perm, "allow");
}

/* What # @Init functions grant is what the code says. The table lyn_code_grants remembers it, so that a permission
 * that is taken out of the code is taken from the role at the next start. What somebody grants or denies in the
 * Admin Console isn't in that table and stays. */
void lyn_perms_begin_code(LynPermissions *p) {
    lyn_free(p->code);
    p->code = lyn_obj();
    if (p->db) lyn_db_exec_script(p->db, "CREATE TABLE IF NOT EXISTS lyn_code_grants (role_name TEXT NOT NULL, permission_name TEXT NOT NULL, PRIMARY KEY (role_name, permission_name));");
}
bool lyn_perms_grant_by_code(LynPermissions *p, const char *role, const char *perm) {
    if (!p || !role || !*role || !perm || !*perm) return false;
    if (!p->db || !p->code) return lyn_perms_grant_role(p, role, perm);
    LynVal *k = lyn_arr();
    lyn_arr_push(k, lyn_str(role));
    lyn_arr_push(k, lyn_str(perm));
    LynVal *had = lyn_db_query_one(p->db, "SELECT effect FROM lyn_role_permissions WHERE role_name = ? AND permission_name = ?", k);
    if (!had || had->type != LYN_OBJ) lyn_perms_grant_role(p, role, perm);
    lyn_free(had);
    /* asked first: nothing is written, and nobody is told of a change, at a start where nothing changed */
    LynVal *known = lyn_db_query_one(p->db, "SELECT 1 AS n FROM lyn_code_grants WHERE role_name = ? AND permission_name = ?", k);
    if (!known || known->type != LYN_OBJ) lyn_db_exec(p->db, "INSERT OR IGNORE INTO lyn_code_grants (role_name, permission_name) VALUES (?, ?)", k);
    lyn_free(known);
    char *id = lyn_json_stringify(k);
    lyn_obj_set_bool(p->code, id, true);
    free(id);
    lyn_free(k);
    return true;
}
void lyn_perms_end_code(LynPermissions *p) {
    if (!p->db || !p->code) { lyn_free(p->code); p->code = NULL; return; }
    LynVal *rows = lyn_db_query(p->db, "SELECT role_name, permission_name FROM lyn_code_grants", NULL);
    for (size_t i = 0; i < lyn_arr_len(rows); i++) {
        const LynVal *r = lyn_arr_get(rows, i);
        const char *role = lyn_obj_get_str(r, "role_name", ""), *perm = lyn_obj_get_str(r, "permission_name", "");
        LynVal *k = lyn_arr();
        lyn_arr_push(k, lyn_str(role));
        lyn_arr_push(k, lyn_str(perm));
        char *id = lyn_json_stringify(k);
        if (!lyn_obj_has(p->code, id)) {
            lyn_perms_revoke_role_perm(p, role, perm);
            lyn_db_exec(p->db, "DELETE FROM lyn_code_grants WHERE role_name = ? AND permission_name = ?", k);
        }
        free(id);
        lyn_free(k);
    }
    lyn_free(rows);
    lyn_free(p->code);
    p->code = NULL;
}
bool lyn_perms_deny_role(LynPermissions *p, const char *role, const char *perm) {
    return set_role_perm(p, role, perm, "deny");
}

bool lyn_perms_revoke_role_perm(LynPermissions *p, const char *role, const char *perm) {
    if (!p || !role || !perm) return false;
    bool ok = true;
    if (p->db) {
        LynVal *a = lyn_arr(); lyn_arr_push(a, lyn_str(role)); lyn_arr_push(a, lyn_str(perm));
        ok = rbac_write(p, "DELETE FROM lyn_role_permissions WHERE role_name = ? AND permission_name = ?", a) && ok;
    } else {
        LynVal *r = lyn_obj_get(p->roles, role);
        if (r) {
            arr_remove_str(lyn_obj_get(r, "allow"), perm);
            arr_remove_str(lyn_obj_get(r, "deny"), perm);
        }
    }
    if (ok) rbac_audit(p, "revoke_role_perm", role, perm);
    return ok;
}

bool lyn_perms_assign_user_role(LynPermissions *p, const char *user_id, const char *role) {
    if (!p || !user_id || !role) return false;
    bool ok = true;
    if (p->db) {
        LynVal *a = lyn_arr(); lyn_arr_push(a, lyn_str(user_id)); lyn_arr_push(a, lyn_str(role));
        ok = rbac_write(p, "INSERT OR IGNORE INTO lyn_user_roles (user_id, role_name) VALUES (?, ?)", a) && ok;
    } else {
        LynVal *ur = lyn_obj_get(p->u_roles, user_id);
        if (!ur) { ur = lyn_arr(); lyn_obj_set(p->u_roles, user_id, ur); }
        arr_add_unique(ur, role);
    }
    if (ok) rbac_audit(p, "assign_role", user_id, role);
    return ok;
}

bool lyn_perms_unassign_user_role(LynPermissions *p, const char *user_id, const char *role) {
    if (!p || !user_id || !role) return false;
    bool ok = true;
    if (p->db) {
        LynVal *a = lyn_arr(); lyn_arr_push(a, lyn_str(user_id)); lyn_arr_push(a, lyn_str(role));
        ok = rbac_write(p, "DELETE FROM lyn_user_roles WHERE user_id = ? AND role_name = ?", a) && ok;
    } else {
        LynVal *ur = lyn_obj_get(p->u_roles, user_id);
        if (ur) arr_remove_str(ur, role);
    }
    if (ok) rbac_audit(p, "unassign_role", user_id, role);
    return ok;
}

static bool set_user_perm(LynPermissions *p, const char *user_id, const char *perm, const char *effect) {
    if (!p || !user_id || !perm) return false;
    bool ok = true;
    if (p->db) {
        LynVal *a = lyn_arr();
        lyn_arr_push(a, lyn_str(user_id)); lyn_arr_push(a, lyn_str(perm)); lyn_arr_push(a, lyn_str(effect));
        ok = rbac_write(p, "INSERT OR REPLACE INTO lyn_user_permissions (user_id, permission_name, effect) VALUES (?, ?, ?)", a) && ok;
    } else {
        LynVal *up = lyn_obj_get(p->u_perms, user_id);
        if (!up) {
            up = lyn_obj();
            lyn_obj_set(up, "allow", lyn_arr());
            lyn_obj_set(up, "deny", lyn_arr());
            lyn_obj_set(p->u_perms, user_id, up);
        }
        if (strcmp(effect, "deny") == 0) {
            arr_remove_str(lyn_obj_get(up, "allow"), perm);
            arr_add_unique(lyn_obj_get(up, "deny"), perm);
        } else {
            arr_remove_str(lyn_obj_get(up, "deny"), perm);
            arr_add_unique(lyn_obj_get(up, "allow"), perm);
        }
    }
    if (ok) rbac_audit(p, strcmp(effect, "deny") == 0 ? "deny_user" : "grant_user", user_id, perm);
    return ok;
}

bool lyn_perms_grant_user(LynPermissions *p, const char *user_id, const char *perm) {
    return set_user_perm(p, user_id, perm, "allow");
}
bool lyn_perms_deny_user(LynPermissions *p, const char *user_id, const char *perm) {
    return set_user_perm(p, user_id, perm, "deny");
}
bool lyn_perms_revoke_user_perm(LynPermissions *p, const char *user_id, const char *perm) {
    if (!p || !user_id || !perm) return false;
    bool ok = true;
    if (p->db) {
        LynVal *a = lyn_arr(); lyn_arr_push(a, lyn_str(user_id)); lyn_arr_push(a, lyn_str(perm));
        ok = rbac_write(p, "DELETE FROM lyn_user_permissions WHERE user_id = ? AND permission_name = ?", a) && ok;
    } else {
        LynVal *up = lyn_obj_get(p->u_perms, user_id);
        if (up) {
            arr_remove_str(lyn_obj_get(up, "allow"), perm);
            arr_remove_str(lyn_obj_get(up, "deny"), perm);
        }
    }
    return ok;
}

/* Wildcard pattern matcher: supports *, tasks.*, tasks:*, *:read */
bool lyn_perm_match_pattern(const char *pat, const char *target) {
    if (!pat || !target) return false;
    if (strcmp(pat, "*") == 0 || strcmp(pat, target) == 0) return true;
    /* Glob-style matching */
    const char *p = pat, *t = target;
    const char *star_p = NULL, *star_t = NULL;
    while (*t) {
        if (*p == '*') {
            star_p = p++;
            star_t = t;
        } else if (*p == *t) {
            p++; t++;
        } else if (star_p) {
            p = star_p + 1;
            t = ++star_t;
        } else {
            return false;
        }
    }
    while (*p == '*') p++;
    return *p == '\0';
}

static _Thread_local char g_own_id[80], g_own_role[80];
void lyn_perms_own_role(const LynVal *user) {
    char *id = user ? lyn_to_cstr_alloc(lyn_obj_get(user, "id")) : NULL;
    snprintf(g_own_id, sizeof(g_own_id), "%s", id ? id : "");
    snprintf(g_own_role, sizeof(g_own_role), "%s", user ? lyn_obj_get_str(user, "role", "") : "");
    if (id && strlen(id) >= sizeof(g_own_id)) *g_own_id = '\0';
    free(id);
}

/* *read: false when the database can't say it */
static LynVal *user_roles(LynPermissions *p, const char *user_id, bool *read) {
    LynVal *out = lyn_arr();
    if (!p || !user_id) return out;
    if (p->db) {
        /* assigned to the account, or to a group it is in */
        LynVal *a = lyn_arr(); lyn_arr_push(a, lyn_str(user_id)); lyn_arr_push(a, lyn_str(user_id));
        LynVal *rows = lyn_db_try(p->db,
            "SELECT role_name FROM lyn_user_roles WHERE user_id = ? UNION "
            "SELECT r.role_name FROM lyn_rbac_group_roles r JOIN lyn_rbac_group_members m ON m.group_id = r.group_id "
            "JOIN lyn_rbac_groups g ON g.id = r.group_id WHERE m.user_id = ? ORDER BY role_name", a);
        lyn_free(a);
        *read = rows != NULL;
        for (size_t i = 0; i < lyn_arr_len(rows); i++) {
            lyn_arr_push(out, lyn_str(lyn_obj_get_str(lyn_arr_get(rows, i), "role_name", "")));
        }
        lyn_free(rows);
    } else {
        LynVal *ur = lyn_obj_get(p->u_roles, user_id);
        if (ur) {
            for (size_t i = 0; i < lyn_arr_len(ur); i++) lyn_arr_push(out, lyn_clone(lyn_arr_get(ur, i)));
        }
    }
    if (*g_own_role && *g_own_id && strcmp(g_own_id, user_id) == 0) {
        bool there = false;
        for (size_t i = 0; i < lyn_arr_len(out); i++) if (strcmp(lyn_as_str(lyn_arr_get(out, i), ""), g_own_role) == 0) there = true;
        if (!there) lyn_arr_push(out, lyn_str(g_own_role));
    }
    return out;
}

LynVal *lyn_perms_user_roles(LynPermissions *p, const char *user_id) {
    bool read = true;
    return user_roles(p, user_id, &read);
}

/* Evaluate a single atomic permission with deny precedence and detailed trace. A list that can't be read may deny it: no */
static bool eval_single_perm(LynPermissions *p, const char *user_id, const char *perm,
                             LynVal *trace, char *matched_src, size_t mcap) {
    bool allowed = false;
    bool denied = false, read = true;
    char allow_src[128] = "";
    char deny_src[128] = "";

    /* 1. Direct user permissions */
    if (p->db) {
        LynVal *a = lyn_arr(); lyn_arr_push(a, lyn_str(user_id));
        LynVal *rows = lyn_db_try(p->db, "SELECT permission_name, effect FROM lyn_user_permissions WHERE user_id = ?", a);
        lyn_free(a);
        read = rows != NULL;
        for (size_t i = 0; i < lyn_arr_len(rows); i++) {
            LynVal *r = lyn_arr_get(rows, i);
            const char *pn = lyn_obj_get_str(r, "permission_name", "");
            const char *ef = lyn_obj_get_str(r, "effect", "allow");
            if (lyn_perm_match_pattern(pn, perm)) {
                LynVal *t = lyn_obj();
                lyn_obj_set_str(t, "source", "user_direct");
                lyn_obj_set_str(t, "rule", pn);
                lyn_obj_set_str(t, "effect", ef);
                lyn_arr_push(trace, t);
                if (strcmp(ef, "deny") == 0) {
                    denied = true; snprintf(deny_src, sizeof(deny_src), "user_direct:%s", pn);
                } else {
                    allowed = true; snprintf(allow_src, sizeof(allow_src), "user_direct:%s", pn);
                }
            }
        }
        lyn_free(rows);
    } else {
        LynVal *up = lyn_obj_get(p->u_perms, user_id);
        if (up) {
            LynVal *da = lyn_obj_get(up, "deny");
            for (size_t i = 0; da && i < lyn_arr_len(da); i++) {
                const char *pn = lyn_as_str(lyn_arr_get(da, i), "");
                if (lyn_perm_match_pattern(pn, perm)) {
                    denied = true; snprintf(deny_src, sizeof(deny_src), "user_direct:%s", pn);
                    LynVal *t = lyn_obj();
                    lyn_obj_set_str(t, "source", "user_direct"); lyn_obj_set_str(t, "rule", pn); lyn_obj_set_str(t, "effect", "deny");
                    lyn_arr_push(trace, t);
                }
            }
            LynVal *aa = lyn_obj_get(up, "allow");
            for (size_t i = 0; aa && i < lyn_arr_len(aa); i++) {
                const char *pn = lyn_as_str(lyn_arr_get(aa, i), "");
                if (lyn_perm_match_pattern(pn, perm)) {
                    allowed = true; snprintf(allow_src, sizeof(allow_src), "user_direct:%s", pn);
                    LynVal *t = lyn_obj();
                    lyn_obj_set_str(t, "source", "user_direct"); lyn_obj_set_str(t, "rule", pn); lyn_obj_set_str(t, "effect", "allow");
                    lyn_arr_push(trace, t);
                }
            }
        }
    }

    /* 2. Role permissions */
    bool said = true;
    LynVal *roles = user_roles(p, user_id, &said);
    read = read && said;
    for (size_t ri = 0; ri < lyn_arr_len(roles); ri++) {
        const char *rname = lyn_as_str(lyn_arr_get(roles, ri), "");
        if (p->db) {
            LynVal *a = lyn_arr(); lyn_arr_push(a, lyn_str(rname));
            LynVal *rows = lyn_db_try(p->db, "SELECT permission_name, effect FROM lyn_role_permissions WHERE role_name = ? AND role_name IN (SELECT name FROM lyn_roles)", a);
            lyn_free(a);
            read = read && rows != NULL;
            for (size_t i = 0; i < lyn_arr_len(rows); i++) {
                LynVal *r = lyn_arr_get(rows, i);
                const char *pn = lyn_obj_get_str(r, "permission_name", "");
                const char *ef = lyn_obj_get_str(r, "effect", "allow");
                if (lyn_perm_match_pattern(pn, perm)) {
                    LynVal *t = lyn_obj();
                    lyn_obj_set_str(t, "source", rname);
                    lyn_obj_set_str(t, "rule", pn);
                    lyn_obj_set_str(t, "effect", ef);
                    lyn_arr_push(trace, t);
                    if (strcmp(ef, "deny") == 0) {
                        denied = true; snprintf(deny_src, sizeof(deny_src), "role:%s:%s", rname, pn);
                    } else if (!allowed) {
                        allowed = true; snprintf(allow_src, sizeof(allow_src), "role:%s:%s", rname, pn);
                    }
                }
            }
            lyn_free(rows);
        } else {
            LynVal *ro = lyn_obj_get(p->roles, rname);
            if (!ro) continue;
            LynVal *da = lyn_obj_get(ro, "deny");
            for (size_t i = 0; da && i < lyn_arr_len(da); i++) {
                const char *pn = lyn_as_str(lyn_arr_get(da, i), "");
                if (lyn_perm_match_pattern(pn, perm)) {
                    denied = true; snprintf(deny_src, sizeof(deny_src), "role:%s:%s", rname, pn);
                    LynVal *t = lyn_obj();
                    lyn_obj_set_str(t, "source", rname); lyn_obj_set_str(t, "rule", pn); lyn_obj_set_str(t, "effect", "deny");
                    lyn_arr_push(trace, t);
                }
            }
            LynVal *aa = lyn_obj_get(ro, "allow");
            for (size_t i = 0; aa && i < lyn_arr_len(aa); i++) {
                const char *pn = lyn_as_str(lyn_arr_get(aa, i), "");
                if (lyn_perm_match_pattern(pn, perm)) {
                    if (!allowed) { allowed = true; snprintf(allow_src, sizeof(allow_src), "role:%s:%s", rname, pn); }
                    LynVal *t = lyn_obj();
                    lyn_obj_set_str(t, "source", rname); lyn_obj_set_str(t, "rule", pn); lyn_obj_set_str(t, "effect", "allow");
                    lyn_arr_push(trace, t);
                }
            }
        }
    }
    lyn_free(roles);

    /* Deny always takes precedence (H-13) */
    if (denied) {
        if (matched_src) snprintf(matched_src, mcap, "DENY (%s)", deny_src);
        return false;
    }
    if (!read) {
        if (matched_src) snprintf(matched_src, mcap, "DENY (the permissions can't be read)");
        return false;
    }
    if (allowed) {
        if (matched_src) snprintf(matched_src, mcap, "ALLOW (%s)", allow_src);
        return true;
    }
    if (matched_src) snprintf(matched_src, mcap, "DEFAULT_DENY");
    return false;
}

LynVal *lyn_perms_inspect(LynPermissions *p, const char *user_id, const char *expr) {
    LynVal *res = lyn_obj();
    lyn_obj_set_str(res, "user_id", user_id ? user_id : "");
    lyn_obj_set_str(res, "expression", expr ? expr : "");
    LynVal *trace = lyn_arr();
    if (!p || !user_id || !*user_id || !expr || !*expr) {
        lyn_obj_set_bool(res, "allowed", false);
        lyn_obj_set_str(res, "reason", "unauthenticated_or_empty");
        lyn_obj_set(res, "trace", trace);
        return res;
    }
    /* Support OR syntax: "perm.a|perm.b" */
    bool any_ok = false;
    char reason[160] = "DEFAULT_DENY";
    char *copy = lyn_strdup(expr);
    char *tok = copy;
    while (tok) {
        char *bar = strchr(tok, '|');
        if (bar) *bar = '\0';
        char *trimmed = lyn_trim_alloc(tok);
        if (*trimmed) {
            char m[160];
            bool ok = eval_single_perm(p, user_id, trimmed, trace, m, sizeof(m));
            if (ok) {
                any_ok = true;
                snprintf(reason, sizeof(reason), "%s", m);
                free(trimmed);
                break;
            } else {
                snprintf(reason, sizeof(reason), "%s", m);
            }
        }
        free(trimmed);
        tok = bar ? bar + 1 : NULL;
    }
    free(copy);
    lyn_obj_set_bool(res, "allowed", any_ok);
    lyn_obj_set_str(res, "reason", reason);
    lyn_obj_set(res, "roles", lyn_perms_user_roles(p, user_id));
    lyn_obj_set(res, "trace", trace);
    return res;
}

bool lyn_perms_can(LynPermissions *p, const char *user_id, const char *expr) {
    LynVal *insp = lyn_perms_inspect(p, user_id, expr);
    bool ok = lyn_obj_get_bool(insp, "allowed", false);
    lyn_free(insp);
    return ok;
}

LynVal *lyn_perms_effective_set(LynPermissions *p, const char *user_id) {
    LynVal *out = lyn_arr();
    if (!p || !user_id) return out;
    if (p->db) {
        LynVal *all = lyn_db_query(p->db, "SELECT name FROM lyn_permissions ORDER BY name", NULL);
        for (size_t i = 0; i < lyn_arr_len(all); i++) {
            const char *pn = lyn_obj_get_str(lyn_arr_get(all, i), "name", "");
            if (lyn_perms_can(p, user_id, pn)) lyn_arr_push(out, lyn_str(pn));
        }
        lyn_free(all);
    } else {
        for (size_t i = 0; i < p->perms->u.o.len; i++) {
            const char *pn = p->perms->u.o.entries[i].key;
            if (lyn_perms_can(p, user_id, pn)) lyn_arr_push(out, lyn_str(pn));
        }
    }
    return out;
}

LynVal *lyn_perms_snapshot(LynPermissions *p) {
    LynVal *snap = lyn_obj();
    if (!p) return snap;
    if (p->db) {
        lyn_obj_set(snap, "roles", lyn_db_query(p->db, "SELECT * FROM lyn_roles ORDER BY name", NULL));
        lyn_obj_set(snap, "permissions", lyn_db_query(p->db, "SELECT * FROM lyn_permissions ORDER BY group_name, name", NULL));
        lyn_obj_set(snap, "role_permissions", lyn_db_query(p->db, "SELECT * FROM lyn_role_permissions ORDER BY role_name, permission_name", NULL));
        lyn_obj_set(snap, "user_roles", lyn_db_query(p->db, "SELECT * FROM lyn_user_roles ORDER BY user_id, role_name", NULL));
        lyn_obj_set(snap, "user_permissions", lyn_db_query(p->db, "SELECT * FROM lyn_user_permissions ORDER BY user_id, permission_name", NULL));
        lyn_obj_set(snap, "audit", lyn_db_query(p->db, "SELECT * FROM lyn_permission_audit ORDER BY id DESC LIMIT 50", NULL));
    } else {
        lyn_obj_set(snap, "roles", lyn_clone(p->roles));
        lyn_obj_set(snap, "permissions", lyn_clone(p->perms));
        lyn_obj_set(snap, "user_roles", lyn_clone(p->u_roles));
        lyn_obj_set(snap, "user_permissions", lyn_clone(p->u_perms));
        lyn_obj_set(snap, "audit", lyn_clone(p->audit));
    }
    return snap;
}
