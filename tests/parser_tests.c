#include "ast.h"
#include "parser.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

int test_status = 0;

void test_parse_int(void) {
    const char *src = "123";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(node->type == GL_AST_INT, "Parse INT");
    TEST(node->value.integral == 123, "Parse INT value");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
}

void test_parse_float(void) {
    const char *src = "45.67";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(node->type == GL_AST_FLOAT, "Parse FLOAT");
    // strtold rounds to long double, while the literal is a double, so the
    // two values are never bit-identical.
    TEST(node->value.floating > 45.66L && node->value.floating < 45.68L, "Parse FLOAT value");
    TEST(node->value.floating > 45.66 && node->value.floating < 45.68, "Parse FLOAT value");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
}

void test_parse_symbol(void) {
    const char *src = "my_symbol";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(node->type == GL_AST_SYMBOL, "Parse SYMBOL");
    TEST(strcmp(node->value.symbol, "my_symbol") == 0, "Parse SYMBOL value");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
}

void test_parse_simple_list(void) {
    const char *src = "(1 2 3)";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *list = gl_parser_parse(&parser);
    TEST(list->type == GL_AST_CONS, "Parse simple list type");
    TEST(list->value.cons.car->type == GL_AST_INT, "List car 1");
    TEST(list->value.cons.car->value.integral == 1, "List car 1 value");
    TEST(list->value.cons.cdr->type == GL_AST_CONS, "List cdr type");
    TEST(list->value.cons.cdr->value.cons.car->type == GL_AST_INT, "List car 2");
    TEST(list->value.cons.cdr->value.cons.car->value.integral == 2, "List car 2 value");
    gl_ast_destroy(list);
    gl_parser_destroy(&parser);
}

void test_parse_nested_list(void) {
    const char *src = "(1 (2 3) 4)";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *list = gl_parser_parse(&parser);
    TEST(list->type == GL_AST_CONS, "Parse nested list type");
    TEST(list->value.cons.car->type == GL_AST_INT, "Nested list car 1");
    TEST(list->value.cons.car->value.integral == 1, "Nested list car 1 value");
    TEST(list->value.cons.cdr->type == GL_AST_CONS, "Nested list cdr type");

    gl_ast_node_t *inner = list->value.cons.cdr;
    TEST(inner->value.cons.car->type == GL_AST_CONS, "Nested inner car type");
    TEST(inner->value.cons.car->value.cons.car->type == GL_AST_INT, "Nested inner car 2");
    TEST(inner->value.cons.car->value.cons.car->value.integral == 2, "Nested inner car 2 value");
    TEST(inner->value.cons.car->value.cons.cdr->type == GL_AST_CONS, "Nested inner car 2 cdr type");
    TEST(inner->value.cons.car->value.cons.cdr->value.cons.car->type == GL_AST_INT,
         "Nested inner car 2 cdr car 3");
    TEST(inner->value.cons.car->value.cons.cdr->value.cons.car->value.integral == 3,
         "Nested inner car 2 cdr car 3 value");
    TEST(inner->value.cons.car->value.cons.cdr->value.cons.cdr->type == GL_AST_NIL,
         "Nested inner car 2 cdr cdr NIL");
    TEST(inner->value.cons.cdr->type == GL_AST_CONS, "Nested inner cdr type");
    TEST(inner->value.cons.cdr->value.cons.car->type == GL_AST_INT, "Nested inner cdr car 4");
    TEST(inner->value.cons.cdr->value.cons.car->value.integral == 4,
         "Nested inner cdr car 4 value");
    TEST(inner->value.cons.cdr->value.cons.cdr->type == GL_AST_NIL,
         "Nested inner cdr car 4 cdr NIL");
    gl_ast_destroy(list);
    gl_parser_destroy(&parser);
}

void test_parse_complex_list(void) {
    const char *src = "((a b) c)";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *list = gl_parser_parse(&parser);
    TEST(list->type == GL_AST_CONS, "Parse complex list type");
    TEST(list->value.cons.car->type == GL_AST_CONS, "Complex list car type");
    TEST(list->value.cons.car->value.cons.car->type == GL_AST_SYMBOL,
         "Complex list car car symbol");
    TEST(strcmp(list->value.cons.car->value.cons.car->value.symbol, "a") == 0,
         "Complex list car car symbol value");
    TEST(list->value.cons.car->value.cons.cdr->type == GL_AST_CONS, "Complex list car car cdr");
    TEST(list->value.cons.car->value.cons.cdr->value.cons.car->type == GL_AST_SYMBOL,
         "Complex list car car cdr car symbol");
    TEST(strcmp(list->value.cons.car->value.cons.cdr->value.cons.car->value.symbol, "b") == 0,
         "Complex list car car cdr car symbol value");
    TEST(list->value.cons.car->value.cons.cdr->value.cons.cdr->type == GL_AST_NIL,
         "Complex list car car cdr cdr NIL");
    TEST(list->value.cons.cdr->type == GL_AST_CONS, "Complex list cdr type");
    TEST(list->value.cons.cdr->value.cons.car->type == GL_AST_SYMBOL,
         "Complex list cdr car symbol");
    TEST(strcmp(list->value.cons.cdr->value.cons.car->value.symbol, "c") == 0,
         "Complex list cdr car symbol value");
    TEST(list->value.cons.cdr->value.cons.cdr->type == GL_AST_NIL, "Complex list cdr car cdr NIL");
    gl_ast_destroy(list);
    gl_parser_destroy(&parser);
}

void test_parse_empty_list(void) {
    const char *src = "()";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *list = gl_parser_parse(&parser);
    TEST(list->type == GL_AST_NIL, "Empty list type");
    gl_ast_destroy(list);
    gl_parser_destroy(&parser);
}

void test_parse_quoted_symbol(void) {
    const char *src = "'hello world";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *quoted = gl_parser_parse(&parser);
    gl_ast_node_t *not_quoted = gl_parser_parse(&parser);

    TEST(quoted->type == GL_AST_CONS, "Quoted type");
    TEST(strcmp(quoted->value.cons.car->value.symbol, "quote") == 0, "Quoted value");
    TEST(strcmp(quoted->value.cons.cdr->value.cons.car->value.symbol, "hello") == 0,
         "Quoted value");

    TEST(not_quoted->type == GL_AST_SYMBOL, "Not quoted type");
    TEST(strcmp(not_quoted->value.symbol, "world") == 0, "Not quoted value");

    gl_ast_node_t *last = gl_parser_parse(&parser);

    TEST(!last, "Last parser node");

    gl_ast_destroy(quoted);
    gl_ast_destroy(not_quoted);
    gl_parser_destroy(&parser);
}

/* void test_parse_quoted_complex_list(void) { */
/*     const char *src = "'((a b) c)"; */
/*     gl_parser_t parser = gl_make_parser(src); */
/*     gl_ast_node_t *list = gl_parser_parse(&parser); */
/*     TEST(list->type == GL_AST_CONS, "Parse quoted complex list type"); */
/*     TEST(list->value.cons.car->type == GL_AST_CONS, "Quoted complex list car type"); */
/*     TEST(list->value.cons.car->value.cons.car->type == GL_AST_SYMBOL, */
/*          "Quoted complex list car car symbol"); */
/*     TEST(strcmp(list->value.cons.car->value.cons.car->value.symbol, "a") == 0, */
/*          "Quoted complex list car car symbol value"); */
/*     TEST(list->value.cons.car->value.cons.cdr->type == GL_AST_CONS, */
/*          "Quoted complex list car car cdr"); */
/*     TEST(list->value.cons.car->value.cons.cdr->value.cons.car->type == GL_AST_SYMBOL, */
/*          "Quoted complex list car car cdr car symbol"); */
/*     TEST(strcmp(list->value.cons.car->value.cons.cdr->value.cons.car->value.symbol, "b") == 0, */
/*          "Quoted complex list car car cdr car symbol value"); */
/*     TEST(list->value.cons.car->value.cons.cdr->value.cons.cdr->type == GL_AST_NIL, */
/*          "Quoted complex list car car cdr cdr NIL"); */
/*     TEST(list->value.cons.cdr->type == GL_AST_CONS, "Quoted complex list cdr type"); */
/*     TEST(list->value.cons.cdr->value.cons.car->type == GL_AST_SYMBOL, */
/*          "Quoted complex list cdr car symbol"); */
/*     TEST(strcmp(list->value.cons.cdr->value.cons.car->value.symbol, "c") == 0, */
/*          "Quoted complex list cdr car symbol value"); */
/*     TEST(list->value.cons.cdr->value.cons.cdr->type == GL_AST_NIL, */
/*          "Quoted complex list cdr car cdr NIL"); */
/*     gl_ast_destroy(list); */
/*     gl_parser_destroy(&parser); */
/* } */

void test_parse_array(void) {
    const char *src = "[1 2 3]";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(node->type == GL_AST_ARRAY, "Parse ARRAY type");
    TEST(node->value.array.size == 3, "Parse ARRAY size");
    TEST(node->value.array.data[0]->type == GL_AST_INT, "ARRAY elem 0 type");
    TEST(node->value.array.data[0]->value.integral == 1, "ARRAY elem 0 val");
    TEST(node->value.array.data[1]->type == GL_AST_INT, "ARRAY elem 1 type");
    TEST(node->value.array.data[1]->value.integral == 2, "ARRAY elem 1 val");
    TEST(node->value.array.data[2]->type == GL_AST_INT, "ARRAY elem 2 type");
    TEST(node->value.array.data[2]->value.integral == 3, "ARRAY elem 2 val");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
}

void test_parse_empty_array(void) {
    const char *src = "[]";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(node->type == GL_AST_ARRAY, "Parse empty ARRAY type");
    TEST(node->value.array.size == 0, "Parse empty ARRAY size");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
}

void test_parse_vector(void) {
    const char *src = "{1 2 3}";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(node->type == GL_AST_VECTOR, "Parse VECTOR type");
    TEST(node->value.vector.size == 3, "Parse VECTOR size");
    TEST((*gl_ast_vector_at(&node->value.vector, 0))->type == GL_AST_INT, "VECTOR elem 0 type");
    TEST((*gl_ast_vector_at(&node->value.vector, 0))->value.integral == 1, "VECTOR elem 0 val");
    TEST((*gl_ast_vector_at(&node->value.vector, 1))->type == GL_AST_INT, "VECTOR elem 1 type");
    TEST((*gl_ast_vector_at(&node->value.vector, 1))->value.integral == 2, "VECTOR elem 1 val");
    TEST((*gl_ast_vector_at(&node->value.vector, 2))->type == GL_AST_INT, "VECTOR elem 2 type");
    TEST((*gl_ast_vector_at(&node->value.vector, 2))->value.integral == 3, "VECTOR elem 2 val");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
}

void test_parse_empty_vector(void) {
    const char *src = "{}";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(node->type == GL_AST_VECTOR, "Parse empty VECTOR type");
    TEST(node->value.vector.size == 0, "Parse empty VECTOR size");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
}

void test_parse_nested_array_vector(void) {
    const char *src = "[[1 2] {3 4}]";
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(node->type == GL_AST_ARRAY, "Parse nested ARRAY type");
    TEST(node->value.array.size == 2, "Parse nested ARRAY size");
    TEST(node->value.array.data[0]->type == GL_AST_ARRAY, "Nested elem 0 is ARRAY");
    TEST(node->value.array.data[0]->value.array.size == 2, "Nested inner ARRAY size");
    TEST(node->value.array.data[1]->type == GL_AST_VECTOR, "Nested elem 1 is VECTOR");
    TEST(node->value.array.data[1]->value.vector.size == 2, "Nested inner VECTOR size");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
}

// The parser recurses once per bracket, so deep input must be rejected instead
// of overflowing the C stack.
void test_parse_nesting_limit(void) {
    char src[4001];
    size_t depth = 2000;

    for (size_t i = 0; i < depth; ++i) {
        src[i] = '(';
        src[depth + i] = ')';
    }
    src[depth * 2] = '\0';

    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(node == NULL, "Deep nesting is rejected");
    gl_parser_destroy(&parser);

    memset(src, '\'', depth);
    src[depth] = '0';
    src[depth + 1] = '\0';
    parser = gl_make_parser(src, "");
    node = gl_parser_parse(&parser);
    TEST(node == NULL, "Deep prefix nesting is rejected");
    gl_parser_destroy(&parser);
}

// Integers that do not fit in int64_t become bignum literals; floats that
// overflow their type become diagnostics instead of killing the process.
void test_parse_numeric_overflow(void) {
    gl_ast_node_t *node = NULL;

    gl_parser_t parser = gl_make_parser("9223372036854775808", "");
    node = gl_parser_parse(&parser);
    TEST(node != NULL && node->type == GL_AST_BIGNUM, "Integer literal overflow becomes a bignum");
    TEST(node != NULL && strcmp(node->value.bigint, "9223372036854775808") == 0,
         "Bignum literal keeps its digits");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);

    // long double reaches about 1e4932, so the literal needs more digits.
    char src[6000];
    memset(src, '9', sizeof(src) - 3);
    src[sizeof(src) - 3] = '.';
    src[sizeof(src) - 2] = '0';
    src[sizeof(src) - 1] = '\0';

    parser = gl_make_parser(src, "");
    node = gl_parser_parse(&parser);
    TEST(node == NULL, "Float literal overflow is rejected");
    gl_parser_destroy(&parser);
}

void test_parse_quasiquote_sugar(void) {
    gl_parser_t parser = gl_make_parser("`(a ,b ,@c)", "");
    gl_ast_node_t *node = gl_parser_parse(&parser);

    TEST(node != NULL && node->type == GL_AST_CONS, "Quasiquote sugar form");
    gl_ast_node_t *name = gl_ast_cons_nth_car(node, 0);
    TEST(name != NULL && name->type == GL_AST_SYMBOL &&
             strcmp(name->value.symbol, "quasiquote") == 0,
         "Quasiquote sugar head");

    gl_ast_node_t *body = gl_ast_cons_nth_car(node, 1);
    gl_ast_node_t *unquote = gl_ast_cons_nth_car(body, 1);
    gl_ast_node_t *splicing = gl_ast_cons_nth_car(body, 2);

    TEST(unquote != NULL && unquote->type == GL_AST_CONS &&
             strcmp(unquote->value.cons.car->value.symbol, "unquote") == 0,
         "Unquote sugar");
    TEST(splicing != NULL && splicing->type == GL_AST_CONS &&
             strcmp(splicing->value.cons.car->value.symbol, "unquote-splicing") == 0,
         "Unquote-splicing sugar");

    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
}

void test_parse_dangling_quote(void) {
    gl_parser_t parser = gl_make_parser("'", "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(node == NULL, "Dangling quote is rejected");
    gl_parser_destroy(&parser);

    parser = gl_make_parser("#'", "");
    node = gl_parser_parse(&parser);
    TEST(node == NULL, "Dangling funquote is rejected");
    gl_parser_destroy(&parser);

    parser = gl_make_parser("`", "");
    node = gl_parser_parse(&parser);
    TEST(node == NULL, "Dangling quasiquote is rejected");
    gl_parser_destroy(&parser);

    parser = gl_make_parser(",", "");
    node = gl_parser_parse(&parser);
    TEST(node == NULL, "Dangling unquote is rejected");
    gl_parser_destroy(&parser);

    parser = gl_make_parser(",@", "");
    node = gl_parser_parse(&parser);
    TEST(node == NULL, "Dangling unquote-splicing is rejected");
    gl_parser_destroy(&parser);
}

void test_parse_reader_edges(void) {
    const char *bad[] = {"(. 1)",    "(1 .)", "(1 . . 2)", "(1 . 2 3)",
                         "(1 . [2)", "[1}",   "{1]",       "(1 \"abc\\"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        gl_parser_t parser = gl_make_parser(bad[i], "");
        gl_ast_node_t *node = gl_parser_parse(&parser);
        TEST(node == NULL, "Malformed reader input is rejected");
        gl_ast_destroy(node);
        gl_parser_destroy(&parser);
    }

    gl_parser_t parser = gl_make_parser("(1 2 . 3)", "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(gl_ast_cons_length(node) == 2, "Dotted list cons length");
    TEST(gl_ast_cons_length(NULL) == 0, "Null AST cons length");
    gl_ast_node_t *copy = gl_ast_copy(node);
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
    gl_ast_node_t *tail = gl_ast_cons_nth_cdr(copy, 1);
    TEST(tail != NULL && tail->type == GL_AST_INT && tail->value.integral == 3,
         "Dotted tail survives AST copy");
    gl_ast_destroy(copy);
}

void test_parse_long_literals(void) {
    size_t len = 100000;
    char *src = malloc(len + 2);
    TEST(src != NULL, "Long literal buffer");
    if (src == NULL) {
        return;
    }
    src[0] = '-';
    memset(src + 1, '9', len);
    src[len + 1] = '\0';

    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    gl_ast_node_t *copy = gl_ast_copy(node);
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
    TEST(copy != NULL && copy->type == GL_AST_BIGNUM && strcmp(copy->value.bigint, src) == 0,
         "Long integer keeps every digit after AST copy");
    gl_ast_destroy(copy);

    memset(src, '0', len);
    src[len] = '7';
    parser = gl_make_parser(src, "");
    node = gl_parser_parse(&parser);
    TEST(node != NULL && node->type == GL_AST_INT && node->value.integral == 7,
         "Long leading zeros keep small integer type");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);

    src[len - 1] = '.';
    src[len] = '5';
    parser = gl_make_parser(src, "");
    node = gl_parser_parse(&parser);
    TEST(node != NULL && node->type == GL_AST_FLOAT && node->value.floating == 0.5L,
         "Long decimal keeps exact fractional value");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
    free(src);
}

void parser_test(void) {
    test_parse_int();
    test_parse_float();
    test_parse_symbol();
    test_parse_simple_list();
    test_parse_nested_list();
    test_parse_complex_list();
    test_parse_empty_list();
    test_parse_quoted_symbol();
    /* test_parse_quoted_complex_list(); */
    test_parse_array();
    test_parse_empty_array();
    test_parse_vector();
    test_parse_empty_vector();
    test_parse_nested_array_vector();
    test_parse_nesting_limit();
    test_parse_numeric_overflow();
    test_parse_quasiquote_sugar();
    test_parse_dangling_quote();
    test_parse_reader_edges();
    test_parse_long_literals();
}

int main(void) {
    parser_test();
    return test_status;
}
