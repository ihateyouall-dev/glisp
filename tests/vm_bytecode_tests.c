#include "runtime/bytecode.h"
#include "runtime/memory.h"
#include "test.h"

int test_status = 0;

static gl_location_t loc_at(size_t pos) {
    return (gl_location_t){.pos = pos, .line = 1, .column = 1, .unit_name = "<test>", .src = ""};
}

int main(void) {
    gl_init_memory_heap();

    gl_chunk_t chunk;
    gl_chunk_init(&chunk);

    TEST(chunk.code.size == 0, "Chunk starts empty");
    TEST(chunk.constants.size == 0, "No constants initially");

    gl_value_t *one = gl_value_make_int(1);
    gl_value_t *two = gl_value_make_int(2);

    size_t idx_one = gl_chunk_add_constant(&chunk, one);
    size_t idx_two = gl_chunk_add_constant(&chunk, two);

    TEST(idx_one == 0, "First constant index");
    TEST(idx_two == 1, "Second constant index");
    TEST(*gl_value_vector_at(&chunk.constants, idx_one) == one, "Constant pool preserves identity");

    size_t const_instr = gl_chunk_write_u16(&chunk, GL_OP_CONST, (uint16_t)idx_one, loc_at(0));
    TEST(gl_chunk_read_u8(&chunk, const_instr - 1) == GL_OP_CONST, "CONST opcode byte");
    TEST(gl_chunk_read_u16(&chunk, const_instr) == idx_one, "CONST operand round-trips");

    size_t nil_instr = gl_chunk_write_op(&chunk, GL_OP_NIL, loc_at(0));
    TEST(gl_chunk_read_u8(&chunk, nil_instr) == GL_OP_NIL, "NIL opcode has no operand bytes");

    size_t call_instr = gl_chunk_write_u8(&chunk, GL_OP_CALL, 3, loc_at(1));
    TEST(gl_chunk_read_u8(&chunk, call_instr) == GL_OP_CALL, "CALL opcode byte");
    TEST(gl_chunk_read_u8(&chunk, call_instr + 1) == 3, "CALL argc operand");

    size_t jump_operand = gl_chunk_write_u16(&chunk, GL_OP_JUMP, 0xBEEF, loc_at(1));
    gl_chunk_patch_u16(&chunk, jump_operand, 0x1234);
    TEST(gl_chunk_read_u16(&chunk, jump_operand) == 0x1234, "Patched jump operand");

    gl_ast_node_t dummy_node;
    size_t ast_idx = gl_chunk_add_ast_node(&chunk, &dummy_node);
    TEST(ast_idx == 0, "First AST fallback index");
    TEST(*gl_chunk_ast_nodes_at(&chunk.ast_nodes, ast_idx) == &dummy_node,
         "AST fallback table preserves identity");

    TEST(gl_chunk_location_at(&chunk, 0).pos == 0, "Location of the first run");
    TEST(gl_chunk_location_at(&chunk, call_instr).pos == 1, "Location after a run boundary");
    TEST(gl_chunk_location_at(&chunk, jump_operand).pos == 1,
         "Instructions sharing a location share one run");

    gl_chunk_destroy(&chunk);
    gl_destroy_memory_heap();

    return test_status;
}
