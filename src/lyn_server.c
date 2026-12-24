/* The HTTP/1.1 server: reads one request per connection, strictly and within limits, hands it to
 * lyn_http_handle and writes the answer. One thread per connection, with a cap on how many. */
#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "lyn_http.h"
#include "lyn_core.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifdef LYN_SAN
/* make SAN=1: a crash is reported as without the sanitizer, since the tests look at that, and nothing is said of memory that a
 * program which ends anyway leaves behind (finding that needs ptrace, which a demo's sandbox refuses). */
const char *__asan_default_options(void);
const char *__asan_default_options(void) { return "detect_leaks=0:handle_segv=0:handle_sigbus=0:handle_abort=0"; }
#endif

#define MAX_HEAD          (32 * 1024)           /* request line and headers together */
#define MAX_TARGET        (8 * 1024)
#define MAX_HEADERS       100
#define MAX_BODY          (1024 * 1024)         /* JSON, forms, anything that isn't a file upload */
#define MAX_UPLOAD        (50 * 1024 * 1024)    /* multipart/form-data */
#define MAX_BODIES_TOTAL  (256L * 1024 * 1024)  /* all bodies in memory at one moment */
#define MAX_CONNECTIONS   256
#define MAX_STREAMS       128                   /* of those, long-lived event streams */
#define HEAD_SECONDS      10
#define BODY_SECONDS      60
#define SEND_SECONDS      60
#define STREAM_SECONDS    300                   /* then the browser connects again */
#define THREAD_STACK      (8 * 1024 * 1024)     /* macOS gives a thread 512 KB, too little for deep pages */

/* How far a connection is. Who has no answer yet (up to ASKED) gets one when this process ends, once: TOLD, or CUT when the
 * request may still be on its way (it has begun, or the connection is new): that is still read, for closing with a part
 * unread would take the answer back */
enum { FREE, TAKEN, READING, SENDING, ASKED, ANSWERING, STREAMING, CUT, TOLD, OVER };

/* What a process that ends must find without a lock and without memory that may be broken */
typedef struct {
    atomic_int  state;
    atomic_int  fd;
    atomic_bool head;       /* it is a HEAD request */
    atomic_llong since;     /* now_ms() when it came */
    pthread_t   thread;     /* who does it, from READING on */
} Place;

struct LynServer {
    LynApp       *app;
    int           listen_fd;
    int           port;
    bool          owns_fd;
    atomic_bool   running;
    atomic_int    connections;
    atomic_int    streams;
    atomic_long   body_bytes;
    Place         places[MAX_CONNECTIONS];
    pthread_t     thread;
};

typedef struct {
    LynServer *srv;
    Place     *place;
    int        fd;
    char       remote_ip[64];
    long       reserved;    /* of MAX_BODIES_TOTAL, until the request is answered */
} Conn;

/* From one state to the next, unless this connection was given its last answer meanwhile */
static bool goes_on(Place *p, int from, int to) { return atomic_compare_exchange_strong(&p->state, &from, to); }

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static const char *status_text(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 202: return "Accepted";
        case 204: return "No Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 303: return "See Other";
        case 304: return "Not Modified";
        case 307: return "Temporary Redirect";
        case 308: return "Permanent Redirect";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 409: return "Conflict";
        case 410: return "Gone";
        case 411: return "Length Required";
        case 413: return "Payload Too Large";
        case 414: return "URI Too Long";
        case 415: return "Unsupported Media Type";
        case 419: return "Page Expired";
        case 422: return "Unprocessable Entity";
        case 429: return "Too Many Requests";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        case 505: return "HTTP Version Not Supported";
        default:  return code < 400 ? "OK" : code < 500 ? "Bad Request" : "Internal Server Error";
    }
}

/* ---------------- Socket reads and writes with one deadline for the whole step ---------------- */

/* > 0 bytes read, 0 closed by the other side, -1 out of time or broken */
static ssize_t read_some(int fd, char *buf, size_t cap, int64_t deadline) {
    for (;;) {
        int64_t left = deadline - now_ms();
        if (left <= 0) return -1;
        struct pollfd pf = { fd, POLLIN, 0 };
        int r = poll(&pf, 1, (int)(left > 1000 ? 1000 : left));
        if (r < 0 && errno != EINTR) return -1;
        if (r <= 0) continue;
        ssize_t n = recv(fd, buf, cap, 0);
        if (n >= 0) return n;
        if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) return -1;
    }
}

static bool write_all(int fd, const char *data, size_t len, int64_t deadline) {
    size_t sent = 0;
    while (sent < len) {
        int64_t left = deadline - now_ms();
        if (left <= 0) return false;
        struct pollfd pf = { fd, POLLOUT, 0 };
        int r = poll(&pf, 1, (int)(left > 1000 ? 1000 : left));
        if (r < 0 && errno != EINTR) return false;
        if (r <= 0) continue;
        ssize_t w = send(fd, data + sent, len - sent, 0);
        if (w > 0) { sent += (size_t)w; continue; }
        if (w < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        return false;
    }
    return true;
}

/* ---------------- Reading a request ---------------- */

static bool is_token_char(unsigned char c) {
    return isalnum(c) || (c && strchr("!#$%&'*+-.^_`|~", c) != NULL);
}

/* One "Name: value" line into headers. A name that comes twice is joined with ", "; the names that
 * may be there only once are refused, because two readers could each believe another one. */
static bool add_header(LynVal *headers, const char *line, size_t len) {
    const char *colon = memchr(line, ':', len);
    if (!colon || colon == line) return false;
    size_t klen = (size_t)(colon - line);
    for (size_t i = 0; i < klen; i++) if (!is_token_char((unsigned char)line[i])) return false;
    const char *v = colon + 1, *end = line + len;
    while (v < end && (*v == ' ' || *v == '\t')) v++;
    while (end > v && (end[-1] == ' ' || end[-1] == '\t')) end--;
    for (const char *p = v; p < end; p++) {
        unsigned char c = (unsigned char)*p;
        if ((c < 0x20 && c != '\t') || c == 0x7f) return false;
    }
    char *key = lyn_strndup(line, klen), *val = lyn_strndup(v, (size_t)(end - v));
    bool ok = true;
    for (size_t i = 0; i < headers->u.o.len; i++) {
        LynKV *kv = &headers->u.o.entries[i];
        if (lyn_strcasecmp(kv->key, key) != 0) continue;
        if (lyn_strcasecmp(key, "Host") == 0 || lyn_strcasecmp(key, "Content-Length") == 0 ||
            lyn_strcasecmp(key, "Transfer-Encoding") == 0 || lyn_strcasecmp(key, "Content-Type") == 0 ||
            lyn_strcasecmp(key, "Origin") == 0) {
            ok = false;
        } else {
            LynBuf b; lynbuf_init(&b);
            lynbuf_puts(&b, lyn_as_str(kv->val, ""));
            lynbuf_puts(&b, lyn_strcasecmp(key, "Cookie") == 0 ? "; " : ", ");
            lynbuf_puts(&b, val);
            lyn_free(kv->val);
            kv->val = lyn_str(b.data);
            lynbuf_free(&b);
        }
        free(key); free(val);
        return ok;
    }
    lyn_obj_set_str(headers, key, val);
    free(key); free(val);
    return ok;
}

/* Makes sure buf holds at least `need` bytes after `from`; 0 or the status to answer */
static int need_bytes(int fd, LynBuf *buf, size_t from, size_t need, int64_t deadline) {
    char chunk[16384];
    while (buf->len - from < need) {
        size_t want = need - (buf->len - from);
        ssize_t n = read_some(fd, chunk, want < sizeof(chunk) ? want : sizeof(chunk), deadline);
        if (n == 0) return 400;
        if (n < 0) return 408;
        lynbuf_append(buf, chunk, (size_t)n);
    }
    return 0;
}

/* A line of a chunked body (without CR LF); 0 or the status to answer */
static int chunk_line(int fd, LynBuf *buf, size_t *pos, char *out, size_t cap, int64_t deadline) {
    size_t n = 0;
    for (;;) {
        int st = need_bytes(fd, buf, *pos, 1, deadline);
        if (st) return st;
        char c = buf->data[(*pos)++];
        if (c == '\r') {
            st = need_bytes(fd, buf, *pos, 1, deadline);
            if (st) return st;
            if (buf->data[(*pos)++] != '\n') return 400;
            out[n] = '\0';
            return 0;
        }
        if (c == '\n' || c == '\0' || n + 1 >= cap) return 400;
        out[n++] = c;
    }
}

/* Reads "Transfer-Encoding: chunked"; buf starts with what came along with the headers */
static int read_chunked(int fd, LynBuf *buf, LynBuf *body, size_t max, int64_t deadline) {
    size_t pos = 0;
    char line[256];
    for (;;) {
        int st = chunk_line(fd, buf, &pos, line, sizeof(line), deadline);
        if (st) return st;
        size_t size = 0, digits = 0;
        for (; isxdigit((unsigned char)line[digits]); digits++) {
            if (digits >= 8) return 413;
            char c = (char)tolower((unsigned char)line[digits]);
            size = size * 16 + (size_t)(c <= '9' ? c - '0' : c - 'a' + 10);
        }
        if (digits == 0 || (line[digits] && line[digits] != ';' && line[digits] != ' ')) return 400;
        if (size == 0) break;
        if (size > max || body->len + size > max) return 413;
        st = need_bytes(fd, buf, pos, size + 2, deadline);
        if (st) return st;
        lynbuf_append(body, buf->data + pos, size);
        pos += size;
        if (buf->data[pos] != '\r' || buf->data[pos + 1] != '\n') return 400;
        pos += 2;
        memmove(buf->data, buf->data + pos, buf->len - pos);
        buf->len -= pos;
        pos = 0;
    }
    /* trailers are read and dropped */
    for (int i = 0; i < 32; i++) {
        int st = chunk_line(fd, buf, &pos, line, sizeof(line), deadline);
        if (st) return st;
        if (!line[0]) return 0;
    }
    return 400;
}

static bool ctype_is(const char *ct, const char *want) {
    size_t n = strlen(want);
    return ct && lyn_strncasecmp(ct, want, n) == 0 && (ct[n] == '\0' || ct[n] == ';' || ct[n] == ' ');
}

static void keep_reserved(Conn *c, long bytes) {
    atomic_fetch_sub(&c->srv->body_bytes, c->reserved - bytes);
    c->reserved = bytes;
}

/* Reads one request. Returns 0 with *out filled in, or the HTTP status to answer with (-1: say
 * nothing, the other side sent nothing at all). */
static int read_request(Conn *c, LynVal **out) {
    LynServer *srv = c->srv;
    int64_t deadline = now_ms() + HEAD_SECONDS * 1000;
    LynBuf raw; lynbuf_init_cap(&raw, 4096);
    LynBuf body; lynbuf_init(&body);
    LynVal *headers = lyn_obj();
    char chunk[4096];
    char method[24];
    char *target = NULL;
    size_t head_len = 0, scan = 0;
    int status = 0;

    /* The head: everything up to the empty line */
    while (!head_len) {
        ssize_t n = read_some(c->fd, chunk, sizeof(chunk), deadline);
        if (n <= 0) { status = raw.len == 0 ? -1 : (n == 0 ? 400 : 408); goto done; }
        goes_on(c->place, READING, SENDING);
        lynbuf_append(&raw, chunk, (size_t)n);
        for (; scan + 4 <= raw.len; scan++) {
            if (memcmp(raw.data + scan, "\r\n\r\n", 4) == 0) { head_len = scan + 4; break; }
        }
        if ((head_len ? head_len : raw.len) > MAX_HEAD) { status = 431; goto done; }
    }
    if (memchr(raw.data, '\0', head_len)) { status = 400; goto done; }

    /* METHOD SP target SP HTTP/1.x */
    {
        const char *line = raw.data;
        const char *eol = strstr(line, "\r\n");
        const char *sp1 = memchr(line, ' ', (size_t)(eol - line));
        const char *sp2 = sp1 ? memchr(sp1 + 1, ' ', (size_t)(eol - sp1 - 1)) : NULL;
        if (!sp1 || !sp2 || sp1 == line || (size_t)(sp1 - line) >= sizeof(method)) { status = 400; goto done; }
        for (const char *p = line; p < sp1; p++) if (*p < 'A' || *p > 'Z') { status = 400; goto done; }
        memcpy(method, line, (size_t)(sp1 - line)); method[sp1 - line] = '\0';
        size_t tlen = (size_t)(sp2 - sp1 - 1), vlen = (size_t)(eol - sp2 - 1);
        if (tlen > MAX_TARGET) { status = 414; goto done; }
        if (vlen != 8 || memcmp(sp2 + 1, "HTTP/", 5) != 0) { status = 400; goto done; }
        bool http10 = memcmp(sp2 + 1, "HTTP/1.0", 8) == 0;
        if (!http10 && memcmp(sp2 + 1, "HTTP/1.1", 8) != 0) { status = 505; goto done; }
        if (tlen == 0 || sp1[1] != '/') { status = 400; goto done; }
        for (size_t i = 0; i < tlen; i++) {
            unsigned char ch = (unsigned char)sp1[1 + i];
            if (ch <= 0x20 || ch == 0x7f || ch == '#') { status = 400; goto done; }
        }
        target = lyn_strndup(sp1 + 1, tlen);
        const char *p = eol + 2;
        int lines = 0;
        while (p < raw.data + head_len - 2) {
            const char *nl = strstr(p, "\r\n");
            if (++lines > MAX_HEADERS) { status = 431; goto done; }
            if (!add_header(headers, p, (size_t)(nl - p))) { status = 400; goto done; }
            p = nl + 2;
        }
        if (!http10 && !lyn_http_header(headers, "Host")) { status = 400; goto done; }
    }

    /* The body: its size is known before any of it is kept */
    {
        const char *te = lyn_http_header(headers, "Transfer-Encoding");
        const char *cl = lyn_http_header(headers, "Content-Length");
        const char *ct = lyn_http_header(headers, "Content-Type");
        size_t max = ctype_is(ct, "multipart/form-data") ? MAX_UPLOAD : MAX_BODY;
        size_t want = 0;
        bool chunked = false;
        if (te) {
            if (cl) { status = 400; goto done; }
            if (lyn_strcasecmp(te, "chunked") != 0) { status = 501; goto done; }
            chunked = true;
        } else if (cl) {
            if (!*cl) { status = 400; goto done; }
            for (const char *p = cl; *p; p++) {
                if (!isdigit((unsigned char)*p)) { status = 400; goto done; }
                if (want > max) { status = 413; goto done; }
                want = want * 10 + (size_t)(*p - '0');
            }
            if (want > max) { status = 413; goto done; }
        }
        if (chunked || want) {
            c->reserved = (long)(chunked ? max : want);
            if (atomic_fetch_add(&srv->body_bytes, c->reserved) + c->reserved > MAX_BODIES_TOTAL) { status = 503; goto done; }
            const char *expect = lyn_http_header(headers, "Expect");
            if (expect && lyn_strcasecmp(expect, "100-continue") == 0)
                write_all(c->fd, "HTTP/1.1 100 Continue\r\n\r\n", 25, deadline);
            deadline = now_ms() + BODY_SECONDS * 1000;
            if (chunked) {
                LynBuf rest; lynbuf_init_cap(&rest, 4096);
                lynbuf_append(&rest, raw.data + head_len, raw.len - head_len);
                status = read_chunked(c->fd, &rest, &body, max, deadline);
                lynbuf_free(&rest);
            } else {
                size_t have = raw.len - head_len;
                lynbuf_append(&body, raw.data + head_len, have < want ? have : want);
                status = need_bytes(c->fd, &body, 0, want, deadline);
            }
            if (status) goto done;
            keep_reserved(c, (long)body.len); /* chunked: now the size is known */
        }

        char *qmark = strchr(target, '?');
        LynVal *req = lyn_obj();
        lyn_obj_set_str(req, "method", method);
        lyn_obj_set(req, "path", lyn_strn(target, qmark ? (size_t)(qmark - target) : strlen(target)));
        lyn_obj_set(req, "query", lyn_parse_query(qmark ? qmark + 1 : ""));
        lyn_obj_set_str(req, "query_string", qmark ? qmark + 1 : "");
        lyn_obj_set(req, "params", lyn_obj());
        lyn_obj_set(req, "cookies", lyn_parse_cookies(lyn_http_header(headers, "Cookie")));
        lyn_obj_set(req, "raw_body", lyn_strn(body.data, body.len));
        const char *trusted = lyn_env_get(&srv->app->env, "TRUSTED_PROXIES", "");
        char *ip = lyn_resolve_client_ip(c->remote_ip, lyn_http_header(headers, "X-Forwarded-For"), trusted);
        lyn_obj_set_str(req, "ip", ip);
        lyn_obj_set_str(req, "peer", c->remote_ip);
        free(ip);

        LynVal *fields = NULL, *files = NULL;
        if (body.len > 0 && ctype_is(ct, "application/json")) {
            fields = lyn_json_parse_ex(body.data, body.len, LYN_JSON_MAX_SIZE, LYN_JSON_MAX_DEPTH, NULL, 0);
        } else if (body.len > 0 && ctype_is(ct, "application/x-www-form-urlencoded")) {
            if (memchr(body.data, '\0', body.len)) status = 400;
            else fields = lyn_parse_query(body.data);
        } else if (body.len > 0 && ctype_is(ct, "multipart/form-data")) {
            char merr[128];
            LynVal *mp = lyn_parse_multipart(ct, body.data, body.len, merr, sizeof(merr));
            if (mp) {
                fields = lyn_clone(lyn_obj_get(mp, "fields"));
                files  = lyn_clone(lyn_obj_get(mp, "files"));
                lyn_free(mp);
            } else status = 413;
        }
        lyn_obj_set(req, "headers", headers);
        headers = NULL;
        lyn_obj_set(req, "body", fields ? fields : lyn_obj());
        if (files) lyn_obj_set(req, "files", files);
        if (status) lyn_free(req);
        else *out = req;
    }

done:
    lynbuf_free(&raw);
    lynbuf_free(&body);
    lyn_free(headers);
    free(target);
    return status;
}

/* ---------------- Writing an answer ---------------- */

static void put_headers(LynBuf *wire, const LynHttpResponse *resp) {
    for (size_t i = 0; i < resp->headers->u.o.len; i++) {
        const char *hk = resp->headers->u.o.entries[i].key;
        const char *hv = lyn_as_str(resp->headers->u.o.entries[i].val, "");
        if (lyn_has_crlf(hk, strlen(hk)) || lyn_has_crlf(hv, strlen(hv))) continue;
        lynbuf_appendf(wire, "%s: ", hk);
        /* An address is ASCII: programs in between read other bytes each in their own way. The rest stays, also a %41 */
        if (lyn_strcasecmp(hk, "Location") == 0) {
            for (const unsigned char *p = (const unsigned char *)hv; *p; p++)
                if (*p > 0x20 && *p < 0x7f) lynbuf_putc(wire, (char)*p); else lynbuf_appendf(wire, "%%%02X", *p);
        } else lynbuf_puts(wire, hv);
        lynbuf_puts(wire, "\r\n");
    }
    for (size_t i = 0; i < lyn_arr_len(resp->set_cookies); i++) {
        const char *ck = lyn_as_str(lyn_arr_get(resp->set_cookies, i), "");
        if (!lyn_has_crlf(ck, strlen(ck))) lynbuf_appendf(wire, "Set-Cookie: %s\r\n", ck);
    }
}

static void send_response(int fd, const LynHttpResponse *resp, bool head_only) {
    LynBuf wire; lynbuf_init_cap(&wire, resp->body_len + 1024);
    lynbuf_appendf(&wire, "HTTP/1.1 %d %s\r\nConnection: close\r\n", resp->status, status_text(resp->status));
    if (!lyn_has_crlf(resp->ctype, strlen(resp->ctype))) lynbuf_appendf(&wire, "Content-Type: %s\r\n", resp->ctype);
    if (resp->status != 304 && resp->status != 204) lynbuf_appendf(&wire, "Content-Length: %zu\r\n", resp->body_len);
    put_headers(&wire, resp);
    lynbuf_puts(&wire, "\r\n");
    if (!head_only && resp->status != 304 && resp->status != 204) lynbuf_append(&wire, resp->body, resp->body_len);
    write_all(fd, wire.data, wire.len, now_ms() + SEND_SECONDS * 1000);
    lynbuf_free(&wire);
}

static void send_error(int fd, int status) {
    char msg[96], out[320];
    snprintf(msg, sizeof(msg), "%d %s\n", status, status_text(status));
    int n = snprintf(out, sizeof(out),
        "HTTP/1.1 %d %s\r\nConnection: close\r\nContent-Type: text/plain; charset=utf-8\r\n"
        "X-Content-Type-Options: nosniff\r\nContent-Length: %zu\r\n%s\r\n%s",
        status, status_text(status), strlen(msg), status == 503 ? "Retry-After: 2\r\n" : "", msg);
    write_all(fd, out, (size_t)n, now_ms() + 2000);
}

/* Closing a socket with unread bytes in it makes the system drop the answer on its way out: say "that was all", then
 * read on before closing: an upload that is refused, for 5 seconds at most and 1 second without a byte. */
static void close_gently(int fd) {
    char sink[16384];
    shutdown(fd, SHUT_WR);
    int64_t end = now_ms() + 5000;
    for (size_t total = 0; total < 2 * (size_t)MAX_UPLOAD;) {
        int64_t next = now_ms() + 1000;
        ssize_t n = read_some(fd, sink, sizeof(sink), next < end ? next : end);
        if (n <= 0) break;
        total += (size_t)n;
    }
    close(fd);
}

/* True when the browser closed its end of an event stream */
static bool peer_gone(int fd) {
    struct pollfd pf = { fd, POLLIN, 0 };
    if (poll(&pf, 1, 0) <= 0) return false;
    char b[64];
    ssize_t n = recv(fd, b, sizeof(b), 0);
    return n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR);
}

static void nap_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

/* Server-sent events: /_lyn/live?stream=1 and /_lyn/hmr. Stays open until the browser leaves, the
 * visitor may no longer read the channels, or STREAM_SECONDS are over (EventSource connects again
 * and goes on from its Last-Event-ID). */
static void run_stream(Conn *c, LynVal *req, const LynHttpResponse *resp) {
    LynServer *srv = c->srv;
    if (atomic_fetch_add(&srv->streams, 1) >= MAX_STREAMS) {
        atomic_fetch_sub(&srv->streams, 1);
        send_error(c->fd, 503);
        return;
    }
    LynBuf wire; lynbuf_init_cap(&wire, 1024);
    lynbuf_puts(&wire, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: text/event-stream; charset=utf-8\r\n"
                       "X-Accel-Buffering: no\r\n");
    put_headers(&wire, resp);
    lynbuf_puts(&wire, "\r\n");
    bool ok = write_all(c->fd, wire.data, wire.len, now_ms() + 5000);

    int64_t end = now_ms() + STREAM_SECONDS * 1000, next_ping = now_ms() + 15000, next_auth = now_ms() + 2000;
    int64_t since = resp->stream_since;
    LynLiveStream me = {resp->stream_channels, NULL};
    bool follows = resp->stream == LYN_STREAM_LIVE && me.channels; /* Studio's Live Hub counts these */
    if (follows) lyn_live_follow(&srv->app->live, &me);
    while (ok && atomic_load(&srv->running) && now_ms() < end && !peer_gone(c->fd)) {
        lynbuf_clear(&wire);
        ok = lyn_http_stream_next(srv->app, resp, &since, &wire);
        if (ok && wire.len == 0 && now_ms() >= next_ping) {
            lynbuf_puts(&wire, ": still here\n\n");
            next_ping = now_ms() + 15000;
        }
        if (ok && wire.len) ok = write_all(c->fd, wire.data, wire.len, now_ms() + 5000);
        if (ok && resp->stream == LYN_STREAM_LIVE && now_ms() >= next_auth) {
            ok = lyn_http_stream_allowed(srv->app, req, resp->stream_channels);
            next_auth = now_ms() + 2000;
        }
        if (ok) nap_ms(150);
    }
    if (follows) lyn_live_unfollow(&srv->app->live, &me);
    lynbuf_free(&wire);
    atomic_fetch_sub(&srv->streams, 1);
}

/* ---------------- When the app's code ends this process ---------------- */

size_t lyn_server_come_back(char *out, size_t cap, long long seconds, bool head) {
    static const char text[] = "The site is starting again. Please try again in a moment.\n";
    return (size_t)snprintf(out, cap, "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\nContent-Type: text/plain; charset=utf-8\r\n"
        "X-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\nRetry-After: %lld\r\nContent-Length: %zu\r\n\r\n%s",
        seconds, sizeof(text) - 1, head ? "" : text);
}

static const int LAST[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP};
enum { LASTS = sizeof(LAST) / sizeof(LAST[0]) };
static struct sigaction g_before[LASTS];
static LynServer *g_serving;
static pid_t g_process;         /* a child that it starts has the same sockets, and must not answer on them */
static atomic_bool g_said;
static struct { char text[512]; size_t len; } g_back[2], g_failed[2]; /* written beforehand; [1] for HEAD */

/* Runs in a signal handler, after any kind of damage: only calls that are allowed there, and nothing of the app. Who asked
 * for what went wrong reads that it failed; those who wait for their turn read that they should come back; answers on their
 * way get half a second, and requests on their way 0.3 seconds. */
void lyn_server_say_last_words(pthread_t who) {
    LynServer *srv = g_serving;
    if (!srv || getpid() != g_process || atomic_exchange(&g_said, true)) return;
    atomic_store(&srv->running, false); /* who comes now is for the next worker */
    for (int round = 0; round < 100; round++) {
        bool busy = false;
        for (int i = 0; i < MAX_CONNECTIONS; i++) {
            Place *p = &srv->places[i];
            int state = atomic_load(&p->state);
            if (state == FREE || state >= TOLD) continue;
            bool mine = state != TAKEN && pthread_equal(p->thread, who), head = atomic_load(&p->head);
            if (state <= ASKED && goes_on(p, state, state == SENDING || (state < SENDING && now_ms() < atomic_load(&p->since) + 300) ? CUT : TOLD)) {
                int fd = atomic_load(&p->fd);
                ssize_t sent = send(fd, mine ? g_failed[head].text : g_back[head].text, mine ? g_failed[head].len : g_back[head].len, 0);
                (void)sent;
                shutdown(fd, SHUT_WR);
                busy = true;
            } else if (!mine && state != STREAMING && (state != CUT || round < 60)) busy = true;
        }
        if (!busy && round > 0) break; /* (a second look, for one that was just let in) */
        struct timespec nap = {0, 5000000L};
        nanosleep(&nap, NULL);
    }
}

static void last_words(void) { lyn_server_say_last_words(pthread_self()); }

static void on_last(int sig) {
    for (int i = 0; i < LASTS; i++) sigaction(LAST[i], &g_before[i], NULL);
    last_words();
    raise(sig); /* comes when this returns, and ends the process as it would have ended */
}

void lyn_server_last_words(void) {
    static const char text[] = "500 Internal Server Error\n";
    for (int head = 0; head < 2; head++) {
        g_back[head].len = lyn_server_come_back(g_back[head].text, sizeof(g_back[head].text), 1, head);
        g_failed[head].len = (size_t)snprintf(g_failed[head].text, sizeof(g_failed[head].text),
            "HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\nContent-Type: text/plain; charset=utf-8\r\n"
            "X-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\nContent-Length: %zu\r\n\r\n%s", sizeof(text) - 1, head ? "" : text);
    }
    g_process = getpid();
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_last;
    sa.sa_flags = SA_ONSTACK;
    for (int i = 0; i < LASTS; i++) sigaction(LAST[i], &sa, &g_before[i]);
    atexit(last_words); /* (the worker's own ending is _exit) */
}

void lyn_server_last_stack(char *stack, size_t size) {
    stack_t ss;
    if (sigaltstack(NULL, &ss) == 0 && !(ss.ss_flags & SS_DISABLE)) return; /* AddressSanitizer has made one, and takes it away itself */
    memset(&ss, 0, sizeof(ss));
    ss.ss_sp = stack;
    ss.ss_size = size;
    sigaltstack(&ss, NULL);
}

static void *connection_thread(void *arg) {
    Conn *c = (Conn *)arg;
    Place *place = c->place;
    LynVal *req = NULL;
    char stack[LYN_LAST_STACK];
    lyn_server_last_stack(stack, sizeof(stack));
    place->thread = pthread_self();
    int status = goes_on(place, TAKEN, READING) ? read_request(c, &req) : 0;
    if (req) atomic_store(&place->head, strcmp(lyn_obj_get_str(req, "method", ""), "HEAD") == 0);
    if (status >= 0 && !goes_on(place, SENDING, status > 0 ? ANSWERING : ASKED)) {
        /* it has its answer: this process ends */
    } else if (status > 0) {
        send_error(c->fd, status);
    } else if (status == 0) {
        LynHttpResponse resp;
        if (c->srv->app->life) c->srv->app->life->asked = true;
        lyn_http_handle(c->srv->app, req, &resp);
        if (!goes_on(place, ASKED, resp.stream ? STREAMING : ANSWERING)) { /* the same, while it waited for its turn */ }
        else if (resp.stream) { keep_reserved(c, 0); run_stream(c, req, &resp); }
        else send_response(c->fd, &resp, atomic_load(&place->head));
        lyn_http_resp_free(&resp);
    }
    lyn_free(req);
    keep_reserved(c, 0);
    if (atomic_load(&place->state) != CUT) atomic_store(&place->state, OVER);
    if (status < 0) close(c->fd); else close_gently(c->fd);
    atomic_store(&place->state, FREE);
    atomic_fetch_sub(&c->srv->connections, 1);
    free(c);
    return NULL;
}

/* One connection too many: also this answer has to arrive, and nobody else waits for it */
#define MAX_REFUSING 64
static _Atomic int refusing = 0;
static void *refuse(void *arg) {
    int fd = (int)(intptr_t)arg;
    send_error(fd, 503);
    close_gently(fd);
    atomic_fetch_sub(&refusing, 1);
    return NULL;
}

static void *accept_loop(void *arg) {
    LynServer *srv = (LynServer *)arg;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, THREAD_STACK);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    while (atomic_load(&srv->running)) {
        struct pollfd pf = { srv->listen_fd, POLLIN, 0 };
        if (poll(&pf, 1, 200) <= 0 || !atomic_load(&srv->running)) continue;
        struct sockaddr_in cli = {0};
        socklen_t clen = sizeof(cli);
        int fd = accept(srv->listen_fd, (struct sockaddr *)&cli, &clen);
        if (fd < 0) {
            /* out of file descriptors: wait for connections to end instead of spinning */
            if (errno == EMFILE || errno == ENFILE) nap_ms(50);
            continue;
        }
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        if (atomic_fetch_add(&srv->connections, 1) >= MAX_CONNECTIONS) {
            pthread_t one;
            if (atomic_fetch_add(&refusing, 1) >= MAX_REFUSING || pthread_create(&one, &at, refuse, (void *)(intptr_t)fd) != 0) {
                atomic_fetch_sub(&refusing, 1);
                close(fd);
            }
            atomic_fetch_sub(&srv->connections, 1);
            continue;
        }
        Conn *c = (Conn *)calloc(1, sizeof(Conn));
        pthread_t th;
        if (c) {
            c->srv = srv;
            c->fd = fd;
            for (c->place = srv->places; atomic_load(&c->place->state) != FREE;) c->place++; /* (there are as many as connections) */
            atomic_store(&c->place->fd, fd);
            atomic_store(&c->place->since, now_ms());
            atomic_store(&c->place->head, false);
            atomic_store(&c->place->state, TAKEN);
            /* (a connection that is over already may come without an address: then it is nobody's, and stays "") */
            if (clen >= sizeof(cli) && cli.sin_family == AF_INET) inet_ntop(AF_INET, &cli.sin_addr, c->remote_ip, sizeof(c->remote_ip));
        }
        if (!c || pthread_create(&th, &at, connection_thread, c) != 0) {
            if (c) atomic_store(&c->place->state, FREE);
            close(fd);
            free(c);
            atomic_fetch_sub(&srv->connections, 1);
        }
    }
    pthread_attr_destroy(&at);
    return NULL;
}

/* ---------------- Start and stop ---------------- */

bool lyn_server_port_is_shared(const char *host, int port) {
#if defined(__APPLE__)
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (port <= 0 || (host && strcmp(host, "0.0.0.0") == 0)) return false;
    int fd = socket(AF_INET, SOCK_STREAM, 0), yes = 1;
    if (fd < 0) return false;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    bool taken = bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 && errno == EADDRINUSE;
    close(fd);
    return taken;
#else
    (void)host; (void)port;
    return false; /* listening fails there */
#endif
}

int lyn_server_listen(const char *host, int port, int *actual_port_out, char *err, size_t err_cap) {
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (port < 0 || port > 65535) { snprintf(err, err_cap, "%d is not a port", port); return -1; }
    if (!host || !*host || strcmp(host, "localhost") == 0) host = "127.0.0.1";
    if (inet_pton(AF_INET, host, &sa.sin_addr) != 1) {
        snprintf(err, err_cap, "--host takes an IPv4 address, not \"%s\"", host);
        return -1;
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { snprintf(err, err_cap, "%s", strerror(errno)); return -1; }
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(fd, 512) != 0) {
        snprintf(err, err_cap, "cannot listen on %s:%d: %s", host, port, strerror(errno));
        close(fd);
        return -1;
    }
    socklen_t slen = sizeof(sa);
    getsockname(fd, (struct sockaddr *)&sa, &slen);
    if (actual_port_out) *actual_port_out = ntohs(sa.sin_port);
    return fd;
}

LynServer *lyn_server_start_fd(LynApp *app, int fd) {
    signal(SIGPIPE, SIG_IGN);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    LynServer *srv = (LynServer *)calloc(1, sizeof(LynServer));
    srv->app = app;
    srv->listen_fd = fd;
    atomic_store(&srv->running, true);
    g_serving = srv;
    if (pthread_create(&srv->thread, NULL, accept_loop, srv) != 0) { free(srv); return NULL; }
    return srv;
}

void lyn_server_stop(LynServer *srv) {
    if (!srv) return;
    atomic_store(&srv->running, false);
    pthread_join(srv->thread, NULL);
    if (srv->owns_fd) close(srv->listen_fd);
    /* connections still use srv and the app: let them finish (none lives longer than its limits) */
    for (int i = 0; i < 5000 && atomic_load(&srv->connections) > 0; i++) nap_ms(2);
    if (atomic_load(&srv->connections) == 0) { g_serving = NULL; free(srv); }
}
