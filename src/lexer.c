/**
 * @file lexer.c
 * @brief Implements the tokenizer for GLisp source units.
 */

#include "lexer.h"

#include "utils/alloc.h"
#include "vector.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

void gl_lex_token_destroy(gl_lex_token_t *tok) {
    if (tok == NULL) {
        return;
    }
    switch (tok->type) {
    case GL_LEX_INTLITERAL:
    case GL_LEX_FLOATLITERAL:
    case GL_LEX_STRLITERAL:
    case GL_LEX_SYMBOL:
        if (tok->status != LEX_ERROR) {
            free(tok->value);
        }
        break;
    default:
        break;
    }
    tok = NULL;
}

static void __lexer_skip_line(gl_lexer_t *lexer);

void gl_lexer_init(gl_lexer_t *lexer, const char *src, char *unit_name) {
    lexer->len = strlen(src);

    lexer->location.src = src; // NOLINT
    lexer->location.pos = 0;
    lexer->location.line = 1;
    lexer->location.column = 1;
    lexer->location.unit_name = unit_name;

    // A UTF-8 byte order mark is an encoding marker, not source text.
    if (lexer->len >= 3 && (unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB &&
        (unsigned char)src[2] == 0xBF) {
        lexer->location.pos = 3;
    }

    // Detecting UNIX shebang
    if (lexer->len >= lexer->location.pos + 2 && src[lexer->location.pos] == '#' &&
        src[lexer->location.pos + 1] == '!') {
        __lexer_skip_line(lexer);
    }
}

char gl_lexer_current(gl_lexer_t *lexer) { return lexer->location.src[lexer->location.pos]; }

char gl_lexer_peek(gl_lexer_t *lexer) {
    return lexer->location.pos < lexer->len ? lexer->location.src[lexer->location.pos + 1] : '\0';
}

void gl_lexer_advance(gl_lexer_t *lexer) {
    if (lexer->location.pos >= lexer->len) {
        return;
    }
    unsigned char ch = (unsigned char)lexer->location.src[lexer->location.pos++];

    if (ch == '\n') {
        ++lexer->location.line;
        lexer->location.column = 1;
    } else if ((ch & 0xC0) != 0x80) {
        // A UTF-8 continuation byte belongs to the previous character, so it
        // must not advance the column.
        ++lexer->location.column;
    }
}

// Advances to the beginning of the next line (or EOF).
static void __lexer_skip_line(gl_lexer_t *lexer) {
    char current;
    while ((current = gl_lexer_current(lexer)) != '\n' && current != '\0') {
        gl_lexer_advance(lexer);
    }

    // Putting lexer right after newline
    if (current == '\n') {
        gl_lexer_advance(lexer);
    }
}

// Skips whitespace and semicolon line comments.
static void __lexer_skip_empty(gl_lexer_t *lexer) {
begin:
    while (isspace((unsigned char)gl_lexer_current(lexer))) {
        gl_lexer_advance(lexer);
    }

    // Handling comments
    if (gl_lexer_current(lexer) == ';') {
        __lexer_skip_line(lexer);
        goto begin;
    }
}

static int __gl_hex_value(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

// Returns 1 when the escape whose first character is ESC decodes to a NUL byte.
// Strings are NUL-terminated, so such an escape could only silently truncate.
static int __gl_escape_is_nul(const char *esc) {
    int value = 0;
    int digits = 0;

    if (*esc == 'x' || *esc == 'X') {
        ++esc;
        while (digits < 2 && __gl_hex_value(*esc) >= 0) {
            value = value * 16 + __gl_hex_value(*esc);
            ++esc;
            ++digits;
        }
    } else if (*esc >= '0' && *esc <= '7') {
        while (digits < 3 && *esc >= '0' && *esc <= '7') {
            value = value * 8 + (*esc - '0');
            ++esc;
            ++digits;
        }
    } else {
        return 0;
    }

    return digits > 0 && (unsigned char)value == 0;
}

// Characters that terminate a symbol token.
static int __issymbol(char ch) {
    return !isspace((unsigned char)ch) && ch != '(' && ch != ')' && ch != ';' && ch != '"' &&
           ch != '\0' && ch != '[' && ch != ']' && ch != '{' && ch != '}' && ch != '`' && ch != ',';
}

static gl_lex_token_t __lexer_read_token(gl_lexer_t *lexer) {
    gl_lex_token_t res;
    res.type = GL_LEX_UNKNOWN;
    res.status = LEX_OK;
    res.value = NULL;
    res.error = NULL;
    res.location = lexer->location;

    switch (gl_lexer_current(lexer)) {
    case '(':
        res.type = GL_LEX_LPAREN;
        gl_lexer_advance(lexer);
        return res;
    case ')':
        res.type = GL_LEX_RPAREN;
        gl_lexer_advance(lexer);
        return res;
    case '[':
        res.type = GL_LEX_LSPAREN;
        gl_lexer_advance(lexer);
        return res;
    case ']':
        res.type = GL_LEX_RSPAREN;
        gl_lexer_advance(lexer);
        return res;
    case '{':
        res.type = GL_LEX_LFPAREN;
        gl_lexer_advance(lexer);
        return res;
    case '}':
        res.type = GL_LEX_RFPAREN;
        gl_lexer_advance(lexer);
        return res;
    case '\'':
        res.type = GL_LEX_QUOTE;
        gl_lexer_advance(lexer);
        return res;
    case '"':
        // The lexer copies raw string text; gl_ast_make_string decodes escapes.
        res.type = GL_LEX_STRLITERAL;
        gl_lexer_advance(lexer);
        size_t start_pos = lexer->location.pos;
        while (gl_lexer_current(lexer) != '"') {   // Searching for the end of string
            if (gl_lexer_current(lexer) == '\0') { // Handling unterminated strings
                res.status = LEX_ERROR;
                return res;
            }
            // An escaped quote does not end the string; escapes are decoded
            // later, the raw text is copied as is.
            if (gl_lexer_current(lexer) == '\\' && gl_lexer_peek(lexer) != '\0') {
                // A zero-valued escape would decode to a NUL and silently end
                // the string, so it is rejected while the token is scanned.
                const char *esc = lexer->location.src + lexer->location.pos + 1;
                if (__gl_escape_is_nul(esc)) {
                    res.status = LEX_ERROR;
                    res.error = "String literal cannot contain a NUL byte: \\0, \\00, \\x00 "
                                "and other zero-valued escapes are not supported";
                    res.location = lexer->location;
                    return res;
                }
                gl_lexer_advance(lexer);
            }
            gl_lexer_advance(lexer);
        }
        size_t length = lexer->location.pos - start_pos;
        res.value = gl_xmalloc(length + 1);
        const char *start = lexer->location.src + start_pos;
        memcpy(res.value, start, length);
        res.value[length] = '\0';

        gl_lexer_advance(lexer);
        return res;
    case '#':
        if (gl_lexer_peek(lexer) == '\'') {
            res.type = GL_LEX_FUNQUOTE;
            // Skipping # and '
            gl_lexer_advance(lexer);
            gl_lexer_advance(lexer);
            return res;
        }
        break;
    case '`':
        res.type = GL_LEX_QUASIQUOTE;
        gl_lexer_advance(lexer);
        return res;
    case ',':
        if (gl_lexer_peek(lexer) == '@') {
            res.type = GL_LEX_UNQUOTE_SPLICING;
            gl_lexer_advance(lexer);
            gl_lexer_advance(lexer);
        } else {
            res.type = GL_LEX_UNQUOTE;
            gl_lexer_advance(lexer);
        }
        return res;
    case '\0':
        res.type = GL_LEX_EOF;
        return res;
    }

    const char *start = lexer->location.src + lexer->location.pos;
    const size_t start_pos = lexer->location.pos;

    // Numeric literals: optional '-', decimal digits, and an optional
    // fractional part. Signed values are only recognized when '-' precedes a digit.
    // Detecting possible numeric literal
    if (isdigit((unsigned char)gl_lexer_current(lexer)) ||
        (gl_lexer_current(lexer) == '-' && isdigit((unsigned char)gl_lexer_peek(lexer)))) {
        res.type = GL_LEX_INTLITERAL;
        const char *end = start;
        if (*end == '-') {
            ++end;
        }
        while (isdigit((unsigned char)*end)) {
            ++end;
        }
        // Detecting float literal; a bare trailing dot is not one, so "1." is
        // not a number (string->number rejects it as well).
        if (*end == '.' && isdigit((unsigned char)end[1])) {
            res.type = GL_LEX_FLOATLITERAL;
            ++end;
            // Counting rest of digits after delimiter
            while (isdigit((unsigned char)*end)) {
                ++end;
            }
        }
        // Decimal digits cannot change the line or contain UTF-8 continuation bytes.
        lexer->location.pos += (size_t)(end - start);
        lexer->location.column += (size_t)(end - start);
    }
    while (__issymbol(gl_lexer_current(lexer))) {
        res.type = GL_LEX_SYMBOL;
        gl_lexer_advance(lexer);
    }
    if (res.type == GL_LEX_UNKNOWN) {
        res.status = LEX_ERROR;
        gl_lexer_advance(lexer);
        return res;
    }

    // Copy the scanned token text into a NUL-terminated buffer.
    // Constructing and assigning value string to result
    const size_t current_pos = lexer->location.pos;
    const size_t length = current_pos - start_pos;

    res.value = gl_xmalloc(length + 1);

    memcpy(res.value, start, length);
    res.value[length] = '\0';

    return res;
}

gl_lex_token_t gl_lexer_next(gl_lexer_t *lexer) {
    __lexer_skip_empty(lexer);
    return __lexer_read_token(lexer);
}

VECTOR_DEFINE(gl_lex_token_t, gl_lex_token_vector)

gl_lex_token_vector_t gl_lexer_tokenize(gl_lexer_t *lexer) {
    gl_lex_token_vector_t res;
    gl_lex_token_vector_init(&res, gl_lex_token_destroy);

    gl_lex_token_t current;

    do {
        current = gl_lexer_next(lexer);
        gl_lex_token_vector_push_back(&res, current);
    } while (current.type != GL_LEX_EOF);

    return res;
}

gl_lexer_t gl_make_lexer(const char *src, char *unit_name) {
    gl_lexer_t lexer;
    gl_lexer_init(&lexer, src, unit_name);
    return lexer;
}
