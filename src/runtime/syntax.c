/**
 * @file syntax.c
 * @brief AST <-> runtime value conversions used by read, eval, and macros.
 */

#include "syntax.h"

#include "diagnostics.h"
#include "memory.h"
#include "value.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** Converts parsed syntax into runtime data. */
gl_value_t *gl_ast_to_value(gl_ast_node_t *node) {
    if (node == NULL) {
        return NULL;
    }

    switch (node->type) {
    case GL_AST_INT:
        return gl_value_make_int(node->value.integral);
    case GL_AST_BIGNUM:
        return gl_value_make_bignum(gl_bignum_from_string(node->value.bigint));
    case GL_AST_FLOAT:
        return gl_value_make_float(node->value.floating);
    case GL_AST_SYMBOL:
        return gl_value_make_symbol(node->value.symbol);
    case GL_AST_STRING:
        return gl_value_make_string(node->value.string);
    case GL_AST_NIL:
        return gl_value_make_nil();
    case GL_AST_CONS: {
        // The spine is walked iteratively: a long list is ordinary data and
        // must not cost one C frame per element. Elements still recurse, but
        // the parser bounds how deeply a form may nest.
        size_t count = 0;
        gl_ast_node_t *cur = node;
        while (cur != NULL && cur->type == GL_AST_CONS) {
            ++count;
            cur = cur->value.cons.cdr;
        }

        gl_ast_node_t **cars = malloc(count * sizeof(gl_ast_node_t *));
        if (cars == NULL) {
            return NULL;
        }
        cur = node;
        for (size_t i = 0; i < count; ++i) {
            cars[i] = cur->value.cons.car;
            cur = cur->value.cons.cdr;
        }

        // A missing tail (cur == NULL) is a proper list ending in nil.
        size_t root_mark = gl_gc_root_mark();
        gl_value_t *res = cur == NULL ? gl_value_make_nil() : gl_ast_to_value(cur);
        if (res == NULL) {
            free(cars);
            return NULL;
        }
        for (size_t i = count; i > 0; --i) {
            // Keep the partial list rooted while converting the next car.
            gl_gc_roots_release(root_mark);
            gl_gc_push_root(res);
            gl_value_t *car = gl_ast_to_value(cars[i - 1]);
            if (car == NULL) {
                gl_gc_roots_release(root_mark);
                free(cars);
                return NULL;
            }
            gl_gc_push_root(car);
            res = gl_value_make_cons_raw(car, res);
        }
        gl_gc_roots_release(root_mark);

        free(cars);
        return res;
    }
    case GL_AST_ARRAY: {
        size_t root_mark = gl_gc_root_mark();
        gl_value_array_t *arr = malloc(sizeof(gl_value_array_t));
        if (arr == NULL) {
            return NULL;
        }
        gl_value_array_init(arr, node->value.array.size, NULL);

        for (size_t i = 0; i < node->value.array.size; ++i) {
            gl_value_t *elem = gl_ast_to_value(node->value.array.data[i]);
            if (elem == NULL) {
                // Never store NULL: later uses of the array dereference elements.
                gl_value_array_destroy(arr);
                free(arr);
                gl_gc_roots_release(root_mark);
                return NULL;
            }
            gl_gc_push_root(elem);
            arr->data[i] = elem;
        }
        gl_value_t *res = gl_value_make_array_from(arr);
        gl_gc_roots_release(root_mark);
        return res;
    }
    case GL_AST_VECTOR: {
        size_t root_mark = gl_gc_root_mark();
        gl_value_vector_t *vec = malloc(sizeof(gl_value_vector_t));
        if (vec == NULL) {
            return NULL;
        }
        gl_value_vector_init(vec, NULL);

        for (size_t i = 0; i < node->value.vector.size; ++i) {
            gl_value_t *elem = gl_ast_to_value(*gl_ast_vector_at(&node->value.vector, i));
            if (elem == NULL) {
                gl_value_vector_destroy(vec);
                free(vec);
                gl_gc_roots_release(root_mark);
                return NULL;
            }
            gl_gc_push_root(elem);
            gl_value_vector_push_back(vec, elem);
        }
        gl_value_t *res = gl_value_make_vector_from(vec);
        gl_gc_roots_release(root_mark);
        return res;
    }
    }

    return NULL;
}

static void __gl_emit_syntax_value_error(gl_location_t location, const char *type) {
    char buf[256] = "";
    snprintf(buf, sizeof(buf), "Cannot evaluate %s", type);
    gl_diagnostic_report_error(gl_make_error(GL_TYPE_ERROR, GL_ERROR, location, buf));
}

// gl_ast_make_string decodes escapes, so backslashes in a value are doubled first.
static char *__gl_escape_backslashes(const char *str) {
    size_t len = strlen(str);
    char *res = malloc(len * 2 + 1);
    char *dst = res;

    for (const char *src = str; *src != '\0'; ++src) {
        if (*src == '\\') {
            *dst++ = '\\';
        }
        *dst++ = *src;
    }
    *dst = '\0';
    return res;
}

static const char *__gl_value_type_name(gl_value_t *val) {
    switch (val->type) {
    case GL_VAL_NIL:
        return "nil";
    case GL_VAL_INT:
        return "int";
    case GL_VAL_BIGNUM:
        return "bignum";
    case GL_VAL_FLOAT:
        return "float";
    case GL_VAL_SYMBOL:
        return "symbol";
    case GL_VAL_STRING:
        return "string";
    case GL_VAL_CONS:
        return "list";
    case GL_VAL_FUNCTION:
    case GL_VAL_BUILTIN:
    case GL_VAL_SPFORM:
        return "function";
    case GL_VAL_ENV:
        return "environment";
    case GL_VAL_ARRAY:
        return "array";
    case GL_VAL_VECTOR:
        return "vector";
    case GL_VAL_TYPEID:
        return "typeid";
    case GL_VAL_FILE:
        return "file";
    case GL_VAL_HASHMAP:
        return "hashmap";
    case GL_VAL_MACRO:
        return "macro";
    }

    return "value";
}

// A dotted tail cannot be code: only proper lists convert to an AST list.
// Converts a value into syntax. The result is a tree, but a value can nest
// arbitrarily deep or even contain itself, so the walk is bounded: past the cap
// it reports an error instead of exhausting the C stack.
#define GL_MAX_SYNTAX_DEPTH 500

static gl_ast_node_t *__gl_value_to_ast(gl_value_t *val, gl_location_t location, size_t depth);

// A dotted tail cannot be code: only proper lists convert to an AST list.
// The spine is walked iteratively, because a long list is ordinary data and
// must not cost one C frame per element.
static gl_ast_node_t *__gl_value_to_ast_list(gl_value_t *val, gl_location_t location,
                                             size_t depth) {
    size_t count = 0;
    gl_value_t *cur = val;
    gl_value_t *slow = val;
    while (cur != NULL && cur->type == GL_VAL_CONS) {
        ++count;
        cur = gl_value_get_cons(cur)->cdr;
        if (count % 2 == 0) {
            slow = gl_value_get_cons(slow)->cdr;
            if (cur == slow) {
                __gl_emit_syntax_value_error(location, "cyclic list");
                return NULL;
            }
        }
    }

    if (cur == NULL || cur->type != GL_VAL_NIL) {
        __gl_emit_syntax_value_error(location, "improper list");
        return NULL;
    }
    if (count == 0) {
        return gl_ast_make_nil(location);
    }

    gl_value_t **elements = malloc(count * sizeof(gl_value_t *));
    if (elements == NULL) {
        return NULL;
    }
    cur = val;
    for (size_t i = 0; i < count; ++i) {
        elements[i] = gl_value_get_cons(cur)->car;
        cur = gl_value_get_cons(cur)->cdr;
    }

    // Built from the tail so each step only prepends.
    gl_ast_node_t *res = gl_ast_make_nil(location);
    for (size_t i = count; i > 0; --i) {
        gl_ast_node_t *car = __gl_value_to_ast(elements[i - 1], location, depth + 1);
        if (!car) {
            gl_ast_destroy(res);
            free(elements);
            return NULL;
        }
        res = gl_ast_make_cons(car, res, location);
    }

    free(elements);
    return res;
}

/** Converts runtime data into syntax for evaluation. */
gl_ast_node_t *gl_value_to_ast(gl_value_t *val, gl_location_t location) {
    return __gl_value_to_ast(val, location, 0);
}

static gl_ast_node_t *__gl_value_to_ast(gl_value_t *val, gl_location_t location, size_t depth) {
    if (val == NULL) {
        return NULL;
    }
    if (depth >= GL_MAX_SYNTAX_DEPTH) {
        __gl_emit_syntax_value_error(location, "value nested too deeply or cyclic");
        return NULL;
    }
    switch (val->type) {
    case GL_VAL_NIL:
        return gl_ast_make_nil(location);
    case GL_VAL_INT:
        return gl_ast_make_int(gl_value_get_int(val), location);
    case GL_VAL_BIGNUM: {
        char *digits = gl_bignum_to_string(gl_value_get_bignum(val));
        gl_ast_node_t *res = gl_ast_make_bignum(digits, location);
        free(digits);
        return res;
    }
    case GL_VAL_FLOAT:
        return gl_ast_make_float(gl_value_get_float(val), location);
    case GL_VAL_SYMBOL:
        return gl_ast_make_symbol(gl_value_get_symbol(val), location);
    case GL_VAL_STRING: {
        char *str = __gl_escape_backslashes(gl_value_get_string(val));
        gl_ast_node_t *res = gl_ast_make_string(str, location);
        free(str);
        return res;
    }
    case GL_VAL_CONS:
        return __gl_value_to_ast_list(val, location, depth);
    case GL_VAL_ARRAY: {
        gl_value_array_t *arr = gl_value_get_array(val);
        gl_ast_vector_t temp;
        gl_ast_vector_init(&temp, gl_ast_node_destroy_helper);

        for (size_t i = 0; i < arr->size; ++i) {
            gl_ast_node_t *elem = __gl_value_to_ast(arr->data[i], location, depth + 1);
            if (!elem) {
                gl_ast_vector_destroy(&temp);
                return NULL;
            }
            gl_ast_vector_push_back(&temp, elem);
        }
        gl_ast_array_t res;
        gl_ast_array_init(&res, temp.size, gl_ast_node_destroy_helper);
        for (size_t i = 0; i < temp.size; ++i) {
            res.data[i] = temp.data[i];
        }
        free(temp.data);
        return gl_ast_make_array(res, location);
    }
    case GL_VAL_VECTOR: {
        gl_value_vector_t *vec = gl_value_get_vector(val);
        gl_ast_vector_t res;
        gl_ast_vector_init(&res, gl_ast_node_destroy_helper);

        for (size_t i = 0; i < vec->size; ++i) {
            gl_ast_node_t *elem =
                __gl_value_to_ast(*gl_value_vector_at(vec, i), location, depth + 1);
            if (!elem) {
                gl_ast_vector_destroy(&res);
                return NULL;
            }
            gl_ast_vector_push_back(&res, elem);
        }
        return gl_ast_make_vector(res, location);
    }
    default:
        __gl_emit_syntax_value_error(location, __gl_value_type_name(val));
        return NULL;
    }
}
