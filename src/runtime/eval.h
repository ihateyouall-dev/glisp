#pragma once

/**
 * @file eval.h
 * @brief Evaluation entry points.
 */

#include "ast.h"
#include "parser.h"
#include "value.h"

/**
 * Evaluates a single AST node.
 *
 * This is the interpreter's safe point: garbage collection may run on entry.
 * Returns NULL on error, after a diagnostic has been reported.
 */
gl_value_t *gl_eval(gl_ast_node_t *node);

/**
 * Parses and evaluates every top-level form produced by @p parser.
 *
 * A failing form is reported and evaluation continues, but the unit as a whole
 * then returns NULL.
 *
 * @return the value of the last form, or NULL if the unit was empty or failed.
 */
gl_value_t *gl_parse_and_eval(gl_parser_t *restrict parser);

/**
 * Evaluates the argument AST list into a newly allocated argument array.
 *
 * Each evaluated argument is pushed as a temporary GC root; the caller must
 * call gl_gc_roots_release with a mark taken before this call.
 */
gl_function_args_t *gl_eval_args(gl_ast_node_t *args);

/**
 * Releases an argument array returned by gl_eval_args.
 *
 * Small calls come from a reusable frame pool, so the caller must not free the
 * array itself: this releases either the pooled frame or the heap fallback.
 */
void gl_eval_args_release(gl_function_args_t *argv);

/** Invokes a builtin or function with an existing argument array. */
gl_value_t *gl_call_function(gl_location_t loc, gl_value_t *func_val, gl_function_args_t *argv);

/**
 * Enters one eval-depth level. Returns 0 after reporting when the limit is
 * already reached.
 */
int gl_eval_depth_enter(gl_location_t loc);

/** Leaves the eval-depth level entered by gl_eval_depth_enter. */
void gl_eval_depth_leave(void);

/**
 * Expands FORM once if its head resolves to a macro.
 *
 * FORM is a runtime value (as returned by quote/read), not an AST. The macro
 * receives the elements of FORM as values. When FORM is not a macro call, it is
 * returned unchanged and *did_expand is set to 0.
 */
gl_value_t *gl_macro_expand_value(gl_value_t *form, gl_location_t loc, int *did_expand);

/**
 * Expands one macro call from an AST node and returns the expanded AST.
 *
 * HEAD is the symbol call node (used for location and expansion caching).
 * BODY is the cdr of the form (the unevaluated argument list). The expansion
 * is owned by HEAD and is freed when HEAD is destroyed.
 * Returns NULL on error after a diagnostic has been reported.
 */
gl_ast_node_t *gl_macro_expand_ast_once(gl_value_t *macro_val, gl_ast_node_t *head,
                                        gl_ast_node_t *body);
