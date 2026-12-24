#define _POSIX_C_SOURCE 200809L
#include "lyn_draw.h"
#include "lyn_html.h"
#include "lyn_runtime.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const double SAFE = 9007199254740992.0; /* 2^53 */
static bool is_str(const LynVal *v) { return v && v->type == LYN_STR; }
static bool is_nul(const LynVal *v) { return !v || v->type == LYN_NULL; }

/* ================= Numbers ================= */

/* The first n digits that count, and the power of ten of the first. Halves go up. */
static int digits_of(double v, int n, char *out) {
    char t[128], d[100];
    snprintf(t, sizeof(t), "%.70e", fabs(v));
    char *e = strchr(t, 'e');
    int exp = atoi(e + 1), k = 0;
    for (char *p = t; p < e; p++) if (*p != '.' && *p != ',') d[k++] = *p;
    bool up = d[n] >= '5';
    memcpy(out, d, (size_t)n);
    out[n] = '\0';
    for (int i = n - 1; up && i >= 0; i--) {
        if (out[i] == '9') { out[i] = '0'; if (i == 0) { memmove(out + 1, out, (size_t)n - 1); out[0] = '1'; exp++; } }
        else { out[i]++; up = false; }
    }
    return exp;
}

void lyn_js_number_text(double v, char out[40]) {
    if (isnan(v)) { strcpy(out, "NaN"); return; }
    if (isinf(v)) { strcpy(out, v < 0 ? "-Infinity" : "Infinity"); return; }
    if (v == 0) { strcpy(out, "0"); return; }
    if (v == floor(v) && fabs(v) < SAFE) { snprintf(out, 40, "%.0f", v); return; }
    char d[80];
    int exp = 0, n;
    for (n = 1; n <= 17; n++) { /* the fewest digits that give the same number again */
        char t[100];
        exp = digits_of(v, n, d);
        snprintf(t, sizeof(t), "%c.%se%d", d[0], d + 1, exp);
        if (strtod(t, NULL) == fabs(v)) break;
    }
    if (n > 17) n = 17;
    while (n > 1 && d[n - 1] == '0') n--;
    d[n] = '\0';
    char *o = out;
    if (v < 0) *o++ = '-';
    if (exp >= 0 && exp < 21) {
        int i = 0;
        for (; i <= exp; i++) *o++ = i < n ? d[i] : '0';
        if (i < n) { *o++ = '.'; while (i < n) *o++ = d[i++]; }
        *o = '\0';
    } else if (exp < 0 && exp >= -6) {
        *o++ = '0'; *o++ = '.';
        for (int i = -1; i > exp; i--) *o++ = '0';
        strcpy(o, d);
    } else {
        *o++ = d[0];
        if (n > 1) { *o++ = '.'; strcpy(o, d + 1); o += n - 1; }
        snprintf(o, 8, "e%c%d", exp < 0 ? '-' : '+', abs(exp));
    }
}

static bool blank(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

const char *lyn_js_text(const LynVal *v) {
    if (!v) return "undefined";
    char t[40];
    switch (v->type) {
        case LYN_NULL: return "null";
        case LYN_BOOL: return v->u.b ? "true" : "false";
        case LYN_INT:
            if (v->u.i > (int64_t)SAFE || v->u.i < -(int64_t)SAFE) lyn_js_number_text((double)v->u.i, t);
            else snprintf(t, sizeof(t), "%lld", (long long)v->u.i);
            return lyn_pstr(lyn_strdup(t));
        case LYN_DOUBLE: lyn_js_number_text(v->u.d, t); return lyn_pstr(lyn_strdup(t));
        case LYN_STR: return v->u.s.ptr;
        case LYN_ARR: {
            LynBuf b; lynbuf_init(&b);
            for (size_t i = 0; i < v->u.a.len; i++) { if (i) lynbuf_putc(&b, ','); if (!is_nul(v->u.a.items[i])) lynbuf_puts(&b, lyn_js_text(v->u.a.items[i])); }
            lynbuf_puts(&b, "");
            return lyn_pstr(lynbuf_steal(&b));
        }
        default: return "[object Object]";
    }
}

bool lyn_js_true(const LynVal *v) {
    if (is_nul(v)) return false;
    switch (v->type) {
        case LYN_BOOL: return v->u.b;
        case LYN_INT: return v->u.i != 0;
        case LYN_DOUBLE: return v->u.d != 0 && !isnan(v->u.d);
        case LYN_STR: return v->u.s.len > 0;
        default: return true;
    }
}

/* ================= HTML ================= */

static bool in_list(const char *const *list, const char *s) { for (int i = 0; list[i]; i++) if (lyn_strcasecmp(list[i], s) == 0) return true; return false; }

bool lyn_html_is_bool_attr(const char *name) {
    static const char *const B[] = {"disabled", "checked", "selected", "readonly", "required", "multiple", "hidden", "open", "autofocus", "novalidate", NULL};
    return in_list(B, name);
}

char *lyn_safe_attr_url(const char *attr, const char *url) {
    static const char *const IMG[] = {"src", "poster", "srcset", NULL}, *const OK[] = {"http", "https", "mailto", "tel", "sms", "blob", NULL};
    if (lyn_strcasecmp(attr, "srcset") == 0) {
        const char *p = url;
        for (;;) {
            const char *c = p + strcspn(p, ",");
            while (p < c && strchr(" \t\n\f\r", *p)) p++;
            size_t w = 0;
            while (p + w < c && !strchr(" \t\n\f\r", p[w])) w++;
            char *one = lyn_strndup(p, w), *r = lyn_safe_attr_url("src", one);
            bool ok = strcmp(one, r) == 0;
            free(one); free(r);
            if (!ok) return lyn_strdup("about:blank");
            if (!*c) return lyn_strdup(url);
            p = c + 1;
        }
    }
    LynBuf b; lynbuf_init(&b);
    lynbuf_puts(&b, "");
    const unsigned char *p = (const unsigned char *)url;
    while (*p && *p <= 32) p++;
    for (; *p; p++) if (*p != '\t' && *p != '\n' && *p != '\r') lynbuf_putc(&b, (char)*p);
    size_t n = 0;
    while (isalnum((unsigned char)b.data[n]) || (n && b.data[n] && strchr("+.-", b.data[n]))) n++;
    bool ok = true;
    if (b.data[n] == ':' && isalpha((unsigned char)b.data[0])) {
        char *scheme = lyn_strndup(b.data, n);
        ok = in_list(OK, scheme) || (lyn_strcasecmp(scheme, "data") == 0 && in_list(IMG, attr) && lyn_strncasecmp(b.data, "data:image/", 11) == 0);
        free(scheme);
    }
    lynbuf_free(&b);
    return lyn_strdup(ok ? url : "about:blank");
}

/* The value of a field: that of true is 1, as the browser's runtime has it */
static const char *value_text(const LynVal *v) { return is_nul(v) || (v->type == LYN_BOOL && !v->u.b) ? "" : v->type == LYN_BOOL ? "1" : lyn_js_text(v); }

void lyn_draw_attr(LynBuf *b, const char *an, const LynVal *v) {
    static const char *const WORDS[] = {"draggable", "spellcheck", "contenteditable", NULL},
        *const URLS[] = {"href", "xlink:href", "src", "action", "formaction", "poster", "cite", "srcset", "data", "ping", NULL};
    if (lyn_html_is_bool_attr(an)) { if (lyn_js_true(v) && !(is_str(v) && strcmp(v->u.s.ptr, "0") == 0)) lynbuf_appendf(b, " %s", an); return; }
    if (v && v->type == LYN_BOOL && (in_list(WORDS, an) || !lyn_strncasecmp(an, "aria-", 5))) { lynbuf_appendf(b, " %s=\"%s\"", an, v->u.b ? "true" : "false"); return; }
    if (is_nul(v) || (v->type == LYN_BOOL && !v->u.b)) return;
    if (v->type == LYN_BOOL && strcmp(an, "value") != 0) { lynbuf_appendf(b, " %s=\"\"", an); return; }
    if (v->type == LYN_OBJ) return; /* a map or markup is no attribute */
    const char *s = value_text(v);
    if (!*s && !strcmp(an, "class")) return;
    char *u = in_list(URLS, an) ? lyn_safe_attr_url(an, s) : NULL;
    if (u) s = u;
    lynbuf_appendf(b, " %s=\"", an);
    lyn_html_escape_into(s, strlen(s), b);
    lynbuf_putc(b, '"');
    free(u);
}

void lyn_draw_textarea(LynBuf *b, const LynVal *v) {
    const char *s = value_text(v);
    if (*s == '\n') lynbuf_putc(b, '\n'); /* the parser drops one */
    lyn_html_escape_into(s, strlen(s), b);
}

void lyn_draw_select(LynBuf *b, size_t from, const LynVal *v) {
    char *want = lyn_html_escape(value_text(v));
    LynBuf o; lynbuf_init(&o);
    lynbuf_puts(&o, "");
    char *t = lyn_strndup(b->data + from, b->len - from), *p = t;
    bool done = false;
    for (char *q; !done && (q = strstr(p, "<option")); ) {
        char *e = strchr(q, '>'), *val, *end = NULL;
        if (!e) break;
        *e = '\0';
        val = strstr(q, " value=\"");
        bool hit;
        size_t w = strlen(want);
        if (val) hit = strncmp(val + 8, want, w) == 0 && val[8 + w] == '"';
        else { end = strchr(e + 1, '<'); const char *s = e + 1; while (blank(*s)) s++; hit = end && strncmp(s, want, w) == 0 && strspn(s + w, " \t\r\n") == (size_t)(end - s) - w; }
        lynbuf_puts(&o, p);
        if (hit && !strstr(q, " selected")) lynbuf_puts(&o, " selected");
        lynbuf_putc(&o, '>');
        done = hit;
        p = e + 1;
    }
    lynbuf_puts(&o, p);
    b->len = from;
    b->data[from] = '\0';
    lynbuf_append(b, o.data, o.len);
    lynbuf_free(&o);
    free(t);
    free(want);
}
