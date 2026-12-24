#ifndef LYN_DRAW_H
#define LYN_DRAW_H

/* Values in HTML: text, attributes, what is chosen in a <select>. runtime/dist/roc.js does the same in the browser. */

#include "lyn_val.h"
#include <stdbool.h>

bool        lyn_js_true(const LynVal *v);
const char *lyn_js_text(const LynVal *v);
void        lyn_js_number_text(double d, char out[40]);
bool        lyn_html_is_bool_attr(const char *name);
char       *lyn_safe_attr_url(const char *attr, const char *url);   /* "javascript:..." becomes "about:blank"; free it */
void        lyn_draw_attr(LynBuf *b, const char *name, const LynVal *v);
void        lyn_draw_textarea(LynBuf *b, const LynVal *v);
void        lyn_draw_select(LynBuf *b, size_t from, const LynVal *v);   /* marks the chosen <option> of what was drawn since */

#endif
