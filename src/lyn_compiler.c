/* A .lynroc file is Roc with markup in the components. This file reads what stands outside of the bodies:
 * definitions, their types, annotations (# @Auth); it finds out what each name means across the files of an app, and
 * writes the Roc modules and the app that calls them. Functions with markup are the work of lyn_component.c;
 * everything else goes to the compiler of Roc as it is. */
#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "lyn_compiler.h"
#include "lyn_sandbox.h"
#include "lyn_cron.h"
#include "lyn_html.h"
#include "lyn_module.h"
#include "lyn_project.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *g_root; /* folder of the app while its files are read */
static char g_pages[PATH_MAX]; /* its folder of pages: the first component of a file there has an address */
void lyn_compiler_pages(const char *dir) { snprintf(g_pages, sizeof(g_pages), "%s", dir ? dir : ""); }

static bool is_page_file(const char *path) {
    size_t n = strlen(g_pages);
    return n && strncmp(path, g_pages, n) == 0 && path[n] == '/';
}

/* Names a module of an app can't have */
static const char *const PLATFORM[] = {"Lyn", "Val", "Html", "Lx", "State", "Db", "Auth", "Http", "Live", "Cache", "Queue", "Mail", "Storage", "LynCrypto", "Env", "Host",
    "Str", "List", "Dict", "Set", "Try", "Bool", "Box", "Num", "Iter", "Builtin", "Json", "Crypto", "Main", "App",
    "U8", "U16", "U32", "U64", "U128", "I8", "I16", "I32", "I64", "I128", "F32", "F64", "Dec", "Numeral", NULL};
static const int IMPORTED = 15; /* the first ones are imported in every module */
static bool in_list(const char *const *l, const char *w) { for (; *l; l++) if (strcmp(*l, w) == 0) return true; return false; }

/* ================= The compiler of Roc ================= */

const char *lyn_roc_bin(void) {
    const char *env = getenv("LYN_ROC");
    return env && *env ? env : "roc";
}

static const char *g_reads_only; /* the one folder of files that aren't the system's or the compiler's */
void lyn_tool_reads_only(const char *dir) { g_reads_only = dir; }

/* Without a shell in between; everything it says goes to out */
bool lyn_run_tool(const char *dir, char *const argv[], LynBuf *out) {
    int fd[2];
    if (pipe(fd) != 0) return false;
    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); return false; }
    if (pid == 0) {
        setenv("LC_ALL", "C", 1);
        close(fd[0]);
        dup2(fd[1], STDOUT_FILENO);
        dup2(fd[1], STDERR_FILENO);
        close(fd[1]);
        if (dir && chdir(dir) != 0) { fprintf(stderr, "%s can't be opened\n", dir); _exit(127); }
        char why[300] = "";
        if (g_reads_only && !lyn_sandbox_compiler(g_reads_only, argv[0], why, sizeof(why))) { fprintf(stderr, "The compiler can't be kept to its folder: %s\n", why); _exit(127); }
        execvp(argv[0], argv);
        fprintf(stderr, "%s can't be started. Install Roc (docs/getting-started.md), or name it in LYN_ROC\n", argv[0]);
        _exit(127);
    }
    close(fd[1]);
    char buf[4096];
    ssize_t n;
    while ((n = read(fd[0], buf, sizeof(buf))) > 0 || (n < 0 && errno == EINTR)) if (n > 0 && out) lynbuf_append(out, buf, (size_t)n);
    close(fd[0]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) { }
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

/* ================= Annotations ================= */

enum { A_COMP = 1, A_FN = 2, A_FILE = 4 };
typedef struct {
    const char *name;
    int         on, min, max;   /* values in brackets */
    char        arg;            /* 's' text, 'i' whole numbers above 0, 'e' GET, "/path" */
    const char *keys;           /* key="text" that it takes, between blanks */
    const char *example;
} AnnSpec;

static const AnnSpec ANN[] = {
    {"Module", A_FILE, 1, 1, 'n', NULL, "@Module(Shop)"},
    {"Page", A_COMP, 1, 1, 's', NULL, "@Page(\"/products/{sku}\")"},
    {"Layout", A_COMP, 0, 0, 0, NULL, "@Layout"},
    {"NoLayout", A_COMP, 0, 0, 0, NULL, "@NoLayout"},
    {"NotFound", A_COMP, 0, 0, 0, NULL, "@NotFound"},
    {"Public", A_FN, 0, 0, 0, NULL, "@Public"},
    {"Auth", A_COMP | A_FN, 0, 16, 's', NULL, "@Auth or @Auth(\"admin\")"},
    {"Permission", A_COMP | A_FN, 1, 1, 's', " group label ", "@Permission(\"loans.approve\")"},
    {"RateLimit", A_COMP | A_FN, 2, 2, 'i', NULL, "@RateLimit(10, 60): 10 times in 60 seconds"},
    {"Rpc", A_FN, 0, 1, 's', NULL, "@Rpc"},
    {"Admin", A_FN, 0, 0, 0, " group type renderer kind title label description icon order groupOrder confirm danger submitLabel ability columns fields autoLoad hidden ", "@Admin(title=\"Members\", type=\"table\", group=\"People\")"},
    {"Schedule", A_FN, 1, 1, 's', NULL, "@Schedule(\"30 8 * * 1-5\")"},
    {"Job", A_FN, 1, 1, 's', NULL, "@Job(\"send_digest\")"},
    {"Route", A_FN, 2, 2, 'e', NULL, "@Route(\"GET\", \"/api/health\")"},
    {"Init", A_FN, 0, 0, 0, NULL, "@Init"},
    {NULL, 0, 0, 0, 0, NULL, NULL}};

static const AnnSpec *ann_spec(const char *name) {
    for (int i = 0; ANN[i].name; i++) if (strcmp(ANN[i].name, name) == 0) return &ANN[i];
    return NULL;
}

static const char *ann_near(const char *name) {
    static const char *const other[][2] = {
        {"Server", "Public, @Auth or @Permission"}, {"Guard", "Auth"}, {"Authenticated", "Auth"}, {"Login", "Auth"},
        {"Role", "Auth"}, {"Roles", "Auth"}, {"Can", "Permission"}, {"Throttle", "RateLimit"}, {"Middleware", "Auth or @Permission"},
        {"Cron", "Schedule"}, {"Endpoint", "Route"}, {"Scheduled", "Schedule"}, {"Namespace", "Module"}, {NULL, NULL}};
    for (int i = 0; other[i][0]; i++) if (lyn_strcasecmp(other[i][0], name) == 0) return other[i][1];
    const char *best = NULL;
    int d = strlen(name) <= 4 ? 2 : 3;
    for (int i = 0; ANN[i].name; i++) {
        int x = lyn_edit_distance(name, ANN[i].name);
        if (x < d) { d = x; best = ANN[i].name; }
    }
    return best;
}

/* words of documentation comments, which aren't ours */
static bool doc_word(const char *w) {
    static const char *const D[] = {"param", "return", "returns", "brief", "file", "note", "see", "todo", "author", "since", "deprecated", "example", "code", "endcode", "link", "version", "date", "warning", "details", NULL};
    for (int i = 0; D[i]; i++) if (strcmp(D[i], w) == 0) return true;
    return false;
}

static bool name_at(const char *t, size_t i, size_t e, char *out, size_t cap) {
    if (t[i] != '@' || (i && (lyn_word_char(t[i - 1]) || t[i - 1] == '.'))) return false;
    size_t j = i + 1;
    while (j < e && t[j] == ' ') j++;
    size_t st = j;
    while (j < e && lyn_word_char(t[j])) j++;
    if (j == st || j - st >= cap || (j + 1 < e && t[j] == '.' && isalpha((unsigned char)t[j + 1]))) return false;
    memcpy(out, t + st, j - st);
    out[j - st] = '\0';
    return true;
}

typedef struct { const LynSrc *s; size_t p, e; } Cur;
static void ws(Cur *c) { while (c->p < c->e && isspace((unsigned char)c->s->text[c->p])) c->p++; }
static char at(Cur *c) { return c->p < c->e ? c->s->text[c->p] : '\0'; }

static LynVal *ann_value(Cur *c, bool *quoted) {
    ws(c);
    *quoted = at(c) == '"' || at(c) == '\'';
    size_t st = c->p;
    if (*quoted) {
        char q = at(c);
        st = ++c->p;
        while (c->p < c->e && at(c) != q) c->p++;
        if (at(c) != q) return NULL;
        return lyn_strn(c->s->text + st, c->p++ - st);
    }
    while (c->p < c->e && (lyn_word_char(at(c)) || at(c) == '-')) c->p++;
    if (c->p == st) return NULL;
    char *w = lyn_strndup(c->s->text + st, c->p - st), *end;
    long long n = strtoll(w, &end, 10);
    LynVal *v = !*end && strlen(w) < 18 ? lyn_int(n) : strcmp(w, "true") == 0 || strcmp(w, "false") == 0 ? lyn_bool(*w == 't') : lyn_str(w);
    free(w);
    return v;
}

static LynVal *ann_args(Cur *c, const AnnSpec *a, char *why, size_t cap) {
    LynVal *val = lyn_obj(), *args = lyn_arr();
    lyn_obj_set(val, "_args", args);
    c->p++;
    ws(c);
    while (at(c) && at(c) != ')') {
        size_t st = c->p, e = st;
        while (e < c->e && lyn_word_char(c->s->text[e])) e++;
        size_t eq = e;
        while (eq < c->e && c->s->text[eq] == ' ') eq++;
        bool quoted;
        if (e > st && eq < c->e && c->s->text[eq] == '=') {
            char k[40], look[44];
            snprintf(k, sizeof(k), "%.*s", (int)(e - st < 38 ? e - st : 38), c->s->text + st);
            snprintf(look, sizeof(look), " %s ", k);
            if (!a->keys || !strstr(a->keys, look)) { snprintf(why, cap, "it has no %s=", k); goto bad; }
            if (lyn_obj_has(val, k)) { snprintf(why, cap, "%s= is here twice", k); goto bad; }
            c->p = eq + 1;
            LynVal *v = ann_value(c, &quoted);
            bool num = strcmp(k, "order") == 0 || strcmp(k, "groupOrder") == 0;
            bool yes = strcmp(k, "danger") == 0 || strcmp(k, "autoLoad") == 0 || strcmp(k, "hidden") == 0;
            if (!v || (num ? v->type != LYN_INT : yes ? v->type != LYN_BOOL : !quoted)) { lyn_free(v); snprintf(why, cap, num ? "%s= takes a whole number" : yes ? "%s= takes true or false" : "%s= takes text in quotes", k); goto bad; }
            if (strcmp(k, "type") == 0 || strcmp(k, "renderer") == 0 || strcmp(k, "kind") == 0) {
                static const char *const R[] = {"stats", "table", "chart", "log", "detail", "form", "action", "import", "custom", "cards", "timeline", "kv", "json", "markdown", "html", NULL};
                bool ok = false;
                for (int i = 0; R[i]; i++) ok = ok || strcmp(R[i], lyn_as_str(v, "")) == 0;
                if (!ok) { snprintf(why, cap, "there is no %s \"%s\"", k, lyn_as_str(v, "")); lyn_free(v); goto bad; }
            }
            if (strcmp(k, "fields") == 0) { /* fields='{"role": {"options": ["admin", "member"]}}' */
                LynVal *f = lyn_json_parse(lyn_as_str(v, ""), NULL, 0);
                bool ok = f && f->type == LYN_OBJ;
                for (size_t i = 0; ok && i < f->u.o.len; i++) ok = f->u.o.entries[i].val->type == LYN_OBJ;
                lyn_free(v);
                if (!ok) { lyn_free(f); snprintf(why, cap, "fields= takes JSON in single quotes: fields='{\"role\": {\"label\": \"Role\"}}'"); goto bad; }
                v = f;
            }
            lyn_obj_set(val, k, v);
        } else {
            LynVal *v = ann_value(c, &quoted);
            bool ok = v && (a->arg == 'i' ? v->type == LYN_INT && v->u.i > 0 && v->u.i < 1000000000 : v->type == LYN_STR && v->u.s.len > 0 && (quoted || a->arg == 'e' || a->arg == 'n'));
            if (!ok) { lyn_free(v); snprintf(why, cap, !a->max ? "it takes no such value" : a->arg == 'i' ? "it takes whole numbers above 0" : "its value isn't text in quotes"); goto bad; }
            lyn_arr_push(args, v);
        }
        ws(c);
        if (at(c) != ',') break;
        c->p++;
        ws(c);
    }
    if (at(c) != ')') { snprintf(why, cap, "the closing bracket is missing"); goto bad; }
    c->p++;
    int n = (int)lyn_arr_len(args);
    if (n < a->min || n > a->max) { snprintf(why, cap, "it takes %d value%s", a->min, a->min == 1 ? "" : "s"); goto bad; }
    const char *a0 = lyn_as_str(lyn_arr_get(args, 0), "");
    if (a->arg == 'e') {
        static const char *const M[] = {"GET", "POST", "PUT", "PATCH", "DELETE", NULL};
        bool ok = false;
        for (int i = 0; M[i]; i++) ok = ok || strcmp(M[i], a0) == 0;
        if (!ok || lyn_as_str(lyn_arr_get(args, 1), "")[0] != '/') { snprintf(why, cap, "it takes a method and a path that starts with /"); goto bad; }
    }
    if (strcmp(a->name, "Page") == 0 && *a0 != '/') { snprintf(why, cap, "the path starts with /"); goto bad; }
    if (strcmp(a->name, "Module") == 0) {
        bool ok = isupper((unsigned char)*a0);
        for (const char *p = a0; *p; p++) ok = ok && isalnum((unsigned char)*p);
        if (!ok || in_list(PLATFORM, a0)) { snprintf(why, cap, ok ? "%s is a module of Lyn or Roc" : "a module name is letters and digits, the first one big", a0); goto bad; }
    }
    return val;
bad:
    lyn_free(val);
    return NULL;
}

/* Annotations between other words: they do nothing, and a page that lost its @Auth would be open */
static void annotations_in_text(const LynSrc *src, size_t s, size_t e) {
    char name[64];
    for (size_t i = s; i < e; i++) {
        if (!name_at(src->text, i, e, name, sizeof(name)) || doc_word(name)) continue;
        if (ann_spec(name)) { lyn_src_error(src, i, "ANNOTATION", "@%s in the middle of a comment does nothing. Put it in a comment of its own (# @%s), or write it without the @", name, name); return; }
    }
}

/* The text of one comment. into: what the annotations are for. */
static void read_annotations(LynModule *m, size_t s, size_t e, bool file_level, LynVal *into) {
    const LynSrc *src = &m->src;
    Cur c = {src, s, e};
    while (c.p < c.e && (at(&c) == '#' || isspace((unsigned char)at(&c)))) c.p++;
    char name[64];
    if (at(&c) != '@') {
        annotations_in_text(src, s, e);
        return;
    }
    while (at(&c) == '@') {
        size_t pos = c.p;
        if (!name_at(src->text, c.p, e, name, sizeof(name))) { lyn_src_error(src, pos, "ANNOTATION", "This annotation can't be read. Write it as # @Name or # @Name(\"value\")"); return; }
        if (doc_word(name)) { annotations_in_text(src, pos, e); return; } /* @param ... and what else is in it */
        c.p++;
        if (at(&c) == ' ') { lyn_src_error(src, pos, "ANNOTATION", "Write @%s without a space after the @", name); return; }
        c.p += strlen(name);
        const AnnSpec *a = ann_spec(name);
        if (!a) {
            const char *near = ann_near(name);
            lyn_src_error(src, pos, "ANNOTATION", "There is no annotation @%s%s%s%s", name, near ? ". Did you mean @" : "", near ? near : "", near ? "?" : "");
            return;
        }
        size_t save = c.p;
        ws(&c);
        char why[200] = "";
        LynVal *val = NULL;
        if (at(&c) == '(') { if (a->max || a->keys) val = ann_args(&c, a, why, sizeof(why)); else snprintf(why, sizeof(why), "it takes no values"); }
        else {
            c.p = save;
            if (a->min) snprintf(why, sizeof(why), "it needs a value");
            else { val = lyn_obj(); lyn_obj_set(val, "_args", lyn_arr()); }
        }
        if (!val) { lyn_src_error(src, pos, "ANNOTATION", "@%s: %s. Example: %s", name, why, a->example); return; }
        if (!into) { lyn_src_error(src, pos, "ANNOTATION", "@%s does nothing here. It goes in a comment above the function it is for", name); lyn_free(val); return; }
        lyn_obj_set_int(val, "_pos", (int64_t)pos);
        if (a->on == A_FILE) {
            if (!file_level) { lyn_src_error(src, pos, "ANNOTATION", "@%s is for the whole file: put it above the first function", name); lyn_free(val); return; }
            if (*m->name) lyn_src_error(src, pos, "ANNOTATION", "@%s is here twice", name);
            else { const char *t = lyn_as_str(lyn_arr_get(lyn_obj_get(val, "_args"), 0), ""); m->name = lyn_mem_text(src->mem, t, strlen(t)); }
            lyn_free(val);
        } else if (lyn_obj_has(into, name)) { lyn_src_error(src, pos, "ANNOTATION", "@%s is here twice", name); lyn_free(val); return; }
        else lyn_obj_set(into, name, val);
        while (at(&c) == ',' || isspace((unsigned char)at(&c))) c.p++;
    }
    if (at(&c)) lyn_src_error(src, c.p, "ANNOTATION", "Only annotations can be in this comment. Put the text in a comment of its own");
}


/* ================= Reading one file ================= */

static LynDecl *new_decl(LynModule *m, int kind, size_t s, int *cap) {
    if (m->nd == *cap) {
        *cap = *cap ? *cap * 2 : 16;
        LynDecl *d = (LynDecl *)lyn_mem(m->src.mem, (size_t)*cap * sizeof(LynDecl));
        if (m->nd) memcpy(d, m->d, (size_t)m->nd * sizeof(LynDecl));
        m->d = d;
    }
    LynDecl *d = &m->d[m->nd++];
    memset(d, 0, sizeof(*d));
    d->kind = kind; d->s = s; d->name = d->shown = d->qname = d->wire = d->ret = d->doc = "";
    return d;
}

/* Annotations that aren't above a function */
static LynVal *unused(LynModule *m, LynVal *anns, const char *why) {
    for (size_t k = 0; k < anns->u.o.len; k++)
        lyn_src_error(&m->src, (size_t)lyn_obj_get_int(anns->u.o.entries[k].val, "_pos", 0), "ANNOTATION", "@%s does nothing here%s", anns->u.o.entries[k].key, why);
    lyn_free(anns);
    return lyn_obj();
}
static const char *const NOT_ABOVE = ". It goes in a comment above the function it is for";

static size_t end_of_line(const char *t, size_t i, size_t n) { while (i < n && t[i] != '\n') i++; return i; }

/* What starts at i goes on to the line before the next one that starts in the first column with a letter or #. Lines that
 * start there with something else, like ) or <p>, belong to it. */
static size_t end_of_item(const char *t, size_t i, size_t n) {
    size_t e = end_of_line(t, i, n);
    for (size_t k = e; k < n;) {
        size_t l = k + 1, le = end_of_line(t, l, n), x = l;
        while (x < le && isspace((unsigned char)t[x])) x++;
        if (x < le) { if (x == l && (isalpha((unsigned char)t[l]) || strchr("_#$", t[l]))) break; e = le; }
        k = le;
    }
    while (e > i && isspace((unsigned char)t[e - 1])) e--;
    return e;
}

static const char *text_of(LynModule *m, size_t s, size_t e) {
    const char *t = m->src.text;
    while (s < e && isspace((unsigned char)t[s])) s++;
    while (e > s && isspace((unsigned char)t[e - 1])) e--;
    char *o = lyn_mem_text(m->src.mem, t + s, e - s);
    for (char *p = o; *p; p++) if (isspace((unsigned char)*p)) *p = ' ';
    return o;
}

/* "Str, I64 => Val" */
static void read_type(LynModule *m, LynDecl *d, size_t s, size_t e) {
    const char *t = m->src.text;
    const char **l = (const char **)lyn_mem(m->src.mem, 24 * sizeof(char *));
    int n = 0;
    size_t from = s;
    for (size_t i = s; i < e;) {
        size_t j = lyn_roc_skip(t, i, e);
        if (j != i) { i = j; continue; }
        if (strchr("([{", t[i])) { i = lyn_roc_match(t, i, e) + 1; continue; }
        bool arrow = i + 1 < e && (t[i] == '-' || t[i] == '=') && t[i + 1] == '>';
        if (t[i] == ',' || arrow) {
            if (n < 24) l[n++] = text_of(m, from, i);
            i += arrow ? 2 : 1;
            from = i;
            if (arrow) { const char *r = text_of(m, from, e), *w = strstr(r, " where "); d->ret = w ? lyn_mem_text(m->src.mem, r, (size_t)(w - r)) : r; break; }
            continue;
        }
        i++;
    }
    d->typed = true;
    d->types = l;
    d->ntypes = n == 1 && strcmp(l[0], "{}") == 0 ? 0 : n;
    if (!*d->ret) { d->ret = text_of(m, s, e); d->ntypes = -1; }
}

/* Is there markup in the value, or state? A < before a letter that has no space behind it and nothing before it that
 * could be compared */
static bool wants_component(const char *t, size_t s, size_t e) {
    for (size_t i = s; i < e;) {
        size_t j = lyn_roc_skip(t, i, e);
        if (j != i) { i = j; continue; }
        if (t[i] == '<' && lyn_starts_markup(t, i, e)) {
            size_t b = i;
            while (b > s && (t[b - 1] == ' ' || t[b - 1] == '\t')) b--;
            if (b == i && b > s && (lyn_word_char(t[b - 1]) || t[b - 1] == ')')) { i++; continue; } /* a<b */
            return true;
        }
        if (strncmp(t + i, "State.", 6) == 0 && (i == s || !lyn_word_char(t[i - 1]))) return true;
        i++;
    }
    return false;
}

/* The text of the comment line [s, e), or "" for one with annotations or a rule of dashes */
static const char *doc_line(LynModule *m, size_t s, size_t e) {
    const char *t = m->src.text;
    while (s < e && (strchr("#-=*", t[s]) || isspace((unsigned char)t[s]))) s++;
    if (s >= e || t[s] == '@') return "";
    while (e > s && (strchr("-=*", t[e - 1]) || isspace((unsigned char)t[e - 1]))) e--;
    return lyn_mem_text(m->src.mem, t + s, e - s);
}

static void read_module(LynModule *m) {
    const char *t = m->src.text;
    size_t n = m->src.len, i = 0;
    int cap = 0;
    bool first = true;
    LynVal *anns = lyn_obj();
    if (n >= 3 && memcmp(t, "\xEF\xBB\xBF", 3) == 0) i = 3;
    size_t type_s = 0, type_at = 0, type_e = 0;
    const char *type_of = NULL, *doc = "";
    while (i < n) {
        if (isspace((unsigned char)t[i])) {
            size_t le = end_of_line(t, i, n), x = i;
            while (x < le && isspace((unsigned char)t[x])) x++;
            if (x < le && t[x] != '#') { lyn_src_error(&m->src, x, "SYNTAX", "This line is indented and belongs to nothing above it"); break; }
            if (x >= le && (i == 0 || t[i - 1] == '\n')) doc = ""; /* an empty line: that comment isn't about what comes now */
            i = le + 1;
            continue;
        }
        if (t[i] == '#') {
            size_t e = end_of_line(t, i, n);
            if (!*doc) doc = doc_line(m, i + 1, e);
            if (t[i + 1] != '#') read_annotations(m, i + 1, e, first, anns);
            i = e + 1;
            continue;
        }
        size_t e = end_of_item(t, i, n), ns = i, w = i;
        while (w < e && (lyn_word_char(t[w]) || t[w] == '!')) w++;
        const char *name = lyn_mem_text(m->src.mem, t + ns, w - ns);
        size_t k = w;
        while (k < e && (t[k] == ' ' || t[k] == '\t')) k++;
        if (strcmp(name, "import") == 0) {
            size_t to = k; /* the name of a module, and nothing but a remark behind it */
            while (to < e && (lyn_word_char(t[to]) || t[to] == '.')) to++;
            const char *what = text_of(m, k, to);
            size_t more = to;
            while (more < e && isspace((unsigned char)t[more])) more++;
            if (more < e && t[more] != '#') lyn_src_error(&m->src, more, "MODULE", "An import is the name of a module and nothing else: import %s. What is in it is written with that name: %s.something", what, strncmp(what, "pf.", 3) == 0 ? what + 3 : what);
            anns = unused(m, anns, NOT_ABOVE);
            if (strncmp(what, "pf.", 3) != 0) {
                const char **u = (const char **)lyn_mem(m->src.mem, (size_t)(m->nuses + 1) * sizeof(char *));
                if (m->nuses) memcpy(u, m->uses, (size_t)m->nuses * sizeof(char *));
                u[m->nuses++] = what;
                m->uses = u;
                LynDecl *d = new_decl(m, D_RAW, i, &cap);
                d->e = e; d->name = "import"; d->name_at = k; d->shown = what;
            }
            i = e; first = false;
            continue;
        }
        if (!*name || strcmp(name, "app") == 0 || strcmp(name, "module") == 0 || strcmp(name, "package") == 0) {
            lyn_src_error(&m->src, i, "SYNTAX", !*name ? "This can't start a definition" : "A source file of Lyn has no %s line: Lyn writes it", name);
            break;
        }
        bool def = k < e && t[k] == '=' && t[k + 1] != '=', type = k < e && t[k] == ':' && t[k + 1] != '=';
        if (type && !(islower((unsigned char)*name) || *name == '_') && !strchr(name, '!')) type = false; /* Row : { a : Str } */
        if (type) {
            if (type_of) lyn_src_error(&m->src, type_at, "SYNTAX", "%s has a type and no value", type_of);
            type_of = name; type_at = i; type_s = k + 1; type_e = e;
            i = e; first = false;
            continue;
        }
        if (!def) {
            if (type_of) { lyn_src_error(&m->src, type_at, "SYNTAX", "%s has a type and no value", type_of); type_of = NULL; }
            anns = unused(m, anns, NOT_ABOVE);
            LynDecl *d = new_decl(m, D_RAW, i, &cap);
            d->e = e;
            d->name = name;
            i = e; first = false;
            continue;
        }
        size_t v = k + 1;
        while (v < e && isspace((unsigned char)t[v])) v++;
        size_t nl = strlen(name);
        bool big = isupper((unsigned char)*name), eff = nl > 1 && name[nl - 1] == '!';
        LynDecl *d = new_decl(m, big ? D_COMP : D_FN, type_of ? type_at : i, &cap);
        d->def = d->name_at = i; d->val = v; d->e = e;
        d->name = name; d->effect = eff;
        d->shown = eff ? lyn_mem_text(m->src.mem, name, nl - 1) : name;
        d->anns = anns;
        d->doc = doc;
        anns = lyn_obj();
        if (type_of) {
            if (strcmp(type_of, name) != 0) lyn_src_error(&m->src, type_at, "SYNTAX", "The type is for %s, and below it stands %s", type_of, name);
            read_type(m, d, type_s, type_e);
            type_of = NULL;
        }
        d->markup = big || wants_component(t, v, e);
        if (big && !eff) lyn_src_error(&m->src, i, "SYNTAX", "A component is a function that may do things, so its name ends with !: %s!", name);
        if (big && d->typed && (d->ntypes != 1 || strcmp(d->types[0], "Val") != 0 || strcmp(d->ret, "Html") != 0)) lyn_src_error(&m->src, d->s, "SYNTAX", "The type of a component is: %s : Val => Html", name);
        /* the parameters, by name */
        if (t[v] == '|') {
            size_t c = v + 1;
            const char **l = (const char **)lyn_mem(m->src.mem, 24 * sizeof(char *));
            while (c < e && t[c] != '|') {
                size_t x = c;
                while (x < e && t[x] != ',' && t[x] != '|') { size_t j = strchr("([{", t[x]) ? lyn_roc_match(t, x, e) + 1 : x + 1; x = j; }
                if (d->nparams < 24) l[d->nparams++] = text_of(m, c, x);
                c = x < e && t[x] == ',' ? x + 1 : x;
            }
            d->params = l;
            if (d->nparams == 1 && strcmp(l[0], "{}") == 0) d->nparams = 0;
        } else d->nparams = -1;
        i = e;
        first = false;
        doc = "";
    }
    if (type_of) lyn_src_error(&m->src, type_at, "SYNTAX", "%s has a type and no value", type_of);
    lyn_free(unused(m, anns, ": nothing follows it"));
}

/* (args : Val) alone takes whatever comes */
static bool takes_all(const LynDecl *d) { return d->ntypes == 1 && d->nparams == 1 && strcmp(d->types[0], "Val") == 0 && strcmp(d->params[0], "args") == 0; }

/* 's' text, 'b' bool, 'i' whole number, 'd' number, 'v' Val, 0 something else */
static char type_kind(const char *t) {
    if (strcmp(t, "Str") == 0) return 's';
    if (strcmp(t, "Bool") == 0) return 'b';
    if (strcmp(t, "Val") == 0) return 'v';
    if (strcmp(t, "F64") == 0 || strcmp(t, "F32") == 0) return 'd';
    static const char *const I[] = {"I8", "I16", "I32", "I64", "U8", "U16", "U32", "U64", NULL};
    return in_list(I, t) ? 'i' : 0;
}

/* "order-items.lynroc" -> "OrderItems"; "" when it has other letters than those of ASCII. True: the file itself begins
 * with a capital, so it has the name before one that only sounds like it */
static bool name_of_file(const char *path, char *out, size_t cap) {
    const char *sl = strrchr(path, '/');
    size_t w = 0;
    bool up = true;
    const char *end = strrchr(sl ? sl : path, '.');
    for (const char *p = sl ? sl + 1 : path; *p && p != end && w + 1 < cap; p++) {
        if ((unsigned char)*p > 126) { w = 0; break; }
        if (!isalnum((unsigned char)*p)) { up = true; continue; }
        out[w++] = up ? (char)toupper((unsigned char)*p) : *p;
        up = false;
    }
    out[w] = '\0';
    return isupper((unsigned char)(sl ? sl[1] : path[0]));
}

/* The name of a module without # @Module: that of the file, when no other file has it; else that of the folders too */
static void name_module(LynProject *pr, LynModule *m) {
    if (*m->name) return;
    char base[128], other[128];
    bool own = name_of_file(m->src.path, base, sizeof(base));
    bool ok = isupper((unsigned char)*base) && !in_list(PLATFORM, base);
    for (int i = 0; ok && i < pr->n; i++) {
        if (&pr->m[i] == m) continue;
        bool its_own = name_of_file(pr->m[i].src.path, other, sizeof(other));
        ok = (strcmp(other, base) != 0 || (own && !its_own)) && strcmp(pr->m[i].name, base) != 0;
    }
    if (ok) { m->name = lyn_mem_text(&pr->mem, base, strlen(base)); return; }
    LynBuf b; lynbuf_init(&b);
    lynbuf_putc(&b, 'F');
    const char *p = m->src.path;
    size_t rl = g_root ? strlen(g_root) : 0;
    if (rl && strncmp(p, g_root, rl) == 0) p += rl;
    bool up = true;
    size_t end = strlen(p);
    const char *dt = strrchr(p, '.');
    if (dt) end = (size_t)(dt - p);
    for (size_t i = 0; i < end; i++) { if (!isalnum((unsigned char)p[i])) { up = true; continue; } lynbuf_putc(&b, up ? (char)toupper((unsigned char)p[i]) : p[i]); up = false; }
    m->name = lyn_mem_text(&pr->mem, b.data, b.len);
    lynbuf_free(&b);
}

static void name_decls(LynModule *m) {
    LynMem **mem = m->src.mem;
    for (int i = 0; i < m->nd; i++) {
        LynDecl *d = &m->d[i];
        if (d->kind == D_RAW) continue;
        d->qname = lyn_mem_fmt(mem, "%s.%s", m->name, d->shown);
        const char *w = lyn_as_str(lyn_arr_get(lyn_obj_get(lyn_obj_get(d->anns, "Rpc"), "_args"), 0), d->qname);
        d->wire = lyn_mem_text(mem, w, strlen(w));
        bool ep = lyn_obj_has(d->anns, "Route");
        d->guarded = d->kind == D_FN && !ep && (lyn_obj_has(d->anns, "Public") || lyn_obj_has(d->anns, "Auth") || lyn_obj_has(d->anns, "Permission"));
        d->called = d->guarded && lyn_obj_has(d->anns, "Rpc");
        for (size_t k = 0; k < d->anns->u.o.len; k++) {
            const char *an = d->anns->u.o.entries[k].key;
            const AnnSpec *a = ann_spec(an);
            size_t pos = (size_t)lyn_obj_get_int(d->anns->u.o.entries[k].val, "_pos", 0);
            if (a && !(a->on & (d->kind == D_COMP ? A_COMP : A_FN)))
                lyn_src_error(&m->src, pos, "ANNOTATION", "@%s does nothing for %s: that is %s. Example: %s", an, d->name, d->kind == D_COMP ? "a component" : "a function, and components start with a big letter", a->example);
        }
        size_t pos = d->name_at;
        if (lyn_obj_has(d->anns, "Public") && (lyn_obj_has(d->anns, "Auth") || lyn_obj_has(d->anns, "Permission"))) lyn_src_error(&m->src, pos, "GUARD", "@Public lets everybody in, and @%s doesn't. Take one of them away", lyn_obj_has(d->anns, "Auth") ? "Auth" : "Permission");
        if (lyn_obj_has(d->anns, "Rpc") && !d->guarded) lyn_src_error(&m->src, pos, "GUARD", "%s can be called from the browser. Say who may: # @Public (everybody), # @Auth (who is signed in) or # @Permission(\"...\")", d->name);
        bool by_folder = is_page_file(m->src.path) && lyn_strcasecmp(d->shown, "Layout") != 0;
        for (int k = 0; by_folder && k < m->nd; k++) by_folder = m->d[k].kind != D_COMP || (k >= i && !lyn_obj_has(m->d[k].anns, "Page"));
        if (d->kind == D_COMP && !lyn_obj_has(d->anns, "Page") && !by_folder && !m->pr->alone) {
            static const char *const GUARDS[] = {"Public", "Auth", "Permission", "RateLimit"};
            for (int k = 0; k < 4; k++) if (lyn_obj_has(d->anns, GUARDS[k]))
                lyn_src_error(&m->src, (size_t)lyn_obj_get_int(lyn_obj_get(d->anns, GUARDS[k]), "_pos", 0), "GUARD", "@%s does nothing for %s, since nobody opens it by an address. Put it above the page and above the functions that give the data", GUARDS[k], d->shown);
        }
        if (d->kind == D_COMP || lyn_obj_has(d->anns, "Rpc") || ep || lyn_obj_has(d->anns, "Job") || lyn_obj_has(d->anns, "Schedule")) {
            static const char grant[] = "Auth.grant!";
            for (size_t k = d->val; k + sizeof(grant) < d->e;) {
                size_t j = lyn_roc_skip(m->src.text, k, d->e);
                if (j != k) { k = j; continue; }
                if (strncmp(m->src.text + k, grant, sizeof(grant) - 1) == 0) { lyn_src_error(&m->src, k, "GUARD", "Auth.grant! says what the roles of the app may do. It belongs into a function with # @Init"); break; }
                k++;
            }
        }
        if (d->kind != D_FN || !d->anns->u.o.len) continue;
        if (!d->effect) lyn_src_error(&m->src, pos, "SYNTAX", "The server calls %s, so its name ends with !: %s!", d->name, d->name);
        if (!d->typed || d->ntypes < 0) { lyn_src_error(&m->src, pos, "SYNTAX", "%s takes values from outside: write its type above it, for example %s : Str, I64 => Val", d->name, d->name); continue; }
        bool init = lyn_obj_has(d->anns, "Init"), job = lyn_obj_has(d->anns, "Job"), clock = lyn_obj_has(d->anns, "Schedule");
        if ((init || clock) && d->ntypes) lyn_src_error(&m->src, pos, "SYNTAX", "%s is started by the server: it takes nothing, %s : {} => {}", d->name, d->name);
        if (ep && (d->ntypes > 1 || (d->ntypes == 1 && type_kind(d->types[0]) != 'v'))) lyn_src_error(&m->src, pos, "SYNTAX", "%s takes {} or the request (Val). What is in the address comes from Http.param!(\"id\") and Http.query!(\"page\")", d->name);
        if (job && (d->ntypes != 1 || type_kind(d->types[0]) != 'v')) lyn_src_error(&m->src, pos, "SYNTAX", "A job takes what was given to Queue.push!: %s : Val => {}", d->name);
        const LynVal *ad = lyn_obj_get(d->anns, "Admin"), *fl = lyn_obj_get(ad, "fields");
        for (size_t k = 0; fl && !ep && k < fl->u.o.len; k++) {
            bool there = takes_all(d);
            for (int q = 0; q < d->nparams && !there; q++) there = strcmp(d->params[q] + (*d->params[q] == '_'), fl->u.o.entries[k].key) == 0;
            if (!there) lyn_src_error(&m->src, (size_t)lyn_obj_get_int(ad, "_pos", 0), "ANNOTATION", "@Admin: fields= describes \"%s\", but %s has no such parameter", fl->u.o.entries[k].key, d->name);
        }
        for (int k = 0; k < d->ntypes && !init && !clock; k++)
            if (!type_kind(d->types[k])) lyn_src_error(&m->src, pos, "SYNTAX", "%s can't be given a %s. It can take Val, Str, Bool, F64 and whole numbers like I64", d->name, d->types[k]);
    }
}

/* ================= Names across the files ================= */

static LynDecl *in_module(LynModule *m, const char *name) {
    for (int i = 0; i < m->nd; i++) if (m->d[i].kind != D_RAW && (strcmp(m->d[i].name, name) == 0 || strcmp(m->d[i].shown, name) == 0)) return &m->d[i];
    return NULL;
}
static LynModule *module_of(LynProject *pr, const char *name, size_t n) {
    for (int i = 0; i < pr->n; i++) if (strlen(pr->m[i].name) == n && strncmp(pr->m[i].name, name, n) == 0) return &pr->m[i];
    return NULL;
}
LynDecl *lyn_find_fn(LynModule *m, const char *name) {
    const char *dot = strchr(name, '.');
    LynModule *of = dot ? module_of(m->pr, name, (size_t)(dot - name)) : m;
    LynDecl *d = of ? in_module(of, dot ? dot + 1 : name) : NULL;
    return d && d->kind == D_FN ? d : NULL;
}
/* Its own file, the files it imports, then the only one with this name */
LynDecl *lyn_find_component(LynModule *m, const char *name, size_t pos) {
    LynProject *pr = m->pr;
    const char *dot = strrchr(name, '.');
    if (dot) {
        LynModule *of = module_of(pr, name, (size_t)(dot - name));
        LynDecl *d = of ? in_module(of, dot + 1) : NULL;
        if (d && d->kind == D_COMP) return d;
        if (!pr->alone) lyn_src_error(&m->src, pos, "COMPONENT", "There is no component %s", name);
        return NULL;
    }
    LynDecl *d = in_module(m, name);
    if (d && d->kind == D_COMP) return d;
    for (int i = 0; i < m->nuses; i++) {
        LynModule *of = module_of(pr, m->uses[i], strlen(m->uses[i]));
        d = of ? in_module(of, name) : NULL;
        if (d && d->kind == D_COMP) return d;
    }
    LynDecl *f = NULL;
    const char *names[512];
    size_t n = 0;
    for (int i = 0; i < pr->n; i++) for (int k = 0; k < pr->m[i].nd; k++) {
        LynDecl *x = &pr->m[i].d[k];
        if (x->kind != D_COMP) continue;
        if (n < 512) names[n++] = x->shown;
        if (strcmp(x->shown, name) != 0) continue;
        if (f) { lyn_src_error(&m->src, pos, "COMPONENT", "<%s> is in two files. Write <%s> or <%s>, or import the module you want", name, f->qname, x->qname); return f; }
        f = x;
    }
    if (f || pr->alone) return f;
    const char *near = lyn_nearest(name, names, n);
    lyn_src_error(&m->src, pos, "COMPONENT", "There is no component %s%s%s%s", name, near ? ". Did you mean " : "", near ? near : "", near ? "?" : "");
    return NULL;
}

static void check_modules(LynProject *pr) {
    for (int i = 0; i < pr->n; i++) {
        LynModule *m = &pr->m[i];
        for (int j = 0; j < i; j++) if (strcmp(pr->m[j].name, m->name) == 0) lyn_src_error(&m->src, 0, "DUPLICATE", "The module %s is in %s already. Give this file another name: # @Module(Name)", m->name, pr->m[j].src.path);
        for (int k = 0; k < m->nd && !pr->alone; k++) {
            if (m->d[k].kind != D_RAW || strcmp(m->d[k].name, "import") != 0 || module_of(pr, m->d[k].shown, strlen(m->d[k].shown)) || in_list(PLATFORM, m->d[k].shown)) continue;
            const char *names[256];
            size_t n = 0;
            for (int j = 0; j < pr->n && n < 256; j++) names[n++] = pr->m[j].name;
            const char *near = lyn_nearest(m->d[k].shown, names, n);
            lyn_src_error(&m->src, m->d[k].name_at, "MODULE", "There is no module %s%s%s%s", m->d[k].shown, near ? ". Did you mean " : ". A module has the name of its file, or that of # @Module(Name)", near ? near : "", near ? "?" : "");
        }
    }
}

static void check_names(LynProject *pr) {
    LynVal *wires = lyn_obj(), *addr = lyn_obj(), *jobs = lyn_obj();
    LynVal *lines = lyn_obj();
    for (int i = 0; i < pr->n; i++) for (int k = 0; k < pr->m[i].nd; k++) {
        LynModule *m = &pr->m[i];
        LynDecl *d = &m->d[k];
        if (k == 0) { lyn_free(lines); lines = lyn_obj(); }
        if (d->kind == D_RAW) continue;
        char key[700];
        if (lyn_obj_has(lines, d->name)) {
            lyn_src_error(&m->src, d->name_at, "DUPLICATE", "There is already a %s in this file, on line %d", d->name, (int)lyn_obj_get_int(lines, d->name, 0));
            goto next;
        }
        lyn_obj_set_int(lines, d->name, lyn_src_line(&m->src, d->name_at));
        if (d->guarded) {
            if (lyn_obj_has(wires, d->wire)) lyn_src_error(&m->src, d->name_at, "DUPLICATE", "The browser already calls %s by the name %s. Give one of the two another name: # @Rpc(\"...\")", lyn_obj_get_str(wires, d->wire, ""), d->wire);
            else lyn_obj_set_str(wires, d->wire, d->qname);
        }
        const LynVal *ep = lyn_obj_get(lyn_obj_get(d->anns, "Route"), "_args"), *rt = lyn_obj_get(lyn_obj_get(d->anns, "Page"), "_args"), *jb = lyn_obj_get(lyn_obj_get(d->anns, "Job"), "_args");
        if (ep || rt) {
            snprintf(key, sizeof(key), "%s %s", ep ? lyn_as_str(lyn_arr_get(ep, 0), "") : "page", lyn_as_str(lyn_arr_get(ep ? ep : rt, ep ? 1 : 0), ""));
            if (lyn_obj_has(addr, key)) lyn_src_error(&m->src, d->name_at, "DUPLICATE", "%s already answers at this address", lyn_obj_get_str(addr, key, ""));
            else lyn_obj_set_str(addr, key, d->qname);
        }
        if (jb) {
            const char *j = lyn_as_str(lyn_arr_get(jb, 0), "");
            if (lyn_obj_has(jobs, j)) lyn_src_error(&m->src, d->name_at, "DUPLICATE", "%s already does the job \"%s\"", lyn_obj_get_str(jobs, j, ""), j);
            else lyn_obj_set_str(jobs, j, d->qname);
        }
    next:;
    }
    lyn_free(wires); lyn_free(lines); lyn_free(addr); lyn_free(jobs);
}

/* ================= Permissions ================= */

/* Every text in quotes in the code of the app: roles get their permissions there (Auth.grant!) */
static void texts_of(LynVal *into, const char *t, size_t s, size_t e) {
    while (s < e) {
        size_t j = lyn_roc_skip(t, s, e);
        if (j == s) { s++; continue; }
        if (t[s] == '"' && j - s > 2 && j - s < 100) {
            size_t b = s;
            while (b && isspace((unsigned char)t[b - 1])) b--;
            bool asks = (b >= 12 && strncmp(t + b - 12, "is_allowed!(", 12) == 0) || (b >= 14 && strncmp(t + b - 14, "require_perm!(", 14) == 0);
            char *w = lyn_strndup(t + s + 1, j - s - 2);
            if (!asks) lyn_obj_set_bool(into, w, true);
            free(w);
        }
        s = j;
    }
}

static void check_permission(LynModule *m, const LynVal *texts, const char *perm, size_t pos) {
    for (const char *p = perm;;) { /* "a.b|c.d": one of them is enough */
        size_t n = strcspn(p, "|");
        char one[200];
        snprintf(one, sizeof(one), "%.*s", (int)(n < 199 ? n : 199), p);
        for (size_t i = 0; i < texts->u.o.len; i++) {
            const char *g = texts->u.o.entries[i].key;
            size_t gl = strlen(g);
            if (strcmp(g, one) == 0 || (gl > 2 && g[gl - 1] == '*' && strncmp(g, one, gl - 1) == 0)) return;
        }
        if (!p[n]) break;
        p += n + 1;
    }
    const char *names[1024];
    size_t n = 0;
    for (size_t i = 0; i < texts->u.o.len && n < 1024; i++) { const char *g = texts->u.o.entries[i].key; if (strchr(g, '.') && !strpbrk(g, " /%<|")) names[n++] = g; }
    const char *near = lyn_nearest(perm, names, n);
    if (!near && lyn_obj_has(texts, "*")) return; /* a role that may do everything */
    lyn_src_error(&m->src, pos, "GUARD", "No role has the permission \"%s\", so nobody gets past this. Give it with Auth.grant!%s%s%s", perm, near ? ", or did you mean \"" : "", near ? near : "", near ? "\"?" : "");
}

/* For Access Control: {key, kind, tag, component, file, line} of each place that names a permission ("a|b" is two) */
static void permission_use(LynVal *into, const LynModule *m, const LynDecl *d, const char *keys, const char *kind, const char *tag, size_t pos) {
    for (const char *p = keys; *p;) {
        size_t n = strcspn(p, "|"), b = 0, e = n;
        while (b < e && p[b] == ' ') b++;
        while (e > b && p[e - 1] == ' ') e--;
        if (e > b) {
            LynVal *o = lyn_obj();
            lyn_obj_set(o, "key", lyn_strn(p + b, e - b));
            lyn_obj_set_str(o, "kind", kind);
            lyn_obj_set_str(o, "tag", tag);
            lyn_obj_set_str(o, "component", d->shown);
            lyn_obj_set_str(o, "file", m->src.path);
            lyn_obj_set_int(o, "line", lyn_src_line(&m->src, pos));
            lyn_arr_push(into, o);
        }
        p += p[n] ? n + 1 : n;
    }
}

/* Where the markup of a component begins */
static size_t markup_at(const char *t, size_t s, size_t e) {
    while (s < e) {
        size_t j = lyn_roc_skip(t, s, e);
        if (j != s) { s = j; continue; }
        if (t[s] == '<' && lyn_starts_markup(t, s, e)) return s;
        s++;
    }
    return e;
}

/* <button ... permission="...">: the tag around pos, "" when there is none */
static void tag_around(const char *t, size_t from, size_t pos, char *out, size_t cap) {
    out[0] = '\0';
    size_t i = pos;
    while (i > from && !(t[i] == '<' && isalpha((unsigned char)t[i + 1]))) i--;
    if (t[i] != '<') return;
    size_t n = 1;
    while (lyn_word_char(t[i + n]) || t[i + n] == '-' || t[i + n] == '.') n++;
    snprintf(out, cap, "%.*s", (int)(n - 1 < 80 ? n - 1 : 80), t + i + 1);
}

static void check_permissions(LynProject *pr, LynVal *texts, LynCompileResult **out) {
    for (int i = 0; i < pr->n; i++) for (int k = 0; k < pr->m[i].nd; k++) if (pr->m[i].d[k].kind != D_RAW) texts_of(texts, pr->m[i].src.text, pr->m[i].d[k].val, pr->m[i].d[k].e);
    for (int i = 0; i < pr->n; i++) for (int k = 0; k < pr->m[i].nd; k++) {
        LynModule *m = &pr->m[i];
        LynDecl *d = &m->d[k];
        if (d->kind == D_RAW) continue;
        LynVal *uses = lyn_obj_get(out[i]->ast, "permissionUses");
        const LynVal *a = lyn_obj_get(d->anns, "Permission");
        if (a) {
            const char *key = lyn_as_str(lyn_arr_get(lyn_obj_get(a, "_args"), 0), "");
            check_permission(m, texts, key, (size_t)lyn_obj_get_int(a, "_pos", 0));
            permission_use(uses, m, d, key, d->kind == D_COMP ? "component_attr" : "function_attr", "# @Permission", d->name_at);
        }
        const char *t = m->src.text;
        size_t markup = d->kind == D_COMP ? markup_at(t, d->val, d->e) : d->e;
        for (size_t j = d->val; j < d->e; j++) {
            bool call = strncmp(t + j, "is_allowed!(\"", 13) == 0 || strncmp(t + j, "require_perm!(\"", 15) == 0, attr = d->markup && strncmp(t + j, "permission=\"", 12) == 0;
            if ((!call && !attr) || lyn_word_char(t[j - 1])) continue;
            size_t s = j + strcspn(t + j, "\"") + 1, q = s + strcspn(t + s, "\"");
            char *w = lyn_strndup(t + s, q - s);
            check_permission(m, texts, w, j);
            if (attr) {
                char tag[96], shown_as[120];
                tag_around(t, d->val, j, tag, sizeof(tag));
                snprintf(shown_as, sizeof(shown_as), "<%s permission>", tag);
                permission_use(uses, m, d, w, isupper((unsigned char)*tag) ? "jsx_component" : "jsx_tag", shown_as, j);
            } else permission_use(uses, m, d, w, j > markup ? "jsx_flow" : "component_body", t[j] == 'i' ? "Auth.is_allowed!" : "Auth.require_perm!", j);
            free(w);
        }
    }
}

static const char *shown(const char *root, const char *path) {
    size_t n = root ? strlen(root) : 0;
    while (n > 1 && root[n - 1] == '/') n--;
    return n && strncmp(path, root, n) == 0 && path[n] == '/' ? path + n + 1 : path;
}

/* ================= Writing ================= */

static LynVal *params_of(const LynDecl *d) {
    LynVal *out = lyn_arr();
    if (takes_all(d)) return out;
    for (int i = 0; i < d->ntypes; i++) {
        LynVal *o = lyn_obj();
        char k = type_kind(d->types[i]);
        const char *name = i < d->nparams ? d->params[i] : "";
        lyn_obj_set_str(o, "name", *name == '_' ? name + 1 : name);
        lyn_obj_set_str(o, "type", k == 'i' ? "int" : k == 'd' ? "float" : k == 'b' ? "bool" : k == 's' ? "string" : "any");
        if (k == 'i') { lyn_obj_set_int(o, "bits", atoi(d->types[i] + 1)); lyn_obj_set_bool(o, "unsigned", *d->types[i] == 'U'); }
        lyn_obj_set_bool(o, "optional", false);
        lyn_arr_push(out, o);
    }
    return out;
}

static LynVal *base_of(const LynModule *m, const LynDecl *d) {
    LynVal *o = lyn_obj(), *anns = lyn_clone(d->anns);
    for (size_t i = 0; i < anns->u.o.len; i++) lyn_obj_del(anns->u.o.entries[i].val, "_pos");
    lyn_obj_set_str(o, "name", d->qname);
    lyn_obj_set_str(o, "short", d->shown);
    lyn_obj_set_str(o, "sym", d->qname);
    lyn_obj_set_str(o, "file", shown(g_root, m->src.path));
    lyn_obj_set_int(o, "line", lyn_src_line(&m->src, d->name_at));
    lyn_obj_set_str(o, "doc", d->doc);
    lyn_obj_set(o, "annotations", anns);
    return o;
}

/* "order_tickets! : I64, Str => Val" */
static LynVal *signature_of(const LynDecl *d) {
    LynBuf b;
    lynbuf_init(&b);
    lynbuf_appendf(&b, "%s : ", d->name);
    for (int i = 0; i < d->ntypes; i++) lynbuf_appendf(&b, "%s%s", i ? ", " : "", d->types[i]);
    if (d->ntypes == 0) lynbuf_puts(&b, "{}");
    lynbuf_appendf(&b, "%s%s", d->ntypes < 0 ? "" : d->effect ? " => " : " -> ", d->ret);
    LynVal *v = lyn_strn(b.data, b.len);
    lynbuf_free(&b);
    return v;
}

static void describe_fn(const LynModule *m, const LynDecl *d, LynVal *ast) {
    const LynVal *an = d->anns, *ep = lyn_obj_get(lyn_obj_get(an, "Route"), "_args"), *ad = lyn_obj_get(an, "Admin"), *pm = lyn_obj_get(an, "Permission");
    LynVal *params = params_of(d);
    if (lyn_obj_has(an, "Init")) { LynVal *o = base_of(m, d); lyn_arr_push(lyn_obj_get(ast, "inits"), o); }
    if (lyn_obj_has(an, "Job")) {
        LynVal *o = base_of(m, d);
        lyn_obj_set_str(o, "type", lyn_as_str(lyn_arr_get(lyn_obj_get(lyn_obj_get(an, "Job"), "_args"), 0), ""));
        lyn_obj_set_str(o, "fn", d->qname);
        lyn_arr_push(lyn_obj_get(ast, "jobs"), o);
    }
    if (lyn_obj_has(an, "Schedule")) {
        LynVal *o = base_of(m, d);
        const LynVal *when = lyn_obj_get(an, "Schedule");
        const char *cron = lyn_as_str(lyn_arr_get(lyn_obj_get(when, "_args"), 0), "");
        lyn_obj_set_str(o, "cron", cron);
        if (!lyn_cron_valid(cron)) { /* no error: the app starts, and the other tasks run */
            char why[400];
            snprintf(why, sizeof(why), "@Schedule(\"%.100s\") isn't a time: minute hour day month weekday. %.200s doesn't run", cron, d->name);
            lyn_obj_set_int(o, "line", lyn_src_line(&m->src, (size_t)lyn_obj_get_int(when, "_pos", (int64_t)d->name_at)));
            lyn_obj_set_str(o, "problem", why);
        }
        lyn_obj_set_str(o, "fn", d->qname);
        lyn_arr_push(lyn_obj_get(ast, "scheduled"), o);
    }
    if (pm && (lyn_obj_has(pm, "label") || lyn_obj_has(pm, "group"))) { LynVal *c = lyn_clone(pm); lyn_obj_del(c, "_pos"); lyn_arr_push(lyn_obj_get(ast, "permissions"), c); }
    if (ep) {
        LynVal *o = base_of(m, d);
        lyn_obj_set_str(o, "method", lyn_as_str(lyn_arr_get(ep, 0), "GET"));
        lyn_obj_set_str(o, "path", lyn_as_str(lyn_arr_get(ep, 1), "/"));
        lyn_obj_set_str(o, "fn", d->qname);
        lyn_obj_set(o, "params", lyn_clone(params));
        lyn_arr_push(lyn_obj_get(ast, "endpoints"), o);
    }
    if (d->guarded || ad || lyn_obj_has(an, "Schedule")) {
        LynVal *o = base_of(m, d);
        lyn_obj_set_str(o, "wire", d->wire);
        lyn_obj_set_bool(o, "browser", d->guarded && d->called);
        lyn_obj_set(o, "signature", signature_of(d));
        lyn_obj_set(o, "params", lyn_clone(params));
        lyn_obj_set_bool(o, "takesAll", takes_all(d));
        lyn_arr_push(lyn_obj_get(ast, "functions"), o);
    }
    if (ad) {
        LynVal *o = base_of(m, d);
        static const char *const COPY[] = {"confirm", "submitLabel", "groupOrder", NULL};
        const char *title = lyn_obj_get_str(ad, "title", lyn_obj_get_str(ad, "label", d->shown));
        const char *type = lyn_obj_get_str(ad, "type", lyn_obj_get_str(ad, "renderer", lyn_obj_get_str(ad, "kind", "table")));
        lyn_obj_set_str(o, "fn", d->qname);
        lyn_obj_set_str(o, "group", lyn_obj_get_str(ad, "group", "General"));
        lyn_obj_set_str(o, "label", title);
        lyn_obj_set_str(o, "title", title);
        lyn_obj_set_str(o, "description", lyn_obj_get_str(ad, "description", d->doc));
        lyn_obj_set_str(o, "renderer", type);
        lyn_obj_set_str(o, "type", type);
        lyn_obj_set_str(o, "icon", lyn_obj_get_str(ad, "icon", ""));
        lyn_obj_set_int(o, "order", lyn_obj_get_int(ad, "order", 100));
        lyn_obj_set_bool(o, "danger", lyn_obj_get_bool(ad, "danger", false));
        for (int i = 0; COPY[i]; i++) if (lyn_obj_has(ad, COPY[i])) lyn_obj_set(o, COPY[i], lyn_clone(lyn_obj_get(ad, COPY[i])));
        lyn_obj_set_str(o, "kind", ep ? "endpoint" : d->guarded ? "rpc" : "admin_rpc");
        lyn_obj_set_str(o, "method", ep ? lyn_as_str(lyn_arr_get(ep, 0), "GET") : "POST");
        if (ep) lyn_obj_set_str(o, "path", lyn_as_str(lyn_arr_get(ep, 1), "/"));
        lyn_obj_set(o, "params", lyn_clone(params));
        lyn_arr_push(lyn_obj_get(ast, "admin"), o);
    }
    lyn_free(params);
}

static bool imported(const LynModule *m, const char *name) {
    for (int i = 0; i < m->nuses; i++) if (strcmp(m->uses[i], name) == 0) return true;
    return false;
}
/* Does the code say Name.something? In a text too: there it may stand in ${...}, and an import too many does no harm.
 * Not in a remark, which could make two files import each other. */
static bool speaks_of(const char *t, size_t len, const char *name) {
    size_t n = strlen(name), i = 0;
    while (i < len) {
        size_t end = t[i] == '#' || t[i] == '"' ? lyn_roc_skip(t, i, len) : i + 1;
        for (size_t k = t[i] == '#' ? end : i; k < end; k++)
            if (k + n < len && t[k + n] == '.' && strncmp(t + k, name, n) == 0 && (k == 0 || (!lyn_word_char(t[k - 1]) && t[k - 1] != '.'))) return true;
        i = end > i ? end : i + 1;
    }
    return false;
}


void lyn_note_place(const LynModule *m, size_t pos, LynBuf *out) {
    lynbuf_appendf(out, "\nLyn.at!(\"");
    for (const char *f = shown(g_root, m->src.path); *f; f++) { if (*f == '"' || *f == '\\' || *f == '$') lynbuf_putc(out, '\\'); lynbuf_putc(out, *f); }
    lynbuf_appendf(out, ":%d\")\n", lyn_src_line(&m->src, pos));
}

/* Can a statement end with this line, so that the next line begins another one? */
static bool line_is_whole(const char *t, size_t s, size_t e) {
    while (e > s && isspace((unsigned char)t[e - 1])) e--;
    if (e == s || !(lyn_word_char(t[e - 1]) || strchr("!)]}\"'", t[e - 1]))) return false;
    size_t w = e;
    while (w > s && lyn_word_char(t[w - 1])) w--;
    static const char *const OPEN[] = {"if", "else", "match", "return", "and", "or", "in", "for", "while", "crash", "not", "expect", "dbg", NULL};
    char word[12];
    snprintf(word, sizeof(word), "%.*s", (int)(e - w), t + w);
    return !in_list(OPEN, word);
}

/* A function that does something: before each statement of its body stands where it is (Lyn.at!), so that a crash and SQL that
 * is wrong name the file and the line. Only what is surely a statement gets it: a line at the depth and the indent of the first */
static void write_body(LynModule *m, const LynDecl *d, LynBuf *r) {
    const char *t = m->src.text;
    size_t end = d->e, from = d->val, i = lyn_roc_space(t, from, end);
    if (!d->effect || i >= end || t[i] != '|') { lynbuf_append(r, t + from, end - from); return; }
    for (i++; i < end && t[i] != '|'; i++) if (strchr("([{", t[i])) i = lyn_roc_match(t, i, end) - 1;
    i = lyn_roc_space(t, i < end ? i + 1 : end, end);
    if (i >= end) { lynbuf_append(r, t + from, end - from); return; }
    if (t[i] != '{') { /* one expression */
        lynbuf_append(r, t + from, i - from);
        lynbuf_puts(r, "{");
        lyn_note_place(m, i, r);
        lynbuf_appendf(r, "#L%d\n", lyn_src_line(&m->src, i));
        lynbuf_append(r, t + i, end - i);
        lynbuf_puts(r, "\n}\n");
        return;
    }
    size_t indent = 0, before = 0;
    bool note = false; /* the line before is the type of what this line defines */
    for (i++; i < end;) {
        if (t[i] != '\n') { /* the rest of the line, with every bracket that it opens */
            size_t j = strchr("([{", t[i]) ? lyn_roc_match(t, i, end) : lyn_roc_skip(t, i, end);
            i = j > i ? j : i + 1;
            continue;
        }
        size_t line = i + 1, s = line;
        while (s < end && (t[s] == ' ' || t[s] == '\t')) s++;
        if (s >= end || t[s] == '\n' || t[s] == '#') { i = s < end && t[s] == '#' ? lyn_roc_skip(t, s, end) : s; continue; }
        if (t[s] == '}') break;
        bool begins = (lyn_word_char(t[s]) || t[s] == '$') && strncmp(t + s, "else", 4) != 0 && strncmp(t + s, "and ", 4) != 0 && strncmp(t + s, "or ", 3) != 0;
        if (!indent) indent = s - line;
        if (begins && s - line == indent && !note && (!before || line_is_whole(t, before, i))) {
            lynbuf_append(r, t + from, i - from);
            lyn_note_place(m, s, r);
            lynbuf_appendf(r, "#L%d\n", lyn_src_line(&m->src, line));
            from = line;
        }
        size_t w = s + (t[s] == '$');
        while (w < end && (lyn_word_char(t[w]) || t[w] == '!')) w++;
        note = w + 2 < end && t[w] == ' ' && t[w + 1] == ':' && t[w + 2] == ' ';
        before = s;
        i = s;
    }
    lynbuf_append(r, t + from, end - from);
}

/* The Roc module of one file */
static void write_module(LynModule *m, LynCompileResult *res) {
    LynBuf r, js;
    lynbuf_init(&r); lynbuf_init(&js);
    lynbuf_puts(&js, "");
    for (int i = 0; i < m->nd; i++) {
        LynDecl *d = &m->d[i];
        if (d->kind == D_RAW) {
            if (strcmp(d->name, "import") == 0) continue;
            lynbuf_appendf(&r, "\n#L%d\n", lyn_src_line(&m->src, d->s));
            lynbuf_append(&r, m->src.text + d->s, d->e - d->s);
            lynbuf_putc(&r, '\n');
            continue;
        }
        lynbuf_appendf(&r, "\n#L%d\n", lyn_src_line(&m->src, d->s));
        const char *pre = d->kind == D_COMP ? "c_" : "";
        if (d->kind == D_COMP && !d->typed) lynbuf_appendf(&r, "c_%s : Val => Html\n", d->name);
        lynbuf_puts(&r, pre);
        if (d->def != d->s) { lynbuf_append(&r, m->src.text + d->s, d->def - d->s); lynbuf_puts(&r, pre); }
        lynbuf_append(&r, m->src.text + d->def, d->val - d->def);
        if (!d->markup) write_body(m, d, &r);
        else {
            LynCompOut o;
            lyn_compile_component(m, d, &o);
            lynbuf_puts(&r, o.roc ? o.roc : "...");
            if (d->kind == D_COMP) {
                lynbuf_puts(&js, o.js ? o.js : "");
                LynVal *cm = base_of(m, d);
                lyn_obj_set_bool(cm, "is_reactive", o.js && *o.js);
                lyn_obj_set_str(cm, "js", o.js ? o.js : "");
                lyn_obj_set_bool(cm, "needs_blocks", o.blocks);
                lyn_obj_set_bool(cm, "needs_context", o.context);
                lyn_obj_set_bool(cm, "needs_server", o.server);
                lyn_obj_set_bool(cm, "needs_live", o.live);
                lyn_arr_push(lyn_obj_get(res->ast, "components"), cm);
                const LynVal *pm = lyn_obj_get(d->anns, "Permission");
                if (pm && (lyn_obj_has(pm, "label") || lyn_obj_has(pm, "group"))) { LynVal *x = lyn_clone(pm); lyn_obj_del(x, "_pos"); lyn_arr_push(lyn_obj_get(res->ast, "permissions"), x); }
            }
            free(o.roc);
            free(o.js);
        }
        lynbuf_putc(&r, '\n');
        if (d->kind == D_FN && d->anns->u.o.len) describe_fn(m, d, res->ast);
    }
    lynbuf_puts(&r, "}\n");
    LynBuf all; lynbuf_init(&all);
    lynbuf_appendf(&all, "## Made by lynroc from %s\n", shown(g_root, m->src.path));
    for (int i = 0; i < IMPORTED; i++) lynbuf_appendf(&all, "import pf.%s\n", PLATFORM[i]);
    for (int i = 0; i < m->pr->n; i++) { /* the files of the app that this one speaks of; an import line isn't needed for them */
        const char *other = m->pr->m[i].name;
        if (strcmp(other, m->name) != 0 && (imported(m, other) || speaks_of(r.data, r.len, other))) lynbuf_appendf(&all, "import %s\n", other);
    }
    lynbuf_appendf(&all, "\n%s := [].{\n", m->name);
    lynbuf_append(&all, r.data, r.len);
    lynbuf_free(&r);
    res->roc_src = lynbuf_steal(&all);
    res->js_src = lynbuf_steal(&js);
    res->module = lyn_strdup(m->name);
}

/* One call from the server: the values of args as what the function takes */
static void write_call(LynBuf *b, const LynDecl *d, const char *args) {
    lynbuf_appendf(b, "%s%s(", d->qname, d->effect ? "!" : "");
    if (!d->ntypes) lynbuf_puts(b, "{}");
    else if (takes_all(d)) lynbuf_puts(b, args);
    else for (int i = 0; i < d->ntypes; i++) {
        const char *t = d->types[i];
        char k = type_kind(t);
        lynbuf_appendf(b, "%s%s.at(%d)", i ? ", " : "", args, i);
        if (k == 's') lynbuf_puts(b, ".to_str()");
        else if (k == 'b') lynbuf_puts(b, ".truthy()");
        else if (k == 'd') lynbuf_puts(b, strcmp(t, "F32") == 0 ? ".to_f64(0).to_f32_wrap()" : ".to_f64(0)");
        else if (k == 'i' && strcmp(t, "I64") == 0) lynbuf_puts(b, ".to_i64(0)");
        else if (k == 'i') { lynbuf_puts(b, ".to_i64(0).to_"); for (const char *p = t; *p; p++) lynbuf_putc(b, (char)tolower((unsigned char)*p)); lynbuf_puts(b, "_wrap()"); }
    }
    lynbuf_putc(b, ')');
}
static void write_arm(LynBuf *b, const LynDecl *d, const char *args) {
    lynbuf_appendf(b, "            \"%s\" => {\n                ", d->qname);
    if (strcmp(d->ret, "{}") == 0) { write_call(b, d, args); lynbuf_puts(b, "\n                \"null\"\n            }\n"); return; }
    lynbuf_puts(b, "Val.from(");
    write_call(b, d, args);
    lynbuf_puts(b, ").to_json()\n            }\n");
}

/* The app: finds the function the server asks for */
static char *write_main(LynProject *pr, const char *platform) {
    LynBuf b; lynbuf_init(&b);
    lynbuf_puts(&b, "## Made by lynroc\napp [dispatch!] { pf: platform \"");
    for (const char *p = platform; *p; p++) { if (*p == '"' || *p == '\\' || *p == '$') lynbuf_putc(&b, '\\'); lynbuf_putc(&b, *p); }
    lynbuf_puts(&b, "\" }\n\nimport pf.Val\n");
    for (int i = 0; i < pr->n; i++) lynbuf_appendf(&b, "import %s\n", pr->m[i].name);
    lynbuf_puts(&b, "\ndispatch! : Str, Str, Str, Str => Str\ndispatch! = |kind, name, args, _extra| {\n    given = Val.from_host(args)\n    match kind {\n        \"comp\" => match name {\n");
    for (int i = 0; i < pr->n; i++) for (int k = 0; k < pr->m[i].nd; k++) if (pr->m[i].d[k].kind == D_COMP) lynbuf_appendf(&b, "            \"%s\" => %s.c_%s(given).out()\n", pr->m[i].d[k].qname, pr->m[i].name, pr->m[i].d[k].name);
    lynbuf_puts(&b, "            _ => crash \"there is no component ${name}\"\n        }\n");
    static const char *const K[] = {"fn", "endpoint", "job", "init", NULL};
    for (int w = 0; K[w]; w++) {
        lynbuf_appendf(&b, "        \"%s\" => match name {\n", K[w]);
        for (int i = 0; i < pr->n; i++) for (int k = 0; k < pr->m[i].nd; k++) {
            const LynDecl *d = &pr->m[i].d[k];
            if (d->kind != D_FN || !d->anns->u.o.len || !d->typed || d->ntypes < 0) continue;
            bool ep = lyn_obj_has(d->anns, "Route"), job = lyn_obj_has(d->anns, "Job"), init = lyn_obj_has(d->anns, "Init");
            if (w == 0 && (job || init)) continue;
            if (w == 1 && !ep) continue;
            if (w == 2 && !job) continue;
            if (w == 3 && !init) continue;
            write_arm(&b, d, w ? "Val.List([given])" : "given");
        }
        lynbuf_puts(&b, "            _ => crash \"there is no function ${name}\"\n        }\n");
    }
    lynbuf_puts(&b, "        _ => crash \"unknown call\"\n    }\n}\n");
    return lynbuf_steal(&b);
}

typedef struct { LynProject pr; char **texts; } Work;

static void read_all(Work *w, const char *root, const char *const *paths, const char *const *sources, LynVal **errs, size_t n) {
    w->pr.n = (int)n;
    w->pr.m = (LynModule *)calloc(n + 1, sizeof(LynModule));
    w->texts = (char **)calloc(n + 1, sizeof(char *));
    g_root = root;
    for (size_t i = 0; i < n; i++) {
        LynModule *m = &w->pr.m[i];
        size_t len = 0;
        w->texts[i] = sources && sources[i] ? lyn_strdup(sources[i]) : lyn_read_file_alloc(paths[i], &len);
        bool missing = !w->texts[i];
        if (missing) w->texts[i] = lyn_strdup("");
        size_t whole = sources && sources[i] ? strlen(w->texts[i]) : missing ? 0 : len;
        m->pr = &w->pr;
        m->name = "";
        m->src = (LynSrc){.path = paths[i], .text = w->texts[i], .len = strlen(w->texts[i]), .errors = errs[i], .mem = &w->pr.mem};
        if (missing) lyn_src_error(&m->src, 0, "FILE", "This file can't be read");
        else if (whole != m->src.len) lyn_src_error(&m->src, m->src.len, "SYNTAX", "There is a character with the number 0 here. A source file is text");
        else read_module(m);
    }
    for (size_t i = 0; i < n; i++) name_module(&w->pr, &w->pr.m[i]);
    for (size_t i = 0; i < n; i++) name_decls(&w->pr.m[i]);
}
static void free_all(Work *w) {
    for (int i = 0; i < w->pr.n; i++) { for (int k = 0; k < w->pr.m[i].nd; k++) { lyn_free(w->pr.m[i].d[k].anns); lyn_free(w->pr.m[i].d[k].callers); } free(w->texts[i]); }
    free(w->texts);
    free(w->pr.m);
    lyn_mem_free(&w->pr.mem);
    g_root = NULL;
}

static LynCompileResult **compile_all(const char *root, const char *const *paths, const char *const *sources, size_t n, bool alone, const char *platform, char **main_src) {
    LynCompileResult **out = (LynCompileResult **)calloc(n + 1, sizeof(*out));
    LynVal **errs = (LynVal **)calloc(n + 1, sizeof(LynVal *));
    static const char *const LISTS[] = {"components", "functions", "endpoints", "inits", "jobs", "scheduled", "permissions", "admin", "permissionUses", NULL};
    for (size_t i = 0; i < n; i++) {
        out[i] = (LynCompileResult *)calloc(1, sizeof(LynCompileResult));
        errs[i] = out[i]->errors = lyn_arr();
        out[i]->ast = lyn_obj();
        for (int k = 0; LISTS[k]; k++) lyn_obj_set(out[i]->ast, LISTS[k], lyn_arr());
    }
    Work w = {.pr = {.alone = alone}};
    read_all(&w, root, paths, sources, errs, n);
    free(errs);
    LynProject *pr = &w.pr;
    check_modules(pr);
    check_names(pr);
    if (!alone) { LynVal *said = lyn_obj(); check_permissions(pr, said, out); lyn_free(said); }
    /* components first: they say which functions the browser calls */
    for (size_t i = 0; i < n; i++) write_module(&pr->m[i], out[i]);
    for (size_t i = 0; i < n; i++) {
        LynVal *fns = lyn_obj_get(out[i]->ast, "functions");
        for (size_t k = 0; k < lyn_arr_len(fns); k++) {
            LynVal *f = lyn_arr_get(fns, k);
            const LynDecl *d = in_module(&pr->m[i], lyn_obj_get_str(f, "short", ""));
            lyn_obj_set_bool(f, "browser", d && d->guarded && d->called);
            lyn_obj_set(f, "callers", d && d->callers ? lyn_clone(d->callers) : lyn_arr());
        }
        lyn_obj_set_str(out[i]->ast, "file", shown(root, paths[i]));
        lyn_obj_set_str(out[i]->ast, "module", pr->m[i].name);
        out[i]->ok = lyn_arr_len(out[i]->errors) == 0;
    }
    if (main_src) *main_src = write_main(pr, platform);
    free_all(&w);
    return out;
}

LynCompileResult **lyn_compile_files(const char *root, const char *const *paths, const char *const *sources, size_t n, const char *platform, char **main_src) {
    return compile_all(root, paths, sources, n, false, platform, main_src);
}

/* ================= The component graph of Studio ================= */

static void graph_use(LynVal *contexts, const char *kind, const char *key, const char *who, bool write, const LynVal *dflt) {
    char id[600];
    snprintf(id, sizeof(id), "%s:%s", kind, key);
    LynVal *x = lyn_obj_get(contexts, id);
    if (!x) {
        x = lyn_obj();
        lyn_obj_set_str(x, "id", id);
        lyn_obj_set_str(x, "key", key);
        lyn_obj_set_str(x, "kind", kind);
        lyn_obj_set(x, "default", lyn_null());
        lyn_obj_set(x, "readers", lyn_arr());
        lyn_obj_set(x, "writers", lyn_arr());
        lyn_obj_set(contexts, id, x);
        x = lyn_obj_get(contexts, id);
    }
    if (dflt && dflt->type != LYN_NULL && lyn_obj_get(x, "default")->type == LYN_NULL) lyn_obj_set(x, "default", lyn_clone(dflt));
    LynVal *list = lyn_obj_get(x, write ? "writers" : "readers");
    for (size_t i = 0; i < lyn_arr_len(list); i++) if (strcmp(lyn_as_str(lyn_arr_get(list, i), ""), who) == 0) return;
    lyn_arr_push(list, lyn_str(who));
}

static void graph_problems(LynVal *problems, const LynVal *errors, size_t from, const char *root) {
    for (size_t i = from; i < lyn_arr_len(errors); i++) {
        const LynVal *e = lyn_arr_get(errors, i);
        const char *code = lyn_obj_get_str(e, "code", "");
        if (strcmp(code, "SYNTAX") != 0 && strcmp(code, "FILE") != 0) continue;
        LynVal *p = lyn_obj();
        lyn_obj_set_str(p, "file", shown(root, lyn_obj_get_str(e, "file", "")));
        lyn_obj_set_int(p, "line", lyn_obj_get_int(e, "line", 0));
        lyn_obj_set_str(p, "message", lyn_obj_get_str(e, "message", ""));
        lyn_arr_push(problems, p);
    }
}

LynVal *lyn_graph_files(const char *root, const char *const *paths, size_t n) {
    Work w = {.pr = {.alone = true}};
    LynVal **errs = (LynVal **)calloc(n + 1, sizeof(LynVal *));
    LynVal *out = lyn_obj(), *files = lyn_arr(), *contexts = lyn_obj(), *problems = lyn_arr();
    for (size_t i = 0; i < n; i++) errs[i] = lyn_arr();
    read_all(&w, root, paths, NULL, errs, n);
    for (size_t i = 0; i < n; i++) {
        LynModule *m = &w.pr.m[i];
        const char *file = shown(root, paths[i]);
        LynVal *comps = lyn_arr();
        for (int k = 0; k < m->nd; k++) {
            LynDecl *d = &m->d[k];
            if (d->kind != D_COMP) continue;
            LynVal *g = lyn_component_graph(m, d), *uses = lyn_arr();
            const LynVal *hooks = lyn_obj_get(g, "hooks"), *assigned = lyn_obj_get(g, "assigned");
            for (size_t h = 0; h < lyn_arr_len(hooks); h++) {
                const LynVal *x = lyn_arr_get(hooks, h);
                if (strcmp(lyn_obj_get_str(x, "kind", ""), "context") != 0) continue;
                const char *key = lyn_obj_get_str(x, "key", ""), *var = lyn_obj_get_str(x, "variable", "");
                bool write = lyn_obj_has(assigned, var);
                graph_use(contexts, "client", key, d->qname, false, lyn_obj_get(x, "default"));
                if (write) graph_use(contexts, "client", key, d->qname, true, NULL);
                LynVal *u = lyn_obj();
                char id[600];
                snprintf(id, sizeof(id), "client:%s", key);
                lyn_obj_set_str(u, "id", id);
                lyn_obj_set_str(u, "key", key);
                lyn_obj_set_str(u, "kind", "client");
                lyn_obj_set_str(u, "access", write ? "write" : "read");
                lyn_obj_set_str(u, "variable", var);
                lyn_arr_push(uses, u);
            }
            LynVal *c = lyn_obj(), *anns = lyn_clone(d->anns);
            for (size_t a = 0; a < anns->u.o.len; a++) lyn_obj_del(anns->u.o.entries[a].val, "_pos");
            lyn_obj_set_str(c, "id", d->qname);
            lyn_obj_set_str(c, "name", d->shown);
            lyn_obj_set_str(c, "file", file);
            lyn_obj_set_int(c, "line", lyn_src_line(&m->src, d->name_at));
            lyn_obj_set_str(c, "kind", "component");
            lyn_obj_set(c, "route", lyn_null());
            lyn_obj_set(c, "layouts", lyn_arr());
            lyn_obj_set(c, "props", lyn_clone(lyn_obj_get(g, "props")));
            lyn_obj_set(c, "renders", lyn_clone(lyn_obj_get(g, "renders")));
            lyn_obj_set(c, "contexts", uses);
            lyn_obj_set(c, "annotations", anns);
            lyn_arr_push(comps, c);
            lyn_free(g);
        }
        graph_problems(problems, errs[i], 0, root);
        lyn_arr_push(files, comps);
    }
    lyn_obj_set(out, "files", files);
    lyn_obj_set(out, "contexts", contexts);
    lyn_obj_set(out, "problems", problems);
    free_all(&w);
    for (size_t i = 0; i < n; i++) lyn_free(errs[i]);
    free(errs);
    return out;
}

LynCompileResult *lyn_compile_source(const char *source, const char *filename) {
    const char *f = filename ? filename : "App.lynroc", *s = source ? source : "";
    LynCompileResult **all = compile_all(NULL, &f, &s, 1, true, "", NULL), *one = all[0];
    free(all);
    return one;
}

LynCompileResult *lyn_compile_file(const char *filepath) {
    LynCompileResult **all = compile_all(NULL, &filepath, NULL, 1, true, "", NULL), *one = all[0];
    free(all);
    return one;
}

void lyn_compile_free(LynCompileResult *res) {
    if (!res) return;
    lyn_free(res->ast);
    free(res->module);
    free(res->roc_src);
    free(res->js_src);
    lyn_free(res->errors);
    free(res);
}

/* ================= What roc says =================
 * "── ✗ type mismatch ──── file.roc:30:12", a text, the line with ^^^ below it, more text */

/* line "line" of a made file is which line of the .lynroc file? */
static int line_of(const char *made, int line) {
    int at = 1, from = 0, base = 0;
    for (const char *p = made; *p && at <= line; at++) {
        if (strncmp(p, "#L", 2) == 0) { base = atoi(p + 2); from = at + 1; }
        const char *e = strchr(p, '\n');
        if (!e) break;
        p = e + 1;
    }
    return base ? base + (line >= from ? line - from : 0) : 1;
}

bool lyn_roc_errors(const char *said, LynCompileResult *const *res, const char *const *paths, size_t n, LynVal *errors) {
    static const char BAD[] = "\xE2\x94\x80\xE2\x94\x80 \xE2\x9C\x97 ", ANY[] = "\xE2\x94\x80\xE2\x94\x80 ";
    LynVal *got = lyn_arr();
    bool unread = false; /* a file that roc couldn't read to its end */
    for (const char *p = said; p && *p;) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (strncmp(p, BAD, sizeof(BAD) - 1) != 0) { p = e ? e + 1 : NULL; continue; }
        char *head = lyn_strndup(p, len), *place = strrchr(head, ' ');
        char file[300] = "";
        int line = 1, col = 1;
        if (place) {
            snprintf(file, sizeof(file), "%s", place + 1);
            char *c2 = strrchr(file, ':');
            if (c2) { col = atoi(c2 + 1); *c2 = '\0'; char *c1 = strrchr(file, ':'); if (c1) { line = atoi(c1 + 1); *c1 = '\0'; } }
        }
        char *title = head + sizeof(BAD) - 1, *te = strstr(title, " \xE2\x94\x80");
        if (te) *te = '\0';
        /* the text below, without the lines of code */
        LynBuf msg; lynbuf_init(&msg);
        lynbuf_puts(&msg, "");
        p = e ? e + 1 : NULL;
        while (p && *p && strncmp(p, ANY, sizeof(ANY) - 1) != 0) {
            const char *pe = p; /* one paragraph */
            bool carets = false;
            const char *stop = p;
            while (*pe && *pe != '\n' && strncmp(pe, ANY, sizeof(ANY) - 1) != 0) {
                size_t l = strcspn(pe, "\n");
                if (l && strspn(pe, " ^") >= l && memchr(pe, '^', l)) carets = true;
                pe += l;
                if (*pe) pe++;
                stop = pe;
            }
            bool count = isdigit((unsigned char)*p) && strstr(p, " found in ") && strstr(p, " found in ") < stop + 1;
            if (count) { p = NULL; break; }
            if (!carets && stop > p && msg.len < 900) {
                if (msg.len) lynbuf_putc(&msg, ' ');
                for (const char *q = p; q < stop; q++) { char x = *q == '\n' ? ' ' : *q; if (x == ' ' && (!msg.len || msg.data[msg.len - 1] == ' ')) continue; lynbuf_putc(&msg, x); }
                while (msg.len && msg.data[msg.len - 1] == ' ') msg.data[--msg.len] = '\0';
            }
            p = *pe == '\n' ? pe + 1 : *pe ? pe : NULL;
        }
        if (msg.len && strstr(msg.data, "trying to use it as: Val") && !strstr(msg.data, "Hint")) lynbuf_puts(&msg, " Hint: Val.from(x) makes a Val.");
        const char *base = strrchr(file, '/');
        base = base ? base + 1 : file;
        char name[200], round[260];
        if (!strstr(base, ".roc")) base = "";
        const char *cycle = strstr(msg.data, "through an import cycle"), *tick = cycle ? strchr(msg.data, '`') : NULL;
        if (tick && strcspn(tick + 1, "`") < sizeof(name)) { /* this message has no place */
            snprintf(name, sizeof(name), "%.*s", (int)strcspn(tick + 1, "`"), tick + 1);
            snprintf(round, sizeof(round), "%.180s.roc", name);
            base = round;
            lynbuf_clear(&msg);
            lynbuf_appendf(&msg, "%s and another file use each other, which Roc doesn't allow. Move what both need into a third file", name);
        }
        LynVal *o = lyn_obj();
        bool hit = false;
        for (size_t i = 0; i < n && !hit; i++) {
            size_t l = strlen(res[i]->module);
            if (strncmp(base, res[i]->module, l) != 0 || strcmp(base + l, ".roc") != 0) continue;
            hit = true;
            lyn_obj_set_str(o, "file", paths[i]);
            lyn_obj_set_int(o, "line", line_of(res[i]->roc_src, line));
        }
        if (!hit) { lyn_obj_set_str(o, "file", n ? paths[0] : "?"); lyn_obj_set_int(o, "line", 1); }
        lyn_obj_set_int(o, "col", hit ? 1 : col);
        lyn_obj_set_str(o, "code", "ROC");
        char *all = (char *)malloc(msg.len + strlen(title) + 8);
        sprintf(all, "%s%s%s", msg.len ? msg.data : title, hit || !*base ? "" : " in ", hit ? "" : base);
        lyn_obj_set_str(o, "message", all);
        free(all);
        lynbuf_free(&msg);
        free(head);
        unread = unread || strncmp(lyn_obj_get_str(o, "message", ""), "I was parsing", 13) == 0;
        lyn_arr_push(got, o);
    }
    /* One forgotten parenthesis, and roc finds dozens of mistakes behind it and in every file that uses this one: say the first of each such file */
    size_t said_of = 0, all = lyn_arr_len(got);
    const char *last = "";
    for (size_t i = 0; i < all && said_of < 100; i++) {
        LynVal *o = lyn_arr_get(got, i);
        const char *file = lyn_obj_get_str(o, "file", "");
        if (unread && (strncmp(lyn_obj_get_str(o, "message", ""), "I was parsing", 13) != 0 || strcmp(file, last) == 0)) continue;
        last = file;
        lyn_arr_push(errors, lyn_clone(o));
        said_of++;
    }
    lyn_free(got);
    return said_of > 0;
}
