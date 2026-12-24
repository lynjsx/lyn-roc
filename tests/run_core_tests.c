#define _POSIX_C_SOURCE 200809L
#include "lyn_auth.h"
#include "lyn_batteries.h"
#include "lyn_core.h"
#include "lyn_crypto.h"
#include "lyn_html.h"
#include "lyn_db.h"
#include "lyn_val.h"
#include "lyn_cron.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_pass = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); exit(1); } \
    g_pass++; \
} while (0)

int main(void) {
    printf("=== Lyn Roc: the server's core & Security Unit Tests ===\n");

    /* 1. Crypto: SHA-256, HMAC, PBKDF2, CT-equal */
    char hex[65];
    lyn_sha256_hex((const uint8_t *)"abc", 3, hex);
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0, "SHA-256 vector");
    CHECK(lyn_ct_equal("secret", 6, "secret", 6) && !lyn_ct_equal("secret", 6, "secreX", 6), "constant-time equal");

    char *ph = lyn_password_hash_iters("hunter2", 10000);
    CHECK(ph && lyn_password_verify("hunter2", ph), "PBKDF2 password verify");
    CHECK(!lyn_password_verify("wrong", ph), "PBKDF2 wrong password rejected");
    free(ph);

    /* 2. HTML escaping, URL safety, CRLF, Redirect, Dotfile */
    char *esc = lyn_html_escape("<script>alert(\"x\")</script>");
    CHECK(strstr(esc, "&lt;script&gt;") && strstr(esc, "&quot;"), "HTML escape");
    free(esc);
    CHECK(!lyn_url_is_safe("javascript:alert(1)"), "Block javascript: URL");
    CHECK(!lyn_url_is_safe("  \tJavaScript:alert(1)"), "Block obfuscated javascript: URL");
    CHECK(!lyn_url_is_safe("data:text/html,<script>1</script>"), "Block data:text/html");
    CHECK(lyn_url_is_safe("https://lynjsx.com") && lyn_url_is_safe("/products/tea"), "Allow safe URLs");
    CHECK(!lyn_redirect_is_safe("//evil.example", 14, 0), "Block protocol-relative open redirect");
    CHECK(!lyn_redirect_is_safe("/\t/evil.example", 15, 0), "Block tab-obfuscated open redirect");
    CHECK(lyn_redirect_is_safe("/dashboard", 10, 0), "Allow local redirect");
    CHECK(lyn_path_has_dotfile("/.env", 5) && !lyn_path_has_dotfile("/.well-known/acme", 17), "Dotfile check");
    CHECK(lyn_has_crlf("ok\r\nX-Injected: 1", 17), "CRLF detection");

    /* 3. Sessions, CSRF, Tokens + Revocation */
    LynSession sess;
    lyn_session_init(&sess, "lyn_session", "0123456789abcdef0123456789abcdef", false);
    lyn_session_set(&sess, "who", lyn_str("Ann"));
    char *line = lyn_session_cookie_header(&sess);
    CHECK(line && strstr(line, "HttpOnly") && strstr(line, "SameSite=Lax") && !strstr(line, "Ann"), "the cookie of a session is only its number");
    free(line);
    lyn_session_free(&sess);

    LynVal *claims = lyn_obj(); lyn_obj_set_str(claims, "sub", "u42");
    char *tok = lyn_token_sign("0123456789abcdef0123456789abcdef", "access", "api", claims, 60);
    lyn_free(claims);
    char eb[128] = "";
    LynVal *ver = lyn_token_verify("0123456789abcdef0123456789abcdef", tok, "access", "api", eb, sizeof(eb));
    CHECK(ver && strcmp(lyn_obj_get_str(ver, "sub", ""), "u42") == 0, "Signed token verify");
    lyn_free(ver);
    LynVal *bad_aud = lyn_token_verify("0123456789abcdef0123456789abcdef", tok, "access", "other", eb, sizeof(eb));
    CHECK(bad_aud == NULL, "Token wrong audience rejected");
    free(tok);

    /* 4. SQLite DB + Secret scrubbing + Granular RBAC */
    LynDb *db = lyn_db_open(":memory:");
    CHECK(db != NULL, "SQLite in-memory open");
    CHECK(lyn_db_exec_script(db, "CREATE TABLE items (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT, secret_token TEXT);"), "Create table");
    LynPermissions *perms = lyn_perms_create(db);
    CHECK(lyn_perms_ensure_schema(perms), "RBAC 7-table schema");
    lyn_perms_define_role(perms, "editor", "Content editor");
    lyn_perms_grant_role(perms, "editor", "posts.*");
    lyn_perms_deny_role(perms, "editor", "posts.delete");
    lyn_perms_assign_user_role(perms, "10", "editor");
    CHECK(lyn_perms_can(perms, "10", "posts.edit"), "RBAC wildcard grant");
    CHECK(!lyn_perms_can(perms, "10", "posts.delete"), "RBAC explicit deny overrides wildcard");
    CHECK(lyn_perms_can(perms, "10", "admin.all|posts.edit"), "RBAC OR expression");
    lyn_perms_free(perms);

    /* 5. Batteries: CSV formula injection, Queue leases, Live deny-by-default, Cron */
    LynVal *rows = lyn_arr();
    LynVal *r0 = lyn_obj(); lyn_obj_set_str(r0, "title", "=CMD|'/C calc'!A0"); lyn_obj_set_int(r0, "amt", 42);
    lyn_arr_push(rows, r0);
    char *csv = lyn_csv_from_rows(rows);
    CHECK(strstr(csv, "'=CMD") != NULL, "CSV formula injection neutralized");
    free(csv); lyn_free(rows);

    LynLive live; lyn_live_init(&live);
    CHECK(!lyn_live_authorize(&live, "secret_chan", "1", "user"), "Live deny-by-default");
    lyn_live_allow_channel(&live, "board", "public");
    CHECK(lyn_live_authorize(&live, "board", NULL, NULL), "Live explicit public allow");

    LynQueue q; lyn_queue_init(&q, db, &live);
    int64_t jid = lyn_queue_push(&q, "export", NULL, 5, 0, "uniq-1", "u1", 3);
    int64_t jid2 = lyn_queue_push(&q, "export", NULL, 5, 0, "uniq-1", "u1", 3);
    CHECK(jid > 0 && jid == jid2, "Queue unique_key deduplication");
    LynVal *job = lyn_queue_pop(&q, 60);
    CHECK(job && lyn_obj_get_int(job, "id", 0) == jid, "Queue pop with lease");
    CHECK(lyn_queue_progress(&q, jid, lyn_obj_get_str(job, "lease", ""), 50, "Halfway"), "Queue progress");
    CHECK(!lyn_queue_progress(&q, jid, "wrong-lease", 90, "Fake"), "Queue wrong lease rejected");
    CHECK(lyn_queue_complete(&q, jid, lyn_obj_get_str(job, "lease", ""), NULL), "Queue complete");
    lyn_free(job);
    lyn_queue_free(&q);
    lyn_live_free(&live);

    /* A commit that fails leaves no transaction open behind it */
    {
        LynDb *fk = lyn_db_open(":memory:");
        lyn_db_exec_script(fk, "PRAGMA foreign_keys = ON; CREATE TABLE a (id INTEGER PRIMARY KEY);"
                               "CREATE TABLE b (a_id INTEGER REFERENCES a(id) DEFERRABLE INITIALLY DEFERRED);");
        bool went = lyn_db_begin(fk) && lyn_db_exec(fk, "INSERT INTO b VALUES (9)", NULL) >= 0;
        CHECK(went && !lyn_db_commit(fk) && !lyn_db_end_request(fk), "A failed commit rolls back");
        LynVal *left = lyn_db_query(fk, "SELECT * FROM b", NULL);
        CHECK(lyn_arr_len(left) == 0 && lyn_db_begin(fk) && lyn_db_commit(fk), "and the next transaction works");
        lyn_free(left);
        lyn_db_close(fk);
    }

    /* 7. Objects with many keys: the same as with few, and in no time */
    LynVal *big = lyn_obj();
    char key[32];
    bool all = true;
    for (int i = 0; i < 200000; i++) { snprintf(key, sizeof key, "k%d", i); lyn_obj_set_int(big, key, i); }
    for (int i = 0; i < 200000; i += 7) { snprintf(key, sizeof key, "k%d", i); all = all && lyn_obj_get_int(big, key, -1) == i; }
    CHECK(all && big->u.o.len == 200000 && !lyn_obj_has(big, "k200000"), "200,000 keys are found");
    lyn_free(big);
    LynVal *few = lyn_obj();
    for (int i = 0; i < 40; i++) { snprintf(key, sizeof key, "k%d", i); lyn_obj_set_int(few, key, i); }
    all = lyn_obj_del(few, "k3") && !lyn_obj_del(few, "k3") && !lyn_obj_has(few, "k3");
    lyn_obj_set_int(few, "k20", 2000); lyn_obj_set_int(few, "k3", 3000);
    all = all && few->u.o.len == 40 && lyn_obj_get_int(few, "k20", 0) == 2000 && lyn_obj_get_int(few, "k3", 0) == 3000 &&
          strcmp(few->u.o.entries[39].key, "k3") == 0 && lyn_obj_get_int(few, "k39", 0) == 39;
    CHECK(all, "Keys keep their order and place when one is taken out");
    lyn_free(few);

    LynVal *num = lyn_double(1e300);
    all = lyn_to_int(num) == INT64_MAX; lyn_free(num);
    num = lyn_double(-1e300); all = all && lyn_to_int(num) == INT64_MIN; lyn_free(num);
    num = lyn_double(NAN); all = all && lyn_to_int(num) == 0; lyn_free(num);
    CHECK(all, "A number no int64_t holds");

    lyn_db_close(db);
    printf("PASS: %d/%d core & security checks passed!\n", g_pass, g_pass);
    return 0;
}
