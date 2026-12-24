#ifndef LYN_ROC_H
#define LYN_ROC_H

/* Between the server, which is C, and the app, which is Roc: loads the compiled app, calls its functions, answers
 * what it asks for (platform/Host.roc) and turns the marks in its markup into HTML (platform/Lx.roc). */

#include "lyn_eval.h"

typedef struct LynRoc LynRoc;

/* NULL when the file can't be loaded; err says why */
LynRoc *lyn_roc_open(const char *lib, char *err, size_t cap);
void    lyn_roc_close(LynRoc *r);

/* Each runs one function of the app. After a `crash`, a failed `expect` or Lyn.throw! rc->err_status is set, the
 * memory of the call is free again and the result is NULL. */
char   *lyn_roc_comp(LynReqCtx *rc, const char *name, const LynVal *props, const char *children);
LynVal *lyn_roc_fn(LynReqCtx *rc, const char *name, const LynVal *args);
LynVal *lyn_roc_endpoint(LynReqCtx *rc, const char *name);
LynVal *lyn_roc_job(LynReqCtx *rc, const char *name, const LynVal *payload, int64_t id, const char *lease);
void    lyn_roc_init(LynReqCtx *rc, const char *name);

/* For how many seconds the app has been in its present call. One call runs at a time, so an endless one stops everybody */
long    lyn_roc_busy(void);
pthread_t lyn_roc_who(void); /* the thread that does it */

#endif
