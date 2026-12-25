#include "parser.h"
#include "runtime/compiler.h"
#include "runtime/env.h"
#include "runtime/eval.h"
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

static void test_let_inits_use_outer_scope(void) {
    gl_ast_node_t *body = parse_body("((let ((a 1)) (let ((a 2) (b a)) b)))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 1, "let initializers see the outer binding");
    TEST(used_fallback == 0, "Parallel let compiles natively");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_sequential_lets_reuse_slots(void) {
    gl_ast_node_t *body = parse_body("((let ((a 1)) a) (let ((b 2)) b))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 2, "A later let reads its own binding");
    TEST(used_fallback == 0, "Sequential lets compile natively");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_let_inside_while(void) {
    gl_ast_node_t *body = parse_body(
        "((let ((i 0) (s 0)) (while (< i 3) (let ((x i)) (set s (+ s x))) (set i (+ i 1))) s))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 3, "let inside while rebinds each iteration");
    TEST(used_fallback == 0, "let inside while compiles natively");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_vm_call_function(void) {
    // Build a minimal (defun sq (x) (* x x)) function value.
    gl_ast_node_t *body = parse_body("((* x x))");
    gl_function_params_t *par = malloc(sizeof(gl_function_params_t));
    gl_function_params_init(par, 1, gl_function_param_free);
    par->data[0] = gl_function_param_make("x", GL_PARAM_REQUIRED, NULL);
    gl_value_t *fn = gl_value_make_function("sq", body, par, gl_global_env);
    gl_function_t *func = gl_value_get_function(fn);

    gl_function_args_t argv;
    gl_function_args_init(&argv, 1, gl_function_arg_free);
    argv.data[0] = malloc(sizeof(gl_function_arg_t));
    argv.data[0]->val = gl_value_make_int(7);
    argv.data[0]->location = (gl_location_t){0};

    int fallback = 1;
    gl_value_t *res = gl_vm_call_function(func, &argv, &fallback);
    TEST(res != NULL && gl_value_get_int(res) == 49, "vm_call_function sq(7)=49");
    TEST(fallback == 0, "sq has no fallback");
    TEST(func->chunk != NULL, "Chunk cached on function after first call");

    // Second call reuses the cached chunk.
    argv.data[0] = malloc(sizeof(gl_function_arg_t));
    argv.data[0]->val = gl_value_make_int(3);
    argv.data[0]->location = (gl_location_t){0};
    fallback = 1;
    res = gl_vm_call_function(func, &argv, &fallback);
    TEST(res != NULL && gl_value_get_int(res) == 9, "vm_call_function sq(3)=9 (cached chunk)");

    gl_function_args_destroy(&argv);
}

static void test_macro_expands_natively(void) {
    // Define (my-when cond body) => (if cond body).
    gl_parser_t def = gl_make_parser(
        "(defmacro my-when (cond body) (cons (quote if) (cons cond (cons body nil))))", "<test>");
    gl_parse_and_eval(&def);
    gl_parser_destroy(&def);

    gl_ast_node_t *body = parse_body("((my-when (> x 0) x))");
    char *params[] = {"x"};
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, params, 1, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "Macro expands to if, compiles natively");

    gl_value_vector_t pos;
    gl_value_vector_init(&pos, NULL);
    gl_value_vector_push_back(&pos, gl_value_make_int(5));
    gl_value_t *res = gl_vm_run(chunk, gl_global_env, &pos);
    TEST(res != NULL && gl_value_get_int(res) == 5, "my-when taken branch returns x");

    gl_value_vector_t neg;
    gl_value_vector_init(&neg, NULL);
    gl_value_vector_push_back(&neg, gl_value_make_int(-3));
    gl_value_t *res2 = gl_vm_run(chunk, gl_global_env, &neg);
    TEST(res2 != NULL && res2->type == GL_VAL_NIL, "my-when skipped branch returns nil");

    gl_value_vector_destroy(&pos);
    gl_value_vector_destroy(&neg);
    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_redefined_macro_recompiles(void) {
    gl_parser_t one = gl_make_parser("(defmacro stale-m () 1)", "<test>");
    gl_parse_and_eval(&one);
    gl_parser_destroy(&one);

    gl_ast_node_t *body = parse_body("((stale-m))");
    gl_value_t *fn = gl_value_make_function("stale-f", body, NULL, gl_global_env);
    gl_function_t *func = gl_value_get_function(fn);
    int fallback = 0;
    gl_value_t *res = gl_vm_call_function(func, NULL, &fallback);
    TEST(res != NULL && gl_value_get_int(res) == 1, "Macro expansion before redefinition");

    gl_parser_t two = gl_make_parser("(defmacro stale-m () 2)", "<test>");
    gl_parse_and_eval(&two);
    gl_parser_destroy(&two);

    res = gl_vm_call_function(func, NULL, &fallback);
    TEST(res != NULL && gl_value_get_int(res) == 2, "Redefined macro invalidates the chunk");
}

static void test_macro_defined_in_body(void) {
    gl_ast_node_t *body = parse_body("((defmacro nested-body-m (x) 7) (nested-body-m 1))");
    int used_fallback = 0;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "A macro defined in the body falls back");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 7, "Macro defined in the body still expands");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_while_and_set_local(void) {
    // (let ((i 0)) (while (< i 5) (set i (+ i 1))) i) => 5
    gl_ast_node_t *body = parse_body("((let ((i 0)) (while (< i 5) (set i (+ i 1))) i))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "while/set-local/let compile natively");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 5, "while counting loop reaches 5");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_fallback_sees_let_locals(void) {
    gl_ast_node_t *body = parse_body("((let ((a 1)) (let* ((b a)) b)))");
    int used_fallback = 0;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "let* still falls back");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 1, "Fallback let* reads a compiled let binding");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_fallback_set_stays_on_call_frame(void) {
    int saved_vm = gl_vm_enabled;
    gl_vm_enabled = 1;

    gl_parser_t def =
        gl_make_parser("(defun fb-set () (let ((n 0)) (set fb-cl n) fb-cl))", "<test>");
    gl_value_t *defined = gl_parse_and_eval(&def);
    gl_parser_destroy(&def);
    TEST(defined != NULL, "Define a function whose fallback set binds a new name");

    gl_parser_t call = gl_make_parser("(fb-set)", "<test>");
    gl_value_t *res = gl_parse_and_eval(&call);
    gl_parser_destroy(&call);
    TEST(res != NULL && gl_value_get_int(res) == 0, "Fallback set is visible inside the call");

    gl_parser_t leak = gl_make_parser("fb-cl", "<test>");
    gl_value_t *leaked = gl_parse_and_eval(&leak);
    gl_parser_destroy(&leak);
    TEST(leaked == NULL, "Fallback set does not leak onto the global env");

    gl_vm_enabled = saved_vm;
}

static void test_closure_shares_let_mutation(void) {
    int saved_vm = gl_vm_enabled;
    gl_vm_enabled = 1;

    gl_parser_t def = gl_make_parser(
        "(defun fb-share () (let ((n 0)) (let ((c (lambda () (set n 5) n))) (c) n)))", "<test>");
    gl_value_t *defined = gl_parse_and_eval(&def);
    gl_parser_destroy(&def);
    TEST(defined != NULL, "Define a function whose closure mutates a let binding");

    gl_parser_t call = gl_make_parser("(fb-share)", "<test>");
    gl_value_t *res = gl_parse_and_eval(&call);
    gl_parser_destroy(&call);
    TEST(res != NULL && gl_value_get_int(res) == 5, "Closure mutation is visible in the outer let");

    gl_vm_enabled = saved_vm;
}

static void test_let_scopes_fallback_set(void) {
    int saved_vm = gl_vm_enabled;
    gl_vm_enabled = 1;

    gl_parser_t def = gl_make_parser(
        "(defun fb-let-scope () (progn (let ((n 0)) (set inner-cl 1)) inner-cl))", "<test>");
    gl_value_t *defined = gl_parse_and_eval(&def);
    gl_parser_destroy(&def);
    TEST(defined != NULL, "Define a function that sets a new name inside let");

    gl_parser_t call = gl_make_parser("(fb-let-scope)", "<test>");
    gl_value_t *res = gl_parse_and_eval(&call);
    gl_parser_destroy(&call);
    TEST(res == NULL, "A set inside let does not survive the let");

    gl_vm_enabled = saved_vm;
}

static void test_lambda_captures_let_local(void) {
    gl_ast_node_t *body = parse_body("((let ((a 7)) (lambda () a)))");
    int used_fallback = 0;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "lambda still falls back");

    gl_value_t *fn = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(fn != NULL && fn->type == GL_VAL_FUNCTION, "Fallback lambda returns a function");

    int fallback = 1;
    gl_value_t *res = gl_vm_call_function(gl_value_get_function(fn), NULL, &fallback);
    TEST(res != NULL && gl_value_get_int(res) == 7, "Lambda captures a compiled let binding");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_param_fallback_runs_on_vm(void) {
    int saved_vm = gl_vm_enabled;
    gl_vm_enabled = 1;

    gl_parser_t def = gl_make_parser("(defun eval-p (x) (eval 'x))", "<test>");
    gl_value_t *defined = gl_parse_and_eval(&def);
    gl_parser_destroy(&def);
    TEST(defined != NULL, "Define a parameter function that falls back to eval");

    gl_parser_t call = gl_make_parser("(eval-p 15)", "<test>");
    gl_value_t *res = gl_parse_and_eval(&call);
    gl_parser_destroy(&call);
    TEST(res != NULL && gl_value_get_int(res) == 15, "Fallback eval sees a compiled parameter");

    gl_parser_t mac_def = gl_make_parser("(defun mac-p (x) (defmacro mp (y) y) (mp x))", "<test>");
    gl_value_t *mac_defined = gl_parse_and_eval(&mac_def);
    gl_parser_destroy(&mac_def);
    TEST(mac_defined != NULL, "Define a parameter function that defines a macro");

    gl_parser_t mac_call = gl_make_parser("(mac-p 8)", "<test>");
    gl_value_t *mac_res = gl_parse_and_eval(&mac_call);
    gl_parser_destroy(&mac_call);
    TEST(mac_res != NULL && gl_value_get_int(mac_res) == 8,
         "A macro defined in the body still expands");

    gl_vm_enabled = saved_vm;
}

static void test_specform_falls_back(void) {
    gl_ast_node_t *body = parse_body("((let* ((a 1) (b a)) b))");
    int used_fallback = 0;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "let* is not yet compiled natively, so it falls back");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 1,
         "The fallback runs let* through the tree-walker");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_quote_compiles_natively(void) {
    gl_ast_node_t *body = parse_body("((quote (1 2 3)))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "quote compiles to a constant, no fallback");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    char *printed = res != NULL ? gl_value_to_string(res) : NULL;
    TEST(printed != NULL && strcmp(printed, "(1 2 3)") == 0, "quoted list constant");
    free(printed);

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_progn_compiles_natively(void) {
    gl_ast_node_t *body = parse_body("((progn 1 2 3))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "progn compiles natively");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 3, "progn returns its last form");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_set_global_compiles_natively(void) {
    gl_ast_node_t *body = parse_body("((set-global sg-counter 42))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "set-global compiles natively");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 42, "set-global leaves its value on the stack");

    gl_value_t *stored = gl_env_get_var((gl_env_t *)gl_global_env->val, "sg-counter");
    TEST(stored != NULL && gl_value_get_int(stored) == 42, "set-global updates the global env");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_set_global_rejects_constant(void) {
    gl_env_set_const((gl_env_t *)gl_global_env->val, "sg-const", gl_value_make_int(1));

    gl_ast_node_t *body = parse_body("((set-global sg-const 2))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "set-global on a constant still compiles natively");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res == NULL, "set-global on a constant fails through the VM op");

    gl_value_t *stored = gl_env_get_var((gl_env_t *)gl_global_env->val, "sg-const");
    TEST(stored != NULL && gl_value_get_int(stored) == 1, "the constant keeps its original value");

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
    test_let_inits_use_outer_scope();
    test_sequential_lets_reuse_slots();
    test_let_inside_while();
    test_vm_call_function();
    test_macro_expands_natively();
    test_redefined_macro_recompiles();
    test_macro_defined_in_body();
    test_while_and_set_local();
    test_quote_compiles_natively();
    test_progn_compiles_natively();
    test_set_global_compiles_natively();
    test_set_global_rejects_constant();
    test_fallback_sees_let_locals();
    test_fallback_set_stays_on_call_frame();
    test_closure_shares_let_mutation();
    test_let_scopes_fallback_set();
    test_lambda_captures_let_local();
    test_param_fallback_runs_on_vm();
    test_specform_falls_back();

    gl_destroy_memory_heap();
    return test_status;
}
