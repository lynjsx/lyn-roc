#define _POSIX_C_SOURCE 200809L
#include "lyn_parse.h"
#include "lyn_html.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 200

/* ================= Memory ================= */

void *lyn_mem(LynMem **m, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!*m || (*m)->size - (*m)->used < n) {
        size_t size = n > 32768 ? n : 65536;
        LynMem *b = (LynMem *)calloc(1, sizeof(LynMem) + size);
        if (!b) { fputs("[lyn] out of memory\n", stderr); exit(1); }
        b->size = size;
        b->next = *m;
        *m = b;
    }
    void *p = (*m)->data + (*m)->used;
    (*m)->used += n;
    return p;
}

char *lyn_mem_text(LynMem **m, const char *s, size_t n) {
    char *t = (char *)lyn_mem(m, n + 1);
    if (n) memcpy(t, s, n);
    t[n] = '\0';
    return t;
}

char *lyn_mem_fmt(LynMem **m, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *t = (char *)lyn_mem(m, (size_t)(n > 0 ? n : 0) + 1);
    vsnprintf(t, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    return t;
}

void lyn_mem_free(LynMem **m) {
    while (*m) { LynMem *b = *m; *m = b->next; free(b); }
}

Nd *lyn_nd(LynMem **m, NdKind k, size_t s, size_t e) {
    Nd *n = (Nd *)lyn_mem(m, sizeof(Nd));
    n->k = k; n->s = s; n->e = e; n->str = ""; n->op = ""; n->id = -1;
    return n;
}

static void add(LynMem **m, Nd ***list, int *n, int *cap, Nd *item) {
    if (*n == *cap) {
        int c = *cap ? *cap * 2 : 4;
        Nd **v = (Nd **)lyn_mem(m, (size_t)c * sizeof(Nd *));
        if (*n) memcpy(v, *list, (size_t)*n * sizeof(Nd *));
        *list = v;
        *cap = c;
    }
    (*list)[(*n)++] = item;
}
void lyn_nd_add(LynMem **m, Nd *n, Nd *item) { add(m, &n->v, &n->n, &n->cap, item); }

/* ================= Errors ================= */

int lyn_src_line(const LynSrc *s, size_t pos) {
    LynSrc *m = (LynSrc *)s; /* only what it remembers changes */
    if (s->again && pos >= s->again) {
        int line = s->again_line;
        for (size_t i = s->again; i < pos && s->text[i]; i++) line += s->text[i] == '\n' && s->text[i - 1] != '\f';
        return line;
    }
    if (pos > s->len) pos = s->len;
    if (pos < m->seen / 2) { m->seen = 0; m->ends = 0; }
    while (m->seen > pos) if (s->text[--m->seen] == '\n') m->ends--; /* back from where it was: the next question is nearby */
    for (; m->seen < pos; m->seen++) if (s->text[m->seen] == '\n') m->ends++;
    return m->ends + 1;
}

void lyn_src_verror(const LynSrc *s, size_t pos, const char *code, const char *fmt, va_list ap) {
    char msg[600];
    if (lyn_arr_len(s->errors) >= 200) return; /* enough to go on with; more would only take time */
    vsnprintf(msg, sizeof(msg), fmt, ap);
    if (pos > s->len) pos = s->len;
    size_t ls = pos;
    while (ls && s->text[ls - 1] != '\n') ls--;
    LynVal *e = lyn_obj();
    lyn_obj_set_str(e, "file", s->path);
    lyn_obj_set_int(e, "line", lyn_src_line(s, pos));
    lyn_obj_set_int(e, "col", (int64_t)(pos - ls) + 1);
    lyn_obj_set_str(e, "code", code);
    lyn_obj_set_str(e, "message", msg);
    for (size_t i = 0; i < lyn_arr_len(s->errors); i++) if (lyn_equal(lyn_arr_get(s->errors, i), e)) { lyn_free(e); return; }
    lyn_arr_push(s->errors, e);
}

void lyn_src_error(const LynSrc *s, size_t pos, const char *code, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    lyn_src_verror(s, pos, code, fmt, ap);
    va_end(ap);
}

static Nd *fail(LynParser *p, size_t pos, const char *fmt, ...) {
    if (!p->bad) {
        va_list ap;
        va_start(ap, fmt);
        lyn_src_verror(p->src, pos, "SYNTAX", fmt, ap);
        va_end(ap);
    }
    p->bad = true;
    return NULL;
}

/* ================= Characters ================= */

bool lyn_word_char(char c) { return isalnum((unsigned char)c) || c == '_' || c == '$'; }

/* Texts in texts ("${"${...}"}"): deeper than MAX_DEPTH the rest is taken for one text, which then isn't closed */
static size_t match_in(const char *t, size_t i, size_t end, int depth);
static size_t skip_in(const char *t, size_t i, size_t end, int depth) {
    if (i >= end) return end;
    if (t[i] == '#') { while (i < end && t[i] != '\n') i++; return i; }
    if (t[i] == '\\' && i + 1 < end && t[i + 1] == '\\') { while (i < end && t[i] != '\n') i++; return i; } /* a line of a long text */
    if (t[i] == '"') {
        for (i++; i < end && t[i] != '"'; i++) {
            if (t[i] == '\\') i++;
            else if (t[i] == '\n') return i;
            else if (t[i] == '$' && i + 1 < end && t[i + 1] == '{') { i = depth < MAX_DEPTH ? match_in(t, i + 1, end, depth + 1) : end; if (i >= end) return end; }
        }
        return i < end ? i + 1 : end;
    }
    if (t[i] == '\'') { /* one character */
        size_t j = i + 1;
        if (j < end && t[j] == '\\') j += 2; else while (j < end && t[j] != '\'' && t[j] != '\n' && j - i < 6) j++;
        return j < end && t[j] == '\'' ? j + 1 : i;
    }
    return i;
}
size_t lyn_roc_skip(const char *t, size_t i, size_t end) { return skip_in(t, i, end, 0); }

size_t lyn_roc_space(const char *t, size_t i, size_t end) {
    while (i < end) {
        if (isspace((unsigned char)t[i])) i++;
        else if (t[i] == '#') i = lyn_roc_skip(t, i, end);
        else break;
    }
    return i;
}

static size_t match_in(const char *t, size_t i, size_t end, int depth) {
    int d = 0;
    while (i < end) {
        size_t j = skip_in(t, i, end, depth);
        if (j != i) { i = j; continue; }
        if (strchr("([{", t[i])) d++;
        else if (strchr(")]}", t[i]) && --d <= 0) return i;
        i++;
    }
    return end;
}
size_t lyn_roc_match(const char *t, size_t i, size_t end) { return match_in(t, i, end, 0); }

bool lyn_starts_markup(const char *t, size_t i, size_t end) {
    if (i + 1 >= end || t[i] != '<') return false;
    return isalpha((unsigned char)t[i + 1]) || t[i + 1] == '>' || (t[i + 1] == '!' && i + 3 < end && t[i + 2] == '-');
}

int lyn_edit_distance(const char *a, const char *b) {
    size_t n = strlen(a), m = strlen(b);
    if (n > 60 || m > 60) return 99;
    int d[62] = {0}, old[62] = {0}, prev, up; /* old: the row before the last one, for two letters that changed places */
    for (size_t j = 0; j <= m; j++) d[j] = (int)j;
    for (size_t i = 1; i <= n; i++) {
        int older[62];
        memcpy(older, old, sizeof(old));
        memcpy(old, d, sizeof(old));
        prev = d[0];
        d[0] = (int)i;
        for (size_t j = 1; j <= m; j++) {
            up = d[j];
            int same = prev + (tolower((unsigned char)a[i - 1]) != tolower((unsigned char)b[j - 1]));
            int v = d[j] + 1 < d[j - 1] + 1 ? d[j] + 1 : d[j - 1] + 1;
            d[j] = same < v ? same : v;
            if (i > 1 && j > 1 && tolower((unsigned char)a[i - 1]) == tolower((unsigned char)b[j - 2]) && tolower((unsigned char)a[i - 2]) == tolower((unsigned char)b[j - 1]) && older[j - 2] + 1 < d[j]) d[j] = older[j - 2] + 1;
            prev = up;
        }
    }
    return d[m];
}

const char *lyn_nearest(const char *word, const char *const *names, size_t n) {
    const char *best = NULL;
    int d = strlen(word) <= 4 ? 2 : 3;
    for (size_t i = 0; i < n; i++) {
        int x = lyn_edit_distance(word, names[i]);
        if (x < d) { d = x; best = names[i]; }
    }
    return best;
}

/* ================= Tokens ================= */

#define T(p) ((p)->src->text)
#define MEM(p) ((p)->src->mem)

static Nd *expr(LynParser *p);
static Nd *block(LynParser *p);
static Nd *lyn_parse_markup(LynParser *p); /* at <: one element */

static char pk(const LynParser *p, size_t off) { return p->pos + off < p->end ? T(p)[p->pos + off] : '\0'; }
static void ws(LynParser *p) { p->pos = lyn_roc_space(T(p), p->pos, p->end); }
/* white space on this line only */
static void bl(LynParser *p) { while (pk(p, 0) == ' ' || pk(p, 0) == '\t') p->pos++; }

static Nd *nd(LynParser *p, NdKind k, size_t s) { return lyn_nd(MEM(p), k, s, p->pos); }

static bool word_at(const LynParser *p, size_t i, const char *w) {
    size_t n = strlen(w);
    return i + n <= p->end && memcmp(T(p) + i, w, n) == 0 && !(i + n < p->end && (lyn_word_char(T(p)[i + n]) || T(p)[i + n] == '!'));
}
static bool take_word(LynParser *p, const char *w) { if (!word_at(p, p->pos, w)) return false; p->pos += strlen(w); return true; }

/* foo, $foo, foo!, Foo */
static const char *word(LynParser *p) {
    size_t st = p->pos;
    if (pk(p, 0) == '$') p->pos++;
    while (isalnum((unsigned char)pk(p, 0)) || pk(p, 0) == '_') p->pos++;
    if (pk(p, 0) == '!' && p->pos > st && pk(p, 1) != '=') p->pos++;
    return lyn_mem_text(MEM(p), T(p) + st, p->pos - st);
}

static void put_utf8(LynBuf *b, unsigned long c) {
    if (c < 0x80) lynbuf_putc(b, (char)c);
    else if (c < 0x800) { lynbuf_putc(b, (char)(0xC0 | (c >> 6))); lynbuf_putc(b, (char)(0x80 | (c & 63))); }
    else if (c < 0x10000) { lynbuf_putc(b, (char)(0xE0 | (c >> 12))); lynbuf_putc(b, (char)(0x80 | ((c >> 6) & 63))); lynbuf_putc(b, (char)(0x80 | (c & 63))); }
    else { lynbuf_putc(b, (char)(0xF0 | (c >> 18))); lynbuf_putc(b, (char)(0x80 | ((c >> 12) & 63))); lynbuf_putc(b, (char)(0x80 | ((c >> 6) & 63))); lynbuf_putc(b, (char)(0x80 | (c & 63))); }
}


static Nd *deeper(LynParser *p, Nd *(*read)(LynParser *)) {
    if (++p->depth > MAX_DEPTH) { p->depth--; return fail(p, p->pos, "This is nested too deep"); }
    Nd *x = read(p);
    p->depth--;
    return x;
}

/* ================= Texts and numbers ================= */

static bool escape(LynParser *p, LynBuf *b) { /* at the \ */
    char c = pk(p, 1);
    size_t at = p->pos;
    p->pos += 2;
    switch (c) {
        case 'n': lynbuf_putc(b, '\n'); return true;
        case 't': lynbuf_putc(b, '\t'); return true;
        case 'r': lynbuf_putc(b, '\r'); return true;
        case '"': case '\\': case '\'': case '$': lynbuf_putc(b, c); return true;
        case 'u': {
            unsigned long x = 0;
            size_t i = p->pos + 1;
            if (pk(p, 0) != '(') break;
            while (i < p->end && isxdigit((unsigned char)T(p)[i]) && x < 0x1000000) { char h[2] = {T(p)[i], 0}; x = x * 16 + strtoul(h, NULL, 16); i++; }
            if (i >= p->end || T(p)[i] != ')' || x > 0x10FFFF || (x >= 0xD800 && x <= 0xDFFF) || i == p->pos + 1) break;
            put_utf8(b, x);
            p->pos = i + 1;
            return true;
        }
        default: break;
    }
    fail(p, at, "Roc has no \\%c in a text", c ? c : ' ');
    return false;
}

static void piece(LynParser *p, Nd *n, LynBuf *b, size_t s) {
    if (!b->len) return;
    Nd *x = lyn_nd(MEM(p), N_STR, s, p->pos);
    x->str = lyn_mem_text(MEM(p), b->data, b->len);
    lyn_nd_add(MEM(p), n, x);
    b->len = 0;
}

/* the inside of a text up to its end; long: a line that starts with \\ */
static bool text_inside(LynParser *p, Nd *n, LynBuf *b, bool lng) {
    size_t from = p->pos;
    while (p->pos < p->end && pk(p, 0) != '\n' && (lng || pk(p, 0) != '"')) {
        if (pk(p, 0) == '\0') { fail(p, p->pos, "There is a character here that can't be in a text"); return false; }
        if (pk(p, 0) == '\\' && !lng) { if (!escape(p, b)) return false; continue; }
        if (pk(p, 0) == '$' && pk(p, 1) == '{') {
            size_t at = p->pos;
            piece(p, n, b, from);
            p->pos += 2;
            ws(p);
            Nd *x = deeper(p, expr);
            if (!x) return false;
            ws(p);
            if (pk(p, 0) != '}') { fail(p, at, "This ${ has no closing }"); return false; }
            p->pos++;
            lyn_nd_add(MEM(p), n, x);
            from = p->pos;
            continue;
        }
        lynbuf_putc(b, pk(p, 0));
        p->pos++;
    }
    return true;
}

static Nd *text_lit(LynParser *p) {
    size_t st = p->pos;
    Nd *n = nd(p, N_TPL, st);
    LynBuf b; lynbuf_init(&b);
    bool ok = true;
    if (pk(p, 0) == '"') {
        p->pos++;
        ok = text_inside(p, n, &b, false);
        if (ok && pk(p, 0) != '"') { fail(p, st, "This text has no closing \""); ok = false; }
        if (ok) p->pos++;
    } else for (bool first = true; ok; first = false) { /* \\ line, \\ line */
        p->pos += 2;
        if (!first) lynbuf_putc(&b, '\n');
        ok = text_inside(p, n, &b, true);
        size_t k = p->pos;
        while (k < p->end && isspace((unsigned char)T(p)[k])) k++;
        if (k + 1 < p->end && T(p)[k] == '\\' && T(p)[k + 1] == '\\') p->pos = k; else break;
    }
    if (ok) {
        if (n->n == 0) { n->k = N_STR; n->str = lyn_mem_text(MEM(p), b.data ? b.data : "", b.len); }
        else piece(p, n, &b, p->pos);
        n->e = p->pos;
    }
    lynbuf_free(&b);
    return ok ? n : NULL;
}

static Nd *number(LynParser *p) {
    size_t st = p->pos;
    char d[80];
    size_t n = 0;
    bool hex = pk(p, 0) == '0' && (pk(p, 1) == 'x' || pk(p, 1) == 'b' || pk(p, 1) == 'o');
    char kind = pk(p, 1);
    if (hex) p->pos += 2;
    while (p->pos < p->end) {
        char c = pk(p, 0);
        if (c == '_') { p->pos++; continue; }
        bool ok = hex ? isxdigit((unsigned char)c) : isdigit((unsigned char)c) || (c == '.' && isdigit((unsigned char)pk(p, 1)) && !memchr(d, '.', n)) || ((c == 'e' || c == 'E') && (isdigit((unsigned char)pk(p, 1)) || ((pk(p, 1) == '-' || pk(p, 1) == '+') && isdigit((unsigned char)pk(p, 2)))));
        if (!ok) break;
        if (n < sizeof(d) - 3) d[n++] = c;
        p->pos++;
        if ((c == 'e' || c == 'E') && !hex && (pk(p, 0) == '-' || pk(p, 0) == '+')) { d[n++] = pk(p, 0); p->pos++; }
    }
    d[n] = '\0';
    Nd *x = nd(p, N_NUM, st);
    if (hex) snprintf(d, sizeof(d), "%llu", strtoull(d, NULL, kind == 'x' ? 16 : kind == 'b' ? 2 : 8));
    x->str = lyn_mem_text(MEM(p), d, strlen(d));
    static const char *const TY[] = {"I8", "I16", "I32", "I64", "I128", "U8", "U16", "U32", "U64", "U128", "F32", "F64", "Dec", NULL};
    for (int i = 0; pk(p, 0) == '.' && TY[i]; i++) if (word_at(p, p->pos + 1, TY[i])) { p->pos += 1 + strlen(TY[i]); x->op = TY[i]; break; }
    x->e = p->pos;
    return x;
}

/* ================= Values ================= */

static bool items(LynParser *p, Nd *n, char close) { /* behind the opening one */
    size_t st = p->pos - 1;
    for (;;) {
        ws(p);
        if (pk(p, 0) == close && p->pos < p->end) { p->pos++; n->e = p->pos; return true; }
        size_t at = p->pos;
        Nd *x;
        if (pk(p, 0) == '.' && pk(p, 1) == '.') { /* [first, .. as rest] and { ..record } */
            p->pos += 2;
            bl(p);
            x = nd(p, N_SPREAD, at);
            if (word_at(p, p->pos, "as")) { p->pos += 2; bl(p); x->str = word(p); }
            else if (pk(p, 0) != close && pk(p, 0) != ',') { x->a = deeper(p, expr); if (!x->a) return false; }
            x->e = p->pos;
        } else x = deeper(p, expr);
        if (!x) return false;
        lyn_nd_add(MEM(p), n, x);
        ws(p);
        if (pk(p, 0) == ',') { p->pos++; continue; }
        if (pk(p, 0) != close) { if (p->pos >= p->end) fail(p, st, "This %c is never closed", T(p)[st]); else fail(p, p->pos, "This doesn't belong here: expected , or %c", close); return false; }
    }
}

/* at { : is it a record? */
static bool is_record(LynParser *p) {
    const char *t = T(p);
    size_t i = lyn_roc_space(t, p->pos + 1, p->end), st = i;
    if (i >= p->end) return false;
    if (t[i] == '}') return !p->handler;
    if (t[i] == '.' && i + 1 < p->end && t[i + 1] == '.') return true;
    if (t[i] == '"' && p->handler) { size_t j = lyn_roc_space(t, lyn_roc_skip(t, i, p->end), p->end); return j < p->end && t[j] == ':'; }
    while (i < p->end && lyn_word_char(t[i])) i++;
    if (i < p->end && t[i] == '!') i++;
    if (i == st || !(islower((unsigned char)t[st]) || t[st] == '_')) return false;
    size_t j = lyn_roc_space(t, i, p->end);
    if (j >= p->end) return false;
    if (t[j] == ',') return true;
    if (t[j] != ':') return false;
    /* "name : Type" with "name = ..." below is a definition with its type */
    size_t k = j;
    while (k < p->end && t[k] != '\n') { size_t q = lyn_roc_skip(t, k, p->end); k = q == k ? k + 1 : q; }
    k = lyn_roc_space(t, k, p->end);
    if (k + (i - st) < p->end && memcmp(t + k, t + st, i - st) == 0) { k += i - st; while (k < p->end && t[k] == ' ') k++; if (k + 1 < p->end && t[k] == '=' && t[k + 1] != '=') return false; }
    return true;
}

static Nd *record(LynParser *p) {
    size_t st = p->pos++;
    Nd *n = nd(p, N_REC, st);
    for (;;) {
        ws(p);
        if (pk(p, 0) == '}' && p->pos < p->end) { p->pos++; n->e = p->pos; return n; }
        size_t at = p->pos;
        Nd *x;
        if (pk(p, 0) == '.' && pk(p, 1) == '.') {
            p->pos += 2;
            x = nd(p, N_SPREAD, at);
            bl(p);
            if (pk(p, 0) != ',' && pk(p, 0) != '}') { x->a = deeper(p, expr); if (!x->a) return NULL; }
        } else {
            x = nd(p, N_PROP, at);
            if (pk(p, 0) == '"' && p->handler) { Nd *k = text_lit(p); if (!k || k->k != N_STR) return fail(p, at, "The name of a field is a word"); x->str = k->str; }
            else x->str = word(p);
            if (!*x->str) return fail(p, at, p->pos >= p->end ? "This { is never closed" : "Here goes the name of a field");
            ws(p);
            if (pk(p, 0) == ':') { p->pos++; ws(p); x->a = deeper(p, expr); if (!x->a) return NULL; }
            else { x->a = lyn_nd(MEM(p), N_ID, at, at + strlen(x->str)); x->a->str = x->str; x->op = "short"; }
        }
        x->e = p->pos;
        lyn_nd_add(MEM(p), n, x);
        ws(p);
        if (pk(p, 0) == ',' || (p->handler && pk(p, 0) == ';')) { p->pos++; continue; }
        if (pk(p, 0) != '}') return fail(p, p->pos < p->end ? p->pos : st, p->pos < p->end ? "This doesn't belong in a record: expected , or }" : "This { is never closed");
    }
}

static Nd *lambda(LynParser *p) {
    size_t st = p->pos++;
    Nd *n = nd(p, N_LAMBDA, st);
    for (;;) {
        ws(p);
        if (pk(p, 0) == '|') { p->pos++; break; }
        if (p->pos >= p->end) return fail(p, st, "This function has no second |");
        Nd *x = deeper(p, expr);
        if (!x) return NULL;
        lyn_nd_add(MEM(p), n, x);
        ws(p);
        if (pk(p, 0) == ',') p->pos++;
        else if (pk(p, 0) != '|') return fail(p, p->pos, "Expected | behind the parameters");
    }
    ws(p);
    if (p->pos >= p->end) return fail(p, st, "This function does nothing: a value or { ... } goes behind |");
    n->b = deeper(p, expr);
    if (!n->b) return NULL;
    n->e = p->pos;
    return n;
}

static Nd *if_expr(LynParser *p) {
    size_t st = p->pos;
    p->pos += 2;
    ws(p);
    Nd *n = nd(p, N_IF, st);
    n->a = deeper(p, expr);
    if (!n->a) return NULL;
    ws(p);
    if (pk(p, 0) != '{') return fail(p, p->pos, "Behind the condition goes { ... }");
    n->b = deeper(p, block);
    if (!n->b) return NULL;
    n->e = p->pos;
    size_t save = p->pos;
    ws(p);
    if (!take_word(p, "else")) { p->pos = save; return n; }
    ws(p);
    n->else_ = true;
    if (word_at(p, p->pos, "if")) n->c = deeper(p, if_expr);
    else if (pk(p, 0) == '{') n->c = deeper(p, block);
    else return fail(p, p->pos, "Behind else goes { ... } or if");
    if (!n->c) return NULL;
    n->e = p->pos;
    return n;
}

static Nd *match_expr(LynParser *p) {
    size_t st = p->pos;
    p->pos += 5;
    ws(p);
    Nd *n = nd(p, N_MATCH, st);
    n->a = deeper(p, expr);
    if (!n->a) return NULL;
    ws(p);
    if (pk(p, 0) != '{') return fail(p, p->pos, "Behind the value goes { pattern => value }");
    p->pos++;
    for (;;) {
        ws(p);
        if (pk(p, 0) == ',') { p->pos++; continue; }
        if (pk(p, 0) == '}') { p->pos++; break; }
        if (p->pos >= p->end) return fail(p, st, "This match has no closing }");
        Nd *m = nd(p, N_ARM, p->pos);
        for (;;) {
            m->a = deeper(p, expr);
            if (!m->a) return NULL;
            lyn_nd_add(MEM(p), m, m->a);
            ws(p);
            if (pk(p, 0) != '|') break;
            p->pos++; /* A | B */
            ws(p);
        }
        if (take_word(p, "if")) { ws(p); m->c = deeper(p, expr); if (!m->c) return NULL; ws(p); }
        if (pk(p, 0) != '=' || pk(p, 1) != '>') return fail(p, p->pos, "Expected => behind the pattern");
        p->pos += 2;
        ws(p);
        m->b = deeper(p, expr);
        if (!m->b) return NULL;
        m->e = p->pos;
        lyn_nd_add(MEM(p), n, m);
    }
    n->e = p->pos;
    return n;
}

static Nd *primary(LynParser *p) {
    ws(p);
    size_t st = p->pos;
    char c = pk(p, 0);
    if (p->pos >= p->end) return fail(p, st, "A value is missing here");
    if (c == '"' || (c == '\\' && pk(p, 1) == '\\')) return text_lit(p);
    if (c == '\'') {
        size_t e = lyn_roc_skip(T(p), st, p->end);
        if (p->handler) return fail(p, st, "A text stands in \"...\"");
        if (e == st) return fail(p, st, "This character has no closing '");
        p->pos = e;
        Nd *n = nd(p, N_NUM, st);
        n->str = lyn_mem_text(MEM(p), T(p) + st, e - st);
        return n;
    }
    if (isdigit((unsigned char)c)) return number(p);
    if (c == '(') {
        p->pos++;
        Nd *n = nd(p, N_TUPLE, st);
        if (!items(p, n, ')')) return NULL;
        if (n->n == 1 && T(p)[lyn_roc_space(T(p), n->v[0]->e, p->end)] == ')') {
            Nd *x = n->v[0];
            x->paren = true;
            x->s = st; x->e = p->pos; /* the brackets belong to it: (a or b) and c isn't a or b and c */
            return x;
        }
        return n;
    }
    if (c == '[') { p->pos++; Nd *n = nd(p, N_LIST, st); return items(p, n, ']') ? n : NULL; }
    if (c == '{') return is_record(p) ? record(p) : deeper(p, block);
    if (c == '|') return lambda(p);
    if (c == '<' && lyn_starts_markup(T(p), st, p->end)) return deeper(p, lyn_parse_markup);
    if (c == '.' && pk(p, 1) == '.' && pk(p, 2) == '.') { p->pos += 3; Nd *n = nd(p, N_NONE, st); return n; }
    if (word_at(p, st, "if")) return if_expr(p);
    if (word_at(p, st, "match")) return match_expr(p);
    if (word_at(p, st, "return") || word_at(p, st, "crash") || word_at(p, st, "break") || word_at(p, st, "continue")) {
        Nd *n = nd(p, *(T(p) + st) == 'r' ? S_RETURN : T(p)[st + 1] == 'r' && c == 'c' ? S_CRASH : c == 'b' ? S_BREAK : S_CONTINUE, st);
        word(p);
        bl(p);
        if ((n->k == S_RETURN || n->k == S_CRASH) && p->pos < p->end && !strchr("}\n;,)", pk(p, 0))) { n->a = deeper(p, expr); if (!n->a) return NULL; }
        n->e = p->pos;
        return n;
    }
    if (isalpha((unsigned char)c) || c == '_' || c == '$') {
        const char *w = word(p);
        if (strcmp(w, "$") == 0) return fail(p, st, "A name is missing behind $");
        static const char *const NO[] = {"else", "for", "while", "var", "import", "function", "const", "let", "new", "async", "await", "typeof", NULL};
        for (int i = 0; NO[i]; i++) if (strcmp(NO[i], w) == 0 && (i < 5 || p->handler)) return fail(p, st, i < 5 ? "%s can't stand here" : "%s is JavaScript. Code of a handler is Roc: name = value, |x| ..., save!(x)", w);
        Nd *n = nd(p, isupper((unsigned char)*w) ? N_TAG : N_ID, st);
        n->str = w;
        return n;
    }
    if (c == '<') return fail(p, st, "Here goes a value or the start of a tag");
    if (c == '/' && (pk(p, 1) == '*' || pk(p, 1) == '/')) return fail(p, st, "A remark in Roc begins with # and goes to the end of the line. In markup write <!-- ... -->");
    return fail(p, st, "This can't be read: %c", c);
}

static Nd *postfix(LynParser *p) {
    Nd *x = primary(p);
    while (x && !p->bad) {
        size_t st = x->s, save = p->pos;
        if (pk(p, 0) == '(') {
            if (x->k == N_NUM || x->k == N_STR) break;
            p->pos++;
            Nd *n = nd(p, N_CALL, st);
            n->a = x;
            if (!items(p, n, ')')) return NULL;
            x = n;
            continue;
        }
        if (pk(p, 0) == '?' && pk(p, 1) != '?') { p->pos++; Nd *n = nd(p, N_TRY, st); n->a = x; x = n; continue; }
        if (pk(p, 0) == '[' && p->handler) return fail(p, p->pos, "An item of a list: at(list, 0)");
        ws(p); /* a chain goes on in the next line */
        if (pk(p, 0) == '.' && pk(p, 1) != '.' && !(save != p->pos && isdigit((unsigned char)pk(p, 1)))) {
            p->pos++;
            size_t at = p->pos;
            const char *w = word(p);
            if (!*w && isdigit((unsigned char)pk(p, 0))) { while (isdigit((unsigned char)pk(p, 0))) p->pos++; w = lyn_mem_text(MEM(p), T(p) + at, p->pos - at); }
            if (!*w) return fail(p, at, "A name is missing behind the point");
            Nd *n = nd(p, isupper((unsigned char)*w) && x->k == N_TAG ? N_TAG : N_MEMBER, st);
            if (n->k == N_TAG) n->str = lyn_mem_fmt(MEM(p), "%s.%s", x->str, w); /* Mod.Tag */
            else if (*w == '{') { }
            else { n->a = x; n->str = w; }
            x = n;
            continue;
        }
        p->pos = save;
        break;
    }
    return p->bad ? NULL : x;
}

static Nd *unary(LynParser *p) {
    ws(p);
    size_t st = p->pos;
    char c = pk(p, 0);
    if ((c == '!' && pk(p, 1) != '=') || (c == '-' && (isalnum((unsigned char)pk(p, 1)) || strchr("($_", pk(p, 1) ? pk(p, 1) : ' ')))) {
        p->pos++;
        Nd *a = deeper(p, unary);
        if (!a) return NULL;
        Nd *n = nd(p, c == '!' ? N_NOT : N_NEG, st);
        n->a = a;
        return n;
    }
    return postfix(p);
}

/* the operator at p->pos, with its rank; 0: none */
static int operator_at(LynParser *p, bool new_line, char *op) {
    static const struct { const char *t; int rank; } OP[] = {
        {"??", 9}, {"==", 4}, {"!=", 4}, {"<=", 5}, {">=", 5}, {"//", 8}, {"<", 5}, {">", 5}, {"+", 7}, {"-", 7}, {"*", 8}, {"/", 8}, {"%", 8}, {NULL, 0}};
    if (word_at(p, p->pos, "and")) { strcpy(op, "and"); return 3; }
    if (word_at(p, p->pos, "or")) { strcpy(op, "or"); return 2; }
    if (p->handler && ((pk(p, 0) == '&' && pk(p, 1) == '&') || (pk(p, 0) == '|' && pk(p, 1) == '|'))) { fail(p, p->pos, "Roc writes %s", pk(p, 0) == '&' ? "and" : "or"); return 0; }
    for (int i = 0; OP[i].t; i++) {
        size_t n = strlen(OP[i].t);
        if (strncmp(T(p) + p->pos, OP[i].t, n) != 0 || p->pos + n > p->end) continue;
        if (new_line && (*OP[i].t == '-' || *OP[i].t == '<') && n == 1 && pk(p, 1) != ' ') return 0; /* a new statement, or markup */
        strcpy(op, OP[i].t);
        return OP[i].rank;
    }
    return 0;
}

static Nd *binary(LynParser *p, int min) {
    Nd *a = deeper(p, unary);
    while (a && !p->bad) {
        size_t save = p->pos;
        bl(p);
        size_t same = p->pos;
        ws(p);
        char op[4];
        int r = operator_at(p, p->pos != same, op);
        if (p->bad) return NULL;
        if (!r || r < min) { p->pos = save; break; }
        p->pos += strlen(op);
        Nd *b = binary(p, r + 1);
        if (!b) return NULL;
        Nd *n = nd(p, !strcmp(op, "and") ? N_AND : !strcmp(op, "or") ? N_OR : !strcmp(op, "??") ? N_NULLISH : N_BIN, a->s);
        n->op = lyn_mem_text(MEM(p), op, strlen(op));
        n->a = a;
        n->b = b;
        a = n;
    }
    return p->bad ? NULL : a;
}

static Nd *expr(LynParser *p) {
    if (p->bad) return NULL;
    return binary(p, 0);
}

/* ================= Statements ================= */

static size_t line_end(const LynParser *p, size_t i) { while (i < p->end && T(p)[i] != '\n') { size_t j = lyn_roc_skip(T(p), i, p->end); i = j == i ? i + 1 : j; } return i; }

static Nd *statement(LynParser *p) {
    size_t st = p->pos;
    if (word_at(p, st, "for")) {
        p->pos += 3;
        Nd *n = nd(p, S_FOR, st);
        ws(p);
        n->a = deeper(p, postfix);
        if (!n->a) return NULL;
        ws(p);
        if (!take_word(p, "in")) return fail(p, p->pos, "Expected: for item in list { ... }");
        ws(p);
        n->b = deeper(p, expr);
        if (!n->b) return NULL;
        ws(p);
        if (pk(p, 0) != '{') return fail(p, p->pos, "Behind the list goes { ... }");
        n->c = deeper(p, block);
        if (!n->c) return NULL;
        n->e = p->pos;
        return n;
    }
    if (word_at(p, st, "while")) {
        p->pos += 5;
        Nd *n = nd(p, S_WHILE, st);
        ws(p);
        n->a = deeper(p, expr);
        if (!n->a) return NULL;
        ws(p);
        if (pk(p, 0) != '{') return fail(p, p->pos, "Behind the condition goes { ... }");
        n->c = deeper(p, block);
        if (!n->c) return NULL;
        n->e = p->pos;
        return n;
    }
    if (word_at(p, st, "expect")) { p->pos += 6; ws(p); Nd *n = nd(p, S_EXPECT, st); n->a = deeper(p, expr); if (!n->a) return NULL; n->e = p->pos; return n; }
    bool var = word_at(p, st, "var");
    if (var) { p->pos += 3; ws(p); }
    size_t at = p->pos;
    if (islower((unsigned char)pk(p, 0)) || pk(p, 0) == '_' || pk(p, 0) == '$') { /* name : Type */
        word(p);
        bl(p);
        if (pk(p, 0) == ':' && !p->handler) {
            p->pos = line_end(p, p->pos);
            for (;;) { /* a long type goes on in lines that are indented more or start with a closing one */
                size_t k = p->pos;
                while (k < p->end && isspace((unsigned char)T(p)[k])) k++;
                if (k < p->end && (strchr(",)}]", T(p)[k]) || strncmp(T(p) + k, "->", 2) == 0 || strncmp(T(p) + k, "=>", 2) == 0 || strncmp(T(p) + k, "where", 5) == 0)) p->pos = line_end(p, k); else break;
            }
            return nd(p, S_TYPE, st);
        }
        p->pos = at;
    }
    Nd *x = deeper(p, expr);
    if (!x) return NULL;
    size_t save = p->pos;
    ws(p);
    if (pk(p, 0) == '=' && pk(p, 1) != '=' && pk(p, 1) != '>') {
        p->pos++;
        Nd *n = nd(p, S_DEF, st);
        n->a = x;
        n->str = x->k == N_ID ? x->str : "";
        n->var = var;
        ws(p);
        n->b = deeper(p, expr);
        if (!n->b) return NULL;
        n->e = p->pos;
        return n;
    }
    if (p->handler && pk(p, 0) && strchr("+-*/", pk(p, 0)) && pk(p, 1) == '=') return fail(p, p->pos, "Roc has no %c=. Write %s = %s %c ...", pk(p, 0), x->str, x->str, pk(p, 0));
    if (var) return fail(p, st, "Expected: var $name = value");
    p->pos = save;
    if (x->k == S_RETURN || x->k == S_BREAK || x->k == S_CONTINUE || x->k == S_CRASH) return x;
    Nd *n = lyn_nd(MEM(p), S_EXPR, x->s, p->pos);
    n->a = x;
    return n;
}

static bool statements(LynParser *p, Nd *n, char close) {
    for (;;) {
        ws(p);
        while (pk(p, 0) == ';' && p->handler) { p->pos++; ws(p); }
        if (p->pos >= p->end || pk(p, 0) == close) return true;
        size_t at = p->pos;
        Nd *x = deeper(p, statement);
        if (!x) return false;
        lyn_nd_add(MEM(p), n, x);
        size_t e = p->pos;
        ws(p);
        if (pk(p, 0) == close || p->pos >= p->end) return true;
        bool line = false;
        for (size_t i = e; i < p->pos; i++) line = line || T(p)[i] == '\n';
        if (pk(p, 0) == ';' && !p->handler) { fail(p, p->pos, "Roc ends a statement with the line, not with ;"); return false; }
        if (!line && pk(p, 0) != ';' && T(p)[e - 1] != '}') { fail(p, p->pos, "This doesn't belong here"); return false; }
        if (p->pos == at) return false;
    }
}

static Nd *block(LynParser *p) {
    size_t st = p->pos++;
    Nd *n = nd(p, N_BLOCK, st);
    if (!statements(p, n, '}')) return NULL;
    if (pk(p, 0) != '}') return fail(p, st, "This { is never closed");
    p->pos++;
    n->e = p->pos;
    return n;
}

Nd *lyn_parse_value(LynParser *p) {
    Nd *x = expr(p);
    if (!x) return NULL;
    ws(p);
    if (p->pos < p->end) return fail(p, p->pos, "This doesn't belong here");
    return x;
}

/* ================= Markup ================= */

static const struct { const char *name; unsigned code; } ENT[] = {
    {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 160}, {"iexcl", 161}, {"cent", 162}, {"pound", 163}, {"yen", 165},
    {"sect", 167}, {"copy", 169}, {"laquo", 171}, {"reg", 174}, {"deg", 176}, {"plusmn", 177}, {"sup2", 178}, {"sup3", 179}, {"micro", 181}, {"para", 182},
    {"middot", 183}, {"raquo", 187}, {"frac14", 188}, {"frac12", 189}, {"frac34", 190}, {"iquest", 191}, {"times", 215}, {"divide", 247}, {"ndash", 8211}, {"mdash", 8212},
    {"lsquo", 8216}, {"rsquo", 8217}, {"sbquo", 8218}, {"ldquo", 8220}, {"rdquo", 8221}, {"bdquo", 8222}, {"bull", 8226}, {"hellip", 8230}, {"prime", 8242}, {"euro", 8364},
    {"trade", 8482}, {"larr", 8592}, {"uarr", 8593}, {"rarr", 8594}, {"darr", 8595}, {"harr", 8596}, {"minus", 8722}, {"infin", 8734}, {"asymp", 8776}, {"ne", 8800},
    {"le", 8804}, {"ge", 8805}, {"check", 10003}, {"ensp", 8194}, {"emsp", 8195}, {"thinsp", 8201}, {"zwnj", 8204}, {"zwj", 8205}, {"shy", 173}, {NULL, 0}};

/* &amp; and the like become their character; an & that starts nothing stays */
static bool entities(LynParser *p, size_t from, size_t to, LynBuf *b) {
    const char *t = T(p);
    for (size_t i = from; i < to; i++) {
        if (t[i] == '\0') { fail(p, i, "There is a character here that can't be in markup"); return false; }
        if (t[i] != '&') { lynbuf_putc(b, t[i]); continue; }
        size_t j = i + 1;
        while (j < to && j - i < 12 && (isalnum((unsigned char)t[j]) || t[j] == '#')) j++;
        if (j >= to || t[j] != ';' || j == i + 1) { lynbuf_putc(b, '&'); continue; }
        char name[16];
        snprintf(name, sizeof(name), "%.*s", (int)(j - i - 1), t + i + 1);
        unsigned long c = 0;
        char *end = NULL;
        if (name[0] == '#') { c = name[1] == 'x' || name[1] == 'X' ? strtoul(name + 2, &end, 16) : strtoul(name + 1, &end, 10); if (*end || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) c = 0; }
        else for (int k = 0; ENT[k].name; k++) if (strcmp(ENT[k].name, name) == 0) c = ENT[k].code;
        if (!c) { fail(p, i, "&%s; isn't known here. Write the character itself", name); return false; }
        put_utf8(b, c);
        i = j;
    }
    return true;
}

/* Text between tags: the line ends and the white space around them go, as in JSX everywhere */
static Nd *markup_text(LynParser *p, size_t from, size_t to) {
    const char *t = T(p);
    LynBuf out; lynbuf_init(&out);
    size_t ls = from;
    bool first = true, any = false;
    while (ls <= to) {
        size_t le = ls;
        while (le < to && t[le] != '\n') le++;
        bool last = le >= to;
        size_t a = ls, b = le;
        if (!first) while (a < b && isspace((unsigned char)t[a])) a++;
        if (!last) while (b > a && isspace((unsigned char)t[b - 1])) b--;
        if (b > a) {
            if (any) lynbuf_putc(&out, ' ');
            if (!entities(p, a, b, &out)) { lynbuf_free(&out); return NULL; }
            any = true;
        }
        first = false;
        if (last) break;
        ls = le + 1;
    }
    Nd *n = NULL;
    if (out.len) {
        n = lyn_nd(MEM(p), N_TEXT, from, to);
        n->str = lyn_mem_text(MEM(p), out.data, out.len);
    }
    lynbuf_free(&out);
    return n;
}

static void tag_ws(LynParser *p) { while (isspace((unsigned char)pk(p, 0))) p->pos++; }

static const char *tag_name(LynParser *p) {
    size_t st = p->pos;
    while (lyn_word_char(pk(p, 0)) || (p->pos > st && (pk(p, 0) == '-' || pk(p, 0) == ':' || pk(p, 0) == '.'))) p->pos++;
    return lyn_mem_text(MEM(p), T(p) + st, p->pos - st);
}

/* At '{': the braces with a value in them; *empty when there is only a comment */
static Nd *braces(LynParser *p, bool *empty) {
    size_t st = p->pos++;
    ws(p);
    *empty = pk(p, 0) == '}' && p->pos < p->end;
    if (*empty) { p->pos++; return NULL; }
    if (p->pos >= p->end) return fail(p, st, "This { has no closing }");
    Nd *x = deeper(p, expr);
    if (!x) return NULL;
    ws(p);
    if (pk(p, 0) == ';') return fail(p, p->pos, "One value goes here. For several steps write || { ... }");
    if (pk(p, 0) != '}') return fail(p, p->pos < p->end ? p->pos : st, p->pos < p->end ? "This doesn't belong here: expected }" : "This { has no closing }");
    p->pos++;
    return x;
}

static bool attributes(LynParser *p, Nd *n) {
    bool comp = isupper((unsigned char)n->str[0]);
    for (;;) {
        tag_ws(p);
        size_t at = p->pos;
        char c = pk(p, 0);
        if (p->pos >= p->end) { fail(p, n->s, "The tag <%s has no closing >", n->str); return false; }
        if (c == '>' || (c == '/' && pk(p, 1) == '>')) return true;
        if (c == '{') { fail(p, at, "Write the attributes one by one: name={value}"); return false; }
        const char *name = tag_name(p);
        if (!*name) { fail(p, at, "This doesn't belong in the tag <%s>", n->str); return false; }
        Nd *a = lyn_nd(MEM(p), N_ATTR, at, p->pos);
        a->str = strcmp(name, "className") == 0 ? "class" : strcmp(name, "htmlFor") == 0 ? "for" : name;
        if (strncmp(name, "on", 2) == 0 && islower((unsigned char)name[2]) && !comp) {
            fail(p, at, "%s is an event of HTML, which runs text as code. Write on%c%s={|| ...}", name, toupper((unsigned char)name[2]), name + 3); return false;
        }
        if (!comp && lyn_strcasecmp(name, "srcdoc") == 0) { fail(p, at, "srcdoc isn't possible: it is a whole page inside an attribute"); return false; }
        for (int i = 0; i < n->nattr; i++) if (strcmp(n->attr[i]->str, a->str) == 0) { fail(p, at, "The attribute %s is here twice", a->str); return false; }
        size_t save = p->pos;
        tag_ws(p);
        if (pk(p, 0) != '=') p->pos = save;
        else {
            p->pos++;
            tag_ws(p);
            char q = pk(p, 0);
            size_t vs = p->pos + 1;
            if (q == '"' || q == '\'') {
                for (p->pos++; p->pos < p->end && pk(p, 0) != q; p->pos++) { }
                if (p->pos >= p->end) { fail(p, vs - 1, "The value of %s has no closing %c", name, q); return false; }
                LynBuf b; lynbuf_init(&b);
                bool ok = entities(p, vs, p->pos, &b);
                a->a = lyn_nd(MEM(p), N_STR, vs, p->pos);
                a->a->str = lyn_mem_text(MEM(p), b.data ? b.data : "", b.len);
                lynbuf_free(&b);
                if (!ok) return false;
                p->pos++;
            } else if (q == '{') {
                bool empty = false;
                bool h = p->handler;
                p->handler = strncmp(name, "on", 2) == 0 && isupper((unsigned char)name[2]);
                a->a = braces(p, &empty);
                p->handler = h;
                if (empty) fail(p, vs - 1, "%s has no value", name);
                if (!a->a) return false;
            } else { fail(p, p->pos, "The value of %s goes in \"...\" or {...}", name); return false; }
        }
        a->e = p->pos;
        add(MEM(p), &n->attr, &n->nattr, &n->cattr, a);
    }
}

static bool children(LynParser *p, Nd *n) {
    const char *t = T(p);
    size_t ts = p->pos;
    const char *what = n->k == N_FRAG ? "" : n->str;
    bool raw = strcmp(what, "script") == 0 || strcmp(what, "style") == 0;
    for (;;) {
        while (p->pos < p->end && pk(p, 0) != '<' && pk(p, 0) != '{' && (raw || pk(p, 0) != '}')) p->pos++;
        if (p->pos < p->end && pk(p, 0) == '}') { fail(p, p->pos, "A } in text is written as {\"}\"}"); return false; }
        if (p->pos > ts) {
            Nd *x = markup_text(p, ts, p->pos);
            if (p->bad) return false;
            if (x) lyn_nd_add(MEM(p), n, x);
        }
        if (p->pos >= p->end) { fail(p, n->s, "<%s> has no closing </%s>", what, what); return false; }
        size_t at = p->pos;
        if (pk(p, 0) == '{') {
            bool empty = false;
            Nd *x = braces(p, &empty);
            if (p->bad) return false;
            if (x) {
                Nd *h = lyn_nd(MEM(p), N_HOLE, at, p->pos);
                h->a = x;
                lyn_nd_add(MEM(p), n, h);
            }
        } else if (pk(p, 1) == '/') {
            p->pos += 2;
            const char *name = tag_name(p);
            tag_ws(p);
            if (pk(p, 0) != '>') { fail(p, at, "This closing tag has no >"); return false; }
            if (strcmp(name, what) != 0) { fail(p, at, "</%s> stands here, and <%s> of line %d is still open", name, what, lyn_src_line(p->src, n->s)); return false; }
            p->pos++;
            return true;
        } else if (p->end - p->pos >= 4 && memcmp(t + p->pos, "<!--", 4) == 0) {
            for (p->pos += 4; p->pos + 2 < p->end && memcmp(t + p->pos, "-->", 3) != 0; p->pos++) { }
            if (p->pos + 2 >= p->end) { fail(p, at, "This comment has no closing -->"); return false; }
            p->pos += 3;
        } else if (isalpha((unsigned char)pk(p, 1)) || pk(p, 1) == '>' || pk(p, 1) == '_') {
            Nd *x = deeper(p, lyn_parse_markup);
            if (!x) return false;
            lyn_nd_add(MEM(p), n, x);
        } else { fail(p, at, "A < in text is written as &lt;"); return false; }
        ts = p->pos;
    }
}

static Nd *lyn_parse_markup(LynParser *p) {
    if (p->bad) return NULL;
    size_t st = p->pos;
    if (pk(p, 0) != '<') return fail(p, st, "Markup starts with <");
    p->pos++;
    Nd *n = lyn_nd(MEM(p), N_JSX, st, st);
    if (pk(p, 0) == '>') { p->pos++; n->k = N_FRAG; if (!children(p, n)) return NULL; n->e = p->pos; return n; }
    n->str = tag_name(p);
    if (!*n->str) return fail(p, st, "Here goes the name of a tag");
    if (!attributes(p, n)) return NULL;
    bool comp = isupper((unsigned char)n->str[0]);
    if (pk(p, 0) == '/') { p->pos += 2; n->e = p->pos; return n; }
    p->pos++;
    if (!comp && lyn_is_void_element(n->str)) { n->e = p->pos; return n; }
    if (!children(p, n)) return NULL;
    n->e = p->pos;
    return n;
}
