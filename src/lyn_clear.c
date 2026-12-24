/* The cache folder ("cache" in lyn.json): what Lyn makes in it, and `clear`, which deletes that and nothing of the app.
 * The names are LYN_CACHE_NAMES in lyn_lang.h; the rest is the same in every language that shares this core. */
#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "lyn_project.h"
#include "lyn_lang.h"
#include "lyn_val.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* =========================================================================
 * What Lyn makes there
 * ========================================================================= */

/* A name: # is a hash (16 or more hex digits), % a number, * any text. One that ends in / is a folder with all in it.
 * After a \n is what such a file begins with, where the name alone could be another's. */
static const char *const NAMES[] = {
    LYN_CACHE_NAMES,
    "data/#.cache", "mail.log", "dev-key", "remote-ui-#.json", "studio-demos/",
    "studio/on.json", "studio/schedule.json", "studio/schedule.lock", "studio/mail/%-*.json", "studio/runs/%-*.run", "studio/locks/#.lock", NULL};

/* What lyn_write_file_atomic writes first: a process that was killed leaves it */
static bool half_written(const char *end) {
    if (strncmp(end, ".tmp.", 5) != 0) return false;
    size_t pid = strspn(end + 5, "0123456789"), n = end[5 + pid] == '.' ? strspn(end + 6 + pid, "0123456789") : 0;
    return pid && n && !end[6 + pid + n];
}

/* above: is it a folder that such names are in? */
static bool like(const char *name, const char *rel, bool above) {
    for (;;) {
        if (above ? !*rel && *name == '/' && name[1] : !*name || *name == '\n') return above || !*rel || half_written(rel);
        if (*name == '#' || *name == '%') {
            size_t n = strspn(rel, *name == '#' ? "0123456789abcdef" : "0123456789");
            if (n < (*name == '#' ? 16u : 1u)) return false;
            rel += n;
        } else if (*name == '*') {
            for (;; rel++) {
                if (like(name + 1, rel, above)) return true;
                if (!*rel || *rel == '/') return false;
            }
        } else if (*name != *rel++) return false;
        name++;
    }
}

static bool begins(const char *cache, const char *rel, const char *with) {
    char path[PATH_MAX], text[100];
    size_t n = strlen(with);
    int fd = n <= sizeof(text) && snprintf(path, sizeof(path), "%s/%s", cache, rel) < (int)sizeof(path) ? open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC) : -1;
    bool same = fd >= 0 && read(fd, text, n) == (ssize_t)n && memcmp(text, with, n) == 0;
    if (fd >= 0) close(fd);
    return same;
}

static bool any_like(const char *cache, const char *rel, bool folder, bool above) {
    char with[PATH_MAX];
    if (folder && !above) {
        if (snprintf(with, sizeof(with), "%s/", rel) >= (int)sizeof(with)) return false;
        rel = with;
    }
    for (int i = 0; NAMES[i]; i++) {
        const char *text = strchr(NAMES[i], '\n');
        if (like(NAMES[i], rel, above) && (above || !text || begins(cache, rel, text + 1))) return true;
    }
    return false;
}

bool lyn_cache_made(const char *cache, const char *rel) { return any_like(cache, rel, false, false); }

/* =========================================================================
 * What of the app is there
 * ========================================================================= */

/* Is the path, or a link on the way to it, in the folder at? By device and inode: names may differ in case, and links
 * have two. What isn't there yet is where it would be. */
static bool in_folder(const struct stat *at, const char *path) {
    char part[PATH_MAX], real[PATH_MAX];
    if (snprintf(part, sizeof(part), "%s", path) >= (int)sizeof(part)) return true;
    for (;;) {
        if (realpath(part, real)) for (;;) {
            struct stat st;
            if (stat(real, &st) == 0 && st.st_dev == at->st_dev && st.st_ino == at->st_ino) return true;
            char *sl = strrchr(real, '/');
            if (!sl || !real[1]) break;
            sl[sl == real] = '\0';
        }
        char *sl = strrchr(part, '/');
        if (!sl || sl == part) return false;
        *sl = '\0';
    }
}

bool lyn_cache_holds(const LynPaths *p, char *what, size_t cap) {
    static const char *const OTHERS[] = {"app", "storage", "lyn.json", ".env", ".git", NULL};
    const char *own[] = {p->pages, p->components, p->public_dir, p->migrations, p->database, p->storage,
#ifdef LYN_BOOTSTRAP
        p->bootstrap,
#endif
        NULL};
    char path[PATH_MAX + 16];
    struct stat at;
    if (what && cap) *what = '\0';
    if (stat(p->cache, &at) != 0) return false; /* it isn't there */
#define HOLDS(path, ...) do { if (*(path) && in_folder(&at, path)) { if (what && cap) snprintf(what, cap, __VA_ARGS__); return true; } } while (0)
    HOLDS(p->root, "the app itself");
    for (size_t i = 0; i < p->nsources; i++) HOLDS(p->sources[i], "the app's %s", lyn_paths_rel(p, p->sources[i]));
    for (int i = 0; own[i]; i++) HOLDS(own[i], "the app's %s", lyn_paths_rel(p, own[i]));
    for (int i = 0; OTHERS[i]; i++) {
        snprintf(path, sizeof(path), "%s/%s", p->root, OTHERS[i]);
        HOLDS(path, "the app's %s", OTHERS[i]);
    }
#undef HOLDS
    return false;
}

/* =========================================================================
 * Deleting
 * ========================================================================= */

/* bad: the first path that can't be deleted. A link is deleted, never what it points at. */
static bool delete_tree(const char *path, int depth, bool itself, char *bad) {
    struct stat st;
    bool ok = true;
    if (lstat(path, &st) != 0) ok = errno == ENOENT;
    else if (!S_ISDIR(st.st_mode)) ok = unlink(path) == 0 || errno == ENOENT;
    else {
        DIR *dp = depth < 20 ? opendir(path) : NULL;
        struct dirent *de;
        ok = dp != NULL;
        while (dp && (de = readdir(dp))) {
            char p[PATH_MAX];
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            ok = snprintf(p, sizeof(p), "%s/%s", path, de->d_name) < (int)sizeof(p) && delete_tree(p, depth + 1, true, bad) && ok;
        }
        if (dp) closedir(dp);
        if (itself) ok = (rmdir(path) == 0 || errno == ENOENT) && ok;
    }
    if (!ok && bad && !*bad) snprintf(bad, PATH_MAX, "%s", path);
    return ok;
}

bool lyn_delete_tree(const char *path) { return delete_tree(path, 0, true, NULL); }

/* Below cache/rel: what has a name of Lyn's, then the folders of Lyn's that are empty */
static bool delete_made(const char *cache, const char *rel, char *bad) {
    char dir[PATH_MAX];
    if (snprintf(dir, sizeof(dir), "%s%s%s", cache, *rel ? "/" : "", rel) >= (int)sizeof(dir)) return false;
    DIR *dp = opendir(dir);
    if (!dp) { if (!*bad) snprintf(bad, PATH_MAX, "%s", dir); return false; }
    struct dirent *de;
    bool ok = true;
    while ((de = readdir(dp))) {
        char r[PATH_MAX], p[PATH_MAX];
        struct stat st;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (snprintf(r, sizeof(r), "%s%s%s", rel, *rel ? "/" : "", de->d_name) >= (int)sizeof(r) || snprintf(p, sizeof(p), "%s/%s", cache, r) >= (int)sizeof(p) || lstat(p, &st) != 0) continue;
        bool folder = S_ISDIR(st.st_mode);
        if (any_like(cache, r, folder, false)) ok = delete_tree(p, 0, true, bad) && ok;
        else if (folder && any_like(cache, r, true, true)) ok = delete_made(cache, r, bad) && ok;
    }
    closedir(dp);
    if (*rel) rmdir(dir); /* only when it is empty */
    return ok;
}

bool lyn_app_clear(const char *root_dir, char *why, size_t cap) {
    char root[PATH_MAX], cache[PATH_MAX], tmp[PATH_MAX + 16], holds[PATH_MAX + 16], bad[PATH_MAX] = "";
    if (!realpath(root_dir, root)) { snprintf(why, cap, "There is no folder %s", root_dir); return false; }
    LynPaths *pp = (LynPaths *)malloc(sizeof(LynPaths));
    lyn_paths_resolve(root, NULL, pp, false);
    struct stat st;
    bool ok = false, link = lstat(pp->cache, &st) == 0 && S_ISLNK(st.st_mode);
    if (!realpath(pp->cache, cache)) {
        ok = errno == ENOENT || errno == ENOTDIR; /* nothing was made yet */
        if (!ok) snprintf(why, cap, "%s can't be deleted", pp->cache);
    } else if (lyn_cache_holds(pp, holds, sizeof(holds))) {
        snprintf(tmp, sizeof(tmp), "%s/lyn.json", root);
        char *raw = lyn_read_file_alloc(tmp, NULL);
        LynVal *config = raw ? lyn_json_parse(raw + (strncmp(raw, "\xEF\xBB\xBF", 3) == 0 ? 3 : 0), NULL, 0) : NULL;
        const char *said = lyn_obj_get_str(config, "cache", "");
        snprintf(why, cap, "lyn.json's \"cache\" is %s, which holds %s: nothing was deleted", *said ? said : ".lyn-cache", holds);
        lyn_free(config);
        free(raw);
    } else {
        /* A folder that lyn.json names may have other things in it: only what Lyn made goes. A link to the folder stays. */
        const char *base = strrchr(cache, '/');
        if (base && strcmp(base, "/.lyn-cache") == 0) ok = delete_tree(cache, 0, !link, bad);
        else {
            ok = delete_made(cache, "", bad);
            if (!link) rmdir(cache); /* only when it is empty */
        }
        if (!ok) snprintf(why, cap, "%s can't be deleted", *bad ? bad : cache);
    }
    free(pp);
    return ok;
}
