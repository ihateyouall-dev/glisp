/**
 * @file eval.c
 * @brief Tree-walking evaluator and function application.
 */

#include "eval.h"

#include "ast.h"
#include "callstack.h"
#include "diagnostics.h"
#include "location.h"
#include "memory.h"
#include "parser.h"
#include "runtime/env.h"
#include "specforms.h"
#include "syntax.h"
#include "value.h"
#include "vm.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/resource.h>
#endif

// Deeper nesting than this is reported as an error: the C stack is finite, so
// a runaway Lisp call has to end with a diagnostic instead of a crash.
const size_t GL_MAX_EVAL_DEPTH = 1000;

static size_t gl_eval_depth = 0;
static size_t gl_macro_depth = 0;
static const size_t GL_MAX_MACRO_DEPTH = 1000;
static const size_t GL_MAX_MACRO_EXPANSIONS = 100000;
static uintptr_t gl_stack_base = 0;
static size_t gl_stack_budget = 0;

static size_t __gl_stack_budget(void) {
    if (gl_stack_budget != 0) {
        return gl_stack_budget;
    }

    size_t budget = (size_t)6 * 1024 * 1024;
#ifndef _WIN32
    struct rlimit limit;
    if (getrlimit(RLIMIT_STACK, &limit) == 0 && limit.rlim_cur != RLIM_INFINITY) {
        size_t stack = (size_t)limit.rlim_cur;
        size_t margin = (size_t)1024 * 1024;
        budget = stack > margin ? stack - margin : stack / 2;
    }
#endif

    gl_stack_budget = budget;
    return budget;
}

static int __gl_stack_exhausted(void) {
    volatile unsigned char probe = 0;
    uintptr_t current = (uintptr_t)&probe;

    // Only the numeric position is kept, never a pointer that could be
    // dereferenced, so nothing dangles once this frame returns.
    if (gl_stack_base == 0) {
        gl_stack_base = current; // NOLINT(clang-analyzer-core.StackAddressEscape)
        return 0;                // NOLINT(clang-analyzer-core.StackAddressEscape)
    }

    size_t used = current > gl_stack_base ? (size_t)(current - gl_stack_base)
                                          : (size_t)(gl_stack_base - current);
    return used > __gl_stack_budget();
}

static gl_value_t *__gl_eval_int(gl_ast_node_t *node) {
    return gl_value_make_int(node->value.integral);
}

static gl_value_t *__gl_eval_float(gl_ast_node_t *node) {
    return gl_value_make_float(node->value.floating);
}

static gl_value_t *__gl_eval_symbol(gl_ast_node_t *node) {
    gl_value_t *env = gl_current_env();
    uint64_t hash = gl_ast_symbol_hash(node);
    gl_value_t *res = gl_env_get_var_hashed((gl_env_t *)env->val, node->value.symbol, hash);

    if (!res) {
        res = gl_env_get_fun_hashed((gl_env_t *)env->val, node->value.symbol, hash);
    }

    if (!res) {
        char buf[1024] = "";
        char *suggestion = gl_env_suggest_name((gl_env_t *)env->val, node->value.symbol);
        if (suggestion != NULL) {
            snprintf(buf, sizeof(buf), "undefined variable '%s' (did you mean '%s'?)",
                     node->value.symbol, suggestion);
            free(suggestion);
        } else {
            snprintf(buf, sizeof(buf), "undefined variable '%s'", node->value.symbol);
        }
        gl_diagnostic_report_error(gl_make_error(GL_SYMBOL_ERROR, GL_ERROR, node->location, buf));
        return NULL;
    }
    return res;
}

static gl_value_t *__gl_eval_string(gl_ast_node_t *node) {
    return gl_value_make_string(node->value.string);
}

static gl_value_t *__gl_eval_nil(void) { return gl_value_make_nil(); }

static gl_value_t *__gl_eval_array(gl_ast_node_t *node) {
    size_t root_mark = gl_gc_root_mark();
    size_t size = node->value.array.size;
    gl_value_array_t *arr = malloc(sizeof(gl_value_array_t));
    gl_value_array_init(arr, size, NULL);
    for (size_t i = 0; i < size; ++i) {
        arr->data[i] = gl_eval(node->value.array.data[i]);
        if (arr->data[i] == NULL) {
            // A failed element must not be stored: a literal holding NULL would
            // crash later when the collection is used.
            gl_value_array_destroy(arr);
            free(arr);
            gl_gc_roots_release(root_mark);
            return NULL;
        }
        gl_gc_push_root(arr->data[i]);
    }
    gl_value_t *res = gl_value_make_array_from(arr);
    gl_gc_roots_release(root_mark);
    return res;
}

static gl_value_t *__gl_eval_vector(gl_ast_node_t *node) {
    size_t root_mark = gl_gc_root_mark();
    gl_value_vector_t *vec = malloc(sizeof(gl_value_vector_t));
    gl_value_vector_init(vec, NULL);
    for (size_t i = 0; i < node->value.vector.size; ++i) {
        gl_value_t *elem = gl_eval(*gl_ast_vector_at(&node->value.vector, i));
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

static void __gl_function_arg_destroy(gl_function_arg_t **arg) {
    if (arg && *arg) {
        free(*arg);
        *arg = NULL;
    }
}

// Evaluates arguments left to right and roots each value for the duration of
// the call, because a later argument may trigger a collection.
static int __gl_eval_args_count(gl_ast_node_t *args, size_t *count) {
    size_t argc = 0;
    gl_ast_node_t *current = args;
    gl_ast_node_t *fast = args;

    while (current != NULL && current->type == GL_AST_CONS) {
        ++argc;
        current = current->value.cons.cdr;
        if (fast != NULL && fast->type == GL_AST_CONS) {
            fast = fast->value.cons.cdr;
        }
        if (fast != NULL && fast->type == GL_AST_CONS) {
            fast = fast->value.cons.cdr;
        }
        if (fast != NULL && fast->type == GL_AST_CONS && fast == current) {
            gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, current->location,
                                                     "Function arguments cannot be cyclic"));
            return 0;
        }
    }

    if (current != NULL && current->type == GL_AST_NIL) {
        *count = argc;
        return 1;
    }

    gl_location_t location =
        current != NULL ? current->location : (args != NULL ? args->location : (gl_location_t){0});
    gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, location,
                                             "Function arguments must be a proper list"));
    return 0;
}

// A call needs an array of argument pointers plus one record per argument.
// Making those inline in a fixed pool of frames keeps the common call free of
// heap traffic; the pool is used as a stack because calls nest and always
// finish in the reverse order they started. A call with more arguments than a
// frame holds, or one nested past the pool, falls back to the heap path.
#define GL_ARGS_INLINE_CAPACITY 16
#define GL_ARGS_INLINE_FRAMES 32

typedef struct {
    gl_function_args_t args; /**< First member: a pooled pointer is a frame. */
    gl_function_arg_t *ptrs[GL_ARGS_INLINE_CAPACITY];
    gl_function_arg_t slots[GL_ARGS_INLINE_CAPACITY];
} gl_args_frame_t;

static gl_args_frame_t gl_args_frames[GL_ARGS_INLINE_FRAMES];
static size_t gl_args_frame_depth = 0;

static gl_args_frame_t *__gl_args_frame_acquire(size_t argc) {
    if (argc > GL_ARGS_INLINE_CAPACITY || gl_args_frame_depth >= GL_ARGS_INLINE_FRAMES) {
        return NULL;
    }
    return &gl_args_frames[gl_args_frame_depth++];
}

static int __gl_args_is_pooled(const gl_function_args_t *argv) {
    uintptr_t addr = (uintptr_t)argv;
    uintptr_t first = (uintptr_t)&gl_args_frames[0];
    return addr >= first && addr < first + sizeof(gl_args_frames);
}

// Frees an argument array produced by gl_eval_args. A pooled array only clears
// its slots: the frame is reused by the next call of this shape, so no argument
// value or location may stay behind.
void gl_eval_args_release(gl_function_args_t *argv) {
    if (argv == NULL) {
        return;
    }

    if (__gl_args_is_pooled(argv)) {
        // gl_function_args_t is the first member of the frame.
        gl_args_frame_t *frame = (gl_args_frame_t *)(void *)argv;
        size_t argc = frame->args.size;
        for (size_t i = 0; i < argc && i < GL_ARGS_INLINE_CAPACITY; ++i) {
            frame->ptrs[i] = NULL;
            frame->slots[i] = (gl_function_arg_t){0};
        }
        if (gl_args_frame_depth > 0 && &gl_args_frames[gl_args_frame_depth - 1].args == argv) {
            --gl_args_frame_depth;
        }
        return;
    }

    gl_function_args_destroy(argv);
    free(argv);
}

gl_function_args_t *gl_eval_args(gl_ast_node_t *args) {
    size_t argc = 0;
    if (!__gl_eval_args_count(args, &argc)) {
        return NULL;
    }

    gl_args_frame_t *frame = __gl_args_frame_acquire(argc);
    gl_function_args_t *res;

    if (frame != NULL) {
        res = &frame->args;
        res->size = argc;
        res->data = argc > 0 ? frame->ptrs : NULL;
        // Inline slots are owned by the pool, so there is nothing to free.
        res->destroy_fn = NULL;
    } else {
        res = malloc(sizeof(gl_function_args_t));
        gl_function_args_init(res, argc, gl_function_arg_free);
    }

    // If we have no args, return the empty array
    if (argc == 0) {
        return res;
    }

    // Arguments past a failing one are never filled, so the partial array is
    // zeroed to let the cleanup path free it safely.
    memset(res->data, 0, sizeof(gl_function_arg_t *) * argc);

    gl_ast_node_t *current = args;
    for (size_t i = 0; i < argc; ++i, current = current->value.cons.cdr) {
        gl_function_arg_t *arg;
        if (frame != NULL) {
            arg = &frame->slots[i];
            arg->val = NULL;
            arg->location = current->location;
            res->data[i] = arg;
        } else {
            res->data[i] = malloc(sizeof(gl_function_arg_t));
            res->data[i]->location = current->location;
            arg = res->data[i];
        }

        arg->val = gl_eval(current->value.cons.car);
        if (arg->val == NULL) {
            gl_eval_args_release(res);
            return NULL;
        }
        gl_gc_push_root(arg->val);
    }
    return res;
}

// Collections that can change in place are copied: a function that pushes
// through a parameter must not change the caller's collection.
static gl_value_t *__gl_bind_argument(gl_value_t *val) {
    return gl_value_is_shareable(val) ? val : gl_value_copy(val);
}

// Returns 0 when an optional default fails to evaluate; the error has already
// been reported, so the caller must abort the call instead of continuing with a
// half-bound frame.
static int __gl_define_function_args(const gl_function_t *function, gl_function_args_t *args,
                                     gl_env_t *env) {
    if (!function->params) {
        return 1;
    }

    size_t arg_idx = 0;
    size_t argc = args ? args->size : 0;

    for (size_t i = 0; i < function->params->size; ++i) {
        gl_function_param_t *p = function->params->data[i];
        if (p->kind == GL_PARAM_REQUIRED) {
            if (arg_idx < argc) {
                gl_env_bind_param(env, p->name, __gl_bind_argument(args->data[arg_idx]->val));
                arg_idx++;
            }
        } else if (p->kind == GL_PARAM_OPTIONAL) {
            if (arg_idx < argc) {
                gl_env_bind_param(env, p->name, __gl_bind_argument(args->data[arg_idx]->val));
                arg_idx++;
            } else {
                if (p->default_val) {
                    gl_value_t *val = gl_eval(p->default_val);
                    if (val == NULL) {
                        return 0;
                    }
                    gl_env_bind_param(env, p->name, __gl_bind_argument(val));
                } else {
                    gl_env_bind_param(env, p->name, gl_value_make_nil());
                }
            }
        } else if (p->kind == GL_PARAM_REST) {
            gl_value_t *rest_list = gl_value_make_nil();
            for (size_t j = argc; j > arg_idx; --j) {
                rest_list =
                    gl_value_make_cons_raw(__gl_bind_argument(args->data[j - 1]->val), rest_list);
            }
            gl_env_bind_param(env, p->name, rest_list);
            arg_idx = argc;
        }
    }

    return 1;
}

static gl_value_t *__gl_eval_tail(gl_ast_node_t *node);
static gl_value_t *__gl_eval(gl_ast_node_t *node, gl_value_t *callee);

// Evaluates the body forms in order; the last one runs in tail position, so a
// recursive call at the end of the body does not grow the C stack.
static gl_value_t *__gl_eval_function_tree(gl_ast_node_t *func_tree, gl_env_t *env) {
    gl_ast_node_t *current = func_tree;
    gl_value_t *res = gl_value_make_nil();

    while (current->type != GL_AST_NIL) {
        if (current->value.cons.cdr->type == GL_AST_NIL) {
            return __gl_eval_tail(current->value.cons.car);
        }
        res = gl_eval(current->value.cons.car);
        if (!res) {
            return NULL;
        }
        current = current->value.cons.cdr;
    }
    return res;
}

// Reports the arity mismatch of a user function call in the same way the
// normal call path does.
static void __gl_report_arity_at(const gl_function_t *function, gl_location_t location,
                                 size_t argc) {
    if (function->has_rest) {
        gl_diagnostic_report_variadic_arity_error(location, function->min_args, argc);
    } else if (function->min_args == function->max_args) {
        gl_diagnostic_report_arity_error(location, function->min_args, argc);
    } else {
        gl_diagnostic_report_range_arity_error(location, function->min_args, function->max_args,
                                               argc);
    }
}

static void __gl_report_arity(const gl_function_t *function, gl_ast_node_t *func_node,
                              const gl_function_args_t *argv) {
    __gl_report_arity_at(function, func_node->location, argv->size);
}

static int __gl_arity_ok(const gl_function_t *function, const gl_function_args_t *argv) {
    return argv->size >= function->min_args &&
           (function->has_rest || argv->size <= function->max_args);
}

static gl_value_t *__gl_eval_function(gl_function_t *function, gl_function_args_t *args);
static gl_ast_node_t *__gl_macro_expand_ast(gl_value_t *macro_val, gl_ast_node_t *args,
                                            gl_location_t location, gl_ast_node_t *call_node);

// Evaluates every form except the last one; the last form is returned so the
// caller can evaluate it in tail position.
static gl_value_t *__gl_eval_leading_forms(gl_ast_node_t *body, gl_ast_node_t **last) {
    gl_value_t *res = gl_value_make_nil();

    while (body != NULL && body->type == GL_AST_CONS) {
        if (body->value.cons.cdr->type == GL_AST_NIL) {
            *last = body->value.cons.car;
            return res;
        }
        res = gl_eval(body->value.cons.car);
        if (!res) {
            return NULL;
        }
        body = body->value.cons.cdr;
    }
    *last = NULL;
    return res;
}

// Returns whether LIST is an acyclic list terminated by nil.
static int __gl_tail_list_is_proper(gl_ast_node_t *list) {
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
            return 0;
        }
    }

    while (list != NULL && list->type == GL_AST_CONS) {
        list = list->value.cons.cdr;
    }
    return list != NULL && list->type == GL_AST_NIL;
}

// Returns the expansion of the macro call HEAD. A macro call is the same source
// form every time it runs, so the expansion is cached on the call node and only
// recomputed when a different macro value answers to the name. Older expansions
// may still be executing, so the call site keeps them until it is destroyed.
static gl_ast_node_t *__gl_macro_expansion(gl_value_t *macro_val, gl_ast_node_t *head,
                                           gl_ast_node_t *body) {
    uint64_t identity = gl_value_get_macro(macro_val)->identity;
    if (head->macro_expansion != NULL && head->macro_expansion_for == identity) {
        return head->macro_expansion;
    }

    gl_ast_node_t *expansion = __gl_macro_expand_ast(macro_val, body, head->location, head);
    if (expansion == NULL) {
        return NULL;
    }

    expansion->previous_expansion = head->macro_expansion;
    head->macro_expansion = expansion;
    head->macro_expansion_for = identity;
    return expansion;
}

gl_ast_node_t *gl_macro_expand_ast_once(gl_value_t *macro_val, gl_ast_node_t *head,
                                        gl_ast_node_t *body) {
    return __gl_macro_expansion(macro_val, head, body);
}

// Evaluates NODE in tail position. A call to a user function replaces the
// current call frame instead of stacking a new one, and the core forms that
// only select one of their sub-expressions are looked through, so a recursion
// that ends in if/progn runs in constant C stack. Macro expansions continue in
// tail position; their ASTs are cached on the call nodes that own them.
static gl_value_t *__gl_eval_tail_impl(gl_ast_node_t *node, size_t *chain) {
    while (node != NULL) {
        if (node->type != GL_AST_CONS) {
            return gl_eval(node);
        }

        gl_ast_node_t *head = node->value.cons.car;
        gl_ast_node_t *body = node->value.cons.cdr;

        gl_value_t *env = gl_current_env();
        gl_value_t *callee = NULL;

        if (head->type == GL_AST_SYMBOL) {
            const char *name = head->value.symbol;
            callee =
                gl_env_get_callable_hashed((gl_env_t *)env->val, name, gl_ast_symbol_hash(head));

            if (callee != NULL && callee->type == GL_VAL_SPFORM) {
                gl_special_form_t spform = callee->val;
                if (spform == gl_specform_if) {
                    if (body != NULL && body->type == GL_AST_CONS &&
                        !__gl_tail_list_is_proper(body)) {
                        return spform((gl_env_t *)env->val, body);
                    }
                    if (body == NULL || body->type != GL_AST_CONS) {
                        return gl_specform_if((gl_env_t *)env->val, body);
                    }
                    gl_value_t *test = gl_eval(gl_ast_cons_nth_car(body, 0));
                    if (test == NULL) {
                        return NULL;
                    }

                    gl_ast_node_t *consequent = gl_ast_cons_nth_car(body, 1);
                    gl_ast_node_t *alternates = gl_ast_cons_nth_cdr(body, 1);

                    if (gl_value_get_bool(test)) {
                        node = consequent;
                        continue;
                    }
                    if (alternates == NULL || alternates->type == GL_AST_NIL) {
                        return gl_value_make_nil();
                    }

                    gl_ast_node_t *last = NULL;
                    gl_value_t *res = __gl_eval_leading_forms(alternates, &last);
                    if (res == NULL) {
                        return NULL;
                    }
                    node = last;
                    continue;
                }

                if (spform == gl_specform_progn) {
                    if (body != NULL && body->type != GL_AST_NIL &&
                        !__gl_tail_list_is_proper(body)) {
                        return spform((gl_env_t *)env->val, body);
                    }
                    if (body == NULL || body->type == GL_AST_NIL) {
                        return gl_value_make_nil();
                    }

                    gl_ast_node_t *last = NULL;
                    gl_value_t *res = __gl_eval_leading_forms(body, &last);
                    if (res == NULL) {
                        return NULL;
                    }
                    node = last;
                    continue;
                }
            }
        }

        if (callee != NULL && callee->type == GL_VAL_MACRO) {
            if (*chain >= GL_MAX_MACRO_EXPANSIONS) {
                gl_diagnostic_report_error(gl_make_error(GL_RECURSION_ERROR, GL_ERROR,
                                                         head->location,
                                                         "Maximum macro expansion chain exceeded"));
                return NULL;
            }

            gl_ast_node_t *expansion = __gl_macro_expansion(callee, head, body);
            if (expansion == NULL) {
                return NULL;
            }

            ++*chain;
            node = expansion;
            continue;
        }

        // Everything else is a call or not a call at all. A call to a user
        // function is the only case that can run in constant stack.
        if (head->type != GL_AST_SYMBOL) {
            return gl_eval(node);
        }

        if (callee == NULL || callee->type != GL_VAL_FUNCTION) {
            return __gl_eval(node, callee);
        }

        gl_value_t *func_val = callee;
        gl_function_t *function = func_val->val;
        size_t root_mark = gl_gc_root_mark();
        // The callee stays reachable through the frame that replaces this one,
        // but argument evaluation runs first and may collect an anonymous value
        // that no variable holds.
        gl_gc_push_root(func_val);

        // Arguments are evaluated in the frame that is about to be replaced.
        gl_function_args_t *argv = gl_eval_args(body);
        if (argv == NULL) {
            gl_gc_roots_release(root_mark);
            return NULL;
        }
        if (!__gl_arity_ok(function, argv)) {
            __gl_report_arity(function, head, argv);
            gl_eval_args_release(argv);
            gl_gc_roots_release(root_mark);
            return NULL;
        }

        gl_call_stack_pop_call();
        gl_call_stack_push_call(func_val, head);
        int bound = __gl_define_function_args(function, argv, (gl_env_t *)gl_current_env()->val);

        gl_eval_args_release(argv);
        gl_gc_roots_release(root_mark);
        if (!bound) {
            return NULL;
        }

        gl_ast_node_t *last = NULL;
        gl_value_t *res = __gl_eval_leading_forms(function->tree, &last);
        if (res == NULL) {
            return NULL;
        }
        if (last == NULL) {
            return gl_value_make_nil();
        }
        // A tail call starts a fresh evaluation, so the macro chain that led
        // here is finished; otherwise a macro used in a loop would count every
        // iteration as one endless chain. The expansion nodes stay owned by
        // their call sites.
        *chain = 0;
        node = last;
    }

    return gl_value_make_nil();
}

static gl_value_t *__gl_eval_tail(gl_ast_node_t *node) {
    size_t chain = 0;
    return __gl_eval_tail_impl(node, &chain);
}

// Binds parameters in the call frame environment, then evaluates the body.
static gl_value_t *__gl_eval_function(gl_function_t *function, gl_function_args_t *args) {
    gl_value_t *env = gl_current_env();
    if (!__gl_define_function_args(function, args, (gl_env_t *)env->val)) {
        return NULL;
    }

    gl_value_t *res = __gl_eval_function_tree(function->tree, (gl_env_t *)env->val);
    if (!res) {
        return NULL;
    }

    return res;
}

// --- macro expansion ------------------------------------------------------

// Evaluates the body of a macro with already-built (raw) arguments. The macro
// result is a value representing code, not an AST.
static gl_value_t *__gl_call_macro(gl_value_t *macro_val, gl_function_args_t *argv,
                                   gl_location_t location, gl_ast_node_t *call_node) {
    gl_function_t *macro = gl_value_get_macro(macro_val);
    size_t argc = argv != NULL ? argv->size : 0;

    if (argc < macro->min_args || (!macro->has_rest && argc > macro->max_args)) {
        __gl_report_arity_at(macro, location, argc);
        return NULL;
    }

    if (gl_macro_depth >= GL_MAX_MACRO_DEPTH) {
        gl_diagnostic_report_error(gl_make_error(GL_RECURSION_ERROR, GL_ERROR, location,
                                                 "Maximum macro expansion depth exceeded"));
        return NULL;
    }

    size_t root_mark = gl_gc_root_mark();
    gl_gc_push_root(macro_val);
    if (argv != NULL) {
        for (size_t i = 0; i < argv->size; ++i) {
            gl_gc_push_root(argv->data[i]->val);
        }
    }

    ++gl_macro_depth;
    gl_init_call_stack();
    gl_call_stack_push_call(macro_val, call_node);

    gl_value_t *res = __gl_eval_function(macro, argv);
    if (!res) {
        gl_call_stack_print_stacktrace();
    } else {
        gl_call_stack_pop_call();
    }

    --gl_macro_depth;
    gl_gc_roots_release(root_mark);
    return res;
}

// Converts unevaluated macro arguments to values. The caller must release its
// root mark after the macro call.
static gl_function_args_t *__gl_macro_args_from_ast(gl_ast_node_t *args) {
    size_t argc = 0;
    if (!__gl_eval_args_count(args, &argc)) {
        return NULL;
    }

    gl_function_args_t *res = malloc(sizeof(gl_function_args_t));
    gl_function_args_init(res, argc, gl_function_arg_free);
    if (argc > 0) {
        memset(res->data, 0, sizeof(gl_function_arg_t *) * argc);
    }

    gl_ast_node_t *cur = args;
    for (size_t i = 0; i < argc; ++i, cur = cur->value.cons.cdr) {
        res->data[i] = malloc(sizeof(gl_function_arg_t));
        res->data[i]->location = cur->location;
        res->data[i]->val = gl_ast_to_value(cur->value.cons.car);
        if (res->data[i]->val == NULL) {
            gl_function_args_destroy(res);
            free(res);
            return NULL;
        }
        gl_gc_push_root(res->data[i]->val);
    }

    return res;
}

// Builds an argument array from the elements of a runtime form (macroexpand).
// *proper is cleared for an improper argument list.
static gl_function_args_t *__gl_macro_args_from_value(gl_value_t *form, int *proper,
                                                      gl_location_t location) {
    *proper = 1;
    gl_value_t *rest = gl_value_get_cons(form)->cdr;

    size_t argc = 0;
    gl_value_t *tail = rest;
    gl_value_t *slow = rest;
    while (tail != NULL && tail->type == GL_VAL_CONS) {
        ++argc;
        tail = gl_value_get_cons(tail)->cdr;
        if (argc % 2 == 0) {
            slow = gl_value_get_cons(slow)->cdr;
            if (tail == slow) {
                gl_diagnostic_report_error(gl_make_error(GL_TYPE_ERROR, GL_ERROR, location,
                                                         "Cannot expand cyclic macro form"));
                return NULL;
            }
        }
    }
    if (tail != NULL && tail->type != GL_VAL_NIL) {
        *proper = 0;
        return NULL;
    }

    gl_function_args_t *res = malloc(sizeof(gl_function_args_t));
    gl_function_args_init(res, argc, gl_function_arg_free);
    if (argc > 0) {
        memset(res->data, 0, sizeof(gl_function_arg_t *) * argc);
    }

    gl_value_t *cur = rest;
    for (size_t i = 0; i < argc; ++i, cur = gl_value_get_cons(cur)->cdr) {
        res->data[i] = malloc(sizeof(gl_function_arg_t));
        res->data[i]->location = (gl_location_t){0};
        res->data[i]->val = gl_value_get_cons(cur)->car;
        gl_gc_push_root(res->data[i]->val);
    }

    return res;
}

// Expands one macro call from unevaluated AST arguments and returns the
// expansion as an AST rooted at the call site.
static gl_ast_node_t *__gl_macro_expand_ast(gl_value_t *macro_val, gl_ast_node_t *args,
                                            gl_location_t location, gl_ast_node_t *call_node) {
    size_t root_mark = gl_gc_root_mark();
    gl_function_args_t *argv = __gl_macro_args_from_ast(args);
    if (argv == NULL) {
        gl_gc_roots_release(root_mark);
        return NULL;
    }

    gl_value_t *expansion = __gl_call_macro(macro_val, argv, location, call_node);
    gl_function_args_destroy(argv);
    free(argv);

    if (expansion == NULL) {
        gl_gc_roots_release(root_mark);
        return NULL;
    }

    gl_gc_push_root(expansion);
    gl_ast_node_t *ast = gl_value_to_ast(expansion, location);
    gl_gc_roots_release(root_mark);
    return ast;
}

gl_value_t *gl_macro_expand_value(gl_value_t *form, gl_location_t location, int *did_expand) {
    if (did_expand != NULL) {
        *did_expand = 0;
    }

    if (form == NULL || form->type != GL_VAL_CONS) {
        return form;
    }

    gl_value_t *head = gl_value_get_cons(form)->car;
    if (head == NULL || head->type != GL_VAL_SYMBOL) {
        return form;
    }

    gl_value_t *env = gl_current_env();
    gl_value_t *callee = gl_env_get_callable((gl_env_t *)env->val, gl_value_get_symbol(head));
    if (callee == NULL || callee->type != GL_VAL_MACRO) {
        return form;
    }

    size_t root_mark = gl_gc_root_mark();
    int proper = 0;
    gl_function_args_t *argv = __gl_macro_args_from_value(form, &proper, location);
    if (!proper) {
        gl_gc_roots_release(root_mark);
        return form;
    }
    if (argv == NULL) {
        gl_gc_roots_release(root_mark);
        return NULL;
    }

    gl_value_t *res = __gl_call_macro(callee, argv, location, NULL);
    gl_function_args_destroy(argv);
    free(argv);
    gl_gc_roots_release(root_mark);

    if (res != NULL && did_expand != NULL) {
        *did_expand = 1;
    }
    return res;
}

// Resolves the callee, then dispatches on special form, builtin, or function.
static gl_value_t *__gl_eval_list(gl_ast_node_t *node, gl_value_t *func_val) {
    gl_ast_node_t *func_node = node->value.cons.car;
    gl_ast_node_t *args = node->value.cons.cdr;

    size_t root_mark = gl_gc_root_mark();
    gl_value_t *env = gl_current_env();

    // A tail lookup already resolved builtins and the remaining special forms.
    if (func_val != NULL && (func_val->type == GL_VAL_BUILTIN || func_val->type == GL_VAL_SPFORM)) {
        gl_gc_push_root(func_val);
    } else if (func_node->type != GL_AST_SYMBOL) {
        func_val = gl_eval(func_node);
        if (func_val == NULL) {
            return NULL;
        }
        gl_gc_push_root(func_val);
        if (func_val->type != GL_VAL_FUNCTION && func_val->type != GL_VAL_BUILTIN &&
            func_val->type != GL_VAL_SPFORM && func_val->type != GL_VAL_MACRO) {
            gl_diagnostic_report_error(gl_make_error(GL_TYPE_ERROR, GL_ERROR, func_node->location,
                                                     "Expression result cannot be called"));
            gl_gc_roots_release(root_mark);
            return NULL;
        }
    } else {
        const char *func_name = func_node->value.symbol;
        func_val = gl_env_get_callable_hashed((gl_env_t *)env->val, func_name,
                                              gl_ast_symbol_hash(func_node));
        if (!func_val) {
            char buf[1024];
            char *suggestion = gl_env_suggest_name((gl_env_t *)env->val, func_name);
            if (suggestion != NULL) {
                snprintf(buf, sizeof(buf), "undefined function '%s' (did you mean '%s'?)",
                         func_name, suggestion);
                free(suggestion);
            } else {
                snprintf(buf, sizeof(buf), "undefined function '%s'", func_name);
            }
            gl_error_t *err = gl_make_error(GL_SYMBOL_ERROR, GL_ERROR, func_node->location, buf);
            gl_diagnostic_report_error(err);
            return NULL;
        }
        if (func_val->type != GL_VAL_FUNCTION && func_val->type != GL_VAL_BUILTIN &&
            func_val->type != GL_VAL_SPFORM && func_val->type != GL_VAL_MACRO) {
            gl_diagnostic_report_error(gl_make_error(GL_TYPE_ERROR, GL_ERROR, func_node->location,
                                                     "Expression result cannot be called"));
            return NULL;
        }
        gl_gc_push_root(func_val);
    }

    if (func_val->type == GL_VAL_MACRO) {
        gl_ast_node_t *expansion = __gl_macro_expansion(func_val, func_node, args);
        if (expansion == NULL) {
            gl_gc_roots_release(root_mark);
            return NULL;
        }

        // The expansion is cached on the call node, so it must not be freed
        // here: the node releases it when the surrounding tree is destroyed.
        gl_value_t *res = gl_eval(expansion);
        gl_gc_roots_release(root_mark);
        return res;
    }

    // Evaluating function
    switch (func_val->type) {
    case GL_VAL_BUILTIN: {
        gl_builtin_t builtin = func_val->val;
        gl_function_args_t *argv = gl_eval_args(args);

        if (argv == NULL) {
            gl_gc_roots_release(root_mark);
            return NULL;
        }

        gl_value_t *res = builtin(func_node->location, argv);
        gl_eval_args_release(argv);
        gl_gc_roots_release(root_mark);
        return res;
    }
    case GL_VAL_SPFORM: {
        gl_special_form_t spform = func_val->val;

        gl_value_t *res = spform((gl_env_t *)env->val, args);
        gl_gc_roots_release(root_mark);
        return res;
    }
    case GL_VAL_FUNCTION: {
        gl_function_t *function = func_val->val;
        gl_function_args_t *argv = gl_eval_args(args);

        if (argv == NULL) {
            gl_gc_roots_release(root_mark);
            return NULL;
        }

        if (argv->size < function->min_args ||
            (!function->has_rest && argv->size > function->max_args)) {
            if (function->has_rest) {
                gl_diagnostic_report_variadic_arity_error(func_node->location, function->min_args,
                                                          argv->size);
            } else if (function->min_args == function->max_args) {
                gl_diagnostic_report_arity_error(func_node->location, function->min_args,
                                                 argv->size);
            } else {
                gl_diagnostic_report_range_arity_error(func_node->location, function->min_args,
                                                       function->max_args, argv->size);
            }
            gl_eval_args_release(argv);
            gl_gc_roots_release(root_mark);
            return NULL;
        }

        gl_init_call_stack();
        gl_call_stack_push_call(func_val, func_node);

        if (gl_vm_enabled) {
            // Bind params into the call frame so eval and other env lookups see them.
            if (!__gl_define_function_args(function, argv, (gl_env_t *)gl_current_env()->val)) {
                gl_call_stack_print_stacktrace();
                gl_eval_args_release(argv);
                gl_gc_roots_release(root_mark);
                return NULL;
            }
            int fallback = 0;
            gl_value_t *vm_res = gl_vm_call_function(function, argv, &fallback);
            if (!fallback) {
                if (!vm_res) {
                    gl_call_stack_print_stacktrace();
                    gl_eval_args_release(argv);
                    gl_gc_roots_release(root_mark);
                    return NULL;
                }
                gl_call_stack_pop_call();
                gl_eval_args_release(argv);
                gl_gc_roots_release(root_mark);
                return vm_res;
            }
        }
        gl_value_t *res = __gl_eval_function(function, argv);

        if (!res) {
            gl_call_stack_print_stacktrace();
            gl_eval_args_release(argv);
            gl_gc_roots_release(root_mark);
            return NULL;
        }
        gl_call_stack_pop_call();
        gl_eval_args_release(argv);
        gl_gc_roots_release(root_mark);
        return res;
    }
    default:
        assert(0 && "Function type must be one of these: GL_VAL_FUNCTION, GL_VAL_BUILTIN, "
                    "GL_VAL_SPFORM");
    }
    return NULL;
}

gl_value_t *gl_call_function(gl_location_t loc, gl_value_t *func_val, gl_function_args_t *argv) {
    if (!func_val) {
        return NULL;
    }

    size_t root_mark = gl_gc_root_mark();
    gl_gc_push_root(func_val);

    if (argv != NULL) {
        for (size_t i = 0; i < argv->size; ++i) {
            gl_gc_push_root(argv->data[i]->val);
        }
    }

    switch (func_val->type) {
    case GL_VAL_BUILTIN: {
        gl_builtin_t builtin = func_val->val;
        gl_value_t *res = builtin(loc, argv);
        gl_gc_roots_release(root_mark);
        return res;
    }
    case GL_VAL_FUNCTION: {
        gl_function_t *function = func_val->val;
        // A caller may pass no argument array at all, which counts as zero
        // arguments instead of dereferencing NULL.
        size_t argc = argv != NULL ? argv->size : 0;
        if (argc < function->min_args || (!function->has_rest && argc > function->max_args)) {
            if (function->has_rest) {
                gl_diagnostic_report_variadic_arity_error(loc, function->min_args, argc);
            } else if (function->min_args == function->max_args) {
                gl_diagnostic_report_arity_error(loc, function->min_args, argc);
            } else {
                gl_diagnostic_report_range_arity_error(loc, function->min_args, function->max_args,
                                                       argc);
            }
            gl_gc_roots_release(root_mark);
            return NULL;
        }
        gl_init_call_stack();
        gl_call_stack_push_call_at(func_val, loc);

        if (gl_vm_enabled) {
            // Bind params into the call frame so eval and other env lookups see them.
            if (!__gl_define_function_args(function, argv, (gl_env_t *)gl_current_env()->val)) {
                gl_call_stack_print_stacktrace();
                gl_gc_roots_release(root_mark);
                return NULL;
            }
            int fallback = 0;
            gl_value_t *vm_res = gl_vm_call_function(function, argv, &fallback);
            if (!fallback) {
                if (!vm_res) {
                    gl_call_stack_print_stacktrace();
                    gl_gc_roots_release(root_mark);
                    return NULL;
                }
                gl_call_stack_pop_call();
                gl_gc_roots_release(root_mark);
                return vm_res;
            }
        }
        gl_value_t *res = __gl_eval_function(function, argv);
        if (!res) {
            gl_call_stack_print_stacktrace();
            gl_gc_roots_release(root_mark);
            return NULL;
        }
        gl_call_stack_pop_call();
        gl_gc_roots_release(root_mark);
        return res;
    }
    case GL_VAL_MACRO:
        gl_diagnostic_report_error(
            gl_make_error(GL_TYPE_ERROR, GL_ERROR, loc, "Cannot call a macro as a function"));
        gl_gc_roots_release(root_mark);
        return NULL;
    default:
        gl_diagnostic_report_error(
            gl_make_error(GL_TYPE_ERROR, GL_ERROR, loc, "Expression result cannot be called"));
        gl_gc_roots_release(root_mark);
        return NULL;
    }
}

static gl_value_t *__gl_eval_node(gl_ast_node_t *node, gl_value_t *callee);

int gl_eval_depth_enter(gl_location_t loc) {
    if (gl_eval_depth == GL_MAX_EVAL_DEPTH) {
        gl_diagnostic_report_error(
            gl_make_error(GL_RECURSION_ERROR, GL_ERROR, loc, "Maximum recursion depth exceeded"));
        return 0;
    }

    ++gl_eval_depth;
    return 1;
}

void gl_eval_depth_leave(void) { --gl_eval_depth; }

static gl_value_t *__gl_eval(gl_ast_node_t *node, gl_value_t *callee) {
    if (node == NULL) {
        return NULL;
    }

    if (!gl_eval_depth_enter(node->location)) {
        return NULL;
    }

    gl_value_t *res = __gl_eval_node(node, callee);
    gl_eval_depth_leave();
    return res;
}

gl_value_t *gl_eval(gl_ast_node_t *node) { return __gl_eval(node, NULL); }

static gl_value_t *__gl_eval_node(gl_ast_node_t *node, gl_value_t *callee) {
    if (node == NULL)
        return NULL;

    // Safe point: every value held across evaluation is reachable from an
    // environment, a call frame, or the temporary-root stack.
    gl_gc_maybe_collect();

    switch (node->type) {
    case GL_AST_INT:
        return __gl_eval_int(node);
    case GL_AST_BIGNUM:
        return gl_value_make_bignum(gl_bignum_from_string(node->value.bigint));
    case GL_AST_FLOAT:
        return __gl_eval_float(node);
    case GL_AST_SYMBOL:
        return __gl_eval_symbol(node);
    case GL_AST_STRING:
        return __gl_eval_string(node);
    case GL_AST_NIL:
        return __gl_eval_nil();
    case GL_AST_CONS:
        return __gl_eval_list(node, callee);
    case GL_AST_ARRAY:
        return __gl_eval_array(node);
    case GL_AST_VECTOR:
        return __gl_eval_vector(node);
    default:
        return NULL;
    }
}

gl_value_t *gl_parse_and_eval(gl_parser_t *restrict parser) {
    gl_value_t *res = NULL;
    int failed = 0;

    while (1) {
        size_t start = parser->pos;
        gl_ast_node_t *current = gl_parser_parse(parser);

        if (!current) {
            // Reaching EOF here is the normal end of the unit; a NULL tree before
            // that means the parser reported a syntax error.
            if (gl_lex_token_vector_at(&parser->tokens, start)->type != GL_LEX_EOF) {
                failed = 1;
            }
            break;
        }

        res = gl_eval(current);
        if (!res) {
            failed = 1;
        }
        gl_ast_destroy(current);
    }

    return failed ? NULL : res;
}
