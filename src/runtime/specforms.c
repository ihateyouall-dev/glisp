/**
 * @file specforms.c
 * @brief Special forms: control flow, binding, definitions, and pragmas.
 */

#include "specforms.h"

#include "ast.h"
#include "callstack.h"
#include "diagnostics.h"
#include "eval.h"
#include "memory.h"
#include "pragma.h"
#include "runtime/env.h"
#include "runtime/value.h"
#include "syntax.h"

#include <stdio.h>
#include <string.h>

#ifdef _MSC_VER
#include "utils/strdup.h"
#endif

static void __emit_syntax_error(gl_location_t loc, const char *msg) {
    gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, loc, (char *)msg));
}

static int __gl_check_acyclic_list(gl_ast_node_t *list, gl_location_t loc, const char *form) {
    gl_ast_node_t *slow = list;
    gl_ast_node_t *fast = list;
    while (fast != NULL && fast->type == GL_AST_CONS) {
        fast = fast->value.cons.cdr;
        if (fast == NULL || fast->type != GL_AST_CONS) {
            break;
        }
        fast = fast->value.cons.cdr;
        slow = slow->value.cons.cdr;
        if (slow == fast) {
            char buf[128];
            snprintf(buf, sizeof(buf), "%s requires an acyclic list", form);
            __emit_syntax_error(slow->location, buf);
            return 0;
        }
    }
    (void)loc;
    return 1;
}

static int __gl_check_proper_list(gl_ast_node_t *list, gl_location_t loc, const char *form) {
    if (!__gl_check_acyclic_list(list, loc, form)) {
        return 0;
    }

    while (list != NULL && list->type == GL_AST_CONS) {
        list = list->value.cons.cdr;
    }
    if (list != NULL && list->type == GL_AST_NIL) {
        return 1;
    }

    char buf[128];
    snprintf(buf, sizeof(buf), "%s requires a proper list", form);
    __emit_syntax_error(list != NULL ? list->location : loc, buf);
    return 0;
}

// Only the selected branch is evaluated; without an alternate the result is nil.
GL_SPECIAL_FORM(if) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0}, "if requires a condition");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "if")) {
        return NULL;
    }

    gl_ast_node_t *condition = gl_ast_cons_nth_car(args, 0);
    gl_value_t *condition_val = gl_eval(condition);
    if (condition_val == NULL) {
        return NULL;
    }

    // Without a consequent the form evaluates to nil, matching the
    // documented rule for an if without an alternate and the tail path.
    if (args->value.cons.cdr->type == GL_AST_NIL) {
        return gl_value_make_nil();
    }
    gl_ast_node_t *if_true = gl_ast_cons_nth_car(args, 1);
    gl_ast_node_t *if_false = gl_ast_cons_nth_cdr(args, 1);

    if (gl_value_get_bool(condition_val)) {
        return gl_eval(if_true);
    } else {
        gl_value_t *res = gl_value_make_nil();
        while (if_false->type != GL_AST_NIL) {
            res = gl_eval(gl_ast_cons_nth_car(if_false, 0));
            if (res == NULL) {
                return NULL;
            }
            if_false = gl_ast_cons_nth_cdr(if_false, 0);
        }
        return res;
    }
}

// Returns the single operand of a special form, or NULL after reporting an
// error when the operand is missing, extra operands follow it, or the form was
// applied to something that is not an argument list.
static gl_ast_node_t *__gl_single_operand(gl_ast_node_t *args, const char *form) {
    gl_ast_node_t *node = gl_ast_cons_nth_car(args, 0);
    gl_ast_node_t *rest = gl_ast_cons_nth_cdr(args, 0);

    if (node == NULL || rest == NULL || rest->type != GL_AST_NIL) {
        char buf[64];
        // Point at the first extra operand when there is one: that is the token
        // the reader needs to remove.
        gl_location_t loc = args != NULL ? args->location : (gl_location_t){0};
        if (node != NULL && rest != NULL && rest->type == GL_AST_CONS) {
            loc = rest->value.cons.car->location;
        }
        snprintf(buf, sizeof(buf), "%s requires exactly one argument", form);
        __emit_syntax_error(loc, buf);
        return NULL;
    }
    return node;
}

// Grows the temporary parameter buffer. Reallocating through a separate
// variable keeps the original block reachable when the allocator fails.
static gl_function_param_t **__gl_realloc_params(gl_function_param_t **params, size_t capacity) {
    gl_function_param_t **grown = realloc(params, sizeof(gl_function_param_t *) * capacity);
    assert(grown != NULL);
    return grown;
}

static int __gl_param_name_seen(gl_function_param_t **params, size_t count, const char *name) {
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(params[i]->name, name) == 0) {
            return 1;
        }
    }
    return 0;
}

// Parses a lambda list into required, &optional (with defaults), and &rest params.
static gl_function_params_t *__gl_parse_function_params(gl_location_t loc, gl_ast_node_t *params) {
    if (!params || params->type == GL_AST_NIL) {
        gl_function_params_t *func_params = malloc(sizeof(gl_function_params_t));
        gl_function_params_init(func_params, 0, &gl_function_param_free);
        return func_params;
    }

    if (params->type != GL_AST_CONS) {
        __emit_syntax_error(params->location, "Function parameters must be a list");
        return NULL;
    }
    if (!__gl_check_proper_list(params, loc, "Function parameter list")) {
        return NULL;
    }

    size_t capacity = 8;
    size_t count = 0;
    gl_function_param_t **temp = malloc(sizeof(gl_function_param_t *) * capacity);

    typedef enum { PARSE_STATE_REQUIRED, PARSE_STATE_OPTIONAL, PARSE_STATE_REST } parse_state_t;

    parse_state_t state = PARSE_STATE_REQUIRED;
    int saw_rest = 0;

    gl_ast_node_t *curr = params;
    while (curr && curr->type == GL_AST_CONS) {
        gl_ast_node_t *item = curr->value.cons.car;

        if (item->type == GL_AST_SYMBOL && strcmp(item->value.symbol, "&optional") == 0) {
            if (state == PARSE_STATE_OPTIONAL) {
                __emit_syntax_error(item->location, "Duplicate &optional in parameter list");
                goto error;
            }
            if (saw_rest) {
                __emit_syntax_error(item->location, "&optional cannot appear after &rest");
                goto error;
            }
            state = PARSE_STATE_OPTIONAL;
            curr = curr->value.cons.cdr;
            continue;
        }

        if (item->type == GL_AST_SYMBOL && strcmp(item->value.symbol, "&rest") == 0) {
            if (saw_rest) {
                __emit_syntax_error(item->location, "Duplicate &rest in parameter list");
                goto error;
            }
            state = PARSE_STATE_REST;
            saw_rest = 1;
            curr = curr->value.cons.cdr;
            continue;
        }

        if (state == PARSE_STATE_REQUIRED) {
            if (item->type != GL_AST_SYMBOL) {
                __emit_syntax_error(item->location, "Required parameter name must be a symbol");
                goto error;
            }
            if (__gl_param_name_seen(temp, count, item->value.symbol)) {
                __emit_syntax_error(item->location, "Duplicate parameter name");
                goto error;
            }
            if (count == capacity) {
                capacity *= 2;
                temp = __gl_realloc_params(temp, capacity);
            }
            temp[count++] = gl_function_param_make(item->value.symbol, GL_PARAM_REQUIRED, NULL);
        } else if (state == PARSE_STATE_OPTIONAL) {
            if (item->type == GL_AST_SYMBOL) {
                if (__gl_param_name_seen(temp, count, item->value.symbol)) {
                    __emit_syntax_error(item->location, "Duplicate parameter name");
                    goto error;
                }
                if (count == capacity) {
                    capacity *= 2;
                    temp = __gl_realloc_params(temp, capacity);
                }
                temp[count++] = gl_function_param_make(item->value.symbol, GL_PARAM_OPTIONAL, NULL);
            } else if (item->type == GL_AST_CONS) {
                gl_ast_node_t *name_node = item->value.cons.car;
                if (name_node->type != GL_AST_SYMBOL) {
                    __emit_syntax_error(name_node->location,
                                        "Optional parameter name must be a symbol");
                    goto error;
                }
                if (__gl_param_name_seen(temp, count, name_node->value.symbol)) {
                    __emit_syntax_error(name_node->location, "Duplicate parameter name");
                    goto error;
                }
                gl_ast_node_t *rest_spec = item->value.cons.cdr;
                gl_ast_node_t *def_ast = NULL;
                if (rest_spec->type == GL_AST_CONS) {
                    def_ast = gl_ast_copy(rest_spec->value.cons.car);
                    if (rest_spec->value.cons.cdr->type != GL_AST_NIL) {
                        __emit_syntax_error(item->location,
                                            "Bad &optional parameter: expected (name [default])");
                        if (def_ast) {
                            gl_ast_destroy(def_ast);
                        }
                        goto error;
                    }
                } else if (rest_spec->type != GL_AST_NIL) {
                    __emit_syntax_error(item->location, "Bad &optional parameter specification");
                    goto error;
                }
                if (count == capacity) {
                    capacity *= 2;
                    temp = __gl_realloc_params(temp, capacity);
                }
                temp[count++] =
                    gl_function_param_make(name_node->value.symbol, GL_PARAM_OPTIONAL, def_ast);
            } else {
                __emit_syntax_error(item->location,
                                    "Optional parameter must be a symbol or (symbol [default])");
                goto error;
            }
        } else if (state == PARSE_STATE_REST) {
            if (item->type != GL_AST_SYMBOL) {
                __emit_syntax_error(item->location, "&rest parameter name must be a symbol");
                goto error;
            }
            if (__gl_param_name_seen(temp, count, item->value.symbol)) {
                __emit_syntax_error(item->location, "Duplicate parameter name");
                goto error;
            }
            if (curr->value.cons.cdr->type != GL_AST_NIL) {
                __emit_syntax_error(curr->value.cons.cdr->location,
                                    "Only a single variable name allowed after &rest");
                goto error;
            }
            if (count == capacity) {
                capacity *= 2;
                temp = __gl_realloc_params(temp, capacity);
            }
            temp[count++] = gl_function_param_make(item->value.symbol, GL_PARAM_REST, NULL);
        }

        curr = curr->value.cons.cdr;
    }

    if (curr && curr->type != GL_AST_NIL) {
        __emit_syntax_error(curr->location, "Malformed parameter list");
        goto error;
    }

    if (saw_rest && (count == 0 || temp[count - 1]->kind != GL_PARAM_REST)) {
        __emit_syntax_error(loc, "&rest requires a parameter name");
        goto error;
    }

    gl_function_params_t *func_params = malloc(sizeof(gl_function_params_t));
    gl_function_params_init(func_params, count, &gl_function_param_free);
    for (size_t i = 0; i < count; ++i) {
        func_params->data[i] = temp[i];
    }
    free(temp);
    return func_params;

error:
    for (size_t i = 0; i < count; ++i) {
        gl_function_param_free(&temp[i]);
    }
    free(temp);
    return NULL;
}

GL_SPECIAL_FORM(defun) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "defun requires a name and a parameter list");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "defun")) {
        return NULL;
    }

    gl_ast_node_t *name_node = gl_ast_cons_nth_car(args, 0);
    if (!name_node || name_node->type != GL_AST_SYMBOL) {
        __emit_syntax_error(name_node ? name_node->location : args->location,
                            "Function name must be a symbol");
        return NULL;
    }
    const char *name = name_node->value.symbol;

    gl_ast_node_t *params = gl_ast_cons_nth_car(args, 1);
    if (params == NULL) {
        __emit_syntax_error(args->location, "defun requires a parameter list");
        return NULL;
    }
    gl_function_params_t *func_params = __gl_parse_function_params(args->location, params);
    if (params->type != GL_AST_NIL && !func_params) {
        return NULL;
    }

    gl_ast_node_t *tree = gl_ast_cons_nth_cdr(args, 1);
    gl_value_t *res =
        gl_value_make_function(name, gl_ast_copy(tree), func_params, gl_current_env());
    gl_env_set_fun(env, name, res);

    return res;
}

GL_SPECIAL_FORM(defmacro) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "defmacro requires a name and a parameter list");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "defmacro")) {
        return NULL;
    }

    gl_ast_node_t *name_node = gl_ast_cons_nth_car(args, 0);
    if (!name_node || name_node->type != GL_AST_SYMBOL) {
        __emit_syntax_error(name_node ? name_node->location : args->location,
                            "Macro name must be a symbol");
        return NULL;
    }
    const char *name = name_node->value.symbol;

    gl_ast_node_t *params = gl_ast_cons_nth_car(args, 1);
    if (params == NULL) {
        __emit_syntax_error(args->location, "defmacro requires a parameter list");
        return NULL;
    }
    gl_function_params_t *func_params = __gl_parse_function_params(args->location, params);
    if (params->type != GL_AST_NIL && !func_params) {
        return NULL;
    }

    gl_ast_node_t *tree = gl_ast_cons_nth_cdr(args, 1);
    gl_value_t *res = gl_value_make_macro(name, gl_ast_copy(tree), func_params, gl_current_env());
    gl_env_set_fun(env, name, res);

    return res;
}

GL_SPECIAL_FORM(lambda) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "lambda requires a parameter list");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "lambda")) {
        return NULL;
    }

    gl_ast_node_t *params = gl_ast_cons_nth_car(args, 0);
    gl_function_params_t *func_params = __gl_parse_function_params(args->location, params);
    if (params->type != GL_AST_NIL && !func_params) {
        return NULL;
    }

    gl_ast_node_t *tree = gl_ast_cons_nth_cdr(args, 0);
    // An anonymous function has no name: two distinct lambdas must not compare
    // equal just because they print the same label.
    gl_value_t *res =
        gl_value_make_function(NULL, gl_ast_copy(tree), func_params, gl_current_env());

    return res;
}

GL_SPECIAL_FORM(set) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "set requires a variable name and a value");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "set")) {
        return NULL;
    }

    gl_ast_node_t *name_node = gl_ast_cons_nth_car(args, 0);
    if (!name_node || name_node->type != GL_AST_SYMBOL) {
        __emit_syntax_error(name_node ? name_node->location : args->location,
                            "Variable name in set must be a symbol");
        return NULL;
    }
    const char *var_name = name_node->value.symbol;
    uint64_t name_hash = gl_ast_symbol_hash(name_node);

    if (gl_env_is_const_hashed(env, var_name, name_hash)) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Cannot modify constant '%s'", var_name);
        __emit_syntax_error(name_node->location, buf);
        return NULL;
    }

    gl_ast_node_t *rest = gl_ast_cons_nth_cdr(args, 0);
    gl_ast_node_t *value_form = rest && rest->type == GL_AST_CONS ? rest->value.cons.car : NULL;
    if (value_form == NULL) {
        __emit_syntax_error(args->location, "set requires a value");
        return NULL;
    }
    if (rest->value.cons.cdr->type != GL_AST_NIL) {
        __emit_syntax_error(rest->value.cons.cdr->location,
                            "set takes exactly a variable name and one value");
        return NULL;
    }
    gl_value_t *var_value = gl_eval(value_form);
    if (var_value == NULL) {
        return NULL;
    }

    // Find the nearest environment where var_name is bound
    gl_env_t *target_env = env;
    while (target_env != NULL) {
        if (gl_env_has_local_var_hashed(target_env, var_name, name_hash)) {
            break;
        }
        target_env = target_env->parent ? (gl_env_t *)target_env->parent->val : NULL;
    }
    if (target_env == NULL) {
        target_env = env;
    }

    gl_env_set_var(target_env, var_name, var_value);

    return var_value;
}

GL_SPECIAL_FORM(set_global) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "set-global requires a variable name and a value");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "set-global")) {
        return NULL;
    }

    gl_ast_node_t *name_node = gl_ast_cons_nth_car(args, 0);
    if (!name_node || name_node->type != GL_AST_SYMBOL) {
        __emit_syntax_error(name_node ? name_node->location : args->location,
                            "Variable name in set-global must be a symbol");
        return NULL;
    }
    const char *var_name = name_node->value.symbol;
    uint64_t name_hash = gl_ast_symbol_hash(name_node);

    gl_ast_node_t *rest = gl_ast_cons_nth_cdr(args, 0);
    gl_ast_node_t *value_form = rest && rest->type == GL_AST_CONS ? rest->value.cons.car : NULL;
    if (value_form == NULL) {
        __emit_syntax_error(args->location, "set-global requires a variable name and a value");
        return NULL;
    }
    if (rest->value.cons.cdr->type != GL_AST_NIL) {
        __emit_syntax_error(rest->value.cons.cdr->location,
                            "set-global takes exactly a variable name and one value");
        return NULL;
    }

    // The write targets the outermost frame, so only that frame's constant
    // protection applies: a shadowing local binding must neither grant write
    // access to a global constant nor hide it.
    gl_env_t *global_env = env;
    while (global_env->parent != NULL) {
        global_env = (gl_env_t *)global_env->parent->val;
    }
    if (gl_env_is_const_hashed(global_env, var_name, name_hash)) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Cannot modify constant '%s'", var_name);
        __emit_syntax_error(name_node->location, buf);
        return NULL;
    }

    gl_value_t *var_value = gl_eval(value_form);
    if (var_value == NULL) {
        return NULL;
    }

    gl_env_set_var(global_env, var_name, var_value);

    return var_value;
}

GL_SPECIAL_FORM(progn) {
    if (args == NULL || args->type == GL_AST_NIL) {
        return gl_value_make_nil();
    }
    if (!__gl_check_proper_list(args, args->location, "progn")) {
        return NULL;
    }

    gl_ast_node_t *current = args;
    gl_value_t *res = gl_value_make_nil();

    while (current->type != GL_AST_NIL) {
        res = gl_eval(current->value.cons.car);
        if (res == NULL) {
            return NULL;
        }
        current = current->value.cons.cdr;
    }
    return res;
}

GL_SPECIAL_FORM(while) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "while requires a condition");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "while")) {
        return NULL;
    }

    gl_ast_node_t *condition = gl_ast_cons_nth_car(args, 0);
    gl_value_t *condition_val = gl_eval(condition);
    if (condition_val == NULL) {
        return NULL;
    }

    gl_ast_node_t *body = gl_ast_cons_nth_cdr(args, 0);

    // The condition value lives only in this C local while the body runs, and
    // the collector does not scan the C stack, so it is rooted explicitly.
    size_t root_mark = gl_gc_root_mark();
    gl_gc_push_root(condition_val);

    // A failing body ends the loop: continuing would re-report the same error
    // for every iteration, and would never stop when the condition depends on
    // a form that already failed.
    while (gl_value_get_bool(condition_val)) {
        if (gl_specform_progn(env, body) == NULL) {
            gl_gc_roots_release(root_mark);
            return NULL;
        }
        gl_gc_roots_release(root_mark);
        condition_val = gl_eval(condition);
        if (condition_val == NULL) {
            return NULL;
        }
        gl_gc_push_root(condition_val);
    }
    gl_gc_roots_release(root_mark);
    return gl_value_make_nil();
}

GL_SPECIAL_FORM(quote) {
    gl_ast_node_t *node = __gl_single_operand(args, "quote");
    if (node == NULL) {
        return NULL;
    }

    // Literals convert without evaluation: quoting an array or a vector keeps
    // its elements as written.
    return gl_value_from_ast(node);
}

// --- quasiquote -----------------------------------------------------------

typedef struct {
    gl_value_t **data;
    size_t size;
    size_t capacity;
} gl_qq_items_t;

static int __gl_qq_is_named(gl_ast_node_t *node, const char *name) {
    return node != NULL && node->type == GL_AST_CONS && node->value.cons.car != NULL &&
           node->value.cons.car->type == GL_AST_SYMBOL &&
           strcmp(node->value.cons.car->value.symbol, name) == 0;
}

// Extracts the single argument of (unquote x), (unquote-splicing x), or
// (quasiquote x). Returns 0 for a malformed form.
static int __gl_qq_unary(gl_ast_node_t *node, gl_ast_node_t **out_arg) {
    gl_ast_node_t *rest = node->value.cons.cdr;
    if (rest == NULL || rest->type != GL_AST_CONS) {
        return 0;
    }
    if (rest->value.cons.cdr != NULL && rest->value.cons.cdr->type != GL_AST_NIL) {
        return 0;
    }
    *out_arg = rest->value.cons.car;
    return 1;
}

static int __gl_qq_items_push(gl_qq_items_t *items, gl_value_t *value) {
    if (items->size == items->capacity) {
        size_t capacity = items->capacity == 0 ? 8 : items->capacity * 2;
        gl_value_t **grown = realloc(items->data, capacity * sizeof(gl_value_t *));
        if (grown == NULL) {
            return 0;
        }
        items->data = grown;
        items->capacity = capacity;
    }

    gl_gc_push_root(value);
    items->data[items->size++] = value;
    return 1;
}

static gl_value_t *__gl_qq_build_list(const gl_qq_items_t *items, gl_value_t *tail) {
    gl_value_t *res = tail != NULL ? tail : gl_value_make_nil();
    for (size_t i = items->size; i > 0; --i) {
        res = gl_value_make_cons_raw(items->data[i - 1], res);
    }
    return res;
}

static gl_value_t *__gl_qq_build_array(const gl_qq_items_t *items) {
    gl_value_array_t *arr = malloc(sizeof(gl_value_array_t));
    gl_value_array_init(arr, items->size, NULL);
    for (size_t i = 0; i < items->size; ++i) {
        arr->data[i] = items->data[i];
    }
    return gl_value_make_array_from(arr);
}

static gl_value_t *__gl_qq_build_vector(const gl_qq_items_t *items) {
    gl_value_vector_t *vec = malloc(sizeof(gl_value_vector_t));
    gl_value_vector_init(vec, NULL);
    for (size_t i = 0; i < items->size; ++i) {
        gl_value_vector_push_back(vec, items->data[i]);
    }
    return gl_value_make_vector_from(vec);
}

static int __gl_qq_splice(gl_qq_items_t *items, gl_value_t *seq, gl_location_t location) {
    if (seq->type == GL_VAL_NIL) {
        return 1;
    }

    if (seq->type == GL_VAL_CONS) {
        gl_value_t *cur = seq;
        while (cur != NULL && cur->type == GL_VAL_CONS) {
            if (!__gl_qq_items_push(items, gl_value_get_cons(cur)->car)) {
                return 0;
            }
            cur = gl_value_get_cons(cur)->cdr;
        }
        if (cur != NULL && cur->type != GL_VAL_NIL) {
            __emit_syntax_error(location, "Cannot splice an improper list");
            return 0;
        }
        return 1;
    }

    if (seq->type == GL_VAL_ARRAY) {
        gl_value_array_t *arr = gl_value_get_array(seq);
        for (size_t i = 0; i < arr->size; ++i) {
            if (!__gl_qq_items_push(items, arr->data[i])) {
                return 0;
            }
        }
        return 1;
    }

    if (seq->type == GL_VAL_VECTOR) {
        gl_value_vector_t *vec = gl_value_get_vector(seq);
        for (size_t i = 0; i < vec->size; ++i) {
            if (!__gl_qq_items_push(items, *gl_value_vector_at(vec, i))) {
                return 0;
            }
        }
        return 1;
    }

    __emit_syntax_error(location, "unquote-splicing expects a list, array, vector, or nil");
    return 0;
}

static gl_value_t *__gl_qq_wrap(const char *name, gl_value_t *value) {
    gl_value_t *sym = gl_value_make_symbol(name);
    gl_value_t *tail = gl_value_make_cons_raw(value, gl_value_make_nil());
    return gl_value_make_cons_raw(sym, tail);
}

static gl_value_t *__gl_qq(gl_ast_node_t *node, size_t depth);

static gl_value_t *__gl_qq_list(gl_ast_node_t *node, size_t depth) {
    if (!__gl_check_acyclic_list(node, node->location, "quasiquote list")) {
        return NULL;
    }

    size_t root_mark = gl_gc_root_mark();
    gl_qq_items_t items = {0};
    gl_ast_node_t *cur = node;
    gl_value_t *tail = NULL;

    while (cur != NULL && cur->type == GL_AST_CONS) {
        // A dotted unquote tail: `(a . ,b) reads as (a unquote b), so the
        // remaining cells are the (unquote b) form itself, not elements.
        if (depth == 1 && cur != node && __gl_qq_is_named(cur, "unquote")) {
            gl_ast_node_t *arg = NULL;
            if (!__gl_qq_unary(cur, &arg)) {
                __emit_syntax_error(cur->location, "unquote requires one argument");
                gl_gc_roots_release(root_mark);
                free(items.data);
                return NULL;
            }
            tail = gl_eval(arg);
            if (tail == NULL) {
                gl_gc_roots_release(root_mark);
                free(items.data);
                return NULL;
            }
            gl_gc_push_root(tail);
            cur = NULL;
            break;
        }

        gl_ast_node_t *elem = cur->value.cons.car;
        if (elem == NULL) {
            __emit_syntax_error(cur->location, "Malformed quasiquote list");
            gl_gc_roots_release(root_mark);
            free(items.data);
            return NULL;
        }

        if (depth == 1 && __gl_qq_is_named(elem, "unquote-splicing")) {
            gl_ast_node_t *arg = NULL;
            if (!__gl_qq_unary(elem, &arg)) {
                __emit_syntax_error(elem->location, "unquote-splicing requires one argument");
                gl_gc_roots_release(root_mark);
                free(items.data);
                return NULL;
            }

            gl_value_t *seq = gl_eval(arg);
            if (seq == NULL || !__gl_qq_splice(&items, seq, elem->location)) {
                gl_gc_roots_release(root_mark);
                free(items.data);
                return NULL;
            }
        } else {
            gl_value_t *value = __gl_qq(elem, depth);
            if (value == NULL || !__gl_qq_items_push(&items, value)) {
                gl_gc_roots_release(root_mark);
                free(items.data);
                return NULL;
            }
        }

        cur = cur->value.cons.cdr;
    }

    if (cur != NULL && cur->type != GL_AST_NIL) {
        // A dotted atom tail such as `(a . b) is copied like any element.
        tail = __gl_qq(cur, depth);
        if (tail == NULL) {
            gl_gc_roots_release(root_mark);
            free(items.data);
            return NULL;
        }
        gl_gc_push_root(tail);
    }

    gl_value_t *res = __gl_qq_build_list(&items, tail);
    gl_gc_roots_release(root_mark);
    free(items.data);
    return res;
}

static gl_value_t *__gl_qq_array(gl_ast_node_t *node, size_t depth) {
    size_t root_mark = gl_gc_root_mark();
    gl_qq_items_t items = {0};

    for (size_t i = 0; i < node->value.array.size; ++i) {
        gl_ast_node_t *elem = node->value.array.data[i];

        if (depth == 1 && __gl_qq_is_named(elem, "unquote-splicing")) {
            gl_ast_node_t *arg = NULL;
            if (!__gl_qq_unary(elem, &arg)) {
                __emit_syntax_error(elem->location, "unquote-splicing requires one argument");
                gl_gc_roots_release(root_mark);
                free(items.data);
                return NULL;
            }

            gl_value_t *seq = gl_eval(arg);
            if (seq == NULL || !__gl_qq_splice(&items, seq, elem->location)) {
                gl_gc_roots_release(root_mark);
                free(items.data);
                return NULL;
            }
        } else {
            gl_value_t *value = __gl_qq(elem, depth);
            if (value == NULL || !__gl_qq_items_push(&items, value)) {
                gl_gc_roots_release(root_mark);
                free(items.data);
                return NULL;
            }
        }
    }

    gl_value_t *res = __gl_qq_build_array(&items);
    gl_gc_roots_release(root_mark);
    free(items.data);
    return res;
}

static gl_value_t *__gl_qq_vector(gl_ast_node_t *node, size_t depth) {
    size_t root_mark = gl_gc_root_mark();
    gl_qq_items_t items = {0};

    for (size_t i = 0; i < node->value.vector.size; ++i) {
        gl_ast_node_t *elem = *gl_ast_vector_at(&node->value.vector, i);

        if (depth == 1 && __gl_qq_is_named(elem, "unquote-splicing")) {
            gl_ast_node_t *arg = NULL;
            if (!__gl_qq_unary(elem, &arg)) {
                __emit_syntax_error(elem->location, "unquote-splicing requires one argument");
                gl_gc_roots_release(root_mark);
                free(items.data);
                return NULL;
            }

            gl_value_t *seq = gl_eval(arg);
            if (seq == NULL || !__gl_qq_splice(&items, seq, elem->location)) {
                gl_gc_roots_release(root_mark);
                free(items.data);
                return NULL;
            }
        } else {
            gl_value_t *value = __gl_qq(elem, depth);
            if (value == NULL || !__gl_qq_items_push(&items, value)) {
                gl_gc_roots_release(root_mark);
                free(items.data);
                return NULL;
            }
        }
    }

    gl_value_t *res = __gl_qq_build_vector(&items);
    gl_gc_roots_release(root_mark);
    free(items.data);
    return res;
}

static gl_value_t *__gl_qq(gl_ast_node_t *node, size_t depth) {
    if (node == NULL) {
        return NULL;
    }

    if (node->type == GL_AST_CONS) {
        gl_ast_node_t *car = node->value.cons.car;
        if (car != NULL && car->type == GL_AST_SYMBOL) {
            const char *name = car->value.symbol;

            if (strcmp(name, "unquote") == 0) {
                gl_ast_node_t *arg = NULL;
                if (!__gl_qq_unary(node, &arg)) {
                    __emit_syntax_error(node->location, "unquote requires one argument");
                    return NULL;
                }
                if (depth == 1) {
                    return gl_eval(arg);
                }

                gl_value_t *inner = __gl_qq(arg, depth - 1);
                return inner ? __gl_qq_wrap("unquote", inner) : NULL;
            }

            if (strcmp(name, "unquote-splicing") == 0) {
                gl_ast_node_t *arg = NULL;
                if (!__gl_qq_unary(node, &arg)) {
                    __emit_syntax_error(node->location, "unquote-splicing requires one argument");
                    return NULL;
                }
                if (depth == 1) {
                    __emit_syntax_error(node->location,
                                        "unquote-splicing is only valid inside a sequence");
                    return NULL;
                }

                gl_value_t *inner = __gl_qq(arg, depth - 1);
                return inner ? __gl_qq_wrap("unquote-splicing", inner) : NULL;
            }

            if (strcmp(name, "quasiquote") == 0) {
                gl_ast_node_t *arg = NULL;
                if (!__gl_qq_unary(node, &arg)) {
                    __emit_syntax_error(node->location, "quasiquote requires one argument");
                    return NULL;
                }

                gl_value_t *inner = __gl_qq(arg, depth + 1);
                return inner ? __gl_qq_wrap("quasiquote", inner) : NULL;
            }
        }

        return __gl_qq_list(node, depth);
    }

    if (node->type == GL_AST_ARRAY) {
        return __gl_qq_array(node, depth);
    }

    if (node->type == GL_AST_VECTOR) {
        return __gl_qq_vector(node, depth);
    }

    return gl_ast_to_value(node);
}

GL_SPECIAL_FORM(quasiquote) {
    gl_ast_node_t *arg = __gl_single_operand(args, "quasiquote");
    if (arg == NULL) {
        return NULL;
    }

    return __gl_qq(arg, 1);
}

GL_SPECIAL_FORM(unquote) {
    __emit_syntax_error(args ? args->location : (gl_location_t){0},
                        "unquote is only valid inside quasiquote");
    return NULL;
}

GL_SPECIAL_FORM(unquote_splicing) {
    __emit_syntax_error(args ? args->location : (gl_location_t){0},
                        "unquote-splicing is only valid inside quasiquote");
    return NULL;
}

GL_SPECIAL_FORM(function) {
    gl_ast_node_t *func = __gl_single_operand(args, "function");
    if (func == NULL) {
        return NULL;
    }

    if (func->type == GL_AST_SYMBOL) {
        const char *func_name = func->value.symbol;
        gl_value_t *res = gl_env_get_callable_hashed(env, func_name, gl_ast_symbol_hash(func));

        if (res == NULL) {
            char buf[512];
            snprintf(buf, sizeof(buf), "undefined function '%s'", func_name);
            __emit_syntax_error(func->location, buf);
            return NULL;
        }
        // A variable of the same name shadows an outer function; its value is
        // not a function just because the name resolves.
        if (res->type != GL_VAL_FUNCTION && res->type != GL_VAL_BUILTIN &&
            res->type != GL_VAL_SPFORM) {
            char buf[512];
            snprintf(buf, sizeof(buf), "'%s' does not name a function", func_name);
            __emit_syntax_error(func->location, buf);
            return NULL;
        }
        return res;
    }

    // The expression may fail to evaluate; a NULL result already reported the
    // error and must not be dereferenced.
    gl_value_t *res = gl_eval(func);
    if (res == NULL) {
        return NULL;
    }

    if (res->type != GL_VAL_FUNCTION && res->type != GL_VAL_BUILTIN && res->type != GL_VAL_SPFORM) {
        __emit_syntax_error(func->location, "Expression does not name a function");
        return NULL;
    }
    return res;
}

static int __gl_parse_binding(gl_ast_node_t *binding, const char **out_name,
                              gl_ast_node_t **out_val_ast) {
    if (binding->type == GL_AST_SYMBOL) {
        *out_name = binding->value.symbol;
        *out_val_ast = NULL;
        return 1;
    }

    if (binding->type == GL_AST_CONS) {
        gl_ast_node_t *var_node = binding->value.cons.car;
        if (var_node->type != GL_AST_SYMBOL) {
            __emit_syntax_error(var_node->location,
                                "Variable name in let binding must be a symbol");
            return 0;
        }
        *out_name = var_node->value.symbol;

        gl_ast_node_t *rest = binding->value.cons.cdr;
        if (rest->type == GL_AST_NIL) {
            *out_val_ast = NULL;
            return 1;
        }

        if (rest->type == GL_AST_CONS) {
            *out_val_ast = rest->value.cons.car;
            if (rest->value.cons.cdr->type != GL_AST_NIL) {
                __emit_syntax_error(rest->value.cons.cdr->location,
                                    "Bad let binding: expected at most one value expression");
                return 0;
            }
            return 1;
        }

        __emit_syntax_error(binding->location, "Malformed let binding");
        return 0;
    }

    __emit_syntax_error(binding->location,
                        "Let binding must be a symbol or a list (symbol [value])");
    return 0;
}

static gl_value_t *__gl_eval_body(gl_ast_node_t *body) {
    gl_value_t *res = gl_value_make_nil();
    gl_ast_node_t *current = body;
    while (current && current->type != GL_AST_NIL) {
        if (current->type != GL_AST_CONS) {
            return gl_eval(current);
        }
        res = gl_eval(current->value.cons.car);
        if (!res) {
            return NULL;
        }
        current = current->value.cons.cdr;
    }
    return res;
}

// let evaluates initializers in the enclosing scope (parallel binding semantics).
GL_SPECIAL_FORM(let) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "let requires a bindings list");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "let")) {
        return NULL;
    }

    gl_ast_node_t *bindings_node = args->value.cons.car;
    if (bindings_node->type != GL_AST_CONS && bindings_node->type != GL_AST_NIL) {
        __emit_syntax_error(bindings_node->location,
                            "First argument to let must be a list of bindings");
        return NULL;
    }
    if (!__gl_check_proper_list(bindings_node, bindings_node->location, "let binding list")) {
        return NULL;
    }

    size_t count = 0;
    gl_ast_node_t *curr = bindings_node;
    while (curr->type == GL_AST_CONS) {
        count++;
        curr = curr->value.cons.cdr;
    }

    const char **names = count > 0 ? malloc(sizeof(char *) * count) : NULL;

    // Bindings are parallel: every value is evaluated in the enclosing scope
    // before the new frame exists, and the frame is only pushed afterwards.
    // The evaluated values are rooted until they are bound, because creating
    // the frame may itself allocate.
    size_t root_mark = gl_gc_root_mark();
    gl_value_t **values = count > 0 ? malloc(sizeof(gl_value_t *) * count) : NULL;

    curr = bindings_node;
    for (size_t i = 0; i < count; ++i) {
        gl_ast_node_t *binding = curr->value.cons.car;
        const char *name = NULL;
        gl_ast_node_t *val_ast = NULL;

        if (!__gl_parse_binding(binding, &name, &val_ast)) {
            free(names);
            free(values);
            gl_gc_roots_release(root_mark);
            return NULL;
        }

        if (gl_env_is_const(env, name)) {
            char buf[256];
            snprintf(buf, sizeof(buf), "Cannot bind constant '%s'", name);
            __emit_syntax_error(binding->location, buf);
            free(names);
            free(values);
            gl_gc_roots_release(root_mark);
            return NULL;
        }

        names[i] = name;
        gl_value_t *val = val_ast != NULL ? gl_eval(val_ast) : gl_value_make_nil();
        if (!val) {
            free(names);
            free(values);
            gl_gc_roots_release(root_mark);
            return NULL;
        }
        values[i] = val;
        gl_gc_push_root(val);

        curr = curr->value.cons.cdr;
    }

    gl_value_t *parent_env = gl_current_env();
    gl_env_t *new_env = gl_make_env(parent_env);
    gl_value_t *new_env_val = gl_value_make_env(new_env);

    gl_call_stack_push_env(new_env_val, args, "let");

    for (size_t i = 0; i < count; ++i) {
        gl_env_set_var(new_env, names[i], values[i]);
    }

    free(names);
    free(values);
    gl_gc_roots_release(root_mark);

    gl_ast_node_t *body = args->value.cons.cdr;
    gl_value_t *res = __gl_eval_body(body);

    gl_call_stack_pop_env();

    return res;
}

// let* evaluates each initializer with the previous bindings visible.
GL_SPECIAL_FORM(let_star) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "let* requires a bindings list and a body");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "let*")) {
        return NULL;
    }

    gl_ast_node_t *bindings_node = args->value.cons.car;
    if (bindings_node->type != GL_AST_CONS && bindings_node->type != GL_AST_NIL) {
        __emit_syntax_error(bindings_node->location,
                            "First argument to let* must be a list of bindings");
        return NULL;
    }
    if (!__gl_check_proper_list(bindings_node, bindings_node->location, "let* binding list")) {
        return NULL;
    }

    gl_value_t *parent_env = gl_current_env();
    gl_env_t *new_env = gl_make_env(parent_env);
    gl_value_t *new_env_val = gl_value_make_env(new_env);

    gl_call_stack_push_env(new_env_val, args, "let*");

    gl_ast_node_t *curr = bindings_node;
    while (curr->type == GL_AST_CONS) {
        gl_ast_node_t *binding = curr->value.cons.car;
        const char *name = NULL;
        gl_ast_node_t *val_ast = NULL;

        if (!__gl_parse_binding(binding, &name, &val_ast)) {
            gl_call_stack_pop_env();
            return NULL;
        }

        if (gl_env_is_const(env, name)) {
            char buf[256];
            snprintf(buf, sizeof(buf), "Cannot bind constant '%s'", name);
            __emit_syntax_error(binding->location, buf);
            gl_call_stack_pop_env();
            return NULL;
        }

        gl_value_t *val = NULL;
        if (val_ast != NULL) {
            val = gl_eval(val_ast);
            if (!val) {
                gl_call_stack_pop_env();
                return NULL;
            }
        } else {
            val = gl_value_make_nil();
        }

        gl_env_set_var(new_env, name, val);
        curr = curr->value.cons.cdr;
    }

    gl_ast_node_t *body = args->value.cons.cdr;
    gl_value_t *res = __gl_eval_body(body);

    gl_call_stack_pop_env();

    return res;
}

GL_SPECIAL_FORM(pragma) {
    assert(args);
    if (args->type == GL_AST_NIL) {
        __emit_syntax_error(args->location, "pragma requires a directive name");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "pragma")) {
        return NULL;
    }

    gl_ast_node_t *name_node = gl_ast_cons_nth_car(args, 0);
    if (!name_node || name_node->type != GL_AST_SYMBOL) {
        gl_location_t loc = name_node ? name_node->location : args->location;
        gl_error_t *err =
            gl_make_error(GL_TYPE_ERROR, GL_ERROR, loc, "Pragma directive name must be a symbol");
        gl_diagnostic_report_error(err);
        return NULL;
    }

    const char *pragma_name = name_node->value.symbol;
    gl_ast_node_t *rest_ast = gl_ast_cons_nth_cdr(args, 0);

    size_t root_mark = gl_gc_root_mark();
    gl_function_args_t *pragma_args = gl_eval_args(rest_ast);
    if (!pragma_args) {
        gl_gc_roots_release(root_mark);
        return NULL;
    }

    gl_value_t *res = gl_dispatch_pragma(name_node->location, pragma_name, pragma_args);
    gl_eval_args_release(pragma_args);
    gl_gc_roots_release(root_mark);
    return res;
}

// for binds a fresh variable in a new frame and copies each element.
GL_SPECIAL_FORM(for) {
    if (!args || args->type == GL_AST_NIL) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "for requires a binding list and a body");
        return NULL;
    }
    if (args->type != GL_AST_CONS) {
        __emit_syntax_error(args->location,
                            "for requires a binding list: (for (variable collection) body...)");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "for")) {
        return NULL;
    }

    gl_ast_node_t *iter_node = args->value.cons.car;

    if (iter_node->type != GL_AST_CONS) {
        __emit_syntax_error(iter_node->location,
                            "for binding must be a list of a variable name and a collection: "
                            "(for (variable collection) body...)");
        return NULL;
    }

    gl_ast_node_t *iter_name = iter_node->value.cons.car;
    if (iter_name->type != GL_AST_SYMBOL) {
        __emit_syntax_error(iter_name->location, "Variable name in for form must be a symbol");
        return NULL;
    }

    if (gl_env_is_const_hashed(env, iter_name->value.symbol, gl_ast_symbol_hash(iter_name))) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Cannot bind constant '%s'", iter_name->value.symbol);
        __emit_syntax_error(iter_name->location, buf);
        return NULL;
    }

    gl_ast_node_t *iter_coll_cons = iter_node->value.cons.cdr;
    if (iter_coll_cons->type != GL_AST_CONS) {
        __emit_syntax_error(iter_node->location,
                            "for binding requires a collection: (variable collection)");
        return NULL;
    }

    if (iter_coll_cons->value.cons.cdr->type != GL_AST_NIL) {
        __emit_syntax_error(iter_coll_cons->value.cons.cdr->location,
                            "for binding takes exactly a variable name and a collection");
        return NULL;
    }

    gl_ast_node_t *iter_coll_node = iter_coll_cons->value.cons.car;
    size_t root_mark = gl_gc_root_mark();
    gl_value_t *iter_coll = gl_eval(iter_coll_node);
    if (!iter_coll) {
        gl_gc_roots_release(root_mark);
        return NULL;
    }
    gl_gc_push_root(iter_coll);

    const char *var_name = iter_name->value.symbol;
    gl_ast_node_t *body = args->value.cons.cdr;

    gl_value_t *parent_env = gl_current_env();
    gl_env_t *new_env = gl_make_env(parent_env);
    gl_value_t *new_env_val = gl_value_make_env(new_env);

    gl_call_stack_push_env(new_env_val, iter_node, "for");

    if (iter_coll->type == GL_VAL_NIL) {
        gl_call_stack_pop_env();
        gl_gc_roots_release(root_mark);
        return gl_value_make_nil();
    } else if (iter_coll->type == GL_VAL_CONS) {
        gl_value_t *curr = iter_coll;
        while (curr && curr->type == GL_VAL_CONS) {
            gl_value_cons_t *cons = curr->val;
            gl_env_set_var(new_env, var_name, gl_value_copy(cons->car));
            if (!__gl_eval_body(body)) {
                gl_call_stack_pop_env();
                gl_gc_roots_release(root_mark);
                return NULL;
            }
            curr = cons->cdr;
        }
        if (curr && curr->type != GL_VAL_NIL) {
            gl_error_t *err = gl_make_error(GL_TYPE_ERROR, GL_ERROR, iter_coll_node->location,
                                            "Cannot iterate over improper list");
            gl_diagnostic_report_error(err);
            gl_call_stack_pop_env();
            gl_gc_roots_release(root_mark);
            return NULL;
        }
    } else if (iter_coll->type == GL_VAL_ARRAY || iter_coll->type == GL_VAL_VECTOR) {
        // The body may grow or shrink the collection, so the loop walks a
        // snapshot of the elements that existed when it started.
        gl_value_t *snapshot = gl_value_make_vector();
        gl_gc_push_root(snapshot);
        gl_value_vector_t *elems = gl_value_get_vector(snapshot);
        if (iter_coll->type == GL_VAL_ARRAY) {
            gl_value_array_t *arr = iter_coll->val;
            for (size_t i = 0; i < arr->size; ++i) {
                gl_value_vector_push_back(elems, gl_value_copy(arr->data[i]));
            }
        } else {
            gl_value_vector_t *vec = iter_coll->val;
            for (size_t i = 0; i < vec->size; ++i) {
                gl_value_vector_push_back(elems, gl_value_copy(*gl_value_vector_at(vec, i)));
            }
        }
        for (size_t i = 0; i < elems->size; ++i) {
            gl_env_set_var(new_env, var_name, gl_value_copy(*gl_value_vector_at(elems, i)));
            if (!__gl_eval_body(body)) {
                gl_call_stack_pop_env();
                gl_gc_roots_release(root_mark);
                return NULL;
            }
        }
    } else if (iter_coll->type == GL_VAL_STRING) {
        const char *s = iter_coll->val;
        size_t slen = strlen(s);
        char ch_buf[2] = {0, 0};
        for (size_t i = 0; i < slen; ++i) {
            ch_buf[0] = s[i];
            gl_env_set_var(new_env, var_name, gl_value_make_string(ch_buf));
            if (!__gl_eval_body(body)) {
                gl_call_stack_pop_env();
                gl_gc_roots_release(root_mark);
                return NULL;
            }
        }
    } else {
        gl_error_t *err =
            gl_make_error(GL_TYPE_ERROR, GL_ERROR, iter_coll_node->location,
                          "Expected a collection (list, array, vector, or string) in for form");
        gl_diagnostic_report_error(err);
        gl_call_stack_pop_env();
        gl_gc_roots_release(root_mark);
        return NULL;
    }

    gl_call_stack_pop_env();
    gl_gc_roots_release(root_mark);
    return gl_value_make_nil();
}

// Checks every element of a stored value, including an improper tail. The tail
// is reachable as the final element, so the duplicate scan must not stop short
// of it.
static int __gl_list_contains(gl_value_t *list, gl_value_t *elem) {
    gl_value_t *p = list;
    while (p != NULL && p->type == GL_VAL_CONS) {
        gl_value_cons_t *cons = p->val;
        if (gl_value_compare(cons->car, elem) == 0) {
            return 1;
        }
        p = cons->cdr;
    }
    return p != NULL && p->type != GL_VAL_NIL && gl_value_compare(p, elem) == 0;
}

// Mutates the nearest binding of a list variable, avoiding duplicates.
GL_SPECIAL_FORM(add_to_list) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "add-to-list requires at least 2 arguments: (add-to-list var element "
                            "&optional append)");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "add-to-list")) {
        return NULL;
    }

    gl_ast_node_t *var_node = args->value.cons.car;
    gl_ast_node_t *name_node = var_node;
    const char *var_name = NULL;

    if (var_node->type == GL_AST_SYMBOL) {
        var_name = var_node->value.symbol;
    } else if (var_node->type == GL_AST_CONS && var_node->value.cons.car &&
               var_node->value.cons.car->type == GL_AST_SYMBOL &&
               strcmp(var_node->value.cons.car->value.symbol, "quote") == 0 &&
               var_node->value.cons.cdr && var_node->value.cons.cdr->type == GL_AST_CONS &&
               var_node->value.cons.cdr->value.cons.car &&
               var_node->value.cons.cdr->value.cons.car->type == GL_AST_SYMBOL) {
        name_node = var_node->value.cons.cdr->value.cons.car;
        var_name = name_node->value.symbol;
    } else {
        __emit_syntax_error(
            var_node->location,
            "First argument to add-to-list must be a variable symbol or quoted symbol");
        return NULL;
    }
    uint64_t name_hash = gl_ast_symbol_hash(name_node);

    if (gl_env_is_const_hashed(env, var_name, name_hash)) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Cannot modify constant '%s'", var_name);
        __emit_syntax_error(var_node->location, buf);
        return NULL;
    }

    gl_ast_node_t *rest1 = args->value.cons.cdr;
    if (!rest1 || rest1->type != GL_AST_CONS) {
        __emit_syntax_error(args->location, "add-to-list requires at least 2 arguments: "
                                            "(add-to-list var element &optional append)");
        return NULL;
    }

    gl_ast_node_t *elem_node = rest1->value.cons.car;
    gl_ast_node_t *rest2 = rest1->value.cons.cdr;
    gl_ast_node_t *app_node = NULL;

    if (rest2 && rest2->type == GL_AST_CONS) {
        app_node = rest2->value.cons.car;
        if (rest2->value.cons.cdr && rest2->value.cons.cdr->type != GL_AST_NIL) {
            __emit_syntax_error(args->location, "add-to-list accepts at most 3 arguments");
            return NULL;
        }
    } else if (rest2 && rest2->type != GL_AST_NIL) {
        __emit_syntax_error(args->location, "Malformed add-to-list form");
        return NULL;
    }

    size_t root_mark = gl_gc_root_mark();
    gl_value_t *elem = gl_eval(elem_node);
    if (!elem) {
        gl_gc_roots_release(root_mark);
        return NULL;
    }
    gl_gc_push_root(elem);

    int do_append = 0;
    if (app_node) {
        gl_value_t *app_val = gl_eval(app_node);
        if (!app_val) {
            gl_gc_roots_release(root_mark);
            return NULL;
        }
        do_append = gl_value_get_bool(app_val);
    }

    // Find the nearest environment where var_name is bound
    gl_env_t *target_env = env;
    while (target_env != NULL) {
        if (gl_env_has_local_var_hashed(target_env, var_name, name_hash)) {
            break;
        }
        target_env = target_env->parent ? (gl_env_t *)target_env->parent->val : NULL;
    }
    if (target_env == NULL) {
        target_env = env;
    }

    gl_value_t *cur_val = gl_env_get_var_hashed(env, var_name, name_hash);
    if (cur_val && cur_val->type != GL_VAL_NIL && cur_val->type != GL_VAL_CONS) {
        gl_error_t *err = gl_make_error(GL_TYPE_ERROR, GL_ERROR, var_node->location,
                                        "Variable in add-to-list must contain a list or nil");
        gl_diagnostic_report_error(err);
        gl_gc_roots_release(root_mark);
        return NULL;
    }

    // Check if element is already present in the list
    if (__gl_list_contains(cur_val, elem)) {
        gl_value_t *res = cur_val ? cur_val : gl_value_make_nil();
        gl_gc_roots_release(root_mark);
        return res;
    }

    gl_value_t *new_list = NULL;
    if (!do_append) {
        gl_value_t *tail =
            (cur_val && cur_val->type == GL_VAL_CONS) ? cur_val : gl_value_make_nil();
        new_list = gl_value_make_cons_raw(elem, tail);
    } else {
        if (!cur_val || cur_val->type == GL_VAL_NIL) {
            new_list = gl_value_make_cons_raw(elem, gl_value_make_nil());
        } else {
            gl_value_t *head = NULL;
            gl_value_t *tail = NULL;
            gl_value_t *curr = cur_val;
            while (curr && curr->type == GL_VAL_CONS) {
                gl_value_cons_t *cons = curr->val;
                gl_value_t *cell = gl_value_make_cons_raw(cons->car, gl_value_make_nil());
                if (!head) {
                    head = cell;
                    tail = cell;
                } else {
                    gl_value_cons_t *tail_cons = tail->val;
                    tail_cons->cdr = cell;
                    // The flag was computed for a nil tail.
                    tail->shareable = 0;
                    tail = cell;
                }
                curr = cons->cdr;
            }
            gl_value_t *elem_cell = gl_value_make_cons_raw(elem, gl_value_make_nil());
            if (!head) {
                head = elem_cell;
            } else {
                gl_value_cons_t *tail_cons = tail->val;
                tail_cons->cdr = elem_cell;
                tail->shareable = 0;
            }
            // An improper tail is data, not a terminator to drop: it stays
            // attached after the appended element.
            if (curr != NULL && curr->type != GL_VAL_NIL) {
                ((gl_value_cons_t *)elem_cell->val)->cdr = curr;
                elem_cell->shareable = 0;
            }
            new_list = head;
        }
    }

    gl_env_set_var(target_env, var_name, new_list);
    gl_gc_roots_release(root_mark);
    return new_list;
}

// Constants are immutable and live in the global frame.
GL_SPECIAL_FORM(defvar) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "defvar requires a variable name: (defvar name [value "
                            "[&optional docstring]])");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "defvar")) {
        return NULL;
    }

    gl_ast_node_t *name_node = gl_ast_cons_nth_car(args, 0);
    if (!name_node || name_node->type != GL_AST_SYMBOL) {
        __emit_syntax_error(name_node ? name_node->location : args->location,
                            "Variable name in defvar must be a symbol");
        return NULL;
    }
    const char *name = name_node->value.symbol;

    gl_ast_node_t *rest1 = args->value.cons.cdr;
    gl_ast_node_t *val_node = NULL;
    if (rest1 && rest1->type == GL_AST_CONS) {
        val_node = rest1->value.cons.car;

        gl_ast_node_t *rest2 = rest1->value.cons.cdr;
        if (rest2 && rest2->type == GL_AST_CONS) {
            gl_ast_node_t *doc_node = rest2->value.cons.car;
            if (doc_node->type != GL_AST_STRING) {
                __emit_syntax_error(doc_node->location, "Docstring must be a string");
                return NULL;
            }
            if (rest2->value.cons.cdr && rest2->value.cons.cdr->type != GL_AST_NIL) {
                __emit_syntax_error(args->location, "Too many arguments to defvar");
                return NULL;
            }
        } else if (rest2 && rest2->type != GL_AST_NIL) {
            __emit_syntax_error(args->location, "Malformed defvar form");
            return NULL;
        }
    } else if (rest1 && rest1->type != GL_AST_NIL) {
        __emit_syntax_error(args->location, "Malformed defvar form");
        return NULL;
    }

    if (gl_env_is_const_hashed(env, name, gl_ast_symbol_hash(name_node))) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Cannot redefine constant '%s'", name);
        __emit_syntax_error(name_node->location, buf);
        return NULL;
    }

    gl_env_t *global_env = env;
    while (global_env->parent != NULL) {
        global_env = (gl_env_t *)global_env->parent->val;
    }

    gl_value_t *existing = gl_env_get_var_hashed(global_env, name, gl_ast_symbol_hash(name_node));
    if (existing != NULL) {
        return existing;
    }

    gl_value_t *val = val_node ? gl_eval(val_node) : gl_value_make_nil();
    if (!val) {
        return NULL;
    }

    gl_env_set_var(global_env, name, val);
    return val;
}

GL_SPECIAL_FORM(defconst) {
    if (!args || args->type != GL_AST_CONS) {
        __emit_syntax_error(args ? args->location : (gl_location_t){0},
                            "defconst requires a constant name and value: (defconst name value "
                            "[&optional docstring])");
        return NULL;
    }
    if (!__gl_check_proper_list(args, args->location, "defconst")) {
        return NULL;
    }

    gl_ast_node_t *name_node = gl_ast_cons_nth_car(args, 0);
    if (!name_node || name_node->type != GL_AST_SYMBOL) {
        __emit_syntax_error(name_node ? name_node->location : args->location,
                            "Constant name must be a symbol");
        return NULL;
    }
    const char *name = name_node->value.symbol;

    if (strcmp(name, "t") == 0 || strcmp(name, "nil") == 0 || strcmp(name, "else") == 0) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Cannot re-define built-in constant '%s'", name);
        __emit_syntax_error(name_node->location, buf);
        return NULL;
    }

    gl_ast_node_t *rest1 = args->value.cons.cdr;
    if (!rest1 || rest1->type != GL_AST_CONS) {
        __emit_syntax_error(
            args->location,
            "defconst requires a value: (defconst name value [&optional docstring])");
        return NULL;
    }

    gl_ast_node_t *val_node = rest1->value.cons.car;
    gl_ast_node_t *rest2 = rest1->value.cons.cdr;
    if (rest2 && rest2->type == GL_AST_CONS) {
        gl_ast_node_t *doc_node = rest2->value.cons.car;
        if (doc_node->type != GL_AST_STRING) {
            __emit_syntax_error(doc_node->location, "Docstring must be a string");
            return NULL;
        }
        if (rest2->value.cons.cdr && rest2->value.cons.cdr->type != GL_AST_NIL) {
            __emit_syntax_error(args->location, "Too many arguments to defconst");
            return NULL;
        }
    } else if (rest2 && rest2->type != GL_AST_NIL) {
        __emit_syntax_error(args->location, "Malformed defconst form");
        return NULL;
    }

    gl_value_t *val = gl_eval(val_node);
    if (!val) {
        return NULL;
    }

    // Constants live in the outermost frame, so a shadowing local binding must
    // not hide an existing constant from the re-definition check.
    gl_env_t *global_env = env;
    while (global_env->parent != NULL) {
        global_env = (gl_env_t *)global_env->parent->val;
    }

    if (gl_env_is_const_hashed(global_env, name, gl_ast_symbol_hash(name_node))) {
        gl_value_t *existing =
            gl_env_get_var_hashed(global_env, name, gl_ast_symbol_hash(name_node));
        if (existing && gl_value_compare(existing, val) == 0) {
            return val;
        }
        char buf[256];
        snprintf(buf, sizeof(buf), "Cannot re-define constant '%s'", name);
        __emit_syntax_error(name_node->location, buf);
        return NULL;
    }

    gl_env_set_const(global_env, name, val);
    return val;
}
