/* Studio's UI & Generator tab: the kit (catalog, add), the CRUD generator, bundles (export, install) and the Online
 * Explorer of components on GitHub (remote, preview, demo, install). Studio's guards have run before any of this
 * (lyn_studio.c). Files are only written below the project's components and pages folders. */
#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE /* realpath, in glibc */
#define _POSIX_C_SOURCE 200809L
#include "lyn_http.h"
#include "lyn_activity.h"
#include "lyn_core.h"
#include "lyn_compiler.h"
#include "lyn_crypto.h"
#include "lyn_devtools.h"
#include "lyn_lang.h"
#include "lyn_make.h"
#include "lyn_project.h"
#include "lyn_runtime_files.h"
#include "lyn_sandbox.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <libproc.h>
#include <mach-o/dyld.h>
#endif

#define REMOTE_MAX_BYTES (5 * 1024 * 1024)
#define REMOTE_CACHE_TTL 300
#define REMOTE_COMMIT_TTL 60
#define LOCK_FILE "lyn-ui.lock.json"

static int cmp_str_vals(const void *a, const void *b) {
    return strcmp(lyn_as_str(*(LynVal *const *)a, ""), lyn_as_str(*(LynVal *const *)b, ""));
}

static void reply(LynHttpResponse *resp, int status, LynVal *v) { lyn_dev_reply(resp, status, v); }

static void fail(const LynApp *app, LynHttpResponse *resp, int status, const char *msg) { lyn_studio_fail(app, resp, status, msg); }

/* The fields of a call that have to be text (bit i of flags: the i-th is a true/false). False: one of them is something
 * else, and the call is answered. */
static bool typed(const LynApp *app, const LynVal *b, LynHttpResponse *resp, const char *const *texts, const char *const *flags) {
    char err[160] = "";
    for (int i = 0; texts[i]; i++) free(lyn_body_text(b, texts[i], err, sizeof(err)));
    for (int i = 0; flags[i]; i++) lyn_body_flag(b, flags[i], err, sizeof(err));
    if (*err) fail(app, resp, 422, err);
    return !*err;
}
#define TYPED(b, resp, texts, flags) typed(app, b, resp, (const char *const[]){texts, NULL}, (const char *const[]){flags, NULL})
#define EACH(...) __VA_ARGS__

static bool flag_of(const LynVal *b, const char *key) { char ignored[160] = ""; return lyn_body_flag(b, key, ignored, sizeof(ignored)); }

/* A trimmed copy of a text field of o */
static char *field(const LynVal *o, const char *k) { char ignored[160] = ""; return lyn_body_text(o, k, ignored, sizeof(ignored)); }

static bool ends_with(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && strcmp(s + n - m, suffix) == 0;
}

static bool is_file(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISREG(st.st_mode); }

static const char *components_dir(LynApp *app) { return app->paths->components; }

/* =========================================================================
 * Component sources
 * ========================================================================= */

/* A component or file name: a letter, then letters, digits, _ and -, at most 64 */
static bool safe_name(const char *n) {
    if (!n || !isalpha((unsigned char)n[0]) || strlen(n) > 64) return false;
    for (const char *p = n; *p; p++) if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-') return false;
    return true;
}

/* Reads a source alone (the compiler of Roc doesn't run): the short names of its components, or NULL with why */
static LynVal *components_of(const char *src, const char *file, char *err, size_t cap) {
    LynCompileResult *res = lyn_compile_source(src, file);
    if (!res) { snprintf(err, cap, "%s can't be read", file); return NULL; }
    if (!res->ok) {
        const LynVal *e = lyn_arr_get(res->errors, 0);
        snprintf(err, cap, "%s doesn't compile: line %lld: %s", file, (long long)lyn_obj_get_int(e, "line", 0), lyn_obj_get_str(e, "message", ""));
        lyn_compile_free(res);
        return NULL;
    }
    const LynVal *comps = lyn_obj_get(res->ast, "components");
    LynVal *names = lyn_arr();
    for (size_t i = 0; i < lyn_arr_len(comps); i++) lyn_arr_push(names, lyn_str(lyn_obj_get_str(lyn_arr_get(comps, i), "short", "")));
    lyn_compile_free(res);
    if (!lyn_arr_len(names)) { lyn_free(names); snprintf(err, cap, "There is no component in %s", file); return NULL; }
    return names;
}

/* Whether the project still compiles with src as path; why not in err. A component that uses one the project doesn't have
 * would stop the whole app. */
static bool fits_project(LynApp *app, const char *path, const char *src, char *err, size_t cap) {
    LynVal *files = lyn_arr();
    lyn_project_sources(app->paths, files);
    size_t n = lyn_arr_len(files), at = n;
    const char **paths = (const char **)calloc(n + 2, sizeof(char *)), **sources = (const char **)calloc(n + 2, sizeof(char *));
    for (size_t i = 0; i < n; i++) if (strcmp(paths[i] = lyn_as_str(lyn_arr_get(files, i), ""), path) == 0) at = i;
    paths[at] = path;
    sources[at] = src;
    if (at == n) n++;
    LynCompileResult **res = lyn_compile_files(app->root_dir, paths, sources, n, "", NULL);
    const LynVal *e = lyn_arr_get(res[at]->errors, 0);
    if (e) snprintf(err, cap, "It doesn't fit this project: line %lld: %s", (long long)lyn_obj_get_int(e, "line", 0), lyn_obj_get_str(e, "message", ""));
    bool ok = !e;
    for (size_t i = 0; i < n; i++) lyn_compile_free(res[i]);
    free(res);
    free(paths);
    free(sources);
    lyn_free(files);
    return ok;
}

/* The components of the project a file uses, by their whole names, sorted; those of the file itself aren't among them */
static LynVal *required_by(LynApp *app, const char *rel) {
    LynVal *g = lyn_app_graph(app->root_dir, app->config), *home = lyn_obj(), *names = lyn_obj(), *out = lyn_arr();
    const LynVal *comps = lyn_obj_get(g, "components");
    for (size_t i = 0; i < lyn_arr_len(comps); i++) lyn_obj_set_str(home, lyn_obj_get_str(lyn_arr_get(comps, i), "id", ""), lyn_obj_get_str(lyn_arr_get(comps, i), "file", ""));
    for (size_t i = 0; i < lyn_arr_len(comps); i++) {
        const LynVal *c = lyn_arr_get(comps, i), *renders = lyn_obj_get(c, "renders");
        if (strcmp(lyn_obj_get_str(c, "file", ""), rel) != 0) continue;
        for (size_t j = 0; j < lyn_arr_len(renders); j++) {
            const char *id = lyn_obj_get_str(lyn_arr_get(renders, j), "component", ""), *at = lyn_obj_get_str(home, id, "");
            if (*at && strcmp(at, rel) != 0) lyn_obj_set_bool(names, id, true);
        }
    }
    for (size_t i = 0; i < names->u.o.len; i++) lyn_arr_push(out, lyn_str(names->u.o.entries[i].key));
    if (lyn_arr_len(out) > 1) qsort(out->u.a.items, lyn_arr_len(out), sizeof(LynVal *), cmp_str_vals);
    lyn_free(names);
    lyn_free(home);
    lyn_free(g);
    return out;
}

/* What a bundle says it needs (its "requires") and the project doesn't have, with commas; "" for nothing. To free */
static char *missing_from(LynApp *app, const LynVal *requires) {
    LynBuf b;
    lynbuf_init(&b);
    lynbuf_puts(&b, "");
    if (!requires || requires->type != LYN_ARR) return lynbuf_steal(&b);
    LynVal *g = lyn_app_graph(app->root_dir, app->config);
    const LynVal *comps = lyn_obj_get(g, "components");
    for (size_t i = 0; i < lyn_arr_len(requires); i++) {
        const char *need = lyn_as_str(lyn_arr_get(requires, i), "");
        bool there = !*need;
        for (size_t j = 0; j < lyn_arr_len(comps) && !there; j++) there = strcmp(lyn_obj_get_str(lyn_arr_get(comps, j), "id", ""), need) == 0;
        if (!there) lynbuf_appendf(&b, "%s%s", b.len ? ", " : "", need);
    }
    lyn_free(g);
    return lynbuf_steal(&b);
}

/* Writes dir/<name> with the end it has there, or ext; status 409 when it is there and force isn't set */
static bool write_new(const char *dir, const char *name, const char *ext, const char *src, bool force, char *path, size_t pcap, int *status, char *err, size_t cap) {
    if (!safe_name(name)) { *status = 422; snprintf(err, cap, "\"%s\" isn't a component name: letters, digits, _ and -", name); return false; }
    if (!lyn_source_target(dir, name, ext, path, pcap)) { *status = 422; snprintf(err, cap, "The path is too long"); return false; }
    if (!force && access(path, F_OK) == 0) { *status = 409; snprintf(err, cap, "%s is already there: tick Overwrite to replace it", name); return false; }
    if (!lyn_mkdir_p(dir) || !lyn_write_file_atomic(path, src, strlen(src), 0644)) { *status = 500; snprintf(err, cap, "%s can't be written", path); return false; }
    return true;
}

/* Validates and writes a component; the path, or NULL. requires: what its bundle says it
 * needs, or NULL */
static char *install_source(LynApp *app, const char *name, const char *src, const LynVal *requires, bool force, int *status, char *err, size_t cap) {
    char file[96], path[PATH_MAX];
    snprintf(file, sizeof(file), "%.64s%s", name, app->paths->ext);
    LynVal *comps = components_of(src, file, err, cap); 
    if (!comps) { *status = 422; return NULL; }
    lyn_free(comps);
    lyn_source_target(components_dir(app), name, app->paths->ext, path, sizeof(path));
    char why[400] = "";
    if (safe_name(name) && (force || access(path, F_OK) != 0) && !fits_project(app, path, src, why, sizeof(why))) {
        char *missing = missing_from(app, requires);
        if (*missing) snprintf(err, cap, "%s needs %.300s, which this project doesn't have: install that first (%s)", name, missing, why);
        else snprintf(err, cap, "%s: %s", name, why);
        free(missing);
        *status = 422;
        return NULL;
    }
    bool ok = write_new(components_dir(app), name, app->paths->ext, src, force, path, sizeof(path), status, err, cap);
    return ok ? lyn_strdup(path) : NULL;
}

static void installed_answer(LynApp *app, LynHttpResponse *resp, const char *path) {
    LynVal *o = lyn_obj();
    lyn_obj_set_bool(o, "ok", true);
    lyn_obj_set_str(o, "path", lyn_paths_rel(app->paths, path));
    lyn_obj_set_str(o, "namespace", "");
    reply(resp, 200, o);
}

/* =========================================================================
 * The kit: catalog, add
 * ========================================================================= */

static void api_catalog(LynApp *app, LynHttpResponse *resp) {
    LynVal *kit = lyn_uikit_catalog(), *catalog = lyn_arr(), *fw = lyn_port_framework(app->paths->ext);
    for (size_t i = 0; i < lyn_arr_len(kit); i++) {
        const LynVal *k = lyn_arr_get(kit, i);
        const char *name = lyn_obj_get_str(k, "name", "");
        char path[PATH_MAX];
        lyn_source_target(components_dir(app), name, app->paths->ext, path, sizeof(path));
        LynVal *o = lyn_obj(), *tags = lyn_arr();
        lyn_arr_push(tags, lyn_str(lyn_obj_get_str(k, "category", "")));
        lyn_obj_set_str(o, "name", name);
        lyn_obj_set_str(o, "version", lyn_obj_get_str(fw, "version", "1.0.0")); /* the kit comes with this version of Lyn Roc */
        lyn_obj_set_str(o, "category", lyn_obj_get_str(k, "category", ""));
        lyn_obj_set_str(o, "description", lyn_obj_get_str(k, "description", ""));
        lyn_obj_set(o, "tags", tags);
        lyn_obj_set_bool(o, "installed", is_file(path));
        lyn_arr_push(catalog, o);
    }
    lyn_free(kit);
    lyn_free(fw);
    LynVal *tables = lyn_arr(), *files = lyn_arr();
    LynVal *names = app->db ? lyn_db_tables(app->db) : lyn_arr();
    for (size_t i = 0; i < lyn_arr_len(names); i++) {
        const char *t = lyn_as_str(lyn_arr_get(names, i), "");
        if (strncmp(t, "lyn_", 4) != 0 && strncmp(t, "_lyn_", 5) != 0) lyn_arr_push(tables, lyn_str(t));
    }
    lyn_free(names);
    LynVal *all = lyn_arr();
    lyn_project_sources(app->paths, all);
    for (size_t i = 0; i < lyn_arr_len(all); i++) lyn_arr_push(files, lyn_str(lyn_paths_rel(app->paths, lyn_as_str(lyn_arr_get(all, i), ""))));
    lyn_free(all);
    LynVal *o = lyn_obj();
    lyn_obj_set(o, "catalog", catalog);
    lyn_obj_set_str(o, "componentsDir", lyn_paths_rel(app->paths, components_dir(app)));
    lyn_obj_set_str(o, "componentsNamespace", "");
    lyn_obj_set(o, "tables", tables);
    lyn_obj_set(o, "files", files);
    reply(resp, 200, o);
}

static void api_add(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    if (!TYPED(lyn_body(rc->req), resp, EACH("name"), EACH("force"))) return;
    char *name = field(lyn_body(rc->req), "name"), err[512] = "";
    if (!*name) { free(name); fail(app, resp, 400, "Component name is required"); return; }
    /* the kit's own spelling, whatever case was asked for */
    LynVal *kit = lyn_uikit_catalog();
    const char *found = NULL;
    for (size_t i = 0; i < lyn_arr_len(kit) && !found; i++)
        if (lyn_strcasecmp(lyn_obj_get_str(lyn_arr_get(kit, i), "name", ""), name) == 0) found = lyn_obj_get_str(lyn_arr_get(kit, i), "name", "");
    char *src = found ? lyn_uikit_scaffold(found) : NULL;
    if (!src) {
        LynBuf b;
        lynbuf_init(&b);
        lynbuf_appendf(&b, "Unknown UI component '%s'. Available:", name);
        for (size_t i = 0; i < lyn_arr_len(kit); i++) lynbuf_appendf(&b, "%s %s", i ? "," : "", lyn_obj_get_str(lyn_arr_get(kit, i), "name", ""));
        fail(app, resp, 404, b.data);
        lynbuf_free(&b);
    } else {
        int status = 500;
        char *path = install_source(app, found, src, NULL, flag_of(lyn_body(rc->req), "force"), &status, err, sizeof(err));
        if (path) installed_answer(app, resp, path);
        else fail(app, resp, status, err);
        free(path);
    }
    free(src);
    lyn_free(kit);
    free(name);
}

/* =========================================================================
 * Bundles: export, install (schema lyn-ui/v1, the same as every Lyn port's)
 * ========================================================================= */

/* The project's own source file at rel, as an absolute real path; NULL when it isn't one */
static char *project_file(LynApp *app, const char *rel) {
    if (!*rel || strstr(rel, "..") || rel[0] == '/' || !lyn_source_end(rel)) return NULL;
    char abs[PATH_MAX], real[PATH_MAX];
    snprintf(abs, sizeof(abs), "%s/%s", app->root_dir, rel);
    if (!realpath(abs, real)) return NULL;
    LynVal *files = lyn_arr();
    lyn_project_sources(app->paths, files);
    bool known = false;
    for (size_t i = 0; i < lyn_arr_len(files) && !known; i++) {
        char r2[PATH_MAX];
        known = realpath(lyn_as_str(lyn_arr_get(files, i), ""), r2) && strcmp(r2, real) == 0;
    }
    lyn_free(files);
    return known ? lyn_strdup(real) : NULL;
}

static void api_export(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    const LynVal *b = lyn_body(rc->req);
    if (!TYPED(b, resp, EACH("file", "name", "version", "author", "description"), NULL)) return;
    char *rel = field(b, "file"), err[512] = "";
    while (*rel == '/') memmove(rel, rel + 1, strlen(rel));
    if (!*rel || strstr(rel, "..")) { fail(app, resp, 400, !*rel ? "Component path is required" : "A path inside the project is needed, without .."); free(rel); return; }
    char *real = project_file(app, rel);
    LynVal *requires = real ? required_by(app, lyn_paths_rel(app->paths, real)) : lyn_arr();
    free(rel);
    if (!real) { lyn_free(requires); fail(app, resp, 404, "Only " LYN_EXT " and " LYN_EXT_SHORT " files inside the project's source folders can be exported"); return; }
    char *src = lyn_read_file_alloc(real, NULL);
    const char *base = strrchr(real, '/') ? strrchr(real, '/') + 1 : real;
    LynVal *comps = src ? components_of(src, base, err, sizeof(err)) : NULL;
    if (!comps) { lyn_free(requires); free(real); free(src); fail(app, resp, 422, *err ? err : "The file can't be read"); return; }
    char stem[96];
    snprintf(stem, sizeof(stem), "%.*s", (int)(strlen(base) - lyn_source_end(base)), base);
    char *name = field(b, "name"), *version = field(b, "version"), *author = field(b, "author"), *desc = field(b, "description");
    LynVal *bundle = lyn_obj(), *tags = lyn_arr();
    lyn_obj_set_str(bundle, "schema", "lyn-ui/v1");
    lyn_obj_set_str(bundle, "name", *name ? name : stem);
    lyn_obj_set_str(bundle, "version", *version ? version : "1.0.0");
    if (*desc) lyn_obj_set_str(bundle, "description", desc);
    else {
        char d[160];
        snprintf(d, sizeof(d), "Shareable Lyn UI component (%s)", *name ? name : stem);
        lyn_obj_set_str(bundle, "description", d);
    }
    lyn_obj_set_str(bundle, "author", author);
    lyn_obj_set_str(bundle, "license", "MIT");
    lyn_arr_push(tags, lyn_str("lyn-ui"));
    lyn_obj_set(bundle, "tags", tags);
    lyn_obj_set(bundle, "components", comps);
    lyn_obj_set_str(bundle, "source", src);
    if (lyn_arr_len(requires)) lyn_obj_set(bundle, "requires", requires);
    else lyn_free(requires);
    LynVal *o = lyn_obj();
    lyn_obj_set_bool(o, "ok", true);
    lyn_obj_set(o, "bundle", bundle);
    reply(resp, 200, o);
    free(name); free(version); free(author); free(desc); free(real); free(src);
}

/* Installs a bundle (JSON text); the path, or NULL with status and err */
static char *install_bundle(LynApp *app, const char *json, size_t len, bool force, int *status, char *err, size_t cap) {
    LynVal *bundle = lyn_json_parse_ex(json, len, REMOTE_MAX_BYTES, 32, NULL, 0);
    char *path = NULL;
    if (!bundle || bundle->type != LYN_OBJ) { *status = 422; snprintf(err, cap, "Invalid .lyn-ui.json bundle: it isn't a JSON object"); }
    else if (strcmp(lyn_obj_get_str(bundle, "schema", ""), "lyn-ui/v1") != 0) { *status = 422; snprintf(err, cap, "Unsupported UI bundle schema (expected lyn-ui/v1)"); }
    else if (!*lyn_obj_get_str(bundle, "source", "")) { *status = 422; snprintf(err, cap, "UI bundle is missing component source"); }
    else path = install_source(app, lyn_obj_get_str(bundle, "name", ""), lyn_obj_get_str(bundle, "source", ""), lyn_obj_get(bundle, "requires"), force, status, err, cap);
    lyn_free(bundle);
    return path;
}

static void api_install(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    if (!TYPED(lyn_body(rc->req), resp, EACH("bundle"), EACH("force"))) return;
    char *json = field(lyn_body(rc->req), "bundle"), err[512] = "";
    if (!*json) { free(json); fail(app, resp, 400, "Paste a .lyn-ui.json bundle to install"); return; }
    int status = 500;
    char *path = install_bundle(app, json, strlen(json), flag_of(lyn_body(rc->req), "force"), &status, err, sizeof(err));
    if (path) installed_answer(app, resp, path);
    else fail(app, resp, status, err);
    free(path);
    free(json);
}

/* =========================================================================
 * The CRUD generator: a page with a table's rows, a form that adds one and Delete on each, and its server
 * functions. Without the table, a migration that makes it.
 * ========================================================================= */

typedef struct { char name[64]; char type[16]; bool nullable; } CrudField; /* nullable: left empty it is NULL */

static bool ident(const char *s) {
    if (!s || !(isalpha((unsigned char)*s) || *s == '_') || strlen(s) > 60) return false;
    for (const char *p = s; *p; p++) if (!isalnum((unsigned char)*p) && *p != '_') return false;
    return true;
}

/* A field becomes a variable in Roc: a small letter first, no word of the language, no name the page has itself */
static bool field_name(const char *s) {
    static const char *const TAKEN[] = {"and", "app", "as", "break", "crash", "dbg", "else", "expect", "exposes", "exposing", "for", "generates", "has", "hosted", "if",
        "implements", "import", "imports", "in", "interface", "is", "match", "module", "or", "package", "packages", "platform", "provides", "requires", "return", "targets",
        "var", "when", "where", "while", "with", "then", "props", "args", "list", "top", "row", "e", "r", "trim", "str", "int", "num", "push", "len", "at", "get", "set",
        "contains", "is_null", "truthy", "items", "to_json", "remove_at", "without", "navigate", "reload", "confirm", "alert", "prompt", "after", "window", "document",
        "console", "location", "history", "navigator", "fetch", "whole", "number", NULL};
    if (!islower((unsigned char)*s) || strstr(s, "__")) return false;
    for (const char *p = s; *p; p++) if (isupper((unsigned char)*p)) return false;
    for (int i = 0; TAKEN[i]; i++) if (strcmp(TAKEN[i], s) == 0) return false;
    return true;
}

/* "name:string, price:float" (or "name, price") */
static int parse_fields(const char *spec, CrudField *out, int max, char *err, size_t cap) {
    int n = 0;
    char *copy = lyn_strdup(spec), *save = NULL;
    for (char *tok = strtok_r(copy, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        char *t = lyn_trim_alloc(tok), *colon = strchr(t, ':');
        if (colon) *colon = '\0';
        char *name = lyn_trim_alloc(t), *type = lyn_trim_alloc(colon ? colon + 1 : "string");
        for (char *p = type; *p; p++) *p = (char)tolower((unsigned char)*p);
        bool again = false;
        for (int i = 0; i < n; i++) again = again || lyn_strcasecmp(out[i].name, name) == 0;
        if (*name && lyn_strcasecmp(name, "id") != 0) {
            if (!ident(name)) snprintf(err, cap, "\"%.80s\" isn't a column name: letters, digits and _", name);
            else if (again) snprintf(err, cap, "The field \"%s\" is here twice", name);
            else if (n >= max) snprintf(err, cap, "At most %d fields", max);
            else {
                snprintf(out[n].name, sizeof(out[n].name), "%s", name);
                out[n].nullable = false;
                static const char *const TYPES[][2] = {{"string", "string"}, {"text", "string"}, {"date", "string"}, {"datetime", "string"}, {"email", "string"}, {"url", "string"},
                    {"int", "int"}, {"integer", "int"}, {"float", "float"}, {"real", "float"}, {"decimal", "float"}, {"number", "float"}, {"bool", "bool"}, {"boolean", "bool"}, {NULL, NULL}};
                int t = 0;
                while (TYPES[t][0] && strcmp(TYPES[t][0], type) != 0) t++;
                if (!TYPES[t][0]) snprintf(err, cap, "The field %s has the type \"%.40s\", which isn't one of string, text, int, float, bool, date, datetime", name, type);
                else snprintf(out[n++].type, sizeof(out[0].type), "%s", TYPES[t][1]);
            }
        }
        free(t); free(name); free(type);
        if (*err) break;
    }
    free(copy);
    return *err ? -1 : n;
}

/* "order_items" -> "OrderItems" */
static void studly(const char *s, char *out, size_t cap) {
    size_t w = 0;
    bool up = true;
    for (const char *p = s; *p && w + 1 < cap; p++) {
        if (*p == '_' || *p == '-' || *p == ' ') { up = true; continue; }
        out[w++] = up ? (char)toupper((unsigned char)*p) : *p;
        up = false;
    }
    out[w] = '\0';
}

/* "first_name" -> "First name" */
static void label_of(const char *s, char *out, size_t cap) {
    size_t w = 0;
    for (const char *p = s; *p && w + 1 < cap; p++) out[w++] = *p == '_' ? ' ' : *p;
    out[w] = '\0';
    out[0] = (char)toupper((unsigned char)out[0]);
}

/* "OrderItems", "order_items" -> "order_items"; "ORDERS" -> "orders", "HTTPLog" -> "http_log" */
static void snake(const char *s, char *out, size_t cap) {
    size_t w = 0;
    for (const char *p = s; *p && w + 2 < cap; p++) {
        bool starts = isupper((unsigned char)*p) && p != s && (!isupper((unsigned char)p[-1]) || islower((unsigned char)p[1]));
        if (starts && w && out[w - 1] != '_') out[w++] = '_';
        out[w++] = (char)tolower((unsigned char)*p);
    }
    out[w] = '\0';
}

/* "Product" -> "products", "Category" -> "categories", "Box" -> "boxes", "order_items" stays */
static void table_of(const char *model, char *out, size_t cap) {
    snake(model, out, cap - 3);
    size_t n = strlen(out);
    char last = n ? out[n - 1] : 's', before = n > 1 ? out[n - 2] : 'a';
    if (last == 's') return;
    if (last == 'y' && !strchr("aeiou", before)) strcpy(out + n - 1, "ies");
    else strcpy(out + n, last == 'x' || last == 'z' || (last == 'h' && (before == 'c' || before == 's')) ? "es" : "s");
}

/* The file, component and title of a table that may have any name: "order-items" -> "order_items". Only this gets into the
 * generated source outside of its SQL. */
static void slug_of(const char *table, char *out, size_t cap) {
    size_t w = 0;
    for (const char *p = table; *p && w + 1 < cap; p++) {
        if (isalnum((unsigned char)*p)) out[w++] = *p;
        else if (w && out[w - 1] != '_') out[w++] = '_';
    }
    while (w && out[w - 1] == '_') w--;
    out[w] = '\0';
    if (isalpha((unsigned char)out[0])) return;
    char rest[80];
    snprintf(rest, sizeof(rest), "%s", out);
    snprintf(out, cap, *rest ? "table_%s" : "table%s", rest);
}

/* A name as the SQL in a text of Roc has it: order-items -> \"order-items\" */
static char *sql_in_roc(const char *name) {
    char *sql = lyn_db_name(name);
    LynBuf b;
    lynbuf_init(&b);
    lynbuf_puts(&b, "");
    for (const char *p = sql; *p; p++) { if (*p == '"' || *p == '\\' || *p == '$') lynbuf_putc(&b, '\\'); lynbuf_putc(&b, *p); }
    free(sql);
    return lynbuf_steal(&b);
}

/* How a row is found again */
typedef struct {
    char column[64]; /* in SQL */
    char as[16];     /* what the page calls it: id, or row_id when the table has another column of that name */
    bool text;       /* else a whole number */
} CrudKey;

#define P(...) lynbuf_appendf(&b, __VA_ARGS__)

static void crud_cells(LynBuf *out, const CrudKey *key, const CrudField *f, int nf) {
    lynbuf_appendf(out, "<td>{r.get(\"%s\")}</td>", key->as);
    for (int i = 0; i < nf; i++) lynbuf_appendf(out, strcmp(f[i].type, "bool") == 0 ? "<td>{if r.get(\"%s\").truthy() { \"yes\" } else { \"no\" }}</td>" : "<td>{r.get(\"%s\")}</td>", f[i].name);
}

/* left_out: comment lines for the columns that every row must have and this page doesn't ("" for none)
 * auth: the line that says who may use the page and its functions, NULL for everybody
 * var: what the page calls a field (the field's own name, or f_<name> when that means something else there) */
static char *crud_source(const char *comp, const char *fn, const char *name, const char *slug, const CrudKey *key, const CrudField *f, int nf, bool virt, const char *auth, const char *left_out) {
    const char *guard = auth ? auth : "# @Public";
    char title[96], var[32][72], *table = sql_in_roc(name), *idcol = sql_in_roc(key->column), order[600];
    label_of(slug, title, sizeof(title));
    snprintf(order, sizeof(order), key->text ? "%s.%s" : "%s.%s DESC", table, idcol); /* (id alone would be the text the page gets) */
    bool whole = false, number = false;
    for (int i = 0; i < nf; i++) {
        snprintf(var[i], sizeof(var[i]), "%s%s", field_name(f[i].name) ? "" : "f_", f[i].name);
        for (char *p = var[i]; *p; p++) *p = (char)tolower((unsigned char)*p);
        whole = whole || strcmp(f[i].type, "int") == 0;
        number = number || strcmp(f[i].type, "float") == 0;
    }
    LynBuf b, cells, cols, head;
    lynbuf_init(&b); lynbuf_init(&cells); lynbuf_init(&cols); lynbuf_init(&head);
    crud_cells(&cells, key, f, nf);
    lynbuf_appendf(&cols, "CAST(%s AS TEXT) AS %s", idcol, key->as);
    for (int i = 0; i < nf; i++) {
        char *c = sql_in_roc(f[i].name);
        lynbuf_appendf(&cols, strcmp(f[i].type, "int") == 0 ? ", CAST(%s AS TEXT) AS %s" : ", %s", c, c);
        free(c);
    }
    lynbuf_puts(&head, strcmp(key->as, "id") == 0 ? "<th>Id</th>" : "<th>Row</th>");
    for (int i = 0; i < nf; i++) { char label[96]; label_of(f[i].name, label, sizeof(label)); lynbuf_appendf(&head, "<th>%s</th>", label); }

    P("# The rows of the table %s, a form that adds one and Delete on each row.\n"
      "# Made by Lyn Studio's CRUD generator: it is the app's own file now, change it as you like.\n%s\n", slug, left_out);
    P("# Whole numbers go to the browser as text: past 2^53 it would round them, and Delete would take another row\n");
    if (virt) {
        P("%s_data! : {} => Val\n%s_data! = |{}| {\n"
          "    total = Db.scalar!(\"SELECT COUNT(*) FROM %s\", [])\n"
          "    rows = Db.query!(\"SELECT %s, ROW_NUMBER() OVER (ORDER BY %s) - 1 AS lyn_at FROM %s ORDER BY %s LIMIT 5000\", [])\n"
          "    Lyn.obj([(\"total\", total), (\"shown\", if total > 5000 { 5000 } else { total }), (\"rows\", rows)])\n}\n\n", fn, fn, table, cols.data, order, table, order);
    } else {
        P("%s_data! : I64 => Val\n%s_data! = |page| {\n"
          "    total = Db.scalar!(\"SELECT COUNT(*) FROM %s\", []).to_i64(0)\n"
          "    last = if total == 0 { 1 } else { (total + 24) // 25 }\n"
          "    now = if page > last { last } else if page < 1 { 1 } else { page }\n"
          "    rows = Db.query!(\"SELECT %s FROM %s ORDER BY %s LIMIT 25 OFFSET ?\", [Lyn.int((now - 1) * 25)])\n"
          "    Lyn.obj([(\"total\", Lyn.int(total)), (\"page\", Lyn.int(now)), (\"last\", Lyn.int(last)), (\"rows\", rows)])\n}\n\n", fn, fn, table, cols.data, table, order);
    }
    if (whole) P("# What was typed for a whole number\nwhole! : Val, Str, Bool => Val\nwhole! = |given, label, may_be_empty| {\n"
                 "    typed = given.to_str().trim()\n"
                 "    if typed.is_empty() { return if may_be_empty { Lyn.null_val } else { Lyn.int(0) } }\n"
                 "    match I64.from_str(typed) {\n        Ok(n) => Lyn.int(n)\n        Err(_) => Lyn.throw!(422, \"${label} has to be a whole number\")\n    }\n}\n\n");
    if (number) P("# What was typed for a number\nnumber! : Val, Str, Bool => Val\nnumber! = |given, label, may_be_empty| {\n"
                  "    typed = given.to_str().trim()\n"
                  "    if typed.is_empty() { return if may_be_empty { Lyn.null_val } else { Lyn.num(0) } }\n"
                  "    match F64.from_str(typed) {\n        Ok(n) => if n > -1.0e300 and n < 1.0e300 { Lyn.num(n) } else { Lyn.throw!(422, \"${label} has to be a number\") }\n        Err(_) => Lyn.throw!(422, \"${label} has to be a number\")\n    }\n}\n\n");

    P("%s%s%s! : Val => Html\n%s! = |_props| {\n    Lyn.page_title!(\"%s\")\n", auth ? auth : "", auth ? "\n" : "", comp, comp, title);
    if (virt) P("    list = State.use!(\"list\", %s_data!({}))\n    top = State.use!(\"top\", 0)\n", fn);
    else P("    list = State.use!(\"list\", %s_data!(Lyn.str(Http.query!(\"page\")).to_i64(1)))\n", fn);
    for (int i = 0; i < nf; i++) P("    %s = State.use!(\"%s\", %s)\n", var[i], var[i], strcmp(f[i].type, "bool") == 0 ? "False" : "\"\"");
    P("\n    <section class=\"crud\">\n        <h1>%s <small>({list.get(\"total\")})</small></h1>\n"
      "        <form class=\"crud-form\" onSubmit={|e| {\n            e.preventDefault()\n            $list = %s_create!(", title, fn);
    for (int i = 0; i < nf; i++) P("%s%s", i ? ", " : "", var[i]);
    P(")\n");
    for (int i = 0; i < nf; i++) P("            $%s = %s\n", var[i], strcmp(f[i].type, "bool") == 0 ? "False" : "\"\"");
    P("        }}>\n");
    for (int i = 0; i < nf; i++) {
        char label[96];
        label_of(f[i].name, label, sizeof(label));
        if (strcmp(f[i].type, "bool") == 0) P("            <label><input type=\"checkbox\" name=\"%s\" checked={%s} onChange={|e| { $%s = e.target.checked }} /> %s</label>\n", f[i].name, var[i], var[i], label);
        else P("            <label>%s <input type=\"%s\"%s name=\"%s\"%s value={%s} onInput={|e| { $%s = e.target.value }} /></label>\n", label,
               strcmp(f[i].type, "string") == 0 ? "text" : "number", strcmp(f[i].type, "float") == 0 ? " step=\"any\"" : "", f[i].name, i == 0 ? " required" : "", var[i], var[i]);
    }
    P("            <button type=\"submit\">Add</button>\n        </form>\n");
    if (virt) {
        /* every row is 36px high, so the page knows which ones are in view and draws only those */
        P("        <div class=\"crud-rows\" style=\"height: 70vh; overflow: auto\" onScroll={|e| { $top = Math.floor(e.target.scrollTop / 36) }}>\n"
          "            <table>\n                <thead><tr>%s<th></th></tr></thead>\n                <tbody>\n"
          "                    <tr style={if top > 10 { \"height: ${((top - 10) * 36).to_str()}px\" } else { \"height: 0\" }}></tr>\n"
          "                    {list.get(\"rows\").keep_if(|r| r.get(\"lyn_at\") >= top - 10 and r.get(\"lyn_at\") < top + 50).map(|r| (\n"
          "                        <tr key={r.get(\"%s\")} style=\"height: 36px\">%s<td><button type=\"button\" onClick={|| { $list = %s_delete!(r.get(\"%s\")) }}>Delete</button></td></tr>\n"
          "                    ))}\n"
          "                    <tr style={if list.get(\"shown\") > top + 50 { \"height: ${((list.get(\"shown\") - top - 50) * 36).to_str()}px\" } else { \"height: 0\" }}></tr>\n"
          "                </tbody>\n            </table>\n        </div>\n", head.data, key->as, cells.data, fn, key->as);
    } else {
        P("        <table>\n            <thead><tr>%s<th></th></tr></thead>\n            <tbody>\n"
          "                {list.get(\"rows\").map(|r| (\n"
          "                    <tr key={r.get(\"%s\")}>%s<td><button type=\"button\" onClick={|| { $list = %s_delete!(r.get(\"%s\"), list.get(\"page\")) }}>Delete</button></td></tr>\n"
          "                ))}\n            </tbody>\n        </table>\n"
          "        <nav class=\"pager\">\n"
          "            {if list.get(\"page\") > 1 { <a href={\"?page=${(list.get(\"page\") - 1).to_str()}\"}>Previous</a> } else { \"\" }}\n"
          "            <span> Page {list.get(\"page\")} of {list.get(\"last\")} </span>\n"
          "            {if list.get(\"page\") < list.get(\"last\") { <a href={\"?page=${(list.get(\"page\") + 1).to_str()}\"}>Next</a> } else { \"\" }}\n"
          "        </nav>\n", head.data, key->as, cells.data, fn, key->as);
    }
    P("    </section>\n}\n\n");

    P("# @Rpc\n%s\n# @RateLimit(60, 60)\n%s_create! : ", guard, fn);
    for (int i = 0; i < nf; i++) P("%sVal", i ? ", " : "");
    P(" => Val\n%s_create! = |", fn);
    for (int i = 0; i < nf; i++) P("%s%s", i ? ", " : "", var[i]);
    P("| {\n");
    if (strcmp(f[0].type, "string") == 0) { char label[96]; label_of(f[0].name, label, sizeof(label)); P("    if %s.to_str().trim().is_empty() { return Lyn.throw!(422, \"%s is required\") }\n", var[0], label); }
    P("    added = Db.try_exec!(\"INSERT INTO %s (", table);
    for (int i = 0; i < nf; i++) { char *c = sql_in_roc(f[i].name); P("%s%s", i ? ", " : "", c); free(c); }
    P(") VALUES (");
    for (int i = 0; i < nf; i++) P("%s", i ? ", ?" : "?");
    P(")\", [\n");
    for (int i = 0; i < nf; i++) {
        char label[96];
        label_of(f[i].name, label, sizeof(label));
        const char *empty = f[i].nullable ? "True" : "False";
        if (strcmp(f[i].type, "int") == 0) P("        whole!(%s, \"%s\", %s),\n", var[i], label, empty);
        else if (strcmp(f[i].type, "float") == 0) P("        number!(%s, \"%s\", %s),\n", var[i], label, empty);
        else if (strcmp(f[i].type, "bool") == 0) P("        Lyn.int(if %s.truthy() { 1 } else { 0 }),\n", var[i]);
        else if (f[i].nullable && i) P("        if %s.to_str().is_empty() { Lyn.null_val } else { Lyn.str(%s.to_str()) },\n", var[i], var[i]);
        else P("        Lyn.str(%s.to_str()),\n", var[i]);
    }
    P("    ])\n    match added {\n        Ok(1) => %s_data!(%s)\n        _ => Lyn.throw!(422, \"The row wasn't added\")\n    }\n}\n\n", fn, virt ? "{}" : "1");

    P("# @Rpc\n%s\n# @RateLimit(60, 60)\n%s_delete! : Val%s => Val\n%s_delete! = |id%s| {\n"
      "    match Db.try_exec!(\"DELETE FROM %s WHERE %s = ?\", [if id.is_null() { id } else { Lyn.str(id.to_str()) }]) {\n"
      "        Ok(0) => Lyn.throw!(409, \"Nothing was deleted: the row isn't there any more, or the database keeps it\")\n"
      "        Ok(_) => %s_data!(%s)\n"
      "        Err(_) => Lyn.throw!(409, \"The row wasn't deleted\")\n    }\n}\n",
      guard, fn, virt ? "" : ", I64", fn, virt ? "" : ", page", table, idcol, fn, virt ? "{}" : "page");
    free(table);
    free(idcol);
    lynbuf_free(&cells); lynbuf_free(&cols); lynbuf_free(&head);
    return lynbuf_steal(&b);
}
#undef P

/* A name for the row's key that no column has */
static const char *free_name(const LynVal *cols, const char *const *names) {
    for (int i = 0; names[i]; i++) {
        bool taken = false;
        for (size_t c = 0; c < lyn_arr_len(cols) && !taken; c++) taken = lyn_strcasecmp(lyn_obj_get_str(lyn_arr_get(cols, c), "name", ""), names[i]) == 0;
        if (!taken) return names[i];
    }
    return NULL;
}

/* A column that says who may do what: whoever adds a row could make an administrator of it */
static bool gives_rights(const char *name) {
    static const char *const THESE[] = {"role", "roles", "is_admin", "is_staff", "is_superuser", "admin", "permissions", NULL};
    for (int i = 0; THESE[i]; i++) if (lyn_strcasecmp(name, THESE[i]) == 0) return true;
    return false;
}

/* The columns NOT NULL that the page leaves out, because of their names or as no form can have them, a comment line for each */
static void columns_left_out(LynDb *db, const char *table, const CrudField *f, int nf, LynBuf *out) {
    LynVal *cols = lyn_db_table_info(db, table);
    for (size_t i = 0; i < lyn_arr_len(cols); i++) {
        const LynVal *c = lyn_arr_get(cols, i), *preset = lyn_obj_get(c, "dflt_value");
        const char *name = lyn_obj_get_str(c, "name", "");
        bool secret = lyn_db_is_secret_column(name), here = false;
        for (int k = 0; k < nf; k++) here = here || lyn_strcasecmp(f[k].name, name) == 0;
        bool none = !preset || preset->type == LYN_NULL, right = gives_rights(name);
        if (here || !lyn_obj_get_int(c, "notnull", 0) || (!secret && !right && (!none || lyn_obj_get_int(c, "pk", 0)))) continue;
        lynbuf_puts(out, "# Not on this page: ");
        for (const char *p = name; *p; p++) lynbuf_putc(out, (unsigned char)*p < ' ' || *p == '\\' ? '?' : *p); /* (a name may have a line break) */
        lynbuf_puts(out, secret ? ", a secret" : right ? ", which says who may do what" : "");
        lynbuf_puts(out, none ? ". It is NOT NULL: adding a row fails until the function below that adds one gives it a value.\n"
                                                             : ". It is NOT NULL: a new row gets the default of the column.\n");
    }
    lyn_free(cols);
}

/* all: also secrets and what gives rights, for a developer who names the fields.
 * The columns of a table that is there, as fields, and how a row is found again: by a whole number that is its primary
 * key id, else by the number SQLite gives each row, else (WITHOUT ROWID) by its primary key. -1 with err: by none. */
static int table_fields(LynApp *app, const char *table, CrudField *out, int max, bool all, CrudKey *key, char *err, size_t cap) {
    LynVal *cols = lyn_db_table_info(app->db, table);
    const LynVal *pk = NULL;
    int n = 0, npk = 0;
    for (size_t i = 0; i < lyn_arr_len(cols); i++) if (lyn_obj_get_int(lyn_arr_get(cols, i), "pk", 0) > 0) { pk = lyn_arr_get(cols, i); npk++; }
    const char *pk_name = npk == 1 ? lyn_obj_get_str(pk, "name", "") : "", *pk_type = npk == 1 ? lyn_obj_get_str(pk, "type", "") : "";
    bool pk_whole = lyn_strncasecmp(pk_type, "INT", 3) == 0 || lyn_strncasecmp(pk_type, "BIGINT", 6) == 0;
    memset(key, 0, sizeof(*key));
    snprintf(key->as, sizeof(key->as), "id");
    if (pk_whole && lyn_strcasecmp(pk_name, "id") == 0) snprintf(key->column, sizeof(key->column), "%s", pk_name);
    else {
        static const char *const ROWID[] = {"rowid", "_rowid_", "oid", NULL}, *const AS[] = {"id", "row_id", "lyn_row_id", NULL};
        const char *rowid = free_name(cols, ROWID), *as = free_name(cols, AS);
        char *q = lyn_db_name(table), why[300] = "";
        LynBuf sql;
        lynbuf_init(&sql);
        lynbuf_appendf(&sql, "SELECT %s FROM %s LIMIT 1", rowid ? rowid : "NULL", q);
        int64_t count = 0;
        bool refused = false;
        LynVal *row = rowid ? lyn_db_query_readonly(app->db, sql.data, 1, &count, why, sizeof(why), &refused) : NULL;
        if (row) snprintf(key->column, sizeof(key->column), "%s", rowid);
        else if (npk == 1 && ident(pk_name) && !lyn_db_is_secret_column(pk_name)) { snprintf(key->column, sizeof(key->column), "%s", pk_name); key->text = !pk_whole; }
        else { n = -1; snprintf(err, cap, "The rows of %.200s have no key of one column that a page may show, so it can't say which one to delete", table); }
        if (as) snprintf(key->as, sizeof(key->as), "%s", as);
        lyn_free(row);
        lynbuf_free(&sql);
        free(q);
    }
    for (size_t i = 0; n >= 0 && i < lyn_arr_len(cols); i++) {
        const LynVal *c = lyn_arr_get(cols, i);
        const char *name = lyn_obj_get_str(c, "name", ""), *t = lyn_obj_get_str(c, "type", "");
        bool whole = lyn_strncasecmp(t, "INT", 3) == 0 || lyn_strncasecmp(t, "BIGINT", 6) == 0;
        if (lyn_strcasecmp(name, key->column) == 0 && !key->text) continue;
        if (!ident(name) || n >= max || (!all && (lyn_db_is_secret_column(name) || gives_rights(name) || strcmp(name, "created_at") == 0 || strcmp(name, "updated_at") == 0))) continue;
        snprintf(out[n].name, sizeof(out[n].name), "%s", name);
        out[n].nullable = !lyn_obj_get_int(c, "notnull", 0) && !lyn_obj_get_int(c, "pk", 0);
        snprintf(out[n].type, sizeof(out[n].type), "%s", lyn_strncasecmp(t, "BOOL", 4) == 0 ? "bool" : whole ? "int"
                 : lyn_strncasecmp(t, "REAL", 4) == 0 || lyn_strncasecmp(t, "FLO", 3) == 0 || lyn_strncasecmp(t, "DOU", 3) == 0
                   || lyn_strncasecmp(t, "NUM", 3) == 0 || lyn_strncasecmp(t, "DEC", 3) == 0 ? "float" : "string");
        n++;
    }
    lyn_free(cols);
    return n;
}

/* The table that a model or table name means: the name itself, else what the model's table would be called, whether it was
 * named in the singular or the plural. Its own spelling in out, or false. */
static bool find_table(LynApp *app, const char *model, char *out, size_t cap) {
    char plural[80] = "", one[80] = "", s[84] = "";
    if (ident(model)) { snake(model, one, sizeof(one)); table_of(model, plural, sizeof(plural)); snprintf(s, sizeof(s), "%ss", one); }
    const char *const NAMES[] = {model, one, plural, s, NULL};
    LynVal *tables = app->db ? lyn_db_tables(app->db) : lyn_arr();
    bool found = false;
    for (int k = 0; NAMES[k] && !found; k++) {
        for (size_t i = 0; *NAMES[k] && i < lyn_arr_len(tables) && !found; i++) { /* (SQLite's table names have no case) */
            const char *t = lyn_as_str(lyn_arr_get(tables, i), "");
            found = lyn_strcasecmp(t, NAMES[k]) == 0 && (size_t)snprintf(out, cap, "%s", t) < cap;
        }
    }
    lyn_free(tables);
    return found;
}

/* The migration that makes the table and hasn't run yet; its name in out */
static bool waiting_migration(LynApp *app, const char *table, char *out, size_t cap) {
    if (!app->db) return false;
    char tail[120];
    snprintf(tail, sizeof(tail), "_create_%s", table);
    LynVal *all = lyn_migrate_dir_status(app->db, app->paths->migrations);
    bool found = false;
    for (size_t i = 0; i < lyn_arr_len(all) && !found; i++) {
        char name[256];
        snprintf(name, sizeof(name), "%s", lyn_obj_get_str(lyn_arr_get(all, i), "migration", ""));
        if (ends_with(name, ".sql")) name[strlen(name) - 4] = '\0';
        found = ends_with(name, tail) && strcmp(lyn_obj_get_str(lyn_arr_get(all, i), "status", ""), "ran") != 0;
        if (found) snprintf(out, cap, "%s", name);
    }
    lyn_free(all);
    return found;
}

/* A migration that makes the table (Studio's Migrations tab and `lynroc migrate` run it); its name below the project */
static bool crud_migration(LynApp *app, const char *table, const CrudField *f, int nf, char *path, size_t cap) {
    char what[120];
    const char *dir = app->paths->migrations;
    snprintf(what, sizeof(what), "create_%s", table);
    if (!lyn_migration_path(dir, what, path, cap)) return false;
    LynBuf m;
    lynbuf_init(&m);
    char *q = lyn_db_name(table);
    bool dated = false;
    lynbuf_appendf(&m, "CREATE TABLE %s (\n    id INTEGER PRIMARY KEY AUTOINCREMENT", q);
    for (int i = 0; i < nf; i++) {
        char *c = lyn_db_name(f[i].name);
        lynbuf_appendf(&m, ",\n    %s %s", c, strcmp(f[i].type, "int") == 0 || strcmp(f[i].type, "bool") == 0 ? "INTEGER NOT NULL DEFAULT 0"
                                              : strcmp(f[i].type, "float") == 0 ? "REAL NOT NULL DEFAULT 0" : "TEXT NOT NULL DEFAULT ''");
        dated = dated || lyn_strcasecmp(f[i].name, "created_at") == 0;
        free(c);
    }
    if (!dated) lynbuf_puts(&m, ",\n    created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP");
    lynbuf_appendf(&m, "\n);\n-- down\nDROP TABLE %s;\n", q);
    free(q);
    bool ok = lyn_mkdir_p(dir) && lyn_write_file_atomic(path, m.data, m.len, 0644);
    lynbuf_free(&m);
    return ok;
}

static void crud(LynApp *app, const LynVal *b, const char *model, const char *spec, LynHttpResponse *resp) {
    char err[600] = "";
    bool virt = flag_of(b, "virtual"), open = flag_of(b, "public"), auth = flag_of(b, "auth") && !open, force = flag_of(b, "force"), cli = flag_of(b, "cli");
    if (!*model) { fail(app, resp, 400, "Model or table name is required"); return; }
    if (!app->paths->pages[0]) { fail(app, resp, 422, "This project has no pages folder (lyn.json \"pages\": false)"); return; }
    /* The table: one that is there under this name or as this model's, else made from the model's name */
    char table[200], slug[80], file[80], comp[96];
    if (app->db && lyn_db_unreadable(app->db)) { fail(app, resp, 500, app->db->last_err); return; } /* not: "there is no such table" */
    bool exists = find_table(app, model, table, sizeof(table));
    if (!exists) {
        if (!ident(model)) { fail(app, resp, 422, "There is no table of this name, and the name of a new model or table takes letters, digits and _"); return; }
        table_of(model, table, 80);
    }
    if (lyn_strncasecmp(table, "lyn_", 4) == 0 || lyn_strncasecmp(table, "_lyn_", 5) == 0) { fail(app, resp, 422, "The tables whose names start with lyn_ belong to Lyn"); return; }
    for (const char *p = table; *p; p++) if ((unsigned char)*p < 0x20) { fail(app, resp, 422, "The table has a line break or another control character in its name: rename it first"); return; }
    CrudField fields[32], given[32];
    CrudKey key = {"id", "id", false};
    int nf = exists ? table_fields(app, table, fields, 32, *spec != 0, &key, err, sizeof(err)) : 0;
    if (nf < 0) { fail(app, resp, 422, err); return; }
    if (*spec) {
        int ng = parse_fields(spec, given, 32, err, sizeof(err));
        if (ng < 0) { fail(app, resp, 422, err); return; }
        for (int i = 0; exists && i < ng; i++) {
            bool there = false;
            for (int k = 0; k < nf; k++) if (lyn_strcasecmp(fields[k].name, given[i].name) == 0) { there = true; given[i].nullable = fields[k].nullable; snprintf(given[i].name, sizeof(given[i].name), "%s", fields[k].name); }
            if (!there) { snprintf(err, sizeof(err), "The table %.200s has no column %s to edit", table, given[i].name); fail(app, resp, 422, err); return; }
        }
        memcpy(fields, given, sizeof(fields));
        nf = ng;
    }
    if (nf == 0) { fail(app, resp, 422, exists ? "The table has no columns to edit" : "There is no such table: give its fields, e.g. name:string, price:float"); return; }
    char mig[PATH_MAX] = "", path[PATH_MAX], route[100], full[140];
    if (!exists && waiting_migration(app, table, mig, sizeof(mig))) {
        snprintf(err, sizeof(err), "The migration %.300s makes the table %s and hasn't run yet: run it %s first, or delete the file", mig, table, cli ? "with " LYN_TOOL " migrate" : "in Database & Migrations");
        fail(app, resp, 409, err);
        return;
    }

    slug_of(table, slug, sizeof(slug));
    snake(slug, file, sizeof(file));
    studly(slug, comp, sizeof(comp));
    comp[0] = (char)toupper((unsigned char)comp[0]);
    lyn_source_target(app->paths->pages, file, app->paths->ext, path, sizeof(path));
    snprintf(route, sizeof(route), "/%s", file); /* a page's address is its file's name */
    for (size_t i = 0; i < lyn_arr_len(app->routes); i++) {
        const LynVal *at = lyn_arr_get(app->routes, i);
        if (strcmp(lyn_obj_get_str(at, "path", ""), route) != 0 || strcmp(lyn_paths_rel(app->paths, lyn_obj_get_str(at, "file", "")), lyn_paths_rel(app->paths, path)) == 0) continue;
        snprintf(err, sizeof(err), "%.300s already answers at %s, the address of this page", lyn_paths_rel(app->paths, lyn_obj_get_str(at, "file", "")), route);
        fail(app, resp, 409, err);
        return;
    }
    /* a second file of this name would give both another name, and what the app calls by it would be gone */
    const LynVal *const HAVE[] = {app->components, app->functions};
    snprintf(full, sizeof(full), "%s.", comp);
    for (int h = 0; h < 2; h++) for (size_t i = 0; HAVE[h] && i < HAVE[h]->u.o.len; i++) {
        const LynVal *have = HAVE[h]->u.o.entries[i].val;
        const char *in = lyn_obj_get_str(have, "file", "");
        if (strncmp(HAVE[h]->u.o.entries[i].key, full, strlen(full)) != 0 || strcmp(in, path) == 0 || (in[0] != '/' && ends_with(path, in))) continue;
        snprintf(err, sizeof(err), "%.300s is already called %s, which this page would be too", lyn_paths_rel(app->paths, in), comp);
        fail(app, resp, 409, err);
        return;
    }
    /* The accounts themselves are for administrators, unless somebody says "public" */
    char accounts[97];
    bool admin = !open && ((lyn_app_accounts_table(app, accounts) && lyn_strcasecmp(accounts, table) == 0) || lyn_strcasecmp(table, "users") == 0);
    const char *guard = admin ? "# @Auth(\"admin\")" : auth ? "# @Auth" : NULL;
    LynBuf left;
    lynbuf_init(&left);
    if (exists) columns_left_out(app->db, table, fields, nf, &left);
    char *src = crud_source(comp, file, table, slug, &key, fields, nf, virt, guard, left.data ? left.data : "");
    lynbuf_free(&left);
    LynVal *names = components_of(src, "crud" LYN_EXT, err, sizeof(err));
    int status = 500;
    bool ok = names != NULL && write_new(app->paths->pages, file, app->paths->ext, src, force, path, sizeof(path), &status, err, sizeof(err));
    if (!ok && status == 409 && cli) snprintf(err, sizeof(err), "%.400s is already there: --force replaces it", lyn_paths_rel(app->paths, path));
    lyn_free(names);
    free(src);
    if (!ok) { fail(app, resp, status, err); return; }
    mig[0] = '\0';
    if (!exists && !crud_migration(app, table, fields, nf, mig, sizeof(mig))) { fail(app, resp, 500, "The page is written, but its migration can't be"); return; }
    LynVal *o = lyn_obj();
    lyn_obj_set_bool(o, "ok", true);
    lyn_obj_set_str(o, "path", lyn_paths_rel(app->paths, path));
    lyn_obj_set_str(o, "component", comp);
    lyn_obj_set_str(o, "table", table);
    lyn_obj_set_str(o, "route", route);
    if (cli) lyn_obj_set_str(o, "access", admin ? "admin" : auth ? "auth" : "public");
    lyn_obj_set_str(o, "mode", virt ? "Virtual list (up to 5000 rows, only those in view are drawn)" : "Paginated table (25 rows a page)");
    if (*mig) lyn_obj_set_str(o, "migration", lyn_paths_rel(app->paths, mig));
    reply(resp, 200, o);
}

static void api_crud(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    const LynVal *b = lyn_body(rc->req);
    if (!TYPED(b, resp, EACH("model", "fields"), EACH("virtual", "auth", "public", "force"))) return;
    char *model = field(b, "model"), *spec = field(b, "fields");
    crud(app, b, model, spec, resp);
    free(model);
    free(spec);
}

LynVal *lyn_make_crud(LynApp *app, const LynVal *b) {
    LynHttpResponse resp;
    lyn_http_resp_init(&resp);
    char *model = field(b, "model"), *spec = field(b, "fields");
    crud(app, b, model, spec, &resp);
    free(model);
    free(spec);
    LynVal *out = lyn_json_parse(resp.body, NULL, 0);
    lyn_http_resp_free(&resp);
    return out;
}

/* =========================================================================
 * The Online Explorer: components in a GitHub repository (registry.json, or the folders of its tree)
 * ========================================================================= */

/* One demo is made at a time (a compiler takes its time and memory), and the app answers others meanwhile. When the server
 * stops, so does the demo. */
static pthread_mutex_t g_demo_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_demo_free = PTHREAD_COND_INITIALIZER;
static bool g_demo_busy, g_stopping;
static pid_t g_demo_pid;

static bool stopping(void) {
    pthread_mutex_lock(&g_demo_mu);
    bool yes = g_stopping;
    pthread_mutex_unlock(&g_demo_mu);
    return yes;
}

/* The demo that runs, or 0 before it is waited for: after that its number may be another program's. false: it has to end */
static bool demo_runs(pid_t pid) {
    pthread_mutex_lock(&g_demo_mu);
    g_demo_pid = pid;
    bool ok = !g_stopping;
    pthread_mutex_unlock(&g_demo_mu);
    return ok;
}

void lyn_studio_stop(void) {
    pthread_mutex_lock(&g_demo_mu);
    g_stopping = true;
    if (g_demo_pid > 0) kill(-g_demo_pid, SIGKILL);
    pthread_mutex_unlock(&g_demo_mu);
}

/* GET url with curl (https only, without what ~/.curlrc says, no redirects: a file and its commit come from GitHub itself or
 * not at all); the HTTP status, 0 when there was no answer */
static int curl_fetch(const char *url, LynBuf *out) {
    int fd[2];
    if (pipe(fd) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); return 0; }
    if (pid == 0) {
        dup2(fd[1], 1);
        for (int i = 3; i < 1024; i++) close(i); /* also what others wait at the end of */
        int null = open("/dev/null", O_WRONLY);
        if (null >= 0) dup2(null, 2);
        char maxsize[32];
        snprintf(maxsize, sizeof(maxsize), "%d", REMOTE_MAX_BYTES);
        char *const argv[] = {"curl", "-q", "-sS", "--proto", "=https", "--max-time", "8", "--max-filesize", maxsize,
                              "-H", "User-Agent: lyn-studio", "-H", "Accept: application/vnd.github+json",
                              "-w", "\n%{http_code}", (char *)url, NULL};
        execvp("curl", argv);
        _exit(127);
    }
    close(fd[1]);
    char buf[16384];
    bool too_big = false;
    for (;;) {
        ssize_t n = read(fd[0], buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        if (out->len + (size_t)n > REMOTE_MAX_BYTES + 16) { too_big = true; break; }
        lynbuf_append(out, buf, (size_t)n);
    }
    close(fd[0]);
    if (too_big) kill(pid, SIGKILL);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (too_big || !out->data) return 0;
    char *nl = NULL;
    for (size_t i = out->len; i > 0; i--) if (out->data[i - 1] == '\n') { nl = out->data + i - 1; break; }
    if (!nl) return 0;
    int code = atoi(nl + 1);
    out->len = (size_t)(nl - out->data);
    out->data[out->len] = '\0';
    return code;
}

/* GitHub may take its time (3 times 8 seconds): the app answers others until it is there */
static int fetch(const char *url, LynBuf *out) {
    int code = 0;
    lyn_rt_unlock();
    for (int attempt = 1; attempt <= 3; attempt++) {
        lynbuf_clear(out);
        code = curl_fetch(url, out);
        if ((code != 0 && code != 502 && code != 503 && code != 504) || stopping()) break;
        if (attempt < 3) { struct timespec t = {0, 150000000L * attempt}; nanosleep(&t, NULL); }
    }
    lyn_rt_lock();
    return code;
}

static bool valid_repo(const char *r) {
    const char *slash = strchr(r, '/');
    if (!slash || slash == r || !slash[1] || strchr(slash + 1, '/') || strlen(r) > 200) return false;
    if (strncmp(r, "./", 2) == 0 || strncmp(r, "../", 3) == 0 || strcmp(slash, "/.") == 0 || strcmp(slash, "/..") == 0) return false;
    for (const char *p = r; *p; p++) if (!isalnum((unsigned char)*p) && !strchr("_.-/", *p)) return false;
    return true;
}

static bool valid_branch(const char *b) {
    if (!*b || strstr(b, "..") || strlen(b) > 200) return false;
    for (const char *p = b; *p; p++) if (!isalnum((unsigned char)*p) && !strchr("_./-", *p)) return false;
    return true;
}

static bool is_sha(const char *s) {
    size_t n = strlen(s);
    if (n != 40 && n != 64) return false;
    for (const char *p = s; *p; p++) if (!isxdigit((unsigned char)*p)) return false;
    return true;
}

static bool plain_path(const char *f) { return *f && f[0] != '/' && !strstr(f, "..") && !strchr(f, '\\') && strlen(f) < 400; }
static bool component_file(const char *f) { return plain_path(f) && (lyn_source_end(f) || ends_with(f, ".lyn-ui.json")); }
static bool asset_file(const char *f) { return component_file(f) || (plain_path(f) && ends_with(f, ".md")); }
static bool image_file(const char *f) {
    if (!plain_path(f)) return false;
    static const char *const E[] = {".svg", ".png", ".jpg", ".jpeg", ".webp", NULL};
    for (int i = 0; E[i]; i++) {
        size_t n = strlen(f), m = strlen(E[i]);
        if (n >= m && lyn_strcasecmp(f + n - m, E[i]) == 0) return true;
    }
    return false;
}

/* https://raw.githubusercontent.com/<repo>/<ref>/<file>, every part of the file's path encoded */
static char *raw_url(const char *repo, const char *ref, const char *file) {
    LynBuf b;
    lynbuf_init(&b);
    lynbuf_appendf(&b, "https://raw.githubusercontent.com/%s/%s/", repo, ref);
    for (const unsigned char *p = (const unsigned char *)file; *p; p++) {
        if (isalnum(*p) || strchr("-_.~/", *p)) lynbuf_putc(&b, (char)*p);
        else lynbuf_appendf(&b, "%%%02X", *p);
    }
    return lynbuf_steal(&b);
}

/* The commit a branch points at (a SHA as it is); NULL with err empty when there is none, or with err. again: ask GitHub,
 * also when it is known since a moment ago */
static char *resolve_commit(const char *repo, const char *branch, bool again, char *err, size_t cap) {
    static LynVal *known = NULL;
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    if (is_sha(branch)) {
        char *s = lyn_strdup(branch);
        for (char *p = s; *p; p++) *p = (char)tolower((unsigned char)*p);
        return s;
    }
    char key[420];
    snprintf(key, sizeof(key), "%s@%s", repo, branch);
    int64_t now = (int64_t)time(NULL);
    pthread_mutex_lock(&mu);
    if (!known) known = lyn_obj();
    const LynVal *k = lyn_obj_get(known, key);
    char *hit = k && !again && now - lyn_obj_get_int(k, "at", 0) < REMOTE_COMMIT_TTL ? lyn_strdup(lyn_obj_get_str(k, "sha", "")) : NULL;
    pthread_mutex_unlock(&mu);
    if (hit) return hit;
    char url[600];
    snprintf(url, sizeof(url), "https://api.github.com/repos/%s/commits/%s", repo, branch);
    LynBuf b;
    lynbuf_init(&b);
    int code = fetch(url, &b);
    char *sha = NULL;
    if (code == 404 || code == 409 || code == 422) { /* no such repository or branch, or no commits yet */ }
    else if (code == 301 || code == 302 || code == 307 || code == 308) snprintf(err, cap, "%s has moved on GitHub: use its current owner/name", repo);
    else {
        LynVal *j = code == 200 ? lyn_json_parse_ex(b.data ? b.data : "", b.len, REMOTE_MAX_BYTES, 64, NULL, 0) : NULL;
        const char *s = lyn_obj_get_str(j, "sha", "");
        if (is_sha(s)) {
            sha = lyn_strdup(s);
            for (char *p = sha; *p; p++) *p = (char)tolower((unsigned char)*p);
            pthread_mutex_lock(&mu);
            LynVal *e = lyn_obj();
            lyn_obj_set_str(e, "sha", sha);
            lyn_obj_set_int(e, "at", now);
            lyn_obj_set(known, key, e);
            pthread_mutex_unlock(&mu);
        } else snprintf(err, cap, "Could not resolve %s@%s to a commit (HTTP %d)", repo, branch, code);
        lyn_free(j);
    }
    lynbuf_free(&b);
    return sha;
}

static LynVal *item(const char *name, const char *version, const char *desc, const char *category, const char *author,
                    const char *website, const char *date, LynVal *tags, const char *file, const char *demo, const char *docs,
                    const char *faq, const char *image, const char *repo, const char *commit) {
    LynVal *o = lyn_obj();
    lyn_obj_set_str(o, "name", name);
    lyn_obj_set_str(o, "version", version);
    lyn_obj_set_str(o, "description", desc);
    lyn_obj_set_str(o, "category", category);
    lyn_obj_set_str(o, "author", author);
    lyn_obj_set(o, "website", website && *website ? lyn_str(website) : lyn_null());
    lyn_obj_set_str(o, "contributedAt", date ? date : "");
    lyn_obj_set(o, "tags", tags);
    lyn_obj_set_str(o, "file", file);
    lyn_obj_set(o, "demo", demo ? lyn_str(demo) : lyn_null());
    lyn_obj_set(o, "docs", docs ? lyn_str(docs) : lyn_null());
    lyn_obj_set(o, "faq", faq ? lyn_str(faq) : lyn_null());
    lyn_obj_set(o, "image", image ? lyn_str(image) : lyn_null());
    if (image) { char *u = raw_url(repo, commit, image); lyn_obj_set_str(o, "imageUrl", u); free(u); }
    else lyn_obj_set(o, "imageUrl", lyn_null());
    lyn_obj_set_str(o, "kind", ends_with(file, ".lyn-ui.json") ? "bundle" : "lyn");
    return o;
}

/* An entry of a library's list with the values this reads: anyone may have written it, so a number is text and anything
 * else than text is as if it weren't there. To free */
static LynVal *texts_in(const LynVal *e) {
    LynVal *o = lyn_obj();
    for (size_t i = 0; e && e->type == LYN_OBJ && i < e->u.o.len; i++) {
        const LynVal *v = e->u.o.entries[i].val;
        if (v->type != LYN_STR && v->type != LYN_INT && v->type != LYN_DOUBLE) continue;
        char *s = lyn_to_cstr_alloc(v);
        if (*s) lyn_obj_set_str(o, e->u.o.entries[i].key, s);
        free(s);
    }
    return o;
}

static const char *str_or_null(const LynVal *o, const char *k, bool (*ok)(const char *)) {
    const char *v = lyn_obj_get_str(o, k, "");
    while (*v == '/') v++;
    return *v && ok(v) ? v : NULL;
}

static bool http_url(const char *u) { return u && (strncmp(u, "https://", 8) == 0 || strncmp(u, "http://", 7) == 0) && !strpbrk(u, " \"'<>"); }

static void stem_of(const char *file, char *out, size_t cap) {
    const char *base = strrchr(file, '/') ? strrchr(file, '/') + 1 : file;
    size_t n = strlen(base);
    if (ends_with(base, ".lyn-ui.json")) n -= 12;
    else n -= lyn_source_end(base);
    snprintf(out, cap, "%.*s", (int)n, base);
}

/* A path segment of [A-Za-z0-9_-] */
static bool segment(const char *s, size_t n) {
    if (!n) return false;
    for (size_t i = 0; i < n; i++) if (!isalnum((unsigned char)s[i]) && s[i] != '_' && s[i] != '-') return false;
    return true;
}

static void title_case(const char *s, size_t n, char *out, size_t cap) {
    size_t w = 0;
    bool up = true;
    for (size_t i = 0; i < n && w + 1 < cap; i++) {
        char c = s[i] == '-' || s[i] == '_' ? ' ' : s[i];
        out[w++] = up ? (char)toupper((unsigned char)c) : c;
        up = c == ' ';
    }
    out[w] = '\0';
}

static LynVal *finalize(const char *repo, const char *branch, const char *source, LynVal *items, const char *commit) {
    LynVal *cats = lyn_obj(), *tags = lyn_obj();
    for (size_t i = 0; i < lyn_arr_len(items); i++) {
        const LynVal *it = lyn_arr_get(items, i), *ts = lyn_obj_get(it, "tags");
        const char *c = lyn_obj_get_str(it, "category", "General");
        if (*c) lyn_obj_set_bool(cats, c, true);
        for (size_t j = 0; j < lyn_arr_len(ts); j++) {
            char *t = lyn_trim_alloc(lyn_as_str(lyn_arr_get(ts, j), ""));
            for (char *p = t; *p; p++) *p = (char)tolower((unsigned char)*p);
            if (*t) lyn_obj_set_bool(tags, t, true);
            free(t);
        }
    }
    LynVal *catl = lyn_arr(), *tagl = lyn_arr();
    for (size_t i = 0; i < cats->u.o.len; i++) lyn_arr_push(catl, lyn_str(cats->u.o.entries[i].key));
    for (size_t i = 0; i < tags->u.o.len; i++) lyn_arr_push(tagl, lyn_str(tags->u.o.entries[i].key));
    if (lyn_arr_len(catl) > 1) qsort(catl->u.a.items, lyn_arr_len(catl), sizeof(LynVal *), cmp_str_vals);
    if (lyn_arr_len(tagl) > 1) qsort(tagl->u.a.items, lyn_arr_len(tagl), sizeof(LynVal *), cmp_str_vals);
    lyn_free(cats);
    lyn_free(tags);
    LynVal *o = lyn_obj();
    lyn_obj_set_str(o, "repo", repo);
    lyn_obj_set_str(o, "branch", branch);
    lyn_obj_set(o, "commit", commit ? lyn_str(commit) : lyn_null());
    lyn_obj_set_str(o, "source", source);
    lyn_obj_set_bool(o, "empty", lyn_arr_len(items) == 0);
    lyn_obj_set_bool(o, "cached", false);
    lyn_obj_set(o, "categories", catl);
    lyn_obj_set(o, "tags", tagl);
    lyn_obj_set(o, "items", items);
    return o;
}

static LynVal *from_registry(const LynVal *data, const char *repo, const char *commit) {
    const LynVal *raw = lyn_obj_get(data, "components");
    if (!raw && data->type == LYN_ARR) raw = data;
    LynVal *items = lyn_arr();
    char owner[200];
    snprintf(owner, sizeof(owner), "%.*s", (int)(strchr(repo, '/') - repo), repo);
    for (size_t i = 0; raw && i < lyn_arr_len(raw); i++) {
        LynVal *e = texts_in(lyn_arr_get(raw, i)), *contrib = texts_in(lyn_obj_get(lyn_arr_get(raw, i), "contributor"));
        const char *file = lyn_obj_get_str(e, "file", "");
        while (*file == '/') file++;
        if (!component_file(file)) { lyn_free(e); lyn_free(contrib); continue; }
        char stem[128];
        stem_of(file, stem, sizeof(stem));
        const char *website = lyn_obj_get_str(contrib, "website", lyn_obj_get_str(e, "website", ""));
        LynVal *tags = lyn_arr();
        const LynVal *ts = lyn_obj_get(lyn_arr_get(raw, i), "tags");
        for (size_t j = 0; ts && ts->type == LYN_ARR && j < lyn_arr_len(ts); j++) {
            const LynVal *t = lyn_arr_get(ts, j);
            if (t->type != LYN_STR && t->type != LYN_INT && t->type != LYN_DOUBLE) continue;
            char *s = lyn_to_cstr_alloc(t);
            if (*s) lyn_arr_push(tags, lyn_str(s));
            free(s);
        }
        lyn_arr_push(items, item(lyn_obj_get_str(e, "name", stem), lyn_obj_get_str(e, "version", "1.0.0"), lyn_obj_get_str(e, "description", ""),
                                 lyn_obj_get_str(e, "category", "General"), lyn_obj_get_str(contrib, "name", lyn_obj_get_str(e, "author", owner)),
                                 http_url(website) ? website : NULL,
                                 lyn_obj_get_str(contrib, "date", lyn_obj_get_str(e, "contributedAt", lyn_obj_get_str(e, "date", ""))), tags, file,
                                 str_or_null(e, "demo", asset_file), str_or_null(e, "docs", asset_file), str_or_null(e, "faq", asset_file),
                                 str_or_null(e, "image", image_file), repo, commit));
        lyn_free(e);
        lyn_free(contrib);
    }
    return items;
}

/* components/<Category>/<Name>/<part>/..., or [components/]<Name>/<part>/...; part: component demo docs faq preview */
static LynVal *from_tree(const LynVal *tree, const char *repo, const char *commit) {
    LynVal *groups = lyn_obj(), *standalone = lyn_arr();
    static const char *const PARTS[] = {"component", "demo", "docs", "faq", "preview", NULL};
    for (size_t i = 0; i < lyn_arr_len(tree); i++) {
        const LynVal *node = lyn_arr_get(tree, i);
        if (strcmp(lyn_obj_get_str(node, "type", ""), "blob") != 0) continue;
        const char *path = lyn_obj_get_str(node, "path", "");
        const char *segs[5];
        size_t lens[5], n = 0;
        for (const char *p = path; n < 5;) {
            const char *s = strchr(p, '/');
            segs[n] = p;
            lens[n] = s ? (size_t)(s - p) : strlen(p);
            n++;
            if (!s) break;
            p = s + 1;
        }
        int part = -1;
        char key[300] = "", name[128] = "", cat[128] = "Components";
        for (int form = 0; form < 2 && part < 0; form++) {
            /* form 0: components/<Category>/<Name>/<part>/...; form 1: [components/]<Name>/<part>/... */
            size_t base = form == 0 ? 1 : (n >= 3 && lens[0] == 10 && strncmp(segs[0], "components", 10) == 0 ? 1 : 0);
            if (form == 0 && !(n >= 5 && lens[0] == 10 && strncmp(segs[0], "components", 10) == 0)) continue;
            size_t name_at = form == 0 ? 2 : base, part_at = name_at + 1;
            if (part_at + 1 >= n + 0 && !(part_at < n - 1)) continue;
            if (form == 0 && !segment(segs[1], lens[1])) continue;
            if (!segment(segs[name_at], lens[name_at])) continue;
            for (int k = 0; PARTS[k]; k++)
                if (lens[part_at] == strlen(PARTS[k]) && strncmp(segs[part_at], PARTS[k], lens[part_at]) == 0) part = k;
            if (part < 0) continue;
            snprintf(name, sizeof(name), "%.*s", (int)lens[name_at], segs[name_at]);
            if (form == 0) title_case(segs[1], lens[1], cat, sizeof(cat));
            snprintf(key, sizeof(key), "%s/%s", cat, name);
            if (form == 1) snprintf(key, sizeof(key), "%s", name);
        }
        if (part < 0) {
            if (component_file(path)) lyn_arr_push(standalone, lyn_str(path));
            continue;
        }
        LynVal *g = lyn_obj_get(groups, key);
        if (!g) {
            g = lyn_obj();
            lyn_obj_set_str(g, "name", name);
            lyn_obj_set_str(g, "category", cat);
            lyn_obj_set(groups, key, g);
        }
        static const char *const SLOT[] = {"file", "demo", "docs", "faq", "image"};
        bool ok = part == 0 ? component_file(path) : part == 4 ? image_file(path) : asset_file(path);
        if (ok && !lyn_obj_has(g, SLOT[part])) lyn_obj_set_str(g, SLOT[part], path);
    }
    LynVal *items = lyn_arr();
    char owner[200], site[260];
    snprintf(owner, sizeof(owner), "%.*s", (int)(strchr(repo, '/') - repo), repo);
    snprintf(site, sizeof(site), "https://github.com/%s", owner);
    for (size_t i = 0; i < groups->u.o.len; i++) {
        const LynVal *g = groups->u.o.entries[i].val;
        const char *file = lyn_obj_get_str(g, "file", NULL);
        if (!file) continue;
        char cat_low[128], desc[300];
        snprintf(cat_low, sizeof(cat_low), "%s", lyn_obj_get_str(g, "category", ""));
        for (char *p = cat_low; *p; p++) *p = (char)tolower((unsigned char)*p);
        LynVal *tags = lyn_arr();
        lyn_arr_push(tags, lyn_str(cat_low));
        lyn_arr_push(tags, lyn_str(ends_with(file, ".lyn-ui.json") ? "bundle" : "lyn"));
        if (lyn_obj_has(g, "demo")) lyn_arr_push(tags, lyn_str("demo"));
        if (lyn_obj_has(g, "docs")) lyn_arr_push(tags, lyn_str("docs"));
        if (lyn_obj_has(g, "faq")) lyn_arr_push(tags, lyn_str("faq"));
        snprintf(desc, sizeof(desc), "Component package from %s", repo);
        lyn_arr_push(items, item(lyn_obj_get_str(g, "name", ""), "1.0.0", desc, lyn_obj_get_str(g, "category", ""), owner, site, "", tags, file,
                                 lyn_obj_get_str(g, "demo", NULL), lyn_obj_get_str(g, "docs", NULL), lyn_obj_get_str(g, "faq", NULL),
                                 lyn_obj_get_str(g, "image", NULL), repo, commit));
    }
    for (size_t i = 0; i < lyn_arr_len(standalone); i++) {
        const char *file = lyn_as_str(lyn_arr_get(standalone, i), "");
        char stem[128], cat[128] = "General", desc[600], cat_low[128];
        stem_of(file, stem, sizeof(stem));
        const char *slash = strrchr(file, '/');
        if (slash) {
            const char *dir = slash;
            while (dir > file && dir[-1] != '/') dir--;
            snprintf(cat, sizeof(cat), "%.*s", (int)(slash - dir), dir);
            cat[0] = (char)toupper((unsigned char)cat[0]);
        }
        snprintf(cat_low, sizeof(cat_low), "%s", cat);
        for (char *p = cat_low; *p; p++) *p = (char)tolower((unsigned char)*p);
        snprintf(desc, sizeof(desc), "Component from %s (%s)", repo, file);
        LynVal *tags = lyn_arr();
        lyn_arr_push(tags, lyn_str(cat_low));
        lyn_arr_push(tags, lyn_str(ends_with(file, ".lyn-ui.json") ? "bundle" : "lyn"));
        lyn_arr_push(items, item(stem, "1.0.0", desc, cat, owner, NULL, "", tags, file, NULL, NULL, NULL, NULL, repo, commit));
    }
    lyn_free(groups);
    lyn_free(standalone);
    return items;
}

static LynVal *remote_list(LynApp *app, const char *repo, const char *branch, bool refresh, char *err, size_t cap) {
    char hex[65], key[420], cache_file[PATH_MAX];
    snprintf(key, sizeof(key), "%s@%s", repo, branch);
    lyn_sha256_hex((const uint8_t *)key, strlen(key), hex);
    snprintf(cache_file, sizeof(cache_file), "%s/remote-ui-%s.json", app->paths->cache, hex);
    struct stat st;
    if (!refresh && stat(cache_file, &st) == 0 && time(NULL) - st.st_mtime >= 0 && time(NULL) - st.st_mtime < REMOTE_CACHE_TTL) {
        size_t n = 0;
        char *raw = lyn_read_file_alloc(cache_file, &n);
        LynVal *v = raw ? lyn_json_parse_ex(raw, n, 16 * REMOTE_MAX_BYTES, 64, NULL, 0) : NULL;
        free(raw);
        if (v && lyn_obj_get(v, "items")) { lyn_obj_set_bool(v, "cached", true); return v; }
        lyn_free(v);
    }
    char *commit = resolve_commit(repo, branch, refresh, err, cap);
    LynVal *result = NULL;
    if (!commit) {
        if (*err) return NULL;
        result = finalize(repo, branch, "github", lyn_arr(), NULL);
    } else {
        char *url = raw_url(repo, commit, "registry.json");
        LynBuf b;
        lynbuf_init(&b);
        int code = fetch(url, &b);
        free(url);
        LynVal *reg = code == 200 ? lyn_json_parse_ex(b.data ? b.data : "", b.len, REMOTE_MAX_BYTES, 64, NULL, 0) : NULL;
        if (reg && (reg->type == LYN_OBJ || reg->type == LYN_ARR)) result = finalize(repo, branch, "registry.json", from_registry(reg, repo, commit), commit);
        lyn_free(reg);
        if (!result) {
            char tree_url[600];
            snprintf(tree_url, sizeof(tree_url), "https://api.github.com/repos/%s/git/trees/%s?recursive=1", repo, commit);
            lynbuf_clear(&b);
            code = fetch(tree_url, &b);
            if (code == 404 || code == 409) result = finalize(repo, branch, "github", lyn_arr(), commit);
            else if (code != 200) snprintf(err, cap, "Could not query GitHub repository %s (HTTP %d)", repo, code);
            else {
                LynVal *tree = lyn_json_parse_ex(b.data ? b.data : "", b.len, REMOTE_MAX_BYTES, 64, NULL, 0);
                result = finalize(repo, branch, "github-tree", from_tree(lyn_obj_get(tree, "tree"), repo, commit), commit);
                lyn_free(tree);
            }
        }
        lynbuf_free(&b);
        free(commit);
    }
    if (result) {
        char *js = lyn_json_stringify(result);
        lyn_mkdir_p(app->paths->cache);
        lyn_write_file_atomic(cache_file, js, strlen(js), 0644);
        free(js);
    }
    return result;
}

/* {file, kind, source, bundle, repo, branch, commit, url, sha256}, or NULL with err */
static LynVal *remote_preview(const char *file, const char *repo, const char *branch, char *err, size_t cap) {
    while (*file == '/') file++;
    if (!asset_file(file)) { snprintf(err, cap, "Invalid remote component file path: '%s'", file); return NULL; }
    char *commit = resolve_commit(repo, branch, false, err, cap);
    if (!commit) { if (!*err) snprintf(err, cap, "%s has no branch or commit '%s'", repo, branch); return NULL; }
    char *url = raw_url(repo, commit, file);
    LynBuf b;
    lynbuf_init(&b);
    int code = fetch(url, &b);
    if (code >= 500) { /* the CDN had a bad moment: the contents API has the same file */
        LynBuf api;
        lynbuf_init(&api);
        char *enc = raw_url("x/x", "x", file); /* the file's path, encoded */
        LynBuf u;
        lynbuf_init(&u);
        lynbuf_appendf(&u, "https://api.github.com/repos/%s/contents/%s?ref=%s", repo, enc + strlen("https://raw.githubusercontent.com/x/x/x/"), commit);
        free(enc);
        if (fetch(u.data, &api) == 200) {
            LynVal *j = lyn_json_parse_ex(api.data ? api.data : "", api.len, 2 * REMOTE_MAX_BYTES, 16, NULL, 0);
            const char *c = lyn_obj_get_str(j, "content", NULL);
            if (c) {
                LynBuf clean;
                lynbuf_init(&clean);
                for (const char *p = c; *p; p++) if (*p != '\n' && *p != '\r') lynbuf_putc(&clean, *p);
                size_t n = 0;
                uint8_t *raw = lyn_b64_decode(clean.data ? clean.data : "", &n);
                if (raw) { lynbuf_clear(&b); lynbuf_append(&b, (const char *)raw, n); code = 200; free(raw); }
                lynbuf_free(&clean);
            }
            lyn_free(j);
        }
        lynbuf_free(&u);
        lynbuf_free(&api);
    }
    if (code != 200) {
        snprintf(err, cap, "Could not fetch %s from %s (HTTP %d)", file, repo, code);
        free(url); free(commit); lynbuf_free(&b);
        return NULL;
    }
    char hex[65];
    lyn_sha256_hex((const uint8_t *)(b.data ? b.data : ""), b.len, hex);
    LynVal *o = lyn_obj();
    lyn_obj_set_str(o, "file", file);
    if (ends_with(file, ".lyn-ui.json")) {
        LynVal *bundle = lyn_json_parse_ex(b.data ? b.data : "", b.len, REMOTE_MAX_BYTES, 32, NULL, 0);
        const char *src = bundle && bundle->type == LYN_OBJ ? lyn_obj_get_str(bundle, "source", NULL) : NULL;
        lyn_obj_set_str(o, "kind", "bundle");
        lyn_obj_set(o, "source", src ? lyn_str(src) : lyn_strn(b.data ? b.data : "", b.len));
        lyn_obj_set(o, "bundle", bundle && bundle->type == LYN_OBJ ? bundle : (lyn_free(bundle), lyn_null()));
    } else {
        lyn_obj_set_str(o, "kind", ends_with(file, ".md") ? "markdown" : "lyn");
        lyn_obj_set(o, "source", lyn_strn(b.data ? b.data : "", b.len));
        lyn_obj_set(o, "bundle", lyn_null());
    }
    lyn_obj_set_str(o, "repo", repo);
    lyn_obj_set_str(o, "branch", branch);
    lyn_obj_set_str(o, "commit", commit);
    lyn_obj_set_str(o, "url", url);
    lyn_obj_set_str(o, "sha256", hex);
    free(url);
    free(commit);
    lynbuf_free(&b);
    return o;
}

static void repo_branch(const LynVal *from, char *repo, size_t rcap, char *branch, size_t bcap) {
    char *r = field(from, "repo"), *b = field(from, "branch");
    snprintf(repo, rcap, "%s", *r ? r : LYN_COMPONENTS_REPO);
    snprintf(branch, bcap, "%s", *b ? b : "main");
    free(r);
    free(b);
}

static bool check_repo_branch(const LynApp *app, const char *repo, const char *branch, LynHttpResponse *resp) {
    char msg[600];
    if (!valid_repo(repo)) { snprintf(msg, sizeof(msg), "Invalid GitHub repository format '%.300s' (expected owner/repo)", repo); fail(app, resp, 422, msg); return false; }
    if (!valid_branch(branch)) { snprintf(msg, sizeof(msg), "Invalid branch name: '%.300s'", branch); fail(app, resp, 422, msg); return false; }
    return true;
}

static void api_remote(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    const LynVal *q = lyn_obj_get(rc->req, "query");
    char repo[256], branch[256], err[600] = "";
    repo_branch(q, repo, sizeof(repo), branch, sizeof(branch));
    if (!check_repo_branch(app, repo, branch, resp)) return;
    LynVal *data = remote_list(app, repo, branch, strcmp(lyn_obj_get_str(q, "refresh", "0"), "1") == 0, err, sizeof(err));
    if (!data) { fail(app, resp, 502, err); return; }
    LynVal *items = lyn_obj_get(data, "items");
    for (size_t i = 0; i < lyn_arr_len(items); i++) {
        LynVal *it = lyn_arr_get(items, i);
        char path[PATH_MAX];
        lyn_source_target(components_dir(app), lyn_obj_get_str(it, "name", ""), app->paths->ext, path, sizeof(path));
        lyn_obj_set_bool(it, "installed", safe_name(lyn_obj_get_str(it, "name", "")) && is_file(path));
    }
    lyn_obj_set_str(data, "componentsDir", lyn_paths_rel(app->paths, components_dir(app)));
    lyn_obj_set_str(data, "componentsNamespace", "");
    reply(resp, 200, data);
}

static void api_preview(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    const LynVal *q = lyn_obj_get(rc->req, "query");
    char repo[256], branch[256], err[600] = "";
    repo_branch(q, repo, sizeof(repo), branch, sizeof(branch));
    char *file = field(q, "file");
    if (!*file) { free(file); fail(app, resp, 400, "File parameter is required"); return; }
    if (!check_repo_branch(app, repo, branch, resp)) { free(file); return; }
    LynVal *p = remote_preview(file, repo, branch, err, sizeof(err));
    free(file);
    if (!p) fail(app, resp, 502, err);
    else reply(resp, 200, p);
}

/* The lock file in the project's folder: {"components": {"<path>": {repo, branch, commit, file, url, sourceSha256, sha256, installedAt}}} */
static void api_remote_install(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    const LynVal *b = lyn_body(rc->req);
    if (!TYPED(b, resp, EACH("file", "repo", "branch", "commit"), EACH("force"))) return;
    char repo[256], branch[256], err[600] = "";
    repo_branch(b, repo, sizeof(repo), branch, sizeof(branch));
    char *file = field(b, "file"), *commit = field(b, "commit");
    bool force = flag_of(b, "force");
    if (!*file) { free(file); free(commit); fail(app, resp, 400, "Component file is required"); return; }
    if (*commit && !is_sha(commit)) { /* not: then install what the branch points at, which nobody has looked at */
        free(file); free(commit); fail(app, resp, 422, "\"commit\" has to be a whole commit SHA (40 or 64 hex digits)"); return;
    }
    if (!check_repo_branch(app, repo, branch, resp)) { free(file); free(commit); return; }
    while (*file == '/') memmove(file, file + 1, strlen(file));
    if (!component_file(file)) {
        snprintf(err, sizeof(err), "Only " LYN_EXT ", " LYN_EXT_SHORT " or .lyn-ui.json component files can be installed: '%.300s'", file);
        free(file); free(commit); fail(app, resp, 422, err); return;
    }
    /* the commit the user looked at, not whatever the branch points at by now */
    LynVal *p = remote_preview(file, repo, *commit ? commit : branch, err, sizeof(err));
    free(commit);
    if (!p) { free(file); fail(app, resp, 502, err); return; }
    char lock_path[PATH_MAX];
    snprintf(lock_path, sizeof(lock_path), "%s/%s", app->root_dir, LOCK_FILE);
    size_t ln = 0;
    char *raw = lyn_read_file_alloc(lock_path, &ln);
    LynVal *lock = raw ? lyn_json_parse_ex(raw, ln, 16 * REMOTE_MAX_BYTES, 32, NULL, 0) : NULL;
    free(raw);
    if (!lock || lock->type != LYN_OBJ) { lyn_free(lock); lock = lyn_obj(); }
    if (!lyn_obj_get(lock, "components") || lyn_obj_get(lock, "components")->type != LYN_OBJ) lyn_obj_set(lock, "components", lyn_obj());
    LynVal *entries = lyn_obj_get(lock, "components");
    for (size_t i = 0; i < entries->u.o.len; i++) {
        const LynVal *e = entries->u.o.entries[i].val;
        if (strcmp(lyn_obj_get_str(e, "repo", ""), repo) == 0 && strcmp(lyn_obj_get_str(e, "file", ""), file) == 0 &&
            strcmp(lyn_obj_get_str(e, "commit", ""), lyn_obj_get_str(p, "commit", "")) == 0 &&
            strcmp(lyn_obj_get_str(e, "sourceSha256", ""), lyn_obj_get_str(p, "sha256", "")) != 0) {
            snprintf(err, sizeof(err), "%s from %s@%s doesn't match the sha256 in %s: the download was changed on the way, nothing was installed",
                     file, repo, lyn_obj_get_str(p, "commit", ""), LOCK_FILE);
            lyn_free(lock); lyn_free(p); free(file);
            fail(app, resp, 409, err);
            return;
        }
    }
    int status = 500;
    char *path;
    if (strcmp(lyn_obj_get_str(p, "kind", ""), "bundle") == 0) {
        char *json = lyn_obj_get(p, "bundle") && lyn_obj_get(p, "bundle")->type == LYN_OBJ ? lyn_json_stringify(lyn_obj_get(p, "bundle")) : lyn_strdup(lyn_obj_get_str(p, "source", ""));
        path = install_bundle(app, json, strlen(json), force, &status, err, sizeof(err));
        free(json);
    } else {
        char stem[128];
        stem_of(file, stem, sizeof(stem));
        path = install_source(app, stem, lyn_obj_get_str(p, "source", ""), NULL, force, &status, err, sizeof(err));
    }
    if (!path) { lyn_free(lock); lyn_free(p); free(file); fail(app, resp, status, err); return; }
    size_t fl = 0;
    char *written = lyn_read_file_alloc(path, &fl), hex[65], when[32];
    lyn_sha256_hex((const uint8_t *)(written ? written : ""), fl, hex);
    free(written);
    time_t now = time(NULL);
    struct tm tmv;
    gmtime_r(&now, &tmv);
    strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", &tmv);
    LynVal *e = lyn_obj();
    lyn_obj_set_str(e, "repo", repo);
    lyn_obj_set_str(e, "branch", branch);
    lyn_obj_set_str(e, "commit", lyn_obj_get_str(p, "commit", ""));
    lyn_obj_set_str(e, "file", file);
    lyn_obj_set_str(e, "url", lyn_obj_get_str(p, "url", ""));
    lyn_obj_set_str(e, "sourceSha256", lyn_obj_get_str(p, "sha256", ""));
    lyn_obj_set_str(e, "sha256", hex);
    lyn_obj_set_str(e, "installedAt", when);
    lyn_obj_set(entries, lyn_paths_rel(app->paths, path), e);
    char *js = lyn_json_stringify(lock);
    LynBuf out;
    lynbuf_init(&out);
    lynbuf_puts(&out, js);
    lynbuf_putc(&out, '\n');
    bool locked = lyn_write_file_atomic(lock_path, out.data, out.len, 0644);
    lynbuf_free(&out);
    free(js);
    if (!locked) {
        snprintf(err, sizeof(err), "Installed %s, but could not write %s", lyn_paths_rel(app->paths, path), LOCK_FILE);
        fail(app, resp, 500, err);
    } else {
        LynVal *o = lyn_obj();
        lyn_obj_set_bool(o, "ok", true);
        lyn_obj_set_str(o, "path", lyn_paths_rel(app->paths, path));
        lyn_obj_set_str(o, "namespace", "");
        lyn_obj_set_str(o, "commit", lyn_obj_get_str(p, "commit", ""));
        lyn_obj_set_str(o, "sha256", hex);
        reply(resp, 200, o);
    }
    lyn_free(lock);
    lyn_free(p);
    free(path);
    free(file);
}

/* ---- A demo runs in a process of its own: when it crashes or never ends, the app goes on, and it gets neither the
 * app's memory nor what is set in its environment. When it is compiled, it can only draw its page (lyn_sandbox). ---- */

enum { DEMO_BROKEN = 3, DEMO_OPEN = 4, DEMO_THREW = 5, DEMO_SLOW = 200, DEMO_ENDED = 201, DEMO_LARGE = 202, DEMO_HEAVY = 203, DEMO_STOPPED = 204 };
enum { DEMO_SECONDS = 40, DEMO_RUNS = 10, DEMO_WAITS = 30, DEMO_MAX = 4 * 1024 * 1024, DEMO_MAX_FILE = 64 * 1024 * 1024, DEMO_KEPT = 24 * 3600 };
#define DEMO_MEMORY (512LL * 1024 * 1024)

static bool g_open; /* it is compiled and can't be confined */
static bool demo_is_compiled(const char *dir, char *why, size_t cap) {
    alarm(DEMO_RUNS); /* the compiler may have been slow, the demo itself has no reason to be */
    g_open = !lyn_sandbox(dir, why, cap);
    return !g_open;
}

/* lynroc studio:demo <dir>: prints the page /. Only Studio starts it. */
int lyn_studio_print_demo(const char *dir) {
    LynVal *errors = NULL;
    struct rlimit none = {0, 0}, file = {DEMO_MAX_FILE, DEMO_MAX_FILE};
    setrlimit(RLIMIT_CORE, &none);
    setrlimit(RLIMIT_FSIZE, &file); /* it doesn't fill the disk with one file */
    fflush(stdout);
    int page = dup(STDOUT_FILENO); /* what the demo prints doesn't get into its page */
    dup2(STDERR_FILENO, STDOUT_FILENO);
    char why[300] = "";
    if (!lyn_sandbox_works(why, sizeof(why))) { fprintf(stderr, "%s\n", why); return DEMO_OPEN; }
    lyn_tool_reads_only(dir);
    lyn_app_before_load = demo_is_compiled;
    LynApp *d = lyn_app_load(dir, &errors);
    if (!d) {
        for (size_t i = 0; i < lyn_arr_len(errors); i++) fprintf(stderr, "%s\n", lyn_obj_get_str(lyn_arr_get(errors, i), "message", ""));
        lyn_free(errors);
        return g_open ? DEMO_OPEN : DEMO_BROKEN;
    }
    lyn_free(errors);
    const char *index = NULL;
    for (size_t i = 0; i < lyn_arr_len(d->routes) && !index; i++)
        if (strcmp(lyn_obj_get_str(lyn_arr_get(d->routes, i), "path", ""), "/") == 0) index = lyn_obj_get_str(lyn_arr_get(d->routes, i), "component", NULL);
    LynVal *req = lyn_obj();
    lyn_obj_set_str(req, "method", "GET");
    lyn_obj_set_str(req, "path", "/");
    lyn_obj_set(req, "query", lyn_obj());
    lyn_obj_set(req, "headers", lyn_obj());
    LynReqCtx rc;
    lyn_req_init(&rc, d, req);
    rc.dev = false;      /* no reloading: Studio draws it again */
    rc.inline_js = true; /* its frame has an origin of its own, which gets no files from this server */
    char *body = index ? lyn_render_page(&rc, index, NULL, "") : lyn_strdup("<p>The demo has no page.</p>");
    bool threw = rc.err_status != 0; /* the page would come without what it couldn't make */
    if (threw) fprintf(stderr, "%s\n", rc.err_msg);
    char *doc = threw ? lyn_strdup("") : lyn_render_document(&rc, body);
    bool ok = true;
    for (size_t at = 0, n = strlen(doc); ok && at < n;) {
        ssize_t w = write(page, doc + at, n - at);
        if (w > 0) at += (size_t)w; else ok = w < 0 && errno == EINTR;
    }
    free(body);
    free(doc);
    lyn_req_free(&rc);
    lyn_free(req);
    lyn_app_free(d);
    return threw ? DEMO_THREW : ok ? 0 : 1;
}

/* The memory a process uses, in bytes; 0: not known */
static int64_t memory_of(pid_t pid) {
#if defined(__APPLE__)
    struct rusage_info_v0 u;
    return proc_pid_rusage(pid, RUSAGE_INFO_V0, (rusage_info_t *)&u) == 0 ? (int64_t)u.ri_phys_footprint : 0;
#else
    char p[64];
    snprintf(p, sizeof(p), "/proc/%ld/statm", (long)pid);
    FILE *f = fopen(p, "r");
    long all = 0, resident = 0;
    int got = f ? fscanf(f, "%ld %ld", &all, &resident) : 0;
    if (f) fclose(f);
    return got == 2 ? (int64_t)resident * sysconf(_SC_PAGESIZE) : 0;
#endif
}

static bool has_ended(pid_t pid) {
    siginfo_t info;
    memset(&info, 0, sizeof(info));
    return waitid(P_PID, (id_t)pid, &info, WEXITED | WNOHANG | WNOWAIT) != 0 || info.si_pid == pid;
}

/* 0 and the page in out, or why not: DEMO_*, or how the program ended; what it said is in says */
static int run_apart(const char *dir, LynBuf *out, LynBuf *says) {
    static const char *const GIVE[] = {"PATH", "LANG", "LYN_ROC", "SDKROOT", "DEVELOPER_DIR", NULL}; /* what the compiler may need */
    char self[PATH_MAX], tmp[PATH_MAX], *envp[8];
    int o[2], e[2], n = 0;
    if (!lyn_own_path(self, sizeof(self))) { lynbuf_puts(says, LYN_TOOL " doesn't find itself\n"); return DEMO_ENDED; }
    /* a home and a temporary folder of its own: ~/.ssh, ~/.netrc and what others keep there aren't where it looks */
    if ((size_t)snprintf(tmp, sizeof(tmp), "%s/tmp", dir) >= sizeof(tmp) || !lyn_delete_tree(tmp) || !lyn_mkdir_p(tmp)) return DEMO_ENDED;
    if (pipe(o) != 0) return DEMO_ENDED;
    if (pipe(e) != 0) { close(o[0]); close(o[1]); return DEMO_ENDED; }
    for (int i = 0; GIVE[i]; i++) {
        const char *v = getenv(GIVE[i]);
        if (!v) continue;
        size_t room = strlen(GIVE[i]) + strlen(v) + 2;
        envp[n] = (char *)malloc(room);
        snprintf(envp[n++], room, "%s=%s", GIVE[i], v);
    }
    for (int i = 0; i < 2; i++) {
        size_t room = strlen(tmp) + 8;
        envp[n] = (char *)malloc(room);
        snprintf(envp[n++], room, "%s=%s", i ? "TMPDIR" : "HOME", tmp);
    }
    envp[n] = NULL;
    char *const argv[] = {LYN_TOOL, "studio:demo", (char *)dir, NULL};
    fflush(NULL);
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0); /* it and what it starts are stopped together */
        dup2(o[1], STDOUT_FILENO);
        dup2(e[1], STDERR_FILENO);
        for (int fd = 3; fd < 1024; fd++) close(fd); /* the app's connections and its database */
        if (chdir(tmp) == 0) execve(self, argv, envp);
        _exit(127);
    }
    if (pid > 0) setpgid(pid, pid); /* (whoever of the two is first) */
    close(o[1]);
    close(e[1]);
    while (n) free(envp[--n]);
    struct pollfd fds[2] = {{.fd = o[0], .events = POLLIN}, {.fd = e[0], .events = POLLIN}};
    LynBuf *into[2] = {out, says};
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    time_t until = now.tv_sec + DEMO_SECONDS;
    bool large = false, heavy = false, stop = pid < 0 || !demo_runs(pid);
    while (!stop && (fds[0].fd >= 0 || fds[1].fd >= 0)) {
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (now.tv_sec >= until) { stop = true; break; }
        if (memory_of(pid) > DEMO_MEMORY) { stop = heavy = true; break; }
        bool ended = has_ended(pid);
        int more = poll(fds, 2, ended ? 0 : 100);
        if ((more < 0 && errno != EINTR) || (ended && more == 0)) break; /* (a program it left behind may still have the pipes) */
        for (int i = 0; i < 2; i++) {
            if (fds[i].fd < 0 || !fds[i].revents) continue;
            char buf[8192];
            ssize_t got = read(fds[i].fd, buf, sizeof(buf));
            if (got > 0) { if (into[i]->len + (size_t)got <= DEMO_MAX) lynbuf_append(into[i], buf, (size_t)got); else stop = large = true; }
            else if (got == 0 || errno != EINTR) fds[i].fd = -1;
        }
    }
    close(o[0]);
    close(e[0]);
    if (pid < 0) return DEMO_ENDED;
    int st = 0;
    for (int i = 0; !stop && i < 20 && !has_ended(pid); i++) { /* its page is out: it ends in a moment */
        struct timespec t = {0, 50000000L};
        nanosleep(&t, NULL);
    }
    kill(-pid, SIGKILL); /* also what it left behind */
    bool over = !demo_runs(0);
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) { }
    lyn_delete_tree(tmp);
    if (over) return DEMO_STOPPED;
    if (stop) return heavy ? DEMO_HEAVY : large ? DEMO_LARGE : DEMO_SLOW;
    return WIFEXITED(st) ? WEXITSTATUS(st) : WIFSIGNALED(st) && WTERMSIG(st) == SIGALRM ? DEMO_SLOW : DEMO_ENDED;
}

/* Deletes the demos nobody has looked at for a day: one is made again when it is opened */
static void clean_demos(const char *all, const char *but) {
    DIR *d = opendir(all);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d))) {
        char p[PATH_MAX];
        struct stat st;
        if (strncmp(de->d_name, "studio_demo_", 12) != 0 || strcmp(de->d_name, but) == 0) continue;
        if ((size_t)snprintf(p, sizeof(p), "%s/%s", all, de->d_name) < sizeof(p) && lstat(p, &st) == 0 && time(NULL) - st.st_mtime > DEMO_KEPT) lyn_delete_tree(p);
    }
    closedir(d);
}

/* What the browser is told about everything ui/remote/demo answers: another's code runs in an origin of its own, where it
 * reaches neither Studio nor the app, also when its address is opened outside of Studio's frame. And the frame may show it. */
static void demo_headers(LynHttpResponse *resp) {
    lyn_obj_set_str(resp->headers, "Content-Security-Policy", "sandbox allow-scripts; frame-ancestors 'self'; form-action 'none'; base-uri 'none'");
    lyn_obj_set_str(resp->headers, "X-Frame-Options", "SAMEORIGIN");
    lyn_obj_set_str(resp->headers, "Referrer-Policy", "no-referrer");
    lyn_obj_set_str(resp->headers, "X-Content-Type-Options", "nosniff");
    lyn_obj_set_str(resp->headers, "Cache-Control", "no-store");
}

/* Whoever waits for a turn or has it doesn't hold the app's lock. false: no turn within half a minute. */
static bool demo_turn(void) {
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += DEMO_WAITS;
    lyn_rt_unlock();
    pthread_mutex_lock(&g_demo_mu);
    while (g_demo_busy && pthread_cond_timedwait(&g_demo_free, &g_demo_mu, &until) == 0) { }
    bool mine = !g_demo_busy;
    if (mine) g_demo_busy = true;
    pthread_mutex_unlock(&g_demo_mu);
    if (!mine) lyn_rt_lock();
    return mine;
}

static void demo_done(void) {
    pthread_mutex_lock(&g_demo_mu);
    g_demo_busy = false;
    pthread_cond_signal(&g_demo_free);
    pthread_mutex_unlock(&g_demo_mu);
    lyn_rt_lock();
}

/* The component and its demo page, compiled as an app of their own (in .lyn-cache/studio-demos/) and drawn; the
 * page runs in Studio's frame. */
static void run_demo(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    const LynVal *q = lyn_obj_get(rc->req, "query");
    char repo[256], branch[256], err[600] = "";
    repo_branch(q, repo, sizeof(repo), branch, sizeof(branch));
    char *file = field(q, "file"), *demo = field(q, "demo");
    const char *text_err = NULL;
    if (!*file || !*demo) text_err = "Both file and demo parameters are required";
    else if (!valid_repo(repo) || !valid_branch(branch)) text_err = "Invalid repository or branch";
    if (text_err) {
        lyn_http_resp_set_body(resp, 400, "text/plain; charset=utf-8", text_err, strlen(text_err));
        free(file); free(demo);
        return;
    }
    LynVal *cp = remote_preview(file, repo, branch, err, sizeof(err));
    LynVal *dp = cp ? remote_preview(demo, repo, branch, err, sizeof(err)) : NULL;
    if (!cp || !dp) {
        lyn_http_resp_set_body(resp, 500, "text/plain; charset=utf-8", err, strlen(err));
        lyn_free(cp); lyn_free(dp); free(file); free(demo);
        return;
    }
    char key[1200], hex[65], id[64], dir[PATH_MAX], p[PATH_MAX];
    snprintf(key, sizeof(key), "%s@%s:%s:%s:%s:%s", repo, branch, file, demo, lyn_obj_get_str(cp, "sha256", ""), lyn_obj_get_str(dp, "sha256", ""));
    lyn_sha256_hex((const uint8_t *)key, strlen(key), hex);
    snprintf(id, sizeof(id), "studio_demo_%.12s", hex);
    if (!demo_turn()) {
        const char *m = "Other demos are still being made: open this one again in a moment.";
        lyn_http_resp_set_body(resp, 503, "text/plain; charset=utf-8", m, strlen(m));
        lyn_free(cp); lyn_free(dp); free(file); free(demo);
        return;
    }
    snprintf(dir, sizeof(dir), "%s/studio-demos", app->paths->cache);
    clean_demos(dir, id);
    snprintf(dir, sizeof(dir), "%s/studio-demos/%s", app->paths->cache, id);
    char *comp_src = lyn_strdup(lyn_obj_get_str(cp, "source", "")), *page_src = lyn_strdup(lyn_obj_get_str(dp, "source", ""));
    char stem[128];
    stem_of(file, stem, sizeof(stem));
    bool ok = safe_name(stem);
    snprintf(p, sizeof(p), "%s/ui/components", dir);
    ok = ok && lyn_mkdir_p(p);
    snprintf(p, sizeof(p), "%s/ui/components/%s" LYN_EXT, dir, stem);
    ok = ok && lyn_write_file_atomic(p, comp_src, strlen(comp_src), 0644);
    snprintf(p, sizeof(p), "%s/ui/pages", dir);
    ok = ok && lyn_mkdir_p(p);
    snprintf(p, sizeof(p), "%s/ui/pages/index" LYN_EXT, dir);
    ok = ok && lyn_write_file_atomic(p, page_src, strlen(page_src), 0644);
    snprintf(p, sizeof(p), "%s/lyn.json", dir);
    ok = ok && lyn_write_file_atomic(p, "{\"name\": \"Demo\", \"sources\": [\"ui\"]}\n", 37, 0644);
    snprintf(p, sizeof(p), "%s/.env", dir);
    if (ok && access(p, F_OK) != 0) {
        char *k = lyn_random_hex(32), env[128];
        snprintf(env, sizeof(env), "APP_ENV=development\nAPP_KEY=%s\n", k);
        ok = lyn_write_file_atomic(p, env, strlen(env), 0600);
        free(k);
    }
    free(comp_src);
    free(page_src);
    lyn_free(cp);
    lyn_free(dp);
    free(file);
    free(demo);
    LynBuf doc, says;
    lynbuf_init(&doc);
    lynbuf_init(&says);
    int code = ok ? run_apart(dir, &doc, &says) : 0;
    demo_done();
    if (!ok) { const char *m = "The demo can't be written to the cache folder"; lyn_http_resp_set_body(resp, 500, "text/plain; charset=utf-8", m, strlen(m)); return; }
    if (code != 0) {
        const char *why = code == DEMO_BROKEN ? "The demo doesn't compile:\n" : code == DEMO_THREW ? "The demo ended with an error:\n" : code == DEMO_OPEN ? "The demo wasn't run: it can't be kept from the network, files and other programs here.\n" : code == DEMO_SLOW ? "The demo took too long: it was stopped.\n" : code == DEMO_LARGE ? "The demo printed more than 4 MB: it was stopped.\n"
                        : code == DEMO_HEAVY ? "The demo used more than 512 MB of memory: it was stopped.\n"
                        : code == DEMO_STOPPED ? "The server stopped or started again meanwhile: open the demo again.\n" : "The demo ended before its page was done.\n";
        LynBuf m;
        lynbuf_init(&m);
        lynbuf_puts(&m, why);
        lynbuf_append(&m, says.data ? says.data : "", says.len < 8000 ? says.len : 8000);
        lyn_http_resp_set_body(resp, 500, "text/plain; charset=utf-8", m.data, m.len);
        lynbuf_free(&m); lynbuf_free(&doc); lynbuf_free(&says);
        return;
    }
    /* some room inside the frame */
    const char *page = doc.data ? doc.data : "", *at = strstr(page, "<body>");
    LynBuf out;
    lynbuf_init(&out);
    if (at) {
        lynbuf_append(&out, page, (size_t)(at - page));
        lynbuf_puts(&out, "<body style=\"margin:0;padding:16px;background:#f8fafc;font-family:ui-sans-serif,system-ui,sans-serif\">");
        lynbuf_puts(&out, at + 6);
    } else lynbuf_puts(&out, page);
    lynbuf_free(&doc);
    lynbuf_free(&says);
    lyn_http_resp_set_body(resp, 200, "text/html; charset=utf-8", out.data, out.len);
    lynbuf_free(&out);
}

static void api_demo(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    demo_headers(resp);
    run_demo(app, rc, resp);
}

void lyn_studio_ui(LynApp *app, LynReqCtx *rc, const char *a, LynHttpResponse *resp) {
    if (!app->paths) { fail(app, resp, 500, "The project's folders aren't known"); return; }
    if (strcmp(a, "ui/catalog") == 0) api_catalog(app, resp);
    else if (strcmp(a, "ui/add") == 0) api_add(app, rc, resp);
    else if (strcmp(a, "ui/export") == 0) api_export(app, rc, resp);
    else if (strcmp(a, "ui/install") == 0) api_install(app, rc, resp);
    else if (strcmp(a, "ui/crud") == 0) api_crud(app, rc, resp);
    else if (strcmp(a, "ui/remote") == 0) api_remote(app, rc, resp);
    else if (strcmp(a, "ui/remote/preview") == 0) api_preview(app, rc, resp);
    else if (strcmp(a, "ui/remote/install") == 0) api_remote_install(app, rc, resp);
    else if (strcmp(a, "ui/remote/demo") == 0) api_demo(app, rc, resp);
    else fail(app, resp, 404, "Unknown studio endpoint");
}
