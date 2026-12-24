#ifndef LYN_EVAL_H
#define LYN_EVAL_H

#include "lyn_val.h"
#include "lyn_html.h"
#include "lyn_db.h"
#include "lyn_auth.h"
#include "lyn_batteries.h"
#include <pthread.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct LynApp    LynApp;
typedef struct LynReqCtx LynReqCtx;

/* Where the parts of a project are (docs/project-structure.md); every path is absolute. From lyn.json's keys, with
 * the standard defaults (ui/pages, ui/components, public, .lyn-cache, database/migrations) and the folders of older
 * projects (ui/pages, ui/components, database/migrations/, data/) still read. */
#define LYN_MAX_SOURCES 16
typedef struct {
    char   root[4096];
    char   sources[LYN_MAX_SOURCES][4096];
    size_t nsources;           /* 0: lyn.json names none, so every folder of the project counts */
    char   pages[4096];        /* "" when lyn.json says "pages": false */
    char   components[4096];
    char   public_dir[4096];
    char   cache[4096];
    char   migrations[4096];
    char   database[4096];     /* "" for one in memory */
    char   storage[4096];      /* uploaded files */
    char   file_cache[4096];   /* CACHE_DRIVER=file */
    char   mail_log[4096];     /* MAIL_DRIVER=log */
    char   navigation[8];      /* "spa" or "mpa" */
    char   ext[12];            /* what a new source file ends in: LYN_EXT or LYN_EXT_SHORT */
    int    port;
} LynPaths;

/* Shared application runtime */
struct LynApp {
    char           *root_dir;
    LynVal         *config;       /* parsed lyn.json */
    LynPaths       *paths;        /* where pages, components, public files, migrations ... are */
    LynVal         *last_compile; /* {durationMs, compiledFiles, totalFiles, time, timestamp}, for Studio */
    pthread_mutex_t mu;           /* profiler_reqs */
    LynEnv          env;
    LynDb          *db;
    LynPermissions *perms;
    LynRateLimiter  rl;
    LynCache        cache;
    LynDisk         disk;
    LynMailer       mailer;
    LynLive         live;
    LynQueue        queue;
    LynSchedule     schedule;
    LynLife        *life;         /* what the worker of `serve` tells its parent, or NULL */
    bool            keeps_activity; /* lyn_activity_keep: this process is one of lynroc's own commands */

    struct LynRoc  *roc;          /* the compiled app (lyn_roc.h) */
    LynVal         *manifest;     /* what is in it (lyn_project.c) */
    bool            built;        /* made by `lynroc build`: there is no source beside it */

    /* Compiled registries */
    LynVal         *components;   /* CompName -> component metadata object */
    LynVal         *comp_js;      /* CompName -> { js, needs_blocks, needs_context, needs_server, needs_live } */
    LynVal         *functions;    /* fnName -> function metadata */
    LynVal         *rpc;          /* wireName -> fnName */
    LynVal         *jobs;         /* jobType -> fnName */
    LynVal         *routes;       /* array of { path, component, file } */
    LynVal         *endpoints;    /* array of { method, path, fn, annotations, file } */
    LynVal         *admin_items;  /* auto-discovered @Admin views */
    LynVal         *inits;        /* names of the # @Init functions */
    LynVal         *admin_groups; /* Lyn.admin_group!: its name in small letters -> {name, icon, order, description} */
    LynVal         *permission_uses; /* array of {key, kind, tag, component, file, line}, for Access Control */
    char           *layout_comp;
    char           *notfound_comp;
    char           *error_page;   /* an app that doesn't compile: the page that says why, for the developer */
    char           *error_text;   /* the same as text, for code that asks */
    char            code_version[17];
    LynVal         *profiler_reqs;
};

/* Per-request execution context */
struct LynReqCtx {
    LynApp     *app;
    LynPage     page;
    LynSession  session;
    LynContext  ctx;
    LynVal     *req;          /* { method, path, query, params, headers, cookies, body, raw_body, files, ip } */
    LynVal     *user;         /* authenticated user object or NULL */
    int64_t     live_from;    /* the number of the newest live event when the request came */
    int         island_seq;
    char        island_pre[16]; /* before the number: ids of two pages never meet, a layout stays while the page changes */
    bool        needs_lyn;
    bool        needs_blocks;
    bool        needs_context;
    bool        needs_server;
    bool        needs_live;
    bool        needs_call;
    LynVal     *used_comps;   /* CompName -> js string */
    int         depth;
    bool        too_deep;
    bool        dev;
    LynVal     *route_info;   /* for Studio's profiler: {kind, pattern, handler, params} of what answers */
    int         retry_after;
    int         err_status;
    char        err_msg[512];
    int         draw_status;    /* the first error while the page was drawn: a page never answers 200 without a part */
    char        draw_msg[512];
    int64_t     job_id;       /* the job that runs, 0 outside of one */
    const char *job_lease;
    const char *err_file;     /* a text that lives as long as the app; NULL when it isn't known */
    int         err_line;
    char        err_at[256];  /* what err_file points at */
    LynVal     *err_fields;   /* {field: [message]} of Lyn.invalid!, or NULL */

    /* Request-scoped pool (auto-freed in lyn_req_free) */
    LynVal    **pool_vals;
    size_t      pool_val_len;
    size_t      pool_val_cap;
    char      **pool_strs;
    size_t      pool_str_len;
    size_t      pool_str_cap;

    bool        inline_js;    /* the runtime's scripts stand in the page itself (Studio's demos: a frame without an address) */
};

void    lyn_req_init(LynReqCtx *rc, LynApp *app, LynVal *req_obj);
void    lyn_req_free(LynReqCtx *rc);

/* Who calls: the browser (/_lyn/rpc: only functions it may call, their guards, the types of the values), the Admin
 * Console (any function; the console has checked the guards and the values already) or the server itself */
enum { LYN_CALL_BROWSER = 1, LYN_CALL_ADMIN, LYN_CALL_SERVER };

LynVal *lyn_call_function(LynReqCtx *rc, const char *fn_name, const LynVal *args,
                          int from, int *http_status_out, char *err_buf, size_t err_cap);
LynVal *lyn_eval_function(LynReqCtx *rc, const char *fn_name, const LynVal *args,
                          bool is_rpc, int *http_status_out, char *err_buf, size_t err_cap);
void lyn_error_text(LynReqCtx *rc, int status, const char *what, const char *msg, char *out, size_t cap);
LynVal *lyn_eval_endpoint(LynReqCtx *rc, const LynVal *ep_ast, int *status, char *err, size_t cap);
LynVal *lyn_run_job(LynReqCtx *rc, const LynVal *job, char *err, size_t cap);

int     lyn_guard(LynReqCtx *rc, const LynVal *annotations, const char *what, char *err, size_t cap);
bool    lyn_req_can(LynReqCtx *rc, const char *perm);
bool    lyn_req_login(LynReqCtx *rc, const LynVal *user);
void    lyn_req_logout(LynReqCtx *rc);
/* The account's row now, without looking at the session; NULL when it is gone or there is no table. mark: tells one
 * stored password from another */
LynVal *lyn_account_row(LynApp *app, const LynVal *id, char mark[17]);
/* The table with the accounts, for the Admin Console and Studio: "auth" in lyn.json, else a table users or members.
 * LYN_ACCOUNTS_UNKNOWN: the database can't be read, which isn't the same as an app without accounts */
enum { LYN_ACCOUNTS_UNKNOWN = -1, LYN_ACCOUNTS_NONE, LYN_ACCOUNTS_THERE };
int     lyn_app_accounts(const LynApp *app, char out[97]);
bool    lyn_app_accounts_table(const LynApp *app, char out[97]);

char   *lyn_app_css_version(const LynApp *app);
char   *lyn_render_component(LynReqCtx *rc, const char *comp_name, const LynVal *props, const char *children_html);
char   *lyn_render_page(LynReqCtx *rc, const char *comp_name, const LynVal *props, const char *children_html);
/* "navigation": "spa" in lyn.json; without the key every link loads a whole page */
bool    lyn_app_is_spa(const LynApp *app);
char   *lyn_render_document(LynReqCtx *rc, const char *body_html);

#ifdef __cplusplus
}
#endif

#endif /* LYN_EVAL_H */
