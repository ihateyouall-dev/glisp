/**
 * @file ast.c
 * @brief Construction, copying, and destruction of AST nodes.
 */

#include "ast.h"

#include "utils/alloc.h"
#include "utils/ansi.h"
#include "utils/hashmap.h"
#include "utils/location.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include "utils/strdup.h"
#endif

void gl_ast_node_destroy_helper(gl_ast_node_t **node) {
    if (node && *node) {
        gl_ast_destroy(*node);
        *node = NULL;
    }
}

// Typed container instantiations used by AST nodes.
ARRAY_DEFINE(struct gl_ast_node_t *, gl_ast_array)
VECTOR_DEFINE(struct gl_ast_node_t *, gl_ast_vector)

// Allocates a node with no cached macro expansion. Every constructor goes
// through this helper so no path can leave the cache fields uninitialised.
static gl_ast_node_t *__gl_ast_alloc(void) {
    gl_ast_node_t *res = gl_xmalloc(sizeof(gl_ast_node_t));
    res->macro_expansion = NULL;
    res->macro_expansion_for = 0;
    res->previous_expansion = NULL;
    res->symbol_hash = 0;
    return res;
}

// Returns the car of the n-th cons cell; NULL when the list is too short.
gl_ast_node_t *gl_ast_cons_nth_car(gl_ast_node_t *cons, size_t n) {
    for (size_t i = 0; i <= n; ++i) {
        if (cons == NULL || cons->type != GL_AST_CONS) {
            return NULL;
        }
        if (i == n) {
            return cons->value.cons.car;
        }
        cons = cons->value.cons.cdr;
    }
    return NULL;
}

// Returns the cdr after skipping n cells; NULL when the list is too short.
gl_ast_node_t *gl_ast_cons_nth_cdr(gl_ast_node_t *cons, size_t n) {
    if (cons == NULL || cons->type != GL_AST_CONS) {
        return NULL;
    }
    for (size_t i = 0; i <= n; ++i) {
        if (cons->type != GL_AST_CONS) {
            // A NIL tail is the empty list, so it is returned as is.
            return cons->type == GL_AST_NIL ? cons : NULL;
        }
        cons = cons->value.cons.cdr;
    }
    return cons;
}

size_t gl_ast_cons_length(gl_ast_node_t *cons) {
    size_t res = 0;

    while (cons != NULL && cons->type == GL_AST_CONS) {
        ++res;
        cons = cons->value.cons.cdr;
    }
    return res;
}

// Desugars 'x into (quote x).
gl_ast_node_t *gl_ast_make_quote(gl_ast_node_t *node) {
    return gl_ast_make_cons(gl_ast_make_symbol("quote", node->location),
                            gl_ast_make_cons(node, gl_ast_make_nil(node->location), node->location),
                            node->location);
}

// Desugars #'x into (function x).
gl_ast_node_t *gl_ast_make_funquote(gl_ast_node_t *node) {
    return gl_ast_make_cons(gl_ast_make_symbol("function", node->location),
                            gl_ast_make_cons(node, gl_ast_make_nil(node->location), node->location),
                            node->location);
}

// Desugars `x into (quasiquote x)
gl_ast_node_t *gl_ast_make_quasiquote(gl_ast_node_t *node) {
    return gl_ast_make_cons(gl_ast_make_symbol("quasiquote", node->location),
                            gl_ast_make_cons(node, gl_ast_make_nil(node->location), node->location),
                            node->location);
}

// Desugars ,x into (unquote x)
gl_ast_node_t *gl_ast_make_unquote(gl_ast_node_t *node) {
    return gl_ast_make_cons(gl_ast_make_symbol("unquote", node->location),
                            gl_ast_make_cons(node, gl_ast_make_nil(node->location), node->location),
                            node->location);
}
// Desugars ,@x into (unquote-splicing x)
gl_ast_node_t *gl_ast_make_unquote_splicing(gl_ast_node_t *node) {
    return gl_ast_make_cons(gl_ast_make_symbol("unquote-splicing", node->location),
                            gl_ast_make_cons(node, gl_ast_make_nil(node->location), node->location),
                            node->location);
}

gl_ast_node_t *gl_ast_make_int(int64_t num, gl_location_t location) {
    gl_ast_node_t *res = __gl_ast_alloc();
    res->type = GL_AST_INT;
    res->value.integral = num;
    res->location = location;
    return res;
}

gl_ast_node_t *gl_ast_make_bignum(const char *digits, gl_location_t location) {
    gl_ast_node_t *res = __gl_ast_alloc();
    res->type = GL_AST_BIGNUM;
    res->value.bigint = gl_xstrdup(digits);
    res->location = location;
    return res;
}

gl_ast_node_t *gl_ast_make_float(long double num, gl_location_t location) {
    gl_ast_node_t *res = __gl_ast_alloc();
    res->type = GL_AST_FLOAT;
    res->value.floating = num;
    res->location = location;
    return res;
}

gl_ast_node_t *gl_ast_make_symbol(const char *sym, gl_location_t location) {
    gl_ast_node_t *res = __gl_ast_alloc();
    res->type = GL_AST_SYMBOL;
    res->value.symbol = gl_xstrdup(sym);
    res->symbol_hash = gl_hash_str(res->value.symbol);
    res->location = location;
    return res;
}

// Symbol hashes are cached on the node: a symbol is looked up on every
// evaluation, while its name never changes.
uint64_t gl_ast_symbol_hash(gl_ast_node_t *node) {
    if (node->symbol_hash == 0) {
        node->symbol_hash = gl_hash_str(node->value.symbol);
    }
    return node->symbol_hash;
}

gl_ast_node_t *gl_ast_make_cons(gl_ast_node_t *car, gl_ast_node_t *cdr, gl_location_t location) {
    gl_ast_node_t *res = __gl_ast_alloc();
    res->type = GL_AST_CONS;
    res->value.cons.car = car;
    res->value.cons.cdr = cdr;
    res->location = location;
    return res;
}

gl_ast_node_t *gl_ast_make_string(char *str, gl_location_t location) {
    gl_ast_node_t *res = __gl_ast_alloc();
    res->type = GL_AST_STRING;
    res->value.string = gl_process_ansi_str(str);
    if (res->value.string == NULL) {
        gl_alloc_fail();
    }
    res->location = location;
    return res;
}

gl_ast_node_t *gl_ast_make_nil(gl_location_t location) {
    gl_ast_node_t *res = __gl_ast_alloc();
    res->type = GL_AST_NIL;
    res->location = location;
    return res;
}

gl_ast_node_t *gl_ast_make_array(gl_ast_array_t array, gl_location_t location) {
    gl_ast_node_t *res = __gl_ast_alloc();
    res->type = GL_AST_ARRAY;
    res->value.array = array;
    res->location = location;
    return res;
}

gl_ast_node_t *gl_ast_make_vector(gl_ast_vector_t vector, gl_location_t location) {
    gl_ast_node_t *res = __gl_ast_alloc();
    res->type = GL_AST_VECTOR;
    res->value.vector = vector;
    res->location = location;
    return res;
}

gl_ast_node_t *gl_ast_copy(gl_ast_node_t *node) {
    if (!node) {
        return NULL;
    }

    if (node->type == GL_AST_CONS) {
        // Copy the spine iteratively; the car may still recurse into nested
        // structures, but flat lists of any length are safe.
        gl_ast_node_t *res = __gl_ast_alloc();

        gl_ast_node_t *dst = res;
        gl_ast_node_t *cur = node;
        while (cur != NULL && cur->type == GL_AST_CONS) {
            dst->type = GL_AST_CONS;
            dst->location = cur->location;
            dst->value.cons.car = gl_ast_copy(cur->value.cons.car);

            gl_ast_node_t *next = cur->value.cons.cdr;
            if (next != NULL && next->type == GL_AST_CONS) {
                gl_ast_node_t *cell = __gl_ast_alloc();
                dst->value.cons.cdr = cell;
                dst = cell;
                cur = next;
            } else {
                dst->value.cons.cdr = gl_ast_copy(next);
                break;
            }
        }
        return res;
    }

    gl_ast_node_t *res = __gl_ast_alloc();

    res->type = node->type;
    res->location = node->location;
    res->symbol_hash = node->symbol_hash;

    switch (node->type) {
    case GL_AST_INT:
    case GL_AST_FLOAT:
        res->value = node->value;
        break;
    case GL_AST_BIGNUM:
        res->value.bigint = gl_xstrdup(node->value.bigint);
        break;
    case GL_AST_SYMBOL:
        res->value.symbol = gl_xstrdup(node->value.symbol);
        break;
    case GL_AST_STRING:
        res->value.string = gl_xstrdup(node->value.string);
        break;
    case GL_AST_ARRAY: {
        gl_ast_array_init(&res->value.array, node->value.array.size, gl_ast_node_destroy_helper);
        for (size_t i = 0; i < node->value.array.size; ++i) {
            res->value.array.data[i] = gl_ast_copy(node->value.array.data[i]);
        }
        break;
    }
    case GL_AST_VECTOR: {
        gl_ast_vector_init(&res->value.vector, gl_ast_node_destroy_helper);
        for (size_t i = 0; i < node->value.vector.size; ++i) {
            gl_ast_vector_push_back(
                &res->value.vector,
                gl_ast_copy(*gl_ast_vector_at((gl_ast_vector_t *)&node->value.vector, i)));
        }
        break;
    }
    case GL_AST_NIL:
    case GL_AST_CONS:
        break;
    }
    return res;
}

// Frees a tree from an explicit stack. Macro expansions are cached in chains as
// long as the expansion limit, and a deep list can be built at runtime, so one
// C frame per node would overflow the stack on the way down.
void gl_ast_destroy(gl_ast_node_t *node) {
    if (!node) {
        return;
    }

    gl_ast_vector_t pending;
    gl_ast_vector_init(&pending, NULL);
    gl_ast_vector_push_back(&pending, node);

    while (pending.size > 0) {
        node = gl_ast_vector_pop_back(&pending);

        while (node != NULL && node->type == GL_AST_CONS) {
            // Walk the spine iteratively; cars and cached expansions are queued.
            gl_ast_node_t *next = node->value.cons.cdr;
            if (node->value.cons.car != NULL) {
                gl_ast_vector_push_back(&pending, node->value.cons.car);
            }
            if (node->macro_expansion != NULL) {
                gl_ast_vector_push_back(&pending, node->macro_expansion);
            }
            if (node->previous_expansion != NULL) {
                gl_ast_vector_push_back(&pending, node->previous_expansion);
            }
            free(node);
            node = next;
        }

        if (node == NULL) {
            continue;
        }

        switch (node->type) {
        case GL_AST_ARRAY: {
            gl_ast_array_t *array = &node->value.array;
            if (array->destroy_fn != NULL) {
                for (size_t i = 0; i < array->size; ++i) {
                    if (array->data[i] != NULL) {
                        gl_ast_vector_push_back(&pending, array->data[i]);
                    }
                }
            }
            free(array->data);
            array->data = NULL;
            array->size = 0;
            break;
        }
        case GL_AST_VECTOR: {
            gl_ast_vector_t *vector = &node->value.vector;
            if (vector->destroy_fn != NULL) {
                for (size_t i = 0; i < vector->size; ++i) {
                    if (vector->data[i] != NULL) {
                        gl_ast_vector_push_back(&pending, vector->data[i]);
                    }
                }
            }
            free(vector->data);
            vector->data = NULL;
            vector->size = 0;
            vector->capacity = 0;
            break;
        }
        case GL_AST_SYMBOL:
        case GL_AST_STRING:
            free(node->value.symbol);
            break;
        case GL_AST_BIGNUM:
            free(node->value.bigint);
            break;
        default:
            // INT, FLOAT, NIL - no dynamic memory to free per node.
            break;
        }

        if (node->macro_expansion != NULL) {
            gl_ast_vector_push_back(&pending, node->macro_expansion);
        }
        if (node->previous_expansion != NULL) {
            gl_ast_vector_push_back(&pending, node->previous_expansion);
        }
        free(node);
    }

    gl_ast_vector_destroy(&pending);
}
