#pragma once

/**
 * @file vm.h
 * @brief Stack-based bytecode interpreter.
 */

#include "bytecode.h"
#include "value.h"

/** One active chunk execution: its code position and where its locals start. */
typedef struct {
    gl_chunk_t *chunk; /**< Code being executed. */
    size_t ip;         /**< Offset of the next instruction. */
    size_t base;       /**< Stack index where this frame's locals begin. */
    gl_value_t *env;   /**< GL_VAL_ENV used to resolve GL_OP_GET_GLOBAL and GL_OP_EVAL_AST. */
} gl_vm_frame_t;

VECTOR_DECLARE(gl_vm_frame_t, gl_vm_frames)

/** An operand stack plus the frames executing over it. */
typedef struct gl_vm_t {
    gl_value_vector_t stack;
    gl_vm_frames_t frames;
} gl_vm_t;

/** The VM currently running, or NULL. Traced as a GC root by memory.c. */
extern gl_vm_t *gl_active_vm;

/**
 * Runs @p chunk from offset 0 in a fresh frame over @p env. When
 * @p initial_locals is non-NULL its values are pushed onto the operand stack
 * first, becoming slots 0..n-1; the vector itself is left untouched. Runs
 * until GL_OP_RETURN and returns its value, or NULL on error (a diagnostic
 * has already been reported).
 */
gl_value_t *gl_vm_run(gl_chunk_t *chunk, gl_value_t *env, gl_value_vector_t *initial_locals);
