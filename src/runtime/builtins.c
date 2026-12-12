/**
 * @file builtins.c
 * @brief Native (C) functions callable from GLisp.
 */

#include "builtins.h"

#include "callstack.h"
#include "diagnostics.h"
#include "env.h"
#include "eval.h"
#include "location.h"
#include "memory.h"
#include "parser.h"
#include "runtime/value.h"
#include "syntax.h"
#include "utils/alloc.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef _MSC_VER
#include "utils/strdup.h"
#endif

// Not every C library exposes the S_ISDIR spelling of this test.
#ifndef S_ISDIR
#define S_ISDIR(mode) (((mode) & S_IFDIR) == S_IFDIR)
#endif

ARRAY_DEFINE(gl_function_arg_t *, gl_function_args)

#define EXPECT_ARGS(n)                                                                             \
    do {                                                                                           \
        if (args->size != n) {                                                                     \
            gl_diagnostic_report_arity_error(called_at, n, args->size);                            \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_VARGS(n)                                                                            \
    do {                                                                                           \
        if (args->size < n) {                                                                      \
            gl_diagnostic_report_variadic_arity_error(called_at, n, args->size);                   \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_RVARGS(min, max)                                                                    \
    do {                                                                                           \
        if (args->size < min || args->size > max) {                                                \
            gl_diagnostic_report_range_arity_error(called_at, min, max, args->size);               \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_INT(val)                                                                            \
    do {                                                                                           \
        if (val->type != GL_VAL_INT) {                                                             \
            __emit_type_error(called_at, "int", val);                                              \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_INTEGER(val)                                                                        \
    do {                                                                                           \
        if (val->type != GL_VAL_INT && val->type != GL_VAL_BIGNUM) {                               \
            __emit_type_error(called_at, "integer", val);                                          \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_FLOAT(val)                                                                          \
    do {                                                                                           \
        if (val->type != GL_VAL_FLOAT) {                                                           \
            __emit_type_error(called_at, "float", val);                                            \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_NUMBER(val)                                                                         \
    do {                                                                                           \
        if (val->type != GL_VAL_INT && val->type != GL_VAL_BIGNUM && val->type != GL_VAL_FLOAT) {  \
            __emit_type_error(called_at, "number", val);                                           \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_SYMBOL(val)                                                                         \
    do {                                                                                           \
        if (val->type != GL_VAL_SYMBOL) {                                                          \
            __emit_type_error(called_at, "symbol", val);                                           \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_STRING(val)                                                                         \
    do {                                                                                           \
        if (val->type != GL_VAL_STRING) {                                                          \
            __emit_type_error(called_at, "string", val);                                           \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_SYMBOL_OR_STRING(val)                                                               \
    do {                                                                                           \
        if (val->type != GL_VAL_SYMBOL && val->type != GL_VAL_STRING) {                            \
            __emit_type_error(called_at, "string or symbol", val);                                 \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_LIST(val)                                                                           \
    do {                                                                                           \
        if (val->type != GL_VAL_CONS) {                                                            \
            __emit_type_error(called_at, "list", val);                                             \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_ARRAY(val)                                                                          \
    do {                                                                                           \
        if (val->type != GL_VAL_ARRAY) {                                                           \
            __emit_type_error(called_at, "array", val);                                            \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_VECTOR(val)                                                                         \
    do {                                                                                           \
        if (val->type != GL_VAL_VECTOR) {                                                          \
            __emit_type_error(called_at, "vector", val);                                           \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_HASHMAP(val)                                                                        \
    do {                                                                                           \
        if (val->type != GL_VAL_HASHMAP) {                                                         \
            __emit_type_error(called_at, "hashmap", val);                                          \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_CALLABLE(val)                                                                       \
    do {                                                                                           \
        if (val->type != GL_VAL_FUNCTION && val->type != GL_VAL_BUILTIN) {                         \
            __emit_type_error(called_at, "callable", val);                                         \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_TYPEID(val)                                                                         \
    do {                                                                                           \
        if (val->type != GL_VAL_TYPEID) {                                                          \
            __emit_type_error(called_at, "typeid", val);                                           \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define EXPECT_FILE(val)                                                                           \
    do {                                                                                           \
        if (val->type != GL_VAL_FILE) {                                                            \
            __emit_type_error(called_at, "file", val);                                             \
            return NULL;                                                                           \
        }                                                                                          \
    } while (0)

#define NTH_ARG(n) args->data[n]

#define NTH_VAL(n) NTH_ARG(n)->val

#define NTH_LOC(n) NTH_ARG(n)->location

#define ARGC args->size

// Shared argument validation and diagnostic helpers.
static const char *__gl_value_get_type_name(gl_value_t *val);
static void __gl_format_small_value(gl_value_t *val, char *buf, size_t size);

// The type name always stays first so the established prefix is preserved; a
// small scalar value follows it in parentheses when it is safe to print.
static void __emit_type_error(gl_location_t location, const char *expected, gl_value_t *got_val) {
    const char *fmt = "Argument type mismatch. Expected %s, got %s%s";
    char repr[96] = "";
    char buf[1024] = "";

    __gl_format_small_value(got_val, repr, sizeof(repr));
    snprintf(buf, sizeof(buf), fmt, expected, __gl_value_get_type_name(got_val), repr);

    gl_error_t *err = gl_make_error(GL_TYPE_ERROR, GL_ERROR, location, buf);
    gl_diagnostic_report_error(err);
}

static void __emit_index_error(gl_location_t location, int64_t index, size_t size) {
    const char *fmt = "Index out of bounds: %lld (size %zu)";
    char buf[256] = "";

    snprintf(buf, sizeof(buf), fmt, (long long)index, size);

    gl_error_t *err = gl_make_error(GL_TYPE_ERROR, GL_ERROR, location, buf);
    gl_diagnostic_report_error(err);
}

static void __emit_empty_vector_error(gl_location_t location) {
    char buf[128] = "Cannot pop from empty vector";
    gl_error_t *err = gl_make_error(GL_TYPE_ERROR, GL_ERROR, location, buf);
    gl_diagnostic_report_error(err);
}

static const char *__gl_value_get_type_name(gl_value_t *val) {
    switch (val->type) {
    case GL_VAL_INT:
        return "int";
    case GL_VAL_BIGNUM:
        return "bignum";
    case GL_VAL_FLOAT:
        return "float";
    case GL_VAL_TYPEID:
        return "typeid";
    case GL_VAL_SYMBOL:
        return "symbol";
    case GL_VAL_STRING:
        return "string";
    case GL_VAL_CONS:
        return "list";
    case GL_VAL_FUNCTION:
    case GL_VAL_BUILTIN:
    case GL_VAL_SPFORM:
        return "function";
    case GL_VAL_MACRO:
        return "macro";
    case GL_VAL_NIL:
        return "nil";
    case GL_VAL_ARRAY:
        return "array";
    case GL_VAL_VECTOR:
        return "vector";
    case GL_VAL_FILE:
        return "file";
    case GL_VAL_HASHMAP:
        return "hashmap";
    case GL_VAL_ENV:
        assert(0 && "UNREACHABLE");
        return "environment";
    }
    return "unknown";
}

// Renders " (value)" for scalar types that are short and safe to print.
// Collections, functions, macros, environments and bignums are named by type
// only: printing them could be huge, cyclic, or would recurse into arbitrary
// user data.
static void __gl_format_small_value(gl_value_t *val, char *buf, size_t size) {
    buf[0] = '\0';

    switch (val->type) {
    case GL_VAL_INT:
        snprintf(buf, size, " (%lld)", (long long)gl_value_get_int(val));
        break;
    case GL_VAL_FLOAT: {
        char num[64] = "";
        snprintf(num, sizeof(num), "%.15Lg", gl_value_get_float(val));
        snprintf(buf, size, " (%s)", num);
    } break;
    case GL_VAL_STRING:
    case GL_VAL_SYMBOL: {
        const char *text = (const char *)val->val;
        size_t len = strlen(text);
        // Long or multi-line text would bury the message, and control bytes
        // could move the caret or corrupt the terminal.
        if (len > 32) {
            return;
        }
        for (size_t i = 0; i < len; ++i) {
            if ((unsigned char)text[i] < 0x20 || (unsigned char)text[i] == 0x7f) {
                return;
            }
        }
        if (val->type == GL_VAL_STRING) {
            snprintf(buf, size, " (\"%s\")", text);
        } else {
            snprintf(buf, size, " (%s)", text);
        }
    } break;
    default:
        // nil already names itself, and the remaining types are not small.
        break;
    }
}

// Keys are strings or symbols; both payloads are NUL-terminated buffers.
static const char *__gl_hashmap_key(gl_location_t location, gl_value_t *val) {
    if (val->type != GL_VAL_SYMBOL && val->type != GL_VAL_STRING) {
        __emit_type_error(location, "string or symbol", val);
        return NULL;
    }
    return (char *)val->val;
}

GL_BUILTIN(exit) {
    int exit_code = 0;

    EXPECT_RVARGS(0, 1);

    if (ARGC == 1) {
        gl_value_t *val = NTH_VAL(0);
        EXPECT_INT(val);
        exit_code = gl_value_get_int(val);
    }

    exit(exit_code);
}

GL_BUILTIN(car) {
    EXPECT_ARGS(1);

    gl_value_t *list = NTH_VAL(0);

    EXPECT_LIST(list);

    gl_value_cons_t *cons = gl_value_get_cons(list);

    return cons->car;
}

GL_BUILTIN(cdr) {
    EXPECT_ARGS(1);

    gl_value_t *list = NTH_VAL(0);

    EXPECT_LIST(list);

    gl_value_cons_t *cons = gl_value_get_cons(list);

    return cons->cdr;
}

GL_BUILTIN(cons) {
    EXPECT_ARGS(2);

    return gl_value_make_cons_raw(NTH_VAL(0), NTH_VAL(1));
}

// Signed overflow is undefined behavior in C. The checked helpers below return
// 1 instead, which makes the caller promote the operation to a bignum.

// Computes LHS + RHS; returns 1 when the result does not fit in an int64_t.
static int __gl_int_add(int64_t lhs, int64_t rhs, int64_t *out) {
    if ((rhs > 0 && lhs > INT64_MAX - rhs) || (rhs < 0 && lhs < INT64_MIN - rhs)) {
        return 1;
    }
    *out = lhs + rhs;
    return 0;
}

// Computes LHS - RHS; returns 1 when the result does not fit in an int64_t.
static int __gl_int_sub(int64_t lhs, int64_t rhs, int64_t *out) {
    if ((rhs < 0 && lhs > INT64_MAX + rhs) || (rhs > 0 && lhs < INT64_MIN + rhs)) {
        return 1;
    }
    *out = lhs - rhs;
    return 0;
}

// Computes LHS * RHS; returns 1 when the result does not fit in an int64_t.
static int __gl_int_mul(int64_t lhs, int64_t rhs, int64_t *out) {
    if (lhs > 0) {
        if (rhs > 0) {
            if (lhs > INT64_MAX / rhs) {
                return 1;
            }
        } else if (rhs < INT64_MIN / lhs) {
            return 1;
        }
    } else if (rhs > 0) {
        if (lhs < INT64_MIN / rhs) {
            return 1;
        }
    } else if (lhs != 0 && rhs < INT64_MAX / lhs) {
        return 1;
    }
    *out = lhs * rhs;
    return 0;
}

// Converts an integer value into an owned bignum payload.
static gl_bignum_t *__gl_value_as_bignum(gl_value_t *val) {
    if (val->type == GL_VAL_BIGNUM) {
        return gl_bignum_copy(gl_value_get_bignum(val));
    }
    return gl_bignum_from_int(gl_value_get_int(val));
}

// Arithmetic promotes to float as soon as one operand is a float, and to a
// bignum when an integer result no longer fits in 64 bits.
GL_BUILTIN(add) {
    if (ARGC == 0) {
        return gl_value_make_int(0);
    }

    for (size_t i = 0; i < ARGC; ++i) {
        EXPECT_NUMBER(NTH_VAL(i));
    }

    int is_float = 0;
    int64_t isum = 0;
    long double fsum = 0;
    gl_bignum_t *bsum = NULL;
    for (size_t i = 0; i < ARGC; ++i) {
        gl_value_t *current = NTH_VAL(i);
        if (is_float) {
            fsum += gl_value_get_float(current);
        } else if (current->type == GL_VAL_FLOAT) {
            is_float = 1;
            fsum =
                (bsum ? gl_bignum_to_float(bsum) : (long double)isum) + gl_value_get_float(current);
        } else if (bsum == NULL && current->type == GL_VAL_INT &&
                   !__gl_int_add(isum, gl_value_get_int(current), &isum)) {
            continue;
        } else {
            if (bsum == NULL) {
                bsum = gl_bignum_from_int(isum);
            }
            gl_bignum_t *term = __gl_value_as_bignum(current);
            gl_bignum_t *sum = gl_bignum_add(bsum, term);
            gl_bignum_free(bsum);
            gl_bignum_free(term);
            bsum = sum;
        }
    }
    if (is_float) {
        gl_bignum_free(bsum);
        return gl_value_make_float(fsum);
    }
    if (bsum != NULL) {
        return gl_value_make_bignum(bsum);
    }
    return gl_value_make_int(isum);
}

GL_BUILTIN(sub) {
    if (ARGC == 0) {
        return gl_value_make_int(0);
    }

    for (size_t i = 0; i < ARGC; ++i) {
        EXPECT_NUMBER(NTH_VAL(i));
    }

    gl_value_t *first = NTH_VAL(0);

    int is_float = (first->type == GL_VAL_FLOAT);
    int64_t isum = 0;
    long double fsum = 0;
    gl_bignum_t *bsum = NULL;
    if (is_float) {
        fsum = gl_value_get_float(first);
    } else if (first->type == GL_VAL_BIGNUM) {
        bsum = gl_bignum_copy(gl_value_get_bignum(first));
    } else {
        isum = gl_value_get_int(first);
    }

    // Unary operator handling
    if (ARGC == 1) {
        if (is_float) {
            return gl_value_make_float(-fsum);
        }
        if (bsum != NULL) {
            gl_bignum_t *neg = gl_bignum_neg(bsum);
            gl_bignum_free(bsum);
            return gl_value_make_bignum(neg);
        }
        if (isum == INT64_MIN) {
            gl_bignum_t *big = gl_bignum_from_int(isum);
            gl_bignum_t *neg = gl_bignum_neg(big);
            gl_bignum_free(big);
            return gl_value_make_bignum(neg);
        }
        return gl_value_make_int(-isum);
    }
    for (size_t i = 1; i < ARGC; ++i) {
        gl_value_t *current = NTH_VAL(i);
        if (is_float) {
            fsum -= gl_value_get_float(current);
        } else if (current->type == GL_VAL_FLOAT) {
            is_float = 1;
            fsum =
                (bsum ? gl_bignum_to_float(bsum) : (long double)isum) - gl_value_get_float(current);
        } else if (bsum == NULL && current->type == GL_VAL_INT &&
                   !__gl_int_sub(isum, gl_value_get_int(current), &isum)) {
            continue;
        } else {
            if (bsum == NULL) {
                bsum = gl_bignum_from_int(isum);
            }
            gl_bignum_t *term = __gl_value_as_bignum(current);
            gl_bignum_t *diff = gl_bignum_sub(bsum, term);
            gl_bignum_free(bsum);
            gl_bignum_free(term);
            bsum = diff;
        }
    }
    if (is_float) {
        gl_bignum_free(bsum);
        return gl_value_make_float(fsum);
    }
    if (bsum != NULL) {
        return gl_value_make_bignum(bsum);
    }
    return gl_value_make_int(isum);
}

GL_BUILTIN(mul) {
    if (ARGC == 0) {
        return gl_value_make_int(1);
    }

    for (size_t i = 0; i < ARGC; ++i) {
        EXPECT_NUMBER(NTH_VAL(i));
    }

    gl_value_t *first = NTH_VAL(0);

    int is_float = (first->type == GL_VAL_FLOAT);
    int64_t isum = 0;
    long double fsum = 0;
    gl_bignum_t *bsum = NULL;
    if (is_float) {
        fsum = gl_value_get_float(first);
    } else if (first->type == GL_VAL_BIGNUM) {
        bsum = gl_bignum_copy(gl_value_get_bignum(first));
    } else {
        isum = gl_value_get_int(first);
    }

    for (size_t i = 1; i < ARGC; ++i) {
        gl_value_t *current = NTH_VAL(i);
        if (is_float) {
            fsum *= gl_value_get_float(current);
        } else if (current->type == GL_VAL_FLOAT) {
            is_float = 1;
            fsum =
                (bsum ? gl_bignum_to_float(bsum) : (long double)isum) * gl_value_get_float(current);
        } else if (bsum == NULL && current->type == GL_VAL_INT &&
                   !__gl_int_mul(isum, gl_value_get_int(current), &isum)) {
            continue;
        } else {
            if (bsum == NULL) {
                bsum = gl_bignum_from_int(isum);
            }
            gl_bignum_t *term = __gl_value_as_bignum(current);
            gl_bignum_t *prod = gl_bignum_mul(bsum, term);
            gl_bignum_free(bsum);
            gl_bignum_free(term);
            bsum = prod;
        }
    }
    if (is_float) {
        gl_bignum_free(bsum);
        return gl_value_make_float(fsum);
    }
    if (bsum != NULL) {
        return gl_value_make_bignum(bsum);
    }
    return gl_value_make_int(isum);
}

static int __gl_integer_is_zero(gl_value_t *val) {
    if (val->type == GL_VAL_INT) {
        return gl_value_get_int(val) == 0;
    }
    return gl_bignum_compare_int(gl_value_get_bignum(val), 0) == 0;
}

GL_BUILTIN(div) {
    EXPECT_VARGS(1);

    for (size_t i = 0; i < ARGC; ++i) {
        EXPECT_NUMBER(NTH_VAL(i));
    }

    gl_value_t *first = NTH_VAL(0);

    int is_float = (first->type == GL_VAL_FLOAT);
    int64_t isum = 0;
    long double fsum = 0;
    gl_bignum_t *bsum = NULL;
    if (is_float) {
        fsum = gl_value_get_float(first);
    } else if (first->type == GL_VAL_BIGNUM) {
        bsum = gl_bignum_copy(gl_value_get_bignum(first));
    } else {
        isum = gl_value_get_int(first);
    }

    for (size_t i = 1; i < ARGC; ++i) {
        gl_value_t *current = NTH_VAL(i);

        if (current->type != GL_VAL_FLOAT && __gl_integer_is_zero(current)) {
            gl_diagnostic_report_error(
                gl_make_error(GL_DIVISION_BY_ZERO, GL_ERROR, called_at, "Cannot divide by 0"));
            gl_bignum_free(bsum);
            return NULL;
        }

        if (!is_float && current->type == GL_VAL_FLOAT) {
            is_float = 1;
            fsum = bsum ? gl_bignum_to_float(bsum) : (long double)isum;
        }

        if (is_float) {
            fsum /= gl_value_get_float(current);
            continue;
        }

        if (bsum == NULL && current->type == GL_VAL_INT) {
            int64_t divisor = gl_value_get_int(current);
            if (isum != INT64_MIN || divisor != -1) {
                isum /= divisor;
                continue;
            }
            bsum = gl_bignum_from_int(isum);
        }

        if (bsum == NULL) {
            bsum = gl_bignum_from_int(isum);
        }
        gl_bignum_t *term = __gl_value_as_bignum(current);
        gl_bignum_t *rem = NULL;
        gl_bignum_t *quot = gl_bignum_div(bsum, term, &rem);
        gl_bignum_free(bsum);
        gl_bignum_free(term);
        gl_bignum_free(rem);
        bsum = quot;
    }
    if (is_float) {
        gl_bignum_free(bsum);
        return gl_value_make_float(fsum);
    }
    if (bsum != NULL) {
        return gl_value_make_bignum(bsum);
    }
    return gl_value_make_int(isum);
}

GL_BUILTIN(mod) {
    EXPECT_ARGS(2);

    gl_value_t *lhs = NTH_VAL(0);
    gl_value_t *rhs = NTH_VAL(1);

    EXPECT_INTEGER(lhs);
    EXPECT_INTEGER(rhs);

    if (__gl_integer_is_zero(rhs)) {
        gl_diagnostic_report_error(
            gl_make_error(GL_DIVISION_BY_ZERO, GL_ERROR, called_at, "Cannot take modulus by 0"));
        return NULL;
    }

    if (lhs->type == GL_VAL_INT && rhs->type == GL_VAL_INT) {
        int64_t lhs_num = gl_value_get_int(lhs);
        int64_t rhs_num = gl_value_get_int(rhs);

        // INT64_MIN % -1 is undefined in C because the intermediate quotient
        // overflows, but the remainder itself is defined: it is zero.
        if (lhs_num == INT64_MIN && rhs_num == -1) {
            return gl_value_make_int(0);
        }

        return gl_value_make_int(lhs_num % rhs_num);
    }

    gl_bignum_t *lhs_big = __gl_value_as_bignum(lhs);
    gl_bignum_t *rhs_big = __gl_value_as_bignum(rhs);
    gl_bignum_t *rem = NULL;
    gl_bignum_t *quot = gl_bignum_div(lhs_big, rhs_big, &rem);
    gl_bignum_free(quot);
    gl_bignum_free(lhs_big);
    gl_bignum_free(rhs_big);
    return gl_value_make_bignum(rem);
}

// The value comparison defines a total order so that sort is deterministic,
// but IEEE arithmetic leaves NaN unordered: NaN is never equal to anything and
// every ordered comparison with it is false.
static int __gl_operand_is_nan(gl_value_t *val) {
    return val->type == GL_VAL_FLOAT && isnan(gl_value_get_float(val));
}

GL_BUILTIN(eq) {
    if (ARGC == 1) {
        return gl_value_make_bool(1);
    }

    EXPECT_VARGS(1);

    gl_value_t *first = NTH_VAL(0);
    for (size_t i = 1; i < ARGC; ++i) {
        gl_value_t *second = NTH_VAL(i);

        if (__gl_operand_is_nan(first) || __gl_operand_is_nan(second)) {
            return gl_value_make_bool(0);
        }
        if (gl_value_compare(first, second) != 0) {
            return gl_value_make_bool(0);
        }
    }
    return gl_value_make_bool(1);
}

GL_BUILTIN(gt) {
    if (ARGC == 1) {
        return gl_value_make_bool(1);
    }

    EXPECT_VARGS(1);

    gl_value_t *first = NTH_VAL(0);
    for (size_t i = 1; i < ARGC; ++i) {
        gl_value_t *second = NTH_VAL(i);

        if (__gl_operand_is_nan(first) || __gl_operand_is_nan(second)) {
            return gl_value_make_bool(0);
        }
        if (gl_value_compare(first, second) <= 0) {
            return gl_value_make_bool(0);
        }
        first = second;
    }
    return gl_value_make_bool(1);
}

GL_BUILTIN(lt) {
    if (ARGC == 1) {
        return gl_value_make_bool(1);
    }

    EXPECT_VARGS(1);

    gl_value_t *first = NTH_VAL(0);
    for (size_t i = 1; i < ARGC; ++i) {
        gl_value_t *second = NTH_VAL(i);

        if (__gl_operand_is_nan(first) || __gl_operand_is_nan(second)) {
            return gl_value_make_bool(0);
        }
        if (gl_value_compare(first, second) >= 0) {
            return gl_value_make_bool(0);
        }
        first = second;
    }
    return gl_value_make_bool(1);
}

GL_BUILTIN(ge) {
    if (ARGC == 1) {
        return gl_value_make_bool(1);
    }

    EXPECT_VARGS(1);

    gl_value_t *first = NTH_VAL(0);
    for (size_t i = 1; i < ARGC; ++i) {
        gl_value_t *second = NTH_VAL(i);

        if (__gl_operand_is_nan(first) || __gl_operand_is_nan(second)) {
            return gl_value_make_bool(0);
        }
        if (gl_value_compare(first, second) < 0) {
            return gl_value_make_bool(0);
        }
        first = second;
    }
    return gl_value_make_bool(1);
}

GL_BUILTIN(le) {
    if (ARGC == 1) {
        return gl_value_make_bool(1);
    }

    EXPECT_VARGS(1);

    gl_value_t *first = NTH_VAL(0);
    for (size_t i = 1; i < ARGC; ++i) {
        gl_value_t *second = NTH_VAL(i);

        if (__gl_operand_is_nan(first) || __gl_operand_is_nan(second)) {
            return gl_value_make_bool(0);
        }
        if (gl_value_compare(first, second) > 0) {
            return gl_value_make_bool(0);
        }
        first = second;
    }
    return gl_value_make_bool(1);
}

GL_BUILTIN(typeof) {
    EXPECT_ARGS(1);

    return gl_value_make_typeid(NTH_VAL(0)->type);
}

// Builtins and special forms report as functions from typeof, so a predicate
// compares the type a value presents to the language, not its storage tag.
static gl_value_type_t __gl_value_effective_type(gl_value_t *val) {
    if (val->type == GL_VAL_BUILTIN || val->type == GL_VAL_SPFORM) {
        return GL_VAL_FUNCTION;
    }
    return val->type;
}

static gl_value_t *__gl_predicate_result(int matched) { return gl_value_make_bool(matched); }

GL_BUILTIN(typeid_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_TYPEID);
}

GL_BUILTIN(instanceof) {
    EXPECT_ARGS(2);

    gl_value_t *type = NTH_VAL(0);
    if (type->type != GL_VAL_TYPEID) {
        gl_diagnostic_report_error(
            gl_make_error(GL_ASSERTION_FAIL, GL_FATAL, called_at, "TYPE must be typeid"));
        return NULL;
    }

    return __gl_predicate_result(__gl_value_effective_type(NTH_VAL(1)) ==
                                 gl_value_get_typeid(type));
}

GL_BUILTIN(int_p) {
    EXPECT_ARGS(1);

    gl_value_type_t type = NTH_VAL(0)->type;
    return __gl_predicate_result(type == GL_VAL_INT || type == GL_VAL_BIGNUM);
}

GL_BUILTIN(bignum_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_BIGNUM);
}

GL_BUILTIN(float_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_FLOAT);
}

GL_BUILTIN(number_p) {
    EXPECT_ARGS(1);

    gl_value_type_t type = NTH_VAL(0)->type;
    return __gl_predicate_result(type == GL_VAL_INT || type == GL_VAL_BIGNUM ||
                                 type == GL_VAL_FLOAT);
}

GL_BUILTIN(string_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_STRING);
}

GL_BUILTIN(symbol_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_SYMBOL);
}

GL_BUILTIN(nil_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_NIL);
}

GL_BUILTIN(function_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(__gl_value_effective_type(NTH_VAL(0)) == GL_VAL_FUNCTION);
}

GL_BUILTIN(macro_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_MACRO);
}

GL_BUILTIN(list_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_CONS);
}

GL_BUILTIN(array_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_ARRAY);
}

GL_BUILTIN(vector_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_VECTOR);
}

GL_BUILTIN(hash_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_HASHMAP);
}

GL_BUILTIN(collection_p) {
    EXPECT_ARGS(1);

    gl_value_type_t type = NTH_VAL(0)->type;
    return __gl_predicate_result(type == GL_VAL_CONS || type == GL_VAL_ARRAY ||
                                 type == GL_VAL_VECTOR);
}

GL_BUILTIN(file_p) {
    EXPECT_ARGS(1);

    return __gl_predicate_result(NTH_VAL(0)->type == GL_VAL_FILE);
}

GL_BUILTIN(type_eq) {
    EXPECT_ARGS(2);

    return __gl_predicate_result(__gl_value_effective_type(NTH_VAL(0)) ==
                                 __gl_value_effective_type(NTH_VAL(1)));
}

// Collections are mutable by reference, so assigning one to another name makes
// both names point at the same cells; a copy is the way to get an independent one.
GL_BUILTIN(copy) {
    EXPECT_ARGS(1);

    return gl_value_copy(NTH_VAL(0));
}

GL_BUILTIN(int_con) {
    EXPECT_ARGS(1);
    gl_value_t *val = NTH_VAL(0);

    EXPECT_NUMBER(val);

    if (val->type == GL_VAL_INT) {
        return val;
    }
    if (val->type == GL_VAL_BIGNUM) {
        int64_t out = 0;
        if (!gl_bignum_fits_int64(gl_value_get_bignum(val), &out)) {
            gl_diagnostic_report_error(gl_make_error(GL_OVERFLOW_ERROR, GL_ERROR, called_at,
                                                     "Cannot represent bignum as an integer"));
            return NULL;
        }
        return gl_value_make_int(out);
    }

    long double num = gl_value_get_float(val);

    // Casting a float outside the int64_t range, or NaN, is undefined in C.
    if (num != num || num >= 9223372036854775808.0L || num < -9223372036854775808.0L) {
        gl_diagnostic_report_error(gl_make_error(GL_OVERFLOW_ERROR, GL_ERROR, called_at,
                                                 "Cannot represent float as an integer"));
        return NULL;
    }

    return gl_value_make_int((int64_t)num);
}

GL_BUILTIN(float_con) {
    EXPECT_ARGS(1);
    gl_value_t *val = NTH_VAL(0);

    EXPECT_NUMBER(val);

    if (val->type == GL_VAL_FLOAT) {
        return val;
    }
    return gl_value_make_float(gl_value_get_float(val));
}

GL_BUILTIN(list_con) {
    if (ARGC == 0) {
        return gl_value_make_nil();
    }

    gl_value_cons_t *list = malloc(sizeof(gl_value_cons_t));

    gl_value_cons_t *current = list;
    for (size_t i = 0; i < ARGC; ++i) {
        current->car = NTH_VAL(i);
        if (i == ARGC - 1) {
            current->cdr = gl_value_make_nil();
        } else {
            current->cdr = malloc(sizeof(gl_value_t));
            current->cdr->type = GL_VAL_CONS;
            current->cdr->val = malloc(sizeof(gl_value_cons_t));
            gl_register_value(current->cdr);
            current = (gl_value_cons_t *)current->cdr->val;
        }
    }
    gl_value_t *res = malloc(sizeof(gl_value_t));
    res->type = GL_VAL_CONS;
    res->val = list;
    gl_register_value(res);
    return res;
}

GL_BUILTIN(array_con) {
    gl_value_array_t *arr = malloc(sizeof(gl_value_array_t));
    gl_value_array_init(arr, ARGC, NULL);
    for (size_t i = 0; i < ARGC; ++i) {
        arr->data[i] = NTH_VAL(i);
    }
    return gl_value_make_array_from(arr);
}

GL_BUILTIN(vector_con) {
    gl_value_vector_t *vec = malloc(sizeof(gl_value_vector_t));
    gl_value_vector_init(vec, NULL);
    for (size_t i = 0; i < ARGC; ++i) {
        gl_value_vector_push_back(vec, NTH_VAL(i));
    }
    return gl_value_make_vector_from(vec);
}

GL_BUILTIN(len) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    if (val->type == GL_VAL_ARRAY) {
        gl_value_array_t *arr = val->val;
        return gl_value_make_int((int64_t)arr->size);
    } else if (val->type == GL_VAL_VECTOR) {
        gl_value_vector_t *vec = val->val;
        return gl_value_make_int((int64_t)vec->size);
    } else if (val->type == GL_VAL_HASHMAP) {
        gl_value_hashmap_t *map = val->val;
        return gl_value_make_int((int64_t)map->size);
    } else if (val->type == GL_VAL_STRING) {
        return gl_value_make_int((int64_t)gl_value_string_length((char *)val->val));
    } else if (val->type == GL_VAL_CONS) {
        int64_t count = 0;
        gl_value_t *cur = val;
        while (cur && cur->type == GL_VAL_CONS) {
            count++;
            gl_value_cons_t *cons = gl_value_get_cons(cur);
            cur = cons->cdr;
        }
        return gl_value_make_int(count);
    } else if (val->type == GL_VAL_NIL) {
        return gl_value_make_int(0);
    } else {
        __emit_type_error(NTH_LOC(0), "sequence", val);
        return NULL;
    }
}

// get accepts both (coll index) and (index coll).
GL_BUILTIN(get) {
    EXPECT_ARGS(2);

    gl_function_arg_t *arg_coll = NTH_ARG(0);
    gl_function_arg_t *arg_idx = NTH_ARG(1);
    if (arg_coll->val->type == GL_VAL_INT &&
        (arg_idx->val->type == GL_VAL_ARRAY || arg_idx->val->type == GL_VAL_VECTOR ||
         arg_idx->val->type == GL_VAL_STRING || arg_idx->val->type == GL_VAL_CONS)) {
        arg_coll = NTH_ARG(1);
        arg_idx = NTH_ARG(0);
    }

    EXPECT_INT(arg_idx->val);

    int64_t idx = gl_value_get_int(arg_idx->val);
    gl_value_t *coll = arg_coll->val;

    if (idx < 0) {
        __emit_index_error(arg_idx->location, idx, 0);
        return NULL;
    }

    if (coll->type == GL_VAL_ARRAY) {
        gl_value_array_t *arr = coll->val;
        if ((size_t)idx >= arr->size) {
            __emit_index_error(arg_idx->location, idx, arr->size);
            return NULL;
        }
        return arr->data[idx];
    } else if (coll->type == GL_VAL_VECTOR) {
        gl_value_vector_t *vec = coll->val;
        if ((size_t)idx >= vec->size) {
            __emit_index_error(arg_idx->location, idx, vec->size);
            return NULL;
        }
        return *gl_value_vector_at(vec, (size_t)idx);
    } else if (coll->type == GL_VAL_STRING) {
        char *str = coll->val;
        size_t slen = gl_value_string_length(str);
        if ((size_t)idx >= slen) {
            __emit_index_error(arg_idx->location, idx, slen);
            return NULL;
        }
        char ch_buf[2] = {str[idx], '\0'};
        return gl_value_make_string(ch_buf);
    } else if (coll->type == GL_VAL_CONS) {
        gl_value_t *cur = coll;
        for (int64_t i = 0; i < idx; ++i) {
            if (cur == NULL || cur->type != GL_VAL_CONS) {
                __emit_index_error(arg_idx->location, idx, (size_t)i);
                return NULL;
            }
            cur = gl_value_get_cons(cur)->cdr;
        }
        if (cur == NULL || cur->type != GL_VAL_CONS) {
            __emit_index_error(arg_idx->location, idx, (size_t)idx);
            return NULL;
        }
        return gl_value_get_cons(cur)->car;
    } else {
        __emit_type_error(arg_coll->location, "sequence", coll);
        return NULL;
    }
}

GL_BUILTIN(set_at) {
    EXPECT_ARGS(3);

    gl_value_t *coll = NTH_VAL(0);
    gl_value_t *idx_val = NTH_VAL(1);
    EXPECT_INT(idx_val);
    int64_t idx = gl_value_get_int(idx_val);
    gl_value_t *new_val = NTH_VAL(2);

    if (idx < 0) {
        __emit_index_error(NTH_LOC(1), idx, 0);
        return NULL;
    }

    if (coll->type == GL_VAL_ARRAY) {
        gl_value_array_t *arr = coll->val;
        if ((size_t)idx >= arr->size) {
            __emit_index_error(NTH_LOC(1), idx, arr->size);
            return NULL;
        }
        arr->data[idx] = new_val;
        return new_val;
    } else if (coll->type == GL_VAL_VECTOR) {
        gl_value_vector_t *vec = coll->val;
        if ((size_t)idx >= vec->size) {
            __emit_index_error(NTH_LOC(1), idx, vec->size);
            return NULL;
        }
        *gl_value_vector_at(vec, (size_t)idx) = new_val;
        return new_val;
    } else {
        __emit_type_error(NTH_LOC(0), "array or vector", coll);
        return NULL;
    }
}

GL_BUILTIN(vector_push) {
    EXPECT_VARGS(2);

    gl_value_t *vec_val = NTH_VAL(0);
    EXPECT_VECTOR(vec_val);

    gl_value_vector_t *vec = vec_val->val;
    for (size_t i = 1; i < ARGC; ++i) {
        gl_value_vector_push_back(vec, NTH_VAL(i));
    }
    return vec_val;
}

GL_BUILTIN(vector_pop) {
    EXPECT_ARGS(1);

    gl_value_t *vec_val = NTH_VAL(0);
    EXPECT_VECTOR(vec_val);

    gl_value_vector_t *vec = vec_val->val;
    if (vec->size == 0) {
        __emit_empty_vector_error(NTH_LOC(0));
        return NULL;
    }

    return gl_value_vector_pop_back(vec);
}

// Stable merge sort over a temporary array. Elements are ordered by the
// optional predicate when one is given, otherwise by gl_value_compare, which is
// the same order the language's = and < use.
typedef struct {
    gl_value_t *predicate; /* NULL for the default order */
    gl_location_t location;
    int failed; /* set when the predicate reported an error */
} gl_sort_ctx_t;

static int __gl_sort_less(gl_sort_ctx_t *ctx, gl_value_t *a, gl_value_t *b) {
    if (ctx->failed) {
        return 0;
    }
    if (ctx->predicate == NULL) {
        return gl_value_compare(a, b) < 0;
    }

    gl_function_args_t args;
    gl_function_args_init(&args, 2, gl_function_arg_free);
    args.data[0] = malloc(sizeof(gl_function_arg_t));
    args.data[0]->val = a;
    args.data[0]->location = ctx->location;
    args.data[1] = malloc(sizeof(gl_function_arg_t));
    args.data[1]->val = b;
    args.data[1]->location = ctx->location;

    gl_value_t *res = gl_call_function(ctx->location, ctx->predicate, &args);
    gl_function_args_destroy(&args);

    if (res == NULL) {
        ctx->failed = 1;
        return 0;
    }
    return gl_value_get_bool(res);
}

static void __gl_sort_merge(gl_sort_ctx_t *ctx, gl_value_t **data, gl_value_t **tmp, size_t left,
                            size_t mid, size_t right) {
    size_t i = left;
    size_t j = mid;
    size_t k = left;

    while (i < mid && j < right) {
        // The right half wins only when strictly smaller, which keeps equal
        // elements in their original order.
        if (__gl_sort_less(ctx, data[j], data[i])) {
            tmp[k++] = data[j++];
        } else {
            tmp[k++] = data[i++];
        }
        if (ctx->failed) {
            return;
        }
    }
    while (i < mid) {
        tmp[k++] = data[i++];
    }
    while (j < right) {
        tmp[k++] = data[j++];
    }
    for (size_t n = left; n < right; ++n) {
        data[n] = tmp[n];
    }
}

static void __gl_sort_range(gl_sort_ctx_t *ctx, gl_value_t **data, gl_value_t **tmp, size_t left,
                            size_t right) {
    if (right - left < 2) {
        return;
    }

    size_t mid = left + (right - left) / 2;
    __gl_sort_range(ctx, data, tmp, left, mid);
    __gl_sort_range(ctx, data, tmp, mid, right);
    __gl_sort_merge(ctx, data, tmp, left, mid, right);
}

// Sorting in C rather than in Lisp: the interpreter deep-copies every argument
// on a call, so a Lisp sort spends most of its time duplicating sublists.
GL_BUILTIN(sort) {
    EXPECT_RVARGS(1, 2);

    gl_value_t *coll = NTH_VAL(0);
    gl_value_t *predicate = NULL;
    if (ARGC == 2) {
        predicate = NTH_VAL(1);
        EXPECT_CALLABLE(predicate);
    }
    if (coll->type == GL_VAL_NIL) {
        return gl_value_make_nil();
    }

    size_t size = 0;
    if (coll->type == GL_VAL_CONS) {
        gl_value_t *cur = coll;
        while (cur->type == GL_VAL_CONS) {
            ++size;
            cur = gl_value_get_cons(cur)->cdr;
        }
        if (cur->type != GL_VAL_NIL) {
            // Sorting an improper list would silently drop its tail.
            __emit_type_error(NTH_LOC(0), "proper list", cur);
            return NULL;
        }
    } else if (coll->type == GL_VAL_ARRAY) {
        size = gl_value_get_array(coll)->size;
    } else if (coll->type == GL_VAL_VECTOR) {
        size = gl_value_get_vector(coll)->size;
    } else {
        __emit_type_error(NTH_LOC(0), "list, array, or vector", coll);
        return NULL;
    }

    gl_value_t **data = size > 0 ? malloc(sizeof(gl_value_t *) * size) : NULL;
    gl_value_t **tmp = size > 0 ? malloc(sizeof(gl_value_t *) * size) : NULL;

    if (coll->type == GL_VAL_CONS) {
        gl_value_t *cur = coll;
        for (size_t i = 0; i < size; ++i) {
            data[i] = gl_value_get_cons(cur)->car;
            cur = gl_value_get_cons(cur)->cdr;
        }
    } else if (coll->type == GL_VAL_ARRAY) {
        gl_value_array_t *arr = gl_value_get_array(coll);
        for (size_t i = 0; i < size; ++i) {
            data[i] = arr->data[i];
        }
    } else {
        gl_value_vector_t *vec = gl_value_get_vector(coll);
        for (size_t i = 0; i < size; ++i) {
            data[i] = *gl_value_vector_at(vec, i);
        }
    }

    // The predicate is arbitrary Lisp code: it can allocate or even mutate the
    // collection being sorted, so the elements are held as temporary roots while
    // the sort runs instead of relying on the argument array alone.
    size_t root_mark = gl_gc_root_mark();
    for (size_t i = 0; i < size; ++i) {
        gl_gc_push_root(data[i]);
    }

    gl_sort_ctx_t ctx = {
        .predicate = predicate,
        .location = NTH_LOC(ARGC == 2 ? 1 : 0),
        .failed = 0,
    };
    __gl_sort_range(&ctx, data, tmp, 0, size);
    gl_gc_roots_release(root_mark);
    free(tmp);

    if (ctx.failed) {
        free(data);
        return NULL;
    }

    gl_value_t *res = NULL;
    if (coll->type == GL_VAL_CONS) {
        size_t root_mark = gl_gc_root_mark();
        res = gl_value_make_nil();
        for (size_t i = size; i > 0; --i) {
            res = gl_value_make_cons_raw(data[i - 1], res);
            gl_gc_push_root(res);
        }
        gl_gc_roots_release(root_mark);
    } else if (coll->type == GL_VAL_ARRAY) {
        gl_value_array_t *arr = malloc(sizeof(gl_value_array_t));
        gl_value_array_init(arr, size, NULL);
        for (size_t i = 0; i < size; ++i) {
            arr->data[i] = data[i];
        }
        res = gl_value_make_array_from(arr);
    } else {
        gl_value_vector_t *vec = malloc(sizeof(gl_value_vector_t));
        gl_value_vector_init(vec, NULL);
        for (size_t i = 0; i < size; ++i) {
            gl_value_vector_push_back(vec, data[i]);
        }
        res = gl_value_make_vector_from(vec);
    }

    free(data);
    return res;
}

GL_BUILTIN(hash) {
    EXPECT_ARGS(0);

    return gl_value_make_hashmap();
}

GL_BUILTIN(hash_set) {
    EXPECT_ARGS(3);

    gl_value_t *map_val = NTH_VAL(0);
    EXPECT_HASHMAP(map_val);
    const char *key = __gl_hashmap_key(NTH_LOC(1), NTH_VAL(1));
    if (key == NULL) {
        return NULL;
    }

    gl_value_hashmap_insert(map_val->val, key, NTH_VAL(2));
    return map_val;
}

// The optional third argument is returned when the key is missing.
GL_BUILTIN(hash_get) {
    EXPECT_RVARGS(2, 3);

    gl_value_t *map_val = NTH_VAL(0);
    EXPECT_HASHMAP(map_val);
    const char *key = __gl_hashmap_key(NTH_LOC(1), NTH_VAL(1));
    if (key == NULL) {
        return NULL;
    }

    gl_value_t **entry = gl_value_hashmap_get(map_val->val, key);
    if (entry != NULL) {
        return *entry;
    }
    return ARGC == 3 ? NTH_VAL(2) : gl_value_make_nil();
}

GL_BUILTIN(hash_has_p) {
    EXPECT_ARGS(2);

    gl_value_t *map_val = NTH_VAL(0);
    EXPECT_HASHMAP(map_val);
    const char *key = __gl_hashmap_key(NTH_LOC(1), NTH_VAL(1));
    if (key == NULL) {
        return NULL;
    }

    return gl_value_make_bool(gl_value_hashmap_get(map_val->val, key) != NULL);
}

GL_BUILTIN(hash_delete) {
    EXPECT_ARGS(2);

    gl_value_t *map_val = NTH_VAL(0);
    EXPECT_HASHMAP(map_val);
    const char *key = __gl_hashmap_key(NTH_LOC(1), NTH_VAL(1));
    if (key == NULL) {
        return NULL;
    }

    return gl_value_make_bool(gl_value_hashmap_remove(map_val->val, key));
}

// Keys come out in bucket order, so the order is not the insertion order.
GL_BUILTIN(hash_keys) {
    EXPECT_ARGS(1);

    gl_value_t *map_val = NTH_VAL(0);
    EXPECT_HASHMAP(map_val);
    gl_value_hashmap_t *map = map_val->val;

    gl_value_t *res = gl_value_make_nil();
    for (size_t i = 0; i < map->buckets_count; ++i) {
        gl_value_hashmapBucket_t *bucket = &map->buckets[i];
        for (size_t j = 0; j < bucket->size; ++j) {
            gl_value_hashmapEntry_t *entry = gl_value_hashmapBucket_at(bucket, j);
            res = gl_value_make_cons_raw(gl_value_make_string(entry->key), res);
        }
    }
    return res;
}

// Concatenates every argument into a new string.
GL_BUILTIN(string_append) {
    EXPECT_VARGS(0);

    size_t total = 0;
    for (size_t i = 0; i < ARGC; ++i) {
        EXPECT_STRING(NTH_VAL(i));
        size_t len = gl_value_string_length(gl_value_get_string(NTH_VAL(i)));
        if (len > SIZE_MAX - total) {
            gl_diagnostic_report_error(
                gl_make_error(GL_OVERFLOW_ERROR, GL_ERROR, called_at, "String result is too long"));
            return NULL;
        }
        total += len;
    }
    if (total == SIZE_MAX) {
        gl_diagnostic_report_error(
            gl_make_error(GL_OVERFLOW_ERROR, GL_ERROR, called_at, "String result is too long"));
        return NULL;
    }

    // Measure first, then copy once per argument; a strcat loop rescans the
    // prefix on every step.
    char *buf = gl_string_alloc(total);
    size_t offset = 0;
    for (size_t i = 0; i < ARGC; ++i) {
        size_t len = gl_value_string_length(gl_value_get_string(NTH_VAL(i)));
        memcpy(buf + offset, gl_value_get_string(NTH_VAL(i)), len);
        offset += len;
    }
    buf[offset] = '\0';

    return gl_value_make_string_take(buf);
}

// Returns the bytes in [start, end); end defaults to the string length.
GL_BUILTIN(substring) {
    EXPECT_RVARGS(2, 3);

    gl_value_t *str_val = NTH_VAL(0);
    EXPECT_STRING(str_val);

    const char *str = gl_value_get_string(str_val);
    int64_t len = (int64_t)gl_value_string_length(str);

    EXPECT_INT(NTH_VAL(1));
    int64_t start = gl_value_get_int(NTH_VAL(1));
    int64_t end = len;

    if (ARGC == 3) {
        EXPECT_INT(NTH_VAL(2));
        end = gl_value_get_int(NTH_VAL(2));
    }

    if (start < 0 || start > len) {
        __emit_index_error(NTH_LOC(1), start, (size_t)len);
        return NULL;
    }
    if (end < start || end > len) {
        __emit_index_error(NTH_LOC(2), end, (size_t)len);
        return NULL;
    }

    size_t size = (size_t)(end - start);
    char *buf = gl_string_alloc(size);
    memcpy(buf, str + start, size);
    buf[size] = '\0';

    return gl_value_make_string_take(buf);
}

// Returns the first index of NEEDLE in HAYSTACK at or after START, or nil.
GL_BUILTIN(string_search) {
    EXPECT_RVARGS(2, 3);

    gl_value_t *haystack_val = NTH_VAL(0);
    gl_value_t *needle_val = NTH_VAL(1);
    EXPECT_STRING(haystack_val);
    EXPECT_STRING(needle_val);

    const char *haystack = gl_value_get_string(haystack_val);
    const char *needle = gl_value_get_string(needle_val);
    size_t haystack_len = gl_value_string_length(haystack);
    size_t needle_len = gl_value_string_length(needle);

    size_t start = 0;
    if (ARGC == 3) {
        EXPECT_INT(NTH_VAL(2));
        int64_t requested = gl_value_get_int(NTH_VAL(2));
        if (requested < 0 || (uint64_t)requested > haystack_len) {
            __emit_index_error(NTH_LOC(2), requested, haystack_len);
            return NULL;
        }
        start = (size_t)requested;
    }

    if (needle_len == 0) {
        return gl_value_make_int((int64_t)start);
    }
    if (needle_len > haystack_len - start) {
        return gl_value_make_nil();
    }

    // memchr skips to the next candidate and memcmp checks it, so the search
    // never copies a slice of the haystack for every position.
    const char *candidate = haystack + start;
    const char *last = haystack + haystack_len - needle_len;
    while (candidate <= last) {
        const char *found = memchr(candidate, needle[0], (size_t)(last - candidate) + 1);
        if (found == NULL) {
            break;
        }
        if (memcmp(found, needle, needle_len) == 0) {
            return gl_value_make_int((int64_t)(found - haystack));
        }
        candidate = found + 1;
    }

    return gl_value_make_nil();
}

GL_BUILTIN(string_upcase) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_STRING(val);

    const char *str = gl_value_get_string(val);
    size_t len = gl_value_string_length(str);
    char *buf = gl_string_alloc(len);
    memcpy(buf, str, len + 1);
    for (char *p = buf; *p != '\0'; ++p) {
        *p = (char)toupper((unsigned char)*p);
    }

    return gl_value_make_string_take(buf);
}

GL_BUILTIN(string_downcase) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_STRING(val);

    const char *str = gl_value_get_string(val);
    size_t len = gl_value_string_length(str);
    char *buf = gl_string_alloc(len);
    memcpy(buf, str, len + 1);
    for (char *p = buf; *p != '\0'; ++p) {
        *p = (char)tolower((unsigned char)*p);
    }

    return gl_value_make_string_take(buf);
}

// Follows the reader's number syntax: an optional '-', digits, and an optional
// fractional part. Anything else, including a value out of range, reads as nil.
GL_BUILTIN(string_to_number) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_STRING(val);

    const char *str = gl_value_get_string(val);
    const char *cur = str;

    if (*cur == '-') {
        ++cur;
    }
    if (!isdigit((unsigned char)*cur)) {
        return gl_value_make_nil();
    }
    while (isdigit((unsigned char)*cur)) {
        ++cur;
    }

    int is_float = 0;
    if (*cur == '.') {
        is_float = 1;
        ++cur;
        if (!isdigit((unsigned char)*cur)) {
            return gl_value_make_nil();
        }
        while (isdigit((unsigned char)*cur)) {
            ++cur;
        }
    }
    if (*cur != '\0') {
        return gl_value_make_nil();
    }

    errno = 0;
    if (is_float) {
        long double num = strtold(str, NULL);
        // ERANGE also flags underflow, which still yields a usable subnormal.
        return (errno == ERANGE && isinf(num)) ? gl_value_make_nil() : gl_value_make_float(num);
    }

    long long num = strtoll(str, NULL, 10);
    if (errno == ERANGE) {
        return gl_value_make_bignum(gl_bignum_from_string(str));
    }
    return gl_value_make_int((int64_t)num);
}

// The final argument is a collection whose elements are appended to the call.
GL_BUILTIN(macroexpand_1) {
    EXPECT_ARGS(1);

    int did_expand = 0;
    gl_value_t *res = gl_macro_expand_value(NTH_VAL(0), called_at, &did_expand);
    if (res == NULL) {
        return NULL;
    }
    return res;
}

GL_BUILTIN(macroexpand) {
    EXPECT_ARGS(1);

    size_t root_mark = gl_gc_root_mark();
    gl_value_t *current = NTH_VAL(0);
    gl_gc_push_root(current);

    for (size_t i = 0; i < 1000; ++i) {
        int did_expand = 0;
        gl_value_t *next = gl_macro_expand_value(current, called_at, &did_expand);
        if (next == NULL) {
            gl_gc_roots_release(root_mark);
            return NULL;
        }
        if (!did_expand) {
            gl_gc_roots_release(root_mark);
            return current;
        }

        gl_gc_push_root(next);
        current = next;
    }

    gl_diagnostic_report_error(gl_make_error(GL_RECURSION_ERROR, GL_ERROR, called_at,
                                             "Maximum macro expansion iterations exceeded"));
    gl_gc_roots_release(root_mark);
    return NULL;
}

GL_BUILTIN(apply) {
    EXPECT_VARGS(2);
    gl_value_t *fn = NTH_VAL(0);
    EXPECT_CALLABLE(fn);

    gl_value_t *last_arg = NTH_VAL(ARGC - 1);
    if (last_arg->type != GL_VAL_CONS && last_arg->type != GL_VAL_NIL &&
        last_arg->type != GL_VAL_ARRAY && last_arg->type != GL_VAL_VECTOR) {
        __emit_type_error(NTH_LOC(ARGC - 1), "list, array, or vector", last_arg);
        return NULL;
    }

    size_t prefix_count = ARGC - 2;
    size_t rest_count = 0;
    if (last_arg->type == GL_VAL_ARRAY) {
        rest_count = gl_value_get_array(last_arg)->size;
    } else if (last_arg->type == GL_VAL_VECTOR) {
        rest_count = gl_value_get_vector(last_arg)->size;
    } else if (last_arg->type == GL_VAL_CONS) {
        gl_value_t *cur = last_arg;
        while (cur && cur->type == GL_VAL_CONS) {
            rest_count++;
            cur = gl_value_get_cons(cur)->cdr;
        }
        if (cur != NULL && cur->type != GL_VAL_NIL) {
            // Applying to an improper list would silently drop its tail.
            __emit_type_error(NTH_LOC(ARGC - 1), "proper list", cur);
            return NULL;
        }
    }

    size_t total_args = prefix_count + rest_count;
    gl_function_args_t apply_args;
    gl_function_args_init(&apply_args, total_args, gl_function_arg_free);

    for (size_t i = 0; i < prefix_count; ++i) {
        apply_args.data[i] = malloc(sizeof(gl_function_arg_t));
        apply_args.data[i]->location = NTH_LOC(i + 1);
        apply_args.data[i]->val = NTH_VAL(i + 1);
    }

    if (last_arg->type == GL_VAL_ARRAY) {
        gl_value_array_t *arr = gl_value_get_array(last_arg);
        for (size_t i = 0; i < rest_count; ++i) {
            apply_args.data[prefix_count + i] = malloc(sizeof(gl_function_arg_t));
            apply_args.data[prefix_count + i]->location = called_at;
            apply_args.data[prefix_count + i]->val = arr->data[i];
        }
    } else if (last_arg->type == GL_VAL_VECTOR) {
        gl_value_vector_t *vec = gl_value_get_vector(last_arg);
        for (size_t i = 0; i < rest_count; ++i) {
            apply_args.data[prefix_count + i] = malloc(sizeof(gl_function_arg_t));
            apply_args.data[prefix_count + i]->location = called_at;
            apply_args.data[prefix_count + i]->val = *gl_value_vector_at(vec, i);
        }
    } else if (last_arg->type == GL_VAL_CONS) {
        gl_value_t *cur = last_arg;
        for (size_t i = 0; i < rest_count; ++i) {
            apply_args.data[prefix_count + i] = malloc(sizeof(gl_function_arg_t));
            apply_args.data[prefix_count + i]->location = called_at;
            apply_args.data[prefix_count + i]->val = gl_value_get_cons(cur)->car;
            cur = gl_value_get_cons(cur)->cdr;
        }
    }

    gl_value_t *res = gl_call_function(called_at, fn, &apply_args);
    gl_function_args_destroy(&apply_args);
    return res;
}

static char *__get_directory(const char *path) {
    if (!path || path[0] == '\0' || path[0] == '<') {
        return strdup(".");
    }
    const char *last_slash = strrchr(path, '/');
#ifdef _WIN32
    const char *last_backslash = strrchr(path, '\\');
    if (!last_slash || (last_backslash && last_backslash > last_slash)) {
        last_slash = last_backslash;
    }
#endif
    if (!last_slash) {
        return strdup(".");
    }
    if (last_slash == path) {
        return strdup("/");
    }
    size_t len = last_slash - path;
    char *dir = malloc(len + 1);
    memcpy(dir, path, len);
    dir[len] = '\0';
    return dir;
}

static char *__gl_realpath(const char *path) {
#ifdef _WIN32
    return _fullpath(NULL, path, 0);
#else
    return realpath(path, NULL);
#endif
}

static int __is_absolute_path(const char *path) {
    if (!path) {
        return 0;
    }
    if (path[0] == '/') {
        return 1;
    }
#ifdef _WIN32
    if ((isalpha((unsigned char)path[0]) && path[1] == ':') || path[0] == '\\') {
        return 1;
    }
#endif
    return 0;
}

gl_value_t *gl_load_file(const char *filepath, const char *caller_unit) {
    if (!filepath) {
        return NULL;
    }

    char *target_path = NULL;

    if (__is_absolute_path(filepath)) {
        target_path = __gl_realpath(filepath);
        if (!target_path) {
            target_path = strdup(filepath);
        }
    } else {
        char *dir = __get_directory(caller_unit);
        size_t dir_len = strlen(dir);
        size_t file_len = strlen(filepath);
        if (dir_len > SIZE_MAX - 2 || file_len > SIZE_MAX - 2 - dir_len) {
            free(dir);
            return NULL;
        }
        size_t combined_len = dir_len + file_len + 2;
        char *combined = malloc(combined_len);
        snprintf(combined, combined_len, "%s/%s", dir, filepath);
        free(dir);

        target_path = __gl_realpath(combined);
        if (!target_path) {
            target_path = combined;
        } else {
            free(combined);
        }
    }

    // Binary mode keeps a Ctrl-Z byte from ending the file early on Windows.
    FILE *file = fopen(target_path, "rb");
    if (!file) {
        free(target_path);
        return NULL;
    }

    fseek(file, 0, SEEK_END);
    long filesize = ftell(file);
    rewind(file);

    if (filesize < 0 || (uintmax_t)filesize > SIZE_MAX - 1) {
        fclose(file);
        free(target_path);
        return NULL;
    }

    char *buf = malloc((size_t)filesize + 1);
    if (!buf) {
        fclose(file);
        free(target_path);
        return NULL;
    }

    size_t bytesread = fread(buf, sizeof(char), filesize, file);
    buf[bytesread] = '\0';
    fclose(file);

    // The lexer measures the source with strlen, so an embedded NUL would
    // silently truncate the unit; reject it instead.
    if (strlen(buf) != bytesread) {
        gl_diagnostic_report_error(gl_make_error(
            GL_SYNTAX_ERROR, GL_ERROR,
            (gl_location_t){.src = buf, .line = 1, .column = 1, .unit_name = target_path},
            "Source contains a NUL byte"));
        free(buf);
        free(target_path);
        return NULL;
    }

    // Binary mode reads CRLF verbatim; normalize so a string literal spanning
    // lines reads the same on every platform.
    size_t kept = 0;
    for (size_t i = 0; i < bytesread; ++i) {
        if (buf[i] == '\r' && i + 1 < bytesread && buf[i + 1] == '\n') {
            continue;
        }
        buf[kept++] = buf[i];
    }
    buf[kept] = '\0';

    gl_register_source(buf, target_path);

    gl_call_stack_push_env(gl_global_env, NULL, "load");
    gl_parser_t parser = gl_make_parser(buf, target_path);
    int empty = gl_lex_token_vector_at(&parser.tokens, 0)->type == GL_LEX_EOF;
    gl_value_t *res = gl_parse_and_eval(&parser);
    gl_parser_destroy(&parser);
    gl_call_stack_pop_env();

    // Empty files have no last value; they still load as t.
    if (!res && empty) {
        res = gl_value_make_bool(1);
    }
    return res;
}

GL_BUILTIN(load) {
    EXPECT_ARGS(1);

    gl_value_t *arg = NTH_VAL(0);
    EXPECT_STRING(arg);

    const char *filepath = gl_value_get_string(arg);
    gl_value_t *res = gl_load_file(filepath, called_at.unit_name);
    if (!res) {
        char err_buf[1024];
        snprintf(err_buf, sizeof(err_buf), "Cannot load file '%s'", filepath);
        gl_error_t *err = gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at, err_buf);
        gl_diagnostic_report_error(err);
        return NULL;
    }
    return res;
}

// Only the first expression is parsed; trailing text is ignored.
// Empty or whitespace-only input has no expression and reads as nil.
GL_BUILTIN(read) {
    EXPECT_ARGS(1);

    gl_value_t *str = NTH_VAL(0);
    EXPECT_STRING(str);

    gl_parser_t parser = gl_make_parser(gl_value_get_string(str), "<read>");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    gl_value_t *res = NULL;

    if (node) {
        res = gl_ast_to_value(node);
        gl_ast_destroy(node);
    } else if (gl_lex_token_vector_at(&parser.tokens, 0)->type == GL_LEX_EOF) {
        res = gl_value_make_nil();
    }

    gl_parser_destroy(&parser);
    return res;
}

GL_BUILTIN(eval) {
    EXPECT_ARGS(1);

    gl_ast_node_t *node = gl_value_to_ast(NTH_VAL(0), called_at);
    if (!node) {
        return NULL;
    }

    gl_value_t *res = gl_eval(node);
    gl_ast_destroy(node);
    return res;
}

int gl_load_stdlib(void) {
    const char *env_path = getenv("GLISP_STD_PATH");
    if (!env_path || env_path[0] == '\0') {
        env_path = getenv("GLISP_STD");
    }

    if (env_path && env_path[0] != '\0') {
        struct stat st;
        if (stat(env_path, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                size_t env_len = strlen(env_path);
                int has_slash = (env_len > 0 &&
                                 (env_path[env_len - 1] == '/' || env_path[env_len - 1] == '\\'));
                size_t len = env_len + (has_slash ? 0 : 1) + strlen("std.lisp") + 1;
                char *target = malloc(len);
                snprintf(target, len, "%s%sstd.lisp", env_path, has_slash ? "" : "/");
                gl_value_t *res = gl_load_file(target, NULL);
                free(target);
                return res ? 0 : -1;
            } else {
                gl_value_t *res = gl_load_file(env_path, NULL);
                return res ? 0 : -1;
            }
        } else {
            fprintf(stderr, "Error: standard library path '%s' not found\n", env_path);
            return -1;
        }
    }

    struct stat st;
    if (stat("std/std.lisp", &st) == 0 && !S_ISDIR(st.st_mode)) {
        gl_value_t *res = gl_load_file("std/std.lisp", NULL);
        return res ? 0 : -1;
    }

#ifdef GLISP_SOURCE_DIR
    if (strlen(GLISP_SOURCE_DIR) > 0) {
        const char *src_std = GLISP_SOURCE_DIR "/std/std.lisp";
        if (stat(src_std, &st) == 0 && !S_ISDIR(st.st_mode)) {
            gl_value_t *res = gl_load_file(src_std, NULL);
            return res ? 0 : -1;
        }
    }
#endif

    return -1;
}

GL_BUILTIN(assert) {
    EXPECT_RVARGS(1, 2);

    gl_value_t *cond = NTH_VAL(0);
    char *msg = NULL;
    if (ARGC == 2) {
        gl_value_t *msg_val = NTH_VAL(1);
        EXPECT_STRING(msg_val);
        msg = gl_value_get_string(msg_val);
    }

    if (!gl_value_get_bool(cond)) {
        gl_diagnostic_report_error(gl_make_error(GL_ASSERTION_FAIL, GL_FATAL, called_at, msg));
        return NULL;
    }
    // Documented as returning nil, so a successful check leaves the form's
    // value unremarkable instead of leaking the condition's truthiness.
    return gl_value_make_nil();
}

GL_BUILTIN(sqrt) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_NUMBER(val);

    return gl_value_make_float(sqrtl(gl_value_get_float(val)));
}

GL_BUILTIN(fma) {
    EXPECT_ARGS(3);

    gl_value_t *x = NTH_VAL(0);
    gl_value_t *y = NTH_VAL(1);
    gl_value_t *z = NTH_VAL(2);

    EXPECT_NUMBER(x);
    EXPECT_NUMBER(y);
    EXPECT_NUMBER(z);

    long double fx = gl_value_get_float(x);
    long double fy = gl_value_get_float(y);
    long double fz = gl_value_get_float(z);

    return gl_value_make_float(fmal(fx, fy, fz));
}

GL_BUILTIN(copysign) {
    EXPECT_ARGS(2);

    gl_value_t *x = NTH_VAL(0);
    gl_value_t *y = NTH_VAL(1);

    EXPECT_NUMBER(x);
    EXPECT_NUMBER(y);

    long double fx = gl_value_get_float(x);
    long double fy = gl_value_get_float(y);

    return gl_value_make_float(copysignl(fx, fy));
}

GL_BUILTIN(exp) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_NUMBER(val);

    return gl_value_make_float(expl(gl_value_get_float(val)));
}

GL_BUILTIN(exp2) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_NUMBER(val);

    return gl_value_make_float(exp2l(gl_value_get_float(val)));
}

GL_BUILTIN(log) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_NUMBER(val);

    return gl_value_make_float(logl(gl_value_get_float(val)));
}

GL_BUILTIN(log2) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_NUMBER(val);

    return gl_value_make_float(log2l(gl_value_get_float(val)));
}

GL_BUILTIN(floor) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_NUMBER(val);

    return gl_value_make_float(floorl(gl_value_get_float(val)));
}

GL_BUILTIN(ceil) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_NUMBER(val);

    return gl_value_make_float(ceill(gl_value_get_float(val)));
}

GL_BUILTIN(round) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_NUMBER(val);

    return gl_value_make_float(roundl(gl_value_get_float(val)));
}

GL_BUILTIN(sin) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_NUMBER(val);

    return gl_value_make_float(sinl(gl_value_get_float(val)));
}

GL_BUILTIN(cos) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);
    EXPECT_NUMBER(val);

    return gl_value_make_float(cosl(gl_value_get_float(val)));
}

GL_BUILTIN(atan2) {
    EXPECT_ARGS(2);

    gl_value_t *y = NTH_VAL(0);
    gl_value_t *x = NTH_VAL(1);

    EXPECT_NUMBER(y);
    EXPECT_NUMBER(x);

    return gl_value_make_float(atan2l(gl_value_get_float(y), gl_value_get_float(x)));
}

GL_BUILTIN(pow) {
    EXPECT_ARGS(2);

    gl_value_t *x = NTH_VAL(0);
    gl_value_t *power = NTH_VAL(1);

    EXPECT_NUMBER(x);
    EXPECT_NUMBER(power);

    if (gl_value_get_float(x) == 0.0l && gl_value_get_float(power) == 0.0l) {
        gl_error_t *err = gl_make_error(GL_DIVISION_BY_ZERO, GL_ERROR, called_at,
                                        "Cannot raise 0 to the power of 0");
        gl_diagnostic_report_error(err);
        return NULL;
    }

    return gl_value_make_float(powl(gl_value_get_float(x), gl_value_get_float(power)));
}

// Accepts "r", "w" or "a", each optionally followed by "+" and/or "b" (each at
// most once, in either order). The lone "+" is shorthand for read/write.
static gl_file_mode_t __gl_parse_file_mode(const char *mode) {
    if (!mode || mode[0] == '\0') {
        return 0;
    }

    if (strcmp(mode, "+") == 0) {
        return GL_FILE_READ | GL_FILE_WRITE;
    }

    const char *current = mode;

    gl_file_mode_t res = 0;
    switch (*current) {
    case 'r':
        res = GL_FILE_READ;
        break;
    case 'w':
        res = GL_FILE_WRITE;
        break;
    case 'a':
        res = GL_FILE_APPEND;
        break;
    default:
        return 0;
    }
    current += 1;

    int binary = 0;
    int update = 0;
    while (*current != '\0') {
        if (*current == 'b' && !binary) {
            binary = 1;
        } else if (*current == '+' && !update) {
            update = 1;
            res |= (GL_FILE_READ | GL_FILE_WRITE);
        } else {
            return 0;
        }
        current += 1;
    }
    return res;
}

// Maps a permission bitmask to the corresponding fopen mode string.
static const char *__gl_file_mode_to_fopen(gl_file_mode_t mode) {
    int can_read = (mode & GL_FILE_READ) != 0;
    int can_write = (mode & GL_FILE_WRITE) != 0;

    // Binary mode on every platform: the CRT's text-mode translation makes the
    // stream position disagree with the bytes consumed, so a write after a read
    // lands at the wrong offset. read-line strips CRLF itself.
    if (mode & GL_FILE_APPEND) {
        return can_read ? "a+b" : "ab";
    }
    if (can_read && can_write) {
        return "r+b";
    }
    if (can_write) {
        return "wb";
    }
    return "rb";
}

GL_BUILTIN(open) {
    EXPECT_ARGS(2);

    gl_value_t *filename = NTH_VAL(0);
    gl_value_t *mode = NTH_VAL(1);

    EXPECT_STRING(filename);

    char *filename_str = gl_value_get_string(filename);
    const char *mode_str = NULL;
    gl_file_mode_t file_mode = 0;

    if (mode->type == GL_VAL_STRING) {
        mode_str = gl_value_get_string(mode);
        file_mode = __gl_parse_file_mode(mode_str);

        if (file_mode == 0) {
            gl_diagnostic_report_error(gl_make_error(
                GL_SYNTAX_ERROR, GL_ERROR, called_at,
                "Wrong file mode string: expected \"r\", \"w\" or \"a\", optionally "
                "followed by \"+\" and/or \"b\" (each at most once, in either order), "
                "or the lone \"+\" for read and write"));
            return NULL;
        }

        // fopen has no "+" mode of its own; the shorthand opens an update stream
        // without truncating, which is what "r+" does.
        if (strcmp(mode_str, "+") == 0) {
            mode_str = __gl_file_mode_to_fopen(file_mode);
        }
    } else if (mode->type == GL_VAL_INT) {
        int64_t raw_mode = gl_value_get_int(mode);
        int64_t valid_bits = GL_FILE_READ | GL_FILE_WRITE | GL_FILE_APPEND;

        if (raw_mode <= 0 || (raw_mode & ~valid_bits) != 0) {
            char err_buf[256];
            snprintf(err_buf, sizeof(err_buf),
                     "Wrong file mode: expected a combination of read (%d), write (%d) and "
                     "append (%d)",
                     GL_FILE_READ, GL_FILE_WRITE, GL_FILE_APPEND);
            gl_diagnostic_report_error(
                gl_make_error(GL_SYNTAX_ERROR, GL_ERROR, called_at, err_buf));
            return NULL;
        }

        file_mode = (gl_file_mode_t)raw_mode;
        mode_str = __gl_file_mode_to_fopen(file_mode);
    } else {
        __emit_type_error(called_at, "string or int", mode);
        return NULL;
    }

    FILE *file = fopen(filename_str, mode_str);
#ifdef EMFILE
    if (!file && (errno == EMFILE || errno == ENFILE)) {
        // Unreachable open files keep their CRT handle until they are collected,
        // and the collector only runs above the heap threshold.
        gl_gc_collect();
        file = fopen(filename_str, mode_str);
    }
#endif
    if (!file) {
        char err_buf[1024];
        snprintf(err_buf, sizeof(err_buf), "Cannot open file '%s': %s", filename_str,
                 strerror(errno));
        gl_diagnostic_report_error(gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at, err_buf));
        return NULL;
    }

    return gl_value_make_file(file, filename_str, 1, file_mode);
}

GL_BUILTIN(close) {
    EXPECT_ARGS(1);

    gl_value_t *file = NTH_VAL(0);

    EXPECT_FILE(file);

    gl_file_t *f = gl_value_get_file(file);

    if (f->handle == stdin || f->handle == stdout || f->handle == stderr) {
        return gl_value_make_bool(0);
    }

    if (!f->is_open) {
        return gl_value_make_bool(0);
    }

    int status = fclose(f->handle);

    if (status != 0) {
        return gl_value_make_bool(0);
    }

    f->is_open = 0;
    f->handle = NULL;

    return gl_value_make_bool(1);
}

GL_BUILTIN(write_str) {
    EXPECT_RVARGS(1, 2);

    gl_value_t *str = NTH_VAL(0);
    EXPECT_STRING(str);

    FILE *dest = stdout;

    if (ARGC == 2) {
        gl_value_t *file = NTH_VAL(1);

        EXPECT_FILE(file);

        gl_file_t *f = gl_value_get_file(file);

        if (!f->is_open || !f->handle) {
            gl_diagnostic_report_error(
                gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at, "Cannot write to a closed file"));
            return NULL;
        }

        if (!(f->mode & (GL_FILE_WRITE | GL_FILE_APPEND))) {
            gl_diagnostic_report_error(gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at,
                                                     "File is not opened for writing"));
            return NULL;
        }

        // A stream opened for update requires a positioning call between a
        // read and a write; without it the write fails.
        if ((f->mode & GL_FILE_READ) && (f->mode & (GL_FILE_WRITE | GL_FILE_APPEND))) {
            fseek(f->handle, 0, SEEK_CUR);
        }

        dest = f->handle;
    }

    const char *text = gl_value_get_string(str);
    size_t len = strlen(text);
    size_t written = fwrite(text, 1, len, dest);

    if (written != len || ferror(dest)) {
        char err_buf[1024];
        snprintf(err_buf, sizeof(err_buf), "Failed to write to file: %s",
                 errno != 0 ? strerror(errno) : "I/O error");
        gl_diagnostic_report_error(gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at, err_buf));
        return NULL;
    }

    return gl_value_make_int((int64_t)written);
}

GL_BUILTIN(to_str) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);

    // Strings are immutable, so the same value can be returned.
    if (val->type == GL_VAL_STRING) {
        return val;
    }

    char *str = gl_value_to_string(val);
    gl_value_t *res = gl_value_make_string(str);
    free(str);
    return res;
}

// Reads one line, strips LF or CRLF, and returns nil at end of file.
#ifdef _WIN32
static long long __gl_getline(char **lineptr, size_t *n, FILE *stream) {
    if (*lineptr == NULL || *n == 0) {
        *n = 128;
        *lineptr = malloc(*n);
        if (*lineptr == NULL) {
            return -1;
        }
    }

    size_t len = 0;
    int ch = EOF;
    while ((ch = fgetc(stream)) != EOF) {
        if (len + 1 >= *n) {
            if (*n > SIZE_MAX / 2) {
                return -1;
            }
            size_t new_cap = *n * 2;
            char *grown = realloc(*lineptr, new_cap);
            if (grown == NULL) {
                errno = ENOMEM;
                return -1;
            }
            *lineptr = grown;
            *n = new_cap;
        }
        (*lineptr)[len++] = (char)ch;
        if (ch == '\n') {
            break;
        }
    }

    if (len == 0 && ch == EOF) {
        return -1;
    }

    (*lineptr)[len] = '\0';
    return (long long)len;
}

#define GL_GETLINE __gl_getline
#define GL_SSIZE_T long long
#else
#define GL_GETLINE getline
#define GL_SSIZE_T ssize_t
#endif

GL_BUILTIN(read_line) {
    EXPECT_RVARGS(0, 1);

    FILE *stream = stdin;
    gl_file_mode_t stream_mode = 0;
    if (ARGC == 1) {
        gl_value_t *f_val = NTH_VAL(0);
        EXPECT_FILE(f_val);
        gl_file_t *f = gl_value_get_file(f_val);
        if (!f->is_open || !f->handle) {
            gl_diagnostic_report_error(
                gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at, "Cannot read from closed file"));
            return NULL;
        }
        if (!(f->mode & GL_FILE_READ)) {
            gl_diagnostic_report_error(gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at,
                                                     "File is not opened for reading"));
            return NULL;
        }
        stream = f->handle;
        stream_mode = f->mode;
    }

    // An update stream needs a positioning call between writing and reading;
    // without it the read returns stale or empty data.
    if ((stream_mode & GL_FILE_READ) && (stream_mode & (GL_FILE_WRITE | GL_FILE_APPEND))) {
        fflush(stream);
        fseek(stream, 0, SEEK_CUR);
    }

    char *line = NULL;
    size_t cap = 0;
    errno = 0;
    GL_SSIZE_T nread = GL_GETLINE(&line, &cap, stream);

    if (nread == -1) {
        int read_error = ferror(stream) || errno == ENOMEM;
        free(line);
        if (read_error) {
            char err_buf[1024];
            snprintf(err_buf, sizeof(err_buf), "Failed to read from file: %s",
                     errno != 0 ? strerror(errno) : "I/O error");
            gl_diagnostic_report_error(gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at, err_buf));
            return NULL;
        }
        return gl_value_make_nil(); // EOF
    }

    // The byte count from getline is dropped by the string conversion, so a
    // NUL inside the line would silently lose the rest of it.
    if (strlen(line) != (size_t)nread) {
        free(line);
        gl_diagnostic_report_error(
            gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at, "Line contains a NUL byte"));
        return NULL;
    }

    // Cutting newline character if present
    if (nread > 0 && line[nread - 1] == '\n') {
        line[nread - 1] = '\0';
        if (nread > 1 && line[nread - 2] == '\r') {
            line[nread - 2] = '\0'; // CRLF
        }
    }

    gl_value_t *res = gl_value_make_string(line);
    free(line);
    return res;
}

GL_BUILTIN(open_p) {
    EXPECT_ARGS(1);

    gl_value_t *file = NTH_VAL(0);

    EXPECT_FILE(file);

    return gl_value_make_bool(gl_value_get_file(file)->is_open);
}

GL_BUILTIN(file_mode) {
    EXPECT_ARGS(1);

    gl_value_t *file = NTH_VAL(0);

    EXPECT_FILE(file);

    return gl_value_make_int((int64_t)gl_value_get_file(file)->mode);
}

GL_BUILTIN(eof_p) {
    EXPECT_ARGS(1);

    gl_value_t *file = NTH_VAL(0);

    EXPECT_FILE(file);

    gl_file_t *f = gl_value_get_file(file);

    if (!f->is_open || !f->handle) {
        gl_diagnostic_report_error(
            gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at, "Cannot check EOF of a closed file"));
        return NULL;
    }

    return gl_value_make_bool(feof(f->handle));
}

GL_BUILTIN(flush) {
    EXPECT_RVARGS(0, 1);

    FILE *stream = stdout;

    if (ARGC == 1) {
        gl_value_t *file = NTH_VAL(0);

        EXPECT_FILE(file);

        gl_file_t *f = gl_value_get_file(file);

        if (!f->is_open || !f->handle) {
            gl_diagnostic_report_error(
                gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at, "Cannot flush a closed file"));
            return NULL;
        }

        stream = f->handle;
    }

    if (fflush(stream) != 0) {
        char err_buf[1024];
        snprintf(err_buf, sizeof(err_buf), "Failed to flush file: %s",
                 errno != 0 ? strerror(errno) : "I/O error");
        gl_diagnostic_report_error(gl_make_error(GL_TYPE_ERROR, GL_ERROR, called_at, err_buf));
        return NULL;
    }

    return gl_value_make_nil();
}

GL_BUILTIN(logand) {
    EXPECT_ARGS(2);

    gl_value_t *lhs = NTH_VAL(0);
    gl_value_t *rhs = NTH_VAL(1);

    EXPECT_INT(lhs);
    EXPECT_INT(rhs);

    return gl_value_make_int(gl_value_get_int(lhs) & gl_value_get_int(rhs));
}

GL_BUILTIN(logior) {
    EXPECT_ARGS(2);

    gl_value_t *lhs = NTH_VAL(0);
    gl_value_t *rhs = NTH_VAL(1);

    EXPECT_INT(lhs);
    EXPECT_INT(rhs);

    return gl_value_make_int(gl_value_get_int(lhs) | gl_value_get_int(rhs));
}

GL_BUILTIN(logxor) {
    EXPECT_ARGS(2);

    gl_value_t *lhs = NTH_VAL(0);
    gl_value_t *rhs = NTH_VAL(1);

    EXPECT_INT(lhs);
    EXPECT_INT(rhs);

    return gl_value_make_int(gl_value_get_int(lhs) ^ gl_value_get_int(rhs));
}

GL_BUILTIN(lognot) {
    EXPECT_ARGS(1);

    gl_value_t *val = NTH_VAL(0);

    EXPECT_INT(val);

    return gl_value_make_int(~gl_value_get_int(val));
}

static unsigned long long __gl_gensym_counter = 0;

GL_BUILTIN(gensym) {
    EXPECT_RVARGS(0, 1);

    const char *prefix = "g";
    if (ARGC == 1) {
        gl_value_t *arg = NTH_VAL(0);
        EXPECT_STRING(arg);
        prefix = gl_value_get_string(arg);
    }

    size_t len = strlen(prefix) + 32;
    char *name = malloc(len);
    snprintf(name, len, " #:%s%llu", prefix, ++__gl_gensym_counter);

    gl_value_t *res = gl_value_make_symbol(name);
    free(name);
    return res;
}
