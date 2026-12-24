/* Who counts as the developer at this computer (lyn_http_is_this_computer). A tunnel (ngrok, cloudflared) or a proxy connects
 * from 127.0.0.1 for visitors anywhere. tests/test_visitor.mjs asks the same of a real server. */
#define _POSIX_C_SOURCE 200809L
#include "lyn_core.h"
#include "lyn_http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
#define CHECK(cond, ...) do { \
    if (!(cond)) { fprintf(stderr, "FAIL [%s:%d]: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); exit(1); } \
    g_pass++; \
} while (0)

typedef struct { const char *what, *h[6]; } Case; /* name, value, name, value ... besides Host: localhost */

static const Case TUNNELS[] = {
    {"X-Forwarded-For", {"X-Forwarded-For", "203.0.113.9"}},
    {"a visitor who says 127.0.0.1", {"X-Forwarded-For", "127.0.0.1, 203.0.113.9"}},
    {"a tunnel in front of a local proxy", {"X-Forwarded-For", "203.0.113.9:4000, 127.0.0.1"}},
    {"IPv6", {"X-Forwarded-For", "2001:db8::7"}},
    {"X-Real-IP", {"X-Real-IP", "203.0.113.9"}},
    {"CF-Connecting-IP", {"CF-Connecting-IP", "203.0.113.9"}},
    {"CF-Connecting-IPv6 is no address header, but Via is there", {"CF-Connecting-IPv6", "2001:db8::7", "Via", "1.1 edge"}},
    {"True-Client-IP", {"True-Client-IP", "203.0.113.9"}},
    {"X-Client-IP", {"X-Client-IP", "203.0.113.9"}},
    {"X-Cluster-Client-IP", {"X-Cluster-Client-IP", "203.0.113.9"}},
    {"Fly-Client-IP", {"Fly-Client-IP", "203.0.113.9"}},
    {"X-Original-Forwarded-For", {"X-Forwarded-For", "127.0.0.1", "X-Original-Forwarded-For", "203.0.113.9"}},
    {"glued to a line before it", {"X-AX-Forwarded-For", "203.0.113.9"}},
    {"with '_'", {"X_Forwarded_For", "203.0.113.9"}},
    {"with '.', behind a local address", {"X-Forwarded-For", "127.0.0.1", "x_forwarded.FOR", "203.0.113.9"}},
    {"Forwarded", {"Forwarded", "for=127.0.0.1, for=\"[2001:db8::7]:4711\";proto=https"}},
    {"X-Forwarded", {"X-Forwarded", "for=203.0.113.9"}},
    {"Forwarded, for= not in front", {"Forwarded", "proto=https; For = 203.0.113.9"}},
    {"Forwarded after a quote that was left open", {"Forwarded", "for=\"127.0.0.1:, for=\"203.0.113.9:4711\";host=\"localhost:8080\""}},
    {"the same with a bracket", {"Forwarded", "for=\"[::1], for=\"[2001:db8::7]:4711\""}},
    {"a quote left open in another part", {"Forwarded", "for=127.0.0.1;by=\", for=203.0.113.9"}},
    {"Forwarded, text after the address", {"Forwarded", "for=127.0.0.1 203.0.113.9"}},
    {"Forwarded, text after the quotes", {"Forwarded", "for=\"127.0.0.1\"x"}},
    {"Forwarded, a second for= without a comma", {"Forwarded", "for=127.0.0.1 for=203.0.113.9"}},
    {"more than an address", {"X-Forwarded-For", "127.0.0.1:80 203.0.113.9"}},
    {"a port that isn't one", {"X-Forwarded-For", "127.0.0.1:x"}},
    {"a port that is missing", {"X-Forwarded-For", "127.0.0.1:"}},
    {"half a bracket", {"X-Forwarded-For", "[::1"}},
    {"text after a bracket", {"X-Forwarded-For", "[::1]x"}},
    {"an IPv4 address in brackets", {"X-Forwarded-For", "[127.0.0.1]"}},
    {"a quote alone in front", {"X-Forwarded-For", "\"127.0.0.1"}},
    {"a name that begins like an address", {"X-Forwarded-For", "127.evil.example"}},
    {"a short way to write 127.0.0.1", {"X-Forwarded-For", "127.1"}},
    {"only a port", {"X-Forwarded-For", ":80"}},
    {"an address it hides", {"X-Forwarded-For", "unknown"}},
    {"an address of the network", {"X-Forwarded-For", "192.168.1.20"}},
    {"only the name", {"X-Forwarded-Host", "abc.example-tunnel.dev"}},
    {"a name behind a local address", {"X-Forwarded-For", "127.0.0.1", "X-Forwarded-Host", "localhost, abc.example-tunnel.dev"}},
    {"Forwarded, for= after a space", {"Forwarded", "proto=https for=203.0.113.9"}},
    {"Forwarded, this computer after a space", {"Forwarded", "proto=https for=127.0.0.1"}},
    {"Forwarded, for= without an address", {"Forwarded", "for="}},
    {"Forwarded, for= with an empty text", {"Forwarded", "for=\"\""}},
    {"Forwarded, no pairs", {"Forwarded", "127.0.0.1"}},
    {"Forwarded, no name", {"Forwarded", "for=127.0.0.1;=x"}},
    {"Forwarded, a quote that isn't closed", {"Forwarded", "for=\"127.0.0.1"}},
    {"Forwarded, a quote that ends in a backslash", {"Forwarded", "for=127.0.0.1;ext=\"a\\"}},
    {"Forwarded, a quote inside of a value", {"Forwarded", "for=127.0.0.1;ext=a\"b"}},
    {"an open quote around the proxy's own", {"Forwarded", "for=127.0.0.1;ext=\"a, for=203.0.113.9"}},
    {"only the name, in Forwarded", {"Forwarded", "for=127.0.0.1;Host=\"abc.example-tunnel.dev:443\""}},
    {"a proxy that doesn't say for whom, Via", {"Via", "1.1 edge"}},
    {"the same, X-Forwarded-Proto", {"X-Forwarded-Proto", "https"}},
    {"the same, X_Forwarded_Port", {"X_Forwarded_Port", "443"}},
    {"the same, X-Forwarded-Host", {"X-Forwarded-Host", "localhost"}},
    {"the same, Forwarded", {"Forwarded", "proto=https;host=localhost;fort=127.0.0.1;for"}},
    {"the same, an empty address", {"X-Forwarded-Proto", "https", "X-Forwarded-For", ", \" \""}},
};

static const Case AT_HOME[] = {
    {"nothing of a proxy", {NULL}},
    {"headers that have nothing to do with it", {"X-Forward", "203.0.113.9", "User-Agent", "Forwarded for=203.0.113.9", "Client-IPs", "203.0.113.9"}},
    {"a proxy of the developer's", {"X-Forwarded-For", "127.0.0.1", "X-Forwarded-Host", "localhost:8080", "X-Forwarded-Proto", "http"}},
    {"its host is another name of this computer", {"X-Forwarded-For", "127.0.0.1", "X-Forwarded-Host", "shop.localhost, [::1]:80"}},
    {"Forwarded and X-Real-IP", {"Forwarded", "For = \"[::1]:4711\";proto=http", "X-Real-IP", "::1"}},
    {"two local proxies", {"X-Forwarded-For", "::1, 127.0.0.1:9000", "Via", "1.1 local"}},
    {"other ways to write it", {"X-Forwarded-For", " \"127.8.9.10\" ,::ffff:127.0.0.1,\t::FFFF:7f00:1, LOCALHOST"}},
    {"a list with an end missing", {"X-Forwarded-For", "127.0.0.1, "}},
    {"parts that say nothing", {"X-Forwarded-For", ", 127.0.0.1, \"\" ,::1", "Forwarded", " , for=127.0.0.1;;"}},
    {"Forwarded in every way it may be written", {"Forwarded", "ext=\"a\\\"b, for=203.0.113.9\";FOR = \"127.0.0.\\1\" , ,for=[::1]:80;by=203.0.113.9;"}},
    {"Forwarded with a name of this computer", {"Forwarded", "for=\"[::1]:4711\";proto=http;host=\"localhost:8080\""}},
    {"empty headers", {"X-Forwarded-For", "", "Via", "  "}},
};

static LynVal *req_from(const char *peer, const char *host) {
    LynVal *r = lyn_obj(), *h = lyn_obj();
    if (peer) lyn_obj_set_str(r, "peer", peer);
    lyn_obj_set_str(r, "ip", "127.0.0.1"); /* what a header may have said: doesn't count */
    if (host) lyn_obj_set_str(h, "Host", host);
    lyn_obj_set(r, "headers", h);
    return r;
}
static bool local(LynVal *req, const char **why) {
    bool ok = lyn_http_is_this_computer(req, why);
    lyn_free(req);
    return ok;
}
static LynVal *with(const Case *c, const char *peer) {
    LynVal *r = req_from(peer, "localhost:8080");
    for (int i = 0; i < 6 && c->h[i]; i += 2) lyn_obj_set_str(lyn_obj_get(r, "headers"), c->h[i], c->h[i + 1]);
    return r;
}
/* One header with any bytes in it, in memory of exactly its size: reading past the end is an error for AddressSanitizer */
static bool local_with(const char *name, const char *bytes, size_t n) {
    LynVal *r = req_from("127.0.0.1", "localhost");
    lyn_obj_set(lyn_obj_get(r, "headers"), name, lyn_strn(bytes, n));
    return local(r, NULL);
}

int main(void) {
    printf("=== Who is at this computer ===\n");
    const char *why = "";

    /* The address that connected */
    static const char *const HERE[] = {"127.0.0.1", "127.8.9.10", "::1", "0:0:0:0:0:0:0:1", "0000:0000:0000:0000:0000:0000:0000:0001", "::ffff:127.0.0.1", NULL};
    static const char *const AWAY[] = {"", "unknown", "128.0.0.1", "10.0.0.1", "192.168.1.20", "0.0.0.0", "::", "::2", "::ffff:10.0.0.1", "::ffff:128.0.0.1", "::ffff:255.255.255.255", "::ffff:192.168.1.9", "::127.0.0.1", "1::1", "2001:db8::1",
        "127.0.0.1.evil.test", "127.evil.example", "127.1", "127.", "127", "127.0.0.256", "0177.0.0.1", "127.0.0.01", "::ffff:127.0.0.01", "0x7f.0.0.1", "2130706433", "127.0.0.0/8",
        "::1%lo0", "127.0.0.1\n", "[::1]", "127.0.0.1:80", NULL};
    for (int i = 0; HERE[i]; i++) CHECK(local(req_from(HERE[i], "localhost"), NULL), "%s is this computer", HERE[i]);
    for (int i = 0; AWAY[i]; i++) CHECK(!local(req_from(AWAY[i], "localhost"), NULL), "'%s' isn't", AWAY[i]);
    CHECK(!local(req_from(NULL, "localhost"), &why) && strstr(why, "this computer"), "without an address nobody knows who it is");
    CHECK(!lyn_http_is_this_computer(NULL, NULL), "no request");

    /* The name it was asked for */
    static const char *const NAMES[] = {"localhost", "LOCALHOST:8080", "a.localhost", "my_shop-2.LocalHost:80", "127.0.0.1", "127.0.0.1:80", "127.9.9.9", "[::1]", "[::1]:80", NULL};
    static const char *const OTHERS[] = {"", ":80", ".localhost", "[]", "[]:80", "[::1", "[::1]x", "[::1]:", "evil.test", "localhost.evil.test", "127.evil.example", "127.0.0.1.evil.example", "evillocalhost",
        "localhost@evil.test", "evil.test/.localhost", "evil.test#.localhost", "192.168.1.5", "0.0.0.0", "[2001:db8::1]", "localhost:x", "localhost:", "localhost:80:80", "127.1", "a b.localhost", "\xff\xfe",
        "localhost\xff", "\xe2\x80\xaelocalhost", "\xff.localhost", "<script>", NULL};
    for (int i = 0; NAMES[i]; i++) CHECK(local(req_from("127.0.0.1", NAMES[i]), NULL), "%s names this computer", NAMES[i]);
    for (int i = 0; OTHERS[i]; i++) CHECK(!local(req_from("127.0.0.1", OTHERS[i]), NULL), "'%s' doesn't", OTHERS[i]);
    LynVal *nul = req_from("127.0.0.1", NULL);
    lyn_obj_set(lyn_obj_get(nul, "headers"), "Host", lyn_strn("localhost\0.evil.test", 20));
    CHECK(!local(nul, NULL), "a name with NUL in it doesn't");
    CHECK(!local(req_from("127.0.0.1", NULL), &why) && strcmp(why, "only as localhost") == 0, "no Host");

    /* The headers of tunnels and proxies */
    for (size_t i = 0; i < sizeof(TUNNELS) / sizeof(*TUNNELS); i++)
        CHECK(!local(with(&TUNNELS[i], "127.0.0.1"), &why) && strstr(why, "proxy"), "%s", TUNNELS[i].what);
    for (size_t i = 0; i < sizeof(AT_HOME) / sizeof(*AT_HOME); i++) {
        CHECK(local(with(&AT_HOME[i], "127.0.0.1"), &why), "%s: %s", AT_HOME[i].what, why);
        /* they never make somebody who connects from elsewhere local */
        CHECK(!local(with(&AT_HOME[i], "192.168.1.20"), NULL) && !local(with(&AT_HOME[i], ""), NULL), "%s, from the network", AT_HOME[i].what);
    }
    CHECK(!local(with(&(Case){"", {"Accept", "*/*", "CF-Connecting-IP", "203.0.113.9"}}, "::1"), &why) && strstr(why, "(CF-Connecting-IP)"), "a refusal names the header: %s", why);
    CHECK(!local(with(&(Case){"", {"Via", "1.1 edge"}}, "::1"), &why) && strstr(why, "it sent Via"), "also of a proxy that doesn't say for whom: %s", why);

    /* Any bytes: NUL, no UTF-8, nothing, very long */
    static const char *const LISTS[] = {"X-Forwarded-For", "x_real_ip", "Forwarded", "X-Forwarded-Host", "Fly-Client-IP", NULL};
    char *big = malloc(300001);
    for (int k = 0; LISTS[k]; k++) {
        const char *f = strcmp(LISTS[k], "Forwarded") == 0 ? "for=" : "";
        char s[64];
        static const struct { const char *p; size_t n; } BYTES[] = {{"127.0.0.1\0", 10}, {"127.0.0.1\0, 203.0.113.9", 23}, {"\0", 1}, {"\0""127.0.0.1", 10}, {"localhost\0", 10}, {"\xff\xfe", 2}, {"127.0.0.1\xff", 10}, {"\xe2\x98", 2}};
        for (size_t i = 0; i < sizeof(BYTES) / sizeof(*BYTES); i++) {
            size_t fl = strlen(f);
            memcpy(s, f, fl); memcpy(s + fl, BYTES[i].p, BYTES[i].n);
            CHECK(!local_with(LISTS[k], s, fl + BYTES[i].n), "%s, bytes %zu", LISTS[k], i);
        }
        CHECK(local_with(LISTS[k], "", 0), "an empty %s says nothing", LISTS[k]);
        memset(big, '9', 300000);
        memcpy(big, f, strlen(f));
        CHECK(!local_with(LISTS[k], big, 300000), "a very long %s", LISTS[k]);
        memset(big, ',', 300000);
        CHECK(!local_with(LISTS[k], big, 300000), "%s of nothing but commas: who sent it doesn't say for whom", LISTS[k]);
        size_t n = 0;
        while (n < 299000) n += (size_t)sprintf(big + n, "%s127.0.0.1, ", f);
        if (strcmp(LISTS[k], "X-Forwarded-Host") != 0) CHECK(local_with(LISTS[k], big, n), "a long %s of this computer", LISTS[k]);
        n += (size_t)sprintf(big + n, "%s203.0.113.9", f);
        CHECK(!local_with(LISTS[k], big, n), "and somebody else at its end");
    }
    /* Whatever a visitor sends, what the tunnel adds to it counts */
    srand(7);
    static const char *const BITS[] = {"for=", "\"", "[", "]", ",", ";", " ", "\t", ":", "127.0.0.1", "::1", "localhost", "=", "host=", "80", "\xff", "\\", "x", "\\\"", "by=", "\0"};
    for (int i = 0; i < 20000; i++) {
        size_t n = 0;
        for (int k = rand() % 12; k > 0; k--) { const char *b = BITS[(size_t)rand() % (sizeof(BITS) / sizeof(*BITS))]; size_t m = *b ? strlen(b) : 1; memcpy(big + n, b, m); n += m; }
        const char *name = LISTS[i % 5];
        local_with(name, big, n); /* (any answer, no error) */
        n += (size_t)sprintf(big + n, strcmp(name, "Forwarded") == 0 ? "%sfor=\"203.0.113.9:4711\"" : "%s203.0.113.9", n ? ", " : "");
        if (local_with(name, big, n)) CHECK(false, "%s: %.*s", name, (int)n, big);
    }
    g_pass++;
    free(big);

    /* Addresses that a redirect may go to: only of this site */
    static const char *const REFUSED[] = {"//evil.example", "/\\evil.example", "\\\\evil.example", "/\t/evil.example", "/\n/evil.example", "/\r/evil.example", "/\r\n/evil.example", "\t//evil.example",
        " //evil.example", "/\t\\evil.example", "/a\r\nSet-Cookie: x=1", "/\x7f/evil.example", "https://evil.example", "https:evil.example", "evil.example", "javascript:alert(1)", "http:/evil.example", "https:/\\evil.example", "http:evil.example", "", NULL};
    CHECK(!lyn_redirect_is_safe("http:/evil.example", 18, 1) && lyn_redirect_is_safe("https://evil.example", 20, 1), "and with other sites allowed, only whole addresses");
    for (int i = 0; REFUSED[i]; i++) CHECK(!lyn_redirect_is_safe(REFUSED[i], strlen(REFUSED[i]), 0), "no redirect to %s", REFUSED[i]);
    CHECK(!lyn_redirect_is_safe("/\0/evil.example", 15, 0) && lyn_redirect_is_safe("/", 1, 0) && lyn_redirect_is_safe("/a?next=//b", 11, 0), "redirects");

    printf("Visitor tests passed: %d\n", g_pass);
    return 0;
}
