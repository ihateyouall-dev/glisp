/**
 * @file bytecode.c
 * @brief Bytecode chunk format compiled from GLisp functions for the VM.
 */

#include "bytecode.h"

#include <assert.h>

VECTOR_DEFINE(uint8_t, gl_chunk_code)
VECTOR_DEFINE(gl_ast_node_t *, gl_chunk_ast_nodes)
VECTOR_DEFINE(gl_chunk_line_run_t, gl_chunk_line_runs)
VECTOR_DEFINE(gl_location_t, gl_chunk_arg_locs)
VECTOR_DEFINE(gl_chunk_call_site_t, gl_chunk_call_sites)

void gl_chunk_init(gl_chunk_t *chunk) {
    gl_chunk_code_init(&chunk->code, NULL);
    gl_value_vector_init(&chunk->constants, NULL);
    gl_chunk_ast_nodes_init(&chunk->ast_nodes, NULL);
    gl_chunk_line_runs_init(&chunk->lines, NULL);
    gl_chunk_arg_locs_init(&chunk->arg_locs, NULL);
    gl_chunk_call_sites_init(&chunk->call_sites, NULL);
    chunk->macro_epoch = 0;
    chunk->active = 0;
}

void gl_chunk_destroy(gl_chunk_t *chunk) {
    gl_chunk_code_destroy(&chunk->code);
    gl_value_vector_destroy(&chunk->constants);
    gl_chunk_ast_nodes_destroy(&chunk->ast_nodes);
    gl_chunk_line_runs_destroy(&chunk->lines);
    gl_chunk_arg_locs_destroy(&chunk->arg_locs);
    gl_chunk_call_sites_destroy(&chunk->call_sites);
}

size_t gl_chunk_add_constant(gl_chunk_t *chunk, gl_value_t *val) {
    gl_value_vector_push_back(&chunk->constants, val);
    return chunk->constants.size - 1;
}

size_t gl_chunk_add_ast_node(gl_chunk_t *chunk, gl_ast_node_t *node) {
    gl_chunk_ast_nodes_push_back(&chunk->ast_nodes, node);
    return chunk->ast_nodes.size - 1;
}

// Appends a run starting here unless the previous run already carries the
// same location, so a straight-line sequence compiled from one source form
// costs one entry instead of one per instruction.
static void __gl_chunk_mark_location(gl_chunk_t *chunk, size_t offset, gl_location_t loc) {
    if (chunk->lines.size > 0) {
        gl_chunk_line_run_t *last = gl_chunk_line_runs_at(&chunk->lines, chunk->lines.size - 1);
        if (last->location.pos == loc.pos && last->location.unit_name == loc.unit_name) {
            return;
        }
    }
    gl_chunk_line_runs_push_back(&chunk->lines,
                                 (gl_chunk_line_run_t){.start_offset = offset, .location = loc});
}

size_t gl_chunk_write_op(gl_chunk_t *chunk, gl_op_t op, gl_location_t loc) {
    size_t offset = chunk->code.size;
    __gl_chunk_mark_location(chunk, offset, loc);
    gl_chunk_code_push_back(&chunk->code, (uint8_t)op);
    return offset;
}

size_t gl_chunk_write_u16(gl_chunk_t *chunk, gl_op_t op, uint16_t operand, gl_location_t loc) {
    gl_chunk_write_op(chunk, op, loc);
    size_t operand_offset = chunk->code.size;
    gl_chunk_code_push_back(&chunk->code, (uint8_t)(operand >> 8));
    gl_chunk_code_push_back(&chunk->code, (uint8_t)(operand & 0xFF));
    return operand_offset;
}

size_t gl_chunk_write_u8(gl_chunk_t *chunk, gl_op_t op, uint8_t operand, gl_location_t loc) {
    size_t instr_offset = gl_chunk_write_op(chunk, op, loc);
    gl_chunk_code_push_back(&chunk->code, operand);
    return instr_offset;
}

size_t gl_chunk_emit_u16(gl_chunk_t *chunk, uint16_t operand) {
    size_t operand_offset = chunk->code.size;
    gl_chunk_code_push_back(&chunk->code, (uint8_t)(operand >> 8));
    gl_chunk_code_push_back(&chunk->code, (uint8_t)(operand & 0xFF));
    return operand_offset;
}

void gl_chunk_patch_u16(gl_chunk_t *chunk, size_t operand_offset, uint16_t value) {
    assert(operand_offset + 1 < chunk->code.size);
    *gl_chunk_code_at(&chunk->code, operand_offset) = (uint8_t)(value >> 8);
    *gl_chunk_code_at(&chunk->code, operand_offset + 1) = (uint8_t)(value & 0xFF);
}

uint8_t gl_chunk_read_u8(gl_chunk_t *chunk, size_t offset) {
    return *gl_chunk_code_at(&chunk->code, offset);
}

uint16_t gl_chunk_read_u16(gl_chunk_t *chunk, size_t offset) {
    uint8_t hi = *gl_chunk_code_at(&chunk->code, offset);
    uint8_t lo = *gl_chunk_code_at(&chunk->code, offset + 1);
    return (uint16_t)((hi << 8) | lo);
}

// Runs are sorted by start_offset, so the last one not past OFFSET covers it.
gl_location_t gl_chunk_location_at(gl_chunk_t *chunk, size_t offset) {
    assert(chunk->lines.size > 0);
    gl_chunk_line_run_t *best = gl_chunk_line_runs_at(&chunk->lines, 0);
    for (size_t i = 1; i < chunk->lines.size; ++i) {
        gl_chunk_line_run_t *run = gl_chunk_line_runs_at(&chunk->lines, i);
        if (run->start_offset > offset) {
            break;
        }
        best = run;
    }
    return best->location;
}

void gl_chunk_add_call_site(gl_chunk_t *chunk, size_t offset, gl_ast_node_t *args, uint8_t argc) {
    size_t loc_start = chunk->arg_locs.size;
    gl_ast_node_t *cur = args;

    for (uint8_t i = 0; i < argc; ++i) {
        gl_location_t loc = cur != NULL ? cur->location : (gl_location_t){0};
        gl_chunk_arg_locs_push_back(&chunk->arg_locs, loc);
        if (cur != NULL && cur->type == GL_AST_CONS) {
            cur = cur->value.cons.cdr;
        }
    }

    gl_chunk_call_sites_push_back(
        &chunk->call_sites,
        (gl_chunk_call_site_t){.offset = offset, .loc_start = loc_start, .argc = argc});
}

gl_location_t gl_chunk_call_arg_location(gl_chunk_t *chunk, size_t offset, uint8_t index,
                                         gl_location_t fallback) {
    for (size_t i = 0; i < chunk->call_sites.size; ++i) {
        gl_chunk_call_site_t *site = gl_chunk_call_sites_at(&chunk->call_sites, i);
        if (site->offset == offset && index < site->argc) {
            return *gl_chunk_arg_locs_at(&chunk->arg_locs, site->loc_start + index);
        }
    }
    return fallback;
}
