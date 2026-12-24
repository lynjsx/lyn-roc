#ifndef LYN_PARSE_H
#define LYN_PARSE_H

/* Reads .lynroc: expressions and statements of Roc, with markup among them. Everything comes back as a tree of Nd.
 * Positions count in the file. The compiler of Roc checks the Roc itself; this reader has to know enough to turn
 * the parts that change in the browser into JavaScript (lyn_component.c). */

#include "lyn_val.h"
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    /* values */
    N_NUM, N_STR, N_TPL, N_ID, N_TAG, N_LIST, N_REC, N_PROP, N_SPREAD, N_TUPLE,
    N_MEMBER, N_INDEX, N_CALL, N_NOT, N_NEG, N_TRY, N_BIN, N_AND, N_OR, N_NULLISH,
    N_IF, N_MATCH, N_ARM, N_LAMBDA, N_BLOCK, N_NONE,
    /* markup */
    N_JSX, N_FRAG, N_TEXT, N_HOLE, N_ATTR,
    /* statements */
    S_DEF, S_TYPE, S_EXPR, S_RETURN, S_FOR, S_WHILE, S_BREAK, S_CONTINUE, S_CRASH, S_EXPECT, S_IMPORT
} NdKind;

typedef struct Nd Nd;
struct Nd {
    NdKind      k;
    size_t      s, e;      /* where it stands */
    const char *str;       /* name, text, tag, attribute; S_DEF: the name, "" for a pattern */
    const char *op;        /* operator */
    Nd         *a, *b, *c;
    Nd        **v;         /* items, arguments, children, parameters, statements */
    int         n, cap;
    Nd        **attr;      /* markup: attributes */
    int         nattr, cattr;
    bool        var, paren, else_;   /* S_DEF: var; in brackets; N_IF: has an else */
    /* for lyn_component.c */
    void       *sym;       /* N_ID: what the name means */
    int         fl;
    int         id;
};

/* Memory of one compilation: all of it goes at the end */
typedef struct LynMem { struct LynMem *next; size_t used, size; char data[]; } LynMem;
void *lyn_mem(LynMem **m, size_t n);
char *lyn_mem_text(LynMem **m, const char *s, size_t n);
char *lyn_mem_fmt(LynMem **m, const char *fmt, ...);
void  lyn_mem_free(LynMem **m);

typedef struct {
    const char *path;
    const char *text;
    size_t      len;
    LynVal     *errors;    /* array of { file, line, col, code, message } */
    LynMem    **mem;
    size_t      seen;      /* lyn_src_line counts on from here: up to seen there are so many line ends */
    int         ends;
    size_t      again;     /* from here on stands one component a second time (lyn_component.c, with_permissions), 0: none */
    int         again_line;/* the line it begins in; "\f\n" is no line of the file */
} LynSrc;

int  lyn_src_line(const LynSrc *s, size_t pos);
void lyn_src_verror(const LynSrc *s, size_t pos, const char *code, const char *fmt, va_list ap);
void lyn_src_error(const LynSrc *s, size_t pos, const char *code, const char *fmt, ...);

typedef struct {
    const LynSrc *src;
    size_t        pos, end;
    int           depth;
    bool          handler;  /* code of an event: a few words of the browser are known there */
    bool          bad;      /* something couldn't be read; reading has stopped */
} LynParser;

Nd *lyn_nd(LynMem **m, NdKind k, size_t s, size_t e);
void lyn_nd_add(LynMem **m, Nd *n, Nd *item);

/* The value of a definition, from p->pos to p->end; nothing may follow. NULL after an error (already reported) */
Nd *lyn_parse_value(LynParser *p);

/* Behind a text, a comment or white space at i; i when there is none */
size_t lyn_roc_skip(const char *t, size_t i, size_t end);
size_t lyn_roc_space(const char *t, size_t i, size_t end);
/* at ( [ {: its partner, or end; markup in between isn't understood */
size_t lyn_roc_match(const char *t, size_t i, size_t end);
/* is the < at i the start of a tag? */
bool   lyn_starts_markup(const char *t, size_t i, size_t end);

int         lyn_edit_distance(const char *a, const char *b);
const char *lyn_nearest(const char *word, const char *const *names, size_t n);
bool        lyn_word_char(char c);

#endif
