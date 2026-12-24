#include "runtime/env.h"
#include "runtime/memory.h"
#include "runtime/vm.h"
#include "test.h"

#include <string.h>

int test_status = 0;

static gl_location_t loc(void) {
    return (gl_location_t){.pos = 0, .line = 1, .column = 1, .unit_name = "<test>", .src = ""};
}

// GET_GLOBAL "+" ; CONST 1 ; CONST 2 ; CALL 2 ; RETURN => 3
static void test_arithmetic_call(void) {
    gl_chunk_t chunk;
    gl_chunk_init(&chunk);

    size_t plus_idx = gl_chunk_add_constant(&chunk, gl_value_make_symbol("+"));
    size_t one_idx = gl_chunk_add_constant(&chunk, gl_value_make_int(1));
    size_t two_idx = gl_chunk_add_constant(&chunk, gl_value_make_int(2));

    gl_chunk_write_u16(&chunk, GL_OP_GET_GLOBAL, (uint16_t)plus_idx, loc());
    gl_chunk_write_u16(&chunk, GL_OP_CONST, (uint16_t)one_idx, loc());
    gl_chunk_write_u16(&chunk, GL_OP_CONST, (uint16_t)two_idx, loc());
    gl_chunk_write_u8(&chunk, GL_OP_CALL, 2, loc());
    gl_chunk_write_op(&chunk, GL_OP_RETURN, loc());

    gl_value_t *res = gl_vm_run(&chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 3, "Builtin call through GL_OP_CALL");

    gl_chunk_destroy(&chunk);
}

// Locals start at [0]; CONST 42 ; SET_LOCAL 0 ; POP ; GET_LOCAL 0 ; RETURN => 42
static void test_locals(void) {
    gl_chunk_t chunk;
    gl_chunk_init(&chunk);

    size_t idx = gl_chunk_add_constant(&chunk, gl_value_make_int(42));

    gl_chunk_write_u16(&chunk, GL_OP_CONST, (uint16_t)idx, loc());
    gl_chunk_write_u16(&chunk, GL_OP_SET_LOCAL, 0, loc());
    gl_chunk_write_op(&chunk, GL_OP_POP, loc());
    gl_chunk_write_u16(&chunk, GL_OP_GET_LOCAL, 0, loc());
    gl_chunk_write_op(&chunk, GL_OP_RETURN, loc());

    gl_value_vector_t initial;
    gl_value_vector_init(&initial, NULL);
    gl_value_vector_push_back(&initial, gl_value_make_int(0));

    gl_value_t *res = gl_vm_run(&chunk, gl_global_env, &initial);
    TEST(res != NULL && gl_value_get_int(res) == 42, "SET_LOCAL then GET_LOCAL round-trips");

    gl_value_vector_destroy(&initial);
    gl_chunk_destroy(&chunk);
}

// NIL ; JUMP_IF_FALSE false_branch ; CONST true ; JUMP end ; false_branch: CONST false ; end:
// RETURN
static void test_jumps(void) {
    gl_chunk_t chunk;
    gl_chunk_init(&chunk);

    size_t true_idx = gl_chunk_add_constant(&chunk, gl_value_make_int(1));
    size_t false_idx = gl_chunk_add_constant(&chunk, gl_value_make_int(2));

    gl_chunk_write_op(&chunk, GL_OP_NIL, loc());
    size_t jump_if_false_operand = gl_chunk_write_u16(&chunk, GL_OP_JUMP_IF_FALSE, 0, loc());
    gl_chunk_write_u16(&chunk, GL_OP_CONST, (uint16_t)true_idx, loc());
    size_t jump_operand = gl_chunk_write_u16(&chunk, GL_OP_JUMP, 0, loc());

    size_t false_branch = chunk.code.size;
    gl_chunk_write_u16(&chunk, GL_OP_CONST, (uint16_t)false_idx, loc());

    size_t end = chunk.code.size;
    gl_chunk_write_op(&chunk, GL_OP_RETURN, loc());

    gl_chunk_patch_u16(&chunk, jump_if_false_operand, (uint16_t)false_branch);
    gl_chunk_patch_u16(&chunk, jump_operand, (uint16_t)end);

    gl_value_t *res = gl_vm_run(&chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 2, "A falsy condition takes the false branch");

    gl_chunk_destroy(&chunk);
}

// EVAL_AST of a literal `99` node, then RETURN.
static void test_eval_ast_fallback(void) {
    gl_chunk_t chunk;
    gl_chunk_init(&chunk);

    gl_ast_node_t *literal = gl_ast_make_int(99, loc());
    size_t ast_idx = gl_chunk_add_ast_node(&chunk, literal);

    gl_chunk_write_u16(&chunk, GL_OP_EVAL_AST, (uint16_t)ast_idx, loc());
    gl_chunk_write_op(&chunk, GL_OP_RETURN, loc());

    gl_value_t *res = gl_vm_run(&chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 99,
         "GL_OP_EVAL_AST falls back to the tree-walker");

    gl_chunk_destroy(&chunk);
    gl_ast_destroy(literal);
}

// A value reachable only through the active VM's stack and chunk constants
// must survive a collection run while the VM is marked active.
static void test_gc_roots_the_vm(void) {
    gl_chunk_t chunk;
    gl_chunk_init(&chunk);
    gl_value_t *kept_constant = gl_value_make_string("kept-by-chunk");
    gl_chunk_add_constant(&chunk, kept_constant);

    gl_vm_t vm;
    gl_value_vector_init(&vm.stack, NULL);
    gl_vm_frames_init(&vm.frames, NULL);
    vm.prev = NULL;
    gl_value_t *kept_on_stack = gl_value_make_string("kept-on-stack");
    gl_value_vector_push_back(&vm.stack, kept_on_stack);
    gl_vm_frames_push_back(
        &vm.frames, (gl_vm_frame_t){.chunk = &chunk, .ip = 0, .base = 0, .env = gl_global_env});

    gl_vm_t *prev_active = gl_active_vm;
    gl_active_vm = &vm;
    gl_gc_collect();
    gl_active_vm = prev_active;

    TEST(strcmp(gl_value_get_string(kept_on_stack), "kept-on-stack") == 0,
         "A value on the VM's operand stack survives collection");
    TEST(strcmp(gl_value_get_string(kept_constant), "kept-by-chunk") == 0,
         "A chunk constant not yet pushed still survives collection");

    gl_vm_frames_destroy(&vm.frames);
    gl_value_vector_destroy(&vm.stack);
    gl_chunk_destroy(&chunk);
}

int main(void) {
    gl_init_memory_heap();
    gl_init_global_env();

    test_arithmetic_call();
    test_locals();
    test_jumps();
    test_eval_ast_fallback();
    test_gc_roots_the_vm();

    gl_destroy_memory_heap();
    return test_status;
}
