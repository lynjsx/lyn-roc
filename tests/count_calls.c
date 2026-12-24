/* What a program asks the system and SQLite for, one line each in the file that COUNT_CALLS names: tests/test_no_waste.mjs loads this
 * into the server (DYLD_INSERT_LIBRARIES, LD_PRELOAD) and looks at the lines of one request. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <sqlite3.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static int log_fd = -1;
static __thread int inside;

static void say(const char *what, const char *of) {
    if (log_fd < 0 || inside) return;
    char line[700];
    int n = snprintf(line, sizeof(line), "%s %.600s\n", what, of ? of : "");
    for (int i = 0; i < n - 1; i++) if (line[i] == '\n') line[i] = ' ';
    if (write(log_fd, line, (size_t)n) < 0) log_fd = -1;
}

#ifdef __APPLE__
#define REAL(f) f
#define MINE(ret, f, args) static ret my_##f args; \
    __attribute__((used, section("__DATA,__interpose"))) static struct { const void *mine, *real; } swap_##f = {(const void *)my_##f, (const void *)f}; \
    static ret my_##f args
#else
#define REAL(f) ((__typeof__(&f))dlsym(RTLD_NEXT, #f))
#define MINE(ret, f, args) ret f args
#endif

MINE(int, open, (const char *path, int flags, ...)) {
    va_list ap;
    va_start(ap, flags);
    int mode = flags & O_CREAT ? va_arg(ap, int) : 0;
    va_end(ap);
    say("file", path);
    return REAL(open)(path, flags, mode);
}
MINE(int, stat, (const char *path, struct stat *st)) { say("file", path); return REAL(stat)(path, st); }
MINE(int, lstat, (const char *path, struct stat *st)) { say("file", path); return REAL(lstat)(path, st); }
MINE(int, access, (const char *path, int mode)) { say("file", path); return REAL(access)(path, mode); }
MINE(int, connect, (int fd, const struct sockaddr *to, socklen_t n)) { say("connect", ""); return REAL(connect)(fd, to, n); }
#ifdef __APPLE__
MINE(FILE *, fopen, (const char *path, const char *mode)) { say("file", path); inside++; FILE *f = REAL(fopen)(path, mode); inside--; return f; }
#else
FILE *fopen(const char *path, const char *mode) { say("file", path); inside++; FILE *f = ((FILE *(*)(const char *, const char *))dlsym(RTLD_NEXT, "fopen"))(path, mode); inside--; return f; }
#endif
MINE(int, sqlite3_step, (sqlite3_stmt *st)) { if (!sqlite3_stmt_busy(st)) say("query", sqlite3_sql(st)); inside++; int r = REAL(sqlite3_step)(st); inside--; return r; }
MINE(int, sqlite3_open_v2, (const char *path, sqlite3 **db, int flags, const char *vfs)) { say("database", path); return REAL(sqlite3_open_v2)(path, db, flags, vfs); }

__attribute__((constructor)) static void begin(void) {
    const char *to = getenv("COUNT_CALLS");
    inside++;
    if (to && *to) log_fd = REAL(open)(to, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    inside--;
}
