#ifndef LYN_ADMIN_H
#define LYN_ADMIN_H

/* What lyn_admin.c (the console) and lyn_admin_rbac.c (its Access Control tab) share */

#include "lyn_http.h"
#include "lyn_project.h"
#include "lyn_runtime.h"

/* Who is in the console */
typedef struct {
    LynVal *user;       /* {id, name, email, role}; NULL: this computer while developing, without an account */
    LynVal *account;    /* the same when it is an account of the app; NULL for LYN_ADMIN_PASSWORD and LYN_ADMIN_TOKEN */
    bool    guarded;    /* production, LYN_ADMIN_PASSWORD(_HASH) or the token; else only this computer gets in */
    bool    dev;        /* development, and the request comes from this computer: there is a Studio */
    bool    quick;      /* one-click sign-in */
    bool    unlimited;  /* may change every role and group, not only hand out what it holds */
} LynAdminWho;

void lyn_admin_reply(LynHttpResponse *resp, int status, LynVal *v);           /* frees v */
void lyn_admin_fail(LynHttpResponse *resp, int status, const char *msg);
bool lyn_admin_method(LynReqCtx *rc, LynHttpResponse *resp, const char *allow); /* false: answered with 405 */
void lyn_admin_label(const char *name, char *out, size_t cap);                /* "billing_ops" -> "Billing Ops" */

/* rbac, rbac/permissions, rbac/roles, rbac/groups, rbac/inspect */
void lyn_admin_rbac(LynApp *app, LynReqCtx *rc, const LynAdminWho *w, const char *action, LynHttpResponse *resp);
LynVal *lyn_admin_rbac_summary(LynApp *app);                                 /* {permissions, roles, groups} */

#endif
