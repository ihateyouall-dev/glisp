#include "lexer.h"
#include "test.h"

#include <string.h>

int test_status = 0;

void lexer_test(void) {
    const char *src = "(1 3.14 abc ; comment\n 42.a$%+-><)";

    gl_lexer_t lexer = gl_make_lexer(src, "");

    TEST(lexer.len == strlen(src), "Length");

    gl_lex_token_t token = gl_lexer_next(&lexer);

    TEST(token.type == GL_LEX_LPAREN, "LPAREN");
    TEST(token.location.pos == 0, "LPAREN pos");
    TEST(token.location.line == 1, "LPAREN line");
    TEST(token.location.column == 1, "LPAREN column");
    gl_lex_token_destroy(&token);

    token = gl_lexer_next(&lexer);

    TEST(token.type == GL_LEX_INTLITERAL, "INTLITERAL");
    TEST(strcmp(token.value, "1") == 0, "INTLITERAL value");
    TEST(token.location.pos == 1, "INTLITERAL pos");
    TEST(token.location.line == 1, "INTLITERAL line");
    TEST(token.location.column == 2, "INTLITERAL column");
    gl_lex_token_destroy(&token);

    token = gl_lexer_next(&lexer);

    TEST(token.type == GL_LEX_FLOATLITERAL, "FLOATLITERAL");
    TEST(strcmp(token.value, "3.14") == 0, "FLOATLITERAL value");
    TEST(token.location.pos == 3, "FLOATLITERAL pos");
    TEST(token.location.line == 1, "FLOATLITERAL line");
    TEST(token.location.column == 4, "FLOATLITERAL column");
    gl_lex_token_destroy(&token);

    token = gl_lexer_next(&lexer);

    TEST(token.type == GL_LEX_SYMBOL, "SYMBOL");
    TEST(strcmp(token.value, "abc") == 0, "SYMBOL value");
    TEST(token.location.pos == 8, "SYMBOL pos");
    TEST(token.location.line == 1, "SYMBOL line");
    TEST(token.location.column == 9, "SYMBOL column");
    gl_lex_token_destroy(&token);

    token = gl_lexer_next(&lexer);

    TEST(token.type == GL_LEX_SYMBOL, "Complex SYMBOL");
    TEST(strcmp(token.value, "42.a$%+-><") == 0, "Complex SYMBOL value");
    TEST(token.location.pos == 23, "Complex SYMBOL pos");
    TEST(token.location.line == 2, "Complex SYMBOL line");
    TEST(token.location.column == 2, "Complex SYMBOL column");
    gl_lex_token_destroy(&token);

    token = gl_lexer_next(&lexer);

    TEST(token.type == GL_LEX_RPAREN, "RPAREN");
    TEST(token.location.pos == 33, "RPAREN pos");
    TEST(token.location.line == 2, "RPAREN line");
    TEST(token.location.column == 12, "RPAREN column");
    gl_lex_token_destroy(&token);

    token = gl_lexer_next(&lexer);

    TEST(token.type == GL_LEX_EOF, "EOF");
    TEST(token.location.pos == 34, "EOF pos");
    TEST(token.location.line == 2, "EOF line");
    TEST(token.location.column == 13, "EOF column");
    gl_lex_token_destroy(&token);
}

void lexer_tokenize_test(void) {
    gl_lexer_t lexer = gl_make_lexer("(1 3.14 abc ; comment\n '42.a$%+-><)", "");

    gl_lex_token_vector_t tokens = gl_lexer_tokenize(&lexer);

    TEST(tokens.size == 8, "Tokens amount");

    TEST(gl_lex_token_vector_at(&tokens, 0)->type == GL_LEX_LPAREN, "Token access");
    TEST(gl_lex_token_vector_at(&tokens, 1)->type == GL_LEX_INTLITERAL, "Token access");
    TEST(gl_lex_token_vector_at(&tokens, 2)->type == GL_LEX_FLOATLITERAL, "Token access");
    TEST(gl_lex_token_vector_at(&tokens, 3)->type == GL_LEX_SYMBOL, "Token access");
    TEST(gl_lex_token_vector_at(&tokens, 4)->type == GL_LEX_QUOTE, "Token access");
    TEST(gl_lex_token_vector_at(&tokens, 5)->type == GL_LEX_SYMBOL, "Token access");
    TEST(gl_lex_token_vector_at(&tokens, 6)->type == GL_LEX_RPAREN, "Token access");
    TEST(gl_lex_token_vector_at(&tokens, 7)->type == GL_LEX_EOF, "Token access");

    gl_lex_token_vector_destroy(&tokens);
}

void lexer_strliteral_test(void) {
    gl_lexer_t lexer = gl_make_lexer("\"string\"", "");

    gl_lex_token_vector_t tokens = gl_lexer_tokenize(&lexer);

    TEST(tokens.size == 2, "Tokens amount");

    gl_lex_token_t *str = gl_lex_token_vector_at(&tokens, 0);

    TEST(str->type, "STRLITERAL type");
    TEST(strcmp(str->value, "string") == 0, "STRLITERAL value");
    TEST(str->location.pos == 0, "STRLITERAL pos");

    gl_lex_token_t *eof = gl_lex_token_vector_at(&tokens, 1);

    TEST(eof->type == GL_LEX_EOF, "EOF");

    gl_lex_token_vector_destroy(&tokens);
}

void lexer_unterminated_strliteral_test(void) {
    gl_lexer_t lexer = gl_make_lexer("\"string", "");

    gl_lex_token_vector_t tokens = gl_lexer_tokenize(&lexer);

    TEST(tokens.size == 2, "Tokens amount");

    gl_lex_token_t *str = gl_lex_token_vector_at(&tokens, 0);

    TEST(str->type, "Unterminated STRLITERAL type");
    TEST(str->location.pos == 0, "Unterminated STRLITERAL pos");

    gl_lex_token_t *eof = gl_lex_token_vector_at(&tokens, 1);

    TEST(eof->type == GL_LEX_EOF, "EOF");

    gl_lex_token_vector_destroy(&tokens);
}

void lexer_bracket_tokens_test(void) {
    gl_lexer_t lexer = gl_make_lexer("[1 2] {3 4}", "");
    gl_lex_token_vector_t tokens = gl_lexer_tokenize(&lexer);

    TEST(tokens.size == 9, "Bracket tokens count");
    TEST(gl_lex_token_vector_at(&tokens, 0)->type == GL_LEX_LSPAREN, "LSPAREN");
    TEST(gl_lex_token_vector_at(&tokens, 1)->type == GL_LEX_INTLITERAL, "INT 1");
    TEST(gl_lex_token_vector_at(&tokens, 2)->type == GL_LEX_INTLITERAL, "INT 2");
    TEST(gl_lex_token_vector_at(&tokens, 3)->type == GL_LEX_RSPAREN, "RSPAREN");
    TEST(gl_lex_token_vector_at(&tokens, 4)->type == GL_LEX_LFPAREN, "LFPAREN");
    TEST(gl_lex_token_vector_at(&tokens, 5)->type == GL_LEX_INTLITERAL, "INT 3");
    TEST(gl_lex_token_vector_at(&tokens, 6)->type == GL_LEX_INTLITERAL, "INT 4");
    TEST(gl_lex_token_vector_at(&tokens, 7)->type == GL_LEX_RFPAREN, "RFPAREN");
    TEST(gl_lex_token_vector_at(&tokens, 8)->type == GL_LEX_EOF, "EOF");

    gl_lex_token_vector_destroy(&tokens);
}

void lexer_macros_tokens_test(void) {
    gl_lexer_t lexer = gl_make_lexer("`foo ,bar ,@baz foo@bar", "");
    gl_lex_token_vector_t tokens = gl_lexer_tokenize(&lexer);

    TEST(tokens.size == 8, "Macros tokens count");
    TEST(gl_lex_token_vector_at(&tokens, 0)->type == GL_LEX_QUASIQUOTE, "QUASIQUOTE");
    TEST(gl_lex_token_vector_at(&tokens, 1)->type == GL_LEX_SYMBOL, "SYMBOL after QUASIQUOTE");
    TEST(gl_lex_token_vector_at(&tokens, 2)->type == GL_LEX_UNQUOTE, "UNQUOTE");
    TEST(gl_lex_token_vector_at(&tokens, 3)->type == GL_LEX_SYMBOL, "SYMBOL after UNQUOTE");
    TEST(gl_lex_token_vector_at(&tokens, 4)->type == GL_LEX_UNQUOTE_SPLICING, "UNQUOTE_SPLICING");
    TEST(gl_lex_token_vector_at(&tokens, 5)->type == GL_LEX_SYMBOL,
         "SYMBOL after UNQUOTE_SPLICING");
    TEST(gl_lex_token_vector_at(&tokens, 6)->type == GL_LEX_SYMBOL, "SYMBOL with @");
    TEST(gl_lex_token_vector_at(&tokens, 7)->type == GL_LEX_EOF, "EOF after macros tokens");

    gl_lex_token_vector_destroy(&tokens);
}

void lexer_encoding_test(void) {
    // A UTF-8 BOM is an encoding marker, not the start of a symbol.
    gl_lexer_t bom = gl_make_lexer("\xEF\xBB\xBF"
                                   "abc",
                                   "");
    gl_lex_token_vector_t bom_tokens = gl_lexer_tokenize(&bom);
    TEST(bom_tokens.size == 2, "BOM does not produce a token");
    TEST(gl_lex_token_vector_at(&bom_tokens, 0)->type == GL_LEX_SYMBOL, "BOM symbol type");
    TEST(strcmp(gl_lex_token_vector_at(&bom_tokens, 0)->value, "abc") == 0, "BOM symbol value");
    TEST(gl_lex_token_vector_at(&bom_tokens, 0)->location.column == 1,
         "BOM does not shift columns");
    gl_lex_token_vector_destroy(&bom_tokens);

    // An escaped quote does not end the string; the raw text is kept.
    gl_lexer_t escape = gl_make_lexer("\"a\\\"b\"", "");
    gl_lex_token_vector_t escape_tokens = gl_lexer_tokenize(&escape);
    TEST(escape_tokens.size == 2, "escaped quote tokens amount");
    TEST(gl_lex_token_vector_at(&escape_tokens, 0)->type == GL_LEX_STRLITERAL,
         "escaped quote STRLITERAL type");
    TEST(strcmp(gl_lex_token_vector_at(&escape_tokens, 0)->value, "a\\\"b") == 0,
         "escaped quote STRLITERAL value");
    TEST(gl_lex_token_vector_at(&escape_tokens, 1)->type == GL_LEX_EOF,
         "escaped quote does not swallow EOF");
    gl_lex_token_vector_destroy(&escape_tokens);

    // Columns count characters, not UTF-8 continuation bytes.
    gl_lexer_t utf8 = gl_make_lexer("\"\xC3\xA9\" ]", "");
    gl_lex_token_vector_t utf8_tokens = gl_lexer_tokenize(&utf8);
    TEST(utf8_tokens.size == 3, "UTF-8 tokens amount");
    TEST(gl_lex_token_vector_at(&utf8_tokens, 1)->location.column == 5,
         "a multi-byte character is one column");
    gl_lex_token_vector_destroy(&utf8_tokens);
}

void lexer_boundaries_test(void) {
    gl_lexer_t lexer = gl_make_lexer("\n]\n", "");
    gl_lex_token_t token = gl_lexer_next(&lexer);

    TEST(token.type == GL_LEX_RSPAREN, "Token after leading newline");
    TEST(token.location.line == 2 && token.location.column == 1, "Leading newline location");
    gl_lex_token_destroy(&token);
    token = gl_lexer_next(&lexer);
    TEST(token.location.line == 3 && token.location.column == 1, "Trailing newline location");
    gl_lex_token_destroy(&token);

    lexer = gl_make_lexer("a\0z", "");
    token = gl_lexer_next(&lexer);
    gl_lex_token_destroy(&token);
    TEST(gl_lexer_peek(&lexer) == '\0', "Peek at EOF");
    gl_lexer_advance(&lexer);
    TEST(lexer.location.pos == lexer.len && gl_lexer_current(&lexer) == '\0', "Advance at EOF");

    lexer = gl_make_lexer("#!", "");
    token = gl_lexer_next(&lexer);
    TEST(token.type == GL_LEX_EOF, "Empty shebang line");
    gl_lex_token_destroy(&token);
}

void lexer_numeric_syntax_test(void) {
    gl_lexer_t lexer = gl_make_lexer("-0 42 -23 0.00001 -1.25 1. 1e3 1.2.3 +1 .5 12\xC3\xA9", "");
    gl_lex_token_type_t types[] = {GL_LEX_INTLITERAL,   GL_LEX_INTLITERAL,   GL_LEX_INTLITERAL,
                                   GL_LEX_FLOATLITERAL, GL_LEX_FLOATLITERAL, GL_LEX_SYMBOL,
                                   GL_LEX_SYMBOL,       GL_LEX_SYMBOL,       GL_LEX_SYMBOL,
                                   GL_LEX_SYMBOL,       GL_LEX_SYMBOL};
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
        gl_lex_token_t token = gl_lexer_next(&lexer);
        TEST(token.type == types[i], "Numeric literal syntax");
        gl_lex_token_destroy(&token);
    }
}

int main(void) {
    lexer_test();
    lexer_tokenize_test();
    lexer_strliteral_test();
    lexer_bracket_tokens_test();
    lexer_macros_tokens_test();
    lexer_encoding_test();
    lexer_unterminated_strliteral_test();
    lexer_boundaries_test();
    lexer_numeric_syntax_test();

    return test_status;
}
