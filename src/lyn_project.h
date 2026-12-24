#ifndef LYN_PROJECT_H
#define LYN_PROJECT_H

#include "lyn_http.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fills p for the project in root (config: its lyn.json, or NULL to read it). notices: say, once, which key or folder
 * has a new name when an old one is in use. */
void    lyn_paths_resolve(const char *root, const LynVal *config, LynPaths *p, bool notices);
/* A path below the project as the project shows it: "ui/pages/index.lynroc" */
const char *lyn_paths_rel(const LynPaths *p, const char *abs_path);
/* How long the end of a source file's name is: 7 for "Card.lynroc", 5 for "Card.lroc"; 0 when it is no source file */
size_t  lyn_source_end(const char *path);
/* dir/name with the end it has there already, whichever of the two; else with ext. A component never gets a second file
 * beside its first. false: too long */
bool    lyn_source_target(const char *dir, const char *name, const char *ext, char *out, size_t cap);
/* No more lines about old names in this process (a worker that starts again) */
void    lyn_paths_quiet(void);

LynApp *lyn_app_load(const char *root_dir, LynVal **errors_out);
/* The same without its # @Init functions: to migrate, since they may read tables that aren't there yet, and to look */
LynApp *lyn_app_open(const char *root_dir, LynVal **errors_out);
/* Asked when an app is compiled, before anything of it is in this process; false: it isn't loaded */
extern bool (*lyn_app_before_load)(const char *root_dir, char *why, size_t cap);
LynApp *lyn_app_broken(const char *root_dir, const LynVal *errors);
void    lyn_app_free(LynApp *app);
bool    lyn_app_check(const char *root_dir, LynVal **errors_out);   /* compiles; nothing of the app runs */
bool    lyn_app_build(const char *root_dir, const char *out_dir, LynVal **errors_out);
bool    lyn_self_path(char *out, size_t cap);
/* Lyn for Roc, as files for the compiler of Roc; hash gets what is in them */
bool    lyn_write_platform(const char *dir, LynBuf *hash);
/* The source files (.lynroc and .lroc) of a project: absolute paths, sorted, each once */
void    lyn_project_sources(const LynPaths *p, LynVal *out_paths);
/* The component graph of Lyn Studio: { components, contexts, problems } (docs/studio.md) */
LynVal *lyn_app_graph(const char *root_dir, const LynVal *config);
/* {files, problems:[{message, file, line, column}]}: what `lynroc check` finds */
LynVal *lyn_project_check(const char *root_dir);
/* The cache folder (lyn_clear.c). clear deletes what Lyn made there, and never anything of the app: when the folder is the
 * app's own or has something of it, or a file can't be deleted, it gives false and says why. */
bool    lyn_app_clear(const char *root_dir, char *why, size_t cap);
/* Is the cache folder one of the app's own? what: "the app itself", or "the app's ui"; may be NULL */
bool    lyn_cache_holds(const LynPaths *p, char *what, size_t cap);
bool    lyn_cache_made(const char *cache, const char *rel); /* is the file at rel, below the cache folder, one that Lyn made? By its name */
bool    lyn_delete_tree(const char *path);            /* a file, or a folder with what is in it; links aren't followed */
/* A new app in a folder without files. preset: "default", "minimal", "api", "saas", or NULL for the first; ext: "lynroc",
 * "lroc", or NULL for the usual one */
bool    lyn_app_scaffold_new(const char *target_dir, const char *preset, const char *ext, char *err, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* LYN_PROJECT_H */
