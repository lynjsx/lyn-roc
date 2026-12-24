#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE /* realpath, in glibc */
#define _POSIX_C_SOURCE 200809L
#include "lyn_http.h"
#include "lyn_activity.h"
#include "lyn_core.h"

#include "lyn_crypto.h"
#include "lyn_devtools.h"
#include "lyn_lang.h"
#include "lyn_project.h"
#include "lyn_runtime_files.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define LYN_MULTIPART_MAX_BYTES (50 * 1024 * 1024)
#define LYN_MULTIPART_MAX_PARTS 1000
#define LYN_MULTIPART_MAX_HEAD  (16 * 1024) /* the headers of one part */
#define LYN_MULTIPART_MAX_BOUNDARY 200
#define LYN_RPC_MAX_BATCH       100

/* =========================================================================
 * Response Helpers
 * ========================================================================= */

void lyn_http_resp_init(LynHttpResponse *r) {
    memset(r, 0, sizeof(*r));
    r->status = 200;
    r->ctype = lyn_strdup("text/html; charset=utf-8");
    r->headers = lyn_obj();
    r->set_cookies = lyn_arr();
}

void lyn_http_resp_free(LynHttpResponse *r) {
    if (!r) return;
    free(r->ctype);
    lyn_free(r->headers);
    lyn_free(r->set_cookies);
    free(r->body);
    free(r->stream_channels);
    memset(r, 0, sizeof(*r));
}

void lyn_http_resp_set_body(LynHttpResponse *r, int status, const char *ctype, const void *body, size_t len) {
    r->status = status;
    free(r->ctype);
    r->ctype = lyn_strdup(ctype ? ctype : "text/plain; charset=utf-8");
    free(r->body);
    r->body = (char *)malloc(len + 1);
    if (body && len) memcpy(r->body, body, len);
    r->body[len] = '\0';
    r->body_len = len;
}

void lyn_http_resp_set_json(LynHttpResponse *r, int status, const LynVal *val) {
    char *js = lyn_json_stringify(val);
    lyn_http_resp_set_body(r, status, "application/json; charset=utf-8", js, strlen(js));
    free(js);
}

/* H-01 Default Security Headers */
static void apply_security_headers(LynApp *app, LynHttpResponse *r) {
    if (!lyn_obj_has(r->headers, "X-Content-Type-Options"))
        lyn_obj_set_str(r->headers, "X-Content-Type-Options", "nosniff");
    if (!lyn_obj_has(r->headers, "X-Frame-Options"))
        lyn_obj_set_str(r->headers, "X-Frame-Options", "DENY");
    if (!lyn_obj_has(r->headers, "Content-Security-Policy")) /* what no page needs; an app that knows its sources sets more */
        lyn_obj_set_str(r->headers, "Content-Security-Policy", "base-uri 'self'; object-src 'none'; frame-ancestors 'none'");
    if (!lyn_obj_has(r->headers, "Referrer-Policy"))
        lyn_obj_set_str(r->headers, "Referrer-Policy", "strict-origin-when-cross-origin");
    if (!lyn_obj_has(r->headers, "Cross-Origin-Opener-Policy"))
        lyn_obj_set_str(r->headers, "Cross-Origin-Opener-Policy", "same-origin");
    if (!lyn_obj_has(r->headers, "Permissions-Policy"))
        lyn_obj_set_str(r->headers, "Permissions-Policy", "camera=(), microphone=(), geolocation=()");
    if (app && lyn_env_is_prod(&app->env) && !lyn_obj_has(r->headers, "Strict-Transport-Security")) {
        lyn_obj_set_str(r->headers, "Strict-Transport-Security", "max-age=31536000; includeSubDomains");
    }
}

const char *lyn_http_header(const LynVal *headers, const char *name) {
    if (!headers || headers->type != LYN_OBJ || !name) return NULL;
    for (size_t i = 0; i < headers->u.o.len; i++) {
        if (lyn_strcasecmp(headers->u.o.entries[i].key, name) == 0) {
            return lyn_as_str(headers->u.o.entries[i].val, "");
        }
    }
    return NULL;
}

/* ---------------- Is the visitor at this computer? ----------------
 * A connection from 127.0.0.1 isn't enough: a tunnel (ngrok, cloudflared) or a proxy runs on this computer too, and connects
 * from there for a visitor anywhere. Most say in a header for whom, so every address in such a header has to be this
 * computer's as well. Headers can only make a visitor less local: who connects from elsewhere stays remote.
 *
 * What passes on nothing can't be told from a browser here: raw TCP (`ssh -R`, `ngrok tcp`, a port forwarded in a router),
 * and a proxy that isn't set to send X-Forwarded-For, such as nginx with only `proxy_pass`. */

typedef struct { const char *p; size_t n; } Text; /* a part of a header; it may hold any byte */

static Text trimmed(const char *p, size_t n) {
    while (n && (*p == ' ' || *p == '\t')) { p++; n--; }
    while (n && (p[n - 1] == ' ' || p[n - 1] == '\t')) n--;
    return (Text){p, n};
}

static Text text_of(const LynVal *v) { return v && v->type == LYN_STR ? trimmed(v->u.s.ptr, v->u.s.len) : (Text){"", 0}; }

/* 127.0.0.0/8 or ::1, also as ::ffff:127.0.0.1. Only a whole address is one: not 127.1, 0177.0.0.1, 127.example.com or ::1%lo0 */
static bool is_loopback(Text t) {
    static const unsigned char ONE[16] = {[15] = 1}, MAPPED[12] = {[10] = 0xff, [11] = 0xff};
    char s[INET6_ADDRSTRLEN];
    unsigned char a[16];
    if (t.n == 9 && lyn_strncasecmp(t.p, "localhost", 9) == 0) return true;
    if (t.n >= sizeof(s)) return false;
    for (size_t i = 0; i < t.n; i++) if (!t.p[i] || !strchr("0123456789abcdefABCDEF:.", t.p[i])) return false;
    memcpy(s, t.p, t.n);
    s[t.n] = '\0';
    /* 010 is 8 to some programs and 10 to others, and not every inet_pton refuses it */
    const char *colon = strrchr(s, ':'), *part = colon ? colon + 1 : s;
    for (bool dots = strchr(part, '.') != NULL; dots && part; part = strchr(part, '.'), part = part ? part + 1 : NULL)
        if (part[0] == '0' && isdigit((unsigned char)part[1])) return false;
    if (inet_pton(AF_INET, s, a) == 1) return a[0] == 127;
    if (inet_pton(AF_INET6, s, a) != 1) return false;
    return memcmp(a, ONE, 16) == 0 || (memcmp(a, MAPPED, 12) == 0 && a[12] == 127);
}

/* The name or address in localhost:80, 127.0.0.1:80 or [::1]:80, maybe in quotes. What is anything more stays as it is, and is
 * nobody's: a quote that the visitor left open can swallow what the proxy wrote after it */
static Text bare(Text t) {
    if (t.n >= 2 && t.p[0] == '"' && t.p[t.n - 1] == '"') t = trimmed(t.p + 1, t.n - 2);
    if (!t.n) return t;
    bool v6 = t.p[0] == '[';
    const char *end = t.p + t.n, *from = t.p + v6, *to = memchr(t.p, v6 ? ']' : ':', t.n);
    if (!to || (v6 && !memchr(from, ':', (size_t)(to - from)))) return t;
    const char *port = to + v6;
    if (port < end && (*port != ':' || port + 1 == end)) return t;
    for (const char *p = port + 1; p < end; p++) if (*p < '0' || *p > '9') return t;
    return (Text){from, (size_t)(to - from)};
}

/* localhost, *.localhost, 127.0.0.1 or [::1], with any port */
static bool names_this_computer(Text t) {
    t = bare(t);
    if (t.n > 10 && lyn_strncasecmp(t.p + t.n - 10, ".localhost", 10) == 0) {
        for (size_t i = 0; i < t.n; i++) if (!isalnum((unsigned char)t.p[i]) && (!t.p[i] || !strchr("._-", t.p[i]))) return false;
        return true;
    }
    return is_loopback(t);
}

/* Is it the header `want`, or with `ends` one whose name ends like that (X-Original-Forwarded-For)? X_Forwarded_For and
 * X.Forwarded.For are X-Forwarded-For to many servers */
static bool header_is(const char *name, const char *want, bool ends) {
    size_t n = strlen(name), w = strlen(want);
    if (n < w || (!ends && n > w)) return false;
    for (name += n - w; *name; name++, want++) {
        char c = isalnum((unsigned char)*name) ? (char)tolower((unsigned char)*name) : '-';
        if (c != *want) return false;
    }
    return true;
}

/* One of those, or a name that the developer allows in the setting `key` of .env (NULL: none), such as one in /etc/hosts */
static bool names_us(Text t, const LynApp *app, const char *key) {
    char name[256];
    if (names_this_computer(t)) return true;
    t = bare(t);
    if (!key || !t.n || t.n >= sizeof(name) || memchr(t.p, '\0', t.n)) return false;
    for (size_t i = 0; i < t.n; i++) name[i] = (char)tolower((unsigned char)t.p[i]);
    name[t.n] = '\0';
    return lyn_host_in_env_list(app, key, name);
}

static size_t spaces(Text v, size_t at) { while (at < v.n && (v.p[at] == ' ' || v.p[at] == '\t')) at++; return at; }

/* Forwarded (RFC 7239), for="[2001:db8::7]:80";proto=https, for=...: does it name an address or a host elsewhere? It is read
 * from its first letter to its last, and anything that isn't name=value counts as elsewhere: text after a value, or a quote that
 * is left open, could be what a visitor sent to hide what the proxy added behind it. */
static bool forwarded_elsewhere(Text v, const LynApp *app, const char *key, bool *told) {
    char *given = (char *)malloc(v.n + 1);
    bool elsewhere = false;
    for (size_t i = 0; !elsewhere;) {
        while (i < v.n && v.p[i] && strchr(" \t;,", v.p[i])) i++;
        if (i == v.n) break;
        size_t from = i, n = 0;
        while (i < v.n && v.p[i] && (isalnum((unsigned char)v.p[i]) || strchr("!#$%&'*+.^_`|~-", v.p[i]))) i++;
        Text name = {v.p + from, i - from};
        i = spaces(v, i);
        elsewhere = !name.n || i == v.n || v.p[i] != '=';
        if (elsewhere) break;
        i = spaces(v, i + 1);
        if (i < v.n && v.p[i] == '"') {
            for (i++; i < v.n && v.p[i] != '"'; i++) if (v.p[i] != '\\' || ++i < v.n) given[n++] = v.p[i];
            elsewhere = i++ >= v.n;
        } else {
            while (i < v.n && !strchr(" \t;,\"\\", v.p[i])) given[n++] = v.p[i++]; /* (a NUL ends it, too) */
            elsewhere = n == 0;
        }
        i = spaces(v, i);
        elsewhere = elsewhere || (i < v.n && v.p[i] != ';' && v.p[i] != ',');
        Text what = trimmed(given, n);
        if (name.n == 3 && lyn_strncasecmp(name.p, "for", 3) == 0) { elsewhere = elsewhere || !is_loopback(bare(what)); *told = true; }
        if (name.n == 4 && lyn_strncasecmp(name.p, "host", 4) == 0) elsewhere = elsewhere || (what.n && !names_us(what, app, key));
    }
    free(given);
    return elsewhere;
}

/* The header that says the request was made for somebody elsewhere, or that a proxy sent it which doesn't say for whom
 * (*silent); NULL when there is none */
static const char *sent_from_elsewhere(const LynVal *hdrs, const LynApp *app, const char *key, bool *silent) {
    static const char *const ADDRESSES[] = {"forwarded-for", "real-ip", "connecting-ip", "client-ip"};
    const char *passed = NULL;
    bool told = false;
    *silent = false;
    for (size_t i = 0; hdrs && hdrs->type == LYN_OBJ && i < hdrs->u.o.len; i++) {
        const char *name = hdrs->u.o.entries[i].key;
        Text v = text_of(hdrs->u.o.entries[i].val);
        if (!v.n) continue;
        if (name[strcspn(name, " \t\r\n\v\f")]) return name; /* no header has such a name: two lines that became one */
        bool rfc = header_is(name, "forwarded", true), host = header_is(name, "x-forwarded-host", false), list = host;
        for (size_t k = 0; k < sizeof(ADDRESSES) / sizeof(*ADDRESSES); k++) list = list || header_is(name, ADDRESSES[k], true);
        bool other = strlen(name) > 12 && lyn_strncasecmp(name, "x", 1) == 0 && lyn_strncasecmp(name + 2, "forwarded", 9) == 0;
        if (!list && !rfc && !other && !header_is(name, "via", false)) continue;
        if (!passed) passed = name;
        if (rfc && forwarded_elsewhere(v, app, key, &told)) return name;
        const char *end = list ? v.p + v.n : v.p;
        for (const char *p = v.p, *q; p < end; p = q + 1) {
            for (q = p; q < end && *q != ','; q++) {}
            Text part = trimmed(p, (size_t)(q - p));
            size_t said = 0;
            for (size_t k = 0; k < part.n; k++) if (!strchr("\" \t", part.p[k]) || !part.p[k]) said++;
            if (!said) continue;
            if (host ? !names_us(part, app, key) : !is_loopback(bare(part))) return name;
            if (!host) told = true;
        }
    }
    *silent = !told && passed != NULL;
    return told ? NULL : passed;
}

/* It starts from the address that connected ("peer"), never from the one that TRUSTED_PROXIES takes from a header ("ip").
 * Without one nobody knows who it is. */
bool lyn_http_is_this_computer(const LynVal *req, const char **why) { return lyn_http_is_this_computer_as(NULL, NULL, req, why); }

bool lyn_http_is_this_computer_as(const LynApp *app, const char *key, const LynVal *req, const char **why) {
    static _Thread_local char say[240];
    const char *dummy;
    if (!why) why = &dummy;
    const LynVal *hdrs = lyn_obj_get(req, "headers");
    if (!is_loopback(text_of(lyn_obj_get(req, "peer")))) { *why = "only for this computer"; return false; }
    bool silent;
    const char *header = sent_from_elsewhere(hdrs, app, key, &silent);
    if (header) {
        snprintf(say, sizeof(say), silent ? "not through a proxy that doesn't say for whom (it sent %.60s): let it send X-Forwarded-For"
                                          : "not through a proxy or tunnel for somebody elsewhere (%.60s): open it at localhost, on the port that " LYN_TOOL " serve shows", header);
        *why = say;
        return false;
    }
    Text host = {"", 0};
    for (size_t i = 0; hdrs && hdrs->type == LYN_OBJ && i < hdrs->u.o.len && !host.n; i++)
        if (header_is(hdrs->u.o.entries[i].key, "host", false)) host = text_of(hdrs->u.o.entries[i].val);
    if (!names_us(host, app, key)) { *why = LYN_WHY_NAME; return false; }
    return true;
}

/* True when the browser says the request comes from another site, or the Origin is not the host that
 * was asked. A request with neither header is no browser's: cross-site forgery needs a browser. */
bool lyn_http_is_cross_site(const LynVal *req) {
    LynVal *hdrs = lyn_obj_get(req, "headers");
    const char *sfs = lyn_http_header(hdrs, "Sec-Fetch-Site");
    if (sfs && lyn_strcasecmp(sfs, "same-origin") != 0 && lyn_strcasecmp(sfs, "none") != 0) return true;
    const char *origin = lyn_http_header(hdrs, "Origin");
    if (!origin) return false;
    const char *host = lyn_http_header(hdrs, "Host");
    const char *oh = strstr(origin, "://");
    if (!oh || !host || !*host) return true; /* "null" too */
    return lyn_strcasecmp(oh + 3, host) != 0;
}

/* Development tools (Studio, reload, the open console): never in production, only for a browser on
 * this computer that asked for this computer by name, and not on another site's behalf. */
bool lyn_http_dev_allowed(const LynApp *app, const LynVal *req, const char **why) {
    const char *dummy;
    if (!why) why = &dummy;
    if (!app || lyn_env_is_prod(&app->env)) { *why = "off in production"; return false; }
    if (!lyn_http_is_this_computer(req, why)) return false;
    if (lyn_http_is_cross_site(req)) { *why = "not from another site"; return false; }
    return true;
}

/* What an error tells (its message, paths, source code) is for the developer: a browser at this computer, by the rule that
 * Studio has, and never in production */
bool lyn_http_sees_errors(const LynApp *app, const LynVal *req) {
    return app && !lyn_env_is_prod(&app->env) && lyn_http_is_this_computer_as(app, "LYN_STUDIO_HOSTS", req, NULL);
}

/* Signing in to the Admin Console with one click and no password: for the developer at this computer, until LYN_ADMIN_PASSWORD
 * or LYN_ADMIN_PASSWORD_HASH says who may come in. The sessions it makes work only while this is true (lyn_req_init). */
bool lyn_http_quick_sign_in(const LynApp *app, const LynVal *req) {
    return app && !lyn_env_is_prod(&app->env) && !*lyn_env_get(&app->env, "LYN_ADMIN_PASSWORD", "") &&
           !*lyn_env_get(&app->env, "LYN_ADMIN_PASSWORD_HASH", "") && lyn_http_is_this_computer(req, NULL);
}

/* =========================================================================
 * Route Matcher (:param and [param])
 * ========================================================================= */

bool lyn_route_match(const char *pattern, const char *path, LynVal *params_out) {
    if (!pattern || !path) return false;
    /* Normalize trailing slashes except root "/" */
    size_t plen = strlen(pattern), ulen = strlen(path);
    while (plen > 1 && pattern[plen - 1] == '/') plen--;
    while (ulen > 1 && path[ulen - 1] == '/') ulen--;

    const char *p = pattern, *pe = pattern + plen;
    const char *u = path,    *ue = path + ulen;
    if (p < pe && *p == '/') p++;
    if (u < ue && *u == '/') u++;

    while (p < pe && u < ue) {
        const char *ps = (const char *)memchr(p, '/', (size_t)(pe - p));
        const char *us = (const char *)memchr(u, '/', (size_t)(ue - u));
        size_t pseg = ps ? (size_t)(ps - p) : (size_t)(pe - p);
        size_t useg = us ? (size_t)(us - u) : (size_t)(ue - u);

        if (pseg > 1 && p[0] == ':') {
            if (params_out) {
                char *k = lyn_strndup(p + 1, pseg - 1);
                char *v = lyn_path_decode(u, useg);
                lyn_obj_set_str(params_out, k, v);
                free(k); free(v);
            }
        } else if (pseg > 2 && ((p[0] == '[' && p[pseg - 1] == ']') || (p[0] == '{' && p[pseg - 1] == '}'))) {
            if (params_out) {
                char *k = lyn_strndup(p + 1, pseg - 2);
                char *v = lyn_path_decode(u, useg);
                lyn_obj_set_str(params_out, k, v);
                free(k); free(v);
            }
        } else {
            if (pseg != useg || memcmp(p, u, pseg) != 0) return false;
        }
        p = ps ? ps + 1 : pe;
        u = us ? us + 1 : ue;
    }
    return (p == pe && u == ue);
}

/* =========================================================================
 * Multipart Parser (H-06: max 50 MB / 1000 parts + H-11 MIME sniffing)
 * ========================================================================= */

/* name="..." of a part; only as a word of its own, so not inside filename="..." */
static bool part_value(const char *hdrs, const char *key, char *out, size_t cap) {
    size_t kl = strlen(key);
    for (const char *p = hdrs; (p = strstr(p, key)) != NULL; p += kl) {
        if (p == hdrs || (p[-1] != ' ' && p[-1] != ';' && p[-1] != '\t') || p[kl] != '=' || p[kl + 1] != '"') continue;
        size_t n = 0;
        for (const char *q = p + kl + 2; *q && *q != '"' && n + 1 < cap; q++) out[n++] = *q;
        out[n] = '\0';
        return true;
    }
    return false;
}

/* The last part of the path, without control characters and without dots in front; "file" when nothing is left */
static void clean_file_name(char *name) {
    if (!*name) return;
    char *from = name, *to = name;
    for (char *p = name; *p; p++) if (*p == '/' || *p == '\\') from = p + 1;
    for (; *from; from++) {
        if ((unsigned char)*from < 0x20 || *from == 0x7f || strchr("\"<>|:*?", *from)) continue;
        if (to > name || (*from != '.' && *from != ' ')) *to++ = *from; /* (the first that stays: "<.htaccess" is .htaccess too) */
    }
    *to = '\0';
    if (!*name) memcpy(name, "file", 5);
}

LynVal *lyn_parse_multipart(const char *content_type, const char *body, size_t body_len,
                            char *err_buf, size_t err_cap) {
    if (err_buf && err_cap) err_buf[0] = '\0';
    if (body_len > LYN_MULTIPART_MAX_BYTES) {
        if (err_buf) snprintf(err_buf, err_cap, "Multipart body exceeds 50 MB limit (H-06)");
        return NULL;
    }
    const char *b = content_type ? strstr(content_type, "boundary=") : NULL;
    if (!b) return lyn_obj();
    b += 9;
    char boundary[256] = "--";
    size_t bl = 2;
    if (*b == '"') b++;
    while (*b && *b != ';' && *b != '"' && !isspace((unsigned char)*b) && bl < sizeof(boundary) - 1) {
        boundary[bl++] = *b++;
    }
    boundary[bl] = '\0';
    if (bl == 2 || bl > 2 + LYN_MULTIPART_MAX_BOUNDARY) {
        if (err_buf) snprintf(err_buf, err_cap, "Invalid multipart boundary");
        return NULL;
    }

    LynVal *res = lyn_obj();
    LynVal *fields = lyn_obj();
    LynVal *files = lyn_arr();
    const char *cur = body;
    const char *end = body + body_len;
    int parts = 0;

    while (cur < end) {
        const char *pos = NULL;
        for (const char *s = cur; s + bl <= end; s++) {
            if (memcmp(s, boundary, bl) == 0) { pos = s; break; }
        }
        if (!pos) break;
        pos += bl;
        if (pos + 2 <= end && pos[0] == '-' && pos[1] == '-') break;
        if (pos + 2 <= end && pos[0] == '\r' && pos[1] == '\n') pos += 2;

        if (++parts > LYN_MULTIPART_MAX_PARTS) {
            lyn_free(fields); lyn_free(files); lyn_free(res);
            if (err_buf) snprintf(err_buf, err_cap, "Multipart exceeds 1000 parts limit (H-06)");
            return NULL;
        }
        const char *next = NULL;
        for (const char *s = pos; s + bl <= end; s++) {
            if (memcmp(s, boundary, bl) == 0) { next = s; break; }
        }
        if (!next) break;
        const char *part_end = next;
        if (part_end >= pos + 2 && part_end[-2] == '\r' && part_end[-1] == '\n') part_end -= 2;

        const char *hdr_end = NULL;
        for (const char *s = pos; s + 4 <= part_end && s - pos <= LYN_MULTIPART_MAX_HEAD; s++) {
            if (memcmp(s, "\r\n\r\n", 4) == 0) { hdr_end = s; break; }
        }
        if (!hdr_end) {
            lyn_free(fields); lyn_free(files); lyn_free(res);
            if (err_buf) snprintf(err_buf, err_cap, "A part of the form has no end of its headers within 16 KB");
            return NULL;
        }
        if (hdr_end) {
            char *hdrs = lyn_strndup(pos, (size_t)(hdr_end - pos));
            const char *pdata = hdr_end + 4;
            size_t plen = (size_t)(part_end - pdata);
            char name[128] = "", fname[256] = "";
            part_value(hdrs, "name", name, sizeof(name));
            bool is_file = part_value(hdrs, "filename", fname, sizeof(fname));
            clean_file_name(fname);
            if (is_file && !fname[0] && plen == 0) {
                /* a file field in which nothing was chosen */
            } else if (is_file) {
                const char *mime = lyn_sniff_mime((const uint8_t *)pdata, plen, fname);
                LynVal *fo = lyn_obj();
                lyn_obj_set_str(fo, "field", name);
                lyn_obj_set_str(fo, "filename", fname);
                lyn_obj_set_str(fo, "mime", mime);
                lyn_obj_set_bool(fo, "safe", lyn_mime_is_safe_upload(mime));
                lyn_obj_set_int(fo, "size", (int64_t)plen);
                lyn_obj_set(fo, "data", lyn_strn(pdata, plen));
                lyn_arr_push(files, fo);
            } else if (name[0]) {
                lyn_obj_set(fields, name, lyn_strn(pdata, plen));
            }
            free(hdrs);
        }
        cur = next;
    }
    lyn_obj_set(res, "fields", fields);
    lyn_obj_set(res, "files", files);
    return res;
}

/* =========================================================================
 * Browser runtime (built into the binary) and static files (H-10)
 * ========================================================================= */

const LynRuntimeFile *lyn_runtime_file(const char *name) {
    for (const LynRuntimeFile *f = lyn_runtime_files; name && f->name; f++)
        if (strcmp(f->name, name) == 0) return f;
    return NULL;
}

static char g_runtime_version[17];

static void runtime_version_init(void) {
    LynBuf all; lynbuf_init(&all);
    char hex[65];
    for (const LynRuntimeFile *f = lyn_runtime_files; f->name; f++) if (!strchr(f->name, '/')) lynbuf_append(&all, (const char *)f->data, f->len);
    lyn_sha256_hex((const uint8_t *)all.data, all.len, hex);
    memcpy(g_runtime_version, hex, 12);
    lynbuf_free(&all);
}

const char *lyn_runtime_version(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, runtime_version_init);
    return g_runtime_version;
}

static const char *static_mime(const char *name) {
    static const char *const T[][2] = {
        {".html","text/html; charset=utf-8"},{".htm","text/html; charset=utf-8"},{".css","text/css; charset=utf-8"},
        {".js","text/javascript; charset=utf-8"},{".mjs","text/javascript; charset=utf-8"},{".json","application/json; charset=utf-8"},
        {".map","application/json; charset=utf-8"},{".svg","image/svg+xml"},{".png","image/png"},{".jpg","image/jpeg"},
        {".jpeg","image/jpeg"},{".gif","image/gif"},{".webp","image/webp"},{".avif","image/avif"},{".ico","image/x-icon"},
        {".txt","text/plain; charset=utf-8"},{".csv","text/csv; charset=utf-8"},{".xml","application/xml; charset=utf-8"},
        {".pdf","application/pdf"},{".woff2","font/woff2"},{".woff","font/woff"},{".ttf","font/ttf"},{".wasm","application/wasm"},
        {".webmanifest","application/manifest+json"},{".mp4","video/mp4"},{".webm","video/webm"},{".mp3","audio/mpeg"},{NULL,NULL}};
    const char *dot = strrchr(name, '.');
    for (int i = 0; dot && T[i][0]; i++) if (lyn_strcasecmp(dot, T[i][0]) == 0) return T[i][1];
    return "application/octet-stream";
}

/* A page or an endpoint with just this address: it comes before a file of public/ with the same name, and no file is looked for */
static bool is_address(const LynApp *app, const char *path) {
    const LynVal *const both[] = {app->routes, app->endpoints};
    for (int k = 0; k < 2; k++)
        for (size_t i = 0; i < lyn_arr_len(both[k]); i++) if (strcmp(lyn_obj_get_str(lyn_arr_get(both[k], i), "path", ""), path) == 0) return true;
    return false;
}

/* A file of public/. The path is the raw one of the URL: decoded once here, then checked, so "%2e%2e"
 * and "%2f" are caught and "%252e" is just a strange name. */
static bool serve_public_file(const char *public_dir, const char *url_path, const LynVal *headers, LynHttpResponse *resp) {
    while (*url_path == '/') url_path++;
    if (!*url_path || strstr(url_path, "%00")) return false;
    char *rel = lyn_path_decode(url_path, strlen(url_path));
    bool done = false;
    char root_rp[PATH_MAX], cand[PATH_MAX], file_rp[PATH_MAX];
    struct stat st;
    if (strchr(rel, '\\') || strstr(rel, "..") || lyn_path_has_dotfile(rel, strlen(rel))) goto out;
    if (!public_dir || !realpath(public_dir, root_rp)) goto out;
    if ((size_t)snprintf(cand, sizeof(cand), "%s/%s", root_rp, rel) >= sizeof(cand) || !realpath(cand, file_rp)) goto out;
    size_t rlen = strlen(root_rp);
    if (strncmp(file_rp, root_rp, rlen) != 0 || file_rp[rlen] != '/') goto out;
    if (stat(file_rp, &st) != 0 || !S_ISREG(st.st_mode)) goto out;
    char etag[64];
    snprintf(etag, sizeof(etag), "\"%llx-%llx\"", (long long)st.st_mtime, (long long)st.st_size);
    lyn_obj_set_str(resp->headers, "ETag", etag);
    lyn_obj_set_str(resp->headers, "Cache-Control", "public, max-age=300");
    const char *inm = lyn_http_header(headers, "If-None-Match");
    if (inm && strcmp(inm, etag) == 0) {
        lyn_http_resp_set_body(resp, 304, static_mime(rel), "", 0);
        done = true; goto out;
    }
    size_t flen = 0;
    char *data = lyn_read_file_alloc(file_rp, &flen);
    if (!data) goto out;
    lyn_http_resp_set_body(resp, 200, static_mime(rel), data, flen);
    free(data);
    done = true;
out:
    free(rel);
    return done;
}

/* /_lyn/assets/lyn.js, also as /_lyn/lyn.js */
static bool serve_runtime_file(const char *path, const LynVal *query, LynHttpResponse *resp) {
    const char *name = strncmp(path, "/_lyn/assets/", 13) == 0 ? path + 13 : path + 6;
    if (strchr(name, '/')) return false; /* kit/, new/, ui/, port/ are internal */
    const LynRuntimeFile *f = lyn_runtime_file(name);
    if (!f) return false;
    /* with the current ?v= the address changes when the content does */
    bool current = strcmp(lyn_obj_get_str(query, "v", ""), lyn_runtime_version()) == 0;
    lyn_obj_set_str(resp->headers, "Cache-Control", current ? "public, max-age=31536000, immutable" : "no-cache");
    lyn_http_resp_set_body(resp, 200, static_mime(name), f->data, f->len);
    return true;
}

static void json_error(LynHttpResponse *resp, int status, const char *msg) {
    LynVal *e = lyn_obj();
    lyn_obj_set_bool(e, "ok", false);
    lyn_obj_set_str(e, "error", msg);
    lyn_http_resp_set_json(resp, status, e);
    lyn_free(e);
}

/* =========================================================================
 * /_lyn/rpc: server functions that browser code calls
 * ========================================================================= */

/* {name: value}, as the forms of the Admin Console send it, for a function that names its parameters */
static bool named_args_ok(LynReqCtx *rc, const char *fn, const LynVal *args) {
    const LynVal *meta = lyn_obj_get(rc->app->functions, lyn_obj_get_str(rc->app->rpc, fn, "")), *params = lyn_obj_get(meta, "params");
    if (!meta || lyn_obj_get_bool(meta, "takesAll", false)) return meta && lyn_obj_has(lyn_obj_get(meta, "annotations"), "Admin");
    for (size_t i = 0; i < args->u.o.len; i++) {
        bool there = false;
        for (size_t k = 0; k < lyn_arr_len(params) && !there; k++)
            there = strcmp(lyn_obj_get_str(lyn_arr_get(params, k), "name", ""), args->u.o.entries[i].key) == 0;
        if (!there) return false;
    }
    return true;
}

static LynVal *rpc_one(LynReqCtx *rc, const char *fn, const LynVal *args, int *status, char *err, size_t cap) {
    if (args && args->type == LYN_OBJ && lyn_obj_has(rc->app->rpc, fn) && named_args_ok(rc, fn, args))
        return lyn_eval_function(rc, fn, args, true, status, err, cap);
    if (args && args->type != LYN_ARR && args->type != LYN_NULL) {
        *status = 422;
        snprintf(err, cap, "args must be a list");
        return NULL;
    }
    return lyn_eval_function(rc, fn, args && args->type == LYN_ARR ? args : NULL, true, status, err, cap);
}

/* What lyn_throw_invalid said about each field */
static void with_fields(LynReqCtx *rc, LynVal *out) {
    if (rc->err_fields) lyn_obj_set(out, "errors", lyn_clone(rc->err_fields));
}

/* The error in an answer in JSON. What lyn_throw says is for everybody; where a server's fault (5xx) was said is for the developer */
static void set_error(LynReqCtx *rc, LynVal *out, const char *msg) {
    lyn_obj_set_str(out, "error", msg);
    if (rc->err_status < 500 || !rc->err_line || !lyn_http_sees_errors(rc->app, rc->req)) return;
    lyn_obj_set_str(out, "file", lyn_paths_rel(rc->app->paths, rc->err_file));
    lyn_obj_set_int(out, "line", rc->err_line);
}

static void handle_rpc(LynReqCtx *rc, LynHttpResponse *resp) {
    LynVal *headers = lyn_obj_get(rc->req, "headers");
    if (strcmp(lyn_obj_get_str(rc->req, "method", "GET"), "POST") != 0) {
        lyn_obj_set_str(resp->headers, "Allow", "POST");
        json_error(resp, 405, "RPC requires POST");
        return;
    }
    const char *xrpc = lyn_http_header(headers, "X-Lyn-Rpc");
    if (!xrpc || strcmp(xrpc, "1") != 0) { json_error(resp, 403, "Missing X-Lyn-Rpc: 1 header"); return; }
    const char *ct = lyn_http_header(headers, "Content-Type");
    if (!ct || lyn_strncasecmp(ct, "application/json", 16) != 0) { json_error(resp, 415, "RPC requires application/json"); return; }

    LynVal *rawv = lyn_obj_get(rc->req, "raw_body");
    const char *raw = (rawv && rawv->type == LYN_STR) ? rawv->u.s.ptr : "";
    size_t rlen = (rawv && rawv->type == LYN_STR) ? rawv->u.s.len : 0;
    char jerr[160] = "";
    LynVal *payload = lyn_json_parse_ex(raw, rlen, LYN_JSON_MAX_SIZE, LYN_JSON_MAX_DEPTH, jerr, sizeof(jerr));
    if (!payload || payload->type != LYN_OBJ) {
        lyn_free(payload);
        json_error(resp, rlen > LYN_JSON_MAX_SIZE ? 413 : 400, jerr[0] ? jerr : "Invalid JSON RPC body");
        return;
    }

    LynVal *batch = lyn_obj_get(payload, "batch");
    LynVal *out = lyn_obj();
    int status = 200;
    if (batch && batch->type == LYN_ARR) {
        if (lyn_arr_len(batch) > LYN_RPC_MAX_BATCH) {
            json_error(resp, 400, "RPC batch exceeds max 100 calls");
            lyn_free(payload); lyn_free(out);
            return;
        }
        LynVal *results = lyn_arr();
        for (size_t i = 0; i < lyn_arr_len(batch); i++) {
            LynVal *item = lyn_arr_get(batch, i);
            int st = 200; char eb[512] = "";
            LynVal *rv = rpc_one(rc, lyn_obj_get_str(item, "fn", ""), lyn_obj_get(item, "args"), &st, eb, sizeof(eb));
            LynVal *ro = lyn_obj();
            lyn_obj_set_bool(ro, "ok", rv != NULL);
            if (rv) lyn_obj_set(ro, "result", rv);
            else { lyn_obj_set_int(ro, "status", st); set_error(rc, ro, eb[0] ? eb : "RPC failed"); if (st == 422) with_fields(rc, ro); }
            lyn_arr_push(results, ro);
        }
        lyn_obj_set_bool(out, "ok", true);
        lyn_obj_set(out, "results", results);
    } else {
        char eb[512] = "";
        LynVal *rv = rpc_one(rc, lyn_obj_get_str(payload, "fn", ""), lyn_obj_get(payload, "args"), &status, eb, sizeof(eb));
        lyn_obj_set_bool(out, "ok", rv != NULL);
        if (rv) { lyn_obj_set(out, "result", rv); status = 200; }
        else { set_error(rc, out, eb[0] ? eb : "RPC failed"); if (status < 400) status = 400; if (status == 422) with_fields(rc, out); }
        if (status == 429 && rc->retry_after > 0) {
            char ra[16]; snprintf(ra, sizeof(ra), "%d", rc->retry_after);
            lyn_obj_set_str(resp->headers, "Retry-After", ra);
        }
    }
    lyn_http_resp_set_json(resp, status, out);
    lyn_free(out);
    lyn_free(payload);
}

/* =========================================================================
 * /_lyn/live (H-19: nothing without a rule) and event streams
 * ========================================================================= */

#define LIVE_MAX_CHANNELS 32

/* 0 = every channel may be read, else the status */
static int live_authorize(LynReqCtx *rc, const char *channels) {
    if (!channels || !*channels) return 400;
    char *uid = rc->user ? lyn_to_cstr_alloc(lyn_obj_get(rc->user, "id")) : lyn_strdup("");
    const char *role = rc->user ? lyn_obj_get_str(rc->user, "role", "") : "";
    char *copy = lyn_strdup(channels);
    int status = 0, n = 0;
    for (char *tok = copy; tok && !status;) {
        char *comma = strchr(tok, ',');
        if (comma) *comma = '\0';
        if (++n > LIVE_MAX_CHANNELS) status = 400;
        else if (!lyn_live_authorize(&rc->app->live, tok, uid, role)) status = 403;
        tok = comma ? comma + 1 : NULL;
    }
    free(copy); free(uid);
    return status;
}

static void handle_live(LynReqCtx *rc, LynHttpResponse *resp) {
    LynVal *q = lyn_obj_get(rc->req, "query");
    LynVal *hdrs = lyn_obj_get(rc->req, "headers");
    const char *channels = lyn_obj_get_str(q, "channels", lyn_obj_get_str(q, "channel", ""));
    int64_t since = strtoll(lyn_obj_get_str(q, "since", "0"), NULL, 10);
    bool stream = strcmp(lyn_obj_get_str(q, "stream", "0"), "1") == 0;

    int st = live_authorize(rc, channels);
    if (st) { json_error(resp, st, st == 400 ? "Name 1 to 32 channels" : "Channel access denied"); return; }
    lyn_obj_set_str(resp->headers, "Cache-Control", "no-store");
    if (stream) {
        const char *last = lyn_http_header(hdrs, "Last-Event-ID");
        resp->stream = LYN_STREAM_LIVE;
        resp->stream_channels = lyn_strdup(channels);
        resp->stream_since = last ? strtoll(last, NULL, 10) : since;
        return;
    }
    int64_t latest = 0;
    LynVal *events = lyn_live_since(&rc->app->live, channels, since, &latest);
    char *etag = lyn_live_etag(latest);
    lyn_obj_set_str(resp->headers, "ETag", etag);
    const char *inm = lyn_http_header(hdrs, "If-None-Match");
    if (inm && strcmp(inm, etag) == 0 && lyn_arr_len(events) == 0) {
        lyn_http_resp_set_body(resp, 304, "application/json", "", 0);
        lyn_free(events);
    } else {
        LynVal *out = lyn_obj();
        lyn_obj_set_int(out, "cursor", latest);
        lyn_obj_set(out, "events", events);
        lyn_http_resp_set_json(resp, 200, out);
        lyn_free(out);
    }
    free(etag);
}

bool lyn_http_stream_allowed(LynApp *app, LynVal *req, const char *channels) {
    LynReqCtx rc;
    lyn_rt_lock();
    lyn_req_init(&rc, app, req);
    bool ok = live_authorize(&rc, channels) == 0;
    lyn_req_free(&rc);
    lyn_rt_unlock();
    return ok;
}

bool lyn_http_stream_next(LynApp *app, const LynHttpResponse *resp, int64_t *since, LynBuf *out) {
    if (resp->stream == LYN_STREAM_HMR) {
        /* The browser keeps the first message and compares: a new "code" means "fetch the page again".
         * A change of code restarts the worker, so within one stream only "css" changes. */
        char *css = lyn_app_css_version(app);
        LynVal *h = lyn_obj();
        lyn_obj_set_str(h, "code", app->code_version);
        lyn_obj_set_str(h, "css", css);
        char *js = lyn_json_stringify(h);
        uint64_t mix = 0; /* unsigned: it may wrap */
        for (const char *p = js; *p; p++) mix = mix * 31 + (unsigned char)*p;
        int64_t sum = (int64_t)(mix >> 1) + 1;
        if (sum != *since) lynbuf_appendf(out, "%sdata: %s\n\n", *since == 0 ? "retry: 300\n" : "", js);
        *since = sum;
        free(js); free(css); lyn_free(h);
        return true;
    }
    int64_t latest = 0;
    LynVal *events = lyn_live_since(&app->live, resp->stream_channels, *since, &latest);
    for (size_t i = 0; i < lyn_arr_len(events); i++) {
        LynVal *ev = lyn_arr_get(events, i);
        char *js = lyn_json_stringify(ev);
        lynbuf_appendf(out, "id: %lld\ndata: %s\n\n", (long long)lyn_obj_get_int(ev, "cursor", 0), js);
        free(js);
    }
    lyn_free(events);
    *since = latest; /* also when that is less: a visitor's own number, or the clock was set back (what comes next would be told again and again) */
    return true;
}

/* =========================================================================
 * One request
 * ========================================================================= */

static bool is_read_method(const char *m) {
    return strcmp(m, "GET") == 0 || strcmp(m, "HEAD") == 0 || strcmp(m, "OPTIONS") == 0;
}

/* A short page for "you may not" and "not found" when the app has none of its own */
static void plain_page(LynHttpResponse *resp, int status, const char *title) {
    char html[256];
    int n = snprintf(html, sizeof(html), "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\" /><title>%s</title></head>"
                     "<body><h1>%d %s</h1></body></html>\n", title, status, title);
    lyn_http_resp_set_body(resp, status, "text/html; charset=utf-8", html, (size_t)n);
}

/* The app stopped while the page was drawn: no half page and no 200. The visitor learns the reason only when it was
 * written for them (Lyn.throw! below 500), the developer always. */
static bool drawing_failed(LynReqCtx *rc, LynHttpResponse *resp, const char *cname) {
    if (!rc->draw_status) return false;
    char text[512];
    int status = rc->draw_status;
    lyn_error_text(rc, status, cname, rc->draw_msg, text, sizeof(text));
    char title[16];
    snprintf(title, sizeof(title), rc->dev && status >= 500 ? "Lyn error" : "%d", status); /* what hmr.js looks for */
    LynBuf b; lynbuf_init(&b);
    lynbuf_appendf(&b, "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\" /><title>%s</title>%s</head><body><h1>%d</h1><pre style=\"white-space:pre-wrap\">",
                   title, rc->dev ? "<meta name=\"lyn-hmr\" content=\"/_lyn/hmr\" />" : "", status);
    lyn_html_escape_into(text, strlen(text), &b);
    if (status >= 500 && rc->err_line && lyn_http_sees_errors(rc->app, rc->req)) {
        lynbuf_puts(&b, "\n\n");
        lyn_html_escape_into(rc->err_file, strlen(rc->err_file), &b);
        lynbuf_appendf(&b, ":%d", rc->err_line);
    }
    lynbuf_puts(&b, "</pre>");
    if (rc->dev) lynbuf_puts(&b, "<script src=\"/_lyn/assets/lyn.js\"></script><script src=\"/_lyn/assets/hmr.js\"></script>");
    lynbuf_puts(&b, "</body></html>\n");
    lyn_http_resp_set_body(resp, status, "text/html; charset=utf-8", b.data, b.len);
    lynbuf_free(&b);
    return true;
}

/* An error of the development server for everybody but the developer. (A page that is open shows the title and the text over
 * itself, with these line breaks: runtime/dist/hmr.js) */
static const char ERROR_FOR_OTHERS[] = "<!DOCTYPE html>\n<html lang=\"en\">\n<head><meta charset=\"utf-8\" /><title>Lyn error</title></head>\n"
    "<body>\n<h1>Something went wrong</h1>\n<p>The details are in the terminal of the development server, and in a browser on the developer's own computer.</p>\n</body>\n</html>\n";

/* Is it code that asks, and not a browser that opens a page? */
static bool wants_json(const LynVal *req) {
    const LynVal *hdrs = lyn_obj_get(req, "headers");
    const char *accept = lyn_http_header(hdrs, "Accept"), *type = lyn_http_header(hdrs, "Content-Type");
    return lyn_http_header(hdrs, "X-Lyn-Rpc") || lyn_http_header(hdrs, "X-Lyn-Admin") || (accept && strstr(accept, "json") && !strstr(accept, "text/html")) ||
           (type && lyn_strncasecmp(type, "application/json", 16) == 0) || strncmp(lyn_obj_get_str(req, "path", ""), "/api/", 5) == 0;
}

static void page_result(LynReqCtx *rc, LynHttpResponse *resp, char *doc) {
    lyn_http_resp_set_body(resp, rc->page.status, "text/html; charset=utf-8", doc, strlen(doc));
    free(doc);
}

/* Puts the layout around the page and the document around both */
static void finish_page(LynReqCtx *rc, LynHttpResponse *resp, char *body, const char *cname, bool no_layout) {
    LynApp *app = rc->app;
    if (drawing_failed(rc, resp, cname)) { free(body); return; }
    bool whole = lyn_strncasecmp(body, "<!doctype", 9) == 0;
    if (app->layout_comp && !no_layout && !whole && strcmp(cname, app->layout_comp) != 0) {
        LynVal *lp = lyn_obj();
        if (rc->page.title) lyn_obj_set_str(lp, "title", rc->page.title);
        if (lyn_app_is_spa(app)) {
            LynBuf slot; lynbuf_init(&slot);
            lynbuf_appendf(&slot, "<lyn-slot data-pe-slot=\"%s\">", app->layout_comp);
            lynbuf_puts(&slot, body);
            lynbuf_puts(&slot, "</lyn-slot>");
            free(body); body = lynbuf_steal(&slot);
        }
        char *wrapped = lyn_render_component(rc, app->layout_comp, lp, body);
        free(body); lyn_free(lp);
        body = wrapped;
        if (rc->page.redirect_url) { free(body); return; }
        if (drawing_failed(rc, resp, app->layout_comp)) { free(body); return; }
    }
    char *doc = lyn_render_document(rc, body);
    free(body);
    page_result(rc, resp, doc);
}

static void not_found_page(LynReqCtx *rc, LynHttpResponse *resp) {
    LynApp *app = rc->app;
    rc->page.status = 404;
    if (!app->notfound_comp) { plain_page(resp, 404, "Not Found"); return; }
    LynVal *anns = lyn_obj_get(lyn_obj_get(app->components, app->notfound_comp), "annotations");
    LynVal *none = lyn_obj();
    char *body = lyn_render_page(rc, app->notfound_comp, none, "");
    lyn_free(none);
    rc->page.status = 404;
    finish_page(rc, resp, body, app->notfound_comp, lyn_obj_has(anns, "NoLayout"));
}

static bool has_login_page(const LynApp *app) {
    for (size_t i = 0; i < lyn_arr_len(app->routes); i++)
        if (strcmp(lyn_obj_get_str(lyn_arr_get(app->routes, i), "path", ""), "/login") == 0) return true;
    return false;
}

static void set_retry_after(LynReqCtx *rc, LynHttpResponse *resp) {
    char ra[16];
    snprintf(ra, sizeof(ra), "%d", rc->retry_after > 0 ? rc->retry_after : 1);
    lyn_obj_set_str(resp->headers, "Retry-After", ra);
}

static void handle_endpoint(LynReqCtx *rc, LynHttpResponse *resp, const LynVal *ep) {
    const LynVal *ast = lyn_obj_get(ep, "ast");
    if (!ast) ast = ep;
    char err[256] = "";
    int st = lyn_guard(rc, lyn_obj_get(ast, "annotations"), lyn_obj_get_str(ep, "path", ""), err, sizeof(err));
    if (st) {
        if (st == 429) set_retry_after(rc, resp);
        json_error(resp, st, err);
        return;
    }
    int status = 200;
    LynVal *rv = lyn_eval_endpoint(rc, ast, &status, err, sizeof(err));
    if (!rv) {
        LynVal *e = lyn_obj();
        lyn_obj_set_bool(e, "ok", false);
        set_error(rc, e, err[0] ? err : "The endpoint failed");
        if (status == 422) with_fields(rc, e);
        lyn_http_resp_set_json(resp, status >= 400 ? status : 500, e);
        lyn_free(e);
    } else if (rc->page.redirect_url) lyn_http_resp_set_body(resp, rc->page.status, "text/plain", "", 0);
    else if (rc->page.is_raw) lyn_http_resp_set_body(resp, rc->page.status, rc->page.raw_ctype, rc->page.raw_body, rc->page.raw_body_len);
    else lyn_http_resp_set_json(resp, rc->page.status, rv);
    lyn_free(rv);
}

static void handle_page(LynReqCtx *rc, LynHttpResponse *resp, const LynVal *route, const LynVal *params) {
    LynApp *app = rc->app;
    const char *cname = lyn_obj_get_str(route, "component", "");
    LynVal *anns = lyn_obj_get(lyn_obj_get(app->components, cname), "annotations");
    char err[256] = "";
    int st = lyn_guard(rc, anns, lyn_obj_get_str(route, "path", ""), err, sizeof(err));
    if (st == 401 && has_login_page(app)) {
        lyn_obj_set_str(resp->headers, "Location", "/login");
        lyn_http_resp_set_body(resp, 302, "text/plain", "", 0);
        return;
    }
    if (st) {
        if (st == 429) set_retry_after(rc, resp);
        plain_page(resp, st, st == 401 ? "Sign in first" : st == 429 ? "Too Many Requests" : "Forbidden");
        return;
    }
    /* Route parameters, then query values that don't hide one, are the page's props */
    LynVal *props = lyn_clone(params);
    LynVal *q = lyn_obj_get(rc->req, "query");
    for (size_t i = 0; q && q->type == LYN_OBJ && i < q->u.o.len; i++)
        if (!lyn_obj_has(props, q->u.o.entries[i].key)) lyn_obj_set(props, q->u.o.entries[i].key, lyn_clone(q->u.o.entries[i].val));
    char *body = lyn_render_page(rc, cname, props, "");
    lyn_free(props);
    if (rc->draw_status) {
        finish_page(rc, resp, body, cname, true);
    } else if (rc->page.redirect_url) {
        lyn_http_resp_set_body(resp, rc->page.status, "text/plain", "", 0);
        free(body);
    } else if (rc->page.is_raw) {
        lyn_http_resp_set_body(resp, rc->page.status, rc->page.raw_ctype, rc->page.raw_body, rc->page.raw_body_len);
        free(body);
    } else if (rc->page.not_found) {
        free(body);
        not_found_page(rc, resp);
    } else {
        finish_page(rc, resp, body, cname, lyn_obj_has(anns, "NoLayout"));
    }
}

static void handle_storage(LynReqCtx *rc, LynHttpResponse *resp) {
    LynVal *q = lyn_obj_get(rc->req, "query");
    const char *sp = lyn_obj_get_str(q, "path", "");
    if (!lyn_disk_verify_signed_url(&rc->app->disk, sp, strtoll(lyn_obj_get_str(q, "exp", "0"), NULL, 10),
                                    lyn_obj_get_str(q, "sig", ""))) {
        lyn_http_resp_set_body(resp, 403, "text/plain; charset=utf-8", "Invalid or expired signed URL", 29);
        return;
    }
    size_t len = 0;
    char *data = lyn_disk_get(&rc->app->disk, sp, &len);
    if (!data) { lyn_http_resp_set_body(resp, 404, "text/plain; charset=utf-8", "Not found", 9); return; }
    const char *mime = lyn_sniff_mime((const uint8_t *)data, len, sp);
    /* What a visitor uploaded never runs as a page of this site */
    lyn_obj_set_str(resp->headers, "Content-Security-Policy", "sandbox; default-src 'none'");
    if (!lyn_mime_is_safe_upload(mime)) {
        mime = "application/octet-stream";
        lyn_obj_set_str(resp->headers, "Content-Disposition", "attachment");
    }
    lyn_obj_set_str(resp->headers, "Cache-Control", "private, no-store");
    lyn_http_resp_set_body(resp, 200, mime, data, len);
    free(data);
}

/* What answers this request, for Studio's profiler */
static void set_route(LynReqCtx *rc, const char *kind, const char *pattern, const char *handler, const LynVal *params) {
    lyn_free(rc->route_info);
    rc->route_info = lyn_obj();
    lyn_obj_set_str(rc->route_info, "kind", kind);
    lyn_obj_set_str(rc->route_info, "pattern", pattern);
    lyn_obj_set_str(rc->route_info, "handler", handler);
    lyn_obj_set(rc->route_info, "params", params ? lyn_clone(params) : lyn_obj());
}

static void handle_app_request(LynReqCtx *rc, LynHttpResponse *resp) {
    LynApp *app = rc->app;
    const char *method = lyn_obj_get_str(rc->req, "method", "GET");
    const char *path   = lyn_obj_get_str(rc->req, "path", "/");

    if (strcmp(path, "/_lyn/rpc") == 0) {
        set_route(rc, "rpc", "/_lyn/rpc", lyn_obj_get_str(lyn_obj_get(rc->req, "body"), "fn", ""), NULL);
        handle_rpc(rc, resp);
        return;
    }
    if (strcmp(path, "/_lyn/live") == 0)    { handle_live(rc, resp); return; }
    if (strcmp(path, "/_lyn/storage") == 0) { handle_storage(rc, resp); return; }
    if (strcmp(path, "/_lyn/admin") == 0 || strncmp(path, "/_lyn/admin/", 12) == 0) { lyn_admin_handle(app, rc, resp); return; }
    if (strcmp(path, "/_lyn/studio") == 0 || strncmp(path, "/_lyn/studio/", 13) == 0) { lyn_studio_handle(app, rc, resp); return; }
    if (strncmp(path, "/_lyn/", 6) == 0)    { plain_page(resp, 404, "Not Found"); return; }

    bool other_method = false;
    for (size_t i = 0; i < lyn_arr_len(app->endpoints); i++) {
        LynVal *ep = lyn_arr_get(app->endpoints, i);
        const char *em = lyn_obj_get_str(ep, "method", "GET");
        LynVal *params = lyn_obj();
        if (lyn_route_match(lyn_obj_get_str(ep, "path", ""), path, params)) {
            bool same = lyn_strcasecmp(em, method) == 0 || strcmp(em, "ANY") == 0 ||
                        (strcmp(method, "HEAD") == 0 && lyn_strcasecmp(em, "GET") == 0);
            if (same) {
                set_route(rc, "endpoint", lyn_obj_get_str(ep, "path", ""), lyn_obj_get_str(ep, "fn", ""), params);
                lyn_obj_set(rc->req, "params", params);
                handle_endpoint(rc, resp, ep);
                return;
            }
            other_method = true;
        }
        lyn_free(params);
    }
    for (size_t i = 0; i < lyn_arr_len(app->routes); i++) {
        LynVal *rt = lyn_arr_get(app->routes, i);
        LynVal *params = lyn_obj();
        if (lyn_route_match(lyn_obj_get_str(rt, "path", ""), path, params)) {
            if (strcmp(method, "GET") != 0 && strcmp(method, "HEAD") != 0) { lyn_free(params); other_method = true; continue; }
            lyn_obj_set(rc->req, "params", lyn_clone(params));
            set_route(rc, "page", lyn_obj_get_str(rt, "path", ""), lyn_obj_get_str(rt, "component", ""), params);
            handle_page(rc, resp, rt, params);
            lyn_free(params);
            return;
        }
        lyn_free(params);
    }
    if (other_method) { json_error(resp, 405, "Method not allowed"); return; }
    not_found_page(rc, resp);
}

/* For Studio's list of requests: what is called password, token, ... in an answer to a form, in an object, or as a
 * parameter of the function */
#define HIDDEN "[REDACTED]"
/* found gets what was hidden: it isn't shown elsewhere in the entry either, such as in a page that greets with it */
static void remember(const LynVal *v, LynVal *found) {
    if (!v) return;
    if (v->type == LYN_ARR) for (size_t i = 0; i < v->u.a.len; i++) remember(v->u.a.items[i], found);
    if (v->type == LYN_OBJ) for (size_t i = 0; i < v->u.o.len; i++) remember(v->u.o.entries[i].val, found);
    if (v->type == LYN_STR && v->u.s.len >= 4) lyn_arr_push(found, lyn_clone(v)); /* (shorter ones are in every text) */
    if (v->type == LYN_INT && (v->u.i > 999 || v->u.i < -999)) {
        char t[24];
        snprintf(t, sizeof(t), "%lld", (long long)v->u.i);
        lyn_arr_push(found, lyn_str(t));
    }
}
static void hide_secrets(LynVal *v, LynVal *found) {
    if (v && v->type == LYN_ARR) for (size_t i = 0; i < lyn_arr_len(v); i++) hide_secrets(lyn_arr_get(v, i), found);
    if (!v || v->type != LYN_OBJ) return;
    for (size_t i = 0; i < v->u.o.len; i++) {
        LynKV *kv = &v->u.o.entries[i];
        if (lyn_db_is_secret_column(kv->key)) { remember(kv->val, found); lyn_free(kv->val); kv->val = lyn_str(HIDDEN); }
        else if (kv->val && kv->val->type == LYN_STR && lyn_holds_secret(kv->val->u.s.ptr)) { remember(kv->val, found); lyn_free(kv->val); kv->val = lyn_str(HIDDEN); } /* next=/reset?token=... */
        else hide_secrets(kv->val, found);
    }
}

static size_t is_hash_or_token(const char *s) {
    static const char *const P[] = {"$2a$", "$2b$", "$2x$", "$2y$", "$argon2", "$lyn-pbkdf2", "$scrypt$", "eyJ", NULL};
    for (int i = 0; P[i]; i++) {
        size_t n = strlen(P[i]);
        if (strncmp(s, P[i], n) != 0) continue;
        while (s[n] && !strchr(" \t\r\n\"'<>&,", s[n])) n++;
        if (n > 20) return n;
    }
    return 0;
}

/* Text without the secrets of this request, as they are and as a URL, JSON and HTML write them; without password
 * hashes and signed tokens; and without what a field of a page holds whose name says it is secret */
static char *without_secrets(const char *text, size_t len, const LynVal *found) {
    if (lyn_arr_len(found) > 300) return lyn_strdup(HIDDEN); /* to look for thousands of them everywhere takes seconds, and everybody waits */
    LynVal *forms = lyn_arr();
    for (size_t i = 0; i < lyn_arr_len(found); i++) {
        const LynVal *f = lyn_arr_get(found, i);
        char *html = lyn_html_escape(lyn_as_str(f, "")), *url = lyn_url_encode(lyn_as_str(f, ""), f->u.s.len), *js = lyn_json_stringify(f);
        lyn_arr_push(forms, lyn_clone(f));
        lyn_arr_push(forms, lyn_str(html));
        lyn_arr_push(forms, lyn_str(url));
        if (strlen(js) > 2) lyn_arr_push(forms, lyn_strn(js + 1, strlen(js) - 2));
        free(html); free(url); free(js);
    }
    bool starts[256] = {false};
    for (size_t k = 0; k < lyn_arr_len(forms); k++) if (lyn_arr_get(forms, k)->u.s.len) starts[(unsigned char)*lyn_arr_get(forms, k)->u.s.ptr] = true;
    LynBuf b;
    lynbuf_init(&b);
    bool field = false; /* in a tag after name="password" */
    for (size_t i = 0; i < len;) {
        size_t n = 0;
        for (size_t k = 0; starts[(unsigned char)text[i]] && k < lyn_arr_len(forms); k++) {
            const LynVal *f = lyn_arr_get(forms, k);
            if (f->u.s.len > n && f->u.s.len <= len - i && memcmp(text + i, f->u.s.ptr, f->u.s.len) == 0) n = f->u.s.len;
        }
        const char *at = text + i;
        if (!n && (*at == '$' || *at == 'e') && (i == 0 || !isalnum((unsigned char)at[-1]))) n = is_hash_or_token(at);
        if (n) { lynbuf_puts(&b, HIDDEN); i += n < len - i ? n : len - i; continue; }
        if (*at == '<' || *at == '>') field = false;
        if (i && isspace((unsigned char)at[-1])) {
            if (strncmp(at, "name=\"", 6) == 0) {
                char name[96];
                snprintf(name, sizeof(name), "%.*s", (int)strcspn(at + 6, "\""), at + 6);
                field = lyn_db_is_secret_column(name);
            }
            size_t head = field && strncmp(at, "value=\"", 7) == 0 ? 7 : field && strncmp(at, "content=\"", 9) == 0 ? 9 : 0;
            if (head) {
                lynbuf_append(&b, at, head);
                lynbuf_puts(&b, HIDDEN);
                i += head;
                while (i < len && text[i] != '"') i++;
                continue;
            }
        }
        lynbuf_putc(&b, *at);
        i++;
    }
    lyn_free(forms);
    return b.data ? lynbuf_steal(&b) : lyn_strdup("");
}
static void forget(LynVal *v, const LynVal *found) {
    if (v && v->type == LYN_ARR) for (size_t i = 0; i < v->u.a.len; i++) forget(v->u.a.items[i], found);
    if (v && v->type == LYN_OBJ) for (size_t i = 0; i < v->u.o.len; i++) forget(v->u.o.entries[i].val, found);
    if (!v || v->type != LYN_STR || !v->u.s.len || strcmp(v->u.s.ptr, HIDDEN) == 0) return;
    char *t = without_secrets(v->u.s.ptr, v->u.s.len, found);
    free(v->u.s.ptr);
    v->u.s.ptr = t;
    v->u.s.len = strlen(t);
}

/* The texts in an answer without what a message must not say, such as the password of an address. *left: how much of them is
 * looked at, more than what is shown */
static void mask_texts(const LynApp *app, LynVal *v, size_t *left) {
    if (v && v->type == LYN_ARR) for (size_t i = 0; i < v->u.a.len && *left; i++) mask_texts(app, v->u.a.items[i], left);
    if (v && v->type == LYN_OBJ) for (size_t i = 0; i < v->u.o.len && *left; i++) mask_texts(app, v->u.o.entries[i].val, left);
    if (!v || v->type != LYN_STR) return;
    char *t = lyn_mask_secrets(&app->env, v->u.s.ptr);
    *left -= v->u.s.len + 8 < *left ? v->u.s.len + 8 : *left;
    free(v->u.s.ptr);
    v->u.s.ptr = t;
    v->u.s.len = strlen(t);
}

static void hide_secret_args(const LynApp *app, LynVal *body, LynVal *found) {
    LynVal *calls = body && body->type == LYN_ARR ? body : lyn_obj_get(body, "batch"); /* (a list isn't answered, but shown) */
    for (size_t i = 0; i < lyn_arr_len(calls); i++) hide_secret_args(app, lyn_arr_get(calls, i), found);
    LynVal *args = lyn_obj_get(body, "args");
    const LynVal *fn = lyn_obj_get(app->functions, lyn_obj_get_str(app->rpc, lyn_obj_get_str(body, "fn", ""), ""));
    const LynVal *ps = lyn_obj_get(fn, "params");
    for (size_t i = 0; args && args->type == LYN_ARR && i < lyn_arr_len(args); i++) {
        /* of a function that isn't known, nothing is kept, nor what is more than it takes */
        if (!fn || i >= lyn_arr_len(ps) || lyn_db_is_secret_column(lyn_obj_get_str(lyn_arr_get(ps, i), "name", ""))) {
            remember(args->u.a.items[i], found);
            lyn_free(args->u.a.items[i]);
            args->u.a.items[i] = lyn_str(HIDDEN);
        }
    }
}

static double round2(double v) { return (double)(int64_t)(v * 100.0 + 0.5) / 100.0; }

static bool profiled(const LynApp *app, const char *path) {
    return app && app->profiler_reqs && !lyn_env_is_prod(&app->env) && strncmp(path, "/_lyn/studio", 12) != 0 &&
           strcmp(path, "/_lyn/hmr") != 0 && strcmp(path, "/_lyn/health") != 0 && strncmp(path, "/_lyn/assets/", 13) != 0;
}

/* A path as it was asked for, without what its route calls a secret: /reset/{token} */
static void append_path(const LynApp *app, LynBuf *b, const char *path, size_t len, LynVal *found) {
    const LynVal *const LISTS[] = {app->endpoints, app->routes};
    char *p = lyn_strndup(path, len);
    bool hide[64] = {false};
    for (int l = 0; l < 2; l++) for (size_t i = 0; i < lyn_arr_len(LISTS[l]); i++) {
        const char *s = lyn_obj_get_str(lyn_arr_get(LISTS[l], i), "path", "");
        if (!lyn_route_match(s, p, NULL)) continue;
        if (*s == '/') s++;
        for (size_t k = 0; k < sizeof(hide); k++) {
            size_t n = strcspn(s, "/");
            char *name = lyn_strndup(s, n);
            hide[k] = hide[k] || (n && strchr(":{[", *s) && lyn_db_is_secret_column(name));
            free(name);
            s += n;
            if (!*s++) break;
        }
    }
    const char *at = p;
    if (*at == '/') { lynbuf_putc(b, '/'); at++; }
    for (size_t k = 0;; k++) {
        size_t n = strcspn(at, "/");
        if (n && k < sizeof(hide) && hide[k]) {
            char *plain = lyn_path_decode(at, n);
            LynVal *v = lyn_str(plain);
            remember(v, found);
            lyn_free(v);
            free(plain);
            lynbuf_puts(b, HIDDEN);
        } else lynbuf_append(b, at, n);
        at += n;
        if (!*at) break;
        lynbuf_putc(b, *at++);
    }
    free(p);
}

/* A URL without its secrets: those of its path, and the values that are called one (?token=..., #access_token=...) */
static LynVal *shown_url(const LynApp *app, const char *url, LynVal *found) {
    LynBuf b;
    lynbuf_init(&b);
    size_t head = strcspn(url, "?#"), host = 0;
    const char *site = strstr(url, "://");
    if (site && (size_t)(site - url) < head) host = (size_t)(site - url) + 3 + strcspn(site + 3, "/?#");
    lynbuf_append(&b, url, host);
    append_path(app, &b, url + host, head - host, found);
    for (const char *p = url + head; *p;) {
        lynbuf_putc(&b, *p++);
        size_t n = strcspn(p, "&?#"), k = strcspn(p, "=&?#");
        char *name = lyn_path_decode(p, k);
        char *value = k < n ? lyn_strndup(p + k + 1, n - k - 1) : lyn_strdup("");
        if (k < n && (lyn_db_is_secret_column(name) || lyn_holds_secret(value))) { lynbuf_append(&b, p, k); lynbuf_puts(&b, "=" HIDDEN); }
        else lynbuf_append(&b, p, n);
        free(name); free(value);
        p += n;
    }
    LynVal *v = lyn_strn(b.data ? b.data : "", b.len);
    lynbuf_free(&b);
    return v;
}

static LynVal *shown_header(const LynApp *app, const char *name, const LynVal *value, LynVal *found) {
    static const char *const WHO[] = {"cookie", "set-cookie", "authorization", "proxy-authorization", NULL};
    static const char *const WHERE[] = {"referer", "location", "x-original-url", "x-rewrite-url", "x-forwarded-uri", NULL};
    char low[128];
    size_t n = 0;
    for (; name[n] && n + 1 < sizeof(low); n++) low[n] = name[n] == '-' ? '_' : name[n]; /* X-Api-Key, as api_key */
    low[n] = '\0';
    if (lyn_db_is_secret_column(low)) return lyn_str(HIDDEN);
    for (int i = 0; WHO[i]; i++) if (lyn_strcasecmp(name, WHO[i]) == 0) return lyn_str(HIDDEN);
    for (int i = 0; WHERE[i]; i++) if (lyn_strcasecmp(name, WHERE[i]) == 0) return shown_url(app, lyn_as_str(value, ""), found);
    if (!value || value->type != LYN_STR) return lyn_clone(value);
    char *shown = lyn_mask_url(value->u.s.ptr);
    LynVal *v = lyn_str(shown);
    free(shown);
    return v;
}

/* What stands in Authorization and Cookie: "Bearer x", "a=x; b=y" */
static void remember_header(const char *value, LynVal *found) {
    for (const char *p = value; *p;) {
        p += strspn(p, " ;,=");
        size_t n = strcspn(p, " ;,=");
        if (n >= 8) lyn_arr_push(found, lyn_strn(p, n));
        p += n;
    }
}

/* What Studio shows of a request: made while its context is still there. The status, the time and the answer come later.
 * q_start: how many statements had run before it. Under lyn_rt_lock, like everything that queries. */
static LynVal *profile_entry(LynApp *app, LynReqCtx *rc, size_t q_start) {
    static unsigned seq;
    LynVal *found = lyn_arr();
    const LynVal *req = rc->req;
    const char *path = lyn_obj_get_str(req, "path", "/"), *qs = lyn_obj_get_str(req, "query_string", "");
    LynVal *e = lyn_obj();
    char id[48], hms[16];
    struct timespec now;
    struct tm tmv;
    clock_gettime(CLOCK_REALTIME, &now);
    snprintf(id, sizeof(id), "%llx%04x", (unsigned long long)now.tv_sec, ++seq & 0xffff);
    time_t t = now.tv_sec;
    localtime_r(&t, &tmv);
    strftime(hms, sizeof(hms), "%H:%M:%S", &tmv);
    lyn_obj_set_str(e, "id", id);
    lyn_obj_set_str(e, "time", hms);
    lyn_obj_set_double(e, "timestamp", (double)now.tv_sec + (double)(now.tv_nsec / 1000000) / 1000.0);
    lyn_obj_set_str(e, "method", lyn_obj_get_str(req, "method", "GET"));

    LynBuf uri;
    lynbuf_init(&uri);
    lynbuf_puts(&uri, path);
    if (*qs) lynbuf_putc(&uri, '?');
    lynbuf_puts(&uri, qs);
    lyn_obj_set(e, "uri", shown_url(app, uri.data, found));
    lynbuf_free(&uri);
    lyn_obj_set(e, "path", shown_url(app, path, found));
    lyn_obj_set_str(e, "ip", lyn_obj_get_str(req, "ip", ""));

    LynVal *route = rc->route_info ? lyn_clone(rc->route_info) : lyn_null();
    hide_secrets(lyn_obj_get(route, "params"), found);
    lyn_obj_set(e, "route", route);

    LynVal *params = lyn_obj(), *body = lyn_obj_get(req, "body") ? lyn_clone(lyn_obj_get(req, "body")) : lyn_null();
    bool rpc = strcmp(path, "/_lyn/rpc") == 0;
    hide_secrets(body, found);
    if (rpc) hide_secret_args(app, body, found);
    LynVal *query = lyn_obj_get(req, "query") ? lyn_clone(lyn_obj_get(req, "query")) : lyn_obj();
    LynVal *in_path = lyn_obj_get(req, "params") ? lyn_clone(lyn_obj_get(req, "params")) : lyn_obj();
    hide_secrets(query, found);
    hide_secrets(in_path, found);
    lyn_obj_set(params, "query", query);
    lyn_obj_set(params, "route", in_path);
    lyn_obj_set(params, "rpc", rpc && lyn_obj_get(body, "args") ? lyn_clone(lyn_obj_get(body, "args")) : lyn_null());
    lyn_obj_set(params, "body", body);
    lyn_obj_set(e, "params", params);

    LynVal *hdrs = lyn_obj();
    const LynVal *in = lyn_obj_get(req, "headers");
    for (size_t i = 0; in && in->type == LYN_OBJ && i < in->u.o.len; i++) {
        const char *name = in->u.o.entries[i].key;
        LynVal *shown = shown_header(app, name, in->u.o.entries[i].val, found);
        if (strcmp(lyn_as_str(shown, ""), HIDDEN) == 0) remember_header(lyn_as_str(in->u.o.entries[i].val, ""), found);
        lyn_obj_set(hdrs, name, shown);
    }
    size_t most = 64 * 1024;
    mask_texts(app, hdrs, &most);
    lyn_obj_set(e, "headers", hdrs);

    LynVal *ctx = lyn_obj(), *user = lyn_null();
    if (rc->user && rc->user->type == LYN_OBJ) {
        static const char *const K[] = {"id", "name", "email", "role", NULL};
        lyn_free(user);
        user = lyn_obj();
        for (int i = 0; K[i]; i++) if (lyn_obj_has(rc->user, K[i])) lyn_obj_set(user, K[i], lyn_clone(lyn_obj_get(rc->user, K[i])));
    }
    lyn_obj_set(ctx, "user", user);
    lyn_obj_set_bool(ctx, "isImpersonating", lyn_session_get(&rc->session, "_lyn_impersonator_id") != NULL);
    LynVal *values = rc->ctx.values ? lyn_clone(rc->ctx.values) : lyn_obj();
    hide_secrets(values, found);
    lyn_obj_set(ctx, "values", values);
    lyn_obj_set(e, "context", ctx);

    LynVal *queries = lyn_arr();
    double sql_ms = 0;
    size_t made = 0;
    LynVal *log = lyn_db_log_since(app->db, q_start, 50, &made, &sql_ms); /* the first 50 are shown, and all are counted */
    for (size_t i = 0; i < lyn_arr_len(log); i++) {
        const LynVal *q = lyn_arr_get(log, i);
        LynVal *o = lyn_obj(), *b = lyn_clone(lyn_obj_get(q, "bindings"));
        const char *sql = lyn_obj_get_str(q, "sql", "");
        /* which value goes where isn't known: a statement about a secret shows none */
        if (lyn_obj_get_bool(q, "cut", false) || lyn_db_names_a_secret(sql) || lyn_db_fills_a_secret(app->db, sql) || lyn_db_reads_a_secret(app->db, sql)) for (size_t k = 0; k < lyn_arr_len(b); k++) { lyn_free(b->u.a.items[k]); b->u.a.items[k] = lyn_str(HIDDEN); }
        lyn_obj_set_str(o, "connection", "default");
        lyn_obj_set_str(o, "sql", sql);
        lyn_obj_set_bool(o, "cut", lyn_obj_get_bool(q, "cut", false)); /* until profile_done */
        lyn_obj_set(o, "bindings", b);
        lyn_obj_set_int(o, "rows", lyn_obj_get_int(q, "rows", 0));
        lyn_obj_set_double(o, "durationMs", round2(lyn_obj_get_double(q, "ms", 0.0)));
        lyn_obj_set_double(o, "time", lyn_obj_get_double(q, "time", 0.0));
        lyn_arr_push(queries, o);
    }
    lyn_free(log);
    lyn_obj_set_int(e, "queryCount", (int64_t)made);
    lyn_obj_set_double(e, "totalSqlMs", round2(sql_ms));
    lyn_obj_set(e, "queries", queries);
    static const char *const SHOWN[] = {"uri", "path", "params", "headers", "context", "queries", "error", NULL};
    for (int i = 0; SHOWN[i]; i++) forget(lyn_obj_get(e, SHOWN[i]), found);
    lyn_obj_set(e, "found", found); /* until profile_done */
    return e;
}

static void profile_done(LynApp *app, LynVal *e, const LynHttpResponse *resp, double ms) {
    struct rusage ru;
    lyn_obj_set_int(e, "status", resp->status);
    lyn_obj_set_double(e, "durationMs", round2(ms));
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
#if defined(__APPLE__)
        double mb = (double)ru.ru_maxrss / (1024.0 * 1024.0);
#else
        double mb = (double)ru.ru_maxrss / 1024.0;
#endif
        lyn_obj_set_double(e, "memoryMb", round2(mb)); /* the most that this process has had */
    } else lyn_obj_set(e, "memoryMb", lyn_null());

    LynVal *r = lyn_obj(), *h = lyn_obj(), *found = lyn_clone(lyn_obj_get(e, "found"));
    lyn_obj_del(e, "found");
    lyn_obj_set_int(r, "status", resp->status);
    lyn_obj_set_int(r, "size", (int64_t)resp->body_len);
    if (resp->ctype) lyn_obj_set_str(h, "Content-Type", resp->ctype);
    for (size_t i = 0; resp->headers && i < resp->headers->u.o.len; i++)
        lyn_obj_set(h, resp->headers->u.o.entries[i].key, shown_header(app, resp->headers->u.o.entries[i].key, resp->headers->u.o.entries[i].val, found));
    if (lyn_arr_len(resp->set_cookies)) lyn_obj_set_str(h, "Set-Cookie", HIDDEN);
    lyn_obj_set(r, "headers", h);
    bool json = resp->ctype && strstr(resp->ctype, "json"), text = json || (resp->ctype && strncmp(resp->ctype, "text/", 5) == 0);
    LynVal *parsed = json && resp->body && resp->body_len < 256 * 1024 ? lyn_json_parse_ex(resp->body, resp->body_len, 256 * 1024, 32, NULL, 0) : NULL;
    const char *err = resp->status >= 400 ? lyn_obj_get_str(parsed, "error", NULL) : NULL;
    if (!lyn_obj_has(e, "error")) lyn_obj_set(e, "error", err ? lyn_str(err) : resp->status >= 500 ? lyn_str("HTTP error 500") : lyn_null());
    char *shown = NULL;
    if (parsed) { /* also what an answer calls a token */
        hide_secrets(parsed, found);
        size_t most = 64 * 1024;
        mask_texts(app, parsed, &most);
        shown = lyn_json_stringify(parsed);
    }
    /* the secrets go before the cut, which could leave half of one */
    else if (text && !json && resp->body) shown = without_secrets(resp->body, resp->body_len < 256 * 1024 ? resp->body_len : 256 * 1024, found);
    if (shown && !json && strncmp(resp->ctype, "text/plain", 10) == 0) { char *t = lyn_mask_secrets(&app->env, shown); free(shown); shown = t; } /* (in HTML and CSS a : and an @ are something else) */
    const char *body = shown;
    size_t n = body ? strlen(shown) : 0;
    if (n) {
        size_t cut = n < 2000 ? n : 2000;
        while (cut < n && cut > 0 && ((unsigned char)body[cut] & 0xC0) == 0x80) cut--; /* whole characters */
        lyn_obj_set(r, "preview", lyn_strn(body, cut));
    } else lyn_obj_set(r, "preview", lyn_null());
    forget(r, found);
    forget(lyn_obj_get(e, "error"), found);
    LynVal *queries = lyn_obj_get(e, "queries");
    for (size_t i = 0; i < lyn_arr_len(queries); i++) {
        LynVal *q = lyn_arr_get(queries, i);
        const LynVal *sql = lyn_obj_get(q, "sql");
        if (lyn_obj_get_bool(q, "cut", false)) {
            LynBuf b;
            lynbuf_init(&b);
            lynbuf_append(&b, sql->u.s.ptr, lyn_utf8_bytes(sql->u.s.ptr, sql->u.s.len, LYN_SQL_SHOWN));
            lynbuf_puts(&b, "\xE2\x80\xA6 (cut at 100,000 characters)");
            lyn_obj_set_str(q, "sql", b.data);
            lynbuf_free(&b);
        }
        lyn_obj_del(q, "cut");
    }
    lyn_obj_set(e, "response", r);
    lyn_free(found);
    free(shown);
    lyn_free(parsed);

    pthread_mutex_lock(&app->mu);
    LynVal *all = app->profiler_reqs;
    if (lyn_arr_len(all) >= 100) { /* the oldest go */
        for (size_t i = 0; i < 25; i++) lyn_free(all->u.a.items[i]);
        memmove(all->u.a.items, all->u.a.items + 25, (all->u.a.len - 25) * sizeof(LynVal *));
        all->u.a.len -= 25;
    }
    lyn_arr_push(all, e);
    pthread_mutex_unlock(&app->mu);
}

void lyn_http_handle(LynApp *app, LynVal *req, LynHttpResponse *resp) {
    lyn_http_resp_init(resp);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    const char *method = lyn_obj_get_str(req, "method", "GET");
    const char *path   = lyn_obj_get_str(req, "path", "/");
    LynVal *headers    = lyn_obj_get(req, "headers");
    bool reads = is_read_method(method);
    LynVal *prof = NULL;

    /* What needs neither the app nor its lock */
    if (strcmp(path, "/_lyn/health") == 0) {
        LynVal *o = lyn_obj(); lyn_obj_set_bool(o, "ok", true);
        lyn_http_resp_set_json(resp, 200, o); lyn_free(o);
        lyn_obj_set_str(resp->headers, "Cache-Control", "no-store");
        goto done;
    }
    if (strcmp(path, "/_lyn/hmr") == 0) {
        const char *why = "";
        if (!lyn_http_dev_allowed(app, req, &why)) { json_error(resp, 403, why); goto done; }
        lyn_obj_set_str(resp->headers, "Cache-Control", "no-store");
        resp->stream = LYN_STREAM_HMR;
        goto done;
    }
    if (strncmp(path, "/_lyn/", 6) == 0 && serve_runtime_file(path, lyn_obj_get(req, "query"), resp)) goto done;
    if (strncmp(path, "/_lyn/assets/", 13) == 0) {
        lyn_http_resp_set_body(resp, 404, "text/plain; charset=utf-8", "Asset not found", 15);
        goto done;
    }
    /* Forged by another site: refused before any session is read or code runs (H-07) */
    if (!reads && lyn_http_is_cross_site(req)) {
        json_error(resp, 403, "Cross-site request refused");
        goto done;
    }
    /* Studio works then, too: its Diagnostics say why */
    if (app->error_page && strcmp(path, "/_lyn/studio") != 0 && strncmp(path, "/_lyn/studio/", 13) != 0) {
        bool here = lyn_http_sees_errors(app, req);
        lyn_obj_set_str(resp->headers, "Cache-Control", "no-store");
        if (wants_json(req)) json_error(resp, 500, here ? app->error_text : "Server error");
        else if (here) lyn_http_resp_set_body(resp, 500, "text/html; charset=utf-8", app->error_page, strlen(app->error_page));
        else lyn_http_resp_set_body(resp, 500, "text/html; charset=utf-8", ERROR_FOR_OTHERS, sizeof(ERROR_FOR_OTHERS) - 1);
        goto done;
    }
    if (reads && strncmp(path, "/_lyn/", 6) != 0 && strcmp(path, "/") != 0 && !is_address(app, path) &&
        serve_public_file(app->paths->public_dir, path, headers, resp)) goto done;

    /* The app itself: one request at a time */
    lyn_rt_lock();
    {
        lyn_db_follow_later(app->db);
        size_t q_start = lyn_db_logged(app->db);
        LynReqCtx rc;
        lyn_req_init(&rc, app, req);
        rc.dev = reads && lyn_http_dev_allowed(app, req, NULL);
        handle_app_request(&rc, resp);
        if (profiled(app, path)) prof = profile_entry(app, &rc, q_start);
        if (app->db && lyn_db_end_request(app->db))
            fprintf(stderr, "[lyn] %s %s left a transaction open: rolled back\n", method, path);
        if (rc.page.redirect_url) {
            lyn_http_resp_set_body(resp, rc.page.status, "text/plain; charset=utf-8", "", 0);
            lyn_obj_set_str(resp->headers, "Location", rc.page.redirect_url);
        }
        for (size_t i = 0; i < rc.page.headers->u.o.len; i++)
            lyn_obj_set(resp->headers, rc.page.headers->u.o.entries[i].key, lyn_clone(rc.page.headers->u.o.entries[i].val));
        for (size_t i = 0; i < lyn_arr_len(rc.page.set_cookies); i++)
            lyn_arr_push(resp->set_cookies, lyn_clone(lyn_arr_get(rc.page.set_cookies, i)));
        if (rc.session.dirty) {
            char *ck = lyn_session_cookie_header(&rc.session);
            lyn_arr_push(resp->set_cookies, lyn_str(ck));
            free(ck);
        }
        /* Pages differ per visitor: no shared cache may keep one */
        if (!lyn_obj_has(resp->headers, "Cache-Control")) lyn_obj_set_str(resp->headers, "Cache-Control", "private, no-cache");
        lyn_req_free(&rc);
    }
    lyn_rt_unlock();

done:
    apply_security_headers(app, resp);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (prof) profile_done(app, prof, resp, (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6);
}
