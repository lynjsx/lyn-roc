#ifndef LYN_MODULE_H
#define LYN_MODULE_H

/* What the compiler knows about the .lynroc files of an app while it works. lyn_compiler.c reads the files, the
 * annotations and the names; lyn_component.c turns markup into Roc and browser code. */

#include "lyn_parse.h"

struct LynModule;
typedef struct {
    enum { D_RAW, D_FN, D_COMP } kind;
    size_t       s, e;            /* the whole text, with its type */
    size_t       def, name_at;    /* where "name = ..." starts */
    size_t       val;             /* where its value starts; ends at e */
    const char  *name;            /* as written: save! */
    const char  *shown;           /* without the ! */
    const char  *qname;           /* Module.save */
    const char  *wire;            /* what the browser calls it */
    const char **types;           /* of the parameters, "" when not known; none for {} */
    const char **params;          /* their names */
    int          ntypes, nparams;
    bool         typed;           /* there is a "name : Type" above it */
    const char  *ret;             /* the type of the result */
    bool         effect;          /* its name ends with ! */
    bool         called;          /* browser code calls it */
    bool         guarded;         /* says who may call it */
    bool         markup;          /* has markup or state in it: lyn_component.c writes it */
    bool         reactive;        /* component: changes in the browser */
    LynVal      *anns;
    LynVal      *callers;         /* functions: the components that call it from the browser, or NULL */
    const char  *doc;             /* the first line of the comment above it, or "" */
} LynDecl;

typedef struct LynModule {
    LynSrc       src;
    const char  *name;            /* of the module in Roc */
    const char **uses;            /* imports of this app */
    int          nuses;
    LynDecl     *d;
    int          nd;
    struct LynProject *pr;
} LynModule;

typedef struct LynProject {
    LynModule *m;
    int        n;
    LynMem    *mem;
    bool       alone;             /* one file without its app: what other files have isn't known */
} LynProject;

/* The value of one function with markup, as Roc, and the browser code of a component */
typedef struct {
    char *roc;
    char *js;                     /* "" for one without interactive parts */
    bool  blocks, context, server, live;
} LynCompOut;

bool lyn_compile_component(LynModule *m, LynDecl *d, LynCompOut *out);
/* { props, renders, hooks: [{key, variable, default, kind}] } for the component graph of Studio */
LynVal *lyn_component_graph(LynModule *m, LynDecl *d);

/* What a name means in this file: "save!", "save", "Mod.save!"; NULL when it is no function of the app */
LynDecl *lyn_find_fn(LynModule *m, const char *name);
/* The component of <Name>; an error is reported when there is none or more than one, unless the file is alone */
LynDecl *lyn_find_component(LynModule *m, const char *name, size_t pos);

/* The statement that stands at pos, for errors: Lyn.at!("ui/pages/index.lynroc:7") */
void lyn_note_place(const LynModule *m, size_t pos, LynBuf *out);

#endif
