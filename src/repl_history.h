#pragma once

/**
 * @file repl_history.h
 * @brief REPL history file location and persistence policy.
 *
 * The REPL persists its readline history between sessions. The file is chosen
 * from the environment: `GLISP_HISTORY_FILE` overrides the path, and otherwise
 * the platform state directory is used (`XDG_STATE_HOME`, then `HOME`, on
 * POSIX; `APPDATA` on Windows), falling back to the current directory when no
 * base directory is set. Reading or writing the file is best effort, so a
 * missing, unreadable, or unwritable file never aborts a session.
 */

#include <stddef.h>

/** Maximum length of a resolved history path, including the terminator. */
#define GL_REPL_HISTORY_PATH_MAX 4096

/**
 * Resolves the history file path into @p buf.
 *
 * `GLISP_HISTORY_FILE`, when set and non-empty, is copied verbatim. Otherwise
 * the platform state directory is used, and a relative fallback name is
 * returned when no state directory exists. A candidate path that does not fit
 * in @p buf is skipped and resolution continues with the next candidate.
 *
 * @return @p buf, or `NULL` when @p buf cannot hold even the fallback path.
 */
char *gl_repl_history_resolve_path(char *buf, size_t size);

/**
 * Reports whether history persistence is enabled.
 *
 * `GLISP_HISTORY` disables it when set to `0`, `false`, `no`, or `off`
 * (case-insensitive); any other value, or an unset variable, enables it.
 *
 * @return Non-zero when history should be loaded and saved.
 */
int gl_repl_history_is_enabled(void);

/**
 * Creates the parent directories of @p path when they are missing.
 *
 * Best effort: no diagnostic is printed and no error is propagated to the
 * caller. A path with no parent component succeeds without touching the file
 * system.
 *
 * @return 0 when the parent directory exists afterwards, -1 otherwise.
 */
int gl_repl_history_ensure_parent_dir(const char *path);
