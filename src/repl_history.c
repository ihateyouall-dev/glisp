/**
 * @file repl_history.c
 * @brief REPL history file location and persistence policy.
 */

#include "repl_history.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/types.h>
#endif

// History file name used when no state directory is configured.
#define GL_REPL_HISTORY_FALLBACK ".glisp_history"

#ifdef _WIN32
static int __gl_repl_history_is_separator(char c) { return c == '/' || c == '\\'; }
#else
static int __gl_repl_history_is_separator(char c) { return c == '/'; }
#endif

// Copies @p path into @p buf. Returns -1 when the path does not fit.
static int __gl_repl_history_copy(char *buf, size_t size, const char *path) {
    size_t len = strlen(path);

    if (len >= size) {
        return -1;
    }
    memcpy(buf, path, len + 1);
    return 0;
}

// Compares two strings byte-wise, folding ASCII letters to lower case.
static int __gl_repl_history_equals_ci(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        char ca = *a;
        char cb = *b;

        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return 0;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

char *gl_repl_history_resolve_path(char *buf, size_t size) {
    const char *override = getenv("GLISP_HISTORY_FILE");

    if (buf == NULL || size == 0) {
        return NULL;
    }

    if (override != NULL && override[0] != '\0' &&
        __gl_repl_history_copy(buf, size, override) == 0) {
        return buf;
    }

#ifdef _WIN32
    const char *base = getenv("APPDATA");
    if (base != NULL && base[0] != '\0') {
        int written = snprintf(buf, size, "%s\\glisp\\history", base);
        if (written >= 0 && (size_t)written < size) {
            return buf;
        }
    }
#else
    const char *state = getenv("XDG_STATE_HOME");
    if (state != NULL && state[0] != '\0') {
        int written = snprintf(buf, size, "%s/glisp/history", state);
        if (written >= 0 && (size_t)written < size) {
            return buf;
        }
    }

    const char *home = getenv("HOME");
    if (home != NULL && home[0] != '\0') {
        int written = snprintf(buf, size, "%s/.local/state/glisp/history", home);
        if (written >= 0 && (size_t)written < size) {
            return buf;
        }
    }
#endif

    // No usable base directory (or the path did not fit): keep the data next
    // to the working directory rather than losing history entirely.
    if (__gl_repl_history_copy(buf, size, GL_REPL_HISTORY_FALLBACK) == 0) {
        return buf;
    }
    return NULL;
}

int gl_repl_history_is_enabled(void) {
    static const char *const disabled[] = {"0", "false", "no", "off"};
    const char *value = getenv("GLISP_HISTORY");

    if (value == NULL || value[0] == '\0') {
        return 1;
    }
    for (size_t i = 0; i < sizeof(disabled) / sizeof(disabled[0]); ++i) {
        if (__gl_repl_history_equals_ci(value, disabled[i])) {
            return 0;
        }
    }
    return 1;
}

static int __gl_repl_history_is_directory(const char *path) {
    struct stat info;

    if (stat(path, &info) != 0) {
        return 0;
    }
    return (info.st_mode & S_IFMT) == S_IFDIR;
}

static int __gl_repl_history_make_directory(const char *path) {
#ifdef _WIN32
    return _mkdir(path);
#else
    return mkdir(path, 0700);
#endif
}

// Creates one directory; succeeds when it already exists as a directory.
static int __gl_repl_history_ensure_directory(const char *path) {
    if (__gl_repl_history_is_directory(path)) {
        return 0;
    }
    if (__gl_repl_history_make_directory(path) == 0) {
        return 0;
    }
    // A concurrent creator or a final path component may have won the race.
    return __gl_repl_history_is_directory(path) ? 0 : -1;
}

// Walks the separators in @p path and creates every directory prefix.
static int __gl_repl_history_create_prefixes(char *path) {
    size_t len = strlen(path);

    for (size_t i = 1; i < len; ++i) {
        char saved;

        if (!__gl_repl_history_is_separator(path[i])) {
            continue;
        }
#ifdef _WIN32
        // Skip the UNC introducer and the colon of a drive root ("C:").
        if (i == 1 && __gl_repl_history_is_separator(path[0])) {
            continue;
        }
        if (path[i - 1] == ':') {
            continue;
        }
#endif
        saved = path[i];
        path[i] = '\0';
        int status = __gl_repl_history_ensure_directory(path);
        path[i] = saved;
        if (status != 0) {
            return -1;
        }
    }
    // The final component has no trailing separator, so create it separately.
    return __gl_repl_history_ensure_directory(path);
}

int gl_repl_history_ensure_parent_dir(const char *path) {
    char parent[GL_REPL_HISTORY_PATH_MAX];
    size_t len;
    size_t sep = 0;
    int has_sep = 0;

    if (path == NULL) {
        return -1;
    }
    len = strlen(path);
    if (len == 0 || len >= sizeof(parent)) {
        return -1;
    }
    memcpy(parent, path, len + 1);

    for (size_t i = 0; i < len; ++i) {
        if (__gl_repl_history_is_separator(parent[i])) {
            sep = i;
            has_sep = 1;
        }
    }
    if (!has_sep || sep == 0) {
        // No parent component, or a file directly in the root directory.
        return 0;
    }
    parent[sep] = '\0';

    if (__gl_repl_history_create_prefixes(parent) == 0) {
        return 0;
    }
    // A restricted prefix such as a UNC share root may resist creation even
    // when the parent itself is already usable.
    return __gl_repl_history_is_directory(parent) ? 0 : -1;
}
