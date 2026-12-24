#pragma once

/**
 * @file ast.h
 * @brief Tagged AST node representation shared by the parser and evaluator.
 */

#include "utils/array.h"
#include "utils/cons.h"
#include "utils/location.h"
#include "utils/vector.h"

#include <stddef.h>
#include <stdint.h>

/** Kinds of AST nodes produced by the parser. */
typedef enum {
    GL_AST_INT,
    GL_AST_BIGNUM,
    GL_AST_FLOAT,
    GL_AST_SYMBOL,
    GL_AST_CONS,
    GL_AST_STRING,
    GL_AST_ARRAY,
    GL_AST_VECTOR,
    GL_AST_NIL
} gl_ast_node_type_t;

struct gl_ast_node_t;

CONS_DECLARE(struct gl_ast_node_t *, gl_ast_cons);

ARRAY_DECLARE(struct gl_ast_node_t *, gl_ast_array);
VECTOR_DECLARE(struct gl_ast_node_t *, gl_ast_vector);

/** A parsed expression with its source location. */
typedef struct gl_ast_node_t {
    gl_ast_node_type_t type; /**< Active union member. */
    gl_location_t location;  /**< Source position for diagnostics. */
    /**
     * Cached FNV-1a hash of @c value.symbol. Environments use it to probe their
     * tables without rehashing the name on every evaluation; 0 means "not
     * computed yet" and is filled in on demand.
     */
    uint64_t symbol_hash;

    union {
        int64_t integral;
        char *bigint; /**< Decimal text that does not fit in int64_t. */
        long double floating;
        char *symbol;
        char *string;

        gl_ast_cons_t cons;
        gl_ast_array_t array;
        gl_ast_vector_t vector;
    } value;

    /**
     * Cached expansion of a macro call, or NULL. A macro call is the same source
     * form every time it runs, so its expansion is computed once and reused. The
     * node owns the expansion and releases it when the node is destroyed.
     */
    struct gl_ast_node_t *macro_expansion;

    /** Identity of the macro that produced the cached expansion. */
    uint64_t macro_expansion_for;

    /** Older expansion retained until the owning call site is destroyed. */
    struct gl_ast_node_t *previous_expansion;
} gl_ast_node_t;

/** Destroys a node through a pointer-to-pointer and clears the pointer. */
void gl_ast_node_destroy_helper(gl_ast_node_t **node);

/** Returns the car of the @p n-th cons cell in @p cons, or NULL if too short. */
gl_ast_node_t *gl_ast_cons_nth_car(gl_ast_node_t *cons, size_t n);

/** Returns the cdr of the @p n-th cons cell in @p cons, or NULL if too short. */
gl_ast_node_t *gl_ast_cons_nth_cdr(gl_ast_node_t *cons, size_t n);

/** Counts cons cells, excluding a dotted tail; NULL has length zero. */
size_t gl_ast_cons_length(gl_ast_node_t *cons);

/** Wraps @p node in a (quote ...) form. */
gl_ast_node_t *gl_ast_make_quote(gl_ast_node_t *node);

/** Wraps @p node in a (function ...) form. */
gl_ast_node_t *gl_ast_make_funquote(gl_ast_node_t *node);

/** Wraps @p node in a (quasiquote ...) form. */
gl_ast_node_t *gl_ast_make_quasiquote(gl_ast_node_t *node);

/** Wraps @p node in an (unquote ...) form. */
gl_ast_node_t *gl_ast_make_unquote(gl_ast_node_t *node);

/** Wraps @p node in an (unquote-splicing ...) form. */
gl_ast_node_t *gl_ast_make_unquote_splicing(gl_ast_node_t *node);

gl_ast_node_t *gl_ast_make_int(int64_t num, gl_location_t location);
/** Creates a literal node from decimal text too large for int64_t. */
gl_ast_node_t *gl_ast_make_bignum(const char *digits, gl_location_t location);
gl_ast_node_t *gl_ast_make_float(long double num, gl_location_t location);
gl_ast_node_t *gl_ast_make_symbol(const char *sym, gl_location_t location);

/** Returns the cached FNV-1a hash of @p node's symbol name, computing it once. */
uint64_t gl_ast_symbol_hash(gl_ast_node_t *node);
gl_ast_node_t *gl_ast_make_cons(gl_ast_node_t *car, gl_ast_node_t *cdr, gl_location_t location);
gl_ast_node_t *gl_ast_make_string(char *str, gl_location_t location);
gl_ast_node_t *gl_ast_make_array(gl_ast_array_t array, gl_location_t location);
gl_ast_node_t *gl_ast_make_vector(gl_ast_vector_t vector, gl_location_t location);
gl_ast_node_t *gl_ast_make_nil(gl_location_t location);
/** Deep-copies an AST tree. The caller owns the copy. */
gl_ast_node_t *gl_ast_copy(gl_ast_node_t *node);

/** Frees an AST tree. */
void gl_ast_destroy(gl_ast_node_t *node);
