/**
 * @file vm.c
 * @brief Stack-based bytecode interpreter.
 */

#include "vm.h"

#include "callstack.h"
#include "compiler.h"
#include "diagnostics.h"
#include "env.h"
#include "eval.h"
#include "memory.h"
#include "utils/alloc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

VECTOR_DEFINE(gl_vm_frame_t, gl_vm_frames)
VECTOR_DEFINE(char *, gl_vm_local_names)

static void __gl_vm_frame_destroy(gl_vm_frame_t *frame) {
    gl_vm_local_names_destroy(&frame->local_names);
}

gl_vm_t *gl_active_vm = NULL;
int gl_vm_enabled = 0;

// Variables resolve as a value first, then a function, matching __gl_eval_symbol.
static gl_value_t *__gl_vm_resolve_global(gl_value_t *env, gl_value_t *sym_val, gl_location_t loc) {
    char *name = gl_value_get_symbol(sym_val);
    gl_value_t *res = gl_env_get_var((gl_env_t *)env->val, name);
    if (res == NULL) {
        res = gl_env_get_fun((gl_env_t *)env->val, name);
    }
    if (res == NULL) {
        char buf[1024];
        snprintf(buf, sizeof(buf), "undefined variable '%s'", name);
        gl_diagnostic_report_error(gl_make_error(GL_SYMBOL_ERROR, GL_ERROR, loc, buf));
    }
    return res;
}

// Calls resolve as a callable, matching __gl_eval_list: a function binding
// wins over a variable of the same name in the same frame.
static gl_value_t *__gl_vm_resolve_callable(gl_value_t *env, gl_value_t *sym_val,
                                            gl_location_t loc) {
    char *name = gl_value_get_symbol(sym_val);
    gl_value_t *res = gl_env_get_callable((gl_env_t *)env->val, name);
    if (res == NULL) {
        char buf[1024];
        char *suggestion = gl_env_suggest_name((gl_env_t *)env->val, name);
        if (suggestion != NULL) {
            snprintf(buf, sizeof(buf), "undefined function '%s' (did you mean '%s'?)", name,
                     suggestion);
            free(suggestion);
        } else {
            snprintf(buf, sizeof(buf), "undefined function '%s'", name);
        }
        gl_diagnostic_report_error(gl_make_error(GL_SYMBOL_ERROR, GL_ERROR, loc, buf));
    }
    return res;
}

// Arrays and vectors are snapshotted so the body can grow or shrink them.
static int __gl_vm_iter_prep(gl_vm_t *vm, gl_location_t loc) {
    gl_value_t *val = *gl_value_vector_at(&vm->stack, vm->stack.size - 1);
    if (val->type == GL_VAL_NIL || val->type == GL_VAL_CONS || val->type == GL_VAL_STRING) {
        return 1;
    }
    if (val->type != GL_VAL_ARRAY && val->type != GL_VAL_VECTOR) {
        gl_diagnostic_report_error(
            gl_make_error(GL_TYPE_ERROR, GL_ERROR, loc,
                          "Expected a collection (list, array, vector, or string) in for form"));
        return 0;
    }

    gl_value_t *snapshot = gl_value_make_vector();
    gl_value_vector_push_back(&vm->stack, snapshot);
    gl_value_vector_t *elems = gl_value_get_vector(snapshot);
    if (val->type == GL_VAL_ARRAY) {
        gl_value_array_t *arr = gl_value_get_array(val);
        for (size_t i = 0; i < arr->size; ++i) {
            gl_value_vector_push_back(elems, gl_value_copy(arr->data[i]));
        }
    } else {
        gl_value_vector_t *vec = gl_value_get_vector(val);
        for (size_t i = 0; i < vec->size; ++i) {
            gl_value_vector_push_back(elems, gl_value_copy(*gl_value_vector_at(vec, i)));
        }
    }
    gl_value_vector_pop_back(&vm->stack);
    gl_value_vector_pop_back(&vm->stack);
    gl_value_vector_push_back(&vm->stack, snapshot);
    return 1;
}

// Returns 1 after pushing the next element, 0 when the walk is done, -1 on error.
static int __gl_vm_iter_next(gl_vm_t *vm, gl_vm_frame_t *frame, uint16_t idx_slot,
                             gl_location_t loc) {
    size_t cursor_idx = frame->base + idx_slot - 1;
    size_t index_idx = frame->base + idx_slot;
    gl_value_t *cursor = *gl_value_vector_at(&vm->stack, cursor_idx);

    if (cursor->type == GL_VAL_NIL) {
        return 0;
    }
    if (cursor->type == GL_VAL_CONS) {
        gl_value_cons_t *cons = cursor->val;
        gl_value_t *cdr = cons->cdr != NULL ? cons->cdr : gl_value_make_nil();
        gl_value_vector_push_back(&vm->stack, gl_value_copy(cons->car));
        *gl_value_vector_at(&vm->stack, cursor_idx) = cdr;
        return 1;
    }
    if (cursor->type == GL_VAL_VECTOR) {
        gl_value_vector_t *vec = gl_value_get_vector(cursor);
        int64_t i = gl_value_get_int(*gl_value_vector_at(&vm->stack, index_idx));
        if (i < 0 || (size_t)i >= vec->size) {
            return 0;
        }
        gl_value_vector_push_back(&vm->stack, gl_value_copy(*gl_value_vector_at(vec, (size_t)i)));
        *gl_value_vector_at(&vm->stack, index_idx) = gl_value_make_int(i + 1);
        return 1;
    }
    if (cursor->type == GL_VAL_STRING) {
        const char *s = gl_value_get_string(cursor);
        size_t slen = strlen(s);
        int64_t i = gl_value_get_int(*gl_value_vector_at(&vm->stack, index_idx));
        if (i < 0 || (size_t)i >= slen) {
            return 0;
        }
        char ch_buf[2] = {s[i], 0};
        gl_value_vector_push_back(&vm->stack, gl_value_make_string(ch_buf));
        *gl_value_vector_at(&vm->stack, index_idx) = gl_value_make_int(i + 1);
        return 1;
    }

    gl_diagnostic_report_error(
        gl_make_error(GL_TYPE_ERROR, GL_ERROR, loc, "Cannot iterate over improper list"));
    return -1;
}

static int __gl_vm_is_local_name(gl_vm_frame_t *frame, const char *name) {
    for (size_t i = 0; i < frame->local_names.size; ++i) {
        if (strcmp(*gl_vm_local_names_at(&frame->local_names, i), name) == 0) {
            return 1;
        }
    }
    return 0;
}

// New bindings created by fallback set land on the overlay; copy them to the
// call frame so they survive the overlay being popped.
static void __gl_vm_promote_bindings(gl_env_t *from, gl_env_t *to, gl_vm_frame_t *frame) {
    gl_value_table_t *vars = from->variables;
    if (vars == NULL || vars->buckets == NULL) {
        return;
    }
    for (size_t i = 0; i < vars->buckets_count; ++i) {
        gl_value_tableBucket_t *bucket = &vars->buckets[i];
        for (size_t j = 0; j < bucket->size; ++j) {
            gl_value_tableEntry_t *entry = gl_value_tableBucket_at(bucket, j);
            if (!__gl_vm_is_local_name(frame, entry->key)) {
                gl_env_set_var(to, entry->key, entry->value);
            }
        }
    }
}

static int __gl_vm_ensure_chunk(gl_function_t *function, int *fallback);
static gl_value_t *__gl_vm_bind_argument(gl_value_t *val);

// Runs the top frame of VM to its GL_OP_RETURN. Returns NULL on error.
static gl_value_t *__gl_vm_dispatch(gl_vm_t *vm) {
    gl_vm_frame_t *frame = gl_vm_frames_at(&vm->frames, vm->frames.size - 1);
    gl_chunk_t *chunk = frame->chunk;

    while (1) {
        size_t instr_offset = frame->ip;
        uint8_t op = gl_chunk_read_u8(chunk, frame->ip++);
        gl_location_t loc = gl_chunk_location_at(chunk, instr_offset);

        switch ((gl_op_t)op) {
        case GL_OP_CONST: {
            uint16_t idx = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_vector_push_back(&vm->stack, *gl_value_vector_at(&chunk->constants, idx));
            break;
        }
        case GL_OP_NIL:
            gl_value_vector_push_back(&vm->stack, gl_value_make_nil());
            break;
        case GL_OP_POP:
            gl_value_vector_pop_back(&vm->stack);
            break;
        case GL_OP_POPN: {
            uint16_t n = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_t *top = gl_value_vector_pop_back(&vm->stack);
            for (size_t i = 0; i < n; ++i) {
                gl_value_vector_pop_back(&vm->stack);
                gl_vm_local_names_pop_back(&frame->local_names);
            }
            gl_value_vector_push_back(&vm->stack, top);
            break;
        }
        case GL_OP_BIND: {
            uint16_t idx = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_t *sym_val = *gl_value_vector_at(&chunk->constants, idx);
            gl_vm_local_names_push_back(&frame->local_names, gl_value_get_symbol(sym_val));
            break;
        }
        case GL_OP_GET_LOCAL: {
            uint16_t slot = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_vector_push_back(&vm->stack,
                                      *gl_value_vector_at(&vm->stack, frame->base + slot));
            break;
        }
        case GL_OP_SET_LOCAL: {
            uint16_t slot = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_t *top = *gl_value_vector_at(&vm->stack, vm->stack.size - 1);
            *gl_value_vector_at(&vm->stack, frame->base + slot) = top;
            // Keep the call-frame params in sync so eval sees assignments.
            gl_env_t *call_env = (gl_env_t *)gl_current_env()->val;
            if (call_env->params != NULL && slot < call_env->param_count) {
                call_env->params[slot].value = top;
            }
            break;
        }
        case GL_OP_GET_GLOBAL: {
            uint16_t idx = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_t *sym_val = *gl_value_vector_at(&chunk->constants, idx);
            gl_value_t *lookup_env = frame->env;
            if (gl_call_stack.size > 0) {
                lookup_env = gl_current_env();
            }
            gl_value_t *res = __gl_vm_resolve_global(lookup_env, sym_val, loc);
            if (res == NULL) {
                return NULL;
            }
            gl_value_vector_push_back(&vm->stack, res);
            break;
        }
        case GL_OP_GET_CALLABLE: {
            uint16_t idx = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_t *sym_val = *gl_value_vector_at(&chunk->constants, idx);
            gl_value_t *res = __gl_vm_resolve_callable(frame->env, sym_val, loc);
            if (res == NULL) {
                return NULL;
            }
            gl_value_vector_push_back(&vm->stack, res);
            break;
        }
        case GL_OP_SET_GLOBAL: {
            uint16_t idx = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_t *sym_val = *gl_value_vector_at(&chunk->constants, idx);
            char *name = gl_value_get_symbol(sym_val);

            gl_env_t *global_env = (gl_env_t *)frame->env->val;
            while (global_env->parent != NULL) {
                global_env = (gl_env_t *)global_env->parent->val;
            }
            if (gl_env_is_const(global_env, name)) {
                char buf[256];
                snprintf(buf, sizeof(buf), "Cannot modify constant '%s'", name);
                gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, loc, buf));
                return NULL;
            }

            gl_value_t *top = *gl_value_vector_at(&vm->stack, vm->stack.size - 1);
            gl_env_set_var(global_env, name, top);
            break;
        }
        case GL_OP_JUMP:
            frame->ip = gl_chunk_read_u16(chunk, frame->ip);
            break;
        case GL_OP_JUMP_IF_FALSE: {
            uint16_t target = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_t *cond = gl_value_vector_pop_back(&vm->stack);
            if (gl_value_get_bool(cond) == 0) {
                frame->ip = target;
            }
            break;
        }
        case GL_OP_CALL:
        case GL_OP_TAIL_CALL: {
            uint8_t argc = gl_chunk_read_u8(chunk, frame->ip);
            frame->ip += 1;

            // A plain compiled function runs in a frame of this VM instead of nesting another
            // run. A tail call replaces the current frame.
            gl_value_t *target = *gl_value_vector_at(&vm->stack, vm->stack.size - argc - 1);
            if (target != NULL && target->type == GL_VAL_FUNCTION) {
                gl_function_t *function = gl_value_get_function(target);
                int fallback = 0;
                if (!function->has_rest && function->min_args == function->max_args &&
                    argc == function->min_args && __gl_vm_ensure_chunk(function, &fallback)) {
                    size_t callee_idx = vm->stack.size - argc - 1;
                    int is_tail = op == GL_OP_TAIL_CALL &&
                                  (vm->owns_call_frame || vm->frames.size > 1) &&
                                  gl_call_stack.size > 0;
                    gl_value_t *env = function->closure ? function->closure : gl_global_env;

                    if (!is_tail && !gl_eval_depth_enter(loc)) {
                        return NULL;
                    }
                    for (size_t i = 0; i < argc; ++i) {
                        gl_value_t **slot = gl_value_vector_at(&vm->stack, callee_idx + 1 + i);
                        *slot = __gl_vm_bind_argument(*slot);
                    }

                    gl_init_call_stack();
                    if (is_tail) {
                        gl_call_stack_pop_call();
                    }
                    gl_call_stack_push_call_at(target, loc);
                    gl_env_t *call_env = (gl_env_t *)gl_current_env()->val;
                    for (size_t i = 0; i < argc; ++i) {
                        gl_env_bind_param(call_env, function->params->data[i]->name,
                                          *gl_value_vector_at(&vm->stack, callee_idx + 1 + i));
                    }

                    if (is_tail) {
                        for (size_t i = 0; i < argc; ++i) {
                            *gl_value_vector_at(&vm->stack, frame->base + i) =
                                *gl_value_vector_at(&vm->stack, callee_idx + 1 + i);
                        }
                        vm->stack.size = frame->base + argc;
                        while (frame->local_names.size > 0) {
                            gl_vm_local_names_pop_back(&frame->local_names);
                        }
                        --chunk->active;
                        ++function->chunk->active;
                        chunk = function->chunk;
                        frame->chunk = chunk;
                        frame->ip = 0;
                        frame->env = env;
                    } else {
                        gl_vm_frame_t next = {
                            .chunk = function->chunk, .ip = 0, .base = callee_idx + 1, .env = env};
                        gl_vm_local_names_init(&next.local_names, NULL);
                        ++function->chunk->active;
                        gl_vm_frames_push_back(&vm->frames, next);
                        frame = gl_vm_frames_at(&vm->frames, vm->frames.size - 1);
                        chunk = frame->chunk;
                    }
                    break;
                }
            }

            gl_function_args_t argv;
            gl_function_args_init(&argv, argc, gl_function_arg_free);
            for (size_t i = 0; i < argc; ++i) {
                gl_value_t *val = gl_value_vector_pop_back(&vm->stack);
                gl_function_arg_t *arg = gl_xmalloc(sizeof(gl_function_arg_t));
                arg->val = val;
                arg->location =
                    gl_chunk_call_arg_location(chunk, instr_offset, (uint8_t)(argc - 1 - i), loc);
                argv.data[argc - 1 - i] = arg;
            }
            gl_value_t *callee = gl_value_vector_pop_back(&vm->stack);

            if (!gl_eval_depth_enter(loc)) {
                gl_function_args_destroy(&argv);
                return NULL;
            }
            gl_value_t *res = gl_call_function(loc, callee, &argv);
            gl_eval_depth_leave();
            gl_function_args_destroy(&argv);
            if (res == NULL) {
                return NULL;
            }
            gl_value_vector_push_back(&vm->stack, res);
            break;
        }
        case GL_OP_ARRAY: {
            uint16_t n = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_array_t *arr = gl_xmalloc(sizeof(gl_value_array_t));
            gl_value_array_init(arr, n, NULL);
            for (size_t i = 0; i < n; ++i) {
                arr->data[n - 1 - i] = *gl_value_vector_at(&vm->stack, vm->stack.size - 1 - i);
            }
            for (size_t i = 0; i < n; ++i) {
                gl_value_vector_pop_back(&vm->stack);
            }
            gl_value_vector_push_back(&vm->stack, gl_value_make_array_from(arr));
            break;
        }
        case GL_OP_VECTOR: {
            uint16_t n = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_vector_t *vec = gl_xmalloc(sizeof(gl_value_vector_t));
            gl_value_vector_init(vec, NULL);
            for (size_t i = 0; i < n; ++i) {
                gl_value_vector_push_back(vec,
                                          *gl_value_vector_at(&vm->stack, vm->stack.size - n + i));
            }
            for (size_t i = 0; i < n; ++i) {
                gl_value_vector_pop_back(&vm->stack);
            }
            gl_value_vector_push_back(&vm->stack, gl_value_make_vector_from(vec));
            break;
        }
        case GL_OP_RETURN: {
            gl_value_t *ret = gl_value_vector_pop_back(&vm->stack);
            if (vm->frames.size == 1) {
                return ret;
            }
            --chunk->active;
            vm->stack.size = frame->base - 1;
            __gl_vm_frame_destroy(frame);
            gl_vm_frames_pop_back(&vm->frames);
            gl_call_stack_pop_call();
            gl_eval_depth_leave();
            frame = gl_vm_frames_at(&vm->frames, vm->frames.size - 1);
            chunk = frame->chunk;
            gl_value_vector_push_back(&vm->stack, ret);
            break;
        }
        case GL_OP_EVAL_AST: {
            uint16_t idx = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_ast_node_t *node = *gl_chunk_ast_nodes_at(&chunk->ast_nodes, idx);
            gl_value_t *parent_env = frame->env;
            if (gl_call_stack.size > 0) {
                parent_env = gl_current_env();
            }
            gl_value_t *eval_env = parent_env;
            if (frame->local_names.size > 0) {
                eval_env = gl_value_make_env(gl_make_env(parent_env));
                for (size_t i = 0; i < frame->local_names.size; ++i) {
                    gl_env_set_var((gl_env_t *)eval_env->val,
                                   *gl_vm_local_names_at(&frame->local_names, i),
                                   *gl_value_vector_at(&vm->stack, frame->base + i));
                }
            }
            gl_call_stack_push_env(eval_env, NULL, NULL);
            gl_value_t *res = gl_eval(node);
            if (frame->local_names.size > 0) {
                for (size_t i = 0; i < frame->local_names.size; ++i) {
                    gl_value_t *bound = gl_env_get_var(
                        (gl_env_t *)eval_env->val, *gl_vm_local_names_at(&frame->local_names, i));
                    if (bound != NULL) {
                        *gl_value_vector_at(&vm->stack, frame->base + i) = bound;
                    }
                }
                __gl_vm_promote_bindings((gl_env_t *)eval_env->val, (gl_env_t *)parent_env->val,
                                         frame);
            }
            gl_call_stack_pop_env();
            if (res == NULL) {
                return NULL;
            }
            gl_value_vector_push_back(&vm->stack, res);
            break;
        }
        case GL_OP_ITER_PREP:
            if (!__gl_vm_iter_prep(vm, loc)) {
                return NULL;
            }
            break;
        case GL_OP_ITER_NEXT: {
            uint16_t idx_slot = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            uint16_t target = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            int step = __gl_vm_iter_next(vm, frame, idx_slot, loc);
            if (step < 0) {
                return NULL;
            }
            if (step == 0) {
                frame->ip = target;
            }
            break;
        }
        }
    }
}

static gl_value_t *__gl_vm_execute(gl_chunk_t *chunk, gl_value_t *env,
                                   gl_value_vector_t *initial_locals, int owns_call_frame) {
    gl_vm_t vm;
    vm.owns_call_frame = owns_call_frame;
    gl_value_vector_init(&vm.stack, NULL);
    gl_vm_frames_init(&vm.frames, __gl_vm_frame_destroy);
    vm.prev = gl_active_vm;

    if (initial_locals != NULL) {
        for (size_t i = 0; i < initial_locals->size; ++i) {
            gl_value_vector_push_back(&vm.stack, *gl_value_vector_at(initial_locals, i));
        }
    }

    gl_vm_frame_t frame = {.chunk = chunk, .ip = 0, .base = 0, .env = env};
    gl_vm_local_names_init(&frame.local_names, NULL);
    gl_vm_frames_push_back(&vm.frames, frame);

    gl_active_vm = &vm;

    ++chunk->active;
    gl_value_t *res = __gl_vm_dispatch(&vm);
    // An error leaves nested frames behind; their calls were counted toward the depth limit.
    for (size_t i = vm.frames.size; i > 0; --i) {
        --gl_vm_frames_at(&vm.frames, i - 1)->chunk->active;
        if (i > 1) {
            gl_eval_depth_leave();
        }
    }

    gl_active_vm = vm.prev;

    gl_vm_frames_destroy(&vm.frames);
    gl_value_vector_destroy(&vm.stack);

    return res;
}

gl_value_t *gl_vm_run(gl_chunk_t *chunk, gl_value_t *env, gl_value_vector_t *initial_locals) {
    return __gl_vm_execute(chunk, env, initial_locals, 0);
}

// Collections that can change in place are copied, matching the tree-walker.
static gl_value_t *__gl_vm_bind_argument(gl_value_t *val) {
    return gl_value_is_shareable(val) ? val : gl_value_copy(val);
}

// Fills LOCALS for required, optional and rest parameters. Optional defaults
// are evaluated in the current call frame so they can see earlier parameters.
static int __gl_vm_bind_params(gl_function_t *function, gl_function_args_t *argv,
                               gl_value_vector_t *locals) {
    size_t argc = argv != NULL ? argv->size : 0;
    size_t arg_idx = 0;
    gl_env_t *call_env = (gl_env_t *)gl_current_env()->val;

    if (function->params == NULL) {
        return 1;
    }

    for (size_t i = 0; i < function->params->size; ++i) {
        gl_function_param_t *p = function->params->data[i];
        gl_value_t *val = NULL;

        if (p->kind == GL_PARAM_REQUIRED) {
            if (argv == NULL || arg_idx >= argc) {
                return 0;
            }
            val = __gl_vm_bind_argument(argv->data[arg_idx++]->val);
        } else if (p->kind == GL_PARAM_OPTIONAL) {
            if (argv != NULL && arg_idx < argc) {
                val = __gl_vm_bind_argument(argv->data[arg_idx++]->val);
            } else if (p->default_val != NULL) {
                val = gl_eval(p->default_val);
                if (val == NULL) {
                    return 0;
                }
                val = __gl_vm_bind_argument(val);
            } else {
                val = gl_value_make_nil();
            }
        } else {
            gl_value_t *rest = gl_value_make_nil();
            if (argv != NULL) {
                for (size_t j = argc; j > arg_idx; --j) {
                    rest =
                        gl_value_make_cons_raw(__gl_vm_bind_argument(argv->data[j - 1]->val), rest);
                }
            }
            val = rest;
            arg_idx = argc;
        }

        gl_value_vector_push_back(locals, val);
        gl_env_bind_param(call_env, p->name, val);
    }
    return 1;
}

// Prepares FUNCTION for a VM run. Returns 1 when the chunk is ready; sets
// *fallback when the tree-walker must run instead.
static int __gl_vm_ensure_chunk(gl_function_t *function, int *fallback) {
    *fallback = 0;

    // The chunk holds macro expansions from compile time; recompile after a macro changed.
    if (function->chunk != NULL && function->chunk->macro_epoch != gl_macro_epoch) {
        if (function->chunk->active > 0) {
            *fallback = 1;
            return 0;
        }
        gl_chunk_destroy(function->chunk);
        free(function->chunk);
        function->chunk = NULL;
    }

    if (function->chunk == NULL) {
        size_t param_count = function->params ? function->params->size : 0;
        char **params = NULL;
        if (param_count > 0) {
            params = gl_xmalloc(param_count * sizeof(char *));
            for (size_t i = 0; i < param_count; ++i) {
                params[i] = function->params->data[i]->name;
            }
        }

        int used_fallback = 0;
        gl_chunk_t *chunk =
            gl_compile_body(function->tree, params, param_count, gl_global_env, &used_fallback);
        free(params);

        // A chunk that used the fallback cannot see VM stack slots. Params and
        // let locals both live only on that stack, so any fallback form skips
        // the VM, including in a function with no parameters.
        if (used_fallback) {
            gl_chunk_destroy(chunk);
            free(chunk);
            *fallback = 1;
            return 0;
        }

        function->chunk = chunk;
        function->chunk_used_fallback = used_fallback;
    }

    return 1;
}

gl_value_t *gl_vm_call_function(gl_function_t *function, gl_function_args_t *argv, int *fallback) {
    if (!__gl_vm_ensure_chunk(function, fallback)) {
        return NULL;
    }

    // Parameters behave as copies of mutable arguments, matching the tree-walker.
    size_t root_mark = gl_gc_root_mark();
    gl_value_vector_t locals;
    gl_value_vector_init(&locals, NULL);
    if (function->has_rest || function->min_args != function->max_args) {
        if (!__gl_vm_bind_params(function, argv, &locals)) {
            gl_value_vector_destroy(&locals);
            return NULL;
        }
    } else if (argv != NULL) {
        for (size_t i = 0; i < argv->size; ++i) {
            gl_value_t *val = argv->data[i]->val;
            gl_value_t *bound = gl_value_is_shareable(val) ? val : gl_value_copy(val);
            gl_gc_push_root(bound);
            gl_value_vector_push_back(&locals, bound);
        }
    }

    gl_value_t *env = function->closure ? function->closure : gl_global_env;
    gl_value_t *res = __gl_vm_execute(function->chunk, env, &locals, 1);
    gl_value_vector_destroy(&locals);
    gl_gc_roots_release(root_mark);
    return res;
}
