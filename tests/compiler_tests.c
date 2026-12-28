#include "parser.h"
#include "runtime/callstack.h"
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

static void test_if_multiple_alternates(void) {
    gl_ast_node_t *body = parse_body("((if x 1 2 3))");
    char *params[] = {"x"};
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, params, 1, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "if with several alternates compiles natively");

    gl_value_vector_t truthy;
    gl_value_vector_init(&truthy, NULL);
    gl_value_vector_push_back(&truthy, gl_value_make_int(1));
    gl_value_t *res_true = gl_vm_run(chunk, gl_global_env, &truthy);
    TEST(res_true != NULL && gl_value_get_int(res_true) == 1, "if keeps the consequent");

    gl_value_vector_t falsy;
    gl_value_vector_init(&falsy, NULL);
    gl_value_vector_push_back(&falsy, gl_value_make_nil());
    gl_value_t *res_false = gl_vm_run(chunk, gl_global_env, &falsy);
    TEST(res_false != NULL && gl_value_get_int(res_false) == 3, "if returns the last alternate");

    gl_value_vector_destroy(&truthy);
    gl_value_vector_destroy(&falsy);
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

static void test_vm_copies_mutable_args(void) {
    gl_ast_node_t *body = parse_body("((push v 99) v)");
    gl_function_params_t *par = malloc(sizeof(gl_function_params_t));
    gl_function_params_init(par, 1, gl_function_param_free);
    par->data[0] = gl_function_param_make("v", GL_PARAM_REQUIRED, NULL);
    gl_value_t *fn = gl_value_make_function("pv", body, par, gl_global_env);
    gl_function_t *func = gl_value_get_function(fn);

    gl_value_t *vec = gl_value_make_vector();
    gl_value_vector_push_back(gl_value_get_vector(vec), gl_value_make_int(1));

    gl_function_args_t argv;
    gl_function_args_init(&argv, 1, gl_function_arg_free);
    argv.data[0] = malloc(sizeof(gl_function_arg_t));
    argv.data[0]->val = vec;
    argv.data[0]->location = (gl_location_t){0};

    int fallback = 1;
    gl_value_t *res = gl_vm_call_function(func, &argv, &fallback);
    TEST(fallback == 0, "vector push compiles natively");
    TEST(res != NULL && gl_value_get_vector(res)->size == 2, "callee sees the pushed element");
    TEST(gl_value_get_vector(vec)->size == 1, "caller vector is unchanged");

    gl_function_args_destroy(&argv);
}

static void test_eval_sees_vm_params(void) {
    gl_ast_node_t *body = parse_body("((eval 'x))");
    gl_function_params_t *par = malloc(sizeof(gl_function_params_t));
    gl_function_params_init(par, 1, gl_function_param_free);
    par->data[0] = gl_function_param_make("x", GL_PARAM_REQUIRED, NULL);
    gl_value_t *fn = gl_value_make_function("ev", body, par, gl_global_env);
    gl_function_t *func = gl_value_get_function(fn);

    gl_function_args_t argv;
    gl_function_args_init(&argv, 1, gl_function_arg_free);
    argv.data[0] = malloc(sizeof(gl_function_arg_t));
    argv.data[0]->val = gl_value_make_int(42);
    argv.data[0]->location = (gl_location_t){0};

    gl_init_call_stack();
    gl_call_stack_push_call(fn, NULL);
    gl_env_bind_param((gl_env_t *)gl_current_env()->val, "x", argv.data[0]->val);

    int used_fallback = 0;
    char *params[] = {"x"};
    gl_chunk_t *chunk = gl_compile_body(body, params, 1, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "eval falls back so the tree-walker can see locals");
    gl_chunk_destroy(chunk);
    free(chunk);

    int fallback = 0;
    gl_value_t *res = gl_vm_call_function(func, &argv, &fallback);
    TEST(fallback == 1, "eval skips the VM");
    TEST(res == NULL, "fallback returns no VM result");

    gl_call_stack_pop_call();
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

static void test_optional_and_rest_params(void) {
    gl_parser_t def = gl_make_parser("(defun opt-sum (x &optional (y (+ x 1))) (+ x y))"
                                     "(defun opt-rest (x &rest xs) xs)",
                                     "<test>");
    gl_parse_and_eval(&def);
    gl_parser_destroy(&def);

    int prev = gl_vm_enabled;
    gl_vm_enabled = 1;

    gl_parser_t call1 = gl_make_parser("(opt-sum 4)", "<test>");
    gl_value_t *res = gl_parse_and_eval(&call1);
    gl_parser_destroy(&call1);
    TEST(res != NULL && gl_value_get_int(res) == 9, "Optional default sees the earlier parameter");

    gl_parser_t call2 = gl_make_parser("(opt-sum 4 10)", "<test>");
    res = gl_parse_and_eval(&call2);
    gl_parser_destroy(&call2);
    TEST(res != NULL && gl_value_get_int(res) == 14, "Supplied optional argument is used");

    gl_parser_t call3 = gl_make_parser("(opt-rest 1 2 3)", "<test>");
    res = gl_parse_and_eval(&call3);
    gl_parser_destroy(&call3);
    char *printed = res != NULL ? gl_value_to_string(res) : NULL;
    TEST(printed != NULL && strcmp(printed, "(2 3)") == 0, "Rest parameter collects leftover args");
    free(printed);

    gl_vm_enabled = prev;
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

static void test_zero_arg_fallback_skips_vm(void) {
    // let locals live on the VM stack; a fallback form cannot see them, so
    // the whole call must skip the VM even with no parameters.
    gl_ast_node_t *body = parse_body("((let ((a 7)) (defun za-inner () a)))");
    gl_value_t *fn = gl_value_make_function("za", body, NULL, gl_global_env);
    gl_function_t *func = gl_value_get_function(fn);

    int fallback = 0;
    gl_value_t *res = gl_vm_call_function(func, NULL, &fallback);
    TEST(fallback == 1, "0-arg body with fallback skips the VM");
    TEST(res == NULL, "fallback returns no VM result");
    TEST(func->chunk == NULL, "fallback chunk is not cached");
}

static void test_bad_shapes_fall_back(void) {
    gl_ast_node_t *set_body = parse_body("((set x 1 2))");
    char *params[] = {"x"};
    int used_fallback = 0;
    gl_chunk_t *chunk = gl_compile_body(set_body, params, 1, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "set with extra arguments falls back");
    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(set_body);

    gl_ast_node_t *let_body = parse_body("((let ((x 1 2)) x))");
    used_fallback = 0;
    chunk = gl_compile_body(let_body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "let binding with extra values falls back");
    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(let_body);

    gl_ast_node_t *const_body = parse_body("((let ((t 1)) t))");
    used_fallback = 0;
    chunk = gl_compile_body(const_body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "let binding of a constant falls back");
    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(const_body);

    gl_ast_node_t *if_body = parse_body("((if t 1 . 2))");
    used_fallback = 0;
    chunk = gl_compile_body(if_body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "improper if falls back");
    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(if_body);
}

static void test_computed_call(void) {
    gl_ast_node_t *body = parse_body("(((if t + -) 2 3))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "A computed callee compiles natively");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 5, "Computed call applies the chosen function");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_call_arg_location(void) {
    gl_ast_node_t *body = parse_body("((nth 1 0))");
    gl_ast_node_t *arg = body->value.cons.car->value.cons.cdr;
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    size_t i = 0;
    int matched = 0;

    while (i < chunk->code.size) {
        uint8_t op = gl_chunk_read_u8(chunk, i);
        if (op == GL_OP_CALL || op == GL_OP_TAIL_CALL) {
            gl_location_t loc =
                gl_chunk_call_arg_location(chunk, i, 0, gl_chunk_location_at(chunk, i));
            matched = loc.column == arg->location.column;
            break;
        }
        ++i;
        if (op == GL_OP_CONST || op == GL_OP_GET_LOCAL || op == GL_OP_SET_LOCAL ||
            op == GL_OP_GET_GLOBAL || op == GL_OP_GET_CALLABLE || op == GL_OP_SET_GLOBAL ||
            op == GL_OP_JUMP || op == GL_OP_JUMP_IF_FALSE || op == GL_OP_EVAL_AST) {
            i += 2;
        } else if (op == GL_OP_CALL || op == GL_OP_TAIL_CALL) {
            i += 1;
        }
    }

    TEST(used_fallback == 0, "nth call compiles natively");
    TEST(matched, "Call argument errors point at the argument");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_for_compiles_natively(void) {
    gl_ast_node_t *body = parse_body("((let ((s 0)) (for (x '(1 2 3)) (set s (+ s x))) s))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "for inside let compiles natively");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 6, "for over a list sees the surrounding let");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_for_walks_array_vector_string(void) {
    gl_ast_node_t *array_body =
        parse_body("((let ((s 0)) (for (x (array 1 2 3)) (set s (+ s x))) s))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(array_body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "for over an array compiles natively");
    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 6, "for over an array sums its elements");
    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(array_body);

    gl_ast_node_t *vector_body =
        parse_body("((let ((s 0)) (for (x (vector 4 5 6)) (set s (+ s x))) s))");
    used_fallback = 1;
    chunk = gl_compile_body(vector_body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "for over a vector compiles natively");
    res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 15, "for over a vector sums its elements");
    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(vector_body);

    gl_ast_node_t *string_body = parse_body("((let ((n 0)) (for (c \"ab\") (set n (+ n 1))) n))");
    used_fallback = 1;
    chunk = gl_compile_body(string_body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "for over a string compiles natively");
    res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 2, "for over a string counts its characters");
    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(string_body);
}

static void test_for_inside_while_reuses_slots(void) {
    gl_ast_node_t *body = parse_body(
        "((let ((i 0) (s 0)) (while (< i 2) (for (x '(1 2)) (set s (+ s x))) (set i (+ i 1))) s))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "for inside while compiles natively");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 6, "for inside while rebinds each iteration");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_call_location_is_callee(void) {
    gl_ast_node_t *body = parse_body("((car 1))");
    gl_ast_node_t *head = body->value.cons.car->value.cons.car;
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    size_t i = 0;
    int matched = 0;

    while (i < chunk->code.size) {
        uint8_t op = gl_chunk_read_u8(chunk, i);
        gl_location_t loc = gl_chunk_location_at(chunk, i);
        if (op == GL_OP_CALL || op == GL_OP_TAIL_CALL) {
            matched = loc.column == head->location.column;
            break;
        }
        ++i;
        if (op == GL_OP_CONST || op == GL_OP_GET_LOCAL || op == GL_OP_SET_LOCAL ||
            op == GL_OP_GET_GLOBAL || op == GL_OP_GET_CALLABLE || op == GL_OP_SET_GLOBAL ||
            op == GL_OP_JUMP || op == GL_OP_JUMP_IF_FALSE || op == GL_OP_EVAL_AST) {
            i += 2;
        } else if (op == GL_OP_CALL || op == GL_OP_TAIL_CALL) {
            i += 1;
        }
    }

    TEST(used_fallback == 0, "car call compiles natively");
    TEST(matched, "Call errors point at the callee");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_local_call(void) {
    gl_parser_t def = gl_make_parser("(defun local-add1 (x) (+ x 1))", "<test>");
    gl_parse_and_eval(&def);
    gl_parser_destroy(&def);

    gl_ast_node_t *body = parse_body("((let ((g local-add1)) (g 4)))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "A local callee compiles natively");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 5, "A local holding a function can be called");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_local_shadows_if(void) {
    gl_ast_node_t *body = parse_body("((let ((if 1)) (if 2 3)))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "A local named if compiles as a call");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res == NULL, "Calling a non-callable local named if fails");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_let_star_compiles_natively(void) {
    gl_ast_node_t *body = parse_body("((let* ((a 1) (b a)) b))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "let* compiles natively");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 1, "let* initializer sees the previous binding");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_let_star_inside_let(void) {
    gl_ast_node_t *body = parse_body("((let ((a 1)) (let* ((b a) (c (+ b 1))) c)))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "let* inside let compiles natively");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 2, "let* inside let reads the outer binding");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_fallback_sees_let_locals(void) {
    gl_ast_node_t *body = parse_body("((let ((a 1)) (set fb-global a)))");
    int used_fallback = 0;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "A global set still falls back");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL && gl_value_get_int(res) == 1, "Fallback set reads a compiled let binding");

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

static void test_specform_falls_back(void) {
    gl_ast_node_t *body = parse_body("((defun sf-fn () 1))");
    int used_fallback = 0;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "defun is not compiled natively, so it falls back");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res != NULL, "The fallback runs defun through the tree-walker");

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

static void test_call_prefers_function_binding(void) {
    gl_parser_t def = gl_make_parser(
        "(defun call-foo () 1) (set call-foo 2) (defun call-f () (call-foo))", "<test>");
    gl_parse_and_eval(&def);
    gl_parser_destroy(&def);

    gl_value_t *fn = gl_env_get_fun((gl_env_t *)gl_global_env->val, "call-f");
    TEST(fn != NULL, "call-f is defined");
    int fallback = 1;
    gl_value_t *res = gl_vm_call_function(gl_value_get_function(fn), NULL, &fallback);
    TEST(res != NULL && gl_value_get_int(res) == 1, "A compiled call uses the function binding");
    TEST(fallback == 0, "A direct call compiles natively");
}

static void test_undefined_call_reports_function(void) {
    gl_ast_node_t *body = parse_body("((no-such-fn))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 1, "An undefined head falls back so a later macro can expand");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res == NULL, "An undefined compiled call fails");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_collection_literals_see_locals(void) {
    gl_ast_node_t *body = parse_body("((let ((a 1)) [a 2]))");
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "Array literal compiles natively");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    char *printed = res != NULL ? gl_value_to_string(res) : NULL;
    TEST(printed != NULL && strcmp(printed, "[1 2]") == 0, "Array literal reads a let binding");
    free(printed);

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);

    body = parse_body("((let ((a 1)) {a 2}))");
    used_fallback = 1;
    chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    TEST(used_fallback == 0, "Vector literal compiles natively");

    res = gl_vm_run(chunk, gl_global_env, NULL);
    printed = res != NULL ? gl_value_to_string(res) : NULL;
    TEST(printed != NULL && strcmp(printed, "{1 2}") == 0, "Vector literal reads a let binding");
    free(printed);

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_set_global_rejects_constant(void) {
    gl_env_set_const((gl_env_t *)gl_global_env->val, "sg-const", gl_value_make_int(1));

    gl_ast_node_t *body = parse_body("((set-global sg-const 2))");
    gl_ast_node_t *name = body->value.cons.car->value.cons.cdr->value.cons.car;
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, NULL, 0, gl_global_env, &used_fallback);
    size_t i = 0;
    int matched = 0;
    TEST(used_fallback == 0, "set-global on a constant still compiles natively");

    while (i < chunk->code.size) {
        uint8_t op = gl_chunk_read_u8(chunk, i);
        gl_location_t loc = gl_chunk_location_at(chunk, i);
        if (op == GL_OP_SET_GLOBAL) {
            matched = loc.column == name->location.column;
            break;
        }
        ++i;
        if (op == GL_OP_CONST || op == GL_OP_GET_LOCAL || op == GL_OP_SET_LOCAL ||
            op == GL_OP_GET_GLOBAL || op == GL_OP_SET_GLOBAL || op == GL_OP_JUMP ||
            op == GL_OP_JUMP_IF_FALSE || op == GL_OP_EVAL_AST) {
            i += 2;
        } else if (op == GL_OP_CALL || op == GL_OP_TAIL_CALL) {
            i += 1;
        }
    }
    TEST(matched, "set-global errors point at the variable name");

    gl_value_t *res = gl_vm_run(chunk, gl_global_env, NULL);
    TEST(res == NULL, "set-global on a constant fails through the VM op");

    gl_value_t *stored = gl_env_get_var((gl_env_t *)gl_global_env->val, "sg-const");
    TEST(stored != NULL && gl_value_get_int(stored) == 1, "the constant keeps its original value");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_tail_calls_reuse_frame(void) {
    gl_parser_t def =
        gl_make_parser("(defun tc-loop (n acc) (if (= n 0) acc (tc-loop (- n 1) (+ acc 1))))"
                       "(defun tc-even (n) (if (= n 0) t (tc-odd (- n 1))))"
                       "(defun tc-odd (n) (if (= n 0) nil (tc-even (- n 1))))"
                       "(defun tc-let (n) (let ((m n)) (if (= m 0) 0 (+ 1 (tc-let (- m 1))))))",
                       "<test>");
    gl_parse_and_eval(&def);
    gl_parser_destroy(&def);

    int prev = gl_vm_enabled;
    gl_vm_enabled = 1;

    gl_parser_t loop = gl_make_parser("(tc-loop 300000 0)", "<test>");
    gl_value_t *res = gl_parse_and_eval(&loop);
    gl_parser_destroy(&loop);
    TEST(res != NULL && gl_value_get_int(res) == 300000, "Self tail call runs in constant C stack");

    gl_parser_t mutual = gl_make_parser("(tc-even 300001)", "<test>");
    res = gl_parse_and_eval(&mutual);
    gl_parser_destroy(&mutual);
    TEST(res != NULL && res->type == GL_VAL_NIL, "Mutual tail calls run in constant C stack");

    gl_parser_t nested = gl_make_parser("(tc-let 50)", "<test>");
    res = gl_parse_and_eval(&nested);
    gl_parser_destroy(&nested);
    TEST(res != NULL && gl_value_get_int(res) == 50, "Call inside let body is not a tail call");

    gl_vm_enabled = prev;
}

static void test_tail_position_opcodes(void) {
    gl_ast_node_t *body = parse_body("((if (= x 0) (car x) (+ 1 (car x))))");
    char *params[] = {"x"};
    int used_fallback = 1;
    gl_chunk_t *chunk = gl_compile_body(body, params, 1, gl_global_env, &used_fallback);

    int tail = 0;
    int plain = 0;
    size_t i = 0;
    while (i < chunk->code.size) {
        uint8_t op = gl_chunk_read_u8(chunk, i++);
        if (op == GL_OP_TAIL_CALL) {
            ++tail;
        } else if (op == GL_OP_CALL) {
            ++plain;
        }
        if (op == GL_OP_CONST || op == GL_OP_GET_LOCAL || op == GL_OP_SET_LOCAL ||
            op == GL_OP_GET_GLOBAL || op == GL_OP_GET_CALLABLE || op == GL_OP_SET_GLOBAL ||
            op == GL_OP_JUMP || op == GL_OP_JUMP_IF_FALSE || op == GL_OP_EVAL_AST ||
            op == GL_OP_BIND) {
            i += 2;
        } else if (op == GL_OP_CALL || op == GL_OP_TAIL_CALL) {
            i += 1;
        }
    }
    TEST(tail == 2 && used_fallback == 0, "Calls in tail position are tail calls");
    TEST(plain == 2, "Calls in argument position stay plain calls");

    gl_chunk_destroy(chunk);
    free(chunk);
    gl_ast_destroy(body);
}

static void test_vm_recursion_limit(void) {
    gl_parser_t def =
        gl_make_parser("(defun rl-deep (n) (if (= n 0) 0 (+ 1 (rl-deep (- n 1)))))", "<test>");
    gl_parse_and_eval(&def);
    gl_parser_destroy(&def);

    int prev = gl_vm_enabled;
    gl_vm_enabled = 1;

    gl_parser_t shallow = gl_make_parser("(rl-deep 200)", "<test>");
    gl_value_t *res = gl_parse_and_eval(&shallow);
    gl_parser_destroy(&shallow);
    TEST(res != NULL && gl_value_get_int(res) == 200, "Recursion below the limit succeeds");

    gl_parser_t deep = gl_make_parser("(rl-deep 100000)", "<test>");
    res = gl_parse_and_eval(&deep);
    gl_parser_destroy(&deep);
    TEST(res == NULL, "Recursion past the limit fails instead of overflowing");

    gl_parser_t again = gl_make_parser("(rl-deep 50)", "<test>");
    res = gl_parse_and_eval(&again);
    gl_parser_destroy(&again);
    TEST(res != NULL && gl_value_get_int(res) == 50, "Depth is restored after the error");

    gl_vm_enabled = prev;
}

static void test_compile_survives_gc(void) {
    gl_ast_node_t *body = parse_body("((let ((a 1) (b 2)) (+ a b)))");
    char *params[] = {"x", "y", "z"};
    int symbols = 1;

    for (size_t n = 0; n < 5000; ++n) {
        int used_fallback = 0;
        gl_chunk_t *chunk = gl_compile_body(body, params, 3, gl_global_env, &used_fallback);
        for (size_t i = 0; i < chunk->constants.size; ++i) {
            gl_value_t *val = *gl_value_vector_at(&chunk->constants, i);
            if (val->type != GL_VAL_SYMBOL && val->type != GL_VAL_INT) {
                symbols = 0;
            }
        }
        gl_chunk_destroy(chunk);
        free(chunk);
    }
    TEST(symbols, "Constants stay valid while compiling");
    TEST(gl_gc_enabled == 1, "GC is re-enabled after compiling");

    gl_ast_destroy(body);
}

int main(void) {
    gl_init_memory_heap();
    gl_init_global_env();

    test_arithmetic_with_param();
    test_if_both_branches();
    test_if_multiple_alternates();
    test_let_locals();
    test_let_inits_use_outer_scope();
    test_sequential_lets_reuse_slots();
    test_let_inside_while();
    test_vm_call_function();
    test_vm_copies_mutable_args();
    test_eval_sees_vm_params();
    test_optional_and_rest_params();
    test_macro_expands_natively();
    test_redefined_macro_recompiles();
    test_macro_defined_in_body();
    test_while_and_set_local();
    test_quote_compiles_natively();
    test_progn_compiles_natively();
    test_set_global_compiles_natively();
    test_call_prefers_function_binding();
    test_undefined_call_reports_function();
    test_collection_literals_see_locals();
    test_set_global_rejects_constant();
    test_zero_arg_fallback_skips_vm();
    test_compile_survives_gc();
    test_tail_calls_reuse_frame();
    test_tail_position_opcodes();
    test_vm_recursion_limit();
    test_bad_shapes_fall_back();
    test_computed_call();
    test_call_arg_location();
    test_for_compiles_natively();
    test_for_walks_array_vector_string();
    test_for_inside_while_reuses_slots();
    test_call_location_is_callee();
    test_local_call();
    test_local_shadows_if();
    test_let_star_compiles_natively();
    test_let_star_inside_let();
    test_fallback_sees_let_locals();
    test_fallback_set_stays_on_call_frame();
    test_lambda_captures_let_local();
    test_specform_falls_back();

    gl_destroy_memory_heap();
    return test_status;
}
