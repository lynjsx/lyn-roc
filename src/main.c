/* The command lynroc */
#define _POSIX_C_SOURCE 200809L
#include "lyn_core.h"
#include "lyn_project.h"
#include "lyn_serve.h"
#include "lyn_lsp.h"
#include "lyn_cron.h"
#include "lyn_compiler.h"
#include "lyn_devtools.h"

#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void print_help(void) {
    printf("%s: pages, server functions and browser code in one .lynroc file, written in Roc\n"
        "(incubating: early, not security-reviewed, may change)\n\n"
        "  lynroc new <dir> [--ext=lroc]             a new project; its files end in .lynroc, or in the ending that you say\n"
        "  lynroc serve [dir] [--port N] [--host A]  the server; changed files are on the page at once\n"
        "  lynroc check [dir]                        compiles everything and names every mistake\n"
        "  lynroc build [dir] [--out DIR]            a folder that runs without Roc: DIR/app (build/ without --out)\n"
        "  lynroc list [dir] [--json]                pages, endpoints and functions of an app\n"
        "  lynroc compile <file.lynroc>              prints the Roc and the JavaScript made from a file\n"
        "  lynroc queue:work [dir] [--once]          does the jobs of the queue\n"
        "  lynroc queue:stats [dir]                  how many jobs wait, run, are done, failed\n"
        "  lynroc migrate [dir] [--back]             runs database/migrations/*.sql that haven't run; --back undoes the last batch\n"
        "  lynroc schedule:list [dir]                the functions with @Schedule\n"
        "  lynroc ui:list                            the components of the UI kit\n"
        "  lynroc ui:add <Name> [dir]                copies one into ui/components\n"
        "  lynroc clear [dir]                        deletes .lyn-cache, or what Lyn made in another cache folder\n"
        "  lynroc lsp                                the language server, for editors\n"
        "  lynroc version\n", LYN_ROC_VERSION);
}

static const char *folder(int argc, char **argv) {
    for (int i = 2; i < argc; i++) if (argv[i][0] != '-') return argv[i];
    return ".";
}
static bool flag(int argc, char **argv, const char *name) {
    for (int i = 2; i < argc; i++) if (strcmp(argv[i], name) == 0) return true;
    return false;
}

static LynApp *open_app(int argc, char **argv, bool start) {
    LynVal *errors = NULL;
    LynApp *app = start ? lyn_app_load(folder(argc, argv), &errors) : lyn_app_open(folder(argc, argv), &errors);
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

static int serve(int argc, char **argv) {
    const char *dir = ".", *host = "127.0.0.1", *port = NULL;
    for (int i = 2; i < argc; i++) {
        bool more = i + 1 < argc;
        if (strcmp(argv[i], "--port") == 0 && more) port = argv[++i];
        else if (strncmp(argv[i], "--port=", 7) == 0) port = argv[i] + 7;
        else if (strcmp(argv[i], "--host") == 0 && more) host = argv[++i];
        else if (strncmp(argv[i], "--host=", 7) == 0) host = argv[i] + 7;
        else if (argv[i][0] == '-') { fprintf(stderr, "serve doesn't know %s. Usage: lynroc serve [dir] [--port N] [--host ADDRESS]\n", argv[i]); return 1; }
        else dir = argv[i];
    }
    char *end = NULL;
    LynPaths *pp = malloc(sizeof(LynPaths));
    lyn_paths_resolve(dir, NULL, pp, false);
    long n = port ? strtol(port, &end, 10) : pp->port;
    free(pp);
    if ((port && (!*port || *end)) || n < 0 || n > 65535) { fprintf(stderr, "%s is not a port\n", port ? port : "\"port\" in lyn.json"); return 1; }
    return lyn_serve(dir, host, (int)n);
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

static int list(int argc, char **argv) {
    LynApp *app = open_app(argc, argv, false);
    if (!app) return 1;
    if (flag(argc, argv, "--json")) {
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
            const LynVal *a = lyn_arr_get(app->admin_items, i);
            printf("  %s: %s (%s)\n", lyn_obj_get_str(a, "group", ""), lyn_obj_get_str(a, "label", ""), lyn_obj_get_str(a, "renderer", ""));
        }
    }
    lyn_app_free(app);
    return 0;
}

static int ui_add(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "Usage: lynroc ui:add <Name> [dir]\n"); return 1; }
    const char *name = argv[2], *dir = argc >= 4 ? argv[3] : ".";
    char *code = lyn_uikit_scaffold(name), out[PATH_MAX];
    if (!code) { fprintf(stderr, "The kit has no %s. See: lynroc ui:list\n", name); return 1; }
    int rc = 1;
    LynPaths *pp = malloc(sizeof(LynPaths));
    lyn_paths_resolve(dir, NULL, pp, true);
    if (!lyn_source_target(pp->components, name, pp->ext, out, sizeof(out))) fprintf(stderr, "The path is too long\n");
    else {
        if (access(out, F_OK) == 0) fprintf(stderr, "%s is already there\n", out);
        else if (!lyn_write_file_atomic(out, code, strlen(code), 0644)) fprintf(stderr, "%s can't be written\n", out);
        else { printf("Added %s\n", out); rc = 0; }
    }
    free(pp);
    free(code);
    return rc;
}

static int migrate(int argc, char **argv) {
    LynApp *app = open_app(argc, argv, false);
    if (!app) return 1;
    const char *dir = app->paths->migrations;
    if (!app->paths->database[0]) {
        fprintf(stderr, "This app keeps its database in memory, so there is nothing to migrate. Name a file in lyn.json: \"database\": \"database/app.sqlite\"\n");
        lyn_app_free(app);
        return 1;
    }
    bool back = flag(argc, argv, "--back");
    LynVal *done = app->db ? lyn_migrate_dir(app->db, dir, back) : NULL;
    if (!done) fprintf(stderr, "Nothing was changed: %s\n", app->db ? app->db->last_err : "the app has no \"database\" in lyn.json");
    for (size_t i = 0; i < lyn_arr_len(done); i++) printf("%s %s\n", back ? "undone" : "done  ", lyn_as_str(lyn_arr_get(done, i), ""));
    if (done && !lyn_arr_len(done)) puts(back ? "Nothing to undo" : "Nothing to do");
    int rc = done ? 0 : 1;
    lyn_free(done);
    lyn_app_free(app);
    return rc;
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
    const char *own = own_app(), *cmd = argc < 2 ? "help" : argv[1];
    if (own && (argc < 2 || argv[1][0] == '-' || strcmp(cmd, "serve") == 0 || strncmp(cmd, "queue:", 6) == 0 || strcmp(cmd, "migrate") == 0 || strcmp(cmd, "schedule:list") == 0)) {
        bool named = argc >= 2 && argv[1][0] != '-';
        char **v = (char **)calloc((size_t)argc + 3, sizeof(char *));
        int n = 0;
        v[n++] = argv[0];
        v[n++] = (char *)(named ? cmd : "serve");
        v[n++] = (char *)own;
        for (int i = named ? 2 : 1; i < argc; i++) v[n++] = argv[i];
        argv = v; argc = n; cmd = v[1];
    }
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) { print_help(); return 0; }
    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0 || strcmp(cmd, "-v") == 0) { puts(LYN_ROC_VERSION); return 0; }
    if (strcmp(cmd, "lsp") == 0) return lyn_lsp_run_stdio();
    if (strcmp(cmd, "studio:demo") == 0 && argc == 3) return lyn_studio_print_demo(argv[2]); /* for Studio only */
    if (strcmp(cmd, "schedule:run") == 0 && argc == 5 && strcmp(argv[4], "--studio") == 0) return lyn_schedule_run(argv[3], argv[2], 3); /* the same */
    if (strcmp(cmd, "serve") == 0 || strcmp(cmd, "dev") == 0) return serve(argc, argv);
    if (strcmp(cmd, "list") == 0) return list(argc, argv);
    if (strcmp(cmd, "ui:add") == 0) return ui_add(argc, argv);
    if (strcmp(cmd, "migrate") == 0) return migrate(argc, argv);
    if (strcmp(cmd, "queue:work") == 0) return lyn_queue_work(folder(argc, argv), flag(argc, argv, "--once"));
    if (strcmp(cmd, "new") == 0) {
        char err[PATH_MAX + 64];
        const char *dir = NULL, *ext = NULL;
        bool ok = true;
        for (int i = 2; i < argc; i++) {
            if (strncmp(argv[i], "--ext=", 6) == 0) ext = argv[i] + 6;
            else if (strcmp(argv[i], "--ext") == 0 && i + 1 < argc) ext = argv[++i];
            else if (!dir && argv[i][0] != '-') dir = argv[i];
            else ok = false;
        }
        if (!ok || !dir) { fprintf(stderr, "Usage: lynroc new <dir> [--ext=lynroc|lroc]\n"); return 1; }
        if (!lyn_app_scaffold_new(dir, ext, err, sizeof(err))) { fprintf(stderr, "%s\n", err); return 1; }
        printf("Made a new project in %s. Start it: lynroc serve %s\n", dir, dir);
        return 0;
    }
    if (strcmp(cmd, "compile") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: lynroc compile <file.lynroc>\n"); return 1; }
        LynCompileResult *cr = lyn_compile_file(argv[2]);
        bool ok = cr->ok;
        if (ok) printf("## ========== Roc ==========\n%s\n// ========== JavaScript ==========\n%s\n", cr->roc_src ? cr->roc_src : "", cr->js_src && *cr->js_src ? cr->js_src : "// none: nothing here follows state");
        else lyn_print_errors(cr->errors);
        lyn_compile_free(cr);
        return ok ? 0 : 1;
    }
    if (strcmp(cmd, "check") == 0 || strcmp(cmd, "build") == 0) {
        LynVal *errors = NULL;
        const char *dir = folder(argc, argv);
        char out[PATH_MAX];
        snprintf(out, sizeof(out), "%s/build", dir);
        for (int i = 2; i < argc; i++) { if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) snprintf(out, sizeof(out), "%s", argv[i + 1]); else if (strncmp(argv[i], "--out=", 6) == 0) snprintf(out, sizeof(out), "%s", argv[i] + 6); }
        bool make = *cmd == 'b', ok = make ? lyn_app_build(dir, out, &errors) : lyn_app_check(dir, &errors);
        if (!ok) lyn_print_errors(errors);
        else if (make) printf("Built %s. It needs APP_KEY and LYN_ENV=production in its surroundings, or in %s/.env: %s/app --port 8080\n", out, out, out);
        else printf("OK: %s\n", dir);
        lyn_free(errors);
        return ok ? 0 : 1;
    }
    if (strcmp(cmd, "queue:stats") == 0 || strcmp(cmd, "schedule:list") == 0) {
        LynApp *app = open_app(argc, argv, true);
        if (!app) return 1;
        if (*cmd == 'q') print_json(lyn_queue_stats(&app->queue));
        else {
            LynVal *l = lyn_schedule_list(&app->schedule);
            for (size_t i = 0; i < lyn_arr_len(l); i++) {
                const LynVal *t = lyn_arr_get(l, i);
                printf("  %-32s %s%s\n", lyn_obj_get_str(t, "name", ""), lyn_obj_get_str(t, "cron", ""), lyn_cron_valid(lyn_obj_get_str(t, "cron", "")) ? "" : "   (isn't a time: it doesn't run)");
            }
            lyn_free(l);
        }
        lyn_app_free(app);
        return 0;
    }
    if (strcmp(cmd, "ui:list") == 0) {
        LynVal *cat = lyn_uikit_catalog();
        for (size_t i = 0; i < lyn_arr_len(cat); i++) printf("  %-12s %s\n", lyn_obj_get_str(lyn_arr_get(cat, i), "name", ""), lyn_obj_get_str(lyn_arr_get(cat, i), "description", ""));
        lyn_free(cat);
        return 0;
    }
    if (strcmp(cmd, "clear") == 0) {
        char why[3 * PATH_MAX];
        if (!lyn_app_clear(folder(argc, argv), why, sizeof(why))) { fprintf(stderr, "%s\n", why); return 1; }
        return 0;
    }
    fprintf(stderr, "Unknown command %s. See: lynroc help\n", cmd);
    return 1;
}
