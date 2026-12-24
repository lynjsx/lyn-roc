/* Linked into every compiled app (as targets/<machine>/bridge.o, src/lyn_project.c): what Roc needs from the program around it
 * goes through one table, which the server fills in after loading the app. So the compiler of Roc needs no other
 * file, and nobody who writes an app needs a C compiler. Without any header, on purpose. */
typedef unsigned char U8;
typedef unsigned long U64;
typedef struct { U8 *bytes; U64 cap, len; } RocStr;
typedef struct {
    void *(*alloc)(U64 size, U64 align);
    void  (*dealloc)(void *p, U64 align);
    void *(*realloc)(void *p, U64 size, U64 align);
    void  (*dbg)(const U8 *s, U64 n);
    void  (*failed)(const U8 *s, U64 n);
    void  (*crashed)(const U8 *s, U64 n);
    RocStr (*call)(RocStr name, RocStr args);
} LynBridge;

static LynBridge T;

__attribute__((visibility("default"))) void lyn_bridge_set(const LynBridge *t) { T = *t; }

void  *roc_alloc(U64 size, U64 align) { return T.alloc(size, align); }
void   roc_dealloc(void *p, U64 align) { T.dealloc(p, align); }
void  *roc_realloc(void *p, U64 size, U64 align) { return T.realloc(p, size, align); }
void   roc_dbg(const U8 *s, U64 n) { T.dbg(s, n); }
void   roc_expect_failed(const U8 *s, U64 n) { T.failed(s, n); }
void   roc_crashed(const U8 *s, U64 n) { T.crashed(s, n); }
RocStr lyn_host_call(RocStr name, RocStr args) { return T.call(name, args); }

/* Shifts of 128 bits, which the optimized code of an app calls by these names. They are in the compiler's own library, and on
 * Linux roc links an app without it: the app couldn't be loaded. (Shifting by 64, a constant, calls nothing.) */
typedef unsigned __int128 U128;
#define OWN __attribute__((weak, visibility("hidden")))
static U128 both(U64 hi, U64 lo) { return (U128)hi << 64 | lo; }
OWN U128 __ashlti3(U128 a, int n) {
    U64 hi = (U64)(a >> 64), lo = (U64)a;
    return n >= 64 ? both(lo << (n & 63), 0) : n > 0 ? both(hi << n | lo >> (64 - n), lo << n) : a;
}
OWN U128 __lshrti3(U128 a, int n) {
    U64 hi = (U64)(a >> 64), lo = (U64)a;
    return n >= 64 ? both(0, hi >> (n & 63)) : n > 0 ? both(hi >> n, hi << (64 - n) | lo >> n) : a;
}
OWN __int128 __ashrti3(__int128 a, int n) {
    U64 hi = (U64)((U128)a >> 64), lo = (U64)a, sign = (long)hi < 0 ? ~(U64)0 : 0;
    return (__int128)(n >= 64 ? both(sign, (U64)((long)hi >> (n & 63))) : n > 0 ? both((U64)((long)hi >> n), hi << (64 - n) | lo >> n) : (U128)a);
}
