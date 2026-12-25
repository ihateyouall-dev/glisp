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

VECTOR_DEFINE(gl_vm_frame_t, gl_vm_frames)

gl_vm_t *gl_active_vm = NULL;
int gl_vm_enabled = 0;
static int __gl_vm_track_active = 0;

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

// Prepares FUNCTION for a VM run. Returns 1 when the chunk is ready; sets
// *fallback when the tree-walker must run instead.
static int __gl_vm_ensure_chunk(gl_function_t *function, int *fallback) {
    *fallback = 0;

    if (function->has_rest || function->min_args != function->max_args) {
        *fallback = 1;
        return 0;
    }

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

        if (used_fallback && param_count > 0) {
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

static gl_value_t *__gl_vm_dispatch(gl_vm_t *vm) {
    while (1) {
        gl_vm_frame_t *frame = gl_vm_frames_at(&vm->frames, vm->frames.size - 1);
        gl_chunk_t *chunk = frame->chunk;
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
            break;
        }
        case GL_OP_GET_GLOBAL: {
            uint16_t idx = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_value_t *sym_val = *gl_value_vector_at(&chunk->constants, idx);
            gl_value_t *res = __gl_vm_resolve_global(frame->env, sym_val, loc);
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
        case GL_OP_CALL: {
            uint8_t argc = gl_chunk_read_u8(chunk, frame->ip);
            frame->ip += 1;

            gl_function_args_t argv;
            gl_function_args_init(&argv, argc, gl_function_arg_free);
            for (size_t i = 0; i < argc; ++i) {
                gl_value_t *val = gl_value_vector_pop_back(&vm->stack);
                gl_function_arg_t *arg = gl_xmalloc(sizeof(gl_function_arg_t));
                arg->val = val;
                arg->location = loc;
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
        case GL_OP_TAIL_CALL: {
            uint8_t argc = gl_chunk_read_u8(chunk, frame->ip);
            frame->ip += 1;

            gl_function_args_t argv;
            gl_function_args_init(&argv, argc, gl_function_arg_free);
            for (size_t i = 0; i < argc; ++i) {
                gl_value_t *val = gl_value_vector_pop_back(&vm->stack);
                gl_function_arg_t *arg = gl_xmalloc(sizeof(gl_function_arg_t));
                arg->val = val;
                arg->location = loc;
                argv.data[argc - 1 - i] = arg;
            }
            gl_value_t *callee = gl_value_vector_pop_back(&vm->stack);

            // Reuse this dispatch loop only for a compiled user function that
            // already has a call frame to replace.
            if (callee != NULL && callee->type == GL_VAL_FUNCTION && gl_call_stack.size > 0) {
                gl_function_t *function = callee->val;
                size_t nargs = argv.size;
                if (nargs >= function->min_args &&
                    (function->has_rest || nargs <= function->max_args)) {
                    size_t root_mark = gl_gc_root_mark();
                    int fallback = 0;
                    gl_gc_push_root(callee);
                    for (size_t i = 0; i < argv.size; ++i) {
                        gl_gc_push_root(argv.data[i]->val);
                    }
                    if (__gl_vm_ensure_chunk(function, &fallback)) {
                        gl_chunk_t *next = function->chunk;
                        gl_value_t *env = function->closure ? function->closure : gl_global_env;

                        if (chunk->active > 0) {
                            --chunk->active;
                        }
                        gl_call_stack_pop_call();
                        gl_call_stack_push_call_at(callee, loc);

                        while (vm->stack.size > 0) {
                            gl_value_vector_pop_back(&vm->stack);
                        }
                        for (size_t i = 0; i < argv.size; ++i) {
                            gl_value_vector_push_back(&vm->stack, argv.data[i]->val);
                        }

                        frame->chunk = next;
                        frame->ip = 0;
                        frame->base = 0;
                        frame->env = env;
                        ++next->active;
                        gl_function_args_destroy(&argv);
                        gl_gc_roots_release(root_mark);
                        break;
                    }
                    gl_gc_roots_release(root_mark);
                }
            }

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
            return res;
        }
        case GL_OP_RETURN:
            return gl_value_vector_pop_back(&vm->stack);
        case GL_OP_EVAL_AST: {
            uint16_t idx = gl_chunk_read_u16(chunk, frame->ip);
            frame->ip += 2;
            gl_ast_node_t *node = *gl_chunk_ast_nodes_at(&chunk->ast_nodes, idx);
            gl_call_stack_push_env(frame->env, NULL, NULL);
            gl_value_t *res = gl_eval(node);
            gl_call_stack_pop_env();
            if (res == NULL) {
                return NULL;
            }
            gl_value_vector_push_back(&vm->stack, res);
            break;
        }
        }
    }
}

gl_value_t *gl_vm_run(gl_chunk_t *chunk, gl_value_t *env, gl_value_vector_t *initial_locals) {
    gl_vm_t vm;
    gl_value_vector_init(&vm.stack, NULL);
    gl_vm_frames_init(&vm.frames, NULL);
    vm.prev = gl_active_vm;

    if (initial_locals != NULL) {
        for (size_t i = 0; i < initial_locals->size; ++i) {
            gl_value_vector_push_back(&vm.stack, *gl_value_vector_at(initial_locals, i));
        }
    }

    gl_vm_frames_push_back(&vm.frames,
                           (gl_vm_frame_t){.chunk = chunk, .ip = 0, .base = 0, .env = env});

    int track_active = __gl_vm_track_active;
    __gl_vm_track_active = 0;
    gl_active_vm = &vm;

    gl_value_t *res = __gl_vm_dispatch(&vm);

    gl_active_vm = vm.prev;

    if (track_active) {
        gl_vm_frame_t *frame = gl_vm_frames_at(&vm.frames, vm.frames.size - 1);
        --frame->chunk->active;
    }

    gl_vm_frames_destroy(&vm.frames);
    gl_value_vector_destroy(&vm.stack);

    return res;
}

gl_value_t *gl_vm_call_function(gl_function_t *function, gl_function_args_t *argv, int *fallback) {
    if (!__gl_vm_ensure_chunk(function, fallback)) {
        return NULL;
    }

    gl_value_vector_t locals;
    gl_value_vector_init(&locals, NULL);
    if (argv != NULL) {
        for (size_t i = 0; i < argv->size; ++i) {
            gl_value_vector_push_back(&locals, argv->data[i]->val);
        }
    }

    gl_value_t *env = function->closure ? function->closure : gl_global_env;
    gl_location_t loc = function->tree != NULL ? function->tree->location : (gl_location_t){0};
    ++function->chunk->active;
    if (!gl_eval_depth_enter(loc)) {
        --function->chunk->active;
        gl_value_vector_destroy(&locals);
        return NULL;
    }
    __gl_vm_track_active = 1;
    gl_value_t *res = gl_vm_run(function->chunk, env, &locals);
    gl_eval_depth_leave();
    gl_value_vector_destroy(&locals);
    return res;
}
