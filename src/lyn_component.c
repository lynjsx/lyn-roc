/* Turns the markup of a component into Roc that writes HTML, and the parts of it that change in the browser into
 * JavaScript.
 *
 * What changes: what State.use!, State.context! and State.live! give, and what is worked out of it. Everything else
 * is worked out on the server only. When a part that changes needs such a value, the server sends the finished
 * value along ("capture"): $p.k1 in the browser, Lx.cap("k1", ...) in Roc.
 *
 * A part that changes is one of
 *   - a text   <!--pe:t:1-->...<!--/pe:t-->     texts:  {"1": function -> text}
 *   - an attribute                              attrs:  [{el, attr, fn}]
 *   - a block  <!--pe:b:2-->...<!--/pe:b:2-->   blocks: {"2": function -> nodes}, for markup that comes and goes
 * Roc draws all of them once, so that a page is complete without JavaScript. */

#include "lyn_module.h"
#include "lyn_draw.h"
#include "lyn_html.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ================= What names mean ================= */

typedef enum {
    K_STATIC,   /* known on the server only */
    K_STATE,    /* a state variable: $s.name */
    K_WORKED,   /* worked out of state: $d.name */
    K_MARKUP,   /* markup with parts that change, drawn where the name stands */
    K_JS,       /* a name of the browser code */
    K_ACTION    /* a function that sets state: go = |by| { $count = $count + by }, for handlers */
} SymKind;

typedef struct Sym {
    struct Sym *up;
    const char *name;
    SymKind     k;
    int         level;    /* K_STATIC: the round of a loop it belongs to, 0 for the component */
    const char *js;
    Nd         *def;      /* its value */
    bool        done, busy, dropped, waits;
} Sym;

/* A condition or a few definitions around captured values: Roc code before and behind */
typedef struct Guard { struct Guard *up; const char *pre, *post; int level; } Guard;

/* Where captured values go: the component, or a row of a loop */
typedef struct Sink {
    struct Sink *up;
    int          level;
    const char  *row;      /* JS name of the row */
    LynBuf       cells;    /* rows: Val, Val, ... */
    const char **have;     /* texts that are captured already */
    int          n, cap;
} Sink;

typedef struct {
    LynModule *m;
    LynDecl   *d;
    const LynSrc *src;
    LynMem   **mem;
    Sym       *top;
    Guard     *guard;
    Guard     *around;     /* the conditions around the loop of rows that is being written */
    Sink      *sink;
    LynBuf     texts, attrs, events, blocks, derived, contexts, actions;
    LynBuf    *caps;       /* Lx.cap(...) pieces that belong in front of the part being written */
    int        places, els, names, ncaps;
    bool       in_handler, awaits, bad, marks, root;
    bool       uses_d;     /* the function being written reads $d */
    int        need_blocks, need_context, need_server, need_live;
} Cx;

static void cerr(Cx *c, size_t pos, const char *fmt, ...) {
    c->bad = true;
    va_list ap; va_start(ap, fmt);
    lyn_src_verror(c->src, pos, "SYNTAX", fmt, ap);
    va_end(ap);
}
static const char *cut(Cx *c, size_t s, size_t e) { return lyn_mem_text(c->mem, c->src->text + s, e - s); }

static Sym *bind(Cx *c, const char *name, SymKind k, int level, const char *js, Nd *def) {
    Sym *s = (Sym *)lyn_mem(c->mem, sizeof(Sym));
    *s = (Sym){.up = c->top, .name = name, .k = k, .level = level, .js = js, .def = def};
    return c->top = s;
}
static Sym *look(Cx *c, const char *name) { for (Sym *s = c->top; s; s = s->up) if (strcmp(s->name, name) == 0) return s; return NULL; }
/* $count means the state variable count, unless there is a $count of its own */
static Sym *look_set(Cx *c, const char *name) { Sym *s = look(c, name); return s || *name != '$' ? s : look(c, name + 1); }

static const char *js_name(Cx *c, const char *name) { return lyn_mem_fmt(c->mem, "%s$%d", *name == '$' ? name + 1 : name, ++c->names); }

/* The names a pattern gives to things */
static void bind_pattern(Cx *c, const Nd *p, SymKind k, int level) {
    if (!p) return;
    if (p->k == N_ID) { if (strcmp(p->str, "_") != 0) bind(c, p->str, k, level, k == K_JS ? js_name(c, p->str) : NULL, NULL); return; }
    if (p->k == N_SPREAD && p->str) { bind(c, p->str, k, level, k == K_JS ? js_name(c, p->str) : NULL, NULL); return; }
    if (p->k == N_CALL) { for (int i = 0; i < p->n; i++) bind_pattern(c, p->v[i], k, level); return; }
    if (p->k == N_PROP) { bind_pattern(c, p->a, k, level); return; }
    for (int i = 0; i < p->n; i++) bind_pattern(c, p->v[i], k, level);
}

/* The browser code of this component calls d; Studio shows who calls what */
static void called_from(const Cx *c, LynDecl *d) {
    d->called = true;
    if (!d->callers) d->callers = lyn_arr();
    for (size_t i = 0; i < lyn_arr_len(d->callers); i++) if (strcmp(lyn_as_str(lyn_arr_get(d->callers, i), ""), c->d->qname) == 0) return;
    lyn_arr_push(d->callers, lyn_str(c->d->qname));
}

static bool is_event(const Nd *a) { return a->k == N_ATTR && strncmp(a->str, "on", 2) == 0 && isupper((unsigned char)a->str[2]); }

static bool has_markup(const Nd *n) {
    if (!n) return false;
    if (n->k == N_JSX || n->k == N_FRAG) return true;
    if (has_markup(n->a) || has_markup(n->b) || has_markup(n->c)) return true;
    for (int i = 0; i < n->n; i++) if (has_markup(n->v[i])) return true;
    return false;
}

/* What an expression uses: does any of it live in the browser, and what is the innermost loop it belongs to? */
typedef struct { bool js, events; int level; size_t at; const char *who; } Uses;

static void uses(Cx *c, const Nd *n, Uses *u) {
    if (!n) return;
    Sym *keep = c->top;
    switch (n->k) {
        case N_ID: {
            Sym *s = look_set(c, n->str);
            if (!s) return;
            if (s->k == K_STATIC) { if (s->level > u->level) u->level = s->level; }
            else if (!u->js) { u->js = true; u->at = n->s; u->who = n->str; }
            return;
        }
        case N_LAMBDA:
            for (int i = 0; i < n->n; i++) bind_pattern(c, n->v[i], K_STATIC, 0);
            uses(c, n->b, u);
            c->top = keep;
            return;
        case N_BLOCK:
            for (int i = 0; i < n->n; i++) {
                uses(c, n->v[i], u);
                if (n->v[i]->k == S_DEF) bind_pattern(c, n->v[i]->a, K_STATIC, 0);
            }
            c->top = keep;
            return;
        case S_DEF: uses(c, n->b, u); return;
        case S_FOR: uses(c, n->b, u); bind_pattern(c, n->a, K_STATIC, 0); uses(c, n->c, u); c->top = keep; return;
        case N_MATCH:
            uses(c, n->a, u);
            for (int i = 0; i < n->n; i++) {
                for (int j = 0; j < n->v[i]->n; j++) bind_pattern(c, n->v[i]->v[j], K_STATIC, 0);
                uses(c, n->v[i]->c, u);
                uses(c, n->v[i]->b, u);
                c->top = keep;
            }
            return;
        case N_JSX: case N_FRAG:
            for (int i = 0; i < n->nattr; i++) { if (is_event(n->attr[i])) u->events = true; else uses(c, n->attr[i]->a, u); }
            for (int i = 0; i < n->n; i++) uses(c, n->v[i], u);
            return;
        case N_PROP: uses(c, n->a, u); return;
        default:
            uses(c, n->a, u); uses(c, n->b, u); uses(c, n->c, u);
            for (int i = 0; i < n->n; i++) uses(c, n->v[i], u);
            return;
    }
}
static Uses uses_of(Cx *c, const Nd *n) { Uses u = {0}; uses(c, n, &u); return u; }
static bool is_js(Cx *c, const Nd *n) { return uses_of(c, n).js; }
static bool is_live(Cx *c, const Nd *n) { Uses u = uses_of(c, n); return u.js || u.events; }

/* list.map(|x| <li/>): the loop of markup */
static bool is_loop(const Nd *n) {
    return n->k == N_CALL && n->a->k == N_MEMBER && (strcmp(n->a->str, "map") == 0 || strcmp(n->a->str, "map_with_index") == 0) && n->n == 1 && n->v[0]->k == N_LAMBDA && has_markup(n->v[0]);
}
/* does the shape matter: is it something whose parts are drawn one by one? */
static bool is_shape(Cx *c, const Nd *n) {
    if (n->k == N_ID) { Sym *s = look(c, n->str); return s && s->k == K_MARKUP; }
    if (n->k == N_JSX || n->k == N_FRAG) return true;
    if (n->k == N_IF) return is_shape(c, n->b) || (n->c && is_shape(c, n->c));
    if (n->k == N_MATCH) { for (int i = 0; i < n->n; i++) if (is_shape(c, n->v[i]->b)) return true; return false; }
    if (n->k == N_BLOCK) return n->n && n->v[n->n - 1]->k == S_EXPR && is_shape(c, n->v[n->n - 1]->a);
    return is_loop(n);
}

/* ================= Texts in Roc and in JavaScript ================= */

static void roc_quote(LynBuf *b, const char *s, size_t n) {
    lynbuf_putc(b, '"');
    for (size_t i = 0; i < n; i++) {
        unsigned char x = (unsigned char)s[i];
        if (x == '"' || x == '\\') { lynbuf_putc(b, '\\'); lynbuf_putc(b, (char)x); }
        else if (x == '$') lynbuf_puts(b, "\\$");
        else if (x == '\n') lynbuf_puts(b, "\\n");
        else if (x == '\t') lynbuf_puts(b, "\\t");
        else if (x == '\r') lynbuf_puts(b, "\\r");
        else if (x < 32 || x == 127) lynbuf_appendf(b, "\\u(%x)", x);
        else lynbuf_putc(b, (char)x);
    }
    lynbuf_putc(b, '"');
}
static void js_quote(LynBuf *b, const char *s) {
    LynVal *v = lyn_str(s);
    char *j = lyn_json_stringify_safe(v);
    for (const char *p = j; *p; p++) { if (*p == '$') lynbuf_puts(b, "\\u0024"); else lynbuf_putc(b, *p); } /* $d. stands for something here */
    free(j);
    lyn_free(v);
}

/* The parts of Lx.html([ ... ]) */
typedef struct { LynBuf out, lit; int n, line, last; } Parts; /* line: where the next code stands in the .lynroc file */
static void parts_init(Parts *p) { memset(p, 0, sizeof(*p)); lynbuf_init(&p->out); lynbuf_init(&p->lit); lynbuf_puts(&p->out, ""); }
static void parts_flush(Parts *p) {
    if (!p->lit.len) return;
    if (p->n++) lynbuf_puts(&p->out, ", ");
    roc_quote(&p->out, p->lit.data, p->lit.len);
    lynbuf_clear(&p->lit);
}
/* #L7: what follows stands in line 7 of the .lynroc file. lyn_roc_errors() reads it */
static void parts_line(Parts *p, const char *roc) {
    if (p->line && (p->line != p->last)) lynbuf_appendf(&p->out, "\n#L%d\n", p->line);
    p->last = strstr(roc, "\n#L") ? 0 : p->line;
}
static void parts_code(Parts *p, const char *roc) { parts_flush(p); if (p->n++) lynbuf_puts(&p->out, ", "); parts_line(p, roc); lynbuf_puts(&p->out, roc); }
static void parts_codef(Parts *p, const char *fmt, ...) {
    char small[600];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(small, sizeof(small), fmt, ap);
    va_end(ap);
    if (n < (int)sizeof(small)) { parts_code(p, small); return; }
    char *big = (char *)malloc((size_t)n + 1);
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    parts_code(p, big);
    free(big);
}
static const char *parts_end(Cx *c, Parts *p) { /* "[...]" */
    parts_flush(p);
    const char *t = lyn_mem_fmt(c->mem, "[%s]", p->out.data);
    lynbuf_free(&p->out); lynbuf_free(&p->lit);
    return t;
}
static const char *mem_of(Cx *c, LynBuf *b) { const char *t = lyn_mem_text(c->mem, b->data ? b->data : "", b->len); lynbuf_free(b); return t; }

/* ================= Roc ================= */

typedef enum { PLACES, INNER } Mode;   /* INNER: inside a block, which the browser draws as a whole */

static void draw(Cx *c, Parts *p, const Nd *n, Mode mode, bool root);
static const char *roc_text(Cx *c, const Nd *n);
static void js(Cx *c, LynBuf *b, const Nd *n);
static void js_show(Cx *c, LynBuf *b, const Nd *n);
static void js_node(Cx *c, LynBuf *b, const Nd *n);
static void js_handler(Cx *c, LynBuf *b, const Nd *n);

/* The Roc of something that gives markup, as a value of type Html */
static const char *roc_html(Cx *c, const Nd *n, bool root) {
    Parts p; parts_init(&p);
    draw(c, &p, n, PLACES, root);
    return lyn_mem_fmt(c->mem, "Lx.html(%s)", parts_end(c, &p));
}
/* "Str" of something in markup */
static const char *roc_str(Cx *c, const Nd *n, Mode mode) {
    Parts p; parts_init(&p);
    draw(c, &p, n, mode, false);
    const char *t = parts_end(c, &p);
    return strcmp(t, "[]") == 0 ? "\"\"" : lyn_mem_fmt(c->mem, "Str.join_with(%s, \"\")", t);
}

/* The text of the file with the markup in it replaced */
static void collect(Cx *c, const Nd *n, LynBuf *b, size_t *at) {
    if (!n || !has_markup(n)) return;
    Sym *keep = c->top;
    if (n->k == N_JSX || n->k == N_FRAG || (n->k == S_RETURN && n->a && is_shape(c, n->a)) || (n->k == S_DEF && is_shape(c, n->b))) {
        const Nd *x = n->k == S_RETURN ? n->a : n->k == S_DEF ? n->b : n;
        lynbuf_append(b, c->src->text + *at, x->s - *at);
        lynbuf_puts(b, roc_html(c, x, false));
        *at = x->e;
        return;
    }
    if (n->k == N_LAMBDA) for (int i = 0; i < n->n; i++) bind_pattern(c, n->v[i], K_STATIC, 0);
    if (n->k == S_FOR) bind_pattern(c, n->a, K_STATIC, 0);
    if (n->k == N_LAMBDA && is_shape(c, n->b) && n->b->k != N_JSX && n->b->k != N_FRAG) {
        lynbuf_append(b, c->src->text + *at, n->b->s - *at);
        lynbuf_puts(b, roc_html(c, n->b, false));
        *at = n->b->e;
        c->top = keep;
        return;
    }
    const Nd *k[3] = {n->k == S_FOR ? n->b : n->a, n->k == S_FOR ? NULL : n->b, n->c};
    if (n->k == N_ARM) { k[0] = n->c; k[1] = n->b; k[2] = NULL; for (int j = 0; j < n->n; j++) bind_pattern(c, n->v[j], K_STATIC, 0); }
    if (n->k == N_LAMBDA) k[0] = NULL;
    if (n->k == N_IF || n->k == N_BIN || n->k == N_MEMBER || n->k == N_CALL || n->k == N_ARM || n->k == N_LAMBDA || n->k == S_FOR || n->k == S_DEF || n->k == S_EXPR || n->k == S_RETURN || n->k == S_WHILE || n->k == N_PROP || n->k == N_MATCH)
        for (int i = 0; i < 3; i++) collect(c, k[i], b, at);
    else { collect(c, n->a, b, at); collect(c, n->b, b, at); collect(c, n->c, b, at); }
    if (n->k != N_ARM && n->k != N_LAMBDA) for (int i = 0; i < n->n; i++) {
        collect(c, n->v[i], b, at);
        if (n->k == N_BLOCK && n->v[i]->k == S_DEF) bind_pattern(c, n->v[i]->a, K_STATIC, 0);
    }
    c->top = keep;
}
static const char *roc_text(Cx *c, const Nd *n) {
    if (!has_markup(n)) return cut(c, n->s, n->e);
    LynBuf b; lynbuf_init(&b);
    size_t at = n->s;
    collect(c, n, &b, &at);
    lynbuf_append(&b, c->src->text + at, n->e - at);
    return mem_of(c, &b);
}

/* ================= Captured values ================= */

static Sink *sink_for(Cx *c, int level) {
    for (Guard *g = c->guard; g; g = g->up) if (g->level > level) level = g->level;
    Sink *s = c->sink;
    while (s->up && s->level > level) s = s->up;
    return s;
}

/* A Roc value the browser needs; gives the JavaScript that reads it */
static const char *capture(Cx *c, const char *roc, int level) {
    Sink *s = sink_for(c, level);
    LynBuf b; lynbuf_init(&b);
    Guard *l[64];
    int n = 0;
    for (Guard *g = c->guard; g && n < 64; g = g->up) l[n++] = g;
    for (int i = n - 1; i >= 0; i--) lynbuf_puts(&b, l[i]->pre);
    lynbuf_appendf(&b, "Val.from(%s)", roc);
    for (int i = 0; i < n; i++) lynbuf_puts(&b, l[i]->post);
    const char *text = mem_of(c, &b);
    int at = -1;
    for (int i = 0; i < s->n; i++) if (strcmp(s->have[i], text) == 0) at = i;
    if (at < 0) {
        if (s->n == s->cap) {
            int cap = s->cap ? s->cap * 2 : 8;
            const char **have = (const char **)lyn_mem(c->mem, sizeof(char *) * (size_t)cap);
            if (s->n) memcpy(have, s->have, sizeof(char *) * (size_t)s->n);
            s->have = have; s->cap = cap;
        }
        at = s->n;
        s->have[s->n++] = text;
        if (s->up) { if (at) lynbuf_puts(&s->cells, ", "); lynbuf_puts(&s->cells, text); }
    }
    if (s->up) return lyn_mem_fmt(c->mem, "%s[%d]", s->row, at);
    /* each part brings the values it needs: another part may stand behind a condition */
    if (c->caps) lynbuf_appendf(c->caps, "%sLx.cap(\"k%d\", %s)", c->caps->len ? ", " : "", at + 1, text);
    return lyn_mem_fmt(c->mem, "$p.k%d", at + 1);
}

static bool is_plain(const Nd *n) { /* the same in both languages */
    if (n->k == N_STR) return true;
    if (n->k == N_NUM) return *n->str != '\'';
    if (n->k == N_NEG) return n->a->k == N_NUM;
    return n->k == N_TAG && (strcmp(n->str, "True") == 0 || strcmp(n->str, "False") == 0);
}

/* Does it call something that ends with !? In a handler that would have happened already, when the page was drawn */
/* In handlers only: short names, and what a page can do */
static const char *const SHORT[] = {"trim", "str", "int", "num", "push", "len", "at", "get", "set", "contains", "is_null", "truthy", "items", "to_json", "remove_at", "without", NULL};
static const char *const PAGE[] = {"navigate", "reload", "confirm", "alert", "prompt", "after", NULL};
/* What a handler finds in a browser */
static const char *const GLOBAL[] = {"window", "document", "localStorage", "sessionStorage", "console", "location", "history", "navigator", "encodeURIComponent", "decodeURIComponent",
    "Math", "JSON", "Date", "Number", "String", "Object", "Array", "FormData", "URLSearchParams", "parseInt", "parseFloat", "isNaN", "setTimeout", "clearTimeout", "fetch", NULL};
static bool in(const char *const *l, const char *w) { for (; *l; l++) if (strcmp(*l, w) == 0) return true; return false; }
/* A name of this function or of its file */
static bool own_name(Cx *c, const char *name) {
    if (look_set(c, name)) return true;
    for (int i = 0; i < c->m->nd; i++) if (c->m->d[i].name && strcmp(c->m->d[i].name, name) == 0) return true;
    return false;
}
static bool has_effect(Cx *c, const Nd *n) {
    if (!n) return false;
    if (n->k == N_ID && in(GLOBAL, n->str) && !own_name(c, n->str)) return true;
    if (n->k == N_CALL && n->a->k == N_ID && (in(PAGE, n->a->str) || in(SHORT, n->a->str)) && !own_name(c, n->a->str)) return true;
    if (n->k == N_CALL && n->a->str && n->a->str[0] && n->a->str[strlen(n->a->str) - 1] == '!') return true;
    if (has_effect(c, n->a) || has_effect(c, n->b) || has_effect(c, n->c)) return true;
    for (int i = 0; i < n->n; i++) if (has_effect(c, n->v[i])) return true;
    return false;
}

/* A part of browser code that only the server knows */
static bool js_static(Cx *c, LynBuf *b, const Nd *n) {
    if (is_plain(n) || n->k == N_NONE || n->k == N_LAMBDA) return false;
    Uses u = uses_of(c, n);
    if (u.js || u.events || (c->in_handler && has_effect(c, n))) return false;
    if (n->k == N_ID) {
        Sym *f = look_set(c, n->str);
        if (f && f->k == K_STATIC && f->def && f->def->k == N_LAMBDA) { cerr(c, n->s, "%s is a function of the server, and what stands here changes in the browser. Write out what it does here: |x| ...", n->str); return true; }
    }
    lynbuf_puts(b, capture(c, roc_text(c, n), u.level));
    return true;
}

/* ================= Browser code: values ================= */

/* What works the same in Roc and in the browser. runtime/dist/roc.js has one function for each name; the first
 * argument is the value in front of the point. tests/same.mjs compares both. */
static const char *const BOTH[] = {
    "is_null", "truthy", "to_str", "to_i64", "to_f64", "to_bool", "abs", "negate", "get", "at", "has_key", "set", "items", "entries", "len", "is_empty",
    "first", "last", "append", "concat", "map", "map_with_index", "keep_if", "drop_if", "count_if", "sort_by", "any", "all", "contains", "starts_with", "ends_with",
    "trim", "with_ascii_lowercased", "with_ascii_uppercased", "to_json", "is_eq", "is_gt", "is_gte", "is_lt", "is_lte", "not", NULL};
/* Lyn.name(...) */
static const char *const LYN_BOTH[] = {
    "null_val", "str", "int", "num", "bool", "arr", "obj", "from", "is_null", "truthy", "as_str", "as_int", "as_num", "as_bool", "get", "get_str", "get_int", "get_num", "get_bool",
    "has_key", "items", "entries", "len", "at", "set", "merge", "push", "coalesce", "sort_by", "to_json", "classes", "format_money", "thousands", NULL};
static const char *const STR_BOTH[] = {"join_with", "trim", "concat", "is_empty", "contains", "starts_with", "ends_with", "with_ascii_lowercased", "with_ascii_uppercased", NULL};

static size_t count(const char *const *l) { size_t n = 0; while (l[n]) n++; return n; }

static void js_args(Cx *c, LynBuf *b, const Nd *n, bool first) {
    for (int i = 0; i < n->n; i++) { if (i || !first) lynbuf_putc(b, ','); js(c, b, n->v[i]); }
}

static void js_pattern(Cx *c, LynBuf *b, const Nd *p) {
    if (p->k == N_ID) { Sym *s = strcmp(p->str, "_") == 0 ? NULL : look(c, p->str); if (s && s->js) lynbuf_puts(b, s->js); else lynbuf_appendf(b, "$_%d", ++c->names); return; }
    if (p->k == N_TUPLE) { lynbuf_putc(b, '['); for (int i = 0; i < p->n; i++) { if (i) lynbuf_putc(b, ','); js_pattern(c, b, p->v[i]); } lynbuf_putc(b, ']'); return; }
    cerr(c, p->s, "In the browser a function takes names here: |item| or |(key, value)|");
}

static void js_block(Cx *c, LynBuf *b, const Nd *n, bool value);

/* |x| ... that the browser runs */
static void js_lambda(Cx *c, LynBuf *b, const Nd *n, bool show) {
    Sym *keep = c->top;
    for (int i = 0; i < n->n; i++) bind_pattern(c, n->v[i], K_JS, 0);
    bool outer = c->awaits;
    c->awaits = false;
    lynbuf_puts(b, "(function(");
    for (int i = 0; i < n->n; i++) { if (i) lynbuf_putc(b, ','); js_pattern(c, b, n->v[i]); }
    lynbuf_puts(b, "){");
    if (n->b->k == N_BLOCK && !show) js_block(c, b, n->b, true);
    else { lynbuf_puts(b, "return "); if (show) js_show(c, b, n->b); else js(c, b, n->b); }
    lynbuf_puts(b, "})");
    if (c->awaits) cerr(c, n->s, "A server function can't be called in a function inside of a handler. Use: for item in list { ... }");
    c->awaits = outer;
    c->top = keep;
}

static void bring(Cx *c, Sym *s);

/* What stands in a handler or in a function of handlers: $d.x is worked out when it is read, since state may have changed */
static void put_late(LynBuf *b, const char *p) {
    const char *q;
    while ((q = strstr(p, "$d."))) { lynbuf_append(b, p, (size_t)(q - p)); lynbuf_puts(b, "D($s,$p)."); p = q + 3; }
    lynbuf_puts(b, p);
}

/* A function of the component that the browser calls: A_go($s,$p)(...) */
static void need_action(Cx *c, Sym *s, size_t pos) {
    if (s->done) return;
    if (s->busy) { cerr(c, pos, "%s calls itself. That can't run in the browser", s->name); return; }
    s->busy = true;
    const Nd *f = s->def;
    Sym *keep = c->top;
    LynBuf *caps = c->caps, own, in;
    lynbuf_init(&own); lynbuf_init(&in);
    Sink *sink = c->sink;
    Guard *guard = c->guard;
    bool h = c->in_handler, aw = c->awaits, ud = c->uses_d;
    c->guard = NULL;
    while (c->sink->up) c->sink = c->sink->up;
    c->in_handler = s->k == K_ACTION || h;
    c->awaits = false;
    c->top = s->up;
    c->caps = &own;
    s->js = js_name(c, lyn_mem_fmt(c->mem, "A_%s", s->name));
    for (int i = 0; i < f->n; i++) bind_pattern(c, f->v[i], K_JS, 0);
    lynbuf_puts(&in, "(");
    for (int i = 0; i < f->n; i++) { if (i) lynbuf_putc(&in, ','); js_pattern(c, &in, f->v[i]); }
    lynbuf_puts(&in, "){");
    if (f->b->k == N_BLOCK) js_block(c, &in, f->b, true);
    else { lynbuf_puts(&in, "return "); js(c, &in, f->b); }
    lynbuf_putc(&in, '}');
    s->waits = c->awaits;
    lynbuf_appendf(&c->actions, "function %s($s,$p){return %sfunction", s->js, s->waits ? "async " : "");
    put_late(&c->actions, in.data);
    lynbuf_puts(&c->actions, "}\n");
    c->top = keep; c->caps = caps; c->sink = sink; c->guard = guard;
    c->in_handler = h; c->awaits = aw; c->uses_d = ud;
    s->def->str = lyn_mem_text(c->mem, own.data ? own.data : "", own.len);
    lynbuf_free(&own); lynbuf_free(&in);
    s->busy = false; s->done = true;
}

static const char *callee_text(Cx *c, const Nd *f) {
    if (f->k == N_ID || f->k == N_TAG) return f->str;
    if (f->k == N_MEMBER && f->a->k == N_TAG) return lyn_mem_fmt(c->mem, "%s.%s", f->a->str, f->str);
    return NULL;
}

static bool is_literal(const Nd *n) { return is_plain(n); }

static void js_call(Cx *c, LynBuf *b, const Nd *n) {
    const Nd *f = n->a;
    const char *who = callee_text(c, f);
    Sym *own = f->k == N_ID ? look(c, f->str) : NULL;
    if (own && own->def && own->def->k == N_LAMBDA && (own->k == K_ACTION || own->k == K_STATIC || own->k == K_WORKED)) {
        if (own->k == K_ACTION && !c->in_handler) { cerr(c, f->s, "%s sets state, so only handlers can call it", f->str); return; }
        need_action(c, own, f->s);
        if (c->bad) return;
        bring(c, own);
        lynbuf_appendf(b, "%s%s($s,$p)(", own->waits ? "(await " : "", own->js);
        js_args(c, b, n, true);
        lynbuf_puts(b, own->waits ? "))" : ")");
        if (own->waits) c->awaits = true;
        return;
    }
    if (who && !(f->k == N_ID && look(c, who))) {
        LynDecl *d = lyn_find_fn(c->m, who);
        if (d) {
            if (!d->guarded || !d->wire || !*d->wire) {
                cerr(c, f->s, c->in_handler ? "%s runs on the server. Say above it who may call it: # @Rpc and # @Public, # @Auth or # @Permission(\"...\")"
                                            : "%s runs on the server, and what stands here changes in the browser. Work it out there: call a server function in a handler and keep the answer in state", who);
                return;
            }
            if (!c->in_handler) { cerr(c, f->s, "Server functions are called in handlers: onClick={|| { ... %s(...) }}", who); return; }
            called_from(c, d);
            c->need_server = 1;
            c->awaits = true;
            lynbuf_puts(b, "(await __lyn.callServer(");
            js_quote(b, d->wire);
            lynbuf_puts(b, ",[");
            if (!(n->n == 1 && (n->v[0]->k == N_REC || n->v[0]->k == N_BLOCK) && !n->v[0]->n)) js_args(c, b, n, true); /* f!({}) has nothing to say */
            lynbuf_puts(b, "]))");
            return;
        }
        if (strncmp(who, "Lyn.", 4) == 0) {
            if (in(LYN_BOTH, who + 4)) { lynbuf_appendf(b, "$c.L.%s(", who + 4); js_args(c, b, n, true); lynbuf_putc(b, ')'); return; }
            const char *near = lyn_nearest(who + 4, LYN_BOTH, count(LYN_BOTH));
            cerr(c, f->s, "%s isn't there in the browser%s%s. Work it out before: a value without state is worked out on the server", who, near ? ". Did you mean Lyn." : "", near ? near : "");
            return;
        }
        if (strncmp(who, "Val.", 4) == 0 && (in(BOTH, who + 4) || strcmp(who + 4, "from") == 0)) { lynbuf_appendf(b, "$c.%s(", who + 4); js_args(c, b, n, true); lynbuf_putc(b, ')'); return; }
        if (strncmp(who, "Str.", 4) == 0 && in(STR_BOTH, who + 4)) { lynbuf_appendf(b, "$c.%s(", who + 4); js_args(c, b, n, true); lynbuf_putc(b, ')'); return; }
        if (f->k == N_TAG && f->n == 0 && in((const char *const[]){"Ok", "Err", "Str", "Int", "Num", "Bool", "List", "Map", NULL}, who) && n->n == 1) { js(c, b, n->v[0]); return; }
        if (c->in_handler && f->k == N_ID) {
            if (in(PAGE, who)) { lynbuf_appendf(b, "$c.page.%s(", who); js_args(c, b, n, true); lynbuf_putc(b, ')'); return; }
            if (in(SHORT, who)) { lynbuf_appendf(b, "$c.%s(", who); js_args(c, b, n, true); lynbuf_putc(b, ')'); return; }
        }
        if (c->in_handler && in(GLOBAL, who)) { lynbuf_appendf(b, "%s(", who); js_args(c, b, n, true); lynbuf_putc(b, ')'); return; }
        if (f->k == N_ID) {
            const char *near = c->in_handler ? lyn_nearest(who, SHORT, count(SHORT)) : NULL;
            if (!near && c->in_handler) near = lyn_nearest(who, PAGE, count(PAGE));
            cerr(c, f->s, "There is no function %s in the browser%s%s", who, near ? ". Did you mean " : "", near ? near : "");
            return;
        }
        if (!(f->k == N_MEMBER && f->a->k == N_TAG && c->in_handler && in(GLOBAL, f->a->str))) {
            cerr(c, f->s, "%s isn't there in the browser, and what stands here changes there. Work it out in a server function that a handler calls", who);
            return;
        }
    }
    if (f->k == N_MEMBER) {
        bool global = f->a->k == N_TAG;
        if (!global && in(BOTH, f->str)) {
            if (strncmp(f->str, "map", 3) == 0 || strstr(f->str, "_if") || strcmp(f->str, "sort_by") == 0 || strcmp(f->str, "any") == 0 || strcmp(f->str, "all") == 0) {
                if (n->n != 1) { cerr(c, f->s, "%s takes one function: .%s(|item| ...)", f->str, f->str); return; }
            }
            lynbuf_appendf(b, "$c.%s(", f->str);
            js(c, b, f->a);
            js_args(c, b, n, false);
            lynbuf_putc(b, ')');
            return;
        }
        if (!c->in_handler) {
            const char *near = lyn_nearest(f->str, BOTH, count(BOTH));
            cerr(c, f->a->e, ".%s isn't there in the browser, and what stands here changes there%s%s%s. Work it out in a server function that a handler calls", f->str, near ? ". Did you mean ." : "", near ? near : "", near ? "?" : "");
            return;
        }
        js(c, b, f->a);
        lynbuf_appendf(b, ".%s(", f->str);
        js_args(c, b, n, true);
        lynbuf_putc(b, ')');
        return;
    }
    js(c, b, f);
    lynbuf_putc(b, '(');
    js_args(c, b, n, true);
    lynbuf_putc(b, ')');
}

/* The value that is worked out of state goes into D once it is used */
static void need_worked(Cx *c, Sym *s, size_t pos) {
    if (s->done) return;
    if (s->busy) { cerr(c, pos, "%s is worked out of itself", s->name); return; }
    s->busy = true;
    LynBuf b; lynbuf_init(&b);
    Sym *keep = c->top;
    bool h = c->in_handler;
    LynBuf *caps = c->caps;
    LynBuf own; lynbuf_init(&own);
    Sink *sink = c->sink;
    Guard *guard = c->guard;
    c->guard = NULL;
    while (c->sink->up) c->sink = c->sink->up;
    c->in_handler = false;
    c->top = s->up; /* only what stands above it */
    c->caps = &own;
    js(c, &b, s->def);
    c->top = keep; c->in_handler = h; c->caps = caps; c->sink = sink; c->guard = guard;
    lynbuf_appendf(&c->derived, "$d.%s=", s->js);
    lynbuf_puts(&c->derived, b.data ? b.data : "null");
    lynbuf_puts(&c->derived, ";\n");
    s->def->str = lyn_mem_text(c->mem, own.data ? own.data : "", own.len); /* what every reader of it brings along */
    lynbuf_free(&b); lynbuf_free(&own);
    s->busy = false; s->done = true;
}
/* ... and every part that reads it brings the values it needs */
static void bring(Cx *c, Sym *s) {
    const char *own = s->def->str;
    if (!c->caps || !own || !*own) return;
    /* what only an admin sees brings them to an admin only. A condition about the round of a loop can't be asked here */
    const Guard *l[64];
    int n = 0, from;
    for (const Guard *g = c->sink->up ? c->around : c->guard; g && n < 64; g = g->up) l[n++] = g;
    for (from = n; from > 0 && l[from - 1]->level == 0; ) from--;
    if (from < n) {
        LynBuf q; lynbuf_init(&q);
        bool asks = false;
        lynbuf_puts(&q, "(if ");
        for (int i = n - 1; i >= from; i--) { asks = asks || *l[i]->pre; lynbuf_puts(&q, l[i]->pre); }
        lynbuf_puts(&q, "Val.from(True)");
        for (int i = from; i < n; i++) lynbuf_puts(&q, l[i]->post);
        lynbuf_appendf(&q, ".truthy() { Str.join_with([%s], \"\") } else { \"\" })", own);
        const char *asked = mem_of(c, &q);
        if (asks) own = asked;
    }
    if (!(c->caps->data && strstr(c->caps->data, own))) lynbuf_appendf(c->caps, "%s%s", c->caps->len ? ", " : "", own);
}

static void js_match(Cx *c, LynBuf *b, const Nd *n, bool show);

/* ---- What the server can rule out. "admin and n > 0" changes in the browser, but for a guest it is never true:
 * then what stands behind it isn't sent to him. ---- */

static const char *both(Cx *c, const char *x, const char *y) { return !x ? y : !y ? x : lyn_mem_fmt(c->mem, "(%s and %s)", x, y); }
static const char *either(Cx *c, const char *x, const char *y) { return !x || !y ? NULL : lyn_mem_fmt(c->mem, "(%s or %s)", x, y); }

/* Can n ever be true (want) or false (!want)? A question to the server in Roc; NULL: yes, or nobody knows */
static const char *may_be(Cx *c, const Nd *n, bool want, int *level, int deep) {
    while (n->k == N_BLOCK && n->n == 1 && n->v[0]->k == S_EXPR) n = n->v[0]->a;
    if (deep > 24) return NULL;
    if (n->k == N_TAG && (strcmp(n->str, "True") == 0 || strcmp(n->str, "False") == 0)) return (*n->str == 'T') == want ? NULL : "False";
    if (is_plain(n) || has_markup(n)) return NULL;
    Uses u = uses_of(c, n);
    if (!u.js) {
        if (c->in_handler && has_effect(c, n)) return NULL;
        if (u.level > *level) *level = u.level;
        return lyn_mem_fmt(c->mem, "%s(Val.from(%s).truthy())", want ? "" : "!", roc_text(c, n));
    }
    switch (n->k) {
        case N_ID: {
            Sym *s = look_set(c, n->str), *keep = c->top;
            if (!s || !s->def || s->busy || (s->k != K_WORKED && s->k != K_JS) || s->def->k == N_LAMBDA) return NULL;
            c->top = s->up;
            const char *q = may_be(c, s->def, want, level, deep + 1);
            c->top = keep;
            return q;
        }
        case N_NOT: return may_be(c, n->a, !want, level, deep + 1);
        case N_AND: case N_OR: {
            const char *x = may_be(c, n->a, want, level, deep + 1), *y = may_be(c, n->b, want, level, deep + 1);
            return (n->k == N_AND) == want ? both(c, x, y) : either(c, x, y);
        }
        case N_IF: {
            if (!n->c) return NULL;
            const char *yes = both(c, may_be(c, n->a, true, level, deep + 1), may_be(c, n->b, want, level, deep + 1));
            const char *no = both(c, may_be(c, n->a, false, level, deep + 1), may_be(c, n->c, want, level, deep + 1));
            return either(c, yes, no);
        }
        case N_MATCH: { /* on something the server knows: the arm it takes */
            if (is_js(c, n->a)) return NULL;
            LynBuf q; lynbuf_init(&q);
            lynbuf_appendf(&q, "(match %s {\n", roc_text(c, n->a));
            for (int i = 0; i < n->n; i++) {
                const Nd *a = n->v[i];
                Sym *keep = c->top;
                for (int j = 0; j < a->n; j++) bind_pattern(c, a->v[j], K_STATIC, 0);
                const char *x = may_be(c, a->b, want, level, deep + 1);
                c->top = keep;
                lynbuf_appendf(&q, "%s => %s\n", cut(c, a->s, a->c ? a->c->e : a->a->e), x ? x : "True");
            }
            lynbuf_puts(&q, "})");
            Uses of = uses_of(c, n->a);
            if (of.level > *level) *level = of.level;
            return mem_of(c, &q);
        }
        case N_BIN: { /* show == True, show != False */
            if (n->op[1] != '=' || (*n->op != '=' && *n->op != '!')) return NULL;
            for (int side = 0; side < 2; side++) {
                const Nd *t = side ? n->a : n->b, *x = side ? n->b : n->a;
                if (t->k == N_TAG && (strcmp(t->str, "True") == 0 || strcmp(t->str, "False") == 0))
                    return may_be(c, x, ((*t->str == 'T') == (*n->op == '=')) == want, level, deep + 1);
            }
            return NULL;
        }
        case N_CALL: /* show.truthy() */
            return n->a->k == N_MEMBER && n->n == 0 && (strcmp(n->a->str, "truthy") == 0 || strcmp(n->a->str, "to_bool") == 0) ? may_be(c, n->a->a, want, level, deep + 1) : NULL;
        default: return NULL;
    }
}

/* What stands where n is true (or false) is worked out only when that can happen */
static void push_guard(Cx *c, Guard *g, const Nd *n, bool want) {
    int level = 0;
    const char *q = may_be(c, n, want, &level, 0);
    *g = (Guard){.up = c->guard, .level = level, .pre = "", .post = ""};
    if (q) { g->pre = lyn_mem_fmt(c->mem, "(if %s { ", q); g->post = " } else { Lx.none })"; }
    c->guard = g;
}

static void js_if(Cx *c, LynBuf *b, const Nd *n, bool show) {
    Uses u = uses_of(c, n->a);
    Guard g = {.up = c->guard, .level = u.level}, h = g;
    bool fixed = !u.js && !is_plain(n->a);
    lynbuf_putc(b, '(');
    if (fixed) {
        const char *q = roc_text(c, n->a);
        lynbuf_puts(b, capture(c, q, u.level));
        g.pre = lyn_mem_fmt(c->mem, "(if %s { ", q); g.post = " } else { Lx.none })";
        h.pre = lyn_mem_fmt(c->mem, "(if %s { Lx.none } else { ", q); h.post = " })";
    } else js(c, b, n->a);
    lynbuf_putc(b, '?');
    if (fixed) c->guard = &g; else push_guard(c, &g, n->a, true);
    if (show) js_show(c, b, n->b); else js(c, b, n->b);
    c->guard = g.up;
    lynbuf_putc(b, ':');
    if (fixed) c->guard = &h; else push_guard(c, &h, n->a, false);
    if (n->c) { if (show) js_show(c, b, n->c); else js(c, b, n->c); } else lynbuf_puts(b, "null");
    c->guard = g.up;
    lynbuf_putc(b, ')');
}

static void js_id(Cx *c, LynBuf *b, const Nd *n) {
    Sym *s = look_set(c, n->str);
    if (!s) {
        if (c->in_handler && in(GLOBAL, n->str)) { lynbuf_puts(b, n->str); return; }
        if (c->in_handler && (strcmp(n->str, "true") == 0 || strcmp(n->str, "false") == 0 || strcmp(n->str, "null") == 0)) { lynbuf_puts(b, n->str); return; }
        cerr(c, n->s, "%s isn't known here", n->str);
        return;
    }
    switch (s->k) {
        case K_STATE: lynbuf_appendf(b, "$s.%s", s->js); return;
        case K_WORKED: need_worked(c, s, n->s); bring(c, s); c->uses_d = true; lynbuf_appendf(b, "$d.%s", s->js); return;
        case K_JS: lynbuf_puts(b, s->js); return;
        case K_ACTION: cerr(c, n->s, "%s is a function of handlers: onClick={%s} or onClick={|| %s(...)}", n->str, n->str, n->str); return;
        case K_MARKUP: cerr(c, n->s, "%s is markup. It can stand between tags only", n->str); return;
        default: lynbuf_puts(b, capture(c, n->str, s->level)); return;
    }
}

static void js(Cx *c, LynBuf *b, const Nd *n) {
    if (c->bad) return;
    while (n->k == N_BLOCK && n->n == 1 && n->v[0]->k == S_EXPR) n = n->v[0]->a;
    if (js_static(c, b, n)) return;
    switch (n->k) {
        case N_STR: js_quote(b, n->str); return;
        case N_NUM: {
            if (*n->str == '\'') { cerr(c, n->s, "A character can't be used in the browser. Write a text"); return; }
            char t[40];
            lyn_js_number_text(strtod(n->str, NULL), t);
            lynbuf_puts(b, t);
            return;
        }
        case N_TPL:
            lynbuf_puts(b, "(\"\"");
            for (int i = 0; i < n->n; i++) { lynbuf_putc(b, '+'); if (n->v[i]->k == N_STR) js_quote(b, n->v[i]->str); else { lynbuf_puts(b, "$c.to_str("); js(c, b, n->v[i]); lynbuf_putc(b, ')'); } }
            lynbuf_putc(b, ')');
            return;
        case N_ID: js_id(c, b, n); return;
        case N_TAG:
            if (strcmp(n->str, "True") == 0) lynbuf_puts(b, "true");
            else if (strcmp(n->str, "False") == 0) lynbuf_puts(b, "false");
            else if (strcmp(n->str, "Null") == 0) lynbuf_puts(b, "null");
            else if (c->in_handler && in(GLOBAL, n->str)) lynbuf_puts(b, n->str);
            else js_quote(b, n->str);
            return;
        case N_LIST: case N_TUPLE:
            lynbuf_putc(b, '[');
            for (int i = 0; i < n->n; i++) {
                if (i) lynbuf_putc(b, ',');
                if (n->v[i]->k == N_SPREAD) { cerr(c, n->v[i]->s, "Write list.concat(other) here"); return; }
                js(c, b, n->v[i]);
            }
            lynbuf_putc(b, ']');
            return;
        case N_REC:
            lynbuf_puts(b, "$c.rec([");
            for (int i = 0; i < n->n; i++) {
                const Nd *x = n->v[i];
                if (i) lynbuf_putc(b, ',');
                if (x->k == N_SPREAD) { lynbuf_puts(b, "[null,"); js(c, b, x->a); }
                else { lynbuf_putc(b, '['); js_quote(b, x->str); lynbuf_putc(b, ','); js(c, b, x->a); }
                lynbuf_putc(b, ']');
            }
            lynbuf_puts(b, "])");
            return;
        case N_MEMBER:
            js(c, b, n->a);
            if (isdigit((unsigned char)*n->str)) lynbuf_appendf(b, "[%s]", n->str); else lynbuf_appendf(b, ".%s", n->str);
            return;
        case N_CALL: js_call(c, b, n); return;
        case N_NOT: lynbuf_puts(b, "$c.not("); js(c, b, n->a); lynbuf_putc(b, ')'); return;
        case N_NEG: lynbuf_puts(b, "$c.negate("); js(c, b, n->a); lynbuf_putc(b, ')'); return;
        case N_TRY: js(c, b, n->a); return;
        case N_AND: case N_OR:
            lynbuf_puts(b, "($c.yes("); js(c, b, n->a); lynbuf_puts(b, n->k == N_AND ? ")&&$c.yes(" : ")||$c.yes(");
            { Guard g; push_guard(c, &g, n->a, n->k == N_AND); js(c, b, n->b); c->guard = g.up; }
            lynbuf_puts(b, "))");
            return;
        case N_NULLISH: lynbuf_putc(b, '('); js(c, b, n->a); lynbuf_puts(b, "??"); js(c, b, n->b); lynbuf_putc(b, ')'); return;
        case N_BIN: {
            static const char *const OP[][2] = {{"+", "plus"}, {"-", "minus"}, {"*", "times"}, {"/", "div_by"}, {"//", "div_trunc_by"}, {"%", "rem_by"}, {"<", "is_lt"}, {">", "is_gt"}, {"<=", "is_lte"}, {">=", "is_gte"}, {NULL, NULL}};
            if (n->op[1] == '=' && (*n->op == '=' || *n->op == '!')) {
                bool simple = is_literal(n->a) || is_literal(n->b);
                if (simple) { lynbuf_putc(b, '('); js(c, b, n->a); lynbuf_puts(b, *n->op == '=' ? "===" : "!=="); js(c, b, n->b); lynbuf_putc(b, ')'); }
                else { lynbuf_puts(b, *n->op == '=' ? "$c.is_eq(" : "!$c.is_eq("); js(c, b, n->a); lynbuf_putc(b, ','); js(c, b, n->b); lynbuf_putc(b, ')'); }
                return;
            }
            for (int i = 0; OP[i][0]; i++) if (strcmp(OP[i][0], n->op) == 0) { lynbuf_appendf(b, "$c.%s(", OP[i][1]); js(c, b, n->a); lynbuf_putc(b, ','); js(c, b, n->b); lynbuf_putc(b, ')'); return; }
            cerr(c, n->a->e, "%s can't be used in the browser", n->op);
            return;
        }
        case N_IF: js_if(c, b, n, false); return;
        case N_MATCH: js_match(c, b, n, false); return;
        case N_LAMBDA: js_lambda(c, b, n, false); return;
        case N_BLOCK:
            if (n->n == 1 && n->v[0]->k == S_EXPR) { js(c, b, n->v[0]->a); return; }
            if (n->n == 0) { lynbuf_puts(b, "null"); return; }
            { bool outer = c->awaits; c->awaits = false;
              LynBuf in; lynbuf_init(&in);
              js_block(c, &in, n, true);
              lynbuf_puts(b, c->awaits ? "(await (async function(){" : "(function(){");
              lynbuf_puts(b, in.data ? in.data : "");
              lynbuf_puts(b, c->awaits ? "})())" : "})()");
              lynbuf_free(&in);
              c->awaits = c->awaits || outer; }
            return;
        case N_JSX: case N_FRAG: cerr(c, n->s, "Markup can't stand here: this part changes in the browser. Put it between tags"); return;
        case N_NONE: cerr(c, n->s, "... is a place for code that isn't there yet"); return;
        default: cerr(c, n->s, "This can't run in the browser"); return;
    }
}

/* Conditions of handlers may be any value; is it something? */
static void js_cond(Cx *c, LynBuf *b, const Nd *n) { lynbuf_puts(b, "$c.yes("); js(c, b, n); lynbuf_putc(b, ')'); }

static void js_statement(Cx *c, LynBuf *b, const Nd *n, bool value);

/* Does it end with return, crash, break or continue? */
static bool leaves(const Nd *n) {
    if (n->k == S_EXPR) return leaves(n->a);
    if (n->k == N_BLOCK) return n->n && leaves(n->v[n->n - 1]);
    if (n->k == N_IF) return n->c && leaves(n->b) && leaves(n->c);
    return n->k == S_RETURN || n->k == S_CRASH || n->k == S_BREAK || n->k == S_CONTINUE;
}

/* The statements of a { }; value: the last one is the result */
static void js_block(Cx *c, LynBuf *b, const Nd *n, bool value) {
    Sym *keep = c->top;
    Guard *guard = c->guard;
    for (int i = 0; i < n->n && !c->bad; i++) {
        js_statement(c, b, n->v[i], value && i == n->n - 1);
        const Nd *x = n->v[i]->k == S_EXPR && n->v[i]->a->k == N_IF ? n->v[i]->a : NULL; /* if !admin { return {} }: the rest is for admins */
        if (x && !c->bad && (leaves(x->b) || (x->c && leaves(x->c)))) push_guard(c, (Guard *)lyn_mem(c->mem, sizeof(Guard)), x->a, !leaves(x->b));
    }
    c->top = keep;
    c->guard = guard;
}

static void js_statement(Cx *c, LynBuf *b, const Nd *n, bool value) {
    switch (n->k) {
        case S_TYPE: return;
        case S_DEF: {
            const Nd *to = n->a;
            if (to->k == N_MEMBER) { /* document.title = "..." */
                if (!c->in_handler) { cerr(c, n->s, "This can't be set here"); return; }
                js(c, b, to->a);
                lynbuf_appendf(b, ".%s=", to->str);
                js(c, b, n->b);
                lynbuf_putc(b, ';');
                return;
            }
            if (to->k == N_ID && strcmp(to->str, "_") == 0) { js(c, b, n->b); lynbuf_putc(b, ';'); return; }
            Sym *s = to->k == N_ID ? look_set(c, to->str) : NULL;
            if (to->k == N_ID && *to->str == '$' && !n->var) {
                if (!s) { cerr(c, n->s, "There is no state variable %s. Make it above: %s = State.use!(\"%s\", ...)", to->str + 1, to->str + 1, to->str + 1); return; }
                if (s->k == K_WORKED) { cerr(c, n->s, "%s is worked out of state, so it changes with it. Set the state instead", s->name); return; }
                if (s->k != K_STATE && s->k != K_JS) { cerr(c, n->s, "%s isn't state: the page wouldn't change. Make it with State.use!(\"%s\", ...)", s->name, s->name); return; }
                if (s->k == K_STATE && !c->in_handler) { cerr(c, n->s, "State is set in handlers, not while the page is drawn"); return; }
                LynBuf v; lynbuf_init(&v);
                js(c, &v, n->b);
                if (s->k == K_STATE) lynbuf_appendf(b, "$s.%s=", s->js); else lynbuf_appendf(b, "%s=", s->js);
                lynbuf_puts(b, v.data ? v.data : "null");
                lynbuf_putc(b, ';');
                lynbuf_free(&v);
                if (s->k == K_JS) s->def = NULL; /* it isn't what it was */
                return;
            }
            if (s && s->k == K_STATE && c->in_handler) { cerr(c, n->s, "%s is state. To set it write $%s = ...", to->str, to->str); return; }
            LynBuf v; lynbuf_init(&v);
            js(c, &v, n->b);
            Sym *old = c->top;
            bind_pattern(c, to, K_JS, 0);
            if (to->k == N_ID && c->top != old && !n->var && *to->str != '$') c->top->def = n->b; /* asked by may_be */
            lynbuf_puts(b, "var ");
            js_pattern(c, b, to);
            lynbuf_putc(b, '=');
            lynbuf_puts(b, v.data ? v.data : "null");
            lynbuf_putc(b, ';');
            lynbuf_free(&v);
            return;
        }
        case S_EXPR:
            if (n->a->k == N_IF) {
                lynbuf_puts(b, "if("); js_cond(c, b, n->a->a); lynbuf_puts(b, "){");
                Guard g;
                push_guard(c, &g, n->a->a, true);
                js_block(c, b, n->a->b, value);
                c->guard = g.up;
                lynbuf_putc(b, '}');
                if (n->a->c) {
                    push_guard(c, &g, n->a->a, false);
                    lynbuf_puts(b, "else{");
                    if (n->a->c->k == N_BLOCK) js_block(c, b, n->a->c, value);
                    else { Nd *x = lyn_nd(c->mem, S_EXPR, n->a->c->s, n->a->c->e); x->a = n->a->c; js_statement(c, b, x, value); }
                    c->guard = g.up;
                    lynbuf_putc(b, '}');
                }
                return;
            }
            if (n->a->k == N_BLOCK) { lynbuf_putc(b, '{'); js_block(c, b, n->a, value); lynbuf_putc(b, '}'); return; }
            if (n->a->k == N_REC && n->a->n == 0) return;
            if (value) lynbuf_puts(b, "return ");
            js(c, b, n->a);
            lynbuf_putc(b, ';');
            return;
        case S_RETURN: lynbuf_puts(b, "return "); if (n->a) js(c, b, n->a); lynbuf_putc(b, ';'); return;
        case S_CRASH: lynbuf_puts(b, "throw new Error("); if (n->a) js(c, b, n->a); lynbuf_puts(b, ");"); return;
        case S_BREAK: lynbuf_puts(b, "break;"); return;
        case S_CONTINUE: lynbuf_puts(b, "continue;"); return;
        case S_EXPECT: return;
        case S_WHILE: {
            Guard g;
            lynbuf_puts(b, "while("); js_cond(c, b, n->a); lynbuf_puts(b, "){");
            push_guard(c, &g, n->a, true);
            js_block(c, b, n->c, false);
            c->guard = g.up;
            lynbuf_putc(b, '}');
            return;
        }
        case S_FOR: {
            LynBuf l; lynbuf_init(&l);
            js(c, &l, n->b);
            Sym *keep = c->top;
            bind_pattern(c, n->a, K_JS, 0);
            lynbuf_puts(b, "for(let ");
            js_pattern(c, b, n->a);
            lynbuf_appendf(b, " of $c.items(%s)){", l.data ? l.data : "[]");
            js_block(c, b, n->c, false);
            lynbuf_putc(b, '}');
            c->top = keep;
            lynbuf_free(&l);
            return;
        }
        default: cerr(c, n->s, "This can't stand in browser code"); return;
    }
}

/* match in the browser: texts, numbers, True, False, a name or _ */
static void js_match(Cx *c, LynBuf *b, const Nd *n, bool show) {
    Uses u = uses_of(c, n->a);
    if (!u.js) { /* the server knows which one it is: it sends the number of the arm */
        LynBuf q; lynbuf_init(&q);
        const char *of = roc_text(c, n->a);
        lynbuf_appendf(&q, "match %s { ", of);
        for (int i = 0; i < n->n; i++) lynbuf_appendf(&q, "%s%s => %d\n", i ? "" : "", cut(c, n->v[i]->s, n->v[i]->c ? n->v[i]->c->e : n->v[i]->a->e), i);
        lynbuf_puts(&q, "}");
        const char *which = capture(c, mem_of(c, &q), u.level);
        lynbuf_putc(b, '(');
        int level = u.level;
        for (int i = 0; i < n->n; i++) {
            const Nd *a = n->v[i];
            const char *pat = cut(c, a->s, a->c ? a->c->e : a->a->e);
            bool all = a->n == 1 && !a->c && a->v[0]->k == N_ID;
            Guard g = {.up = c->guard, .level = level, .pre = lyn_mem_fmt(c->mem, "(match %s { %s => ", of, pat), .post = all ? "\n })" : "\n _ => Lx.none })"};
            Sym *keep = c->top;
            for (int j = 0; j < a->n; j++) bind_pattern(c, a->v[j], K_STATIC, level);
            c->guard = &g;
            lynbuf_appendf(b, "%s===%d?", which, i);
            if (show) js_show(c, b, a->b); else js(c, b, a->b);
            lynbuf_putc(b, ':');
            c->guard = g.up;
            c->top = keep;
        }
        lynbuf_puts(b, "null)");
        return;
    }
    const char *v = js_name(c, "m");
    lynbuf_appendf(b, "(function(%s){return ", v);
    LynBuf of; lynbuf_init(&of);
    js(c, &of, n->a);
    bool open = true;
    for (int i = 0; i < n->n && open; i++) {
        const Nd *a = n->v[i];
        Sym *keep = c->top;
        if (a->c) { cerr(c, a->c->s, "A condition behind a pattern can't run in the browser. Use if"); break; }
        if (a->n == 1 && a->v[0]->k == N_ID) { if (strcmp(a->v[0]->str, "_") != 0) bind(c, a->v[0]->str, K_JS, 0, v, NULL); open = false; }
        else {
            lynbuf_putc(b, '(');
            for (int j = 0; j < a->n; j++) {
                if (!is_literal(a->v[j])) { cerr(c, a->v[j]->s, "In the browser a pattern is a text, a number, True, False, a name or _"); break; }
                lynbuf_appendf(b, "%s%s===", j ? "||" : "", v);
                js(c, b, a->v[j]);
            }
            lynbuf_puts(b, ")?");
        }
        if (show) js_show(c, b, a->b); else js(c, b, a->b);
        if (open) lynbuf_putc(b, ':');
        c->top = keep;
    }
    if (open) lynbuf_puts(b, "null");
    lynbuf_appendf(b, "})(%s)", of.data ? of.data : "null");
    lynbuf_free(&of);
}

/* ================= Browser code: markup ================= */

/* A loop over a list of the server that the browser draws: one row of values for every round */
static void js_rows(Cx *c, LynBuf *b, const Nd *n) {
    const Nd *f = n->v[0];
    Uses u = uses_of(c, n->a->a);
    int level = 1;
    for (Sink *s = c->sink; s; s = s->up) level += s->up != NULL;
    Sink s = {.up = c->sink, .level = level, .row = js_name(c, "r")};
    lynbuf_init(&s.cells);
    Sym *keep = c->top;
    Guard *guard = c->guard;
    for (int i = 0; i < f->n; i++) bind_pattern(c, f->v[i], K_STATIC, level);
    LynBuf body; lynbuf_init(&body);
    const char *before = "";
    const Nd *x = f->b;
    LynBuf defs; lynbuf_init(&defs);
    c->sink = &s;
    Guard *around = c->around;
    if (!s.up->up) c->around = guard;
    c->guard = NULL; /* a condition around the loop is around the whole list */
    if (x->k == N_BLOCK) {
        for (int i = 0; i + 1 < x->n; i++) {
            const Nd *st = x->v[i];
            if (st->k == S_DEF && st->a->k == N_ID && is_live(c, st->b)) { bind(c, st->a->str, K_MARKUP, level, NULL, st->b); continue; }
            if (is_live(c, st)) { cerr(c, st->s, "This changes in the browser and stands in a loop. Only a definition can: name = ..."); break; }
            lynbuf_puts(&defs, roc_text(c, st));
            lynbuf_putc(&defs, '\n');
            if (st->k == S_DEF) bind_pattern(c, st->a, K_STATIC, level);
        }
        before = mem_of(c, &defs);
        x = x->n && x->v[x->n - 1]->k == S_EXPR ? x->v[x->n - 1]->a : x;
    } else lynbuf_free(&defs);
    if (!c->bad) js_show(c, &body, x);
    c->sink = s.up;
    c->guard = guard;
    c->around = around;
    c->top = keep;
    const char *rows = lyn_mem_fmt(c->mem, "%s.%s(%s{\n%sLx.row([%s]) })", roc_text(c, n->a->a), n->a->str, cut(c, f->s, f->b->s), before, s.cells.data ? s.cells.data : "");
    lynbuf_appendf(b, "$c.map(%s,(function(%s){return ", capture(c, rows, u.level), s.row);
    lynbuf_puts(b, body.data ? body.data : "null");
    lynbuf_puts(b, "}))");
    lynbuf_free(&body);
    lynbuf_free(&s.cells);
}

/* Something between tags, as what __pe.h takes */
static void js_show(Cx *c, LynBuf *b, const Nd *n) {
    if (c->bad) return;
    if (n->k == N_ID) {
        Sym *s = look(c, n->str);
        if (s && s->k == K_MARKUP) {
            Sym *keep = c->top;
            c->top = s->up;
            if (is_shape(c, s->def)) js_show(c, b, s->def); else { lynbuf_puts(b, "$c.x("); js(c, b, s->def); lynbuf_putc(b, ')'); }
            c->top = keep;
            return;
        }
    }
    if (n->k == N_JSX || n->k == N_FRAG) { js_node(c, b, n); return; }
    if (n->k == N_IF && (is_shape(c, n) || is_js(c, n->a))) { js_if(c, b, n, true); return; }
    if (n->k == N_MATCH && (is_shape(c, n) || is_js(c, n->a))) { js_match(c, b, n, true); return; }
    if (n->k == N_BLOCK) {
        if (n->n == 1 && n->v[0]->k == S_EXPR) { js_show(c, b, n->v[0]->a); return; }
        if (!n->n) { lynbuf_puts(b, "null"); return; }
        if (is_shape(c, n)) { /* definitions in front of markup */
            Sym *keep = c->top;
            Guard g = {.up = c->guard};
            LynBuf defs, vars; lynbuf_init(&defs); lynbuf_init(&vars);
            for (int i = 0; i + 1 < n->n && !c->bad; i++) {
                const Nd *st = n->v[i];
                if (st->k == S_TYPE) continue;
                Uses u = uses_of(c, st);
                if (st->k == S_DEF && st->a->k == N_ID && (u.js || u.events)) {
                    if (is_shape(c, st->b)) { bind(c, st->a->str, K_MARKUP, 0, NULL, st->b); continue; }
                    LynBuf v; lynbuf_init(&v);
                    js(c, &v, st->b);
                    bind(c, st->a->str, K_JS, 0, js_name(c, st->a->str), NULL);
                    lynbuf_appendf(&vars, "var %s=%s;", c->top->js, v.data ? v.data : "null");
                    lynbuf_free(&v);
                    continue;
                }
                if (u.js || u.events) { cerr(c, st->s, "This changes in the browser. In front of markup only a definition can: name = ..."); break; }
                if (u.level > g.level) g.level = u.level;
                lynbuf_puts(&defs, roc_text(c, st));
                lynbuf_putc(&defs, '\n');
                if (st->k == S_DEF) bind_pattern(c, st->a, K_STATIC, g.level);
            }
            if (defs.len) { g.pre = lyn_mem_fmt(c->mem, "({\n%s", defs.data); g.post = "\n})"; c->guard = &g; }
            if (vars.len) lynbuf_appendf(b, "(function(){%sreturn ", vars.data);
            js_show(c, b, n->v[n->n - 1]->a);
            if (vars.len) lynbuf_puts(b, "})()");
            c->guard = g.up;
            c->top = keep;
            lynbuf_free(&defs); lynbuf_free(&vars);
            return;
        }
    }
    if (is_loop(n)) {
        if (!is_js(c, n->a->a)) { js_rows(c, b, n); return; }
        lynbuf_appendf(b, "$c.%s(", n->a->str);
        js(c, b, n->a->a);
        lynbuf_putc(b, ',');
        js_lambda(c, b, n->v[0], true);
        lynbuf_putc(b, ')');
        return;
    }
    if (n->k == N_STR) { js_quote(b, n->str); return; }
    lynbuf_puts(b, "$c.x(");
    js(c, b, n);
    lynbuf_putc(b, ')');
}

static const char *component_call(Cx *c, const Nd *n);

static void js_attr_name(LynBuf *b, const char *name, bool *first) { if (!*first) lynbuf_putc(b, ','); *first = false; js_quote(b, name); lynbuf_putc(b, ':'); }

static void js_children(Cx *c, LynBuf *b, const Nd *n) {
    for (int i = 0; i < n->n; i++) {
        lynbuf_putc(b, ',');
        const Nd *k = n->v[i];
        if (k->k == N_TEXT) js_quote(b, k->str);
        else if (k->k == N_HOLE) js_show(c, b, k->a);
        else js_node(c, b, k);
    }
}

static void js_node(Cx *c, LynBuf *b, const Nd *n) {
    if (n->k == N_FRAG) {
        lynbuf_puts(b, "__pe.frag(null");
        js_children(c, b, n);
        lynbuf_putc(b, ')');
        return;
    }
    if (isupper((unsigned char)*n->str)) {
        if (is_live(c, n)) {
            Uses u = uses_of(c, n);
            cerr(c, u.js ? u.at : n->s, "<%s> is drawn by the server, and this part of the page by the browser: nothing in it can change here. Share the value: State.context!(\"name\", \"key\", ...) in both", n->str);
            return;
        }
        Uses u = uses_of(c, n);
        lynbuf_puts(b, "$c.part(");
        lynbuf_puts(b, capture(c, lyn_mem_fmt(c->mem, "Lx.html([%s])", component_call(c, n)), u.level));
        lynbuf_putc(b, ')');
        return;
    }
    if (strcmp(n->str, "script") == 0) { cerr(c, n->s, "A <script> can't come and go in the browser. Put it into the layout"); return; }
    lynbuf_puts(b, "__pe.h(");
    js_quote(b, n->str);
    lynbuf_putc(b, ',');
    bool first = true;
    LynBuf a; lynbuf_init(&a);
    for (int i = 0; i < n->nattr; i++) {
        const Nd *x = n->attr[i];
        js_attr_name(&a, x->str, &first);
        if (is_event(x)) js_handler(c, &a, x);
        else if (!x->a) lynbuf_puts(&a, "true");
        else if (x->a->k == N_STR) { char *s = lyn_safe_attr_url(x->str, x->a->str); js_quote(&a, s ? s : x->a->str); free(s); }
        else { lynbuf_puts(&a, "$c.a("); js(c, &a, x->a); lynbuf_putc(&a, ')'); }
    }
    if (first) lynbuf_puts(b, "null"); else { lynbuf_putc(b, '{'); lynbuf_puts(b, a.data); lynbuf_putc(b, '}'); }
    lynbuf_free(&a);
    js_children(c, b, n);
    lynbuf_putc(b, ')');
}

/* function($s,$p,e){...} */
static void js_handler(Cx *c, LynBuf *b, const Nd *a) {
    const Nd *f = a->a;
    while (f && f->k == N_BLOCK && f->n == 1 && f->v[0]->k == S_EXPR) f = f->v[0]->a;
    Sym *named = f && f->k == N_ID ? look(c, f->str) : NULL;
    if (named && named->def && named->def->k == N_LAMBDA && named->def->n < 2) { /* onClick={go} */
        need_action(c, named, f->s);
        if (c->bad) return;
        bring(c, named);
        lynbuf_appendf(b, "function($s,$p,e){return %s($s,$p)(%s)}", named->js, named->def->n ? "e" : "");
        return;
    }
    if (!f || f->k != N_LAMBDA || f->n > 1) { cerr(c, a->s, "%s takes a function: %s={|| ...} or %s={|e| ...}", a->str, a->str, a->str); return; }
    bool h = c->in_handler, aw = c->awaits, ud = c->uses_d;
    c->in_handler = true; c->awaits = false; c->uses_d = false;
    Sym *keep = c->top;
    for (int i = 0; i < f->n; i++) bind_pattern(c, f->v[i], K_JS, 0);
    LynBuf in, head; lynbuf_init(&in); lynbuf_init(&head);
    if (f->b->k == N_BLOCK) js_block(c, &in, f->b, false);
    else { Nd *x = lyn_nd(c->mem, S_EXPR, f->b->s, f->b->e); x->a = f->b; js_statement(c, &in, x, false); }
    lynbuf_puts(&head, c->awaits ? "async function($s,$p" : "function($s,$p");
    if (f->n) { lynbuf_putc(&head, ','); js_pattern(c, &head, f->v[0]); }
    lynbuf_puts(b, head.data);
    lynbuf_puts(b, "){");
    if (in.data) put_late(b, in.data);
    lynbuf_putc(b, '}');
    lynbuf_free(&in); lynbuf_free(&head);
    c->top = keep;
    c->in_handler = h; c->awaits = aw; c->uses_d = ud;
}

/* ================= The parts of a page that change ================= */

/* One function of the browser code; what it captures goes in front of the part in *p */
static void place_fn(Cx *c, LynBuf *to, Parts *p, const Nd *n, int kind) { /* 0 text, 1 attribute, 2 block, 3 event */
    LynBuf caps, code; lynbuf_init(&caps); lynbuf_init(&code);
    LynBuf *old = c->caps;
    bool ud = c->uses_d;
    c->caps = &caps;
    c->uses_d = false;
    if (kind == 3) js_handler(c, &code, n);
    else if (kind == 2) js_show(c, &code, n);
    else { lynbuf_puts(&code, kind ? "$c.a(" : "$c.x("); js(c, &code, n); lynbuf_putc(&code, ')'); }
    if (kind == 3) lynbuf_puts(to, code.data ? code.data : "null");
    else {
        lynbuf_puts(to, c->uses_d ? "function($s,$p){var $d=D($s,$p);return " : "function($s,$p){return ");
        lynbuf_puts(to, code.data ? code.data : "null");
        lynbuf_putc(to, '}');
    }
    if (caps.len) parts_code(p, caps.data);
    lynbuf_puts(&p->lit, "\1M\2");
    c->marks = true;
    c->caps = old;
    c->uses_d = ud;
    lynbuf_free(&caps); lynbuf_free(&code);
}

static void sep(LynBuf *b) { if (b->len) lynbuf_puts(b, ",\n"); }

static void draw_text_place(Cx *c, Parts *p, const Nd *n) {
    int id = ++c->places;
    sep(&c->texts);
    lynbuf_appendf(&c->texts, "\"%d\":", id);
    place_fn(c, &c->texts, p, n, 0);
    lynbuf_appendf(&p->lit, "<!--pe:t:%d-->", id);
    parts_codef(p, "Lx.show(%s)", roc_text(c, n));
    lynbuf_puts(&p->lit, "<!--/pe:t-->");
}
static void draw_block_place(Cx *c, Parts *p, const Nd *n) {
    int id = ++c->places;
    c->need_blocks = 1;
    sep(&c->blocks);
    lynbuf_appendf(&c->blocks, "\"%d\":", id);
    place_fn(c, &c->blocks, p, n, 2);
    lynbuf_appendf(&p->lit, "<!--pe:b:%d-->", id);
    draw(c, p, n, INNER, false);
    lynbuf_appendf(&p->lit, "<!--/pe:b:%d-->", id);
}

/* ================= Markup in Roc ================= */

static bool only_text(const Nd *n) { for (int i = 0; i < n->n; i++) if (n->v[i]->k != N_TEXT) return false; return true; }

/* "Lx.comp(...)": the server puts the component there */
static const char *component_call(Cx *c, const Nd *n) {
    LynDecl *d = lyn_find_component(c->m, n->str, n->s + 1);
    LynBuf b; lynbuf_init(&b);
    lynbuf_puts(&b, "Lx.comp(");
    roc_quote(&b, d ? d->qname : n->str, strlen(d ? d->qname : n->str));
    lynbuf_puts(&b, ", [");
    int k = 0;
    for (int i = 0; i < n->nattr; i++) {
        const Nd *a = n->attr[i];
        if (strcmp(a->str, "key") == 0) continue;
        if (is_event(a)) { cerr(c, a->s, "%s belongs on a tag of HTML. A component handles its own events", a->str); break; }
        if (strcmp(a->str, "children") == 0) { cerr(c, a->s, "What stands between <%s> and </%s> is children", n->str, n->str); break; }
        if (a->a && is_js(c, a->a)) {
            Uses u = uses_of(c, a->a);
            cerr(c, u.at, "%s changes in the browser, and <%s> gets its properties on the server. Share it: State.context!(\"%s\", \"key\", ...) in both", u.who, n->str, u.who);
            break;
        }
        if (k++) lynbuf_puts(&b, ", ");
        lynbuf_putc(&b, '(');
        roc_quote(&b, a->str, strlen(a->str));
        lynbuf_puts(&b, ", ");
        if (!a->a) lynbuf_puts(&b, "Lyn.bool(True)");
        else if (a->a->k == N_STR) { lynbuf_puts(&b, "Lyn.str("); roc_quote(&b, a->a->str, strlen(a->a->str)); lynbuf_putc(&b, ')'); }
        else lynbuf_appendf(&b, "Val.from(%s)", is_shape(c, a->a) ? roc_html(c, a->a, false) : roc_text(c, a->a));
        lynbuf_putc(&b, ')');
    }
    lynbuf_puts(&b, "], ");
    Parts p; parts_init(&p);
    for (int i = 0; i < n->n; i++) draw(c, &p, n->v[i], PLACES, false);
    lynbuf_puts(&b, parts_end(c, &p));
    lynbuf_putc(&b, ')');
    return mem_of(c, &b);
}

static void draw_element(Cx *c, Parts *p, const Nd *n, Mode mode, bool root) {
    if (isupper((unsigned char)*n->str)) {
        const char *call = component_call(c, n);
        if (mode == INNER) parts_codef(p, "Lx.part([%s])", call); else parts_code(p, call);
        return;
    }
    bool raw = strcmp(n->str, "script") == 0 || strcmp(n->str, "style") == 0;
    lynbuf_appendf(&p->lit, "<%s", n->str);
    if (root) { lynbuf_puts(&p->lit, "\1R\2"); c->root = true; }
    int el = 0;
    const Nd *area = NULL, *choice = NULL;
    for (int i = 0; i < n->nattr; i++) {
        const Nd *a = n->attr[i];
        p->line = lyn_src_line(c->src, a->s);
        if (strcmp(a->str, "key") == 0) continue;
        bool ev = is_event(a), live = !ev && a->a && is_js(c, a->a);
        if (mode == PLACES && (ev || live)) {
            if (!el) { el = ++c->els; lynbuf_appendf(&p->lit, " data-pe-e=\"%d\"", el); }
            if (ev) {
                char type[64];
                snprintf(type, sizeof(type), "%s", a->str + 2);
                for (char *q = type; *q; q++) *q = (char)tolower((unsigned char)*q);
                if (strcmp(type, "doubleclick") == 0) strcpy(type, "dblclick");
                sep(&c->events);
                lynbuf_appendf(&c->events, "{el:%d,event:", el);
                js_quote(&c->events, type);
                lynbuf_puts(&c->events, ",fn:");
                place_fn(c, &c->events, p, a, 3);
                lynbuf_putc(&c->events, '}');
            } else {
                sep(&c->attrs);
                lynbuf_appendf(&c->attrs, "{el:%d,attr:", el);
                js_quote(&c->attrs, a->str);
                lynbuf_puts(&c->attrs, ",fn:");
                place_fn(c, &c->attrs, p, a->a, 1);
                lynbuf_putc(&c->attrs, '}');
            }
        }
        if (ev) continue;
        if (strcmp(a->str, "value") == 0 && a->a && strcmp(n->str, "textarea") == 0) { area = a->a; continue; }
        if (strcmp(a->str, "value") == 0 && a->a && strcmp(n->str, "select") == 0) { choice = a->a; continue; }
        if (!a->a || a->a->k == N_STR) { LynVal *v = a->a ? lyn_str(a->a->str) : lyn_bool(true); lyn_draw_attr(&p->lit, a->str, v); lyn_free(v); }
        else { parts_flush(p); LynBuf q; lynbuf_init(&q); roc_quote(&q, a->str, strlen(a->str)); parts_codef(p, "Lx.attr(%s, %s)", q.data, roc_text(c, a->a)); lynbuf_free(&q); }
    }
    if (lyn_is_void_element(n->str)) { lynbuf_puts(&p->lit, " />"); return; }
    lynbuf_putc(&p->lit, '>');
    if (raw) {
        if (!only_text(n)) { cerr(c, n->s, "No value can go into a <%s>: it would run as code. Use data-... attributes%s", n->str, *n->str == 's' && n->str[1] == 't' ? " or style={...}" : ""); return; }
        for (int i = 0; i < n->n; i++) lynbuf_puts(&p->lit, n->v[i]->str);
    } else if (area) {
        if (n->n) cerr(c, n->s, "This <textarea> has a value and something in it");
        parts_codef(p, "Lx.area(%s)", roc_text(c, area));
    } else if (choice) {
        Parts in; parts_init(&in);
        for (int i = 0; i < n->n; i++) draw(c, &in, n->v[i], mode, false);
        const char *kids = parts_end(c, &in);
        LynBuf q; lynbuf_init(&q);
        lynbuf_puts(&q, "Lx.select(");
        lynbuf_puts(&q, roc_text(c, choice));
        lynbuf_puts(&q, ", ");
        lynbuf_puts(&q, kids);
        lynbuf_putc(&q, ')');
        parts_code(p, q.data);
        lynbuf_free(&q);
    } else {
        if (n->n && n->v[0]->k == N_HOLE && (strcmp(n->str, "textarea") == 0 || strcmp(n->str, "pre") == 0)) lynbuf_putc(&p->lit, '\n'); /* the parser drops one, and it may be the first of the value */
        for (int i = 0; i < n->n; i++) draw(c, p, n->v[i], mode, false);
    }
    lynbuf_appendf(&p->lit, "</%s>", n->str);
}

/* A loop in Roc; what is in it is drawn inside or has nothing that changes */
static void draw_loop(Cx *c, Parts *p, const Nd *n, Mode mode) {
    const Nd *f = n->v[0];
    Sym *keep = c->top;
    for (int i = 0; i < f->n; i++) bind_pattern(c, f->v[i], K_STATIC, 0);
    const char *body = roc_str(c, f->b, mode);
    c->top = keep;
    LynBuf q; lynbuf_init(&q);
    lynbuf_puts(&q, "Str.join_with((");
    lynbuf_puts(&q, roc_text(c, n->a->a));
    lynbuf_appendf(&q, ").%s(%s", n->a->str, cut(c, f->s, f->b->s));
    lynbuf_puts(&q, body);
    lynbuf_puts(&q, "), \"\")");
    parts_code(p, q.data);
    lynbuf_free(&q);
}

static void draw(Cx *c, Parts *p, const Nd *n, Mode mode, bool root) {
    if (c->bad || !n) return;
    if (n->k != N_TEXT) p->line = lyn_src_line(c->src, n->s);
    if (n->k == N_HOLE) { draw(c, p, n->a, mode, false); return; }
    if (n->k == N_TEXT) { lyn_html_escape_into(n->str, strlen(n->str), &p->lit); return; }
    if (n->k == N_JSX) { draw_element(c, p, n, mode, root); return; }
    if (n->k == N_FRAG) { for (int i = 0; i < n->n; i++) draw(c, p, n->v[i], mode, false); return; }
    if (n->k == N_STR) { lyn_html_escape_into(n->str, strlen(n->str), &p->lit); return; }
    if (n->k == N_ID) {
        Sym *s = look(c, n->str);
        if (s && s->k == K_MARKUP && (s->dropped || mode == INNER)) {
            Sym *keep = c->top;
            c->top = s->up;
            draw(c, p, s->def, mode, root);
            c->top = keep;
            return;
        }
        if (s && s->k == K_MARKUP) { parts_codef(p, "Lx.show(%s)", n->str); return; } /* its parts are in it already */
    }
    if (mode == PLACES) {
        bool shape = is_shape(c, n);
        if (is_loop(n)) { if (is_live(c, n)) { draw_block_place(c, p, n); return; } }
        else if (n->k == N_IF || n->k == N_MATCH) { if (is_js(c, n->a)) { if (shape) draw_block_place(c, p, n); else draw_text_place(c, p, n); return; } }
        else if (n->k == N_BLOCK && shape) { for (int i = 0; i + 1 < n->n; i++) if (is_live(c, n->v[i])) { draw_block_place(c, p, n); return; } }
        else if (!shape && is_js(c, n)) { if (!has_markup(n)) { draw_text_place(c, p, n); return; } }
    }
    if (n->k == N_IF) {
        LynBuf q; lynbuf_init(&q);
        lynbuf_puts(&q, "(if ");
        lynbuf_puts(&q, roc_text(c, n->a));
        lynbuf_puts(&q, " { ");
        lynbuf_puts(&q, roc_str(c, n->b, mode));
        lynbuf_puts(&q, " } else { ");
        lynbuf_puts(&q, n->c ? roc_str(c, n->c, mode) : "\"\"");
        lynbuf_puts(&q, " })");
        parts_code(p, q.data);
        lynbuf_free(&q);
        return;
    }
    if (n->k == N_MATCH) {
        LynBuf q; lynbuf_init(&q);
        lynbuf_puts(&q, "(match ");
        lynbuf_puts(&q, roc_text(c, n->a));
        lynbuf_puts(&q, " {\n");
        for (int i = 0; i < n->n; i++) {
            const Nd *a = n->v[i];
            Sym *keep = c->top;
            for (int j = 0; j < a->n; j++) bind_pattern(c, a->v[j], K_STATIC, 0);
            lynbuf_appendf(&q, "%s => ", cut(c, a->s, a->c ? a->c->e : a->a->e));
            lynbuf_puts(&q, roc_str(c, a->b, mode));
            lynbuf_putc(&q, '\n');
            c->top = keep;
        }
        lynbuf_puts(&q, "})");
        parts_code(p, q.data);
        lynbuf_free(&q);
        return;
    }
    if (n->k == N_BLOCK) {
        if (n->n == 1 && n->v[0]->k == S_EXPR) { draw(c, p, n->v[0]->a, mode, false); return; }
        if (!n->n) return;
        Sym *keep = c->top;
        LynBuf q; lynbuf_init(&q);
        lynbuf_puts(&q, "({\n");
        for (int i = 0; i < n->n; i++) {
            const Nd *st = n->v[i];
            if (i == n->n - 1 && st->k == S_EXPR) { lynbuf_puts(&q, roc_str(c, st->a, mode)); break; }
            if (st->k == S_DEF && st->a->k == N_ID && is_live(c, st->b) && is_shape(c, st->b)) { bind(c, st->a->str, K_MARKUP, 0, NULL, st->b)->dropped = true; continue; }
            lynbuf_puts(&q, roc_text(c, st));
            lynbuf_putc(&q, '\n');
            if (st->k == S_DEF) bind_pattern(c, st->a, K_STATIC, 0);
        }
        lynbuf_puts(&q, "\n})");
        parts_code(p, q.data);
        lynbuf_free(&q);
        c->top = keep;
        return;
    }
    if (is_loop(n)) { draw_loop(c, p, n, mode); return; }
    parts_codef(p, mode == INNER ? "Lx.show_in(%s)" : "Lx.show(%s)", roc_text(c, n));
}

/* ================= The component ================= */

/* State.use!("name", first) and the like; 0: something else */
static int state_kind(const Nd *n) {
    if (!n || n->k != N_CALL || n->a->k != N_MEMBER || n->a->a->k != N_TAG || strcmp(n->a->a->str, "State") != 0) return 0;
    return strcmp(n->a->str, "use!") == 0 ? 1 : strcmp(n->a->str, "context!") == 0 ? 2 : strcmp(n->a->str, "live!") == 0 ? 3 : 4;
}
static const Nd *stray_state(const Nd *n) {
    if (!n) return NULL;
    if (state_kind(n)) return n;
    const Nd *x;
    if ((x = stray_state(n->a)) || (x = stray_state(n->b)) || (x = stray_state(n->c))) return x;
    for (int i = 0; i < n->n; i++) if ((x = stray_state(n->v[i]))) return x;
    for (int i = 0; i < n->nattr; i++) if ((x = stray_state(n->attr[i]))) return x;
    return NULL;
}
/* does it set state? $count = ... with a state variable count */
static bool sets_state(Cx *c, const Nd *n) {
    if (!n) return false;
    if (n->k == S_DEF && n->a->k == N_ID && *n->a->str == '$' && !n->var) { Sym *s = look_set(c, n->a->str); if (s && s->k == K_STATE) return true; }
    if (n->k == N_CALL && n->a->k == N_ID) { Sym *s = look(c, n->a->str); if (s && s->k == K_ACTION) return true; }
    if (sets_state(c, n->a) || sets_state(c, n->b) || sets_state(c, n->c)) return true;
    for (int i = 0; i < n->n; i++) if (sets_state(c, n->v[i])) return true;
    return false;
}
static bool has_return(const Nd *n) {
    if (!n || n->k == N_LAMBDA) return false;
    if (n->k == S_RETURN) return true;
    if (has_return(n->a) || has_return(n->b) || has_return(n->c)) return true;
    for (int i = 0; i < n->n; i++) if (has_return(n->v[i])) return true;
    return false;
}

static bool state_def(Cx *c, const Nd *st, int kind) {
    const Nd *call = st->b;
    static const int WANT[] = {0, 2, 3, 4};
    if (kind == 4) { cerr(c, call->s, "State has use!, context! and live!"); return false; }
    if (st->a->k != N_ID || st->var || *st->a->str == '$') { cerr(c, st->s, "State has a plain name: count = State.use!(\"count\", 0). Handlers set it with $count = ..."); return false; }
    if (call->n != WANT[kind]) { cerr(c, call->s, kind == 1 ? "State.use! takes the name and the first value: State.use!(\"%s\", 0)" : kind == 2 ? "State.context! takes the name, the key and the first value: State.context!(\"%s\", \"key\", 0)" : "State.live! takes the name, the channel, the first value and the server function that gives it again: State.live!(\"%s\", \"channel\", rows, \"load!\")", st->a->str); return false; }
    if (call->v[0]->k != N_STR || strcmp(call->v[0]->str, st->a->str) != 0) { cerr(c, call->v[0]->s, "The first text is the name of the variable: \"%s\"", st->a->str); return false; }
    if (is_js(c, call)) { Uses u = uses_of(c, call); cerr(c, u.at, "The first value is worked out on the server, and %s changes in the browser", u.who); return false; }
    for (Sym *s = c->top; s; s = s->up) if (s->k == K_STATE && strcmp(s->name, st->a->str) == 0) { cerr(c, st->s, "There are two states with the name %s", st->a->str); return false; }
    if (kind == 2) {
        if (call->v[1]->k != N_STR) { cerr(c, call->v[1]->s, "The key of a context is a text in the code"); return false; }
        sep(&c->contexts);
        lynbuf_appendf(&c->contexts, "%s:", st->a->str);
        js_quote(&c->contexts, call->v[1]->str);
        c->need_context = 1;
        c->marks = true;
    }
    if (kind == 3) {
        const Nd *r = call->v[3];
        LynDecl *d = r->k == N_STR && *r->str ? lyn_find_fn(c->m, r->str) : NULL;
        if (!d) { cerr(c, r->s, "The last text is the name of a function: \"load!\""); return false; }
        if (!d->guarded) { cerr(c, r->s, "The browser calls %s again. Say above it who may: # @Rpc and # @Public, # @Auth or # @Permission(\"...\")", r->str); return false; }
        called_from(c, d);
        c->need_live = c->need_server = 1;
        c->marks = true;
    }
    return true;
}

/* ================= permission="..." on a tag ================= */

typedef struct { size_t at, cut; const char *put; int order; } Change; /* at: put stands there, and cut bytes go away */
typedef struct { LynModule *m; Change v[256]; int n, tags; LynBuf defs; bool bad; } Changes;

static void change(Changes *w, size_t at, size_t cut, const char *put) {
    if (w->n == 256) { lyn_src_error(&w->m->src, at, "SYNTAX", "Too many tags with permission= in one component"); w->bad = true; return; }
    w->v[w->n] = (Change){at, cut, put, w->n};
    w->n++;
}
static void find_permissions(Changes *w, const Nd *n, bool in_tag) {
    if (!n || w->bad) return;
    bool tag = n->k == N_JSX || n->k == N_FRAG;
    const Nd *a = NULL;
    for (int i = 0; n->k == N_JSX && i < n->nattr; i++) if (strcmp(n->attr[i]->str, "permission") == 0) a = n->attr[i];
    if (a && (!a->a || a->a->k != N_STR || a->a->n)) { lyn_src_error(&w->m->src, a->s, "SYNTAX", "permission takes text: permission=\"loans.approve\""); w->bad = true; return; }
    if (a) {
        int id = ++w->tags;
        lynbuf_appendf(&w->defs, "\f\nlyn_may_%d_ = Auth.is_allowed!(\"%.*s\")", id, (int)(a->a->e - a->a->s), w->m->src.text + a->a->s);
        change(w, n->s, 0, lyn_mem_fmt(w->m->src.mem, "%sif lyn_may_%d_ { ", in_tag ? "{" : "", id));
        change(w, a->s, a->e - a->s, "");
    }
    find_permissions(w, n->a, false); find_permissions(w, n->b, false); find_permissions(w, n->c, false);
    for (int i = 0; i < n->n; i++) find_permissions(w, n->v[i], tag);
    for (int i = 0; i < n->nattr; i++) find_permissions(w, n->attr[i], false);
    if (a) change(w, n->e, 0, in_tag ? " } else { \"\" }}" : " } else { \"\" }");
}
static int by_place(const void *a, const void *b) {
    const Change *x = (const Change *)a, *y = (const Change *)b;
    return x->at != y->at ? (x->at < y->at ? -1 : 1) : x->order - y->order;
}

/* <button permission="loans.approve"> is there for who may: the component once more behind the text of the file, with
 * may = Auth.is_allowed!("loans.approve") at its beginning and {if may { <button> } else { "" }} where the tag was */
static Nd *with_permissions(LynModule *m, LynDecl *d, Nd *f) {
    Changes *w = (Changes *)lyn_mem(m->src.mem, sizeof(Changes));
    w->m = m; w->n = w->tags = 0; w->bad = false;
    lynbuf_init(&w->defs);
    find_permissions(w, f, false);
    if (w->bad || !w->tags) { lynbuf_free(&w->defs); return w->bad ? NULL : f; }
    if (!d->effect || f->k != N_LAMBDA) {
        lyn_src_error(&m->src, f->s, "SYNTAX", "permission= asks the server, so it stands in a component or a function whose name ends with !");
        lynbuf_free(&w->defs);
        return NULL;
    }
    bool block = f->b->k == N_BLOCK;
    qsort(w->v, (size_t)w->n, sizeof(Change), by_place);
    const char *t = m->src.text;
    size_t old = strlen(t), at = d->val, body = f->b->s + (block ? 1 : 0);
    LynBuf b;
    lynbuf_init(&b);
    lynbuf_append(&b, t, old);
    lynbuf_putc(&b, '\n');
    size_t from = b.len;
    lynbuf_append(&b, t + at, body - at);
    at = body;
    if (!block) lynbuf_putc(&b, '{');
    lynbuf_append(&b, w->defs.data, w->defs.len);
    lynbuf_puts(&b, "\f\n");
    for (int i = 0; i < w->n; i++) {
        lynbuf_append(&b, t + at, w->v[i].at - at);
        lynbuf_puts(&b, w->v[i].put);
        at = w->v[i].at + w->v[i].cut;
    }
    lynbuf_append(&b, t + at, d->e - at);
    if (!block) lynbuf_puts(&b, "\f\n}");
    m->src.again = 0;
    int line = lyn_src_line(&m->src, d->val);
    m->src.text = lyn_mem_text(m->src.mem, b.data, b.len);
    m->src.again = from;
    m->src.again_line = line;
    LynParser p = {.src = &m->src, .pos = from, .end = b.len};
    lynbuf_free(&b); lynbuf_free(&w->defs);
    return lyn_parse_value(&p);
}

bool lyn_compile_component(LynModule *m, LynDecl *d, LynCompOut *out) {
    memset(out, 0, sizeof(*out));
    LynParser p = {.src = &m->src, .pos = d->val, .end = d->e};
    Nd *f = lyn_parse_value(&p);
    if (f) f = with_permissions(m, d, f);
    if (!f) return false;
    Cx cx = {.m = m, .d = d, .src = &m->src, .mem = m->src.mem}, *c = &cx;
    Sink sink = {0};
    c->sink = &sink;
    LynBuf *all[] = {&c->texts, &c->attrs, &c->events, &c->blocks, &c->derived, &c->contexts, &c->actions};
    for (size_t i = 0; i < sizeof(all) / sizeof(*all); i++) lynbuf_init(all[i]);
    LynBuf roc; lynbuf_init(&roc);
    if (f->k != N_LAMBDA) {
        lynbuf_puts(&roc, is_shape(c, f) ? roc_html(c, f, false) : roc_text(c, f));
        goto done;
    }
    for (int i = 0; i < f->n; i++) bind_pattern(c, f->v[i], K_STATIC, 0);
    lynbuf_append(&roc, m->src.text + f->s, f->b->s - f->s);
    if (d->kind == D_FN) { /* a function that gives markup: nothing in it changes by itself */
        const Nd *s = stray_state(f->b);
        if (s) { cerr(c, s->s, "State belongs into a component: a function with a big first letter and ! at its end"); goto done; }
        Uses u = uses_of(c, f->b);
        if (u.events) { cerr(c, f->b->s, "Events belong into a component: %s can't have any", d->name); goto done; }
    }
    if (f->b->k != N_BLOCK) { lynbuf_puts(&roc, roc_html(c, f->b, f->b->k == N_JSX)); goto done; }
    {
        const Nd *b = f->b;
        /* markup with parts that change is drawn where its name stands, unless the name is given to a function */
        lynbuf_puts(&roc, "{\n");
        for (int i = 0; i < b->n && !c->bad; i++) {
            const Nd *st = b->v[i];
            bool last = i == b->n - 1;
            int kind = st->k == S_DEF ? state_kind(st->b) : 0;
            if (d->effect && !(i && b->v[i - 1]->k == S_TYPE)) lyn_note_place(m, st->s, &roc);
            if (kind) {
                if (!state_def(c, st, kind)) break;
                lynbuf_appendf(&roc, "\n#L%d\n", lyn_src_line(c->src, st->s));
                const Nd *v = st->b->v[kind == 1 ? 1 : 2];
                if (v->k == N_LIST && !v->n) { /* Roc doesn't know what an empty list is a list of */
                    lynbuf_puts(&roc, cut(c, st->s, v->s));
                    lynbuf_puts(&roc, "Lyn.arr([])");
                    lynbuf_puts(&roc, cut(c, v->e, st->e));
                } else lynbuf_puts(&roc, cut(c, st->s, st->e));
                lynbuf_putc(&roc, '\n');
                bind(c, st->a->str, K_STATE, 0, st->a->str, NULL);
                continue;
            }
            lynbuf_appendf(&roc, "\n#L%d\n", lyn_src_line(c->src, st->s));
            const Nd *stray = stray_state(st);
            if (stray) { cerr(c, stray->s, "State stands alone in the body of the component: count = State.use!(\"count\", 0)"); break; }
            if (last && st->k == S_EXPR) {
                const Nd *x = st->a;
                if (is_shape(c, x)) lynbuf_puts(&roc, roc_html(c, x, x->k == N_JSX));
                else lynbuf_puts(&roc, roc_text(c, x));
                lynbuf_putc(&roc, '\n');
                break;
            }
            if (st->k == S_DEF && st->a->k == N_ID && *st->a->str != '$') {
                bool live = is_live(c, st->b);
                if (st->b->k == N_LAMBDA && sets_state(c, st->b)) { bind(c, st->a->str, K_ACTION, 0, NULL, st->b); continue; }
                if (live && has_markup(st->b)) {
                    bool drop = is_loop(st->b);
                    if (!drop) { lynbuf_appendf(&roc, "%s = %s\n", st->a->str, is_shape(c, st->b) ? roc_html(c, st->b, false) : roc_text(c, st->b)); }
                    bind(c, st->a->str, K_MARKUP, 0, NULL, st->b)->dropped = drop;
                    continue;
                }
                lynbuf_puts(&roc, roc_text(c, st));
                lynbuf_putc(&roc, '\n');
                bind(c, st->a->str, live ? K_WORKED : K_STATIC, 0, st->a->str, st->b);
                continue;
            }
            Uses u = uses_of(c, st);
            if (u.js && (has_return(st) || st->k == S_DEF)) {
                cerr(c, u.at, st->k == S_DEF ? "%s changes in the browser. What is worked out of it is one definition: name = ..." : "%s changes in the browser, and this decides on the server which markup comes back. Put the condition into the markup: {if ... { ... } else { ... }}", u.who);
                break;
            }
            if (u.events) { cerr(c, st->s, "Events can't stand in this loop. Use list.map(|item| ...) in the markup"); break; }
            lynbuf_puts(&roc, roc_text(c, st));
            lynbuf_putc(&roc, '\n');
            if (st->k == S_DEF) bind_pattern(c, st->a, K_STATIC, 0);
        }
        lynbuf_putc(&roc, '}');
    }
done:;
    bool ok = !c->bad;
    if (ok && c->marks) {
        LynBuf j; lynbuf_init(&j);
        lynbuf_puts(&j, "(function(){\"use strict\";var $c=__lc;\nfunction D($s,$p){var $d={};\n");
        if (c->derived.len) lynbuf_puts(&j, c->derived.data);
        lynbuf_puts(&j, "return $d}\n");
        if (c->actions.len) lynbuf_puts(&j, c->actions.data);
        lynbuf_puts(&j, "__lyn.register(");
        js_quote(&j, d->qname);
        lynbuf_puts(&j, ",{nav:true");
        if (c->contexts.len) lynbuf_appendf(&j, ",context:{%s}", c->contexts.data);
        lynbuf_puts(&j, ",texts:{"); if (c->texts.len) lynbuf_puts(&j, c->texts.data);
        lynbuf_puts(&j, "},\nattrs:["); if (c->attrs.len) lynbuf_puts(&j, c->attrs.data);
        lynbuf_puts(&j, "],\nevents:["); if (c->events.len) lynbuf_puts(&j, c->events.data);
        lynbuf_puts(&j, "],\nblocks:{"); if (c->blocks.len) lynbuf_puts(&j, c->blocks.data);
        lynbuf_puts(&j, "}});\n})();\n");
        out->js = lynbuf_steal(&j);
        d->reactive = true;
    } else out->js = lyn_strdup("");
    out->roc = roc.data ? lynbuf_steal(&roc) : lyn_strdup("");
    out->blocks = c->need_blocks; out->context = c->need_context; out->server = c->need_server; out->live = c->need_live;
    for (size_t i = 0; i < sizeof(all) / sizeof(*all); i++) lynbuf_free(all[i]);
    return ok;
}

/* ================= The component graph of Studio ================= */

typedef struct { LynVal *out; const char *props; } Gr;

static void set_text(LynVal *o, const char *key, LynModule *m, const Nd *n) { /* the code of n as it stands there */
    char *t = lyn_strndup(m->src.text + n->s, n->e - n->s);
    lyn_obj_set_str(o, key, t);
    free(t);
}
static void graph_walk(LynModule *m, Gr *g, const Nd *n) {
    if (!n) return;
    if (n->k == N_JSX && isupper((unsigned char)*n->str)) {
        LynDecl *d = lyn_find_component(m, n->str, n->s);
        LynVal *r = lyn_obj(), *given = lyn_arr();
        lyn_obj_set(r, "component", d ? lyn_str(d->qname) : lyn_null());
        lyn_obj_set_str(r, "tag", n->str);
        for (int i = 0; i < n->nattr; i++) if (n->attr[i]->str && *n->attr[i]->str) lyn_arr_push(given, lyn_str(n->attr[i]->str));
        if (n->n) lyn_arr_push(given, lyn_str("children"));
        lyn_obj_set(r, "props", given);
        lyn_obj_set_int(r, "line", lyn_src_line(&m->src, n->s));
        lyn_arr_push(lyn_obj_get(g->out, "renders"), r);
    }
    if (n->k == N_CALL && g->props) {
        const Nd *f = n->a, *key = NULL, *otherwise = NULL;
        const char *type = "";
        if (f->k == N_MEMBER && f->a->k == N_TAG && strcmp(f->a->str, "Lyn") == 0 && strncmp(f->str, "get", 3) == 0 && n->n > 1 && n->v[0]->k == N_ID && strcmp(n->v[0]->str, g->props) == 0) {
            key = n->v[1];
            otherwise = n->n > 2 ? n->v[2] : NULL;
            type = strcmp(f->str, "get_str") == 0 ? "Str" : strcmp(f->str, "get_int") == 0 ? "I64" : strcmp(f->str, "get_bool") == 0 ? "Bool" : strcmp(f->str, "get_num") == 0 ? "F64" : "";
        }
        if (f->k == N_MEMBER && f->a->k == N_ID && strcmp(f->str, "get") == 0 && n->n == 1 && strcmp(f->a->str, g->props) == 0) key = n->v[0];
        LynVal *all = lyn_obj_get(g->out, "props");
        for (size_t i = 0; key && i < lyn_arr_len(all); i++) if (strcmp(lyn_obj_get_str(lyn_arr_get(all, i), "name", ""), key->k == N_STR ? key->str : "") == 0) key = NULL;
        if (key && key->k == N_STR) {
            LynVal *p = lyn_obj();
            lyn_obj_set_str(p, "name", key->str);
            lyn_obj_set_str(p, "type", type);
            lyn_obj_set_bool(p, "required", false);
            if (otherwise) set_text(p, "default", m, otherwise); else lyn_obj_set(p, "default", lyn_null());
            lyn_arr_push(all, p);
        }
    }
    if (n->k == S_DEF) {
        int k = state_kind(n->b);
        if ((k == 1 || k == 2) && n->a->k == N_ID && n->b->n >= 2) {
            LynVal *h = lyn_obj();
            lyn_obj_set_str(h, "variable", n->a->str);
            lyn_obj_set_str(h, "kind", k == 1 ? "state" : "context");
            lyn_obj_set_str(h, "key", k == 2 && n->b->v[1]->k == N_STR ? n->b->v[1]->str : n->a->str);
            if (k == 2 && n->b->n > 2) set_text(h, "default", m, n->b->v[2]);
            lyn_arr_push(lyn_obj_get(g->out, "hooks"), h);
        } else if (n->a->k == N_ID && *n->a->str == '$') lyn_obj_set(lyn_obj_get(g->out, "assigned"), n->a->str + 1, lyn_bool(true));
    }
    graph_walk(m, g, n->a); graph_walk(m, g, n->b); graph_walk(m, g, n->c);
    for (int i = 0; i < n->n; i++) graph_walk(m, g, n->v[i]);
    for (int i = 0; i < n->nattr; i++) graph_walk(m, g, n->attr[i]);
}
LynVal *lyn_component_graph(LynModule *m, LynDecl *d) {
    Gr g = {.out = lyn_obj()};
    lyn_obj_set(g.out, "props", lyn_arr());
    lyn_obj_set(g.out, "renders", lyn_arr());
    lyn_obj_set(g.out, "hooks", lyn_arr());
    lyn_obj_set(g.out, "assigned", lyn_obj());
    LynParser p = {.src = &m->src, .pos = d->val, .end = d->e};
    Nd *f = lyn_parse_value(&p);
    if (f && f->k == N_LAMBDA) { if (f->n && f->v[0]->k == N_ID) g.props = f->v[0]->str; graph_walk(m, &g, f->b); }
    return g.out;
}
