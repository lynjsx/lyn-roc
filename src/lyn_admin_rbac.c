/* The Access Control tab of the Admin Console: permissions, roles, groups and what an account may do. An account that
 * isn't an administrator's (admin.rbac) only gives, changes and takes away what it holds itself: otherwise this tab
 * would be a way to become one. */
#define _POSIX_C_SOURCE 200809L
#include "lyn_admin.h"
#include "lyn_activity.h"
#include "lyn_core.h"
#include "lyn_devtools.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Rows
 * ========================================================================= */

/* lyn_db_query with its values: s = text, i = int64_t */
static LynVal *args_v(const char *kinds, va_list ap) {
    LynVal *a = lyn_arr();
    for (; *kinds; kinds++) lyn_arr_push(a, *kinds == 'i' ? lyn_int(va_arg(ap, int64_t)) : lyn_str(va_arg(ap, const char *)));
    return a;
}

/* NULL when they can't be read */
static LynVal *rows(LynDb *db, const char *sql, const char *kinds, ...) {
    va_list ap;
    va_start(ap, kinds);
    LynVal *a = args_v(kinds, ap), *r = lyn_db_try(db, sql, a);
    va_end(ap);
    lyn_free(a);
    return r;
}

/* Stops at the first statement that fails: *ok */
static int64_t run(LynDb *db, bool *ok, const char *sql, const char *kinds, ...) {
    va_list ap;
    va_start(ap, kinds);
    LynVal *a = args_v(kinds, ap);
    va_end(ap);
    int64_t n = *ok ? lyn_db_exec(db, sql, a) : -1;
    if (n < 0) *ok = false;
    lyn_free(a);
    return n;
}

static bool has_text(const LynVal *list, const char *s) {
    for (size_t i = 0; i < lyn_arr_len(list); i++) if (strcmp(lyn_as_str(lyn_arr_get(list, i), ""), s) == 0) return true;
    return false;
}
static void add_text(LynVal *list, const char *s) { if (*s && !has_text(list, s)) lyn_arr_push(list, lyn_str(s)); }
static int by_text(const void *a, const void *b) { return strcmp(lyn_as_str(*(LynVal *const *)a, ""), lyn_as_str(*(LynVal *const *)b, "")); }
static void sort_text(LynVal *list) { if (lyn_arr_len(list) > 1) qsort(list->u.a.items, list->u.a.len, sizeof(LynVal *), by_text); }

static const LynVal *with_id(const LynVal *list, int64_t id) {
    for (size_t i = 0; i < lyn_arr_len(list); i++) if (lyn_obj_get_int(lyn_arr_get(list, i), "id", -1) == id) return lyn_arr_get(list, i);
    return NULL;
}

/* "finance_ops" for "Finance Ops" */
static void slugify(const char *in, char *out, size_t cap) {
    size_t w = 0;
    bool gap = false;
    for (const char *p = in; *p && w + 2 < cap; p++) {
        if (!isalnum((unsigned char)*p)) { gap = w > 0; continue; }
        if (gap) out[w++] = '_';
        gap = false;
        out[w++] = (char)tolower((unsigned char)*p);
    }
    out[w] = '\0';
    if (!w) snprintf(out, cap, "custom");
}

/* =========================================================================
 * Permissions
 * ========================================================================= */

/* The key as it is stored ("" when it can't be one) */
static void key_of(const char *in, char out[192]) {
    char *t = lyn_trim_alloc(in);
    size_t n = strlen(t);
    bool ok = n > 0 && n < 190 && (isalnum((unsigned char)t[0]) || strcmp(t, "*") == 0);
    for (size_t i = 0; ok && i < n; i++) ok = isalnum((unsigned char)t[i]) || strchr("._:*-", t[i]);
    out[0] = '\0';
    if (ok) for (size_t i = 0; i <= n; i++) out[i] = (char)tolower((unsigned char)t[i]);
    free(t);
}

static void category_of(const char *key, char *out, size_t cap) {
    char first[100];
    size_t n = strcspn(key, ".:");
    if (strcmp(key, "*") == 0) { snprintf(out, cap, "System"); return; }
    if (!n || !key[n]) { snprintf(out, cap, "General"); return; }
    snprintf(first, sizeof(first), "%.*s", (int)(n < 99 ? n : 99), key);
    lyn_admin_label(first, out, cap);
}

/* "Tasks — Delete" for "tasks.delete" */
static void label_of(const char *key, char *out, size_t cap) {
    if (strcmp(key, "*") == 0) { snprintf(out, cap, "Full Access (All Permissions)"); return; }
    size_t w = 0;
    out[0] = '\0';
    for (const char *p = key; *p;) {
        char part[100], word[120];
        size_t n = strcspn(p, ".:");
        snprintf(part, sizeof(part), "%.*s", (int)(n < 99 ? n : 99), p);
        lyn_admin_label(part, word, sizeof(word));
        int k = snprintf(out + w, cap - w, "%s%s", w ? " \xE2\x80\x94 " : "", word);
        if (k < 0 || (size_t)k >= cap - w) break;
        w += (size_t)k;
        p += p[n] ? n + 1 : n;
    }
}

static LynVal *permission_json(const char *key, const char *label, const char *category, const char *description, bool custom) {
    char l[400], c[120];
    LynVal *p = lyn_obj();
    label_of(key, l, sizeof(l));
    category_of(key, c, sizeof(c));
    lyn_obj_set_str(p, "key", key);
    lyn_obj_set_str(p, "label", label && *label ? label : l);
    lyn_obj_set_str(p, "category", category && *category && lyn_strcasecmp(category, "general") != 0 ? category : c);
    lyn_obj_set_str(p, "description", description ? description : "");
    lyn_obj_set_bool(p, "isCustom", custom);
    lyn_obj_set(p, "sources", lyn_arr());
    return p;
}

static int by_category(const void *x, const void *y) {
    const LynVal *a = *(LynVal *const *)x, *b = *(LynVal *const *)y;
    int c = strcmp(lyn_obj_get_str(a, "category", ""), lyn_obj_get_str(b, "category", ""));
    return c ? c : strcmp(lyn_obj_get_str(a, "key", ""), lyn_obj_get_str(b, "key", ""));
}

/* Those the source asks for (with where) and those of the table; "orders.*" is no permission, it stands for some */
static LynVal *permissions(LynApp *app) {
    LynVal *seen = lyn_obj(), *out = lyn_arr();
    if (app->perms && app->perms->db) {
        LynVal *r = rows(app->perms->db, "SELECT name, label, group_name, description, custom FROM lyn_permissions ORDER BY name", "");
        for (size_t i = 0; i < lyn_arr_len(r); i++) {
            const LynVal *x = lyn_arr_get(r, i);
            const char *key = lyn_obj_get_str(x, "name", "");
            if (!*key || strpbrk(key, "*|")) continue;
            bool custom = lyn_obj_get_int(x, "custom", 0) != 0;
            LynVal *p = permission_json(key, lyn_obj_get_str(x, "label", ""), lyn_obj_get_str(x, "group_name", ""), lyn_obj_get_str(x, "description", ""), custom);
            if (custom) {
                LynVal *s = lyn_obj();
                lyn_obj_set_str(s, "kind", "custom");
                lyn_obj_set_str(s, "tag", "Admin Custom");
                lyn_arr_push(lyn_obj_get(p, "sources"), s);
            }
            lyn_obj_set(seen, key, p);
        }
        lyn_free(r);
    } else if (app->perms) {
        for (size_t i = 0; i < app->perms->perms->u.o.len; i++) {
            const char *key = app->perms->perms->u.o.entries[i].key;
            const LynVal *p = app->perms->perms->u.o.entries[i].val;
            if (!strpbrk(key, "*|")) lyn_obj_set(seen, key, permission_json(key, "", lyn_obj_get_str(p, "group", ""), lyn_obj_get_str(p, "description", ""), false));
        }
    }
    for (size_t i = 0; i < lyn_arr_len(app->permission_uses); i++) {
        const LynVal *u = lyn_arr_get(app->permission_uses, i);
        const char *all = lyn_obj_get_str(u, "key", "");
        for (const char *p = all; *p;) { /* "tasks.edit|tasks.manage" asks for one of the two */
            size_t n = strcspn(p, "|");
            char *raw = lyn_strndup(p, n), *key = lyn_trim_alloc(raw);
            if (*key && !strchr(key, '*')) {
                LynVal *o = lyn_obj_get(seen, key), *s = lyn_clone(u);
                if (!o) { o = permission_json(key, "", "", "", false); lyn_obj_set(seen, key, o); }
                lyn_obj_del(s, "key");
                if (app->paths) {
                    char *file = lyn_strdup(lyn_paths_rel(app->paths, lyn_obj_get_str(u, "file", "")));
                    lyn_obj_set_str(s, "file", file);
                    free(file);
                }
                lyn_arr_push(lyn_obj_get(o, "sources"), s);
            }
            free(key); free(raw);
            p += p[n] ? n + 1 : n;
        }
    }
    for (size_t i = 0; i < seen->u.o.len; i++) lyn_arr_push(out, lyn_clone(seen->u.o.entries[i].val));
    lyn_free(seen);
    if (lyn_arr_len(out) > 1) qsort(out->u.a.items, out->u.a.len, sizeof(LynVal *), by_category);
    return out;
}

/* =========================================================================
 * Roles and groups
 * ========================================================================= */

/* [{id, slug, name, description, isSystem, permissions, denied, permissionCount, groupIds, groupCount}]; id is the row's
 * number, isSystem: code defines it. "denied" is for this file, see shown(). *read turns
 * false when one of the tables can't be read: then nothing may be decided with it */
static LynVal *roles(LynDb *db, bool *read) {
    LynVal *out = lyn_arr();
    LynVal *r = rows(db, "SELECT rowid AS id, name, label, description, system FROM lyn_roles ORDER BY name", "");
    LynVal *p = rows(db, "SELECT role_name, permission_name, effect FROM lyn_role_permissions ORDER BY permission_name", "");
    LynVal *g = rows(db, "SELECT role_name, group_id FROM lyn_rbac_group_roles WHERE group_id IN (SELECT id FROM lyn_rbac_groups) ORDER BY group_id", "");
    for (size_t i = 0; i < lyn_arr_len(r); i++) {
        const LynVal *x = lyn_arr_get(r, i);
        const char *slug = lyn_obj_get_str(x, "name", ""), *label = lyn_obj_get_str(x, "label", "");
        char name[200];
        LynVal *o = lyn_obj(), *allow = lyn_arr(), *deny = lyn_arr(), *ids = lyn_arr();
        lyn_admin_label(slug, name, sizeof(name));
        for (size_t k = 0; k < lyn_arr_len(p); k++) {
            const LynVal *y = lyn_arr_get(p, k);
            if (strcmp(lyn_obj_get_str(y, "role_name", ""), slug) == 0)
                add_text(strcmp(lyn_obj_get_str(y, "effect", "allow"), "deny") == 0 ? deny : allow, lyn_obj_get_str(y, "permission_name", ""));
        }
        for (size_t k = 0; k < lyn_arr_len(g); k++)
            if (strcmp(lyn_obj_get_str(lyn_arr_get(g, k), "role_name", ""), slug) == 0) lyn_arr_push(ids, lyn_int(lyn_obj_get_int(lyn_arr_get(g, k), "group_id", 0)));
        lyn_obj_set_int(o, "id", lyn_obj_get_int(x, "id", 0));
        lyn_obj_set_str(o, "slug", slug);
        lyn_obj_set_str(o, "name", *label ? label : name);
        lyn_obj_set_str(o, "description", lyn_obj_get_str(x, "description", ""));
        lyn_obj_set_bool(o, "isSystem", lyn_obj_get_int(x, "system", 0) != 0);
        lyn_obj_set_int(o, "permissionCount", (int64_t)lyn_arr_len(allow));
        lyn_obj_set(o, "permissions", allow);
        lyn_obj_set(o, "denied", deny);
        lyn_obj_set_int(o, "groupCount", (int64_t)lyn_arr_len(ids));
        lyn_obj_set(o, "groupIds", ids);
        lyn_arr_push(out, o);
    }
    *read = *read && r && p && g;
    lyn_free(r); lyn_free(p); lyn_free(g);
    return out;
}

/* A role as the page gets it: every port sends the same fields */
static LynVal *shown(const LynVal *role) {
    LynVal *o = role ? lyn_clone(role) : lyn_null();
    if (role) lyn_obj_del(o, "denied");
    return o;
}

/* What a list of roles gives together: a denial of one takes it from all */
static LynVal *together(const LynVal *all, const LynVal *role_ids) {
    LynVal *out = lyn_arr(), *deny = lyn_arr();
    for (size_t i = 0; i < lyn_arr_len(role_ids); i++) {
        const LynVal *d = lyn_obj_get(with_id(all, lyn_arr_get(role_ids, i)->u.i), "denied");
        for (size_t k = 0; k < lyn_arr_len(d); k++) add_text(deny, lyn_as_str(lyn_arr_get(d, k), ""));
    }
    for (size_t i = 0; i < lyn_arr_len(role_ids); i++) {
        const LynVal *p = lyn_obj_get(with_id(all, lyn_arr_get(role_ids, i)->u.i), "permissions");
        for (size_t k = 0; k < lyn_arr_len(p); k++) {
            const char *key = lyn_as_str(lyn_arr_get(p, k), "");
            bool no = false;
            for (size_t d = 0; d < lyn_arr_len(deny) && !no; d++) no = lyn_perm_match_pattern(lyn_as_str(lyn_arr_get(deny, d), ""), key);
            if (!no) add_text(out, key);
        }
    }
    lyn_free(deny);
    sort_text(out);
    return out;
}

static LynVal *groups(LynDb *db, const LynVal *all, bool *read) {
    LynVal *out = lyn_arr();
    LynVal *g = rows(db, "SELECT id, name, slug, description FROM lyn_rbac_groups ORDER BY name, id", "");
    LynVal *r = rows(db, "SELECT gr.group_id, r.rowid AS role_id FROM lyn_rbac_group_roles gr JOIN lyn_roles r ON r.name = gr.role_name ORDER BY r.name", "");
    LynVal *m = rows(db, "SELECT group_id, user_id FROM lyn_rbac_group_members ORDER BY user_id", "");
    for (size_t i = 0; i < lyn_arr_len(g); i++) {
        const LynVal *x = lyn_arr_get(g, i);
        int64_t id = lyn_obj_get_int(x, "id", 0);
        LynVal *o = lyn_obj(), *ids = lyn_arr(), *list = lyn_arr(), *members = lyn_arr();
        for (size_t k = 0; k < lyn_arr_len(r); k++) {
            if (lyn_obj_get_int(lyn_arr_get(r, k), "group_id", 0) != id) continue;
            int64_t rid = lyn_obj_get_int(lyn_arr_get(r, k), "role_id", 0);
            const LynVal *role = with_id(all, rid);
            static const char *const KEEP[] = {"id", "slug", "name", "permissionCount", NULL};
            LynVal *s = lyn_obj();
            for (int j = 0; role && KEEP[j]; j++) lyn_obj_set(s, KEEP[j], lyn_clone(lyn_obj_get(role, KEEP[j])));
            lyn_arr_push(ids, lyn_int(rid));
            lyn_arr_push(list, s);
        }
        for (size_t k = 0; k < lyn_arr_len(m); k++)
            if (lyn_obj_get_int(lyn_arr_get(m, k), "group_id", 0) == id) add_text(members, lyn_obj_get_str(lyn_arr_get(m, k), "user_id", ""));
        lyn_obj_set_int(o, "id", id);
        lyn_obj_set_str(o, "slug", lyn_obj_get_str(x, "slug", ""));
        lyn_obj_set_str(o, "name", lyn_obj_get_str(x, "name", ""));
        lyn_obj_set_str(o, "description", lyn_obj_get_str(x, "description", ""));
        lyn_obj_set(o, "effectivePermissions", together(all, ids));
        lyn_obj_set(o, "roleIds", ids);
        lyn_obj_set(o, "roles", list);
        lyn_obj_set_int(o, "memberCount", (int64_t)lyn_arr_len(members));
        lyn_obj_set(o, "memberIds", members);
        lyn_arr_push(out, o);
    }
    *read = *read && g && r && m;
    lyn_free(g); lyn_free(r); lyn_free(m);
    return out;
}

/* The accounts, with ids as text: a group's members are kept as text */
static LynVal *users(LynApp *app) {
    LynVal *all = lyn_accounts_list(app, 200), *out = lyn_arr();
    static const char *const NAME[] = {"name", "full_name", "username", "email", NULL};
    for (size_t i = 0; i < lyn_arr_len(all); i++) {
        const LynVal *a = lyn_arr_get(all, i);
        char *id = lyn_to_cstr_alloc(lyn_obj_get(a, "id")), anon[80];
        const char *name = "";
        for (int k = 0; NAME[k] && !*name; k++) name = lyn_obj_get_str(a, NAME[k], "");
        snprintf(anon, sizeof(anon), "User #%.60s", id);
        LynVal *u = lyn_obj();
        lyn_obj_set_str(u, "id", id);
        lyn_obj_set_str(u, "name", *name ? name : anon);
        lyn_obj_set_str(u, "email", lyn_obj_get_str(a, "email", ""));
        lyn_obj_set_str(u, "role", lyn_obj_get_str(a, "role", ""));
        lyn_arr_push(out, u);
        free(id);
    }
    lyn_free(all);
    return out;
}

LynVal *lyn_admin_rbac_summary(LynApp *app) {
    LynVal *s = lyn_obj(), *p = permissions(app);
    lyn_obj_set_int(s, "permissions", (int64_t)lyn_arr_len(p));
    lyn_free(p);
    static const char *const T[][2] = {{"roles", "SELECT COUNT(*) AS n FROM lyn_roles"}, {"groups", "SELECT COUNT(*) AS n FROM lyn_rbac_groups"}};
    for (int i = 0; i < 2; i++) {
        LynVal *r = app->perms && app->perms->db ? lyn_db_query_one(app->perms->db, T[i][1], NULL) : NULL;
        lyn_obj_set_int(s, T[i][0], lyn_obj_get_int(r, "n", 0));
        lyn_free(r);
    }
    return s;
}

/* =========================================================================
 * What the account may hand out
 * ========================================================================= */

/* Does the account hold key (its own role is set by may_give)? One with a * also has to cover nothing that is denied to it. */
static bool holds(LynApp *app, const char *uid, const char *key) {
    if (!*key || strchr(key, '|') || !lyn_perms_can(app->perms, uid, key)) return false;
    if (!strchr(key, '*')) return true;
    LynVal *d = rows(app->perms->db,
        "SELECT permission_name FROM lyn_user_permissions WHERE user_id = ? AND effect = 'deny' UNION "
        "SELECT permission_name FROM lyn_role_permissions WHERE effect = 'deny' AND role_name IN (SELECT role_name FROM lyn_user_roles WHERE user_id = ? "
        "UNION SELECT r.role_name FROM lyn_rbac_group_roles r JOIN lyn_rbac_group_members m ON m.group_id = r.group_id WHERE m.user_id = ?)", "sss", uid, uid, uid);
    bool ok = d != NULL; /* what can't be read may deny it */
    for (size_t i = 0; i < lyn_arr_len(d) && ok; i++) {
        const char *no = lyn_obj_get_str(lyn_arr_get(d, i), "permission_name", "");
        ok = !lyn_perm_match_pattern(key, no) && !strchr(no, '*'); /* two patterns may meet anywhere: then no */
    }
    lyn_free(d);
    return ok;
}

/* False, and answered with 403, when one of the keys is more than the account holds */
static bool may_give(LynApp *app, const LynAdminWho *w, const LynVal *keys, LynHttpResponse *resp) {
    if (w->unlimited) return true;
    char *uid = lyn_to_cstr_alloc(lyn_obj_get(w->account, "id"));
    bool ok = true;
    lyn_perms_own_role(w->account);
    for (size_t i = 0; i < lyn_arr_len(keys) && ok; i++) {
        const char *k = lyn_as_str(lyn_arr_get(keys, i), "");
        if ((ok = holds(app, uid, k))) continue;
        char msg[300];
        snprintf(msg, sizeof(msg), "This needs the '%.190s' permission, which your account doesn't have.", k);
        lyn_admin_fail(resp, 403, msg);
    }
    lyn_perms_own_role(NULL);
    free(uid);
    return ok;
}

/* All that a role says: what it gives and what it denies */
static void role_keys(const LynVal *role, LynVal *keys) {
    static const char *const K[] = {"permissions", "denied", NULL};
    for (int i = 0; K[i]; i++) {
        const LynVal *l = lyn_obj_get(role, K[i]);
        for (size_t k = 0; k < lyn_arr_len(l); k++) add_text(keys, lyn_as_str(lyn_arr_get(l, k), ""));
    }
}

static void audit(LynApp *app, const LynAdminWho *w, bool *ok, const char *action, const char *target, const char *detail) {
    char *id = w->user ? lyn_to_cstr_alloc(lyn_obj_get(w->user, "id")) : lyn_strdup("local");
    const char *mail = lyn_obj_get_str(w->user, "email", "");
    run(app->perms->db, ok, "INSERT INTO lyn_permission_audit (actor, action, target, detail) VALUES (?, ?, ?, ?)", "ssss", *mail ? mail : id, action, target, detail);
    free(id);
}

/* What the database said is only for developers */
static void failed(LynApp *app, const char *what, LynHttpResponse *resp) {
    char msg[600];
    snprintf(msg, sizeof(msg), "%s%s%s", what, lyn_env_is_prod(&app->env) ? "" : ": ", lyn_env_is_prod(&app->env) ? "" : app->perms->db->last_err);
    char *m = lyn_mask_message(&app->env, msg);
    lyn_admin_fail(resp, 500, m);
    free(m);
}

/* A change of more than one statement: all of it or nothing */
static bool finish(LynApp *app, bool ok, LynHttpResponse *resp) {
    if (ok && lyn_db_commit(app->perms->db)) return true;
    failed(app, "Nothing was saved", resp);
    lyn_db_rollback(app->perms->db);
    return false;
}

/* =========================================================================
 * The actions
 * ========================================================================= */

static LynVal *ok_with(const char *key, LynVal *v) {
    LynVal *o = lyn_obj();
    lyn_obj_set_bool(o, "ok", true);
    lyn_obj_set(o, key, v);
    return o;
}

static bool is_method(LynReqCtx *rc, const char *m) { return strcmp(lyn_obj_get_str(rc->req, "method", "GET"), m) == 0; }

/* 7 or "7"; 0 for what is no id: "7x", "abc", -1 */
static int64_t as_id(const LynVal *v) {
    if (v && v->type == LYN_INT) return v->u.i > 0 ? v->u.i : 0;
    const char *s = lyn_as_str(v, "");
    char *end;
    long long n = strtoll(s, &end, 10);
    return isdigit((unsigned char)*s) && !*end && n > 0 && n < INT64_MAX ? (int64_t)n : 0;
}

/* The number in the body or, for DELETE, the address; 0 = none */
static int64_t id_of(LynReqCtx *rc) {
    const LynVal *v = lyn_obj_get(lyn_obj_get(rc->req, "body"), "id");
    return as_id(v && v->type != LYN_NULL ? v : lyn_obj_get(lyn_obj_get(rc->req, "query"), "id"));
}

static char *body_text(LynReqCtx *rc, const char *key) { return lyn_trim_alloc(lyn_obj_get_str(lyn_obj_get(rc->req, "body"), key, "")); }

/* A body whose fields are what they have to be: text, a whole number as id, and lists of texts or numbers. A list that is
 * none would otherwise look like one that wasn't sent, and an id that is none like a new role. */
static bool json_body(LynReqCtx *rc, LynHttpResponse *resp) {
    static const char *const TEXTS[] = {"key", "label", "category", "name", "slug", "description", NULL}, *const LISTS[] = {"permissions", "roleIds", "memberIds", NULL};
    const LynVal *b = lyn_body(rc->req);
    char err[160] = "";
    if (!b->u.o.len) { lyn_admin_fail(resp, 400, "JSON payload required"); return false; }
    for (int i = 0; TEXTS[i]; i++) free(lyn_body_text(b, TEXTS[i], err, sizeof(err)));
    lyn_body_int(b, "id", 0, 1, err, sizeof(err));
    for (int i = 0; LISTS[i] && !*err; i++) {
        const LynVal *l = lyn_obj_get(b, LISTS[i]);
        bool ok = !l || l->type == LYN_NULL || l->type == LYN_ARR;
        for (size_t j = 0; ok && j < lyn_arr_len(l); j++) ok = lyn_arr_get(l, j)->type == LYN_STR || lyn_arr_get(l, j)->type == LYN_INT;
        if (!ok) snprintf(err, sizeof(err), "\"%s\" has to be a list", LISTS[i]);
    }
    if (*err) lyn_admin_fail(resp, 422, err);
    return !*err;
}

static void api_permissions(LynApp *app, LynReqCtx *rc, const LynAdminWho *w, LynHttpResponse *resp) {
    if (!lyn_admin_method(rc, resp, "POST, DELETE")) return;
    LynDb *db = app->perms->db;
    bool del = is_method(rc, "DELETE"), ok = true;
    if (!del && !json_body(rc, resp)) return;
    char key[192], *given = body_text(rc, "key"), msg[420];
    if (del && !*given) { free(given); given = lyn_trim_alloc(lyn_obj_get_str(lyn_obj_get(rc->req, "query"), "key", "")); }
    key_of(given, key);
    LynVal *keys = lyn_arr();
    lyn_arr_push(keys, lyn_str(key));
    if (del && !*given) lyn_admin_fail(resp, 400, "Permission key is required");
    else if (!*key || strcmp(key, "*") == 0) {
        snprintf(msg, sizeof(msg), "Invalid permission key '%.190s'. Use lowercase letters, numbers, dots, colons, underscores, or hyphens (e.g. 'tasks.delete').", given);
        lyn_admin_fail(resp, 422, msg);
    } else if (!may_give(app, w, keys, resp)) {
        /* answered */
    } else if (del) { /* one that code defines stays: it would be back at the next start */
        if (!lyn_db_begin(db)) { finish(app, false, resp); goto out; }
        int64_t n = run(db, &ok, "DELETE FROM lyn_permissions WHERE name = ? AND custom = 1", "s", key);
        if (ok && n > 0) {
            run(db, &ok, "DELETE FROM lyn_role_permissions WHERE permission_name = ?", "s", key);
            audit(app, w, &ok, "delete_permission", key, "");
        }
        if (finish(app, ok, resp)) lyn_admin_reply(resp, 200, ok_with("deleted", lyn_bool(n > 0)));
    } else {
        char *label = body_text(rc, "label"), *cat = body_text(rc, "category"), *desc = body_text(rc, "description");
        LynVal *p = permission_json(key, label, cat, desc, true);
        const char *group = lyn_obj_get_str(p, "category", "General");
        ok = lyn_db_begin(db);
        /* (custom only for a new one: defining one again that code has doesn't make it removable) */
        run(db, &ok, "INSERT INTO lyn_permissions (name, label, group_name, description, custom) VALUES (?, ?, ?, ?, 1) "
                     "ON CONFLICT(name) DO UPDATE SET label = excluded.label, group_name = excluded.group_name, description = excluded.description",
            "ssss", key, lyn_obj_get_str(p, "label", ""), group, desc);
        audit(app, w, &ok, "save_permission", key, desc);
        if (finish(app, ok, resp)) {
            LynVal *all = permissions(app), *now = NULL;
            for (size_t i = 0; i < lyn_arr_len(all) && !now; i++) if (strcmp(lyn_obj_get_str(lyn_arr_get(all, i), "key", ""), key) == 0) now = lyn_clone(lyn_arr_get(all, i));
            lyn_admin_reply(resp, 200, ok_with("permission", now ? now : lyn_clone(p))); /* ("orders.*" isn't in the list) */
            lyn_free(all);
        }
        lyn_free(p);
        free(label); free(cat); free(desc);
    }
out:
    lyn_free(keys);
    free(given);
}

static void not_found(LynHttpResponse *resp, int status, const char *what, int64_t id) {
    char msg[80];
    snprintf(msg, sizeof(msg), "%s #%lld not found.", what, (long long)id);
    lyn_admin_fail(resp, status, msg);
}

static void api_roles(LynApp *app, LynReqCtx *rc, const LynAdminWho *w, LynHttpResponse *resp) {
    if (!lyn_admin_method(rc, resp, "POST, DELETE")) return;
    LynDb *db = app->perms->db;
    bool del = is_method(rc, "DELETE"), ok = true, open = true, read = true; /* what is checked is still so when it is changed: one transaction */
    if (!del && !json_body(rc, resp)) return;
    int64_t id = id_of(rc);
    if (del && !id) { lyn_admin_fail(resp, 400, "Role id is required"); return; }
    if (!lyn_db_begin(db)) { finish(app, false, resp); return; }
    LynVal *all = roles(db, &read), *keys = lyn_arr();
    const LynVal *old = id ? with_id(all, id) : NULL;
    const char *was = lyn_obj_get_str(old, "slug", "");
    if (!read) { open = false; finish(app, false, resp); goto out; }
    if (del) {
        role_keys(old, keys);
        if (old && !may_give(app, w, keys, resp)) goto out;
        if (old) {
            static const char *const Q[] = {"DELETE FROM lyn_role_permissions WHERE role_name = ?", "DELETE FROM lyn_rbac_group_roles WHERE role_name = ?",
                                            "DELETE FROM lyn_user_roles WHERE role_name = ?", "DELETE FROM lyn_roles WHERE name = ?", NULL};
            for (int i = 0; Q[i]; i++) run(db, &ok, Q[i], "s", was);
            run(db, &ok, "INSERT OR IGNORE INTO lyn_role_ids (id) VALUES (?)", "i", id); /* used: no other role gets it */
            run(db, &ok, "DELETE FROM lyn_role_ids", "");
            audit(app, w, &ok, "delete_role", was, "");
        }
        open = false;
        if (finish(app, ok, resp)) lyn_admin_reply(resp, 200, ok_with("deleted", lyn_bool(old != NULL)));
        goto out;
    }

    const LynVal *body = lyn_obj_get(rc->req, "body"), *perms = lyn_obj_get(body, "permissions");
    char *name = body_text(rc, "name"), *given = body_text(rc, "slug"), *desc = body_text(rc, "description"), slug[128], msg[320];
    LynVal *want = lyn_arr();
    bool set = perms && perms->type == LYN_ARR;
    /* the slug is what code asks for: it stays as it is unless another one is given */
    if (old && (!*given || strcmp(given, was) == 0)) snprintf(slug, sizeof(slug), "%s", was);
    else slugify(*given ? given : name, slug, sizeof(slug));
    if (id && !old) { not_found(resp, 422, "Role", id); goto done; }
    if (!*name) { lyn_admin_fail(resp, 422, "Role name is required."); goto done; }
    for (size_t i = 0; i < lyn_arr_len(all); i++) {
        if (lyn_arr_get(all, i) == old || lyn_strcasecmp(lyn_obj_get_str(lyn_arr_get(all, i), "slug", ""), slug) != 0) continue;
        snprintf(msg, sizeof(msg), "Role slug '%s' %s", slug, old ? "is already in use." : "already exists.");
        lyn_admin_fail(resp, 422, msg);
        goto done;
    }
    for (size_t i = 0; set && i < lyn_arr_len(perms); i++) {
        const char *k = lyn_as_str(lyn_arr_get(perms, i), "");
        char key[192];
        key_of(k, key);
        if (*key) { add_text(want, key); continue; }
        /* (code may have given the role a key that this tab wouldn't make: it can stay) */
        if (has_text(lyn_obj_get(old, "permissions"), k)) { add_text(want, k); continue; }
        snprintf(msg, sizeof(msg), "Invalid permission key '%.190s'.", k);
        lyn_admin_fail(resp, 422, msg);
        goto done;
    }
    /* whoever changes a role changes it for all that have it: they need what it had and what it gets */
    role_keys(old, keys);
    for (size_t i = 0; i < lyn_arr_len(want); i++) add_text(keys, lyn_as_str(lyn_arr_get(want, i), ""));
    if (!may_give(app, w, keys, resp)) goto done;

    if (!old) {
        run(db, &ok, "INSERT INTO lyn_role_ids (id) SELECT 1 + MAX(COALESCE((SELECT MAX(rowid) FROM lyn_roles), 0), COALESCE((SELECT seq FROM sqlite_sequence WHERE name = 'lyn_role_ids'), 0))", "");
        id = lyn_db_last_insert_id(db);
        run(db, &ok, "DELETE FROM lyn_role_ids", "");
        run(db, &ok, "INSERT INTO lyn_roles (rowid, name, label, description) VALUES (?, ?, ?, ?)", "isss", id, slug, name, desc);
    } else {
        run(db, &ok, "UPDATE lyn_roles SET name = ?, label = ?, description = ? WHERE rowid = ?", "sssi", slug, name, desc, id);
        if (strcmp(slug, was) != 0) {
            static const char *const Q[] = {"UPDATE lyn_role_permissions SET role_name = ? WHERE role_name = ?", "UPDATE lyn_rbac_group_roles SET role_name = ? WHERE role_name = ?",
                                            "UPDATE lyn_user_roles SET role_name = ? WHERE role_name = ?", NULL};
            for (int i = 0; Q[i]; i++) run(db, &ok, Q[i], "ss", slug, was);
        }
    }
    if (set) { /* what is denied to the role stays: this tab doesn't show it as granted */
        run(db, &ok, "DELETE FROM lyn_role_permissions WHERE role_name = ? AND effect = 'allow'", "s", slug);
        for (size_t i = 0; i < lyn_arr_len(want); i++) {
            const char *k = lyn_as_str(lyn_arr_get(want, i), "");
            run(db, &ok, "INSERT INTO lyn_role_permissions (role_name, permission_name, effect) VALUES (?, ?, 'allow') ON CONFLICT DO NOTHING", "ss", slug, k);
            run(db, &ok, "INSERT INTO lyn_permissions (name) VALUES (?) ON CONFLICT DO NOTHING", "s", k);
        }
    }
    audit(app, w, &ok, old ? "update_role" : "create_role", slug, name);
    open = false;
    if (finish(app, ok, resp)) {
        LynVal *now = roles(db, &read);
        const LynVal *r = with_id(now, id);
        lyn_admin_reply(resp, 200, ok_with("role", shown(r)));
        lyn_free(now);
    }
done:
    free(name); free(given); free(desc);
    lyn_free(want);
out:
    if (open) lyn_db_rollback(db); /* refused */
    lyn_free(all);
    lyn_free(keys);
}

static void api_groups(LynApp *app, LynReqCtx *rc, const LynAdminWho *w, LynHttpResponse *resp) {
    if (!lyn_admin_method(rc, resp, "POST, DELETE")) return;
    LynDb *db = app->perms->db;
    bool del = is_method(rc, "DELETE"), ok = true, open = true, read = true; /* what is checked is still so when it is changed: one transaction */
    if (!del && !json_body(rc, resp)) return;
    int64_t id = id_of(rc);
    if (del && !id) { lyn_admin_fail(resp, 400, "User group id is required"); return; }
    if (!lyn_db_begin(db)) { finish(app, false, resp); return; }
    LynVal *all = roles(db, &read), *list = groups(db, all, &read), *keys = lyn_arr();
    const LynVal *old = id ? with_id(list, id) : NULL, *had = lyn_obj_get(old, "roleIds");
    if (!read) { open = false; finish(app, false, resp); goto out; }
    for (size_t i = 0; i < lyn_arr_len(had); i++) role_keys(with_id(all, lyn_arr_get(had, i)->u.i), keys);
    if (del) {
        if (old && !may_give(app, w, keys, resp)) goto out;
        if (old) {
            static const char *const Q[] = {"DELETE FROM lyn_rbac_group_roles WHERE group_id = ?", "DELETE FROM lyn_rbac_group_members WHERE group_id = ?", "DELETE FROM lyn_rbac_groups WHERE id = ?", NULL};
            for (int i = 0; Q[i]; i++) run(db, &ok, Q[i], "i", id);
            audit(app, w, &ok, "delete_group", lyn_obj_get_str(old, "slug", ""), "");
        }
        open = false;
        if (finish(app, ok, resp)) lyn_admin_reply(resp, 200, ok_with("deleted", lyn_bool(old != NULL)));
        goto out;
    }

    const LynVal *body = lyn_obj_get(rc->req, "body"), *role_ids = lyn_obj_get(body, "roleIds"), *members = lyn_obj_get(body, "memberIds");
    char *name = body_text(rc, "name"), *given = body_text(rc, "slug"), *desc = body_text(rc, "description"), slug[128], msg[220];
    LynVal *want = lyn_arr();
    bool set = role_ids && role_ids->type == LYN_ARR;
    if (old && !*given) snprintf(slug, sizeof(slug), "%s", lyn_obj_get_str(old, "slug", ""));
    else slugify(*given ? given : name, slug, sizeof(slug));
    if (id && !old) { not_found(resp, 422, "User group", id); goto done; }
    if (!*name) { lyn_admin_fail(resp, 422, "User group name is required."); goto done; }
    for (size_t i = 0; i < lyn_arr_len(list); i++) {
        if (lyn_arr_get(list, i) == old || lyn_strcasecmp(lyn_obj_get_str(lyn_arr_get(list, i), "slug", ""), slug) != 0) continue;
        snprintf(msg, sizeof(msg), "User group slug '%s' %s", slug, old ? "is already in use." : "already exists.");
        lyn_admin_fail(resp, 422, msg);
        goto done;
    }
    for (size_t i = 0; set && i < lyn_arr_len(role_ids); i++) {
        const LynVal *v = lyn_arr_get(role_ids, i);
        int64_t rid = as_id(v);
        const LynVal *role = rid ? with_id(all, rid) : NULL;
        if (!role) {
            char *said = lyn_to_cstr_alloc(v);
            snprintf(msg, sizeof(msg), "Role #%.60s not found.", said);
            free(said);
            lyn_admin_fail(resp, 422, msg);
            goto done;
        }
        lyn_arr_push(want, lyn_int(rid));
        role_keys(role, keys);
    }
    if (!may_give(app, w, keys, resp)) goto done;

    if (!old) {
        run(db, &ok, "INSERT INTO lyn_rbac_groups (name, slug, description) VALUES (?, ?, ?)", "sss", name, slug, desc);
        id = lyn_db_last_insert_id(db);
    } else run(db, &ok, "UPDATE lyn_rbac_groups SET name = ?, slug = ?, description = ? WHERE id = ?", "sssi", name, slug, desc, id);
    if (set) {
        run(db, &ok, "DELETE FROM lyn_rbac_group_roles WHERE group_id = ?", "i", id);
        for (size_t i = 0; i < lyn_arr_len(want); i++)
            run(db, &ok, "INSERT INTO lyn_rbac_group_roles (group_id, role_name) VALUES (?, ?) ON CONFLICT DO NOTHING", "is", id,
                lyn_obj_get_str(with_id(all, lyn_arr_get(want, i)->u.i), "slug", ""));
    }
    if (members && members->type == LYN_ARR) {
        run(db, &ok, "DELETE FROM lyn_rbac_group_members WHERE group_id = ?", "i", id);
        for (size_t i = 0; i < lyn_arr_len(members); i++) {
            const LynVal *v = lyn_arr_get(members, i);
            char *u = v->type == LYN_STR || v->type == LYN_INT ? lyn_to_cstr_alloc(v) : NULL;
            if (u && *u) run(db, &ok, "INSERT INTO lyn_rbac_group_members (group_id, user_id) VALUES (?, ?) ON CONFLICT DO NOTHING", "is", id, u);
            free(u);
        }
    }
    audit(app, w, &ok, old ? "update_group" : "create_group", slug, name);
    open = false;
    if (finish(app, ok, resp)) {
        LynVal *now = groups(db, all, &read);
        const LynVal *g = with_id(now, id);
        lyn_admin_reply(resp, 200, ok_with("group", g ? lyn_clone(g) : lyn_null()));
        lyn_free(now);
    }
done:
    free(name); free(given); free(desc);
    lyn_free(want);
out:
    if (open) lyn_db_rollback(db); /* refused */
    lyn_free(all);
    lyn_free(list);
    lyn_free(keys);
}

static void api_inspect(LynApp *app, LynReqCtx *rc, LynHttpResponse *resp) {
    if (!lyn_admin_method(rc, resp, "GET")) return;
    const LynVal *q = lyn_obj_get(rc->req, "query");
    char *id = lyn_trim_alloc(lyn_obj_get_str(q, "userId", "")), *check = lyn_trim_alloc(lyn_obj_get_str(q, "check", ""));
    if (!*id) { free(id); free(check); lyn_admin_fail(resp, 400, "Specify userId"); return; }
    LynDb *db = app->perms->db;
    LynVal *want = lyn_str(id), *row = lyn_account_row(app, want, NULL);
    char table[97];
    if (!row && lyn_app_accounts_table(app, table)) {
        char msg[200];
        snprintf(msg, sizeof(msg), "There is no account with the id %.100s", id);
        lyn_free(want); free(id); free(check);
        lyn_admin_fail(resp, 404, msg);
        return;
    }
    LynVal *user = lyn_obj(), *in = lyn_arr(), *his = lyn_arr();
    static const char *const NAME[] = {"name", "full_name", "username", "email", NULL};
    const char *name = "";
    for (int i = 0; NAME[i] && !*name; i++) name = lyn_obj_get_str(row, NAME[i], "");
    lyn_obj_set_str(user, "id", id);
    lyn_obj_set_str(user, "name", name);
    lyn_obj_set_str(user, "email", lyn_obj_get_str(row, "email", ""));
    lyn_obj_set_str(user, "role", lyn_obj_get_str(row, "role", ""));

    bool read = true;
    LynVal *all = roles(db, &read), *list = groups(db, all, &read), *direct = rows(db, "SELECT role_name FROM lyn_user_roles WHERE user_id = ?", "s", id);
    read = read && direct;
    for (size_t i = 0; i < lyn_arr_len(list); i++) {
        const LynVal *g = lyn_arr_get(list, i);
        if (!has_text(lyn_obj_get(g, "memberIds"), id)) continue;
        static const char *const KEEP[] = {"id", "slug", "name", NULL};
        LynVal *o = lyn_obj();
        for (int k = 0; KEEP[k]; k++) lyn_obj_set(o, KEEP[k], lyn_clone(lyn_obj_get(g, KEEP[k])));
        lyn_arr_push(in, o);
    }
    for (size_t i = 0; i < lyn_arr_len(all); i++) {
        const LynVal *r = lyn_arr_get(all, i);
        LynVal *from = lyn_arr();
        for (size_t k = 0; k < lyn_arr_len(direct); k++)
            if (strcmp(lyn_obj_get_str(lyn_arr_get(direct, k), "role_name", ""), lyn_obj_get_str(r, "slug", "")) == 0) lyn_arr_push(from, lyn_str("direct assignment"));
        for (size_t k = 0; k < lyn_arr_len(list); k++) {
            const LynVal *g = lyn_arr_get(list, k), *ids = lyn_obj_get(g, "roleIds");
            if (!has_text(lyn_obj_get(g, "memberIds"), id)) continue;
            for (size_t j = 0; j < lyn_arr_len(ids); j++) {
                if (lyn_arr_get(ids, j)->u.i != lyn_obj_get_int(r, "id", 0)) continue;
                char s[300];
                snprintf(s, sizeof(s), "group: %.280s", lyn_obj_get_str(g, "name", ""));
                lyn_arr_push(from, lyn_str(s));
            }
        }
        if (*lyn_obj_get_str(user, "role", "") && strcmp(lyn_obj_get_str(user, "role", ""), lyn_obj_get_str(r, "slug", "")) == 0) lyn_arr_push(from, lyn_str("role of the account"));
        if (!lyn_arr_len(from)) { lyn_free(from); continue; }
        static const char *const KEEP[] = {"id", "slug", "name", "permissions", NULL};
        LynVal *o = lyn_obj();
        for (int k = 0; KEEP[k]; k++) lyn_obj_set(o, KEEP[k], lyn_clone(lyn_obj_get(r, KEEP[k])));
        lyn_obj_set(o, "sources", from);
        lyn_arr_push(his, o);
    }
    lyn_perms_own_role(user);
    LynVal *out = ok_with("user", user), *eff = lyn_perms_effective_set(app->perms, id);
    lyn_obj_set(out, "roles", his);
    lyn_obj_set(out, "groups", in);
    lyn_obj_set(out, "permissions", eff);
    if (*check) {
        LynVal *c = lyn_obj();
        lyn_obj_set_str(c, "key", check);
        lyn_obj_set_bool(c, "allowed", lyn_perms_can(app->perms, id, check));
        lyn_obj_set(out, "check", c);
    }
    lyn_perms_own_role(NULL);
    if (read) lyn_admin_reply(resp, 200, out);
    else { lyn_free(out); failed(app, "The roles can't be read", resp); }
    lyn_free(all); lyn_free(list); lyn_free(direct); lyn_free(want); lyn_free(row);
    free(id); free(check);
}

void lyn_admin_rbac(LynApp *app, LynReqCtx *rc, const LynAdminWho *w, const char *action, LynHttpResponse *resp) {
    bool db = app->perms && app->perms->db;
    if (strcmp(action, "rbac") == 0) {
        if (!lyn_admin_method(rc, resp, "GET")) return;
        if (db && lyn_db_unreadable(app->perms->db)) { failed(app, "The database can't be read", resp); return; }
        bool read = true;
        LynVal *all = db ? roles(app->perms->db, &read) : lyn_arr(), *g = db ? groups(app->perms->db, all, &read) : lyn_arr();
        if (!read) { lyn_free(all); lyn_free(g); failed(app, "The roles can't be read", resp); return; }
        LynVal *r = lyn_arr(), *out = ok_with("dbAvailable", lyn_bool(db));
        for (size_t i = 0; i < lyn_arr_len(all); i++) lyn_arr_push(r, shown(lyn_arr_get(all, i)));
        lyn_free(all);
        lyn_obj_set(out, "permissions", permissions(app));
        lyn_obj_set(out, "roles", r);
        lyn_obj_set(out, "groups", g);
        lyn_obj_set(out, "users", users(app));
        lyn_admin_reply(resp, 200, out);
        return;
    }
    static const struct { const char *name; int what; } A[] = {{"rbac/permissions", 0}, {"rbac/roles", 1}, {"rbac/groups", 2}, {"rbac/inspect", 3}};
    int what = -1;
    for (int i = 0; i < 4; i++) if (strcmp(A[i].name, action) == 0) what = A[i].what;
    if (what < 0) lyn_admin_fail(resp, 404, "Unknown admin API endpoint");
    else if (!db) lyn_admin_fail(resp, 422, "Access Control needs a database: name one under \"database\" in lyn.json.");
    else if (lyn_db_unreadable(app->perms->db)) failed(app, "The database can't be read", resp);
    else if (what == 0) api_permissions(app, rc, w, resp);
    else if (what == 1) api_roles(app, rc, w, resp);
    else if (what == 2) api_groups(app, rc, w, resp);
    else api_inspect(app, rc, resp);
}
