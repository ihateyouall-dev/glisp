/**
 * @file value.c
 * @brief Runtime value constructors, accessors, printing, and comparison.
 */

#include "value.h"

#include "ast.h"
#include "bytecode.h"
#include "env.h"
#include "memory.h"
#include "utils/alloc.h"

#include <inttypes.h>

#ifdef _WIN32
#include "utils/strdup.h"
#endif

#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Printing caps nested containers to bound the output and the C stack.
#define GL_MAX_VALUE_DEPTH 500

HASHMAP_DECLARE_DEFINE(size_t, __gl_value_index)

// The printing path contains the containers on the way down.
typedef struct {
    gl_value_t *path[GL_MAX_VALUE_DEPTH];
    size_t depth;
} gl_walk_t;

// Records VAL on the path. The caller checks the depth first, so the path never
// overflows. Returns 0 when VAL is already on the path, meaning a cycle.
static int __gl_walk_enter(gl_walk_t *walk, gl_value_t *val) {
    for (size_t i = 0; i < walk->depth; ++i) {
        if (walk->path[i] == val) {
            return 0;
        }
    }
    walk->path[walk->depth++] = val;
    return 1;
}

static void __gl_walk_leave(gl_walk_t *walk) {
    if (walk->depth > 0) {
        walk->depth--;
    }
}

gl_value_t *gl_nil = NULL;
gl_value_t *gl_t = NULL;

// Integer and float payloads live in the same allocation as the value header.
// Numeric values are the most common allocation in the interpreter, so one
// block instead of two halves the allocator traffic on arithmetic-heavy code.
static gl_value_t *__gl_value_alloc_inline(gl_value_type_t type, size_t payload_size,
                                           size_t alignment) {
    size_t offset = (sizeof(gl_value_t) + alignment - 1) / alignment * alignment;
    unsigned char *block = gl_xmalloc(offset + payload_size);
    gl_value_t *res = (gl_value_t *)block;

    res->type = type;
    res->val = block + offset;
    return res;
}

gl_value_t *gl_value_make_int(int64_t num) {
    gl_value_t *res = __gl_value_alloc_inline(GL_VAL_INT, sizeof(int64_t), _Alignof(int64_t));
    *(int64_t *)res->val = num;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_bignum(gl_bignum_t *num) {
    int64_t small = 0;
    if (gl_bignum_fits_int64(num, &small)) {
        gl_bignum_free(num);
        return gl_value_make_int(small);
    }

    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_BIGNUM;
    res->val = num;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_float(long double num) {
    gl_value_t *res =
        __gl_value_alloc_inline(GL_VAL_FLOAT, sizeof(long double), _Alignof(long double));
    *(long double *)res->val = num;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_symbol(const char *sym) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_SYMBOL;
    res->val = strdup(sym);
    gl_register_value(res);
    return res;
}

// Converts one AST literal node into a runtime value.
static gl_value_t *__gl_ast_value(gl_ast_node_t *node) {
    if (node == NULL) {
        return gl_value_make_nil();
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
    case GL_AST_CONS:
        return gl_value_make_cons(node->value.cons);
    case GL_AST_ARRAY: {
        gl_value_array_t *arr = malloc(sizeof(gl_value_array_t));
        gl_value_array_init(arr, node->value.array.size, NULL);
        for (size_t i = 0; i < node->value.array.size; ++i) {
            arr->data[i] = __gl_ast_value(node->value.array.data[i]);
        }
        return gl_value_make_array_from(arr);
    }
    case GL_AST_VECTOR: {
        gl_value_vector_t *vec = malloc(sizeof(gl_value_vector_t));
        gl_value_vector_init(vec, NULL);
        for (size_t i = 0; i < node->value.vector.size; ++i) {
            gl_value_vector_push_back(vec,
                                      __gl_ast_value(*gl_ast_vector_at(&node->value.vector, i)));
        }
        return gl_value_make_vector_from(vec);
    }
    }

    return gl_value_make_nil();
}

// Values of these kinds never change in place, and neither does a finished cons
// cell. A list is shareable when everything it holds is; the flag is computed
// once per cell, so a call does not have to walk the list.
int gl_value_is_shareable(gl_value_t *val) {
    switch (val->type) {
    case GL_VAL_NIL:
    case GL_VAL_INT:
    case GL_VAL_BIGNUM:
    case GL_VAL_FLOAT:
    case GL_VAL_STRING:
    case GL_VAL_SYMBOL:
    case GL_VAL_TYPEID:
    case GL_VAL_BUILTIN:
    case GL_VAL_SPFORM:
    case GL_VAL_MACRO:
    case GL_VAL_FUNCTION:
        return 1;
    case GL_VAL_CONS:
        return val->shareable;
    default:
        return 0;
    }
}

// Create literal cons of values. The spine is converted iteratively so that
// large quoted lists do not consume the C stack.
gl_value_t *gl_value_make_cons(gl_ast_cons_t cons) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_CONS;
    res->val = calloc(1, sizeof(gl_value_cons_t));

    gl_value_cons_t *dst = res->val;
    dst->car = __gl_ast_value(cons.car);
    int shareable = gl_value_is_shareable(dst->car);

    gl_ast_node_t *cur = cons.cdr;
    while (cur != NULL && cur->type == GL_AST_CONS) {
        gl_value_t *cell = malloc(sizeof(gl_value_t));
        cell->type = GL_VAL_CONS;
        cell->val = calloc(1, sizeof(gl_value_cons_t));
        gl_register_value(cell);

        dst->cdr = cell;
        dst = cell->val;
        dst->car = __gl_ast_value(cur->value.cons.car);
        shareable = shareable && gl_value_is_shareable(dst->car);
        cur = cur->value.cons.cdr;
    }

    dst->cdr = __gl_ast_value(cur);
    shareable = shareable && gl_value_is_shareable(dst->cdr);
    gl_register_value(res);

    if (shareable) {
        for (gl_value_t *cell = res; cell->type == GL_VAL_CONS;
             cell = ((gl_value_cons_t *)cell->val)->cdr) {
            cell->shareable = 1;
        }
    }
    return res;
}

// Converts one parsed literal into a value. Quoted arrays and vectors keep
// their element values, which the cons constructor needs because they can
// appear inside a quoted list.
gl_value_t *gl_value_from_ast(gl_ast_node_t *node) {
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
    case GL_AST_CONS:
        return gl_value_make_cons(node->value.cons);
    case GL_AST_ARRAY: {
        gl_value_array_t *arr = malloc(sizeof(gl_value_array_t));
        gl_value_array_init(arr, node->value.array.size, NULL);
        for (size_t i = 0; i < node->value.array.size; ++i) {
            arr->data[i] = gl_value_from_ast(node->value.array.data[i]);
        }
        return gl_value_make_array_from(arr);
    }
    case GL_AST_VECTOR: {
        gl_value_vector_t *vec = malloc(sizeof(gl_value_vector_t));
        gl_value_vector_init(vec, NULL);
        for (size_t i = 0; i < node->value.vector.size; ++i) {
            gl_value_t *elem = gl_value_from_ast(*gl_ast_vector_at(&node->value.vector, i));
            gl_value_vector_push_back(vec, elem);
        }
        return gl_value_make_vector_from(vec);
    }
    case GL_AST_NIL:
        break;
    }
    return gl_value_make_nil();
}

gl_value_t *gl_value_make_cons_raw(gl_value_t *car, gl_value_t *cdr) {
    gl_value_cons_t *cons = malloc(sizeof(gl_value_cons_t));
    cons->car = car;
    cons->cdr = cdr;
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_CONS;
    res->val = cons;
    gl_register_value(res);
    res->shareable = gl_value_is_shareable(car) && gl_value_is_shareable(cdr);
    return res;
}

// A string payload stores its byte length in a header just before the
// characters. Allocation stays one block, the value header does not grow, and
// indexing is O(1) instead of one strlen per access.
char *gl_string_alloc(size_t len) {
    unsigned char *block = gl_xmalloc(sizeof(size_t) + len + 1);
    *(size_t *)block = len;
    return (char *)block + sizeof(size_t);
}

size_t gl_value_string_length(const char *chars) {
    return *(const size_t *)(chars - sizeof(size_t));
}

gl_value_t *gl_value_make_string_take(char *chars) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_STRING;
    res->val = chars;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_string(const char *str) {
    size_t len = strlen(str);
    char *buf = gl_string_alloc(len);
    memcpy(buf, str, len + 1);
    return gl_value_make_string_take(buf);
}

gl_value_t *gl_value_make_string_owned(char *str) {
    gl_value_t *res = gl_value_make_string(str);
    free(str);
    return res;
}

// nil and t are process-wide singletons that the collector never frees.
gl_value_t *gl_value_make_nil(void) {
    if (gl_nil == NULL) {
        gl_value_t *nil = calloc(1, sizeof(gl_value_t));
        nil->type = GL_VAL_NIL;
        nil->val = NULL;
        gl_nil = nil;
    }
    return gl_nil;
}

gl_value_t *gl_value_make_bool(int b) {
    if (b) {
        if (gl_t == NULL) {
            gl_value_t *t = calloc(1, sizeof(gl_value_t));
            t->type = GL_VAL_SYMBOL;
            t->val = "t";
            gl_t = t;
        }
        return gl_t;
    } else {
        return gl_value_make_nil();
    }
}

gl_value_t *gl_value_make_typeid(gl_value_type_t type) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_TYPEID;
    res->val = malloc(sizeof(gl_value_type_t));
    if (type == GL_VAL_BUILTIN || type == GL_VAL_SPFORM) {
        type = GL_VAL_FUNCTION;
    }
    *(gl_value_type_t *)res->val = type;
    gl_register_value(res);
    return res;
}

// File payloads are reference-counted because copies share the same handle.
gl_value_t *gl_value_make_file(FILE *handle, char *name, int is_open, gl_file_mode_t mode) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_FILE;
    res->val = malloc(sizeof(gl_file_t));
    // The name usually comes from a string value, which the collector may free
    // while the file stays open, so the payload keeps its own copy.
    gl_file_t port =
        (gl_file_t){handle, gl_xstrdup(name != NULL ? name : "<unnamed>"), is_open, mode, 1};
    *(gl_file_t *)res->val = port;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_builtin(gl_builtin_t builtin) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_BUILTIN;
    res->val = builtin;
    gl_register_value(res);
    return res;
}

ARRAY_DEFINE(gl_function_param_t *, gl_function_params);
ARRAY_DEFINE(gl_value_t *, gl_value_array);
VECTOR_DEFINE(gl_value_t *, gl_value_vector);
HASHMAP_DEFINE(gl_value_t *, gl_value_hashmap) // NOLINT(clang-analyzer-core.NullDereference)

gl_function_param_t *gl_function_param_make(const char *name, gl_param_kind_t kind,
                                            gl_ast_node_t *default_val) {
    gl_function_param_t *p = malloc(sizeof(gl_function_param_t));
    p->name = name ? strdup(name) : NULL;
    p->kind = kind;
    p->default_val = default_val;
    return p;
}

gl_function_param_t *gl_function_param_copy(const gl_function_param_t *param) {
    if (!param) {
        return NULL;
    }
    return gl_function_param_make(param->name, param->kind,
                                  param->default_val ? gl_ast_copy(param->default_val) : NULL);
}

void gl_function_param_free(gl_function_param_t **param) {
    if (param && *param) {
        if ((*param)->name) {
            free((*param)->name);
        }
        if ((*param)->default_val) {
            gl_ast_destroy((*param)->default_val);
        }
        free(*param);
        *param = NULL;
    }
}

static uint64_t gl_function_identity = 0;

gl_value_t *gl_value_make_function(const char *name, gl_ast_node_t *tree,
                                   gl_function_params_t *params, gl_value_t *closure) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_FUNCTION;
    gl_function_t *func = malloc(sizeof(gl_function_t));
    func->name = name ? strdup(name) : NULL;
    func->tree = tree;
    func->params = params;
    func->closure = closure;
    func->min_args = 0;
    func->max_args = 0;
    func->has_rest = 0;
    func->identity = ++gl_function_identity;
    func->chunk = NULL;
    func->chunk_used_fallback = 0;

    if (params) {
        for (size_t i = 0; i < params->size; ++i) {
            gl_function_param_t *p = params->data[i];
            if (p->kind == GL_PARAM_REQUIRED) {
                func->min_args++;
                func->max_args++;
            } else if (p->kind == GL_PARAM_OPTIONAL) {
                func->max_args++;
            } else if (p->kind == GL_PARAM_REST) {
                func->has_rest = 1;
                func->max_args = SIZE_MAX;
            }
        }
    }

    res->val = func;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_macro(const char *name, gl_ast_node_t *tree, gl_function_params_t *params,
                                gl_value_t *closure) {
    gl_value_t *res = gl_value_make_function(name, tree, params, closure);
    res->type = GL_VAL_MACRO;
    return res;
}

void gl_function_arg_free(gl_function_arg_t **arg) {
    if (arg && *arg) {
        free(*arg);
        *arg = NULL;
    }
}

static int __gl_value_is_container(gl_value_t *val) {
    return val && (val->type == GL_VAL_CONS || val->type == GL_VAL_ARRAY ||
                   val->type == GL_VAL_VECTOR || val->type == GL_VAL_HASHMAP);
}

// Flat acyclic collections need no memo table. Brent's check keeps the list
// preflight linear, including a cycle beginning in the middle of the spine.
static int __gl_value_is_flat(gl_value_t *val) {
    if (val->type == GL_VAL_CONS) {
        gl_value_t *slow = val;
        size_t steps = 0, span = 1;
        while (val && val->type == GL_VAL_CONS) {
            if (steps > 0 && val == slow) {
                return 0;
            }
            if (steps == span) {
                slow = val;
                steps = 0;
                if (span <= SIZE_MAX / 2) {
                    span *= 2;
                }
            }
            ++steps;
            gl_value_cons_t *cons = val->val;
            if (__gl_value_is_container(cons->car)) {
                return 0;
            }
            val = cons->cdr;
        }
        return !__gl_value_is_container(val);
    }
    if (val->type == GL_VAL_ARRAY || val->type == GL_VAL_VECTOR) {
        size_t size = val->type == GL_VAL_ARRAY ? gl_value_get_array(val)->size
                                                : gl_value_get_vector(val)->size;
        gl_value_t **data = val->type == GL_VAL_ARRAY ? gl_value_get_array(val)->data
                                                      : gl_value_get_vector(val)->data;
        for (size_t i = 0; i < size; ++i) {
            if (__gl_value_is_container(data[i])) {
                return 0;
            }
        }
        return 1;
    }
    return 0;
}

// Container shells are memoized before their children are copied. A worklist
// preserves cycles and sharing without using the C stack or sharing deep tails.
typedef struct {
    gl_value_hashmap_t seen;
    gl_value_vector_t originals;
    gl_value_vector_t copies;
} gl_copy_state_t;

static gl_value_t *__gl_value_copy(gl_value_t *val, gl_copy_state_t *state) {
    if (!val || val == gl_nil || val->type == GL_VAL_NIL) {
        return gl_value_make_nil();
    }
    if (val == gl_t) {
        return gl_value_make_bool(1);
    }
    // An environment has one owning value; closures borrow that value.
    if (val->type == GL_VAL_ENV) {
        return val;
    }
    if (val->type == GL_VAL_INT) {
        return gl_value_make_int(*(int64_t *)val->val);
    }
    if (val->type == GL_VAL_FLOAT) {
        return gl_value_make_float(*(long double *)val->val);
    }

    int container = __gl_value_is_container(val);
    char key[sizeof(uintptr_t) * 2 + 1];
    if (container && state != NULL) {
        snprintf(key, sizeof(key), "%" PRIxPTR, (uintptr_t)val);
        gl_value_t **seen = gl_value_hashmap_get(&state->seen, key);
        if (seen != NULL) {
            return *seen;
        }
    }

    gl_value_t *res = malloc(sizeof(gl_value_t));
    assert(val->type == GL_VAL_NIL || val->val);
    res->type = val->type;

    switch (val->type) {
    case GL_VAL_BIGNUM:
        res->val = gl_bignum_copy(val->val);
        break;
    case GL_VAL_TYPEID:
        res->val = malloc(sizeof(gl_value_type_t));
        *(gl_value_type_t *)res->val = *(gl_value_type_t *)val->val;
        break;
    case GL_VAL_CONS:
        res->val = calloc(1, sizeof(gl_value_cons_t));
        break;
    case GL_VAL_STRING: {
        size_t len = gl_value_string_length((const char *)val->val);
        char *buf = gl_string_alloc(len);
        memcpy(buf, val->val, len + 1);
        res->val = buf;
        break;
    }
    case GL_VAL_SYMBOL:
        res->val = strdup((char *)val->val);
        break;
    case GL_VAL_FUNCTION:
    case GL_VAL_MACRO:
        res->val = malloc(sizeof(gl_function_t));
        gl_function_t *func = res->val;
        gl_function_t *orig = val->val;

        func->name = orig->name ? strdup(orig->name) : NULL;
        func->tree = orig->tree ? gl_ast_copy(orig->tree) : NULL;
        func->closure = orig->closure;
        func->min_args = orig->min_args;
        func->max_args = orig->max_args;
        func->has_rest = orig->has_rest;
        func->identity = ++gl_function_identity;
        func->chunk = NULL;
        func->chunk_used_fallback = 0;
        if (orig->params) {
            func->params = malloc(sizeof(gl_function_params_t));
            gl_function_params_init(func->params, orig->params->size, &gl_function_param_free);
            for (size_t i = 0; i < func->params->size; ++i) {
                func->params->data[i] = gl_function_param_copy(orig->params->data[i]);
            }
        } else {
            func->params = NULL;
        }
        break;
    case GL_VAL_BUILTIN:
    case GL_VAL_SPFORM:
    case GL_VAL_ENV:
        res->val = val->val;
        break;
    case GL_VAL_NIL:
        res->val = NULL;
        break;
    case GL_VAL_ARRAY:
        res->val = malloc(sizeof(gl_value_array_t));
        gl_value_array_init(res->val, gl_value_get_array(val)->size, NULL);
        break;
    case GL_VAL_VECTOR:
        res->val = malloc(sizeof(gl_value_vector_t));
        gl_value_vector_init(res->val, NULL);
        gl_value_vector_reserve(res->val, gl_value_get_vector(val)->size);
        break;
    case GL_VAL_FILE: {
        gl_file_t *file = val->val;
        if (file) {
            file->ref_count++;
        }
        res->val = file;
        break;
    }
    case GL_VAL_HASHMAP:
        res->val = malloc(sizeof(gl_value_hashmap_t));
        gl_value_hashmap_init(res->val, NULL, gl_value_copy);
        break;
    }
    gl_register_value(res);
    res->shareable = val->shareable;
    if (container && state != NULL) {
        gl_value_hashmap_insert(&state->seen, key, res);
        gl_value_vector_push_back(&state->originals, val);
        gl_value_vector_push_back(&state->copies, res);
    }
    return res;
}

gl_value_t *gl_value_copy(gl_value_t *val) {
    size_t mark = gl_gc_root_mark();
    gl_copy_state_t state = {0};
    if (!__gl_value_is_container(val)) {
        return __gl_value_copy(val, NULL);
    }
    gl_gc_push_root(val);
    if (__gl_value_is_flat(val)) {
        gl_value_t *res = __gl_value_copy(val, NULL);
        gl_gc_push_root(res);
        if (val->type == GL_VAL_CONS) {
            gl_value_cons_t *dst = res->val;
            while (val && val->type == GL_VAL_CONS) {
                gl_value_cons_t *src = val->val;
                dst->car = __gl_value_copy(src->car, NULL);
                val = src->cdr;
                dst->cdr = __gl_value_copy(val, NULL);
                if (val && val->type == GL_VAL_CONS) {
                    dst = dst->cdr->val;
                }
            }
        } else {
            size_t size = val->type == GL_VAL_ARRAY ? gl_value_get_array(val)->size
                                                    : gl_value_get_vector(val)->size;
            gl_value_t **src = val->type == GL_VAL_ARRAY ? gl_value_get_array(val)->data
                                                         : gl_value_get_vector(val)->data;
            gl_value_t **dst = res->type == GL_VAL_ARRAY ? gl_value_get_array(res)->data
                                                         : gl_value_get_vector(res)->data;
            for (size_t i = 0; i < size; ++i) {
                dst[i] = __gl_value_copy(src[i], NULL);
            }
            if (res->type == GL_VAL_VECTOR) {
                gl_value_get_vector(res)->size = size;
            }
        }
        gl_gc_roots_release(mark);
        return res;
    }
    gl_value_hashmap_init(&state.seen, NULL, gl_value_copy);
    gl_value_t *res = __gl_value_copy(val, &state);
    gl_gc_push_root(res);

    for (size_t n = 0; n < state.originals.size; ++n) {
        gl_value_t *orig = state.originals.data[n];
        gl_value_t *copy = state.copies.data[n];
        switch (orig->type) {
        case GL_VAL_CONS: {
            gl_value_cons_t *src = orig->val;
            gl_value_cons_t *dst = copy->val;
            dst->car = __gl_value_copy(src->car, &state);
            dst->cdr = __gl_value_copy(src->cdr, &state);
            break;
        }
        case GL_VAL_ARRAY: {
            gl_value_array_t *src = orig->val;
            gl_value_array_t *dst = copy->val;
            for (size_t i = 0; i < src->size; ++i) {
                dst->data[i] = __gl_value_copy(src->data[i], &state);
            }
            break;
        }
        case GL_VAL_VECTOR: {
            gl_value_vector_t *src = orig->val;
            gl_value_vector_t *dst = copy->val;
            for (size_t i = 0; i < src->size; ++i) {
                gl_value_vector_push_back(dst, __gl_value_copy(src->data[i], &state));
            }
            break;
        }
        case GL_VAL_HASHMAP: {
            gl_value_hashmap_t *src = orig->val;
            for (size_t i = 0; i < src->buckets_count; ++i) {
                gl_value_hashmapBucket_t *bucket = &src->buckets[i];
                for (size_t j = 0; j < bucket->size; ++j) {
                    gl_value_hashmapEntry_t *entry = gl_value_hashmapBucket_at(bucket, j);
                    gl_value_hashmap_insert(copy->val, entry->key,
                                            __gl_value_copy(entry->value, &state));
                }
            }
            break;
        }
        default:
            break;
        }
    }
    gl_value_hashmap_destroy(&state.seen);
    gl_value_vector_destroy(&state.originals);
    gl_value_vector_destroy(&state.copies);
    gl_gc_roots_release(mark);
    return res;
}

// Releases the payload. Files are closed when the last reference is dropped.
void gl_value_destroy(gl_value_t **val) {
    if (val == NULL || *val == NULL)
        return;

    if (*val == gl_nil || *val == gl_t) {
        *val = NULL;
        return;
    }

    switch ((*val)->type) {
    case GL_VAL_BIGNUM:
        gl_bignum_free((*val)->val);
        (*val)->val = NULL;
        break;
    case GL_VAL_INT:
    case GL_VAL_FLOAT:
        // The payload is stored in the value block and is released with it.
        break;
    case GL_VAL_STRING:
        if ((*val)->val == NULL) {
            break;
        }
        // The payload pointer skips the length header.
        free((char *)(*val)->val - sizeof(size_t));
        (*val)->val = NULL;
        break;
    case GL_VAL_TYPEID:
    case GL_VAL_SYMBOL:
        if ((*val)->val == NULL) {
            break;
        }
        free((*val)->val);
        (*val)->val = NULL;
        break;
    case GL_VAL_FUNCTION:
    case GL_VAL_MACRO:
        if ((*val)->val != NULL) {
            gl_function_t *func = (*val)->val;
            if (func->name) {
                free(func->name);
            }
            if (func->tree) {
                gl_ast_destroy(func->tree);
            }
            if (func->params) {
                gl_function_params_destroy(func->params);
                free(func->params);
            }
            if (func->chunk) {
                gl_chunk_destroy(func->chunk);
                free(func->chunk);
            }
            free(func);
            (*val)->val = NULL;
        }
        break;
    case GL_VAL_CONS:
        if ((*val)->val != NULL) {
            free((*val)->val);
            (*val)->val = NULL;
        }
        break;
    case GL_VAL_ARRAY:
        if ((*val)->val != NULL) {
            gl_value_array_t *arr = (*val)->val;
            free(arr->data);
            free(arr);
            (*val)->val = NULL;
        }
        break;
    case GL_VAL_VECTOR:
        if ((*val)->val != NULL) {
            gl_value_vector_t *vec = (*val)->val;
            free(vec->data);
            free(vec);
            (*val)->val = NULL;
        }
        break;
    case GL_VAL_HASHMAP:
        if ((*val)->val != NULL) {
            gl_value_hashmap_t *map = (*val)->val;
            gl_value_hashmap_destroy(map);
            free(map);
            (*val)->val = NULL;
        }
        break;
    case GL_VAL_FILE:
        if ((*val)->val != NULL) {
            gl_file_t *file = gl_value_get_file(*val);
            if (--file->ref_count <= 0) {
                if (file->is_open && file->handle && file->handle != stdin &&
                    file->handle != stdout && file->handle != stderr) {
                    fclose(file->handle);
                    file->is_open = 0;
                }
                free(file->name);
                file->name = NULL;
                free(file);
            }
            (*val)->val = NULL;
        }
        break;
    case GL_VAL_ENV:
        if ((*val)->val == NULL) {
            break;
        }
        gl_env_destroy((*val)->val);
        (*val)->val = NULL;
        break;
    case GL_VAL_BUILTIN:
    case GL_VAL_SPFORM:
    case GL_VAL_NIL:
        break;
    }
    free(*val);
    *val = NULL;
}

gl_value_t *gl_value_make_specform(gl_special_form_t spform) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_SPFORM;
    res->val = spform;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_env(gl_env_t *env) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_ENV;
    res->val = env;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_array(size_t size) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_ARRAY;
    gl_value_array_t *arr = malloc(sizeof(gl_value_array_t));
    gl_value_array_init(arr, size, NULL);
    for (size_t i = 0; i < size; ++i) {
        arr->data[i] = gl_value_make_nil();
    }
    res->val = arr;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_array_from(gl_value_array_t *arr) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_ARRAY;
    res->val = arr;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_vector(void) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_VECTOR;
    gl_value_vector_t *vec = malloc(sizeof(gl_value_vector_t));
    gl_value_vector_init(vec, NULL);
    res->val = vec;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_vector_from(gl_value_vector_t *vec) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_VECTOR;
    res->val = vec;
    gl_register_value(res);
    return res;
}

gl_value_t *gl_value_make_hashmap(void) {
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_HASHMAP;
    gl_value_hashmap_t *map = malloc(sizeof(gl_value_hashmap_t));
    gl_value_hashmap_init(map, NULL, gl_value_copy);
    res->val = map;
    gl_register_value(res);
    return res;
}

static const char *__gl_typeid_str(gl_value_type_t type) {
    switch (type) {
    case GL_VAL_INT:
        return "int";
    case GL_VAL_BIGNUM:
        return "bignum";
    case GL_VAL_FLOAT:
        return "float";
    case GL_VAL_TYPEID:
        return "typeid";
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
    case GL_VAL_MACRO:
        return "macro";
    case GL_VAL_NIL:
        return "nil";
    case GL_VAL_ARRAY:
        return "array";
    case GL_VAL_VECTOR:
        return "vector";
    case GL_VAL_FILE:
        return "file";
    case GL_VAL_HASHMAP:
        return "hashmap";
    case GL_VAL_ENV:
        assert(0 && "UNREACHABLE");
        return "environment";
    }
    return "unknown";
}

// Textual representation used by print/write. Strings and symbols are emitted
// verbatim; improper lists use dotted-pair notation.
// Floats print with the shortest form that keeps 15 significant digits, so
// 1.5 stays 1.5 instead of 1.500000, and an integral value keeps its type
// visible as 1.0. Very large or small magnitudes still use exponent notation.
// Output sink: either a stream or a growing in-memory buffer. Rendering to a
// buffer used to go through a temporary file on Windows, so every to-string
// call paid for disk I/O.
typedef struct {
    FILE *file;
    char *buf;
    size_t len;
    size_t cap;
} gl_out_t;

static void __gl_out_text(gl_out_t *out, const char *text, size_t len) {
    if (out->file) {
        fwrite(text, 1, len, out->file);
        return;
    }
    if (out->len + len + 1 > out->cap) {
        size_t cap = out->cap == 0 ? 64 : out->cap;
        while (cap < out->len + len + 1) {
            cap *= 2;
        }
        char *grown = realloc(out->buf, cap);
        if (grown == NULL) {
            return;
        }
        out->buf = grown;
        out->cap = cap;
    }
    memcpy(out->buf + out->len, text, len);
    out->len += len;
    out->buf[out->len] = '\0';
}

// Small typed writers instead of one printf-style sink: every format string is
// static at the call site, so no va_list has to travel through the printer.
// Numbers go through a fixed stack buffer, which is more than enough for an
// int64 or a size_t (24 characters at most).
#define GL_OUT_NUM_MAX 32

static void __gl_out_int64(gl_out_t *out, int64_t num) {
    char buf[GL_OUT_NUM_MAX];
    int len = snprintf(buf, sizeof(buf), "%" PRId64, num);
    if (len > 0 && (size_t)len < sizeof(buf)) {
        __gl_out_text(out, buf, (size_t)len);
    }
}

static void __gl_out_size(gl_out_t *out, size_t num) {
    char buf[GL_OUT_NUM_MAX];
    int len = snprintf(buf, sizeof(buf), "%zu", num);
    if (len > 0 && (size_t)len < sizeof(buf)) {
        __gl_out_text(out, buf, (size_t)len);
    }
}

static void __gl_out_cstr(gl_out_t *out, const char *text) {
    if (text == NULL) {
        return;
    }
    __gl_out_text(out, text, strlen(text));
}

static void __gl_fprint_float(gl_out_t *out, long double num) {
    char buf[64];

    // Non-finite values have a library-dependent spelling (for example "-nan"
    // when the NaN sign bit is set), so print the documented canonical forms.
    if (isnan(num)) {
        __gl_out_cstr(out, "nan");
        return;
    }
    if (isinf(num)) {
        __gl_out_cstr(out, num < 0 ? "-inf" : "inf");
        return;
    }

    snprintf(buf, sizeof(buf), "%.15Lg", num);
    // A finite value without a fractional part gets a ".0" suffix so it still
    // reads back as a float.
    if (strpbrk(buf, ".eE") == NULL) {
        size_t len = strlen(buf);
        snprintf(buf + len, sizeof(buf) - len, ".0");
    }
    __gl_out_cstr(out, buf);
}

static void __gl_fprint(gl_out_t *out, gl_value_t *val, gl_walk_t *walk);

void gl_value_fprint(FILE *file, gl_value_t *val) {
    gl_walk_t walk = {0};
    gl_out_t out = {.file = file};
    __gl_fprint(&out, val, &walk);
}

static void __gl_fprint(gl_out_t *out, gl_value_t *val, gl_walk_t *walk) {
    if (!val) {
        return;
    }
    switch (val->type) {
    case GL_VAL_INT:
        __gl_out_int64(out, *(int64_t *)val->val);
        break;
    case GL_VAL_BIGNUM: {
        char *text = gl_bignum_to_string(val->val);
        __gl_out_cstr(out, text);
        free(text);
        break;
    }
    case GL_VAL_FLOAT:
        __gl_fprint_float(out, *(long double *)val->val);
        break;
    case GL_VAL_TYPEID:
        __gl_out_cstr(out, __gl_typeid_str(*(gl_value_type_t *)val->val));
        break;
    case GL_VAL_STRING:
    case GL_VAL_SYMBOL:
        __gl_out_cstr(out, (char *)val->val);
        break;
    case GL_VAL_NIL:
        __gl_out_cstr(out, "nil");
        break;
    case GL_VAL_BUILTIN:
        __gl_out_cstr(out, "#<builtin>");
        break;
    case GL_VAL_FUNCTION: {
        gl_function_t *func = val->val;
        __gl_out_cstr(out, "#<function ");
        __gl_out_cstr(out, func && func->name ? func->name : "anonymous");
        __gl_out_cstr(out, ">");
        break;
    }
    case GL_VAL_SPFORM:
        __gl_out_cstr(out, "#<special-form>");
        break;
    case GL_VAL_ENV:
        __gl_out_cstr(out, "#<environment>");
        break;
    case GL_VAL_MACRO: {
        gl_function_t *macro = val->val;
        __gl_out_cstr(out, "#<macro ");
        __gl_out_cstr(out, macro && macro->name ? macro->name : "anonymous");
        __gl_out_cstr(out, ">");
        break;
    }
    case GL_VAL_CONS: {
        if (walk->depth >= GL_MAX_VALUE_DEPTH) {
            __gl_out_cstr(out, "...");
            break;
        }
        if (!__gl_walk_enter(walk, val)) {
            __gl_out_cstr(out, "#<cycle>");
            break;
        }
        __gl_out_cstr(out, "(");
        gl_value_t *cur = val;
        gl_value_t *slow = val;
        size_t steps = 0, span = 1;
        int first = 1;
        while (cur && cur->type == GL_VAL_CONS) {
            // Brent's cycle check also catches cycles starting inside the spine.
            if (steps > 0 && cur == slow) {
                __gl_out_cstr(out, " . #<cycle>");
                cur = NULL;
                break;
            }
            if (steps == span) {
                slow = cur;
                steps = 0;
                if (span <= SIZE_MAX / 2) {
                    span *= 2;
                }
            }
            ++steps;
            if (!first) {
                __gl_out_cstr(out, " ");
            }
            first = 0;
            gl_value_cons_t *cons = cur->val;
            __gl_fprint(out, cons->car, walk);
            cur = cons->cdr;
        }
        if (cur && cur->type != GL_VAL_NIL) {
            __gl_out_cstr(out, " . ");
            __gl_fprint(out, cur, walk);
        }
        __gl_out_cstr(out, ")");
        __gl_walk_leave(walk);
        break;
    }
    case GL_VAL_ARRAY: {
        if (walk->depth >= GL_MAX_VALUE_DEPTH) {
            __gl_out_cstr(out, "...");
            break;
        }
        if (!__gl_walk_enter(walk, val)) {
            __gl_out_cstr(out, "#<cycle>");
            break;
        }
        __gl_out_cstr(out, "[");
        gl_value_array_t *arr = val->val;
        if (arr && arr->size > 0) {
            for (size_t i = 0; i < arr->size; ++i) {
                __gl_fprint(out, arr->data[i], walk);
                if (i + 1 < arr->size) {
                    __gl_out_cstr(out, " ");
                }
            }
        }
        __gl_out_cstr(out, "]");
        __gl_walk_leave(walk);
        break;
    }
    case GL_VAL_VECTOR: {
        if (walk->depth >= GL_MAX_VALUE_DEPTH) {
            __gl_out_cstr(out, "...");
            break;
        }
        if (!__gl_walk_enter(walk, val)) {
            __gl_out_cstr(out, "#<cycle>");
            break;
        }
        __gl_out_cstr(out, "{");
        gl_value_vector_t *vec = val->val;
        if (vec && vec->size > 0) {
            for (size_t i = 0; i < vec->size; ++i) {
                __gl_fprint(out, *gl_value_vector_at(vec, i), walk);
                if (i + 1 < vec->size) {
                    __gl_out_cstr(out, " ");
                }
            }
        }
        __gl_out_cstr(out, "}");
        __gl_walk_leave(walk);
        break;
    }
    case GL_VAL_HASHMAP: {
        gl_value_hashmap_t *map = val->val;
        __gl_out_cstr(out, "#hashmap(");
        __gl_out_size(out, map ? map->size : 0);
        __gl_out_cstr(out, ")");
        break;
    }
    case GL_VAL_FILE: {
        gl_file_t *f = gl_value_get_file(val);
        __gl_out_cstr(out, "#<file ");
        __gl_out_cstr(out, f->name ? f->name : "unnamed");
        __gl_out_cstr(out, f->is_open ? " open" : " closed");
        __gl_out_cstr(out, ">");
        break;
    }
    }
}
void gl_value_print(gl_value_t *val) { gl_value_fprint(stdout, val); }
char *gl_value_to_string(gl_value_t *val) {
    gl_walk_t walk = {0};
    gl_out_t out = {0};
    __gl_fprint(&out, val, &walk);
    if (out.buf == NULL) {
        return strdup("");
    }
    return out.buf;
}

int64_t gl_value_get_int(gl_value_t *val) {
    if (val->type == GL_VAL_FLOAT) {
        return (int64_t)gl_value_get_float(val);
    }
    assert(val->type == GL_VAL_INT);
    return *(int64_t *)val->val;
}

gl_bignum_t *gl_value_get_bignum(gl_value_t *val) {
    assert(val->type == GL_VAL_BIGNUM);
    return val->val;
}

long double gl_value_get_float(gl_value_t *val) {
    if (val->type == GL_VAL_INT) {
        return (long double)gl_value_get_int(val);
    }
    if (val->type == GL_VAL_BIGNUM) {
        return gl_bignum_to_float(val->val);
    }
    assert(val->type == GL_VAL_FLOAT);
    return *(long double *)val->val;
}
char *gl_value_get_symbol(gl_value_t *val) {
    assert(val->type == GL_VAL_SYMBOL);
    return val->val;
}
char *gl_value_get_string(gl_value_t *val) {
    assert(val->type == GL_VAL_STRING);
    return val->val;
}
gl_value_cons_t *gl_value_get_cons(gl_value_t *val) {
    assert(val->type == GL_VAL_CONS);
    return val->val;
}
gl_value_array_t *gl_value_get_array(gl_value_t *val) {
    assert(val->type == GL_VAL_ARRAY);
    return val->val;
}
gl_value_vector_t *gl_value_get_vector(gl_value_t *val) {
    assert(val->type == GL_VAL_VECTOR);
    return val->val;
}
gl_value_hashmap_t *gl_value_get_hashmap(gl_value_t *val) {
    assert(val->type == GL_VAL_HASHMAP);
    return val->val;
}
gl_value_type_t gl_value_get_typeid(gl_value_t *val) {
    assert(val->type == GL_VAL_TYPEID);
    return *(gl_value_type_t *)val->val;
}
gl_file_t *gl_value_get_file(gl_value_t *val) {
    assert(val->type == GL_VAL_FILE);
    return val->val;
}

gl_builtin_t gl_value_get_builtin(gl_value_t *val) {
    assert(val->type == GL_VAL_BUILTIN);
    return val->val;
}
gl_function_t *gl_value_get_function(gl_value_t *val) {
    assert(val->type == GL_VAL_FUNCTION);
    return val->val;
}

gl_function_t *gl_value_get_macro(gl_value_t *val) {
    assert(val->type == GL_VAL_MACRO);
    return val->val;
}
gl_special_form_t gl_value_get_specform(gl_value_t *val) {
    assert(val->type == GL_VAL_SPFORM);
    return val->val;
}
int gl_value_get_bool(gl_value_t *val) {
    // Everything except NIL is interpreted as true
    if (val->type != GL_VAL_NIL) {
        return 1;
    }
    return 0;
}
void gl_value_set_int(gl_value_t *val, int64_t num) {
    if (val->type != GL_VAL_INT) {
        val->type = GL_VAL_INT;
    }
    *(int64_t *)val->val = num;
}
void gl_value_set_float(gl_value_t *val, long double num) {
    if (val->type != GL_VAL_FLOAT) {
        val->type = GL_VAL_FLOAT;
    }
    *(long double *)val->val = num;
}
void gl_value_set_symbol(gl_value_t *val, char *sym) {
    if (val->type != GL_VAL_SYMBOL) {
        val->type = GL_VAL_SYMBOL;
    }
    val->val = strdup(sym);
}
void gl_value_set_builtin(gl_value_t *val, gl_builtin_t builtin) {
    if (val->type != GL_VAL_BUILTIN) {
        val->type = GL_VAL_BUILTIN;
    }
    val->val = builtin;
}
void gl_value_set_function(gl_value_t *val, gl_function_t *func) {
    if (val->type != GL_VAL_FUNCTION) {
        val->type = GL_VAL_FUNCTION;
    }
    val->val = func;
}
void gl_value_set_specform(gl_value_t *val, gl_special_form_t specform) {
    if (val->type != GL_VAL_SPFORM) {
        val->type = GL_VAL_SPFORM;
    }
    val->val = specform;
}

static int __gl_value_is_number(gl_value_t *val) {
    return val->type == GL_VAL_INT || val->type == GL_VAL_BIGNUM || val->type == GL_VAL_FLOAT;
}

// A total order over numbers. IEEE leaves NaN unordered, which would make
// sort depend on the input order, so NaN sorts after every other number and
// compares equal to itself; the comparison builtins keep the IEEE meaning.
static int __gl_compare_ld(long double lhs, long double rhs) {
    int lhs_nan = isnan(lhs);
    int rhs_nan = isnan(rhs);
    if (lhs_nan || rhs_nan) {
        return lhs_nan == rhs_nan ? 0 : (lhs_nan ? 1 : -1);
    }
    if (lhs == rhs) {
        return 0;
    }
    return lhs > rhs ? 1 : -1;
}

// Compares two non-negative decimal strings.
static int __gl_compare_decimal(const char *lhs, const char *rhs) {
    while (*lhs == '0' && lhs[1] != '\0') {
        ++lhs;
    }
    while (*rhs == '0' && rhs[1] != '\0') {
        ++rhs;
    }

    size_t lhs_len = strlen(lhs);
    size_t rhs_len = strlen(rhs);
    if (lhs_len != rhs_len) {
        return lhs_len < rhs_len ? -1 : 1;
    }
    int cmp = strcmp(lhs, rhs);
    return cmp < 0 ? -1 : (cmp > 0 ? 1 : 0);
}

// Compares a bignum with a float exactly. Converting the bignum to a float
// would round it (2^100 + 1 becomes 2^100) and could even make it equal to an
// infinity.
static int __gl_value_compare_bignum_float(const gl_bignum_t *bignum, long double num) {
    if (isnan(num)) {
        return -1;
    }
    if (isinf(num)) {
        return num > 0 ? -1 : 1;
    }

    long double integral = floorl(num);
    long double fraction = num - integral;

    int bignum_negative = bignum->sign < 0;
    int num_negative = integral < 0;
    if (bignum_negative != num_negative) {
        return bignum_negative ? -1 : 1;
    }

    char *bignum_text = gl_bignum_to_string(bignum);
    const char *bignum_digits = bignum_text[0] == '-' ? bignum_text + 1 : bignum_text;

    // The integral part prints exactly, so the comparison is exact even when
    // it is far beyond the range of any integer type.
    int needed = snprintf(NULL, 0, "%.0Lf", fabsl(integral));
    char *int_text = malloc((size_t)needed + 1);
    snprintf(int_text, (size_t)needed + 1, "%.0Lf", fabsl(integral));

    int cmp = __gl_compare_decimal(bignum_digits, int_text);
    free(bignum_text);
    free(int_text);

    if (bignum_negative) {
        cmp = -cmp;
    }
    if (cmp != 0) {
        return cmp;
    }
    // Equal integral parts: the fraction puts the float above the bignum.
    return fraction > 0 ? -1 : 0;
}

// Compares an int64 with a finite float exactly. Converting the int to long
// double rounds it when the mantissa is narrower (2^53 + 1 becomes 2^53 on
// platforms where long double is double).
static int __gl_value_compare_int_float(int64_t integer, long double num) {
    if (isnan(num)) {
        return -1;
    }
    if (isinf(num)) {
        return num > 0 ? -1 : 1;
    }

    long double integral = floorl(num);
    long double fraction = num - integral;

    if (integral >= 9223372036854775808.0) {
        return -1;
    }
    if (integral < -9223372036854775808.0) {
        return 1;
    }

    int64_t int_part = (int64_t)integral;
    if (integer != int_part) {
        return integer < int_part ? -1 : 1;
    }
    return fraction > 0 ? -1 : 0;
}

static int __gl_value_compare_numbers(gl_value_t *lhs, gl_value_t *rhs) {
    if (lhs->type == GL_VAL_BIGNUM) {
        if (rhs->type == GL_VAL_BIGNUM) {
            return gl_bignum_compare(lhs->val, rhs->val);
        }
        if (rhs->type == GL_VAL_INT) {
            return gl_bignum_compare_int(lhs->val, gl_value_get_int(rhs));
        }
        return __gl_value_compare_bignum_float(lhs->val, gl_value_get_float(rhs));
    }
    if (rhs->type == GL_VAL_BIGNUM) {
        if (lhs->type == GL_VAL_INT) {
            return -gl_bignum_compare_int(rhs->val, gl_value_get_int(lhs));
        }
        return -__gl_value_compare_bignum_float(rhs->val, gl_value_get_float(lhs));
    }
    if (lhs->type == GL_VAL_INT && rhs->type == GL_VAL_INT) {
        int64_t lhs_val = gl_value_get_int(lhs);
        int64_t rhs_val = gl_value_get_int(rhs);
        return lhs_val == rhs_val ? 0 : (lhs_val > rhs_val ? 1 : -1);
    }
    if (lhs->type == GL_VAL_INT && rhs->type == GL_VAL_FLOAT) {
        return __gl_value_compare_int_float(gl_value_get_int(lhs), gl_value_get_float(rhs));
    }
    if (lhs->type == GL_VAL_FLOAT && rhs->type == GL_VAL_INT) {
        return -__gl_value_compare_int_float(gl_value_get_int(rhs), gl_value_get_float(lhs));
    }
    return __gl_compare_ld(gl_value_get_float(lhs), gl_value_get_float(rhs));
}

// Structural equality: numbers by value (mixed int/float allowed), symbols and
// strings by content, collections element-wise; hash maps only by identity.
// Ranks every value kind so that a comparison of different kinds is a total
// order: without it, (< a b) and (> b a) could both be false for a and b of
// different types, and sort would depend on the input order.
static int __gl_type_rank(gl_value_type_t type) {
    switch (type) {
    case GL_VAL_INT:
    case GL_VAL_BIGNUM:
    case GL_VAL_FLOAT:
        return 0;
    case GL_VAL_NIL:
        return 1;
    case GL_VAL_SYMBOL:
        return 2;
    case GL_VAL_STRING:
        return 3;
    case GL_VAL_TYPEID:
        return 4;
    case GL_VAL_CONS:
        return 5;
    case GL_VAL_ARRAY:
        return 6;
    case GL_VAL_VECTOR:
        return 7;
    case GL_VAL_HASHMAP:
        return 8;
    case GL_VAL_FUNCTION:
        return 9;
    case GL_VAL_BUILTIN:
        return 10;
    case GL_VAL_SPFORM:
        return 11;
    case GL_VAL_MACRO:
        return 12;
    case GL_VAL_ENV:
        return 13;
    case GL_VAL_FILE:
        return 14;
    }
    return 15;
}

static int __gl_value_compare_atom(gl_value_t *lhs, gl_value_t *rhs) {
    if (lhs == rhs) {
        return 0;
    }
    int lhs_rank = __gl_type_rank(lhs->type);
    int rhs_rank = __gl_type_rank(rhs->type);
    if (lhs_rank != rhs_rank) {
        return lhs_rank < rhs_rank ? -1 : 1;
    }
    if (__gl_value_is_number(lhs)) {
        return __gl_value_compare_numbers(lhs, rhs);
    }
    if (lhs->type == GL_VAL_TYPEID) {
        gl_value_type_t ltype = *(gl_value_type_t *)lhs->val;
        gl_value_type_t rtype = *(gl_value_type_t *)rhs->val;
        return ltype == rtype ? 0 : (ltype < rtype ? -1 : 1);
    }
    if (lhs->type == GL_VAL_SYMBOL || lhs->type == GL_VAL_STRING) {
        return strcmp(lhs->val, rhs->val);
    }
    if (lhs->type == GL_VAL_NIL) {
        return 0;
    }
    if (lhs->type == GL_VAL_FUNCTION || lhs->type == GL_VAL_MACRO) {
        gl_function_t *f1 = lhs->val;
        gl_function_t *f2 = rhs->val;
        if (f1 == f2) {
            return 0;
        }
        if (f1->name && f2->name) {
            return strcmp(f1->name, f2->name);
        }
        if ((f1->name != NULL) != (f2->name != NULL)) {
            return f1->name ? -1 : 1;
        }
        return (uintptr_t)f1 < (uintptr_t)f2 ? -1 : 1;
    }
    if (lhs->type == GL_VAL_BUILTIN || lhs->type == GL_VAL_SPFORM) {
        if (lhs->val == rhs->val) {
            return 0;
        }
        return (uintptr_t)lhs->val < (uintptr_t)rhs->val ? -1 : 1;
    }
    // Hash maps, environments and files compare by identity.
    return (uintptr_t)lhs < (uintptr_t)rhs ? -1 : 1;
}

typedef struct {
    gl_value_t *lhs;
    gl_value_t *rhs;
    size_t index;
    size_t count;
    size_t cycles;
} gl_compare_frame_t;

VECTOR_DECLARE_DEFINE(gl_compare_frame_t, __gl_compare_stack)

static gl_value_t *__gl_compare_child(gl_value_t *val, size_t index) {
    if (val->type == GL_VAL_CONS) {
        gl_value_cons_t *cons = val->val;
        return index == 0 ? cons->car : cons->cdr;
    }
    if (val->type == GL_VAL_ARRAY) {
        return gl_value_get_array(val)->data[index];
    }
    return gl_value_get_vector(val)->data[index];
}

static gl_value_t *__gl_cons_next(gl_value_t *val) {
    return val && val->type == GL_VAL_CONS ? gl_value_get_cons(val)->cdr : NULL;
}

int gl_value_compare(gl_value_t *lhs, gl_value_t *rhs) {
    __gl_compare_stack_t stack = {0};
    __gl_value_index_t left = {0}, right = {0}, equal = {0};
    size_t cycles = 0;
    int cmp = 0;

    if (lhs == rhs) {
        return 0;
    }
    lhs = lhs ? lhs : gl_value_make_nil();
    rhs = rhs ? rhs : gl_value_make_nil();
    if (lhs->type == GL_VAL_CONS && rhs->type == GL_VAL_CONS) {
        gl_value_t *a = lhs, *b = rhs, *fast_a = lhs, *fast_b = rhs;
        int flat = 1;
        while (a && b && a->type == GL_VAL_CONS && b->type == GL_VAL_CONS) {
            gl_value_cons_t *l = a->val, *r = b->val;
            if (__gl_value_is_container(l->car) || __gl_value_is_container(r->car)) {
                flat = 0;
                break;
            }
            cmp = __gl_value_compare_atom(l->car ? l->car : gl_value_make_nil(),
                                          r->car ? r->car : gl_value_make_nil());
            if (cmp != 0) {
                return cmp;
            }
            a = l->cdr;
            b = r->cdr;
            fast_a = __gl_cons_next(__gl_cons_next(fast_a));
            fast_b = __gl_cons_next(__gl_cons_next(fast_b));
            // Floyd detects a cycle before the first repeated cell is compared.
            if ((a && a->type == GL_VAL_CONS && a == fast_a) ||
                (b && b->type == GL_VAL_CONS && b == fast_b)) {
                flat = 0;
                break;
            }
        }
        if (flat && !__gl_value_is_container(a) && !__gl_value_is_container(b)) {
            return __gl_value_compare_atom(a ? a : gl_value_make_nil(),
                                           b ? b : gl_value_make_nil());
        }
    } else if (lhs->type == rhs->type &&
               (lhs->type == GL_VAL_ARRAY || lhs->type == GL_VAL_VECTOR)) {
        size_t a = lhs->type == GL_VAL_ARRAY ? gl_value_get_array(lhs)->size
                                             : gl_value_get_vector(lhs)->size;
        size_t b = rhs->type == GL_VAL_ARRAY ? gl_value_get_array(rhs)->size
                                             : gl_value_get_vector(rhs)->size;
        if (a != b) {
            return a < b ? -1 : 1;
        }
        size_t i = 0;
        for (; i < a; ++i) {
            gl_value_t *l = __gl_compare_child(lhs, i), *r = __gl_compare_child(rhs, i);
            if (__gl_value_is_container(l) || __gl_value_is_container(r)) {
                break;
            }
            cmp = __gl_value_compare_atom(l ? l : gl_value_make_nil(), r ? r : gl_value_make_nil());
            if (cmp != 0) {
                return cmp;
            }
        }
        if (i == a) {
            return 0;
        }
    }
    while (1) {
        lhs = lhs ? lhs : gl_value_make_nil();
        rhs = rhs ? rhs : gl_value_make_nil();
        int container =
            lhs->type == rhs->type &&
            (lhs->type == GL_VAL_CONS || lhs->type == GL_VAL_ARRAY || lhs->type == GL_VAL_VECTOR);
        if (!container) {
            cmp = __gl_value_compare_atom(lhs, rhs);
            if (cmp != 0) {
                break;
            }
        } else {
            char lkey[sizeof(uintptr_t) * 2 + 1], rkey[sizeof(uintptr_t) * 2 + 1];
            char key[sizeof(uintptr_t) * 4 + 2];
            snprintf(lkey, sizeof(lkey), "%" PRIxPTR, (uintptr_t)lhs);
            snprintf(rkey, sizeof(rkey), "%" PRIxPTR, (uintptr_t)rhs);
            snprintf(key, sizeof(key), "%s:%s", lkey, rkey);
            size_t *lpos = __gl_value_index_get(&left, lkey);
            size_t *rpos = __gl_value_index_get(&right, rkey);
            // Backreferences precede expanded containers and order by their
            // target depth, then identity. This is a finite lexicographic order.
            if (lpos || rpos) {
                if (!lpos || !rpos) {
                    cmp = lpos ? -1 : 1;
                } else if (*lpos != *rpos) {
                    cmp = *lpos < *rpos ? -1 : 1;
                } else if (lhs != rhs) {
                    cmp = (uintptr_t)lhs < (uintptr_t)rhs ? -1 : 1;
                }
                if (cmp != 0) {
                    break;
                }
                ++cycles;
            } else if (__gl_value_index_get(&equal, key) == NULL) {
                size_t count = 2;
                if (lhs->type == GL_VAL_ARRAY || lhs->type == GL_VAL_VECTOR) {
                    size_t a = lhs->type == GL_VAL_ARRAY ? gl_value_get_array(lhs)->size
                                                         : gl_value_get_vector(lhs)->size;
                    size_t b = rhs->type == GL_VAL_ARRAY ? gl_value_get_array(rhs)->size
                                                         : gl_value_get_vector(rhs)->size;
                    if (a != b) {
                        cmp = a < b ? -1 : 1;
                        break;
                    }
                    count = a;
                }
                __gl_compare_stack_push_back(&stack,
                                             (gl_compare_frame_t){lhs, rhs, 0, count, cycles});
                __gl_value_index_insert(&left, lkey, stack.size);
                __gl_value_index_insert(&right, rkey, stack.size);
            }
        }

        while (stack.size > 0) {
            gl_compare_frame_t *frame = __gl_compare_stack_at(&stack, stack.size - 1);
            if (frame->index < frame->count) {
                lhs = __gl_compare_child(frame->lhs, frame->index);
                rhs = __gl_compare_child(frame->rhs, frame->index++);
                break;
            }
            char lkey[sizeof(uintptr_t) * 2 + 1], rkey[sizeof(uintptr_t) * 2 + 1];
            char key[sizeof(uintptr_t) * 4 + 2];
            snprintf(lkey, sizeof(lkey), "%" PRIxPTR, (uintptr_t)frame->lhs);
            snprintf(rkey, sizeof(rkey), "%" PRIxPTR, (uintptr_t)frame->rhs);
            snprintf(key, sizeof(key), "%s:%s", lkey, rkey);
            // Only acyclic pairs can be reused in a different ancestor path.
            if (frame->cycles == cycles) {
                __gl_value_index_insert(&equal, key, 1);
            }
            __gl_value_index_remove(&left, lkey);
            __gl_value_index_remove(&right, rkey);
            __gl_compare_stack_pop_back(&stack);
        }
        if (stack.size == 0) {
            break;
        }
    }
    __gl_compare_stack_destroy(&stack);
    __gl_value_index_destroy(&left);
    __gl_value_index_destroy(&right);
    __gl_value_index_destroy(&equal);
    return cmp;
}
