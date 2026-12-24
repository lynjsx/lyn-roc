#define _POSIX_C_SOURCE 200809L
#include "lyn_crypto.h"
#include "lyn_val.h"

#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/random.h>

/* =========================================================================
 * SHA-256 (FIPS 180-4)
 * ========================================================================= */

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[64];
    size_t   buflen;
} Sha256Ctx;

static const uint32_t K256[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static inline uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

static void sha256_transform(Sha256Ctx *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i*4] << 24) | ((uint32_t)block[i*4+1] << 16) |
               ((uint32_t)block[i*4+2] << 8) | ((uint32_t)block[i*4+3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i-15], 7) ^ rotr32(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = rotr32(w[i-2], 17) ^ rotr32(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=ctx->state[0], b=ctx->state[1], c=ctx->state[2], d=ctx->state[3];
    uint32_t e=ctx->state[4], f=ctx->state[5], g=ctx->state[6], h=ctx->state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(Sha256Ctx *ctx) {
    ctx->state[0]=0x6a09e667u; ctx->state[1]=0xbb67ae85u; ctx->state[2]=0x3c6ef372u; ctx->state[3]=0xa54ff53au;
    ctx->state[4]=0x510e527fu; ctx->state[5]=0x9b05688cu; ctx->state[6]=0x1f83d9abu; ctx->state[7]=0x5be0cd19u;
    ctx->bitlen = 0;
    ctx->buflen = 0;
}

static void sha256_update(Sha256Ctx *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        ctx->buf[ctx->buflen++] = data[i];
        if (ctx->buflen == 64) {
            sha256_transform(ctx, ctx->buf);
            ctx->bitlen += 512;
            ctx->buflen = 0;
        }
    }
}

static void sha256_final(Sha256Ctx *ctx, uint8_t out[32]) {
    uint64_t total_bits = ctx->bitlen + ctx->buflen * 8;
    ctx->buf[ctx->buflen++] = 0x80;
    if (ctx->buflen > 56) {
        while (ctx->buflen < 64) ctx->buf[ctx->buflen++] = 0;
        sha256_transform(ctx, ctx->buf);
        ctx->buflen = 0;
    }
    while (ctx->buflen < 56) ctx->buf[ctx->buflen++] = 0;
    for (int i = 7; i >= 0; i--) ctx->buf[ctx->buflen++] = (uint8_t)(total_bits >> (i * 8));
    sha256_transform(ctx, ctx->buf);
    for (int i = 0; i < 8; i++) {
        out[i*4]   = (uint8_t)(ctx->state[i] >> 24);
        out[i*4+1] = (uint8_t)(ctx->state[i] >> 16);
        out[i*4+2] = (uint8_t)(ctx->state[i] >> 8);
        out[i*4+3] = (uint8_t)(ctx->state[i]);
    }
}

void lyn_sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    Sha256Ctx ctx;
    sha256_init(&ctx);
    if (data && len) sha256_update(&ctx, data, len);
    sha256_final(&ctx, out);
}

void lyn_sha256_hex(const uint8_t *data, size_t len, char out[65]) {
    static const char hx[] = "0123456789abcdef";
    uint8_t d[32];
    lyn_sha256(data, len, d);
    for (int i = 0; i < 32; i++) {
        out[i*2]   = hx[d[i] >> 4];
        out[i*2+1] = hx[d[i] & 0xF];
    }
    out[64] = '\0';
}

/* =========================================================================
 * HMAC-SHA256 & PBKDF2-HMAC-SHA256 (H-15)
 * ========================================================================= */

void lyn_hmac_sha256(const uint8_t *key, size_t key_len,
                     const uint8_t *data, size_t data_len,
                     uint8_t out[32]) {
    uint8_t kblock[64];
    memset(kblock, 0, sizeof(kblock));
    if (key_len > 64) {
        lyn_sha256(key, key_len, kblock);
    } else if (key && key_len) {
        memcpy(kblock, key, key_len);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = kblock[i] ^ 0x36;
        opad[i] = kblock[i] ^ 0x5c;
    }
    Sha256Ctx inner;
    sha256_init(&inner);
    sha256_update(&inner, ipad, 64);
    if (data && data_len) sha256_update(&inner, data, data_len);
    uint8_t ih[32];
    sha256_final(&inner, ih);

    Sha256Ctx outer;
    sha256_init(&outer);
    sha256_update(&outer, opad, 64);
    sha256_update(&outer, ih, 32);
    sha256_final(&outer, out);
}

void lyn_hmac_sha256_hex(const uint8_t *key, size_t key_len,
                         const uint8_t *data, size_t data_len,
                         char out[65]) {
    static const char hx[] = "0123456789abcdef";
    uint8_t d[32];
    lyn_hmac_sha256(key, key_len, data, data_len, d);
    for (int i = 0; i < 32; i++) {
        out[i*2]   = hx[d[i] >> 4];
        out[i*2+1] = hx[d[i] & 0xF];
    }
    out[64] = '\0';
}

void lyn_pbkdf2_sha256(const uint8_t *password, size_t pass_len,
                       const uint8_t *salt, size_t salt_len,
                       uint32_t iterations, uint8_t *dk, size_t dk_len) {
    /* Precompute inner/outer HMAC contexts once for massive speedup at 600,000 iters */
    uint8_t kblock[64];
    memset(kblock, 0, sizeof(kblock));
    if (pass_len > 64) lyn_sha256(password, pass_len, kblock);
    else if (password && pass_len) memcpy(kblock, password, pass_len);
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) { ipad[i] = kblock[i] ^ 0x36; opad[i] = kblock[i] ^ 0x5c; }
    Sha256Ctx ictx_base, octx_base;
    sha256_init(&ictx_base); sha256_update(&ictx_base, ipad, 64);
    sha256_init(&octx_base); sha256_update(&octx_base, opad, 64);

    uint32_t blocks = (uint32_t)((dk_len + 31) / 32);
    for (uint32_t b = 1; b <= blocks; b++) {
        uint8_t be[4] = { (uint8_t)(b >> 24), (uint8_t)(b >> 16), (uint8_t)(b >> 8), (uint8_t)b };
        Sha256Ctx ic = ictx_base, oc = octx_base;
        if (salt && salt_len) sha256_update(&ic, salt, salt_len);
        sha256_update(&ic, be, 4);
        uint8_t u[32], t[32];
        sha256_final(&ic, u);
        sha256_update(&oc, u, 32);
        sha256_final(&oc, u);
        memcpy(t, u, 32);

        for (uint32_t it = 1; it < iterations; it++) {
            ic = ictx_base;
            sha256_update(&ic, u, 32);
            sha256_final(&ic, u);
            oc = octx_base;
            sha256_update(&oc, u, 32);
            sha256_final(&oc, u);
            for (int k = 0; k < 32; k++) t[k] ^= u[k];
        }
        size_t off = (size_t)(b - 1) * 32;
        size_t cp = dk_len - off < 32 ? dk_len - off : 32;
        memcpy(dk + off, t, cp);
    }
}

/* =========================================================================
 * CSPRNG, Constant-Time Equal, Encoding
 * ========================================================================= */

void lyn_random_bytes(uint8_t *buf, size_t len) {
    if (!buf || len == 0) return;
    for (size_t at = 0;; at += 256) { /* getentropy gives 256 bytes at most, and opens no file */
        if (at >= len) return;
        if (getentropy(buf + at, len - at < 256 ? len - at : 256) != 0) break;
    }
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    size_t got = 0;
    while (fd >= 0 && got < len) {
        ssize_t r = read(fd, buf + got, len - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    if (fd >= 0) close(fd);
    if (got < len) {
        /* Keys, session ids and salts come from here: better no answer than a guessable one */
        fprintf(stderr, "[lyn] no random numbers from the system\n");
        abort();
    }
}

char *lyn_hex_encode(const uint8_t *in, size_t len) {
    static const char hx[] = "0123456789abcdef";
    char *out = (char *)malloc(len * 2 + 1);
    for (size_t i = 0; i < len; i++) {
        out[i*2]   = hx[in[i] >> 4];
        out[i*2+1] = hx[in[i] & 0xF];
    }
    out[len * 2] = '\0';
    return out;
}

char *lyn_random_hex(size_t nbytes) {
    uint8_t *b = (uint8_t *)malloc(nbytes ? nbytes : 1);
    lyn_random_bytes(b, nbytes);
    char *s = lyn_hex_encode(b, nbytes);
    free(b);
    return s;
}

char *lyn_b64_encode(const uint8_t *in, size_t len, bool url_safe) {
    const char *tbl = url_safe
        ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
        : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t cap = ((len + 2) / 3) * 4 + 1;
    char *out = (char *)malloc(cap);
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < len) v |= (uint32_t)in[i+1] << 8;
        if (i + 2 < len) v |= (uint32_t)in[i+2];
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        if (i + 1 < len) out[o++] = tbl[(v >> 6) & 63];
        else if (!url_safe) out[o++] = '=';
        if (i + 2 < len) out[o++] = tbl[v & 63];
        else if (!url_safe) out[o++] = '=';
    }
    out[o] = '\0';
    return out;
}

static int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

uint8_t *lyn_b64_decode(const char *in, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!in) return NULL;
    size_t len = strlen(in);
    uint8_t *out = (uint8_t *)malloc((len * 3) / 4 + 4);
    size_t o = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < len; i++) {
        if (in[i] == '=' || in[i] == ' ' || in[i] == '\n' || in[i] == '\r') continue;
        int v = b64_val(in[i]);
        if (v < 0) { free(out); return NULL; }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[o++] = (uint8_t)((acc >> bits) & 0xFF);
        }
    }
    out[o] = 0;
    if (out_len) *out_len = o;
    return out;
}

bool lyn_ct_equal(const void *a, size_t alen, const void *b, size_t blen) {
    if (!a || !b) return false;
    const volatile uint8_t *pa = (const volatile uint8_t *)a;
    const volatile uint8_t *pb = (const volatile uint8_t *)b;
    size_t maxlen = alen > blen ? alen : blen;
    uint8_t diff = (uint8_t)(alen != blen);
    for (size_t i = 0; i < maxlen; i++) {
        uint8_t xa = i < alen ? pa[i] : 0;
        uint8_t xb = i < blen ? pb[i] : 0;
        diff |= (uint8_t)(xa ^ xb);
    }
    return diff == 0;
}

/* =========================================================================
 * Passwords (PBKDF2-SHA256 600,000 iters, H-15 / H-16)
 * ========================================================================= */

char *lyn_password_hash_iters(const char *password, uint32_t iters) {
    if (!password) password = "";
    if (iters < 1000) iters = LYN_PBKDF2_DEFAULT_ITERS;
    uint8_t salt[16], dk[32];
    lyn_random_bytes(salt, sizeof(salt));
    lyn_pbkdf2_sha256((const uint8_t *)password, strlen(password), salt, sizeof(salt), iters, dk, sizeof(dk));
    char *s_b64 = lyn_b64_encode(salt, sizeof(salt), true);
    char *d_b64 = lyn_b64_encode(dk, sizeof(dk), true);
    LynBuf b;
    lynbuf_init(&b);
    lynbuf_appendf(&b, "$lyn-pbkdf2-sha256$%u$%s$%s", (unsigned)iters, s_b64, d_b64);
    free(s_b64); free(d_b64);
    return lynbuf_steal(&b);
}

/* LYN_PBKDF2_ITERS may ask for more rounds than the default, never for fewer */
static uint32_t pbkdf2_rounds(void) {
    const char *env_it = getenv("LYN_PBKDF2_ITERS");
    long n = env_it ? strtol(env_it, NULL, 10) : 0;
    return n > LYN_PBKDF2_DEFAULT_ITERS && n <= 5000000 ? (uint32_t)n : LYN_PBKDF2_DEFAULT_ITERS;
}

char *lyn_password_hash(const char *password) {
    return lyn_password_hash_iters(password, pbkdf2_rounds());
}

bool lyn_password_verify(const char *password, const char *stored_hash) {
    if (!password || !stored_hash) return false;
    const char *prefix = "$lyn-pbkdf2-sha256$";
    size_t plen = strlen(prefix);
    if (strncmp(stored_hash, prefix, plen) != 0) return false;
    const char *p = stored_hash + plen;
    const char *d1 = strchr(p, '$');
    if (!d1) return false;
    uint32_t iters = (uint32_t)strtoul(p, NULL, 10);
    if (iters < 1000 || iters > 5000000) return false;
    const char *d2 = strchr(d1 + 1, '$');
    if (!d2) return false;
    char *s_str = lyn_strndup(d1 + 1, (size_t)(d2 - d1 - 1));
    const char *dk_str = d2 + 1;
    size_t salt_len = 0, dk_len = 0;
    uint8_t *salt = lyn_b64_decode(s_str, &salt_len);
    uint8_t *expected = lyn_b64_decode(dk_str, &dk_len);
    free(s_str);
    if (!salt || !expected || dk_len != 32) {
        free(salt); free(expected); return false;
    }
    uint8_t got[32];
    lyn_pbkdf2_sha256((const uint8_t *)password, strlen(password), salt, salt_len, iters, got, 32);
    bool ok = lyn_ct_equal(got, 32, expected, 32);
    free(salt); free(expected);
    return ok;
}

void lyn_password_dummy_verify(const char *password) {
    /* H-16: Prevent user enumeration timing side-channel */
    static const uint8_t dummy_salt[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    uint8_t dk[32];
    uint32_t iters = pbkdf2_rounds();
    lyn_pbkdf2_sha256((const uint8_t *)(password ? password : "x"), password ? strlen(password) : 1,
                      dummy_salt, sizeof(dummy_salt), iters, dk, sizeof(dk));
}

