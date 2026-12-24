#ifndef LYN_WORKER_H
#define LYN_WORKER_H

#include "lyn_eval.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct LynWorker LynWorker;

/* Each does one thing and says whether there was something to do */
bool lyn_work_one_job(LynApp *app);
bool lyn_work_one_task(LynApp *app, int64_t now);
/* Runs a scheduled task now, as from the scheduler, which it gives back before the run shows as ended (lock: a file that holds one more, or -1); false: err says why (never empty) */
bool lyn_run_task(LynApp *app, size_t index, const char *name, int lock, double *ms, char *err, size_t cap);

/* A thread that does both for as long as it runs */
LynWorker *lyn_worker_start(LynApp *app);
void       lyn_worker_stop(LynWorker *w);

#ifdef __cplusplus
}
#endif

#endif
