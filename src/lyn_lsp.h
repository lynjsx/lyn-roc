#ifndef LYN_LSP_H
#define LYN_LSP_H

#include "lyn_val.h"

#ifdef __cplusplus
extern "C" {
#endif

LynVal *lyn_lsp_handle_message(const LynVal *msg, LynVal **notification_out);
int     lyn_lsp_run_stdio(void);

#ifdef __cplusplus
}
#endif

#endif /* LYN_LSP_H */
