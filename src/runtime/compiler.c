/**
 * @file compiler.c
 * @brief Compiles a function body's AST into a bytecode chunk.
 */

#include "compiler.h"

#include "env.h"
#include "eval.h"
#include "memory.h"
#include "utils/alloc.h"

#include <string.h>

// Compile-time scope: locals are resolved to stack slots by position, in the
// same order the VM pushes params/let values, so no run-time lookup is needed.
typedef struct {
    gl_chunk_t *chunk;
    gl_value_t *env;
    char **locals;
    size_t locals_count;
    size_t locals_capacity;
    int used_fallback;
} gl_compiler_t;

static int __gl_compiler_proper_list(gl_ast_node_t *list) {
    while (list != NULL && list->type == GL_AST_CONS) {
        list = list->value.cons.cdr;
    }
    return list == NULL || list->type == GL_AST_NIL;
}

static void __gl_compiler_add_local(gl_compiler_t *c, char *name) {
    if (c->locals_count == c->locals_capacity) {
        size_t capacity = c->locals_capacity == 0 ? 4 : c->locals_capacity * 2;
        c->locals = gl_xrealloc(c->locals, capacity * sizeof(char *));
        c->locals_capacity = capacity;
    }
    c->locals[c->locals_count++] = name;
}

// Locals shadow by position: the most recently added one with this name wins,
// matching how a nested let shadows an outer binding of the same name.
static int __gl_compiler_resolve_local(gl_compiler_t *c, const char *name) {
    for (size_t i = c->locals_count; i > 0; --i) {
        if (strcmp(c->locals[i - 1], name) == 0) {
            return (int)(i - 1);
        }
    }
    return -1;
}

static void __gl_compile_expr(gl_compiler_t *c, gl_ast_node_t *node, int tail);
static void __gl_compile_progn(gl_compiler_t *c, gl_ast_node_t *body, gl_location_t empty_loc,
                               int tail);

static void __gl_compile_bind(gl_compiler_t *c, char *name, gl_location_t loc) {
    size_t idx = gl_chunk_add_constant(c->chunk, gl_value_make_symbol(name));
    gl_chunk_write_u16(c->chunk, GL_OP_BIND, (uint16_t)idx, loc);
}

static void __gl_compile_fallback(gl_compiler_t *c, gl_ast_node_t *node) {
    size_t idx = gl_chunk_add_ast_node(c->chunk, node);
    gl_chunk_write_u16(c->chunk, GL_OP_EVAL_AST, (uint16_t)idx, node->location);
    c->used_fallback = 1;
}

// Compiles BODY as an implicit progn: every expression but the last is
// discarded, the last is left on the stack for the caller to consume.
static void __gl_compile_progn(gl_compiler_t *c, gl_ast_node_t *body, gl_location_t empty_loc,
                               int tail) {
    if (body == NULL || body->type != GL_AST_CONS) {
        gl_chunk_write_op(c->chunk, GL_OP_NIL, empty_loc);
        return;
    }

    gl_ast_node_t *cur = body;
    while (1) {
        gl_ast_node_t *expr = cur->value.cons.car;
        gl_ast_node_t *rest = cur->value.cons.cdr;
        int is_last = rest == NULL || rest->type != GL_AST_CONS;

        __gl_compile_expr(c, expr, is_last ? tail : 0);
        if (is_last) {
            break;
        }
        gl_chunk_write_op(c->chunk, GL_OP_POP, expr->location);
        cur = rest;
    }
}

static void __gl_compile_if(gl_compiler_t *c, gl_ast_node_t *node, int tail) {
    gl_ast_node_t *args = node->value.cons.cdr;
    if (args == NULL || args->type != GL_AST_CONS || args->value.cons.cdr == NULL ||
        args->value.cons.cdr->type != GL_AST_CONS || !__gl_compiler_proper_list(args)) {
        __gl_compile_fallback(c, node);
        return;
    }

    gl_ast_node_t *condition = args->value.cons.car;
    gl_ast_node_t *then_branch = args->value.cons.cdr->value.cons.car;
    gl_ast_node_t *else_rest = args->value.cons.cdr->value.cons.cdr;

    __gl_compile_expr(c, condition, 0);
    size_t jf_operand = gl_chunk_write_u16(c->chunk, GL_OP_JUMP_IF_FALSE, 0, node->location);

    __gl_compile_expr(c, then_branch, tail);
    size_t jmp_operand = gl_chunk_write_u16(c->chunk, GL_OP_JUMP, 0, node->location);

    gl_chunk_patch_u16(c->chunk, jf_operand, (uint16_t)c->chunk->code.size);
    // Multiple alternates run in order; the last value is the result.
    if (else_rest != NULL && else_rest->type == GL_AST_CONS) {
        __gl_compile_progn(c, else_rest, node->location, tail);
    } else {
        gl_chunk_write_op(c->chunk, GL_OP_NIL, node->location);
    }

    gl_chunk_patch_u16(c->chunk, jmp_operand, (uint16_t)c->chunk->code.size);
}

// Only the (name init) binding form is supported; a bare name or any other
// shape falls back whole, rather than compiling some bindings and not others.
static void __gl_compile_let(gl_compiler_t *c, gl_ast_node_t *node) {
    gl_ast_node_t *args = node->value.cons.cdr;
    if (args == NULL || args->type != GL_AST_CONS) {
        __gl_compile_fallback(c, node);
        return;
    }

    gl_ast_node_t *bindings = args->value.cons.car;
    size_t saved_locals = c->locals_count;

    if (!__gl_compiler_proper_list(args) || !__gl_compiler_proper_list(bindings)) {
        __gl_compile_fallback(c, node);
        return;
    }

    gl_ast_node_t *cur = bindings;
    while (cur != NULL && cur->type == GL_AST_CONS) {
        gl_ast_node_t *binding = cur->value.cons.car;
        if (binding == NULL || binding->type != GL_AST_CONS || binding->value.cons.car == NULL ||
            binding->value.cons.car->type != GL_AST_SYMBOL || binding->value.cons.cdr == NULL ||
            binding->value.cons.cdr->type != GL_AST_CONS) {
            __gl_compile_fallback(c, node);
            return;
        }
        gl_ast_node_t *init_rest = binding->value.cons.cdr->value.cons.cdr;
        char *name = binding->value.cons.car->value.symbol;
        if (init_rest == NULL || init_rest->type != GL_AST_NIL ||
            gl_env_is_const((gl_env_t *)c->env->val, name)) {
            __gl_compile_fallback(c, node);
            return;
        }
        cur = cur->value.cons.cdr;
    }

    // let evaluates every initializer in the outer scope, then binds.
    cur = bindings;
    while (cur != NULL && cur->type == GL_AST_CONS) {
        gl_ast_node_t *binding = cur->value.cons.car;
        __gl_compile_expr(c, binding->value.cons.cdr->value.cons.car, 0);
        cur = cur->value.cons.cdr;
    }
    cur = bindings;
    while (cur != NULL && cur->type == GL_AST_CONS) {
        gl_ast_node_t *binding = cur->value.cons.car;
        __gl_compiler_add_local(c, binding->value.cons.car->value.symbol);
        __gl_compile_bind(c, binding->value.cons.car->value.symbol, node->location);
        cur = cur->value.cons.cdr;
    }

    // Bound values stay under the body result. POPN drops them so the next
    // let in this chunk reuses the same slots.
    __gl_compile_progn(c, args->value.cons.cdr, node->location, 0);
    size_t bound = c->locals_count - saved_locals;
    if (bound > 0) {
        gl_chunk_write_u16(c->chunk, GL_OP_POPN, (uint16_t)bound, node->location);
    }
    c->locals_count = saved_locals;
}

// let* binds each name before the next initializer is compiled, so a later
// init can read an earlier binding of the same form.
static void __gl_compile_let_star(gl_compiler_t *c, gl_ast_node_t *node) {
    gl_ast_node_t *args = node->value.cons.cdr;
    if (args == NULL || args->type != GL_AST_CONS) {
        __gl_compile_fallback(c, node);
        return;
    }

    gl_ast_node_t *bindings = args->value.cons.car;
    size_t saved_locals = c->locals_count;

    gl_ast_node_t *cur = bindings;
    while (cur != NULL && cur->type == GL_AST_CONS) {
        gl_ast_node_t *binding = cur->value.cons.car;
        if (binding == NULL || binding->type != GL_AST_CONS || binding->value.cons.car == NULL ||
            binding->value.cons.car->type != GL_AST_SYMBOL || binding->value.cons.cdr == NULL ||
            binding->value.cons.cdr->type != GL_AST_CONS) {
            __gl_compile_fallback(c, node);
            return;
        }
        cur = cur->value.cons.cdr;
    }

    cur = bindings;
    while (cur != NULL && cur->type == GL_AST_CONS) {
        gl_ast_node_t *binding = cur->value.cons.car;
        __gl_compile_expr(c, binding->value.cons.cdr->value.cons.car, 0);
        __gl_compiler_add_local(c, binding->value.cons.car->value.symbol);
        __gl_compile_bind(c, binding->value.cons.car->value.symbol, node->location);
        cur = cur->value.cons.cdr;
    }

    __gl_compile_progn(c, args->value.cons.cdr, node->location, 0);
    size_t bound = c->locals_count - saved_locals;
    if (bound > 0) {
        gl_chunk_write_u16(c->chunk, GL_OP_POPN, (uint16_t)bound, node->location);
    }
    c->locals_count = saved_locals;
}

// (set var val) where var is a local: compile val, SET_LOCAL slot. Falls back
// for globals so the env machinery handles the assignment there.
static void __gl_compile_set(gl_compiler_t *c, gl_ast_node_t *node) {
    gl_ast_node_t *args = node->value.cons.cdr;
    if (args == NULL || args->type != GL_AST_CONS) {
        __gl_compile_fallback(c, node);
        return;
    }
    gl_ast_node_t *var = args->value.cons.car;
    gl_ast_node_t *rest = args->value.cons.cdr;
    if (var == NULL || var->type != GL_AST_SYMBOL || rest == NULL || rest->type != GL_AST_CONS) {
        __gl_compile_fallback(c, node);
        return;
    }
    if (!__gl_compiler_proper_list(args) ||
        (rest->value.cons.cdr != NULL && rest->value.cons.cdr->type == GL_AST_CONS)) {
        __gl_compile_fallback(c, node);
        return;
    }
    int slot = __gl_compiler_resolve_local(c, var->value.symbol);
    if (slot < 0) {
        __gl_compile_fallback(c, node);
        return;
    }
    __gl_compile_expr(c, rest->value.cons.car, 0);
    gl_chunk_write_u16(c->chunk, GL_OP_SET_LOCAL, (uint16_t)slot, node->location);
}

// (while cond body...): compile as a backward-jump loop; returns nil.
static void __gl_compile_while(gl_compiler_t *c, gl_ast_node_t *node) {
    gl_ast_node_t *args = node->value.cons.cdr;
    if (args == NULL || args->type != GL_AST_CONS) {
        __gl_compile_fallback(c, node);
        return;
    }
    gl_ast_node_t *condition = args->value.cons.car;
    gl_ast_node_t *body = args->value.cons.cdr;

    size_t loop_start = c->chunk->code.size;
    __gl_compile_expr(c, condition, 0);
    size_t jf_operand = gl_chunk_write_u16(c->chunk, GL_OP_JUMP_IF_FALSE, 0, node->location);

    for (gl_ast_node_t *cur = body; cur != NULL && cur->type == GL_AST_CONS;
         cur = cur->value.cons.cdr) {
        __gl_compile_expr(c, cur->value.cons.car, 0);
        gl_chunk_write_op(c->chunk, GL_OP_POP, cur->value.cons.car->location);
    }
    gl_chunk_write_u16(c->chunk, GL_OP_JUMP, (uint16_t)loop_start, node->location);
    gl_chunk_patch_u16(c->chunk, jf_operand, (uint16_t)c->chunk->code.size);
    gl_chunk_write_op(c->chunk, GL_OP_NIL, node->location);
}

// (for (var coll) body...): walk coll, bind var each step, return nil. Hidden
// cursor and index slots sit under var so a nested let still sees stable slots.
static void __gl_compile_for(gl_compiler_t *c, gl_ast_node_t *node) {
    gl_ast_node_t *args = node->value.cons.cdr;
    if (args == NULL || args->type != GL_AST_CONS) {
        __gl_compile_fallback(c, node);
        return;
    }
    gl_ast_node_t *iter_node = args->value.cons.car;
    if (iter_node == NULL || iter_node->type != GL_AST_CONS) {
        __gl_compile_fallback(c, node);
        return;
    }
    gl_ast_node_t *iter_name = iter_node->value.cons.car;
    if (iter_name == NULL || iter_name->type != GL_AST_SYMBOL) {
        __gl_compile_fallback(c, node);
        return;
    }
    if (gl_env_is_const((gl_env_t *)c->env->val, iter_name->value.symbol)) {
        __gl_compile_fallback(c, node);
        return;
    }
    gl_ast_node_t *coll_cons = iter_node->value.cons.cdr;
    if (coll_cons == NULL || coll_cons->type != GL_AST_CONS ||
        (coll_cons->value.cons.cdr != NULL && coll_cons->value.cons.cdr->type != GL_AST_NIL)) {
        __gl_compile_fallback(c, node);
        return;
    }

    size_t saved_locals = c->locals_count;
    gl_ast_node_t *coll_node = coll_cons->value.cons.car;
    __gl_compile_expr(c, coll_node, 0);
    gl_chunk_write_op(c->chunk, GL_OP_ITER_PREP, coll_node->location);
    __gl_compiler_add_local(c, "");
    __gl_compile_bind(c, "", node->location);
    size_t zero = gl_chunk_add_constant(c->chunk, gl_value_make_int(0));
    gl_chunk_write_u16(c->chunk, GL_OP_CONST, (uint16_t)zero, node->location);
    __gl_compiler_add_local(c, "");
    __gl_compile_bind(c, "", node->location);
    gl_chunk_write_op(c->chunk, GL_OP_NIL, node->location);
    __gl_compiler_add_local(c, iter_name->value.symbol);
    __gl_compile_bind(c, iter_name->value.symbol, node->location);

    uint16_t idx_slot = (uint16_t)(saved_locals + 1);
    uint16_t var_slot = (uint16_t)(saved_locals + 2);
    size_t loop_start = c->chunk->code.size;
    gl_chunk_write_u16(c->chunk, GL_OP_ITER_NEXT, idx_slot, coll_node->location);
    size_t end_operand = gl_chunk_emit_u16(c->chunk, 0);
    gl_chunk_write_u16(c->chunk, GL_OP_SET_LOCAL, var_slot, node->location);
    gl_chunk_write_op(c->chunk, GL_OP_POP, node->location);

    for (gl_ast_node_t *cur = args->value.cons.cdr; cur != NULL && cur->type == GL_AST_CONS;
         cur = cur->value.cons.cdr) {
        __gl_compile_expr(c, cur->value.cons.car, 0);
        gl_chunk_write_op(c->chunk, GL_OP_POP, cur->value.cons.car->location);
    }
    gl_chunk_write_u16(c->chunk, GL_OP_JUMP, (uint16_t)loop_start, node->location);
    gl_chunk_patch_u16(c->chunk, end_operand, (uint16_t)c->chunk->code.size);
    gl_chunk_write_op(c->chunk, GL_OP_NIL, node->location);
    gl_chunk_write_u16(c->chunk, GL_OP_POPN, 3, node->location);
    c->locals_count = saved_locals;
}

static void __gl_compile_call_args(gl_compiler_t *c, gl_ast_node_t *args, gl_location_t loc,
                                   int tail) {
    uint8_t argc = 0;
    for (gl_ast_node_t *cur = args; cur != NULL && cur->type == GL_AST_CONS;
         cur = cur->value.cons.cdr) {
        __gl_compile_expr(c, cur->value.cons.car, 0);
        ++argc;
    }
    size_t call_offset =
        gl_chunk_write_u8(c->chunk, tail ? GL_OP_TAIL_CALL : GL_OP_CALL, argc, loc);
    gl_chunk_add_call_site(c->chunk, call_offset, args, argc);
}

static void __gl_compile_call(gl_compiler_t *c, gl_ast_node_t *head, gl_ast_node_t *args,
                              gl_location_t loc, int tail) {
    size_t idx = gl_chunk_add_constant(c->chunk, gl_value_make_symbol(head->value.symbol));
    gl_chunk_write_u16(c->chunk, GL_OP_GET_CALLABLE, (uint16_t)idx, loc);
    __gl_compile_call_args(c, args, loc, tail);
}

// A local shadows a special form or global of the same name, so the callee is
// the stack slot rather than a hardcoded form or GET_GLOBAL.
static void __gl_compile_local_call(gl_compiler_t *c, int slot, gl_ast_node_t *args,
                                    gl_location_t loc, int tail) {
    gl_chunk_write_u16(c->chunk, GL_OP_GET_LOCAL, (uint16_t)slot, loc);
    __gl_compile_call_args(c, args, loc, tail);
}

// (quote x): x is already known at compile time — push it as a constant.
// Falls back for 0 or 2+ arguments so the tree-walker can report the error.
static void __gl_compile_quote(gl_compiler_t *c, gl_ast_node_t *node) {
    gl_ast_node_t *args = node->value.cons.cdr;
    if (args == NULL || args->type != GL_AST_CONS ||
        (args->value.cons.cdr != NULL && args->value.cons.cdr->type == GL_AST_CONS)) {
        __gl_compile_fallback(c, node);
        return;
    }
    size_t idx = gl_chunk_add_constant(c->chunk, gl_value_from_ast(args->value.cons.car));
    gl_chunk_write_u16(c->chunk, GL_OP_CONST, (uint16_t)idx, node->location);
}

// (set-global var val): always targets the outermost env frame, bypassing any
// local shadowing. Falls back for a non-symbol name or a wrong argument count,
// leaving validation and the constant check's diagnostic to the fallback.
static void __gl_compile_set_global(gl_compiler_t *c, gl_ast_node_t *node) {
    gl_ast_node_t *args = node->value.cons.cdr;
    if (args == NULL || args->type != GL_AST_CONS) {
        __gl_compile_fallback(c, node);
        return;
    }
    gl_ast_node_t *var = args->value.cons.car;
    gl_ast_node_t *rest = args->value.cons.cdr;
    if (var == NULL || var->type != GL_AST_SYMBOL || rest == NULL || rest->type != GL_AST_CONS) {
        __gl_compile_fallback(c, node);
        return;
    }
    gl_ast_node_t *trailing = rest->value.cons.cdr;
    if (trailing != NULL && trailing->type == GL_AST_CONS) {
        __gl_compile_fallback(c, node);
        return;
    }

    __gl_compile_expr(c, rest->value.cons.car, 0);
    size_t idx = gl_chunk_add_constant(c->chunk, gl_value_make_symbol(var->value.symbol));
    gl_chunk_write_u16(c->chunk, GL_OP_SET_GLOBAL, (uint16_t)idx, var->location);
}

// A symbol-headed form is a real call unless the head is a special form
// (if/let/while/for/set/progn/quote/set-global hardcoded; defun falls back via
// EVAL_AST), a macro (expanded at compile time before the expansion is compiled),
// or the argument count exceeds GL_OP_CALL's u8 range. A local of the same
// name is a call of that slot.
static void __gl_compile_form(gl_compiler_t *c, gl_ast_node_t *node, int tail) {
    gl_ast_node_t *head = node->value.cons.car;
    gl_ast_node_t *args = node->value.cons.cdr;

    if (head != NULL && head->type == GL_AST_SYMBOL) {
        int slot = __gl_compiler_resolve_local(c, head->value.symbol);
        if (slot >= 0) {
            if (gl_ast_cons_length(args) <= 255) {
                __gl_compile_local_call(c, slot, args, node->location, tail);
                return;
            }
            __gl_compile_fallback(c, node);
            return;
        }

        if (strcmp(head->value.symbol, "if") == 0) {
            __gl_compile_if(c, node, tail);
            return;
        }
        if (strcmp(head->value.symbol, "let") == 0) {
            __gl_compile_let(c, node);
            return;
        }
        if (strcmp(head->value.symbol, "let*") == 0) {
            __gl_compile_let_star(c, node);
            return;
        }
        if (strcmp(head->value.symbol, "while") == 0) {
            __gl_compile_while(c, node);
            return;
        }
        if (strcmp(head->value.symbol, "for") == 0) {
            __gl_compile_for(c, node);
            return;
        }
        if (strcmp(head->value.symbol, "set") == 0) {
            __gl_compile_set(c, node);
            return;
        }
        if (strcmp(head->value.symbol, "progn") == 0) {
            __gl_compile_progn(c, node->value.cons.cdr, node->location, tail);
            return;
        }
        if (strcmp(head->value.symbol, "quote") == 0) {
            __gl_compile_quote(c, node);
            return;
        }
        if (strcmp(head->value.symbol, "set-global") == 0) {
            __gl_compile_set_global(c, node);
            return;
        }

        gl_value_t *global = gl_env_get_callable_hashed((gl_env_t *)c->env->val, head->value.symbol,
                                                        gl_ast_symbol_hash(head));

        // Macros are expanded at compile time and the expansion is compiled in place.
        if (global != NULL && global->type == GL_VAL_MACRO) {
            gl_ast_node_t *expansion = gl_macro_expand_ast_once(global, head, args);
            if (expansion == NULL) {
                __gl_compile_fallback(c, node);
                return;
            }
            __gl_compile_expr(c, expansion, tail);
            return;
        }

        int is_special = global != NULL && global->type == GL_VAL_SPFORM;

        // eval looks up names in the environment; VM locals are stack slots.
        if (strcmp(head->value.symbol, "eval") == 0) {
            __gl_compile_fallback(c, node);
            return;
        }

        // An unknown head may be a macro defined later in this body, so the
        // call falls back and the tree-walker expands it at run time.
        if (global != NULL && !is_special && gl_ast_cons_length(args) <= 255) {
            __gl_compile_call(c, head, args, head->location, tail);
            return;
        }
    } else if (head != NULL && gl_ast_cons_length(node->value.cons.cdr) <= 255) {
        // Computed callee: evaluate the head, then the arguments, then call.
        gl_ast_node_t *args = node->value.cons.cdr;
        __gl_compile_expr(c, head, 0);
        uint8_t argc = 0;
        for (gl_ast_node_t *cur = args; cur != NULL && cur->type == GL_AST_CONS;
             cur = cur->value.cons.cdr) {
            __gl_compile_expr(c, cur->value.cons.car, 0);
            ++argc;
        }
        gl_chunk_write_u8(c->chunk, GL_OP_CALL, argc, node->location);
        return;
    }

    __gl_compile_fallback(c, node);
}

static void __gl_compile_expr(gl_compiler_t *c, gl_ast_node_t *node, int tail) {
    switch (node->type) {
    case GL_AST_INT:
    case GL_AST_BIGNUM:
    case GL_AST_FLOAT:
    case GL_AST_STRING: {
        size_t idx = gl_chunk_add_constant(c->chunk, gl_value_from_ast(node));
        gl_chunk_write_u16(c->chunk, GL_OP_CONST, (uint16_t)idx, node->location);
        break;
    }
    case GL_AST_NIL:
        gl_chunk_write_op(c->chunk, GL_OP_NIL, node->location);
        break;
    case GL_AST_SYMBOL: {
        int slot = __gl_compiler_resolve_local(c, node->value.symbol);
        if (slot >= 0) {
            gl_chunk_write_u16(c->chunk, GL_OP_GET_LOCAL, (uint16_t)slot, node->location);
        } else {
            size_t idx = gl_chunk_add_constant(c->chunk, gl_value_make_symbol(node->value.symbol));
            gl_chunk_write_u16(c->chunk, GL_OP_GET_GLOBAL, (uint16_t)idx, node->location);
        }
        break;
    }
    case GL_AST_CONS:
        __gl_compile_form(c, node, tail);
        break;
    case GL_AST_ARRAY: {
        size_t size = node->value.array.size;
        if (size > 65535) {
            __gl_compile_fallback(c, node);
            break;
        }
        for (size_t i = 0; i < size; ++i) {
            __gl_compile_expr(c, node->value.array.data[i], 0);
        }
        gl_chunk_write_u16(c->chunk, GL_OP_ARRAY, (uint16_t)size, node->location);
        break;
    }
    case GL_AST_VECTOR: {
        size_t size = node->value.vector.size;
        if (size > 65535) {
            __gl_compile_fallback(c, node);
            break;
        }
        for (size_t i = 0; i < size; ++i) {
            __gl_compile_expr(c, *gl_ast_vector_at(&node->value.vector, i), 0);
        }
        gl_chunk_write_u16(c->chunk, GL_OP_VECTOR, (uint16_t)size, node->location);
        break;
    }
    default:
        __gl_compile_fallback(c, node);
        break;
    }
}

gl_chunk_t *gl_compile_body(gl_ast_node_t *body, char **params, size_t param_count, gl_value_t *env,
                            int *used_fallback) {
    gl_chunk_t *chunk = gl_xmalloc(sizeof(gl_chunk_t));
    gl_chunk_init(chunk);
    chunk->macro_epoch = gl_macro_epoch;

    // Constants are not rooted until the chunk is attached to a function.
    int gc_was_enabled = gl_gc_enabled;
    gl_gc_enabled = 0;

    gl_compiler_t c = {.chunk = chunk, .env = env, .used_fallback = 0};
    c.locals = NULL;
    c.locals_count = 0;
    c.locals_capacity = 0;

    for (size_t i = 0; i < param_count; ++i) {
        __gl_compiler_add_local(&c, params[i]);
        __gl_compile_bind(&c, params[i], (gl_location_t){0});
    }

    __gl_compile_progn(&c, body, (gl_location_t){0}, 1);
    gl_chunk_write_op(chunk, GL_OP_RETURN, (gl_location_t){0});

    free(c.locals);
    gl_gc_enabled = gc_was_enabled;
    if (used_fallback != NULL) {
        *used_fallback = c.used_fallback;
    }
    return chunk;
}
