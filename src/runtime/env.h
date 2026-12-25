#pragma once

/**
 * @file env.h
 * @brief Lexical environment frames and symbol lookup.
 */

#include "utils/hashmap.h"
#include "value.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

HASHMAP_DECLARE(gl_value_t *, gl_value_table)

/**
 * One parameter bound in a call frame.
 *
 * The name is borrowed from the function's parameter list, which lives as long
 * as the function value that owns the frame. Parameters are kept in a small
 * dense array instead of the frame's variable table: a call binds a handful of
 * names, and a linear scan beats hashing plus a key copy at that size.
 */
typedef struct {
    const char *name;
    gl_value_t *value;
} gl_env_param_t;

/** A lexical environment frame. */
typedef struct gl_env_t {
    gl_value_table_t *variables; /**< Variable bindings. */
    gl_value_table_t *functions; /**< Function bindings (separate namespace). */
    gl_value_table_t *constants; /**< Protected names; NULL until first defconst. */
    gl_value_t *parent;          /**< Enclosing GL_VAL_ENV, or NULL for the global frame. */
    gl_env_param_t *params;      /**< Call parameters; NULL until first binding. */
    size_t param_count;          /**< Number of bound parameters. */
    size_t param_capacity;       /**< Allocated parameter slots. */
    gl_value_t *param_owner;     /**< Function value that owns the parameter names. */
} gl_env_t;

/** The global environment value. */
extern gl_value_t *gl_global_env;

/** Allocates a frame whose parent is @p parent (a GL_VAL_ENV, or NULL). */
gl_env_t *gl_make_env(gl_value_t *parent);

/** Allocates a frame with room for @p count parameters in the same allocation. */
gl_env_t *gl_make_env_with_params(gl_value_t *parent, size_t count);

/** Builds the initial global frame with builtins, special forms, and constants. */
gl_env_t *gl_make_global_env(void);

/** Creates the global frame and stores it in gl_global_env. */
void gl_init_global_env(void);

/**
 * Binds the global constant *argv* to a list of @p count strings from @p args.
 * A count of 0 binds nil. Replaces a previous binding, which lets the CLI set
 * the script arguments after the global frame already holds the empty default.
 */
void gl_set_argv(int count, char **args);

/** Frees a frame and its hash tables (bound values are GC-owned). */
void gl_env_destroy(gl_env_t *env);

/** Inserts or replaces a variable binding in @p env. */
void gl_env_set_var(gl_env_t *env, const char *sym, gl_value_t *val);

/**
 * Binds a function parameter in @p env. The name is borrowed, not copied; the
 * frame keeps @p env's parameter owner alive, which owns the names.
 */
void gl_env_bind_param(gl_env_t *env, const char *sym, gl_value_t *val);

/**
 * Records the function value whose parameter names @p env borrows. The frame
 * keeps that value alive, so the names stay valid even when the frame outlives
 * every other reference to the function.
 */
void gl_env_set_param_owner(gl_env_t *env, gl_value_t *owner);

/** Returns non-zero when @p sym is bound in @p env itself, ignoring parents. */
int gl_env_has_local_var(gl_env_t *env, const char *sym);

/** Hashed variant of gl_env_has_local_var(). */
int gl_env_has_local_var_hashed(gl_env_t *env, const char *sym, uint64_t hash);

/** Inserts or replaces a function binding; asserts the value is callable. */
void gl_env_set_fun(gl_env_t *env, const char *sym, gl_value_t *val);

/** Defines an immutable constant in @p env. */
void gl_env_set_const(gl_env_t *env, const char *sym, gl_value_t *val);

/** Returns non-zero when @p sym is a constant in @p env or any parent. */
int gl_env_is_const(gl_env_t *env, const char *sym);

/** Hashed variant of gl_env_is_const(). */
int gl_env_is_const_hashed(gl_env_t *env, const char *sym, uint64_t hash);

/** Looks up a variable, walking parent frames; returns NULL when unbound. */
gl_value_t *gl_env_get_var(gl_env_t *env, const char *sym);

/**
 * Like gl_env_get_var(), but probes the tables with an already computed
 * FNV-1a hash of @p sym instead of hashing the name again on every frame.
 */
gl_value_t *gl_env_get_var_hashed(gl_env_t *env, const char *sym, uint64_t hash);

/** Looks up a function, walking parent frames; returns NULL when unbound. */
gl_value_t *gl_env_get_fun(gl_env_t *env, const char *sym);

/** Hashed variant of gl_env_get_fun(). */
gl_value_t *gl_env_get_fun_hashed(gl_env_t *env, const char *sym, uint64_t hash);

/**
 * Resolves a callable name using the nearest lexical binding.
 *
 * Frames are searched from innermost to outermost. Within one frame a function
 * binding wins over a variable binding, but an inner variable shadows an outer
 * function of the same name.
 */
gl_value_t *gl_env_get_callable(gl_env_t *env, const char *sym);

/** Bumped whenever a macro is defined or replaced; compiled chunks compare against it. */
extern uint64_t gl_macro_epoch;

/** Hashed variant of gl_env_get_callable(). */
gl_value_t *gl_env_get_callable_hashed(gl_env_t *env, const char *sym, uint64_t hash);

/**
 * Returns the bound name closest to @p sym in the function and variable tables
 * of @p env and
 * its parents, or NULL when nothing is close enough.
 *
 * The result is heap-allocated and owned
 * by the caller. It is used to explain a
 * failed lookup: "undefined function 'printn' (did you
 * mean 'println'?)".
 */
char *gl_env_suggest_name(gl_env_t *env, const char *sym);
