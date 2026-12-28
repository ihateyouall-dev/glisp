#pragma once

/**
 * @file bytecode.h
 * @brief Bytecode chunk format compiled from GLisp functions for the VM.
 */

#include "ast.h"
#include "utils/location.h"
#include "utils/vector.h"
#include "value.h"

#include <stddef.h>
#include <stdint.h>

/**
 * Opcodes for the bytecode VM. An instruction is one opcode byte followed by
 * its operand bytes, big-endian where an operand spans more than one byte.
 */
typedef enum {
    GL_OP_CONST,         /**< u16 constant index. Pushes constants[index]. */
    GL_OP_NIL,           /**< No operand. Pushes nil. */
    GL_OP_POP,           /**< No operand. Pops and discards the top value. */
    GL_OP_POPN,          /**< u16 count. Drops count values under the top, keeping the top. */
    GL_OP_BIND,          /**< u16 constant index of a symbol. Names the next local slot. */
    GL_OP_GET_LOCAL,     /**< u16 slot. Pushes slots[slot]. */
    GL_OP_SET_LOCAL,     /**< u16 slot. Stores the top value into slots[slot]; does not pop. */
    GL_OP_GET_GLOBAL,    /**< u16 constant index of a symbol. Pushes its resolved value. */
    GL_OP_GET_CALLABLE,  /**< u16 constant index of a symbol. Pushes the callable of that name. */
    GL_OP_SET_GLOBAL,    /**< u16 constant index of a symbol. Stores the top value into the
                              outermost env frame, after a constant check; does not pop. */
    GL_OP_JUMP,          /**< u16 absolute target offset. Unconditional jump. */
    GL_OP_JUMP_IF_FALSE, /**< u16 absolute target offset. Pops the top value, jumps if falsy. */
    GL_OP_CALL,          /**< u8 argument count. Pops callee and arguments, pushes the result. */
    GL_OP_TAIL_CALL,     /**< u8 argument count. Like CALL, but reuses the current frame when the
                              callee is a compiled user function. */
    GL_OP_ARRAY,         /**< u16 element count. Pops that many values, pushes an array. */
    GL_OP_VECTOR,        /**< u16 element count. Pops that many values, pushes a vector. */
    GL_OP_RETURN,        /**< No operand. Pops the top value and returns it from the frame. */
    GL_OP_EVAL_AST,      /**< u16 index into ast_nodes. Pushes gl_eval() of that node. */
    GL_OP_ITER_PREP,     /**< No operand. Replaces the top collection with a walkable cursor. */
    GL_OP_ITER_NEXT,     /**< u16 index slot, then u16 jump target. Advances the cursor in the
                              slot below the index; pushes the next element, or jumps when the
                              collection is exhausted. */
} gl_op_t;

VECTOR_DECLARE(uint8_t, gl_chunk_code)
VECTOR_DECLARE(gl_ast_node_t *, gl_chunk_ast_nodes)

/** One run of instructions sharing the same source location, in code order. */
typedef struct {
    size_t start_offset;    /**< Byte offset of the run's first instruction. */
    gl_location_t location; /**< Location shared by the whole run. */
} gl_chunk_line_run_t;

VECTOR_DECLARE(gl_chunk_line_run_t, gl_chunk_line_runs)
VECTOR_DECLARE(gl_location_t, gl_chunk_arg_locs)

/** Argument locations for one compiled CALL, keyed by the instruction offset. */
typedef struct {
    size_t offset;    /**< Byte offset of the CALL instruction. */
    size_t loc_start; /**< Index of the first argument location in arg_locs. */
    uint8_t argc;     /**< Number of argument locations stored for this call. */
} gl_chunk_call_site_t;

VECTOR_DECLARE(gl_chunk_call_site_t, gl_chunk_call_sites)

/**
 * A compiled function body: instruction bytes, the constants and AST
 * fallback nodes they index into, and a run-length location table for
 * diagnostics. AST nodes referenced by GL_OP_EVAL_AST are borrowed from the
 * tree the function was compiled from and outlive the chunk.
 */
typedef struct gl_chunk_t {
    gl_chunk_code_t code;
    gl_value_vector_t constants;
    gl_chunk_ast_nodes_t ast_nodes;
    gl_chunk_line_runs_t lines;
    gl_chunk_arg_locs_t arg_locs;
    gl_chunk_call_sites_t call_sites;
    uint64_t macro_epoch; /**< gl_macro_epoch when the chunk was compiled. */
    size_t active;        /**< Number of runs of this chunk in progress. */
} gl_chunk_t;

void gl_chunk_init(gl_chunk_t *chunk);
void gl_chunk_destroy(gl_chunk_t *chunk);

/** Appends a constant and returns its index. */
size_t gl_chunk_add_constant(gl_chunk_t *chunk, gl_value_t *val);

/** Appends a borrowed AST fallback node and returns its index. */
size_t gl_chunk_add_ast_node(gl_chunk_t *chunk, gl_ast_node_t *node);

/** Emits an opcode with no operand at @p loc. Returns the instruction's offset. */
size_t gl_chunk_write_op(gl_chunk_t *chunk, gl_op_t op, gl_location_t loc);

/** Emits an opcode followed by a u16 operand. Returns the operand's byte offset. */
size_t gl_chunk_write_u16(gl_chunk_t *chunk, gl_op_t op, uint16_t operand, gl_location_t loc);

/** Emits an opcode followed by a u8 operand. Returns the instruction's offset. */
size_t gl_chunk_write_u8(gl_chunk_t *chunk, gl_op_t op, uint8_t operand, gl_location_t loc);

/** Appends a u16 operand with no opcode, for instructions that take two. */
size_t gl_chunk_emit_u16(gl_chunk_t *chunk, uint16_t operand);

/** Overwrites the u16 operand at @p operand_offset, for back-patching jumps. */
void gl_chunk_patch_u16(gl_chunk_t *chunk, size_t operand_offset, uint16_t value);

uint8_t gl_chunk_read_u8(gl_chunk_t *chunk, size_t offset);
uint16_t gl_chunk_read_u16(gl_chunk_t *chunk, size_t offset);

/** Returns the location of the run covering @p offset. The chunk must be non-empty. */
gl_location_t gl_chunk_location_at(gl_chunk_t *chunk, size_t offset);

/** Records argument locations for the CALL at @p offset. */
void gl_chunk_add_call_site(gl_chunk_t *chunk, size_t offset, gl_ast_node_t *args, uint8_t argc);

/**
 * Returns the location of argument @p index for the CALL at @p offset.
 * Hand-written chunks have no call sites, so @p fallback is returned then.
 */
gl_location_t gl_chunk_call_arg_location(gl_chunk_t *chunk, size_t offset, uint8_t index,
                                         gl_location_t fallback);
