/**
 * @file parser.c
 * @brief Recursive-descent parser that turns tokens into AST nodes.
 */

#include "parser.h"

#include "ast.h"
#include "diagnostics.h"
#include "lexer.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

// A form nested more than this many levels deep is reported as an error: the
// parser recurses once per bracket, so a runaway input has to end with a
// diagnostic instead of a crash.
static const size_t GL_MAX_PARSE_DEPTH = 1000;

void gl_parser_init(gl_parser_t *parser, const char *src, const char *name) {
    gl_lexer_t lexer = gl_make_lexer(src, name); // NOLINT
    parser->tokens = gl_lexer_tokenize(&lexer);
    parser->src = src;
    parser->pos = 0;
    parser->depth = 0;
    parser->prefix_depth = 0;
}

gl_parser_t gl_make_parser(const char *src, const char *name) {
    gl_parser_t res;
    gl_parser_init(&res, src, name);
    return res;
}

void gl_parser_destroy(gl_parser_t *parser) {
    gl_lex_token_vector_destroy(&parser->tokens);
    parser->pos = 0;
}

static gl_lex_token_t __gl_parser_current_token(gl_parser_t *parser) {
    return *gl_lex_token_vector_at(&parser->tokens, parser->pos);
}

static void __gl_parser_advance(gl_parser_t *parser) { ++parser->pos; }

// Parses an integer literal. Values outside int64_t become bignum literals.
static gl_ast_node_t *__gl_parser_parse_int(gl_parser_t *parser) {
    gl_lex_token_t token = __gl_parser_current_token(parser);

    char *endptr;
    errno = 0;
    int64_t val = strtoll(token.value, &endptr, 10);

    __gl_parser_advance(parser);
    if (errno == ERANGE) {
        return gl_ast_make_bignum(token.value, token.location);
    }
    return gl_ast_make_int(val, token.location);
}

static gl_ast_node_t *__gl_parser_parse_symbol(gl_parser_t *parser) {
    gl_lex_token_t token = __gl_parser_current_token(parser);
    __gl_parser_advance(parser);
    return gl_ast_make_symbol(token.value, token.location);
}

static gl_ast_node_t *__gl_parser_parse_string(gl_parser_t *parser) {
    gl_lex_token_t token = __gl_parser_current_token(parser);
    __gl_parser_advance(parser);
    return gl_ast_make_string(token.value, token.location);
}

// Parses a floating-point literal; overflow is fatal.
static gl_ast_node_t *__gl_parser_parse_float(gl_parser_t *parser) {
    gl_lex_token_t token = __gl_parser_current_token(parser);

    char *endptr;
    errno = 0;
    long double val = strtold(token.value, &endptr);

    // ERANGE covers overflow and underflow alike; a subnormal is a valid
    // value, only an infinity is out of range.
    if (errno == ERANGE && isinf(val)) {
        gl_diagnostic_report_error(
            gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, token.location, "Numeric overflow"));
        return NULL;
    }

    __gl_parser_advance(parser);
    return gl_ast_make_float(val, token.location);
}

static gl_ast_node_t *__gl_parser_parse_list(gl_parser_t *parser);
static gl_ast_node_t *__gl_parser_parse_array(gl_parser_t *parser);
static gl_ast_node_t *__gl_parser_parse_vector(gl_parser_t *parser);
static gl_ast_node_t *__gl_parser_parse_form(gl_parser_t *parser);

// Parses one expression and keeps the recursive descent within its budget.
static gl_ast_node_t *__gl_parser_parse_expression(gl_parser_t *parser) {
    // parser->depth counts the enclosing expressions, so a form nested exactly
    // GL_MAX_PARSE_DEPTH levels deep is still within the documented limit.
    if (parser->depth > GL_MAX_PARSE_DEPTH) {
        gl_lex_token_t token = __gl_parser_current_token(parser);
        gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, token.location,
                                                 "Maximum nesting depth exceeded"));
        return NULL;
    }

    ++parser->depth;
    gl_ast_node_t *res = __gl_parser_parse_form(parser);
    --parser->depth;
    return res;
}

// Parses the operand of a prefix form. The missing-operand error is reported
// only for the outermost prefix: an inner failure has already reported its
// cause, and a chain of prefixes would otherwise print one diagnostic per
// level.
static gl_ast_node_t *__gl_parser_parse_prefix_operand(gl_parser_t *parser, gl_location_t location,
                                                       const char *message) {
    ++parser->prefix_depth;
    gl_ast_node_t *operand = __gl_parser_parse_expression(parser);
    --parser->prefix_depth;

    if (operand == NULL && parser->prefix_depth == 0) {
        gl_diagnostic_report_error(
            gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, location, (char *)message));
    }
    return operand;
}

// Decides which parser function to call for the current token.
// Quote and funquote are prefix forms: they wrap the next expression.
static gl_ast_node_t *__gl_parser_parse_form(gl_parser_t *parser) {
    gl_lex_token_t token = __gl_parser_current_token(parser);

    if (token.type == GL_LEX_QUOTE) {
        __gl_parser_advance(parser);

        gl_ast_node_t *operand = __gl_parser_parse_prefix_operand(parser, token.location,
                                                                  "Expected an expression after '");
        if (operand == NULL) {
            return NULL;
        }
        return gl_ast_make_quote(operand);
    }

    if (token.type == GL_LEX_FUNQUOTE) {
        __gl_parser_advance(parser);

        gl_ast_node_t *operand = __gl_parser_parse_prefix_operand(
            parser, token.location, "Expected an expression after #'");
        if (operand == NULL) {
            return NULL;
        }
        return gl_ast_make_funquote(operand);
    }

    if (token.type == GL_LEX_QUASIQUOTE) {
        __gl_parser_advance(parser);

        gl_ast_node_t *operand = __gl_parser_parse_prefix_operand(parser, token.location,
                                                                  "Expected an expression after `");
        if (operand == NULL) {
            return NULL;
        }
        return gl_ast_make_quasiquote(operand);
    }

    if (token.type == GL_LEX_UNQUOTE) {
        __gl_parser_advance(parser);

        gl_ast_node_t *operand = __gl_parser_parse_prefix_operand(parser, token.location,
                                                                  "Expected an expression after ,");
        if (operand == NULL) {
            return NULL;
        }
        return gl_ast_make_unquote(operand);
    }

    if (token.type == GL_LEX_UNQUOTE_SPLICING) {
        __gl_parser_advance(parser);

        gl_ast_node_t *operand = __gl_parser_parse_prefix_operand(
            parser, token.location, "Expected an expression after ,@");
        if (operand == NULL) {
            return NULL;
        }
        return gl_ast_make_unquote_splicing(operand);
    }

    if (token.type == GL_LEX_LPAREN) {
        return __gl_parser_parse_list(parser);
    }

    if (token.type == GL_LEX_LSPAREN) {
        return __gl_parser_parse_array(parser);
    }

    if (token.type == GL_LEX_LFPAREN) {
        return __gl_parser_parse_vector(parser);
    }

    gl_ast_node_t *res = NULL;

    switch (token.type) {
    case GL_LEX_INTLITERAL:
        res = __gl_parser_parse_int(parser);
        break;
    case GL_LEX_FLOATLITERAL:
        res = __gl_parser_parse_float(parser);
        break;
    case GL_LEX_SYMBOL:
        res = __gl_parser_parse_symbol(parser);
        break;
    case GL_LEX_STRLITERAL:
        if (token.status == LEX_ERROR) {
            const char *message =
                token.error != NULL ? token.error : "Unterminated string, expected '\"' to close";
            gl_diagnostic_report_error(
                gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, token.location, (char *)message));
            break;
        }
        res = __gl_parser_parse_string(parser);
        break;
    case GL_LEX_EOF:
        // End of input is the normal end of a unit; an unfinished form reports
        // its own error at the level that started it.
        return NULL;
    default: {
        gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, token.location,

                                                 "Unexpected token"));
    }
    }
    return res;
}

// Builds a cons chain terminated by a nil node.
static gl_ast_node_t *__gl_parser_parse_list(gl_parser_t *parser) {
    gl_ast_node_t *list_head = NULL;
    gl_ast_node_t *current_tail = NULL;

    gl_lex_token_t lparen = __gl_parser_current_token(parser);
    __gl_parser_advance(parser);

    while (1) {
        gl_lex_token_t token = __gl_parser_current_token(parser);

        if (token.type == GL_LEX_RPAREN) {
            __gl_parser_advance(parser);
            // Empty list is similar to nil
            if (list_head == NULL) {
                return gl_ast_make_nil(token.location);
            }
            break;
        }

        if (token.type == GL_LEX_EOF) { // List is not closed
            gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, lparen.location,
                                                     "Expected ')' to close expression"));
            gl_ast_destroy(list_head);
            return NULL;
        }

        // Dotted pair: (a b . c) puts c in the cdr of the last cell.
        if (token.type == GL_LEX_SYMBOL && token.value != NULL && strcmp(token.value, ".") == 0) {
            if (list_head == NULL) {
                gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, token.location,
                                                         "Expected an element before '.'"));
                return NULL;
            }
            __gl_parser_advance(parser);
            gl_lex_token_t after_dot = __gl_parser_current_token(parser);
            // (a . . b) has no tail expression either: a second dot is not one.
            if (after_dot.type == GL_LEX_RPAREN || after_dot.type == GL_LEX_EOF ||
                (after_dot.type == GL_LEX_SYMBOL && after_dot.value != NULL &&
                 strcmp(after_dot.value, ".") == 0)) {
                gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, token.location,
                                                         "Expected an expression after '.'"));
                gl_ast_destroy(list_head);
                return NULL;
            }
            gl_ast_node_t *tail = __gl_parser_parse_expression(parser);
            if (tail == NULL) {
                gl_ast_destroy(list_head);
                return NULL;
            }
            gl_lex_token_t close = __gl_parser_current_token(parser);
            if (close.type != GL_LEX_RPAREN) {
                gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, close.location,
                                                         "Expected ')' after dotted tail"));
                gl_ast_destroy(tail);
                gl_ast_destroy(list_head);
                return NULL;
            }
            __gl_parser_advance(parser);
            gl_ast_destroy(current_tail->value.cons.cdr);
            current_tail->value.cons.cdr = tail;
            return list_head;
        }

        gl_ast_node_t *new_node = __gl_parser_parse_expression(parser);

        // Terminating if we got error in node parsing
        if (new_node == NULL) {
            gl_ast_destroy(list_head);
            return NULL;
        }

        if (list_head == NULL) {
            list_head =
                gl_ast_make_cons(new_node, gl_ast_make_nil(token.location), lparen.location);
            current_tail = list_head;
        } else {
            gl_ast_node_t *next_cons =
                gl_ast_make_cons(new_node, current_tail->value.cons.cdr, token.location);
            current_tail->value.cons.cdr = next_cons;
            current_tail = next_cons;
        }
    }

    return list_head;
}

// Collects elements into a temporary vector, then copies them into a fixed array.
static gl_ast_node_t *__gl_parser_parse_array(gl_parser_t *parser) {
    gl_lex_token_t lsparen = __gl_parser_current_token(parser);
    __gl_parser_advance(parser);

    gl_ast_vector_t temp;
    gl_ast_vector_init(&temp, gl_ast_node_destroy_helper);

    while (1) {
        gl_lex_token_t token = __gl_parser_current_token(parser);

        if (token.type == GL_LEX_RSPAREN) {
            __gl_parser_advance(parser);
            break;
        }

        if (token.type == GL_LEX_EOF) {
            gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, lsparen.location,
                                                     "Expected ']' to close array"));
            gl_ast_vector_destroy(&temp);
            return NULL;
        }

        gl_ast_node_t *elem = __gl_parser_parse_expression(parser);
        if (elem == NULL) {
            gl_ast_vector_destroy(&temp);
            return NULL;
        }

        gl_ast_vector_push_back(&temp, elem);
    }

    gl_ast_array_t arr;
    gl_ast_array_init(&arr, temp.size, gl_ast_node_destroy_helper);
    for (size_t i = 0; i < temp.size; ++i) {
        arr.data[i] = temp.data[i];
    }
    free(temp.data);

    return gl_ast_make_array(arr, lsparen.location);
}

// Collects elements into a growable AST vector.
static gl_ast_node_t *__gl_parser_parse_vector(gl_parser_t *parser) {
    gl_lex_token_t lfparen = __gl_parser_current_token(parser);
    __gl_parser_advance(parser);

    gl_ast_vector_t vec;
    gl_ast_vector_init(&vec, gl_ast_node_destroy_helper);

    while (1) {
        gl_lex_token_t token = __gl_parser_current_token(parser);

        if (token.type == GL_LEX_RFPAREN) {
            __gl_parser_advance(parser);
            break;
        }

        if (token.type == GL_LEX_EOF) {
            gl_diagnostic_report_error(gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, lfparen.location,
                                                     "Expected '}' to close vector"));
            gl_ast_vector_destroy(&vec);
            return NULL;
        }

        gl_ast_node_t *elem = __gl_parser_parse_expression(parser);
        if (elem == NULL) {
            gl_ast_vector_destroy(&vec);
            return NULL;
        }

        gl_ast_vector_push_back(&vec, elem);
    }

    return gl_ast_make_vector(vec, lfparen.location);
}

gl_ast_node_t *gl_parser_parse(gl_parser_t *parser) { return __gl_parser_parse_expression(parser); }
