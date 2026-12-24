#ifndef LYN_DEVTOOLS_H
#define LYN_DEVTOOLS_H

/* What Lyn Studio and the Admin Console share: the pages every Lyn port serves (runtime/ui/, copied from lyn-php,
 * never edited here), what differs in this port (name, version, texts and samples in Roc), and the checks of
 * Host and Origin. docs/studio-api.md in lyn-php is the contract. */

#include "lyn_http.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* {name, id, lang, version, fileExt, runtime, runtimeVersion, componentsRepo, keywords} */
LynVal *lyn_port_framework(const char *ext); /* ext: what the project's new files end in, ".lynroc" */
LynVal *lyn_port_studio_features(void);
LynVal *lyn_port_studio_text(void);
LynVal *lyn_port_admin_features(void);
LynVal *lyn_port_admin_text(void);
/* {sections:[{id, label, icon, keywords, html}]}: the Admin Console's Docs tab */
LynVal *lyn_port_admin_docs(void);

#define LYN_COMPONENTS_REPO "lynjsx/roc-components"

/* A shared page (runtime/ui/<file>) with its placeholders filled in one pass: keys[i] becomes vals[i] */
char *lyn_ui_page(const char *file, const char *const *keys, const char *const *vals, size_t n, size_t *len_out);
/* JSON that is safe inside <script>: < > & ' " as \u003C \u003E \u0026 \u0027 \u0022 */
char *lyn_script_json(const LynVal *v);

/* The Host's name: lowercased, without the port and IPv6 brackets ("" when there is no Host) */
void lyn_host_name(const char *host, char *out, size_t cap);
/* localhost, *.localhost or an IP address: a name that another site's DNS can't point at this computer */
bool lyn_host_is_local_name(const char *name);
/* Is name in the comma-separated list of env_key (.env or the process environment)? */
bool lyn_host_in_env_list(const LynApp *app, const char *env_key, const char *name);
/* An Origin (other than "null") whose host:port isn't the Host's */
bool lyn_origin_mismatch(const LynVal *req);

/* What a call to Studio's or the console's API sends has to be a JSON object, whatever its Content-Type says; without a
 * body it is {}. False: it is something else (400). Then its fields: one of the wrong type is an error that names it,
 * not a value made from it. err stays as it is while nothing is wrong, and keeps the first mistake. */
bool lyn_body_is_object(LynVal *req);
const LynVal *lyn_body(const LynVal *req);                                             /* never NULL */
char *lyn_body_text(const LynVal *body, const char *key, char *err, size_t cap);       /* trimmed; "" when missing */
bool lyn_body_flag(const LynVal *body, const char *key, char *err, size_t cap);        /* true itself, and nothing that only looks like it */
/* A whole number of min or more, also one written as text; fallback when it is missing */
int64_t lyn_body_int(const LynVal *body, const char *key, int64_t fallback, int64_t min, char *err, size_t cap);

/* The length of the UTF-8 character at s, or 0 when these bytes are none */
size_t lyn_utf8_at(const unsigned char *s, size_t left);
/* Is this setting of .env a secret, by its name? */
bool lyn_env_key_is_secret(const char *key);
/* The path of this program */
bool lyn_own_path(char *out, size_t cap);

/* Answers with v (and frees it). Text that isn't UTF-8 stays readable JSON (U+FFFD), and a whole number that JavaScript
 * would round (beyond 2^53) goes as text. */
void lyn_dev_reply(LynHttpResponse *resp, int status, LynVal *v);
/* Rows of a table as Studio shows them: a password or token as "[hidden]" (its column is there, its value isn't), bytes
 * that are no text as "binary, 1,234 bytes: 0x..." */
void lyn_dev_cells(LynVal *rows);

/* Annotations as the source writes them: ["# @Auth(\"admin\")", "# @RateLimit(10, 60)"] */
LynVal *lyn_describe_annotations(const LynVal *anns);

/* Studio's UI & Generator actions (lyn_studio_ui.c), after Studio's guards: ui/catalog, ui/remote, ui/remote/preview,
 * ui/remote/demo, ui/remote/install, ui/add, ui/crud, ui/export, ui/install */
void lyn_studio_ui(LynApp *app, LynReqCtx *rc, const char *action, LynHttpResponse *resp);
/* What `lynroc studio:demo <dir>` does: Studio starts it for ui/remote/demo */
int lyn_studio_print_demo(const char *dir);
/* The server stops: a demo that is being made is stopped, and no other begins */
void lyn_studio_stop(void);

/* Up to limit accounts, without secrets; [] without a table */
LynVal *lyn_accounts_list(const LynApp *app, int limit);
/* Those whose column (NULL: the id) says one of the texts, in any case; the caller compares again where the case matters */
LynVal *lyn_accounts_with(const LynApp *app, const char *column, const char *const *texts, int limit);

#ifdef __cplusplus
}
#endif

#endif /* LYN_DEVTOOLS_H */
