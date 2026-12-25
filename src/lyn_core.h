#ifndef LYN_CORE_H
#define LYN_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LYN_ROC_VERSION "lynroc 0.2.1"
/* The compiler of Roc this was tried with. Roc has no released version yet: others may not understand the platform. */

/* Recursive runtime lock guarding request execution / hot-reload shutdown */
void lyn_rt_lock(void);
void lyn_rt_unlock(void);

/* Framework version string */
void lyn_version_str(char *buf, size_t cap);

/* Pure C11 byte-level security checks (H-01, H-08, H-09, H-12) */
int lyn_html_needs_escape(const char *s, size_t len);
int lyn_has_crlf(const char *s, size_t len);
int lyn_redirect_is_safe(const char *url, size_t len, int allow_external);
int lyn_path_has_dotfile(const char *path, size_t len);


#ifdef __cplusplus
}
#endif

#endif /* LYN_CORE_H */
