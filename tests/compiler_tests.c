#include "parser.h"
#include "runtime/compiler.h"
#include "runtime/env.h"
#include "runtime/memory.h"
#include "runtime/vm.h"
#include "test.h"

#include <string.h>

int test_status = 0;

// SRC must parse as one body: a list of expressions, e.g. "((+ x 1))".
static gl_ast_node_t *parse_body(const char *src) {
    gl_parser_t parser = gl_make_parser(src, "<compiler_tests>");
    gl_ast_node_t *body = gl_parser_parse(&parser);
    gl_parser_destroy(&parser);
    return body;
}

static void test_arithmetic_with_param(void) {
    gl_ast_node_t *body = parse_body("((+ x 1))");
    char *params[] = {"x"};
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, params, 1, gl_global_env, &used_fallback);

    gl_value_vector_t locals;
    gl_value_vector_init(&locals, NULL);
    gl_value_vector_push_back(&locals, gl_value_make_int(5));

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, &locals);
    TEST(res != NULL && gl_value_get_int(res) == 6, "Compiled arithmetic over a param");
    TEST(used_fallback == 0, "Pure arithmetic never falls back");

    gl_value_vector_destroy(&locals);
    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_if_both_branches(void) {
    gl_ast_node_t *body = parse_body("((if (> x 0) 1 2))");
    char *params[] = {"x"};
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, params, 1, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "if/> compile natively");

    gl_value_vector_t positive;
    gl_value_vector_init(&positive, NULL);
    gl_value_vector_push_back(&positive, gl_value_make_int(5));
    gl_value_t *res_true = gl_vm_run(chunk, gl_global_env, &positive);
    TEST(res_true != NULL && gl_value_get_int(res_true) == 1, "if takes the then branch");

    gl_value_vector_t negative;
    gl_value_vector_init(&negative, NULL);
    gl_value_vector_push_back(&negative, gl_value_make_int(-5));
    gl_value_t *res_false = gl_vm_run(chunk, gl_global_env, &negative);
    TEST(res_false != NULL && gl_value_get_int(res_false) == 2, "if takes the else branch");

    gl_value_vector_destroy(&positive);
    gl_value_vector_destroy(&negative);
    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_let_locals(void) {
    gl_ast_node_t *body = parse_body("((let ((a 1) (b 2)) (+ a b)))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 3, "let-bound locals compile to stack slots");
    TEST(used_fallback == 0, "A supported let never falls back");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_specform_falls_back(void) {
    gl_ast_node_t *body = parse_body("((quote (1 2 3)))");
    int used_fallback = 0;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "quote is a special form, not a callable, so it falls back");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    char *printed = res != NULL ? gl_value_to_string(res) : NULL;
    TEST(printed != NULL && strcmp(printed, "(1 2 3)") == 0,
         "The fallback runs quote through the real tree-walker");
    free(printed);

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

int main(void) {
    gl_init_memory_heap();
    gl_init_global_env();

    test_arithmetic_with_param();
    test_if_both_branches();
    test_let_locals();
    test_specform_falls_back();

    gl_destroy_memory_heap();
    return test_status;
}
