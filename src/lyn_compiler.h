#ifndef LYN_COMPILER_H
#define LYN_COMPILER_H

#include "lyn_val.h"
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    LynVal *ast;       /* { file, module, components[], functions[], endpoints[], inits[], jobs[], scheduled[], permissions[], admin[], permissionUses[] } */
    char   *module;    /* name of the Roc module */
    char   *roc_src;   /* the Roc module; a line "#L12" says that what follows stands on line 12 of the .lynroc file */
    char   *js_src;    /* browser code (empty when nothing changes there) */
    bool    ok;
    LynVal *errors;    /* array of { file, line, col, code, message } */
} LynCompileResult;

/* One file alone: what is in other files isn't known, so unknown names are no error */
LynCompileResult *lyn_compile_source(const char *source, const char *filename);
LynCompileResult *lyn_compile_file(const char *filepath);
void              lyn_compile_free(LynCompileResult *res);

/* All .lynroc files of an app together: names, permissions and who calls what are checked across them. sources may be
 * NULL (read from disk). main_src gets the Roc app that calls them; platform: the path of platform/main.roc in it. */
LynCompileResult **lyn_compile_files(const char *root, const char *const *paths, const char *const *sources, size_t n,
                                     const char *platform, char **main_src);

/* The folder whose files are pages by their names, for the next lyn_compile_files; "" or NULL: none */
void lyn_compiler_pages(const char *dir);

/* The component graph of Lyn Studio, from the compiler's own reading of the files: { files: [[component, ...] for each
 * path], contexts: {id: {id, key, kind, default, readers, writers}}, problems: [{file, line, message}] }. A component is
 * { id, name, file, line, kind: "component", route: null, layouts: [], props, renders, contexts, annotations }.
 * Files are shown relative to root. */
LynVal *lyn_graph_files(const char *root, const char *const *paths, size_t n);

/* The compiler of Roc: LYN_ROC, or roc in the PATH. Runs a program without a shell; out gets what it says */
const char *lyn_roc_bin(void);
/* dir: the folder it runs in, or NULL */
bool        lyn_run_tool(const char *dir, char *const argv[], LynBuf *out);
/* From now on the compilers started here read files in dir, the system's and their own, and no others */
void        lyn_tool_reads_only(const char *dir);
/* What roc says about the files it was given, put on the lines of the .lynroc files; false when there is no error in it */
bool        lyn_roc_errors(const char *said, LynCompileResult *const *res, const char *const *paths, size_t n, LynVal *errors);

#endif /* LYN_COMPILER_H */
