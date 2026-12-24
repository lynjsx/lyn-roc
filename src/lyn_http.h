#ifndef LYN_HTTP_H
#define LYN_HTTP_H

#include "lyn_eval.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int     status;
    char   *ctype;
    LynVal *headers;     /* key -> val */
    LynVal *set_cookies; /* array of Set-Cookie strings */
    char   *body;
    size_t  body_len;
    int     stream;          /* LYN_STREAM_*: an event stream instead of a body */
    char   *stream_channels; /* comma separated, already authorized */
    int64_t stream_since;
} LynHttpResponse;

enum { LYN_STREAM_NONE = 0, LYN_STREAM_LIVE, LYN_STREAM_HMR };

void lyn_http_resp_init(LynHttpResponse *r);
void lyn_http_resp_free(LynHttpResponse *r);
void lyn_http_resp_set_body(LynHttpResponse *r, int status, const char *ctype, const void *body, size_t len);
void lyn_http_resp_set_json(LynHttpResponse *r, int status, const LynVal *val);

/* In-process full HTTP dispatcher (used by TCP server AND direct tests) */
void lyn_http_handle(LynApp *app, LynVal *req, LynHttpResponse *resp);

/* Route pattern matcher: supports /a/:id and /a/[slug] */
bool lyn_route_match(const char *pattern, const char *path, LynVal *params_out);

/* Multipart parser (H-06: max 50 MB / 1000 parts) */
LynVal *lyn_parse_multipart(const char *content_type, const char *body, size_t body_len,
                            char *err_buf, size_t err_cap);

/* Request header by name, any case; NULL when it isn't there */
const char *lyn_http_header(const LynVal *headers, const char *name);

/* Was this sent on behalf of another site? (Sec-Fetch-Site, Origin against Host) */
bool lyn_http_is_cross_site(const LynVal *req);

/* Does this request come from this computer, not through a proxy or tunnel for somebody else, and ask for it by a name of
 * its own (localhost, *.localhost, 127.0.0.1, [::1])? *why says why not. "peer" is the address that connected. */
bool lyn_http_is_this_computer(const LynVal *req, const char **why);
/* The same rule, and a name counts too that the developer allows in .env (key: LYN_STUDIO_HOSTS or LYN_ADMIN_HOSTS) */
bool lyn_http_is_this_computer_as(const LynApp *app, const char *key, const LynVal *req, const char **why);
#define LYN_WHY_NAME "only as localhost" /* why, when nothing but the name is wrong */

/* May this visitor see what an error tells: its message, paths, source code? Only while developing, at this computer */
bool lyn_http_sees_errors(const LynApp *app, const LynVal *req);

/* May it sign in to the Admin Console with one click, without a password? */
bool lyn_http_quick_sign_in(const LynApp *app, const LynVal *req);

/* May this request use the development tools? *why says why not */
bool lyn_http_dev_allowed(const LynApp *app, const LynVal *req, const char **why);

/* Event streams: what is new since *since, as "data: ..." lines; false ends the stream */
bool lyn_http_stream_next(LynApp *app, const LynHttpResponse *resp, int64_t *since, LynBuf *out);
bool lyn_http_stream_allowed(LynApp *app, LynVal *req, const char *channels);

/* HTTP/1.1 server (lyn_server.c) */
typedef struct LynServer LynServer;

/* A listening socket, or -1 with the reason in err */
/* macOS: does another program listen on this port at all addresses? One at 127.0.0.1 is let in beside it, and gets only a part of what is asked */
bool       lyn_server_port_is_shared(const char *host, int port);
int        lyn_server_listen(const char *host, int port, int *actual_port_out, char *err, size_t err_cap);
LynServer *lyn_server_start_fd(LynApp *app, int listen_fd);
/* The whole answer for who has to ask again: the worker ended, or none runs. Gives its length (always under 512) */
size_t     lyn_server_come_back(char *out, size_t cap, long long seconds, bool head);
/* From now on, when something ends this process (a segmentation fault, abort, exit), those who wait for an answer of a
 * server that starts after this get one */
void       lyn_server_last_words(void);
/* Gives it to them now: this process is about to _exit because of what the thread `who` does */
void       lyn_server_say_last_words(pthread_t who);
/* Room for that in a thread whose own stack may be used up: LYN_LAST_STACK bytes that live as long as the thread */
enum { LYN_LAST_STACK = 65536 };
void       lyn_server_last_stack(char *stack, size_t size);
void       lyn_server_stop(LynServer *srv);

/* Forward hooks implemented in lyn_admin.c and lyn_studio.c */
bool lyn_admin_handle(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp);
void lyn_admin_slug(const char *group, char *out, size_t cap); /* "Billing Ops" -> "billing-ops" */
char *lyn_admin_group_key(const char *name); /* one tab for "Users" and "users"; to free */
bool lyn_studio_handle(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp);

#ifdef __cplusplus
}
#endif

#endif /* LYN_HTTP_H */
