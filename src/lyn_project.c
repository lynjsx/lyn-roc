#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "lyn_project.h"
#include "lyn_activity.h"
#include "lyn_core.h"
#include "lyn_lang.h"
#include "lyn_parse.h"
#include "lyn_compiler.h"
#include "lyn_crypto.h"
#include "lyn_roc.h"
#include "lyn_runtime.h"
#include "lyn_runtime_files.h"

#include <ctype.h>
#include <dirent.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* =========================================================================
 * File Discovery
 * ========================================================================= */

static bool is_dir(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
static bool exists(const char *p) { return access(p, F_OK) == 0; }

static size_t ends_in(const char *base, const char *ext) {
    size_t n = strlen(base), m = strlen(ext);
    return n > m && strcmp(base + n - m, ext) == 0 ? m : 0;
}

size_t lyn_source_end(const char *path) {
    const char *base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    size_t n = ends_in(base, LYN_EXT);
    return n ? n : ends_in(base, LYN_EXT_SHORT);
}

bool lyn_source_target(const char *dir, const char *name, const char *ext, char *out, size_t cap) {
    const char *const ENDS[] = {LYN_EXT, LYN_EXT_SHORT, ext};
    struct stat st;
    for (int i = 0; i < 3; i++) {
        if ((size_t)snprintf(out, cap, "%s/%s%s", dir, name, ENDS[i]) >= cap) return false;
        if (i < 2 && lstat(out, &st) == 0) return true;
    }
    return true;
}

/* own: a folder that lyn.json names, or one that only has source in it: everything below it counts. Otherwise dir is the
 * whole project, and the folders for other things are left out. */
static void scan_sources(const char *dir, LynVal *out_paths, bool own) {
    static const char *const OTHER[] = {"build", "data", "database", "public", "storage", "tests", NULL};
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (de->d_name[0] == '.' || strcmp(de->d_name, "node_modules") == 0) continue;
        char full[PATH_MAX];
        if (snprintf(full, sizeof(full), "%s/%s", dir, de->d_name) >= (int)sizeof(full)) continue;
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISLNK(st.st_mode) && (stat(full, &st) != 0 || S_ISDIR(st.st_mode))) continue;
        if (S_ISDIR(st.st_mode)) {
            bool other = false;
            for (int i = 0; !own && OTHER[i]; i++) other = other || strcmp(de->d_name, OTHER[i]) == 0;
            if (!other) scan_sources(full, out_paths, own);
        } else if (S_ISREG(st.st_mode)) {
            if (lyn_source_end(de->d_name)) lyn_arr_push(out_paths, lyn_str(full));
        }
    }
    closedir(dp);
}

static int cmp_str_ptr(const void *a, const void *b) {
    const LynVal *va = *(const LynVal *const *)a;
    const LynVal *vb = *(const LynVal *const *)b;
    return strcmp(lyn_as_str(va, ""), lyn_as_str(vb, ""));
}

/* In order, each path once (one source folder can be inside another) */
static void sort_once(LynVal *paths) {
    if (!paths || paths->type != LYN_ARR || paths->u.a.len < 2) return;
    qsort(paths->u.a.items, paths->u.a.len, sizeof(LynVal *), cmp_str_ptr);
    size_t w = 1;
    for (size_t i = 1; i < paths->u.a.len; i++) {
        if (strcmp(lyn_as_str(paths->u.a.items[i], ""), lyn_as_str(paths->u.a.items[w - 1], "")) == 0) lyn_free(paths->u.a.items[i]);
        else paths->u.a.items[w++] = paths->u.a.items[i];
    }
    paths->u.a.len = w;
}

void lyn_project_sources(const LynPaths *p, LynVal *out_paths) {
    if (!p->nsources) scan_sources(p->root, out_paths, false);
    for (size_t i = 0; i < p->nsources; i++) scan_sources(p->sources[i], out_paths, true);
    sort_once(out_paths);
}

/* =========================================================================
 * Where the parts of a project are (lyn.json, docs/project-structure.md)
 * ========================================================================= */

/* A path of lyn.json: relative to the project, or absolute */
static void project_path(const char *root, const char *v, char *out, size_t cap) {
    while (v[0] == '.' && v[1] == '/') v += 2;
    if (*v == '/') snprintf(out, cap, "%s", v);
    else snprintf(out, cap, "%s/%s", root, strcmp(v, ".") == 0 ? "" : v);
    size_t n = strlen(out);
    while (n > 1 && out[n - 1] == '/') out[--n] = '\0';
}

static bool g_quiet;
void lyn_paths_quiet(void) { g_quiet = true; }

/* Once per process for each project and message */
static void notice(const char *root, const char *msg) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    static LynVal *seen = NULL;
    if (g_quiet) return;
    char key[4600];
    snprintf(key, sizeof(key), "%s|%s", root, msg);
    pthread_mutex_lock(&mu);
    if (!seen) seen = lyn_obj();
    bool first = !lyn_obj_has(seen, key);
    if (first) lyn_obj_set_bool(seen, key, true);
    pthread_mutex_unlock(&mu);
    if (first) fprintf(stderr, "[lyn] %s\n", msg);
}

static void add_error(LynVal *errors, const char *code, const char *file, int64_t line, const char *msg);

/* Some Windows editors put a BOM before the text */
static const char *after_bom(const char *text) { return strncmp(text, "\xEF\xBB\xBF", 3) == 0 ? text + 3 : text; }

/* The line of lyn.json a key is on */
static int64_t key_line(const char *json, const char *key) {
    char quoted[64];
    snprintf(quoted, sizeof(quoted), "\"%s\"", key);
    const char *at = json ? strstr(json, quoted) : NULL;
    int64_t line = 1;
    for (const char *p = json; at && p < at; p++) line += *p == '\n';
    return line;
}

/* "file:app.sqlite" or "sqlite:///x" as "database": SQLite would make a folder of that name */
static bool is_address(const char *db) { return strncmp(db, "file:", 5) == 0 || strncmp(db, "sqlite:", 7) == 0 || strstr(db, "://"); }

/* A key of lyn.json that holds something else than it takes, by its name. lynroc check takes it for an error; the server says
 * it, uses the default, and the rest counts. Only "sources" is an error there too: an app without some of its files would
 * run without its sign-in and access rules. */
static void check_types(const char *root, const LynVal *config, const char *json, bool check, LynVal *errors) {
    static const struct { const char *in, *key, *takes, *kinds; } KEYS[] = { /* kinds: s text, b true/false, f false, l a list, o an object, n a port */
        {NULL, "name", "text", "s"}, {NULL, "sources", "a list of folders", "slo"}, {NULL, "pages", "a folder, or false for none", "sf"},
        {NULL, "components", "a folder", "s"}, {NULL, "extension", "\"" LYN_EXT_NAME "\" or \"" LYN_EXT_SHORT_NAME "\"", "s"}, {NULL, "public", "a folder", "s"}, {NULL, "cache", "a folder", "s"},
        {NULL, "navigation", "\"spa\" or \"mpa\"", "s"}, {NULL, "database", "a file, or \":memory:\"", "s"},
        {NULL, "db", "a file, or \":memory:\"", "s"}, {NULL, "migrations", "a folder", "s"}, {NULL, "port", "a whole number from 0 to 65535", "n"},
        {NULL, "lang", "text", "s"}, {NULL, "sessionCookie", "text", "s"}, {NULL, "auth", "an object", "o"}, {NULL, "admin", "an object", "o"}, {"auth", "table", "text", "s"}, {"auth", "id", "text", "s"},
        {"admin", "title", "text", "s"}, {"admin", "permission", "text", "s"},
        {"admin", "autoDiscover", "true or false", "b"}, {"admin", "includeAll", "true or false", "b"}, {NULL, NULL, NULL, NULL}};
    char msg[300];
    for (int i = 0; KEYS[i].key; i++) {
        const LynVal *v = lyn_obj_get(KEYS[i].in ? lyn_obj_get(config, KEYS[i].in) : config, KEYS[i].key);
        if (!v || v->type == LYN_NULL) continue;
        const char *k = KEYS[i].kinds;
        bool ok = (v->type == LYN_STR && strchr(k, 's')) || (v->type == LYN_ARR && strchr(k, 'l')) || (v->type == LYN_OBJ && strchr(k, 'o'))
               || (v->type == LYN_BOOL && (strchr(k, 'b') || (!v->u.b && strchr(k, 'f')))) || (v->type == LYN_INT && v->u.i >= 0 && v->u.i <= 65535 && strchr(k, 'n'));
        for (size_t j = 0; ok && v->type == LYN_ARR && j < v->u.a.len; j++) ok = v->u.a.items[j]->type == LYN_STR;
        if (ok && strcmp(KEYS[i].key, "navigation") == 0) ok = !v->u.s.len || strcmp(v->u.s.ptr, "spa") == 0 || strcmp(v->u.s.ptr, "mpa") == 0 || strcmp(v->u.s.ptr, "ssr") == 0; /* "ssr" is "mpa" */
        if (ok && strcmp(KEYS[i].key, "extension") == 0) ok = strcmp(v->u.s.ptr, LYN_EXT_NAME) == 0 || strcmp(v->u.s.ptr, LYN_EXT_SHORT_NAME) == 0;
        if (ok) continue;
        char file[PATH_MAX + 16];
        snprintf(file, sizeof(file), "%s/lyn.json", root);
        bool stops = check || strcmp(KEYS[i].key, "sources") == 0;
        snprintf(msg, sizeof(msg), "%s\"%s%s%s\" has to be %s%s", stops ? "" : "lyn.json: ", KEYS[i].in ? KEYS[i].in : "", KEYS[i].in ? "." : "", KEYS[i].key, KEYS[i].takes,
                 stops ? "" : v->type == LYN_ARR && strchr(k, 'l') ? ": what isn't text in it is left out" : ": it is ignored");
        if (stops) add_error(errors, "CONFIG", file, key_line(json, KEYS[i].key), msg);
        else notice(root, msg);
    }
    for (size_t k = 0; k < config->u.o.len; k++) { /* another tool's key is none of our business; one that is nearly ours is a slip */
        const char *said = config->u.o.entries[k].key, *near = NULL;
        bool ours = false;
        for (int i = 0; KEYS[i].key && !ours; i++) if (!KEYS[i].in) {
            ours = strcmp(said, KEYS[i].key) == 0;
            if (!ours && strlen(said) > 3 && lyn_edit_distance(said, KEYS[i].key) <= 2) near = KEYS[i].key;
        }
        if (ours || !near) continue;
        snprintf(msg, sizeof(msg), "lyn.json: there is no \"%.80s\". Did you mean \"%s\"?", said, near);
        notice(root, msg);
    }
    const LynVal *src = lyn_obj_get(config, "sources");
    if (src && (src->type == LYN_ARR ? src->u.a.len : src->type == LYN_OBJ ? src->u.o.len : 0) > LYN_MAX_SOURCES) {
        snprintf(msg, sizeof(msg), "lyn.json: \"sources\" takes %d folders: the ones after them are ignored", LYN_MAX_SOURCES);
        notice(root, msg);
    }
    const char *db = lyn_obj_get_str(config, "database", lyn_obj_get_str(config, "db", ""));
    if (is_address(db)) {
        char file[PATH_MAX + 16];
        snprintf(file, sizeof(file), "%s/lyn.json", root);
        add_error(errors, "CONFIG", file, key_line(json, *lyn_obj_get_str(config, "database", "") ? "database" : "db"), "\"database\" takes the path of a file, such as \"database/app.sqlite\", not an address");
    }
    if (*lyn_obj_get_str(config, "db", "") && *lyn_obj_get_str(config, "database", "")) notice(root, "lyn.json: \"db\" is ignored, because \"database\" is there too");
}

void lyn_paths_resolve(const char *root, const LynVal *config, LynPaths *p, bool notices) {
    char tmp[PATH_MAX + 64];
    memset(p, 0, sizeof(*p));
    snprintf(p->root, sizeof(p->root), "%s", root);
    size_t rl = strlen(p->root);
    while (rl > 1 && p->root[rl - 1] == '/') p->root[--rl] = '\0';
    root = p->root;
    LynVal *own = NULL;
    if (!config) {
        snprintf(tmp, sizeof(tmp), "%s/lyn.json", root);
        char *raw = lyn_read_file_alloc(tmp, NULL);
        own = raw ? lyn_json_parse(after_bom(raw), NULL, 0) : NULL;
        free(raw);
        config = own;
    }
    if (config && config->type != LYN_OBJ) config = NULL;
#define SOURCE(v) do { if (*(v) && p->nsources < LYN_MAX_SOURCES) project_path(root, v, p->sources[p->nsources++], sizeof(p->sources[0])); } while (0)
#define KEY(k, dflt, out) do { const char *v_ = lyn_obj_get_str(config, k, ""); project_path(root, *v_ ? v_ : dflt, out, sizeof(out)); } while (0)

    /* sources: a list of folders, or {"folder": "namespace"} (a source file says its own namespace) */
    const LynVal *src = lyn_obj_get(config, "sources");
    if (src && src->type == LYN_ARR) for (size_t i = 0; i < src->u.a.len; i++) SOURCE(lyn_as_str(lyn_arr_get(src, i), ""));
    else if (src && src->type == LYN_OBJ) for (size_t i = 0; i < src->u.o.len; i++) SOURCE(src->u.o.entries[i].key);
    else if (src && src->type == LYN_STR) SOURCE(src->u.s.ptr);

    const LynVal *pages = lyn_obj_get(config, "pages");
    if (!(pages && pages->type == LYN_BOOL && !pages->u.b)) {
        KEY("pages", "ui/pages", p->pages);
        static const char *const OTHER[] = {"ui/pages", "src/pages", NULL};
        for (int i = 0; !exists(p->pages) && OTHER[i]; i++) {
            snprintf(tmp, sizeof(tmp), "%s/%s", root, OTHER[i]);
            if (!exists(tmp)) continue;
            snprintf(p->pages, sizeof(p->pages), "%s", tmp);
            if (notices && i == 1) notice(root, "src/pages is now ui/pages: move the folder, or say \"pages\": \"src/pages\" in lyn.json");
        }
    }
    KEY("components", "ui/components", p->components);
    snprintf(tmp, sizeof(tmp), "%s/ui/components", root);
    if (!lyn_obj_has(config, "components") && !exists(p->components) && exists(tmp)) snprintf(p->components, sizeof(p->components), "%s", tmp);
    KEY("public", "public", p->public_dir);
    KEY("cache", ".lyn-cache", p->cache);

    KEY("migrations", "database/migrations", p->migrations);
    snprintf(tmp, sizeof(tmp), "%s/migrations", root);
    if (!lyn_obj_has(config, "migrations") && !is_dir(p->migrations) && is_dir(tmp)) {
        snprintf(p->migrations, sizeof(p->migrations), "%s", tmp);
        if (notices) notice(root, "migrations/ is now database/migrations/: move the folder, or say \"migrations\": \"migrations\" in lyn.json");
    }

    const char *db = lyn_obj_get_str(config, "database", "");
    if (!*db && *lyn_obj_get_str(config, "db", "")) {
        db = lyn_obj_get_str(config, "db", "");
        if (notices) notice(root, "lyn.json: \"db\" is now \"database\"");
    }
    if (*db && strcmp(db, ":memory:") != 0) project_path(root, db, p->database, sizeof(p->database));

    const char *nav = lyn_obj_get_str(config, "navigation", "mpa");
    snprintf(p->navigation, sizeof(p->navigation), "%s", strcmp(nav, "spa") == 0 ? "spa" : "mpa");
    snprintf(p->ext, sizeof(p->ext), "%s", strcmp(lyn_obj_get_str(config, "extension", ""), LYN_EXT_SHORT_NAME) == 0 ? LYN_EXT_SHORT : LYN_EXT);
    int64_t port = lyn_obj_get_int(config, "port", 8080);
    p->port = port >= 0 && port <= 65535 ? (int)port : -1;

    /* What the app writes as it runs: storage/ and the cache folder; data/ of older projects while it is there */
    bool old = false;
#define WRITES(was, out, where, name) do { \
        snprintf(tmp, sizeof(tmp), "%s/data/" was, root); \
        if (exists(tmp)) { snprintf(out, sizeof(out), "%s", tmp); old = true; } \
        else snprintf(out, sizeof(out), "%s/" name, where); } while (0)
    WRITES("storage", p->storage, root, "storage");
    WRITES("cache", p->file_cache, p->cache, "data");
    WRITES("mail.log", p->mail_log, p->cache, "mail.log");
    if (old && notices) notice(root, "data/ is now storage/ (uploaded files) and .lyn-cache/ (cache, mail.log): move what is in it; data/ is used while it is there");
#undef WRITES
#undef KEY
#undef SOURCE
    lyn_free(own);
}

const char *lyn_paths_rel(const LynPaths *p, const char *abs_path) {
    if (!p || !abs_path) return abs_path ? abs_path : "";
    size_t rl = strlen(p->root);
    return strncmp(abs_path, p->root, rl) == 0 && abs_path[rl] == '/' ? abs_path + rl + 1 : abs_path;
}

static LynPaths *paths_of(const char *root, const LynVal *config, bool notices) {
    LynPaths *p = (LynPaths *)malloc(sizeof(LynPaths));
    lyn_paths_resolve(root, config, p, notices);
    return p;
}

/* =========================================================================
 * Route Discovery & Helpers
 * ========================================================================= */

static void file_to_route(const char *pages_dir, const char *filepath, char *out, size_t cap) {
    size_t plen = strlen(pages_dir);
    const char *rel = filepath + plen;
    while (*rel == '/') rel++;
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", rel);
    buf[strlen(buf) - lyn_source_end(buf)] = '\0';

    LynBuf rb; lynbuf_init(&rb);
    char *p = buf;
    while (p && *p) {
        char *sl = strchr(p, '/');
        if (sl) *sl = '\0';
        if (lyn_strcasecmp(p, "index") != 0) {
            lynbuf_putc(&rb, '/');
            if (p[0] == '[' || p[0] == '{') lynbuf_puts(&rb, p);
            else for (char *q = p; *q; q++) lynbuf_putc(&rb, (char)tolower((unsigned char)*q));
        }
        p = sl ? sl + 1 : NULL;
    }
    if (rb.len == 0) lynbuf_putc(&rb, '/');
    snprintf(out, cap, "%s", rb.data);
    lynbuf_free(&rb);
}

static bool route_is_dynamic(const char *path) {
    return strchr(path, ':') != NULL || strchr(path, '[') != NULL || strchr(path, '{') != NULL;
}

static int route_priority_cmp(const void *a, const void *b) {
    const LynVal *ra = *(const LynVal *const *)a;
    const LynVal *rb = *(const LynVal *const *)b;
    const char *pa = lyn_obj_get_str(ra, "path", "");
    const char *pb = lyn_obj_get_str(rb, "path", "");
    bool da = route_is_dynamic(pa), db = route_is_dynamic(pb);
    if (da != db) return da ? 1 : -1;
    return strcmp(pa, pb);
}

static char *mask_message(const void *env, const char *text) { return lyn_mask_message((const LynEnv *)env, text); }

static void db_table_live_hook(const char *table, bool is_write, void *ud) {
    LynApp *app = (LynApp *)ud;
    if (is_write && app) {
        char ch[96];
        snprintf(ch, sizeof(ch), "table:%s", table);
        LynVal *ev = lyn_obj();
        lyn_obj_set_str(ev, "table", table);
        lyn_live_emit(&app->live, ch, ev);
        lyn_free(ev);
    }
}

static void add_error(LynVal *errors, const char *code, const char *file, int64_t line, const char *msg) {
    LynVal *e = lyn_obj();
    lyn_obj_set_str(e, "code", code);
    if (file && *file) { lyn_obj_set_str(e, "file", file); lyn_obj_set_int(e, "line", line); }
    lyn_obj_set_str(e, "message", msg);
    lyn_arr_push(errors, e);
}

#if defined(__APPLE__)
#define LIB_EXT "dylib"
#else
#define LIB_EXT "so"
#endif

/* The platform (Lyn for Roc) is in this program; the compiler of Roc gets it as files */
/* Whether it was written: not when the file has this already */
static bool write_if_new(const char *path, const void *data, size_t len) {
    size_t n = 0;
    char *old = lyn_read_file_alloc(path, &n);
    bool other = !old || n != len || memcmp(old, data, len) != 0;
    if (other) lyn_write_file_atomic(path, data, len, 0644);
    free(old);
    return other;
}
static const char *roc_target(void) {
#if defined(__APPLE__)
#if defined(__aarch64__)
    return "arm64mac";
#else
    return "x64mac";
#endif
#elif defined(__aarch64__)
    return "arm64glibc";
#else
    return "x64glibc";
#endif
}
bool lyn_write_platform(const char *dir, LynBuf *hash) {
    char path[PATH_MAX + 128];
    snprintf(path, sizeof(path), "%s/targets/%s", dir, roc_target());
    if (!lyn_mkdir_p(path)) return false;
    for (const LynRuntimeFile *f = lyn_runtime_files; f->name; f++) {
        bool bridge = strcmp(f->name, "bridge.o") == 0;
        if (!bridge && strncmp(f->name, "platform/", 9) != 0) continue;
        if (bridge) snprintf(path, sizeof(path), "%s/targets/%s/bridge.o", dir, roc_target());
        else snprintf(path, sizeof(path), "%s/%s", dir, f->name + 9);
        write_if_new(path, f->data, f->len);
        if (hash) lynbuf_append(hash, (const char *)f->data, f->len);
    }
    return true;
}

/* roc makes a library of the app; opt: "dev" (at once) or "size" (for production) */
static bool build_library(LynApp *app, const char *gen_dir, const char *hash, const char *opt, LynCompileResult *const *res, const char *const *paths, size_t n,
                          char *out_path, size_t cap, LynVal *errors) {
    char dir[PATH_MAX + 32], tmp[PATH_MAX + 100], out[PATH_MAX + 120], o[40], in[PATH_MAX + 32];
    if (snprintf(dir, sizeof(dir), "%s/bin", app->paths->cache) >= (int)sizeof(dir)) return false;
    lyn_mkdir_p(dir);
    snprintf(out_path, cap, "%s/app_%.16s_%s." LIB_EXT, dir, hash, opt);
    if (access(out_path, R_OK) == 0) return true;
    snprintf(tmp, sizeof(tmp), "%s/new_%d_%.16s." LIB_EXT, dir, (int)getpid(), hash);
    snprintf(out, sizeof(out), "--output=%s", strrchr(tmp, '/') + 1); /* the library remembers this name: no folder of this computer in it */
    snprintf(o, sizeof(o), "--opt=%s", opt);
    snprintf(in, sizeof(in), "%s/main.roc", gen_dir);
    char *argv[] = {(char *)lyn_roc_bin(), "build", o, out, in, NULL};
    LynBuf said; lynbuf_init(&said);
    lynbuf_puts(&said, "");
    bool ok = lyn_run_tool(dir, argv, &said);
    /* roc makes a library also when something is wrong in the app; that would only show when it runs */
    if (lyn_roc_errors(said.data, res, paths, n, errors)) ok = false;
    else if (access(tmp, R_OK) == 0) ok = true; /* roc ends with 2 after a warning */
    else { ok = false; add_error(errors, "ROC", NULL, 0, said.data); }
    if (ok && rename(tmp, out_path) != 0) { ok = false; add_error(errors, "FILE", out_path, 0, "This file can't be written"); }
    if (!ok) unlink(tmp);
    lynbuf_free(&said);
    return ok;
}

/* Builds that weren't started for a week, and files that a killed process left */
static void clean_cache(const char *cache) {
    char dir[PATH_MAX];
    if (snprintf(dir, sizeof(dir), "%s/bin", cache) >= (int)sizeof(dir)) return;
    DIR *dp = opendir(dir);
    if (!dp) return;
    time_t now = time(NULL);
    struct dirent *de;
    while ((de = readdir(dp))) {
        if (strncmp(de->d_name, "app_", 4) != 0 && strncmp(de->d_name, "new_", 4) != 0) continue;
        char p[PATH_MAX + 300];
        struct stat st;
        snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
        if (lstat(p, &st) == 0 && S_ISREG(st.st_mode) && now - st.st_mtime > 7 * 86400) unlink(p);
    }
    closedir(dp);
}

static bool under(const char *dir, const char *path) { size_t n = strlen(dir); return strncmp(path, dir, n) == 0 && path[n] == '/'; }

/* What find_pages finds: the routes, the layout and the "not found" page */
typedef struct { LynVal *routes; char **layout, **notfound; const char *layout_file, *notfound_file; } Pages;

/* Do the two answer at the same addresses? /x/[id] and /x/[slug] do; /x/[id] and /x/[...rest] don't */
static bool same_addresses(const char *a, const char *b) {
    while (*a && *b) {
        if (strchr("[{", *a) && strchr("[{", *b) && strncmp(a + 1, "...", 3) != 0 && strncmp(b + 1, "...", 3) != 0) {
            a += strcspn(a, "]}/");
            b += strcspn(b, "]}/");
            if (strchr("]}", *a) && strchr("]}", *b) && *a && *b) { a++; b++; }
        } else if (*a++ != *b++) return false;
    }
    return *a == *b;
}

static void add_route(Pages *app, const LynVal *comp, const char *path, LynVal *errors) {
    for (size_t i = 0; i < lyn_arr_len(app->routes); i++) {
        const LynVal *r = lyn_arr_get(app->routes, i);
        if (!same_addresses(lyn_obj_get_str(r, "path", ""), path)) continue;
        char msg[PATH_MAX + 1300];
        snprintf(msg, sizeof(msg), "%.600s (%s) already answers at %.600s", lyn_obj_get_str(r, "component", ""), lyn_obj_get_str(r, "file", ""), lyn_obj_get_str(r, "path", ""));
        add_error(errors, "DUPLICATE", lyn_obj_get_str(comp, "file", ""), lyn_obj_get_int(comp, "line", 1), msg);
        return;
    }
    LynVal *r = lyn_obj();
    lyn_obj_set_str(r, "path", path);
    lyn_obj_set_str(r, "component", lyn_obj_get_str(comp, "name", ""));
    lyn_obj_set_str(r, "file", lyn_obj_get_str(comp, "file", ""));
    lyn_arr_push(app->routes, r);
}

static void one_only(char **slot, const char **file, const LynVal *comp, const char *what, LynVal *errors) {
    const char *name = lyn_obj_get_str(comp, "name", "");
    if (*slot && strcmp(*slot, name) != 0) {
        char msg[PATH_MAX + 1300];
        snprintf(msg, sizeof(msg), "%.600s (%s) and %.600s are both the %s of this app. There can be one", *slot, *file, name, what);
        add_error(errors, "DUPLICATE", lyn_obj_get_str(comp, "file", ""), lyn_obj_get_int(comp, "line", 1), msg);
        return;
    }
    free(*slot);
    *slot = lyn_strdup(name);
    *file = lyn_obj_get_str(comp, "file", "");
}

/* Which address, layout and "not found" page the components of one file are */
static void find_pages(Pages *app, const char *pages_dir, const char *file, const LynVal *comps, LynVal *errors) {
    const char *base = strrchr(file, '/');
    base = base ? base + 1 : file;
    char stem[300];
    snprintf(stem, sizeof(stem), "%.*s", (int)(strlen(base) - lyn_source_end(base)), base);
    bool routed = false;
    for (size_t k = 0; k < lyn_arr_len(comps); k++) routed = routed || lyn_obj_has(lyn_obj_get(lyn_arr_get(comps, k), "annotations"), "Page");
    for (size_t k = 0; k < lyn_arr_len(comps); k++) {
        const LynVal *cm = lyn_arr_get(comps, k), *anns = lyn_obj_get(cm, "annotations");
        const char *name = lyn_obj_get_str(cm, "short", "");
        bool page = *pages_dir && under(pages_dir, file) && k == 0;
        if (lyn_obj_has(anns, "Layout") || lyn_strcasecmp(name, "Layout") == 0 || (page && lyn_strcasecmp(stem, "layout") == 0)) one_only(app->layout, &app->layout_file, cm, "layout", errors);
        else if (lyn_obj_has(anns, "NotFound") || lyn_strcasecmp(name, "NotFound") == 0 || (page && (lyn_strcasecmp(stem, "notfound") == 0 || lyn_strcasecmp(stem, "not_found") == 0)))
            one_only(app->notfound, &app->notfound_file, cm, "page for wrong addresses", errors);
        else if (lyn_obj_has(anns, "Page")) add_route(app, cm, lyn_as_str(lyn_arr_get(lyn_obj_get(lyn_obj_get(anns, "Page"), "_args"), 0), "/"), errors);
        else if (page && !routed) {
            char path[512];
            file_to_route(pages_dir, file, path, sizeof(path));
            add_route(app, cm, path, errors);
        }
    }
}

static int by_file_line(const void *a, const void *b) {
    const LynVal *x = *(const LynVal *const *)a, *y = *(const LynVal *const *)b;
    int c = strcmp(lyn_obj_get_str(x, "file", ""), lyn_obj_get_str(y, "file", ""));
    return c ? c : (int)(lyn_obj_get_int(x, "line", 0) - lyn_obj_get_int(y, "line", 0));
}
static int by_id(const void *a, const void *b) {
    return strcmp(lyn_obj_get_str(*(const LynVal *const *)a, "id", ""), lyn_obj_get_str(*(const LynVal *const *)b, "id", ""));
}

LynVal *lyn_app_graph(const char *root_dir, const LynVal *config) {
    LynVal *list_of = lyn_arr();
    LynPaths *pp = paths_of(root_dir, config, false);
    lyn_project_sources(pp, list_of);
    size_t n = lyn_arr_len(list_of);
    const char **paths = (const char **)calloc(n + 1, sizeof(char *));
    for (size_t i = 0; i < n; i++) paths[i] = lyn_as_str(lyn_arr_get(list_of, i), "");
    LynVal *g = lyn_graph_files(root_dir, paths, n);
    const LynVal *files = lyn_obj_get(g, "files");

    /* Pages, the layout and the page for wrong addresses, found as the app finds them when it starts */
    const char *pages_dir = pp->pages;
    LynApp app;
    memset(&app, 0, sizeof(app));
    app.routes = lyn_arr();
    Pages found = {app.routes, &app.layout_comp, &app.notfound_comp, "", ""};
    LynVal *ignored = lyn_arr();
    for (size_t i = 0; i < n; i++) { /* as in the compiled app: name is the name with its module */
        const LynVal *list = lyn_arr_get(files, i);
        LynVal *as = lyn_arr();
        for (size_t k = 0; k < lyn_arr_len(list); k++) {
            const LynVal *c = lyn_arr_get(list, k);
            LynVal *x = lyn_obj();
            lyn_obj_set_str(x, "name", lyn_obj_get_str(c, "id", ""));
            lyn_obj_set_str(x, "short", lyn_obj_get_str(c, "name", ""));
            lyn_obj_set_str(x, "file", paths[i]);
            lyn_obj_set_int(x, "line", lyn_obj_get_int(c, "line", 0));
            lyn_obj_set(x, "annotations", lyn_clone(lyn_obj_get(c, "annotations")));
            lyn_arr_push(as, x);
        }
        find_pages(&found, pages_dir, paths[i], as, ignored);
        lyn_free(as);
    }
    LynVal *route_of = lyn_obj();
    for (size_t i = 0; i < lyn_arr_len(app.routes); i++) {
        const LynVal *r = lyn_arr_get(app.routes, i);
        lyn_obj_set_str(route_of, lyn_obj_get_str(r, "component", ""), lyn_obj_get_str(r, "path", "/"));
    }

    LynVal *comps = lyn_arr();
    for (size_t i = 0; i < n; i++) {
        const LynVal *list = lyn_arr_get(files, i);
        for (size_t k = 0; k < lyn_arr_len(list); k++) {
            LynVal *c = lyn_clone(lyn_arr_get(list, k));
            const char *id = lyn_obj_get_str(c, "id", "");
            bool layout = app.layout_comp && strcmp(id, app.layout_comp) == 0;
            bool notfound = app.notfound_comp && strcmp(id, app.notfound_comp) == 0;
            bool page = lyn_obj_has(route_of, id) || notfound;
            lyn_obj_set_str(c, "kind", layout ? "layout" : page ? "page" : "component");
            if (lyn_obj_has(route_of, id)) lyn_obj_set_str(c, "route", lyn_obj_get_str(route_of, id, "/"));
            if (page && app.layout_comp && !lyn_obj_has(lyn_obj_get(c, "annotations"), "NoLayout")) {
                LynVal *ls = lyn_arr();
                lyn_arr_push(ls, lyn_str(app.layout_comp));
                lyn_obj_set(c, "layouts", ls);
            }
            lyn_obj_del(c, "annotations");
            lyn_arr_push(comps, c);
        }
    }
    if (comps->u.a.len > 1) qsort(comps->u.a.items, comps->u.a.len, sizeof(LynVal *), by_file_line);
    LynVal *ctxs = lyn_arr();
    const LynVal *by = lyn_obj_get(g, "contexts");
    for (size_t i = 0; by && i < by->u.o.len; i++) lyn_arr_push(ctxs, lyn_clone(by->u.o.entries[i].val));
    if (ctxs->u.a.len > 1) qsort(ctxs->u.a.items, ctxs->u.a.len, sizeof(LynVal *), by_id);

    LynVal *out = lyn_obj();
    lyn_obj_set(out, "components", comps);
    lyn_obj_set(out, "contexts", ctxs);
    lyn_obj_set(out, "problems", lyn_clone(lyn_obj_get(g, "problems")));
    lyn_free(g); lyn_free(route_of); lyn_free(ignored); lyn_free(app.routes);
    free(app.layout_comp); free(app.notfound_comp);
    free(paths); free(pp); lyn_free(list_of);
    return out;
}

#define EACH(list) for (size_t k = 0; k < lyn_arr_len(list); k++)
#define S(o, key) lyn_obj_get_str(o, key, "")
/* What one file has goes to where the server looks for it */
static void add_file(LynApp *app, Pages *found, const char *pages_dir, const char *path, const LynVal *ast, LynVal *errors) {
    const LynVal *comps = lyn_obj_get(ast, "components"), *fns = lyn_obj_get(ast, "functions"), *l = lyn_obj_get(ast, "endpoints");
    EACH(comps) {
        const LynVal *c = lyn_arr_get(comps, k);
        lyn_obj_set(app->components, S(c, "name"), lyn_clone(c));
        if (lyn_obj_get_bool(c, "is_reactive", false)) lyn_obj_set(app->comp_js, S(c, "name"), lyn_clone(c));
    }
    if (found) find_pages(found, pages_dir, path, comps, errors);
    EACH(fns) {
        const LynVal *f = lyn_arr_get(fns, k);
        lyn_obj_set(app->functions, S(f, "name"), lyn_clone(f));
        if (lyn_obj_get_bool(f, "browser", false)) lyn_obj_set_str(app->rpc, S(f, "wire"), S(f, "name"));
    }
    EACH(l) lyn_arr_push(app->endpoints, lyn_clone(lyn_arr_get(l, k)));
    l = lyn_obj_get(ast, "inits");
    EACH(l) lyn_arr_push(app->inits, lyn_str(S(lyn_arr_get(l, k), "name")));
    l = lyn_obj_get(ast, "jobs");
    EACH(l) lyn_obj_set_str(app->jobs, S(lyn_arr_get(l, k), "type"), S(lyn_arr_get(l, k), "fn"));
    l = lyn_obj_get(ast, "scheduled");
    EACH(l) {
        const LynVal *x = lyn_arr_get(l, k);
        lyn_schedule_add(&app->schedule, S(x, "fn"), S(x, "cron"));
        if (lyn_obj_has(x, "problem")) fprintf(stderr, "[lyn] %s:%lld: %s\n", lyn_paths_rel(app->paths, S(x, "file")), (long long)lyn_obj_get_int(x, "line", 1), S(x, "problem"));
    }
    l = lyn_obj_get(ast, "admin");
    EACH(l) lyn_arr_push(app->admin_items, lyn_clone(lyn_arr_get(l, k)));
    l = lyn_obj_get(ast, "permissionUses");
    EACH(l) lyn_arr_push(app->permission_uses, lyn_clone(lyn_arr_get(l, k)));
    l = lyn_obj_get(ast, "permissions");
    EACH(l) {
        const LynVal *x = lyn_arr_get(l, k);
        const char *key = lyn_as_str(lyn_arr_get(lyn_obj_get(x, "_args"), 0), "");
        if (*key && app->perms) lyn_perms_define_perm(app->perms, key, lyn_obj_get_str(x, "group", "General"), lyn_obj_get_str(x, "label", key));
    }
}

bool (*lyn_app_before_load)(const char *root_dir, char *why, size_t cap);

static bool open_library(LynApp *app, const char *lib, LynVal *errors) {
    char why[700];
    if (lyn_app_before_load && !lyn_app_before_load(app->root_dir, why, sizeof(why))) { add_error(errors, "LOAD", NULL, 0, why); return false; }
    app->roc = lyn_roc_open(lib, why, sizeof(why));
    if (!app->roc) { add_error(errors, "LINK", NULL, 0, why); return false; }
    return true;
}

/* An app that `lynroc build` made: app.json says what is in it, app.dylib or app.so is it */
static bool load_built(LynApp *app, const char *json, LynVal *errors) {
    char lib[PATH_MAX + 32];
    char *raw = lyn_read_file_alloc(json, NULL);
    app->manifest = raw ? lyn_json_parse(raw, NULL, 0) : NULL;
    free(raw);
    const LynVal *files = lyn_obj_get(app->manifest, "files");
    if (!files || files->type != LYN_ARR) { add_error(errors, "FILE", json, 1, "This file can't be read. Build the app again"); return false; }
    if (strcmp(lyn_obj_get_str(app->manifest, "lyn", ""), LYN_ROC_VERSION) != 0) { add_error(errors, "FILE", json, 1, "This app was built with another version of Lyn Roc. Build it again"); return false; }
    app->built = true;
    EACH(files) add_file(app, NULL, "", "", lyn_arr_get(files, k), errors);
    /* where the pages are was found out when it was built */
    lyn_free(app->routes);
    app->routes = lyn_clone(lyn_obj_get(app->manifest, "routes"));
    const char *l = lyn_obj_get_str(app->manifest, "layout", ""), *nf = lyn_obj_get_str(app->manifest, "notfound", "");
    app->layout_comp = *l ? lyn_strdup(l) : NULL;
    app->notfound_comp = *nf ? lyn_strdup(nf) : NULL;
    snprintf(app->code_version, sizeof(app->code_version), "%s", lyn_obj_get_str(app->manifest, "version", "built"));
    snprintf(lib, sizeof(lib), "%s/app." LIB_EXT, app->root_dir);
    return open_library(app, lib, errors);
}

/* opt: "dev" or "size"; lib_out gets the library, manifest_out what is in it */
static bool compile_app(LynApp *app, const char *opt, bool load, char *lib_out, size_t lib_cap, LynVal **manifest_out, LynVal *errors) {
    char gen_dir[PATH_MAX], path[PATH_MAX + 200], lib[PATH_MAX + 200];
    struct timespec t0, t1;
    size_t made = 0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    if (strlen(app->root_dir) > PATH_MAX - 300 || strlen(app->paths->cache) > PATH_MAX - 300) { add_error(errors, "FILE", NULL, 0, "The path of this folder is too long"); return false; }
    snprintf(gen_dir, sizeof(gen_dir), "%s/gen", app->paths->cache);
    lyn_mkdir_p(gen_dir);

    LynVal *found = lyn_arr();
    lyn_project_sources(app->paths, found);
    size_t n = lyn_arr_len(found);
    const char **paths = (const char **)calloc(n + 1, sizeof(char *));
    for (size_t i = 0; i < n; i++) paths[i] = lyn_as_str(lyn_arr_get(found, i), "");
    char *main_src = NULL;
    lyn_compiler_pages(app->paths->pages);
    LynCompileResult **res = lyn_compile_files(app->root_dir, paths, NULL, n, "../platform/main.roc", &main_src);

    Pages pages = {app->routes, &app->layout_comp, &app->notfound_comp, "", ""};
    LynBuf in; lynbuf_init(&in); /* what goes into the library */
    lynbuf_puts(&in, LYN_ROC_VERSION "\n");
    lynbuf_puts(&in, lyn_roc_bin());
    snprintf(path, sizeof(path), "%s/platform", app->paths->cache);
    if (!lyn_write_platform(path, &in)) add_error(errors, "FILE", path, 0, "This folder can't be written");
    LynVal *files = lyn_arr();
    for (size_t i = 0; i < n; i++) {
        EACH(res[i]->errors) lyn_arr_push(errors, lyn_clone(lyn_arr_get(res[i]->errors, k)));
        lynbuf_puts(&in, res[i]->roc_src);
        lynbuf_puts(&in, res[i]->js_src);
        add_file(app, &pages, app->paths->pages, paths[i], res[i]->ast, errors);
        lyn_arr_push(files, lyn_clone(res[i]->ast));
    }
    if (n == 0) add_error(errors, "FILE", app->root_dir, 0, "There is no " LYN_EXT " or " LYN_EXT_SHORT " file in this project");
    lynbuf_puts(&in, main_src);
    if (app->routes->u.a.len > 1) qsort(app->routes->u.a.items, app->routes->u.a.len, sizeof(LynVal *), route_priority_cmp);
    char hash[65];
    lyn_sha256_hex((const uint8_t *)in.data, in.len, hash);
    lynbuf_free(&in);
    memcpy(app->code_version, hash, 16);
    app->code_version[16] = '\0';

    bool ok = lyn_arr_len(errors) == 0;
    if (ok) { /* modules of files that are gone would only confuse */
        DIR *dp = opendir(gen_dir);
        struct dirent *de;
        while (dp && (de = readdir(dp))) {
            const char *dot = strrchr(de->d_name, '.');
            bool keep = !dot || strcmp(dot, ".roc") != 0 || strcmp(de->d_name, "main.roc") == 0;
            for (size_t i = 0; i < n && !keep; i++) keep = strlen(res[i]->module) == (size_t)(dot - de->d_name) && strncmp(res[i]->module, de->d_name, (size_t)(dot - de->d_name)) == 0;
            if (!keep && snprintf(path, sizeof(path), "%s/%s", gen_dir, de->d_name) < (int)sizeof(path)) unlink(path);
        }
        if (dp) closedir(dp);
        for (size_t i = 0; i < n; i++) { snprintf(path, sizeof(path), "%s/%s.roc", gen_dir, res[i]->module); made += write_if_new(path, res[i]->roc_src, strlen(res[i]->roc_src)); }
        snprintf(path, sizeof(path), "%s/main.roc", gen_dir);
        write_if_new(path, main_src, strlen(main_src));
        ok = build_library(app, gen_dir, hash, opt, res, paths, n, lib, sizeof(lib), errors);
    }
    if (ok) {
        utimensat(AT_FDCWD, lib, NULL, 0); /* it is in use, however long ago it was made */
        clean_cache(app->paths->cache);
    }
    if (ok && load) ok = open_library(app, lib, errors);
    if (ok && lib_out) snprintf(lib_out, lib_cap, "%s", lib);
    if (ok && manifest_out) {
        LynVal *m = lyn_obj();
        lyn_obj_set_str(m, "lyn", LYN_ROC_VERSION);
        lyn_obj_set_str(m, "version", app->code_version);
        lyn_obj_set(m, "routes", lyn_clone(app->routes));
        lyn_obj_set_str(m, "layout", app->layout_comp ? app->layout_comp : "");
        lyn_obj_set_str(m, "notfound", app->notfound_comp ? app->notfound_comp : "");
        lyn_obj_set(m, "files", files);
        files = NULL;
        *manifest_out = m;
    }
    lyn_free(files);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    time_t now = time(NULL);
    struct tm tmv;
    char hms[16];
    localtime_r(&now, &tmv);
    strftime(hms, sizeof(hms), "%H:%M:%S", &tmv);
    double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    app->last_compile = lyn_obj();
    lyn_obj_set_double(app->last_compile, "durationMs", (double)(int64_t)(ms * 100 + 0.5) / 100);
    lyn_obj_set_int(app->last_compile, "compiledFiles", (int64_t)made);
    lyn_obj_set_int(app->last_compile, "totalFiles", (int64_t)n);
    lyn_obj_set_str(app->last_compile, "time", hms);
    lyn_obj_set_int(app->last_compile, "timestamp", (int64_t)now);
    for (size_t i = 0; i < n; i++) lyn_compile_free(res[i]);
    free(res);
    free(main_src);
    free(paths);
    lyn_free(found);
    return ok;
}

static bool built_file(const char *root, char *out, size_t cap) { return snprintf(out, cap, "%s/app.json", root) < (int)cap && access(out, R_OK) == 0; }

static void open_mailer(LynApp *app) {
    const char *driver = lyn_env_get(&app->env, "MAIL_DRIVER", lyn_env_is_prod(&app->env) ? "none" : "log");
    if (strcmp(driver, "smtp") == 0)
        lyn_mailer_init_smtp(&app->mailer, lyn_env_get(&app->env, "SMTP_HOST", "127.0.0.1"), atoi(lyn_env_get(&app->env, "SMTP_PORT", "25")));
    else if (strcmp(driver, "log") == 0) {
        lyn_mailer_init_log(&app->mailer, app->paths->mail_log);
    } else if (strcmp(driver, "fake") == 0) lyn_mailer_init_fake(&app->mailer); /* for tests: kept in memory, never sent */
    else {
        if (strcmp(driver, "none") != 0) fprintf(stderr, "[lyn] MAIL_DRIVER=%s isn't log, smtp, fake or none: no mail is sent\n", driver);
        lyn_mailer_init_none(&app->mailer);
    }
}

static void open_cache(LynApp *app) {
    const char *driver = lyn_env_get(&app->env, "CACHE_DRIVER", "memory");
    if (strcmp(driver, "file") == 0) lyn_cache_init_file(&app->cache, app->paths->file_cache);
    else if (strcmp(driver, "redis") == 0)
        lyn_cache_init_redis(&app->cache, lyn_env_get(&app->env, "REDIS_HOST", "127.0.0.1"), atoi(lyn_env_get(&app->env, "REDIS_PORT", "6379")));
    else {
        if (strcmp(driver, "memory") != 0) fprintf(stderr, "[lyn] CACHE_DRIVER=%s isn't memory, file or redis: memory is used\n", driver);
        lyn_cache_init_mem(&app->cache);
    }
}

/* check: only compile; no database is opened, nothing of the app runs */
static LynApp *new_app(const char *root_dir, bool check, LynVal *errors) {
    LynApp *app = (LynApp *)calloc(1, sizeof(LynApp));
    char path[PATH_MAX + 64];
    app->root_dir = realpath(root_dir, path) ? lyn_strdup(path) : lyn_strdup(root_dir);
    pthread_mutex_init(&app->mu, NULL);
    char why[256] = "";
    snprintf(path, sizeof(path), "%.*s/lyn.json", PATH_MAX - 16, app->root_dir);
    char *raw = lyn_read_file_alloc(path, NULL);
    if (raw) {
        const char *json = after_bom(raw);
        why[0] = '\0';
        app->config = lyn_json_parse(json, why, sizeof(why));
        if (!app->config || app->config->type != LYN_OBJ) add_error(errors, "CONFIG", path, 1, *why ? why : "lyn.json must hold an object {...}");
        else check_types(app->root_dir, app->config, json, check, errors);
        free(raw);
    }
    if (!app->config || app->config->type != LYN_OBJ) { lyn_free(app->config); app->config = lyn_obj(); }
    app->paths = paths_of(app->root_dir, app->config, true);
    if (app->paths->port < 0) app->paths->port = 8080; /* lynroc serve says so */
    lyn_env_init_in(&app->env, app->root_dir, app->paths->cache);
    if (!check && !lyn_env_validate_app_key(&app->env, why, sizeof(why))) add_error(errors, app->env.unreadable ? "ENV" : "APP_KEY", NULL, 0, why);

    /* "database" in lyn.json, else one in memory: sessions and the queue need one */
    if (!check && !app->paths->database[0]) app->db = lyn_db_open(":memory:");
    else if (!check && !is_address(lyn_obj_get_str(app->config, "database", lyn_obj_get_str(app->config, "db", "")))) {
        snprintf(path, sizeof(path), "%s", app->paths->database);
        char *sl = strrchr(path, '/');
        if (sl && sl != path) { *sl = '\0'; lyn_mkdir_p(path); *sl = '/'; }
        app->db = lyn_db_open(path);
        if (!app->db) {
            char msg[sizeof(path) + 64];
            snprintf(msg, sizeof(msg), "The database %s %s", path, is_dir(path) ? "can't be opened: it is a folder" : "can't be opened");
            add_error(errors, "DB", NULL, 0, msg);
        }
    }
    if (app->db) {
        app->db->log_queries = !lyn_env_is_prod(&app->env);
        app->db->mask = mask_message;
        app->db->mask_with = &app->env;
        lyn_session_ensure_schema(app->db);
        lyn_db_set_hook(app->db, db_table_live_hook, app);
    }
    app->perms = lyn_perms_create(app->db);
    lyn_rl_init(&app->rl);
    open_cache(app);
    if (!check) lyn_disk_init(&app->disk, app->paths->storage, lyn_env_app_key(&app->env));
    open_mailer(app);
    lyn_live_init(&app->live);
    lyn_queue_init(&app->queue, app->db, &app->live);
    lyn_schedule_init(&app->schedule);

    app->components    = lyn_obj();
    app->comp_js       = lyn_obj();
    app->functions     = lyn_obj();
    app->rpc           = lyn_obj();
    app->jobs          = lyn_obj();
    app->routes        = lyn_arr();
    app->endpoints     = lyn_arr();
    app->admin_items   = lyn_arr();
    app->admin_groups  = lyn_obj();
    app->permission_uses = lyn_arr();
    app->inits         = lyn_arr();
    app->profiler_reqs = lyn_arr();
    return app;
}

static LynApp *load_app(const char *root_dir, bool start, LynVal **errors_out) {
    LynVal *errors = lyn_arr();
    LynApp *app = new_app(root_dir, false, errors);
    char json[PATH_MAX + 32];
    bool ok = lyn_arr_len(errors) == 0;
    if (ok) ok = built_file(app->root_dir, json, sizeof(json)) ? load_built(app, json, errors) : compile_app(app, "dev", true, NULL, 0, NULL, errors);
    /* # @Init functions, one after the other; what one of them grants is what a role has */
    if (start && ok && app->perms) lyn_perms_begin_code(app->perms);
    for (size_t i = 0; start && ok && i < lyn_arr_len(app->inits); i++) {
        const char *name = lyn_as_str(lyn_arr_get(app->inits, i), "");
        LynReqCtx rc;
        LynVal *none = lyn_obj();
        lyn_req_init(&rc, app, none);
        lyn_roc_init(&rc, name);
        if (rc.err_status) {
            char msg[700];
            snprintf(msg, sizeof(msg), "%s, which runs at the start, ended: %s", name, rc.err_msg);
            add_error(errors, "INIT", NULL, 0, msg);
            ok = false;
        }
        lyn_req_free(&rc);
        lyn_free(none);
    }
    if (start && ok && app->perms) lyn_perms_end_code(app->perms);
    if (!ok) {
        if (errors_out) *errors_out = errors; else lyn_free(errors);
        lyn_app_free(app);
        return NULL;
    }

    if (errors_out) *errors_out = errors; else lyn_free(errors);
    return app;
}

LynApp *lyn_app_load(const char *root_dir, LynVal **errors_out) { return load_app(root_dir, true, errors_out); }
LynApp *lyn_app_open(const char *root_dir, LynVal **errors_out) { return load_app(root_dir, false, errors_out); }

bool lyn_app_check(const char *root_dir, LynVal **errors_out) {
    LynVal *errors = lyn_arr();
    LynApp *app = new_app(root_dir, true, errors);
    bool ok = compile_app(app, "dev", false, NULL, 0, NULL, errors) && lyn_arr_len(errors) == 0;
    lyn_app_free(app);
    if (errors_out) *errors_out = errors; else lyn_free(errors);
    return ok;
}

static bool copy_file(const char *from, const char *to, int mode) {
    size_t n = 0;
    char *t = lyn_read_file_alloc(from, &n);
    bool ok = t && lyn_write_file_atomic(to, t, n, mode);
    free(t);
    return ok;
}
/* Everything in a folder but what starts with a point: .env stays where it is */
static bool copy_tree(const char *from, const char *to, int depth) {
    DIR *dp = depth < 20 ? opendir(from) : NULL;
    if (!dp) return false;
    lyn_mkdir_p(to);
    bool ok = true;
    struct dirent *de;
    while ((de = readdir(dp))) {
        char a[PATH_MAX], b[PATH_MAX];
        struct stat st;
        if (de->d_name[0] == '.') continue;
        if (snprintf(a, sizeof(a), "%s/%s", from, de->d_name) >= (int)sizeof(a) || snprintf(b, sizeof(b), "%s/%s", to, de->d_name) >= (int)sizeof(b)) { ok = false; continue; }
        if (lstat(a, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) ok = copy_tree(a, b, depth + 1) && ok;
        else if (S_ISREG(st.st_mode)) ok = copy_file(a, b, 0644) && ok;
    }
    closedir(dp);
    return ok;
}

bool lyn_self_path(char *out, size_t cap) {
#if defined(__APPLE__)
    char raw[PATH_MAX];
    uint32_t room = sizeof(raw);
    if (_NSGetExecutablePath(raw, &room) != 0) return false;
#else
    char raw[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", raw, sizeof(raw) - 1);
    if (n <= 0) return false;
    raw[n] = '\0';
#endif
    char real[PATH_MAX];
    if (!realpath(raw, real)) return false;
    return snprintf(out, cap, "%s", real) < (int)cap;
}

/* The app as a folder that runs without Roc and without its source: this program as "app", the library, what is in
 * it, lyn.json, the public files and the migrations. No .env: keys are given to the program where it runs. */
bool lyn_app_build(const char *root_dir, const char *out_dir, LynVal **errors_out) {
    LynVal *errors = lyn_arr(), *manifest = NULL;
    LynApp *app = new_app(root_dir, true, errors);
    char lib[PATH_MAX + 200], a[PATH_MAX + 300], b[PATH_MAX + 300];
    char at[PATH_MAX], own[PATH_MAX + 16];
    if (realpath(out_dir, at) && app->root_dir) {
        snprintf(own, sizeof(own), "%s/ui", at);
        struct stat us;
        if (strcmp(at, app->root_dir) == 0 || stat(own, &us) == 0) add_error(errors, "FILE", NULL, 0, "The build goes into a folder of its own, and this one holds the app: --out build");
    }
    bool ok = lyn_arr_len(errors) == 0 && compile_app(app, "size", false, lib, sizeof(lib), &manifest, errors) && lyn_arr_len(errors) == 0;
    if (ok) {
        struct stat st;
        const char *bad = NULL;
        lyn_mkdir_p(out_dir);
        if (!lyn_self_path(a, sizeof(a)) || snprintf(b, sizeof(b), "%s/app", out_dir) >= (int)sizeof(b) || !copy_file(a, b, 0755)) bad = b;
        if (!bad && (snprintf(b, sizeof(b), "%s/app." LIB_EXT, out_dir) >= (int)sizeof(b) || !copy_file(lib, b, 0755))) bad = b;
        char *j = lyn_json_stringify(manifest);
        snprintf(b, sizeof(b), "%s/app.json", out_dir);
        if (!bad && !lyn_write_file_atomic(b, j, strlen(j), 0644)) bad = b;
        free(j);
        lyn_obj_set_str(app->config, "public", "public"); /* where they are in the build */
        lyn_obj_set_str(app->config, "migrations", "database/migrations");
        lyn_obj_del(app->config, "cache");
        char *cfg = lyn_json_stringify(app->config);
        snprintf(b, sizeof(b), "%s/lyn.json", out_dir);
        if (!bad && !lyn_write_file_atomic(b, cfg, strlen(cfg), 0644)) bad = b;
        free(cfg);
        const char *const DIRS[][2] = {{app->paths->public_dir, "public"}, {app->paths->migrations, "database/migrations"}, {NULL, NULL}};
        for (int i = 0; DIRS[i][0] && !bad; i++) {
            snprintf(a, sizeof(a), "%s", DIRS[i][0]);
            snprintf(b, sizeof(b), "%s/%s", out_dir, DIRS[i][1]);
            if (stat(a, &st) == 0 && S_ISDIR(st.st_mode) && !copy_tree(a, b, 0)) bad = b;
        }
        if (bad) { char msg[PATH_MAX + 340]; snprintf(msg, sizeof(msg), "%s can't be written", bad); add_error(errors, "FILE", NULL, 0, msg); ok = false; }
    }
    lyn_free(manifest);
    lyn_app_free(app);
    if (errors_out) *errors_out = errors; else lyn_free(errors);
    return ok;
}

/* Development: an app that doesn't compile. Every page shows the errors, and reloads when a file changes. */
LynApp *lyn_app_broken(const char *root_dir, const LynVal *errors) {
    LynVal *known = lyn_arr();
    LynApp *app = new_app(root_dir, true, known);
    lyn_free(known);
    LynBuf b, text;
    lynbuf_init(&b);
    lynbuf_init(&text);
    lynbuf_puts(&b, "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\" /><title>Lyn error</title>" /* (an open page shows the text over itself, not this title: runtime/dist/hmr.js) */
                    "<meta name=\"lyn-hmr\" content=\"/_lyn/hmr\" /></head><body style=\"font-family:system-ui;margin:40px\">"
                    "<h1>This app doesn't compile</h1><pre style=\"white-space:pre-wrap\">");
    for (size_t i = 0; i < lyn_arr_len(errors); i++) {
        const LynVal *e = lyn_arr_get(errors, i);
        const char *file = lyn_obj_get_str(e, "file", "");
        if (*file) lynbuf_appendf(&text, "%s:%lld: ", file, (long long)lyn_obj_get_int(e, "line", 1));
        lynbuf_appendf(&text, "%s\n", lyn_obj_get_str(e, "message", ""));
    }
    app->error_text = lyn_mask_secrets(&app->env, text.data ? text.data : ""); /* (a source file can hold a password) */
    lynbuf_free(&text);
    lyn_html_escape_into(app->error_text, strlen(app->error_text), &b);
    lynbuf_puts(&b, "</pre>");
    static const char *const JS[] = {"lyn.js", "nav.js", "hmr.js", NULL};
    for (int i = 0; JS[i]; i++) lynbuf_appendf(&b, "<script src=\"/_lyn/assets/%s?v=%s\" data-lyn-runtime></script>", JS[i], lyn_runtime_version());
    lynbuf_puts(&b, "</body></html>\n");
    char hash[65];
    lyn_sha256_hex((const uint8_t *)b.data, b.len, hash);
    memcpy(app->code_version, hash, 16);
    app->error_page = lynbuf_steal(&b);
    return app;
}

void lyn_app_free(LynApp *app) {
    if (!app) return;
    lyn_roc_close(app->roc);
    lyn_free(app->manifest);
    lyn_free(app->inits);
    lyn_queue_free(&app->queue);
    lyn_perms_free(app->perms);
    lyn_db_close(app->db);
    lyn_env_free(&app->env);
    lyn_rl_free(&app->rl);
    lyn_cache_free(&app->cache);
    lyn_disk_free(&app->disk);
    lyn_mailer_free(&app->mailer);
    lyn_live_free(&app->live);
    lyn_schedule_free(&app->schedule);
    lyn_free(app->config);
    free(app->paths);
    lyn_free(app->last_compile);
    pthread_mutex_destroy(&app->mu);
    lyn_free(app->components);
    lyn_free(app->comp_js);
    lyn_free(app->functions);
    lyn_free(app->rpc);
    lyn_free(app->jobs);
    lyn_free(app->routes);
    lyn_free(app->endpoints);
    lyn_free(app->admin_items);
    lyn_free(app->admin_groups);
    lyn_free(app->permission_uses);
    lyn_free(app->profiler_reqs);
    free(app->layout_comp);
    free(app->notfound_comp);
    free(app->error_page);
    free(app->error_text);
    free(app->root_dir);
    free(app);
}

static bool delete_tree(const char *path, int depth) {
    struct stat st;
    if (lstat(path, &st) != 0) return errno == ENOENT;
    if (!S_ISDIR(st.st_mode)) return unlink(path) == 0;
    DIR *dp = depth < 20 ? opendir(path) : NULL;
    if (!dp) return false;
    bool ok = true;
    struct dirent *de;
    while ((de = readdir(dp))) {
        char p[PATH_MAX];
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        ok = snprintf(p, sizeof(p), "%s/%s", path, de->d_name) < (int)sizeof(p) && delete_tree(p, depth + 1) && ok;
    }
    closedir(dp);
    return rmdir(path) == 0 && ok;
}

bool lyn_delete_tree(const char *path) { return delete_tree(path, 0); }

bool lyn_app_clear(const char *root_dir) {
    char root[PATH_MAX], p[PATH_MAX + 300];
    if (!realpath(root_dir, root)) return false;
    LynPaths *pp = paths_of(root, NULL, false);
    bool ok = true;
    const char *base = strrchr(pp->cache, '/');
    if (base && strcmp(base, "/.lyn-cache") == 0 && under(root, pp->cache)) ok = delete_tree(pp->cache, 0);
    else { /* a folder that lyn.json names may have other things in it: only what Lyn made goes */
        static const char *const OURS[] = {"bin", "gen", "platform", "data", "studio-demos", NULL};
        for (int i = 0; OURS[i]; i++) {
            snprintf(p, sizeof(p), "%s/%s", pp->cache, OURS[i]);
            ok = delete_tree(p, 0) && ok;
        }
    }
    free(pp);
    return ok;
}

static int most_errors_first(const void *a, const void *b) {
    const LynVal *x = *(LynVal *const *)a, *y = *(LynVal *const *)b;
    int64_t n = lyn_obj_get_int(y, "errors", 0) - lyn_obj_get_int(x, "errors", 0);
    return n ? (n > 0 ? 1 : -1) : strcmp(lyn_obj_get_str(x, "file", ""), lyn_obj_get_str(y, "file", ""));
}

LynVal *lyn_project_check(const char *root_dir) {
    LynPaths *pp = paths_of(root_dir, NULL, false);
    LynVal *list = lyn_arr(), *found = NULL, *problems = lyn_arr();
    lyn_project_sources(pp, list);
    size_t n = lyn_arr_len(list);
    lyn_app_check(root_dir, &found);
    for (size_t k = 0; k < lyn_arr_len(found); k++) {
        const LynVal *e = lyn_arr_get(found, k);
        LynVal *o = lyn_obj();
        lyn_obj_set_str(o, "message", lyn_obj_get_str(e, "message", ""));
        lyn_obj_set_str(o, "file", lyn_paths_rel(pp, lyn_obj_get_str(e, "file", "")));
        lyn_obj_set_int(o, "line", lyn_obj_get_int(e, "line", 0));
        lyn_obj_set_int(o, "column", lyn_obj_get_int(e, "col", 0));
        lyn_arr_push(problems, o);
    }
    lyn_free(found);
    LynVal *out = lyn_obj(), *checked = lyn_arr();
    for (size_t i = 0; i < n + lyn_arr_len(problems); i++) { /* and the others that a problem names */
        const char *file = i < n ? lyn_paths_rel(pp, lyn_as_str(lyn_arr_get(list, i), "")) : lyn_obj_get_str(lyn_arr_get(problems, i - n), "file", "");
        int64_t errs = 0;
        bool seen = !*file;
        for (size_t k = 0; k < lyn_arr_len(checked); k++) seen = seen || strcmp(lyn_obj_get_str(lyn_arr_get(checked, k), "file", ""), file) == 0;
        if (seen) continue;
        for (size_t k = 0; k < lyn_arr_len(problems); k++) errs += strcmp(lyn_obj_get_str(lyn_arr_get(problems, k), "file", ""), file) == 0;
        LynVal *o = lyn_obj();
        lyn_obj_set_str(o, "file", file);
        lyn_obj_set_int(o, "errors", errs);
        lyn_obj_set_int(o, "warnings", 0); /* it has none */
        lyn_arr_push(checked, o);
    }
    if (lyn_arr_len(checked) > 1) qsort(checked->u.a.items, checked->u.a.len, sizeof(LynVal *), most_errors_first);
    lyn_obj_set_int(out, "files", (int64_t)n);
    lyn_obj_set(out, "problems", problems);
    lyn_obj_set(out, "checked", checked);
    free(pp);
    lyn_free(list);
    return out;
}

/* "my-shop" -> "My Shop" */
static void app_name_of(const char *dir, char *out, size_t cap) {
    char tmp[PATH_MAX];
    if (!realpath(dir, tmp)) snprintf(tmp, sizeof(tmp), "%s", dir); /* "." has a name too */
    size_t n = strlen(tmp), w = 0;
    while (n > 1 && tmp[n - 1] == '/') tmp[--n] = '\0';
    const char *base = strrchr(tmp, '/') ? strrchr(tmp, '/') + 1 : tmp;
    bool up = true;
    for (const char *c = base; *c && w + 1 < cap; c++) {
        if (strchr("-_ .", *c)) { if (w && out[w - 1] != ' ') out[w++] = ' '; up = true; continue; }
        if ((unsigned char)*c < 0x20 || strchr("\"\\$`", *c)) continue; /* it also goes into .env */
        out[w++] = up ? (char)toupper((unsigned char)*c) : *c;
        up = false;
    }
    while (w && out[w - 1] == ' ') w--;
    out[w] = '\0';
    if (!w) snprintf(out, cap, "My app");
}

static bool write_file(const char *path, const char *data, size_t len, int mode, char *err, size_t cap) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl && sl != dir) { *sl = '\0'; lyn_mkdir_p(dir); }
    if (lyn_write_file_atomic(path, data, len, mode)) return true;
    snprintf(err, cap, "%s can't be written", path);
    return false;
}

/* The standard layout (docs/project-structure.md): lyn.json with every key, .env with a random APP_KEY, and the files
 * of runtime/new/ */
/* A file of a new project; its texts name the files as they end in this one */
static bool write_starter(const char *path, const LynRuntimeFile *f, const char *ext, char *err, size_t cap) {
    LynBuf b;
    lynbuf_init(&b);
    const char *at = (const char *)f->data, *end = at + f->len, *next;
    for (; (next = strstr(at, LYN_EXT)) && next < end; at = next + sizeof(LYN_EXT) - 1) {
        lynbuf_append(&b, at, (size_t)(next - at) + 1);
        lynbuf_puts(&b, ext);
    }
    lynbuf_append(&b, at, (size_t)(end - at));
    bool ok = write_file(path, b.data, b.len, 0644, err, cap);
    lynbuf_free(&b);
    return ok;
}

static const struct { const char *name, *parts[5]; } PRESETS[] = { /* folders of runtime/new/ */
    {"default", {"common", "pages", "account", "default", NULL}}, {"minimal", {"common", "pages", "minimal", NULL}},
    {"api", {"common", "api", NULL}}, {"saas", {"common", "pages", "account", "saas", NULL}}, {NULL, {NULL}}};

/* The file of runtime/new/ that a new project of this preset has, as the project calls it, or NULL */
static const char *starter_file(const LynRuntimeFile *f, const char *const *parts) {
    for (int i = 0; parts[i] && strncmp(f->name, "new/", 4) == 0; i++) {
        size_t n = strlen(parts[i]);
        if (strncmp(f->name + 4, parts[i], n) != 0 || f->name[4 + n] != '/') continue;
        const char *file = f->name + 5 + n;
        return strcmp(file, "gitignore") == 0 ? ".gitignore" : file;
    }
    return NULL;
}

/* The first file in the folder that a new repository doesn't have; false when there is none */
static bool holds_files(const char *dir, char *out, size_t cap) {
    DIR *d = opendir(dir);
    bool found = false;
    for (struct dirent *e; d && !found && (e = readdir(d)) != NULL;) {
        static const char *const FINE[] = {".", "..", ".git", ".gitignore", "README.md", "LICENSE", ".DS_Store", NULL};
        found = true;
        for (int i = 0; FINE[i]; i++) found = found && strcmp(e->d_name, FINE[i]) != 0;
        if (found) snprintf(out, cap, "%s", e->d_name);
    }
    if (d) closedir(d);
    return found;
}

/* A repository's own .gitignore stays, with what Lyn needs below it when it doesn't have that yet */
static bool add_ignored(const char *path, const LynRuntimeFile *f) {
    char *old = lyn_read_file_alloc(path, NULL);
    bool env = false, cache = false;
    for (const char *p = old ? old : ""; *p; p += strcspn(p, "\n"), p += *p == '\n') {
        size_t n = strcspn(p, "\r\n");
        env = env || (n == 4 && strncmp(p, ".env", 4) == 0);
        cache = cache || strncmp(p, ".lyn-cache", 10) == 0;
    }
    bool ok = old != NULL;
    if (ok && !(env && cache)) {
        LynBuf b;
        lynbuf_init(&b);
        lynbuf_appendf(&b, "%s%s%.*s", old, *old && old[strlen(old) - 1] != '\n' ? "\n" : "", (int)f->len, (const char *)f->data);
        ok = lyn_write_file_atomic(path, b.data, b.len, 0644);
        lynbuf_free(&b);
    }
    free(old);
    return ok;
}

bool lyn_app_scaffold_new(const char *target_dir, const char *preset, const char *ext, char *err, size_t cap) {
    char p[PATH_MAX], name[256], held[300];
    if (!target_dir || !*target_dir) { snprintf(err, cap, "Where to? " LYN_TOOL " new <dir>"); return false; }
    if (!ext) ext = LYN_EXT_NAME;
    if (strcmp(ext, LYN_EXT_NAME) != 0 && strcmp(ext, LYN_EXT_SHORT_NAME) != 0) { snprintf(err, cap, "Unknown extension '%.100s': Lyn's source files end in " LYN_EXT " or " LYN_EXT_SHORT, ext); return false; }
    int which = 0;
    while (preset && PRESETS[which].name && strcmp(PRESETS[which].name, preset) != 0) which++;
    if (!PRESETS[which].name) { snprintf(err, cap, "There is no preset '%.100s': default, minimal, api and saas", preset); return false; }
    const char *const *parts = PRESETS[which].parts;
    if (strlen(target_dir) > PATH_MAX - 200) { snprintf(err, cap, "The path is too long"); return false; } /* before anything is written */
    if (holds_files(target_dir, held, sizeof(held))) { snprintf(err, cap, "%.600s has files in it already (%.200s): choose another folder, or an empty one", target_dir, held); return false; }
    bool accounts = false;
    for (int i = 0; parts[i]; i++) accounts = accounts || strcmp(parts[i], "account") == 0;
    app_name_of(target_dir, name, sizeof(name));
    LynVal *nm = lyn_str(name);
    char *json_name = lyn_json_stringify(nm), *key = lyn_random_hex(32);
    lyn_free(nm);
    LynBuf cfg, env;
    lynbuf_init(&cfg);
    lynbuf_init(&env);
    lynbuf_appendf(&cfg,
        "{\n"
        "    \"name\": %s,\n"
        "    \"sources\": [\"ui\"],\n"
        "    \"pages\": \"ui/pages\",\n"
        "    \"components\": \"ui/components\",\n"
        "    \"extension\": \"%s\",\n"
        "    \"public\": \"public\",\n"
        "    \"cache\": \".lyn-cache\",\n"
        "    \"navigation\": \"spa\",\n"
        "    \"database\": \"database/app.sqlite\",\n"
        "    \"migrations\": \"database/migrations\",\n"
        "%s"
        "    \"port\": 8080\n"
        "}\n", json_name, ext, accounts ? "    \"auth\": { \"table\": \"users\" },\n" : "");
    lynbuf_appendf(&env, "APP_ENV=development\nAPP_KEY=%s\nAPP_NAME=\"%s\"\n", key, name);
    free(json_name);
    free(key);
    bool ok = true;
    for (int i = -2; ok; i++) {
        const LynRuntimeFile *f = i < 0 ? NULL : &lyn_runtime_files[i];
        if (f && !f->name) break;
        const char *file = i == -2 ? "lyn.json" : i == -1 ? ".env" : starter_file(f, parts);
        if (!file) continue;
        const size_t end = lyn_source_end(file);
        snprintf(p, sizeof(p), "%s/%.*s%s%s", target_dir, (int)(strlen(file) - end), file, end ? "." : "", end ? ext : "");
        if (i >= 0 && strcmp(file, ".gitignore") == 0 && access(p, F_OK) == 0) { ok = add_ignored(p, f); if (!ok) snprintf(err, cap, "%s can't be written", p); continue; }
        ok = i == -2 ? write_file(p, cfg.data, cfg.len, 0644, err, cap) : i == -1 ? write_file(p, env.data, env.len, 0600, err, cap)
           : write_starter(p, f, ext, err, cap);
    }
    lynbuf_free(&cfg);
    lynbuf_free(&env);
    return ok;
}
