#pragma once

/**
 * @file compiler.h
 * @brief Compiles a function body's AST into a bytecode chunk.
 */

#include "ast.h"
#include "bytecode.h"
#include "value.h"

/**
 * Compiles @p body (a cons list of expressions, evaluated in order, the last
 * one returned) into a chunk. @p params names locals 0..param_count-1; pass
 * NULL/0 for a body with no parameters. @p env is consulted at compile time
 * to tell a builtin or user function (compiled as a real GL_OP_CALL) apart
 * from a special form or macro (compiled as a GL_OP_EVAL_AST fallback into
 * gl_eval). Anything the compiler does not lower - an unsupported special
 * form, a macro call, a bignum/array/vector literal - also becomes a
 * GL_OP_EVAL_AST of the original node.
 *
 * Sets *used_fallback when any subform compiled to the fallback. A caller
 * that also has params/let locals in scope must treat that as "do not trust
 * this chunk": GL_OP_EVAL_AST runs the tree-walker over the original AST,
 * which has no way to see a local that was compiled away into a VM-only
 * stack slot instead of a real environment binding.
 */
gl_chunk_t *gl_compile_body(gl_ast_node_t *body, char **params, size_t param_count, gl_value_t *env,
                            int *used_fallback);
