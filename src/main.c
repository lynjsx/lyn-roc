/* The command lynroc */
#define _POSIX_C_SOURCE 200809L
#include "lyn_core.h"
#include "lyn_project.h"
#include "lyn_serve.h"
#include "lyn_lsp.h"
#include "lyn_cron.h"
#include "lyn_compiler.h"
#include "lyn_devtools.h"
#include "lyn_lang.h"
#include "lyn_make.h"
#include "lyn_activity.h"

#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* What follows a command: opts are the options that it takes, with = when a value comes with one; most: how many other words */
typedef struct { const char *name, *args, *opts; int most; const char *what; } Command;
static const Command COMMANDS[] = {
    {"new", "<dir> [--minimal|--api|--saas]", "--default --minimal --api --saas --preset= --ext=", 1, "a new app; without an option it has sign-in and a dashboard. --ext=" LYN_EXT_SHORT_NAME ": its files end in " LYN_EXT_SHORT},
    {"serve", "[dir] [--port N] [--host A]", "--port= --host=", 1, "the server; changed files are on the page at once"},
    {"check", "[dir]", "", 1, "compiles everything and names every mistake"},
    {"build", "[dir] [--out DIR]", "--out=", 1, "a folder that runs without Roc: DIR/app (build/ without --out)"},
    {"clear", "[dir]", "", 1, "deletes the cache folder (.lyn-cache), or what Lyn made in another one"},
    {"list", "[dir] [--json]", "--json", 1, "pages, endpoints and functions of an app"},
    {"compile", "<file" LYN_EXT ">", "", 1, "prints the Roc and the JavaScript made from a file"},
    {"migrate", "[dir]", "--back", 1, "runs database/migrations/*.sql that haven't run"},
    {"migrate:rollback", "[dir]", "", 1, "undoes the last batch (also: migrate --back)"},
    {"migrate:status", "[dir]", "", 1, "which have run"},
    {"make:page", "<name> [dir]", "", 2, "a new page: about, shop/price-list, teas/[id]"},
    {"make:component", "<Name> [dir]", "", 2, "a new component"},
    {"make:migration", "<name> [dir]", "", 2, "a new migration: create_notes"},
    {"make:crud", "<Model> [field:type ...] [dir]", "--fields= --auth --public --virtual --force", 60, "a page that lists, adds and deletes rows, for who is signed in; --public: for everybody"},
    {"ui:list", "", "", 0, "the components of the UI kit"},
    {"ui:add", "<Name>|--all [dir]", "--all", 2, "copies one, or all, into the components folder"},
    {"schedule:list", "[dir]", "", 1, "the functions with @Schedule"},
    {"schedule:run", "[dir]", "", 1, "runs those that are due in this minute"},
    {"queue:work", "[dir] [--once]", "--once", 1, "does the jobs of the queue"},
    {"queue:stats", "[dir]", "", 1, "how many jobs wait, run, are done, failed"},
    {"queue:failed", "[dir]", "", 1, "the jobs that failed for good"},
    {"lsp", "", NULL, 0, "the language server, for editors"},
    {"version", "", "", 0, "its version"},
    {"help", "", "", 0, "this list"},
    {NULL, NULL, NULL, 0, NULL}};

static void print_help(void) {
    printf("%s: pages, server functions and browser code in one .lynroc (or .lroc) file, written in Roc\n(incubating: early, not security-reviewed, may change)\n\n", LYN_ROC_VERSION);
    for (const Command *c = COMMANDS; c->name; c++) {
        char how[80];
        snprintf(how, sizeof(how), "%s %s", c->name, c->args);
        printf("  " LYN_TOOL " %-46s %s\n", how, c->what);
    }
}

/* The words after the command: options and the others apart */
typedef struct { const Command *cmd; const char *word[64], *opt[64], *value[64]; int words, opts; } Args;

static const char *value_of(const Args *a, const char *name) { /* the last one counts */
    for (int i = a->opts - 1; i >= 0; i--) if (strcmp(a->opt[i], name) == 0) return a->value[i];
    return NULL;
}
static bool flag(const Args *a, const char *name) { return value_of(a, name) != NULL; }

/* Is this one of the options in opts? Then whether it takes a value */
static bool takes(const char *opts, const char *arg, size_t n, bool *value) {
    for (const char *p = opts; *p; p += strcspn(p, " "), p += *p == ' ') {
        size_t k = strcspn(p, " =");
        *value = p[k] == '=';
        if (k == n && strncmp(p, arg, n) == 0) return true;
    }
    return false;
}

/* false: something isn't known, and it was said */
static bool read_args(int argc, char **argv, Args *a) {
    static const char *const SHORT[][2] = {{"dev", "serve"}, {"--help", "help"}, {"-h", "help"}, {"--version", "version"}, {"-v", "version"}, {NULL, NULL}};
    const char *name = argc < 2 ? "help" : argv[1];
    memset(a, 0, sizeof(*a));
    for (int i = 0; SHORT[i][0]; i++) if (strcmp(SHORT[i][0], name) == 0) name = SHORT[i][1];
    for (const Command *c = COMMANDS; c->name && !a->cmd; c++) if (strcmp(c->name, name) == 0) a->cmd = c;
    if (!a->cmd) { fprintf(stderr, "Unknown command %s. See: " LYN_TOOL " help\n", name); return false; }
    for (int i = 2; a->cmd->opts && i < argc && i < 64; i++) {
        const char *arg = argv[i], *is = strchr(arg, '=');
        bool value = false;
        if (arg[0] != '-' || !arg[1]) {
            if (a->words < a->cmd->most) { a->word[a->words++] = arg; continue; }
        } else if (takes(a->cmd->opts, arg, is ? (size_t)(is - arg) : strlen(arg), &value) && (value ? is || i + 1 < argc : !is)) {
            char *plain = strndup(arg, is ? (size_t)(is - arg) : strlen(arg)); /* (until the program ends) */
            a->opt[a->opts] = plain;
            a->value[a->opts++] = !value ? "" : is ? is + 1 : argv[++i];
            continue;
        }
        fprintf(stderr, "%s doesn't know %s. Usage: " LYN_TOOL " %s %s (see " LYN_TOOL " help)\n", a->cmd->name, arg, a->cmd->name, a->cmd->args);
        return false;
    }
    return true;
}

/* The app that a command is for: the folder that was named (the at-th word) or this one, or the nearest above it with a
 * lyn.json; NULL: there is none, and it was said */
static const char *folder(const Args *a, int at) {
    static char dir[PATH_MAX];
    char why[2 * PATH_MAX + 200];
    if (lyn_find_app(a->words > at ? a->word[at] : ".", dir, sizeof(dir), why, sizeof(why))) return dir;
    fprintf(stderr, "%s\n", why);
    return NULL;
}

static int usage(const Args *a) { fprintf(stderr, "Usage: " LYN_TOOL " %s %s\n", a->cmd->name, a->cmd->args); return 1; }

/* start: also run its functions with @Init */
static LynApp *open_app(const Args *a, int at, bool start) {
    LynVal *errors = NULL;
    const char *dir = folder(a, at);
    LynApp *app = !dir ? NULL : start ? lyn_app_load(dir, &errors) : lyn_app_open(dir, &errors);
    if (!app) lyn_print_errors(errors);
    lyn_free(errors);
    return app;
}

static void print_json(LynVal *v) {
    char *js = lyn_json_stringify(v);
    puts(js);
    free(js);
    lyn_free(v);
}

static int serve(const Args *a) {
    const char *dir = folder(a, 0), *host = value_of(a, "--host"), *port = value_of(a, "--port");
    if (!dir) return 1;
    char *end = NULL;
    LynPaths *pp = malloc(sizeof(LynPaths));
    lyn_paths_resolve(dir, NULL, pp, false);
    long n = port ? strtol(port, &end, 10) : pp->port;
    free(pp);
    if ((port && (!*port || *end)) || n < 0 || n > 65535) { fprintf(stderr, "%s is not a port\n", port ? port : "\"port\" in lyn.json"); return 1; }
    return lyn_serve(dir, host ? host : "127.0.0.1", (int)n);
}

/* Who may use it, from the lines above it */
static char *who(const LynVal *anns) {
    const LynVal *roles = lyn_obj_get(lyn_obj_get(anns, "Auth"), "_args"), *perm = lyn_obj_get(lyn_obj_get(anns, "Permission"), "_args");
    LynBuf b;
    lynbuf_init(&b);
    if (lyn_arr_len(roles)) lynbuf_puts(&b, "role ");
    else if (lyn_obj_has(anns, "Auth")) lynbuf_puts(&b, "signed in");
    for (size_t i = 0; i < lyn_arr_len(roles); i++) lynbuf_appendf(&b, "%s%s", i ? " or " : "", lyn_as_str(lyn_arr_get(roles, i), ""));
    if (lyn_obj_has(anns, "Permission")) lynbuf_appendf(&b, "%spermission %s", lyn_obj_has(anns, "Auth") ? ", " : "", lyn_as_str(lyn_arr_get(perm, 0), ""));
    if (!lyn_obj_has(anns, "Auth") && !lyn_obj_has(anns, "Permission")) lynbuf_puts(&b, "everybody");
    return b.data;
}
static void set_who(LynVal *o, const char *key, const LynVal *anns) {
    char *w = who(anns);
    lyn_obj_set_str(o, key, w);
    free(w);
}
static const LynVal *page_anns(const LynApp *app, const LynVal *route) {
    return lyn_obj_get(lyn_obj_get(app->components, lyn_obj_get_str(route, "component", "")), "annotations");
}
static const LynVal *function_anns(const LynApp *app, size_t i) {
    return lyn_obj_get(lyn_obj_get(app->functions, lyn_as_str(app->rpc->u.o.entries[i].val, "")), "annotations");
}

static int list(const Args *a) {
    LynApp *app = open_app(a, 0, false);
    if (!app) return 1;
    if (flag(a, "--json")) {
        LynVal *out = lyn_obj();
        LynVal *routes = lyn_clone(app->routes), *endpoints = lyn_clone(app->endpoints), *functions = lyn_obj();
        for (size_t i = 0; i < lyn_arr_len(routes); i++) set_who(lyn_arr_get(routes, i), "access", page_anns(app, lyn_arr_get(routes, i)));
        for (size_t i = 0; i < lyn_arr_len(endpoints); i++) set_who(lyn_arr_get(endpoints, i), "access", lyn_obj_get(lyn_arr_get(endpoints, i), "annotations"));
        for (size_t i = 0; app->rpc && i < app->rpc->u.o.len; i++) set_who(functions, app->rpc->u.o.entries[i].key, function_anns(app, i));
        lyn_obj_set(out, "routes", routes);
        lyn_obj_set(out, "endpoints", endpoints);
        lyn_obj_set(out, "rpc", lyn_clone(app->rpc));
        lyn_obj_set(out, "rpcAccess", functions);
        lyn_obj_set(out, "admin", lyn_clone(app->admin_items));
        print_json(out);
    } else {
        printf("Pages (%zu):\n", lyn_arr_len(app->routes));
        for (size_t i = 0; i < lyn_arr_len(app->routes); i++) {
            const LynVal *r = lyn_arr_get(app->routes, i);
            char *w = who(page_anns(app, r));
            printf("  %-28s %-32s %s\n", lyn_obj_get_str(r, "path", "/"), lyn_obj_get_str(r, "component", ""), w);
            free(w);
        }
        printf("Endpoints (%zu):\n", lyn_arr_len(app->endpoints));
        for (size_t i = 0; i < lyn_arr_len(app->endpoints); i++) {
            const LynVal *e = lyn_arr_get(app->endpoints, i);
            char *w = who(lyn_obj_get(e, "annotations"));
            printf("  %-6s %-21s %-32s %s\n", lyn_obj_get_str(e, "method", "GET"), lyn_obj_get_str(e, "path", "/"), lyn_obj_get_str(e, "fn", ""), w);
            free(w);
        }
        printf("Functions the browser calls (%zu):\n", app->rpc ? app->rpc->u.o.len : 0);
        for (size_t i = 0; app->rpc && i < app->rpc->u.o.len; i++) {
            char *w = who(function_anns(app, i));
            printf("  %-61s %s\n", app->rpc->u.o.entries[i].key, w);
            free(w);
        }
        printf("Admin views (%zu):\n", lyn_arr_len(app->admin_items));
        for (size_t i = 0; i < lyn_arr_len(app->admin_items); i++) {
            const LynVal *v = lyn_arr_get(app->admin_items, i);
            printf("  %s: %s (%s)\n", lyn_obj_get_str(v, "group", ""), lyn_obj_get_str(v, "label", ""), lyn_obj_get_str(v, "renderer", ""));
        }
    }
    lyn_app_free(app);
    return 0;
}

/* One component of the kit; there: what to give when the app has it already */
static int add_one(const LynPaths *pp, const char *name, int there) {
    char *code = lyn_uikit_scaffold(name), out[PATH_MAX];
    int rc = 1;
    if (!code) fprintf(stderr, "The kit has no %s. See: " LYN_TOOL " ui:list\n", name);
    else if (!lyn_source_target(pp->components, name, pp->ext, out, sizeof(out))) fprintf(stderr, "The path is too long\n");
    else if (access(out, F_OK) == 0) { fprintf(there ? stderr : stdout, "%s is already there\n", out); rc = there; }
    else if (!lyn_write_file_atomic(out, code, strlen(code), 0644)) fprintf(stderr, "%s can't be written\n", out);
    else { printf("Added %s\n", out); rc = 0; }
    free(code);
    return rc;
}

static int ui_add(const Args *a) {
    bool all = flag(a, "--all");
    if (!all && !a->words) return usage(a);
    if (all && a->words > 1) return usage(a);
    const char *dir = folder(a, all ? 0 : 1);
    if (!dir) return 1;
    int rc = 0;
    LynPaths *pp = malloc(sizeof(LynPaths));
    lyn_paths_resolve(dir, NULL, pp, true);
    if (!all) rc = add_one(pp, a->word[0], 1);
    else {
        LynVal *kit = lyn_uikit_catalog();
        for (size_t i = 0; i < lyn_arr_len(kit) && !rc; i++) rc = add_one(pp, lyn_obj_get_str(lyn_arr_get(kit, i), "name", ""), 0);
        lyn_free(kit);
    }
    free(pp);
    return rc;
}

static int migrate(const Args *a) {
    bool back = flag(a, "--back") || strcmp(a->cmd->name, "migrate:rollback") == 0, look = strcmp(a->cmd->name, "migrate:status") == 0;
    LynApp *app = open_app(a, 0, false);
    if (!app) return 1;
    const char *dir = app->paths->migrations;
    int rc = 0;
    if (!app->paths->database[0]) {
        fprintf(stderr, "This app keeps its database in memory, so there is nothing to migrate. Name a file in lyn.json: \"database\": \"database/app.sqlite\"\n");
        rc = 1;
    } else if (look) {
        LynVal *all = lyn_migrate_dir_status(app->db, dir);
        for (size_t i = 0; i < lyn_arr_len(all); i++) {
            const LynVal *m = lyn_arr_get(all, i);
            printf("%-8s %s\n", lyn_obj_get_str(m, "status", ""), lyn_obj_get_str(m, "migration", ""));
        }
        if (!lyn_arr_len(all)) puts("No migrations");
        lyn_free(all);
    } else {
        LynVal *done = lyn_migrate_dir(app->db, dir, back);
        if (!done) fprintf(stderr, "Nothing was changed: %s\n", app->db->last_err);
        for (size_t i = 0; i < lyn_arr_len(done); i++) printf("%s %s\n", back ? "undone" : "done  ", lyn_as_str(lyn_arr_get(done, i), ""));
        if (done && !lyn_arr_len(done)) puts(back ? "Nothing to undo" : "Nothing to do");
        rc = done ? 0 : 1;
        lyn_free(done);
    }
    lyn_app_free(app);
    return rc;
}

static int new_app(const Args *a) {
    static const char *const PRESETS[] = {"--default", "--minimal", "--api", "--saas", NULL};
    char err[PATH_MAX + 300];
    const char *preset = value_of(a, "--preset"), *dir = a->word[0];
    int said = preset != NULL;
    for (int i = 0; PRESETS[i]; i++) if (flag(a, PRESETS[i])) { preset = PRESETS[i] + 2; said++; }
    if (!dir || said > 1) return usage(a);
    if (!lyn_app_scaffold_new(dir, preset, value_of(a, "--ext"), err, sizeof(err))) { fprintf(stderr, "%s\n", err); return 1; }
    bool accounts = !preset || strcmp(preset, "default") == 0 || strcmp(preset, "saas") == 0, api = preset && strcmp(preset, "api") == 0;
    char *tool = lyn_command_name(), *to = lyn_shell_quote(dir);
    printf("Made a new app in %s. Next:\n\n", dir);
    if (strcmp(dir, ".") != 0) printf("  cd %s\n", to);
    if (accounts) printf("  %s migrate\n", tool);
    printf("  %s serve\n\nThen open http://127.0.0.1:8080%s%s\nStudio, the developer's tools: http://127.0.0.1:8080/_lyn/studio\n", tool, api ? "/api/ping" : "/", accounts ? " and sign up at http://127.0.0.1:8080/register" : "");
    free(tool);
    free(to);
    return 0;
}

static int make(const Args *a) {
    char out[PATH_MAX], why[PATH_MAX + 300];
    if (!a->words) return usage(a);
    const char *what = a->cmd->name + 5, *dir = folder(a, 1);
    if (!dir) return 1;
    LynPaths *pp = malloc(sizeof(LynPaths));
    lyn_paths_resolve(dir, NULL, pp, true);
    bool ok = *what == 'p' ? lyn_make_page(pp, a->word[0], out, sizeof(out), why, sizeof(why)) : *what == 'c' ? lyn_make_component(pp, a->word[0], out, sizeof(out), why, sizeof(why))
            : lyn_make_migration(pp, a->word[0], out, sizeof(out), why, sizeof(why));
    if (!ok) fprintf(stderr, "%s\n", why);
    else {
        char *tool = lyn_command_name();
        printf("Made %s\n", lyn_paths_rel(pp, out));
        if (*what == 'm') printf("Write what it does, then run it: %s migrate\n", tool);
        free(tool);
    }
    free(pp);
    return ok ? 0 : 1;
}

static bool has_page(const LynApp *app, const char *path) {
    for (size_t i = 0; i < lyn_arr_len(app->routes); i++) if (strcmp(lyn_obj_get_str(lyn_arr_get(app->routes, i), "path", ""), path) == 0) return true;
    return false;
}

static int make_crud(const Args *a) {
    LynBuf fields;
    lynbuf_init(&fields);
    lynbuf_puts(&fields, flag(a, "--fields") ? value_of(a, "--fields") : "");
    Args rest = *a; /* the words without the fields: the model and the folder */
    rest.words = 0;
    for (int i = 0; i < a->words; i++) {
        if (i && strchr(a->word[i], ':')) lynbuf_appendf(&fields, "%s%s", fields.len ? "," : "", a->word[i]);
        else if (rest.words < 2) rest.word[rest.words++] = a->word[i];
        else { lynbuf_free(&fields); return usage(a); }
    }
    if (!rest.words || (flag(a, "--auth") && flag(a, "--public"))) { lynbuf_free(&fields); return usage(a); }
    LynApp *app = open_app(&rest, 1, false);
    if (!app) { lynbuf_free(&fields); return 1; }
    LynVal *b = lyn_obj();
    lyn_obj_set_str(b, "model", rest.word[0]);
    lyn_obj_set_str(b, "fields", fields.data);
    lyn_obj_set_bool(b, "virtual", flag(a, "--virtual"));
    lyn_obj_set_bool(b, "force", flag(a, "--force"));
    lyn_obj_set_bool(b, "auth", !flag(a, "--public"));
    lyn_obj_set_bool(b, "public", flag(a, "--public"));
    lyn_obj_set_bool(b, "cli", true);
    LynVal *made = lyn_make_crud(app, b);
    bool ok = lyn_obj_get_bool(made, "ok", false);
    if (!ok) fprintf(stderr, "%s\n", lyn_obj_get_str(made, "error", "The page can't be made"));
    else {
        const char *who = lyn_obj_get_str(made, "access", ""), *route = lyn_obj_get_str(made, "route", ""), *mig = lyn_obj_get_str(made, "migration", "");
        int port = app->paths->port;
        char *tool = lyn_command_name();
        printf("Made %s%s%s\n\nNext:\n\n", lyn_obj_get_str(made, "path", ""), *mig ? " and " : "", mig);
        if (*mig) printf("  %s migrate\n", tool);
        printf("  %s serve\n\nand open http://127.0.0.1:%d%s\n", tool, port, route);
        if (*who == 'p') puts("Everybody may open it, add rows and delete them (--public).");
        else {
            bool admin = strcmp(who, "admin") == 0;
            printf("%s may open it, add rows and delete them. --public opens it to everybody.\n", admin ? "It shows the accounts, so only one with the role admin" : "Who is signed in");
            if (!has_page(app, "/login")) puts("This app has no page /login, so nobody can sign in yet. docs/auth-and-middleware.md shows how to add it, or make this page again with --public --force.");
            else if (has_page(app, "/register")) printf("Sign up at http://127.0.0.1:%d/register\n", port);
            else printf("Sign in at http://127.0.0.1:%d/login\n", port);
            if (admin) printf("Then give yourself the role, in Studio's Database tab (http://127.0.0.1:%d/_lyn/studio) with \"Allow write queries\":\n  UPDATE %s SET role = 'admin' WHERE email = 'you@example.com'\n", port, lyn_obj_get_str(made, "table", ""));
        }
        free(tool);
    }
    lyn_free(made);
    lyn_free(b);
    lyn_app_free(app);
    lynbuf_free(&fields);
    return ok ? 0 : 1;
}

static int failed_jobs(LynApp *app) {
    if (!app->paths->database[0]) { fprintf(stderr, "This app keeps its database in memory, so no other process can see its jobs\n"); return 1; }
    LynVal *all = lyn_db_query(app->db, "SELECT id, type, attempts, CASE WHEN failure <> '' THEN failure ELSE last_error END AS why FROM lyn_jobs WHERE status = 'dead' ORDER BY id DESC LIMIT 200", NULL);
    for (size_t i = 0; i < lyn_arr_len(all); i++) {
        const LynVal *j = lyn_arr_get(all, i);
        char *why = lyn_mask_message(&app->env, lyn_obj_get_str(j, "why", "")); /* (it may name a secret) */
        printf("  %-6lld %-28s %lld times  %s\n", (long long)lyn_obj_get_int(j, "id", 0), lyn_obj_get_str(j, "type", ""), (long long)lyn_obj_get_int(j, "attempts", 0), why);
        free(why);
    }
    if (!lyn_arr_len(all)) puts("No failed jobs");
    lyn_free(all);
    return 0;
}

/* A program that `lynroc build` made stands beside its app.json and serves that: app [--port N] [--host A], and also
 * app queue:work, app migrate */
static const char *own_app(void) {
    static char dir[PATH_MAX];
    char json[PATH_MAX + 16];
    if (!lyn_self_path(dir, sizeof(dir))) return NULL;
    char *sl = strrchr(dir, '/');
    if (!sl || sl == dir) return NULL;
    *sl = '\0';
    snprintf(json, sizeof(json), "%s/app.json", dir);
    return access(json, R_OK) == 0 ? dir : NULL;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN); /* a mail server or Redis that hangs up is an error of that call, not the end of the program */
    const char *own = own_app(), *first = argc < 2 ? "" : argv[1];
    if (own && (!*first || *first == '-' || strcmp(first, "serve") == 0 || strncmp(first, "queue:", 6) == 0 || strncmp(first, "migrate", 7) == 0 || strncmp(first, "schedule:", 9) == 0)
        && !(argc == 5 && strcmp(argv[4], "--studio") == 0)) {
        bool named = *first && *first != '-';
        char **v = (char **)calloc((size_t)argc + 3, sizeof(char *));
        int n = 0;
        v[n++] = argv[0];
        v[n++] = named ? argv[1] : (char *)"serve";
        v[n++] = (char *)own;
        for (int i = named ? 2 : 1; i < argc; i++) v[n++] = argv[i];
        argv = v; argc = n;
    }
    if (argc == 3 && strcmp(argv[1], "studio:demo") == 0) return lyn_studio_print_demo(argv[2]); /* for Studio only */
    if (argc == 5 && strcmp(argv[1], "schedule:run") == 0 && strcmp(argv[4], "--studio") == 0) return lyn_schedule_run(argv[3], argv[2], 3); /* the same */
    Args given, *a = &given;
    if (!read_args(argc, argv, a)) return 1;
    const char *cmd = a->cmd->name;
    if (strcmp(cmd, "help") == 0) { print_help(); return 0; }
    if (strcmp(cmd, "version") == 0) { puts(LYN_ROC_VERSION); return 0; }
    if (strcmp(cmd, "lsp") == 0) return lyn_lsp_run_stdio();
    if (strcmp(cmd, "new") == 0) return new_app(a);
    if (strcmp(cmd, "serve") == 0) return serve(a);
    if (strcmp(cmd, "list") == 0) return list(a);
    if (strcmp(cmd, "ui:add") == 0) return ui_add(a);
    if (strncmp(cmd, "migrate", 7) == 0) return migrate(a);
    if (strcmp(cmd, "make:crud") == 0) return make_crud(a);
    if (strncmp(cmd, "make:", 5) == 0) return make(a);
    if (strcmp(cmd, "compile") == 0) {
        if (!a->words) return usage(a);
        LynCompileResult *cr = lyn_compile_file(a->word[0]);
        bool ok = cr->ok;
        if (ok) printf("## ========== Roc ==========\n%s\n// ========== JavaScript ==========\n%s\n", cr->roc_src ? cr->roc_src : "", cr->js_src && *cr->js_src ? cr->js_src : "// none: nothing here follows state");
        else lyn_print_errors(cr->errors);
        lyn_compile_free(cr);
        return ok ? 0 : 1;
    }
    if (strcmp(cmd, "ui:list") == 0) {
        LynVal *cat = lyn_uikit_catalog();
        for (size_t i = 0; i < lyn_arr_len(cat); i++) printf("  %-12s %s\n", lyn_obj_get_str(lyn_arr_get(cat, i), "name", ""), lyn_obj_get_str(lyn_arr_get(cat, i), "description", ""));
        lyn_free(cat);
        return 0;
    }
    if (strcmp(cmd, "clear") == 0) {
        const char *dir = a->words ? a->word[0] : ".";
        char why[3 * PATH_MAX];
        if (!lyn_app_clear(dir, why, sizeof(why))) { fprintf(stderr, "%s\n", why); return 1; }
        return 0;
    }
    const char *dir = folder(a, 0);
    if (!dir) return 1;
    if (strcmp(cmd, "queue:work") == 0) return lyn_queue_work(dir, flag(a, "--once"));
    if (strcmp(cmd, "schedule:run") == 0) return lyn_schedule_run_due(dir);
    if (strcmp(cmd, "check") == 0 || strcmp(cmd, "build") == 0) {
        LynVal *errors = NULL;
        char out[PATH_MAX + 8];
        snprintf(out, sizeof(out), "%s/build", dir);
        if (flag(a, "--out")) snprintf(out, sizeof(out), "%s", value_of(a, "--out"));
        bool make = *cmd == 'b', ok = make ? lyn_app_build(dir, out, &errors) : lyn_app_check(dir, &errors);
        if (!ok) lyn_print_errors(errors);
        else if (!make) printf("OK: %s\n", dir);
        else {
            char *to = lyn_shell_quote(out);
            printf("Built %s. It runs without Roc, in production unless APP_ENV says something else, and needs a key there (openssl rand -hex 32 makes one):\n\n  cd %s\n  export APP_KEY=...\n  ./app migrate\n  ./app --port 8080\n", out, to);
            free(to);
        }
        lyn_free(errors);
        return ok ? 0 : 1;
    }
    LynApp *app = open_app(a, 0, true);
    if (!app) return 1;
    int rc = 0;
    if (strcmp(cmd, "queue:stats") == 0) print_json(lyn_queue_stats(&app->queue));
    else if (strcmp(cmd, "queue:failed") == 0) rc = failed_jobs(app);
    else {
        LynVal *l = lyn_schedule_list(&app->schedule);
        for (size_t i = 0; i < lyn_arr_len(l); i++) {
            const LynVal *t = lyn_arr_get(l, i);
            printf("  %-32s %s%s\n", lyn_obj_get_str(t, "name", ""), lyn_obj_get_str(t, "cron", ""), lyn_cron_valid(lyn_obj_get_str(t, "cron", "")) ? "" : "   (isn't a time: it doesn't run)");
        }
        if (!lyn_arr_len(l)) puts("No scheduled tasks");
        lyn_free(l);
    }
    lyn_app_free(app);
    return rc;
}
