/**
 * @file main.c
 * @brief Command-line entry point: environment setup, file execution, and the REPL.
 */

#include "parser.h"
#include "repl_history.h"
#include "runtime/builtins.h"
#include "runtime/callstack.h"
#include "runtime/env.h"
#include "runtime/eval.h"
#include "runtime/memory.h"
#include "runtime/value.h"
#include "runtime/vm.h"
#include "utils/rl_wrapper.h"

#include <assert.h>
#include <readline/history.h>
#include <readline/readline.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#ifdef _MSC_VER
#include "utils/strdup.h"
#endif

// Single source of truth for the CLI version and the REPL banner.
#define GLISP_VERSION "0"

// Counts unclosed brackets, skipping string literals and line comments, so the
// REPL knows whether a form is complete. A negative result means the line closed
// more than it opened; the parser then reports the real error. The string state
// is carried in and out, because a string literal may span several lines.
static int __gl_bracket_balance(const char *line, int *in_string) {
    int balance = 0;

    for (const char *p = line; *p != '\0'; ++p) {
        if (*in_string) {
            if (*p == '\\' && p[1] != '\0') {
                ++p;
            } else if (*p == '"') {
                *in_string = 0;
            }
            continue;
        }

        if (*p == ';') {
            break;
        }
        if (*p == '"') {
            *in_string = 1;
        } else if (*p == '(' || *p == '[' || *p == '{') {
            ++balance;
        } else if (*p == ')' || *p == ']' || *p == '}') {
            --balance;
        }
    }

    return balance;
}

// True when the REPL talks to a terminal; a pipe needs no prompts, history or
// readline (which is slow on long non-interactive lines).
static int __gl_stdin_is_interactive(void) {
#ifdef _WIN32
    return _isatty(_fileno(stdin));
#else
    return isatty(fileno(stdin));
#endif
}

// Reads one line from stdin without readline. Returns NULL at end of input.
static char *__gl_read_stdin_line(void) {
    size_t capacity = 256;
    size_t length = 0;
    char *line = malloc(capacity);
    if (line == NULL) {
        return NULL;
    }

    int ch;
    while ((ch = fgetc(stdin)) != EOF && ch != '\n') {
        if (length + 1 >= capacity) {
            capacity *= 2;
            char *grown = realloc(line, capacity);
            if (grown == NULL) {
                free(line);
                return NULL;
            }
            line = grown;
        }
        line[length++] = (char)ch;
    }

    if (ch == EOF && length == 0) {
        free(line);
        return NULL;
    }
    line[length] = '\0';
    return line;
}

// Evaluates one -e expression in the global environment. Returns 0 on success.
static int __gl_eval_expression(const char *expr) {
    gl_parser_t parser = gl_make_parser(expr, "<eval>");
    gl_value_t *res = gl_parse_and_eval(&parser);

    gl_parser_destroy(&parser);

    if (!res) {
        return 1;
    }

    if (res->type != GL_VAL_NIL) {
        gl_value_print(res);
        printf("\n");
    }

    return 0;
}

int main(int argc, char **argv) {
    int load_stdlib = 1;
    int use_vm = 0;
    int persist_history = 1;
    int eval_count = 0;
    const char *file_to_run = NULL;
    int script_arg_start = argc;
    int flags_done = 0;
    const char **eval_exprs = malloc((size_t)argc * sizeof(*eval_exprs));

    if (eval_exprs == NULL) {
        fprintf(stderr, "Out of memory\n");
        return 1;
    }

    // Parse CLI flags; the first non-option argument is the script to run, and
    // every argument after it belongs to that script.
    for (int i = 1; i < argc; ++i) {
        if (!flags_done && strcmp(argv[i], "--") == 0) {
            flags_done = 1;
            continue;
        }
        if (flags_done || argv[i][0] != '-') {
            file_to_run = argv[i];
            script_arg_start = i + 1;
            break;
        }

        if (strcmp(argv[i], "--no-stdlib") == 0) {
            load_stdlib = 0;
        } else if (strcmp(argv[i], "--vm") == 0) {
            use_vm = 1;
        } else if (strcmp(argv[i], "--no-history") == 0) {
            persist_history = 0;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: %s [options] [file [args...]]\n\n", argv[0]);
            printf("Options:\n");
            printf("  --no-stdlib      Do not autoload standard library\n");
            printf("  --vm             Execute functions via the bytecode VM\n");
            printf("  -e, --eval EXPR  Evaluate an expression before FILE, or exit if no FILE\n");
            printf("  --no-history     Do not load or save REPL history\n");
            printf("  -h, --help       Show this help message\n");
            printf("  -v, --version    Show version and exit\n");
            printf("  --               End option parsing; later values are not options\n\n");
            printf("Arguments after FILE are bound to *argv* as a list of strings.\n");
            printf("Without script arguments *argv* is nil; in the REPL it is nil.\n");
            printf("\nEnvironment:\n");
            printf("  GLISP_HISTORY=0      Disable REPL history persistence\n");
            printf("  GLISP_HISTORY_FILE   Override the REPL history file path\n");
            free(eval_exprs);
            return 0;
        } else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("glisp %s\n", GLISP_VERSION);
            free(eval_exprs);
            return 0;
        } else if (strcmp(argv[i], "-e") == 0 || strcmp(argv[i], "--eval") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Option %s requires an expression\n", argv[i]);
                free(eval_exprs);
                return 1;
            }
            eval_exprs[eval_count++] = argv[++i];
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            free(eval_exprs);
            return 1;
        }
    }

    // A `--` after the script path is the end-of-options marker too, so drop it
    // and let the value after it reach the script even when it starts with '-'.
    if (!flags_done) {
        for (int i = script_arg_start; i < argc; ++i) {
            if (strcmp(argv[i], "--") == 0) {
                for (int j = i; j < argc - 1; ++j) {
                    argv[j] = argv[j + 1];
                }
                --argc;
                break;
            }
        }
    }

    // Build the runtime and, unless disabled, evaluate the standard library.
    gl_init_global_env();
    gl_set_argv(argc - script_arg_start, argv + script_arg_start);
    if (use_vm) {
        gl_vm_enabled = 1;
    }

    if (load_stdlib && gl_load_stdlib() != 0) {
        // A missing or broken standard library would make the rest of the
        // session fail in confusing ways, so it aborts the run.
        gl_call_stack_cleanup();
        gl_destroy_memory_heap();
        free(eval_exprs);
        return 1;
    }

    // Eval mode: evaluate each -e expression in order, then run the file if
    // one follows. Without a file this exits after the expressions.
    if (eval_count > 0) {
        int status = 0;

        for (int i = 0; i < eval_count; ++i) {
            if (__gl_eval_expression(eval_exprs[i]) != 0) {
                status = 1;
            }
        }

        if (status != 0 || file_to_run == NULL) {
            gl_call_stack_cleanup();
            gl_destroy_memory_heap();
            free(eval_exprs);
            return status;
        }
    }

    // Batch mode: evaluate the given file and exit.
    // Evaluating a file if given
    if (file_to_run) {
        gl_value_t *res = gl_load_file(file_to_run, NULL);
        if (!res) {
            fprintf(stderr, "Cannot load file '%s'\n", file_to_run);
            gl_call_stack_cleanup();
            gl_destroy_memory_heap();
            free(eval_exprs);
            return 1;
        }

        gl_call_stack_cleanup();
        gl_destroy_memory_heap();
        free(eval_exprs);
        return 0;
    }

    // Interactive mode: accumulate lines until the brackets balance, then
    // evaluate the whole form. Launching REPL otherwise
    printf("GLisp REPL version %s\n", GLISP_VERSION);

    int interactive = __gl_stdin_is_interactive();
    int failed = 0;
    char history_path[GL_REPL_HISTORY_PATH_MAX];

    // History persistence is best effort: a missing, unreadable, or unwritable
    // file must never stop the REPL. The file is loaded now and rewritten when
    // the session ends.
    persist_history = persist_history && gl_repl_history_is_enabled();
    if (persist_history) {
        if (gl_repl_history_resolve_path(history_path, sizeof history_path) != NULL) {
            gl_repl_history_ensure_parent_dir(history_path);
            read_history(history_path);
        } else {
            persist_history = 0;
        }
    }

    while (1) {
        char *buffer = NULL;
        size_t buffer_len = 0;
        size_t buffer_cap = 0;
        int balance = 0;
        int in_string = 0;
        int discard = 0;

        int need_more = 1;

        while (need_more) {
            char *input = interactive ? readline(buffer == NULL ? "\nglisp> " : "... ")
                                      : __gl_read_stdin_line();

            if (input == NULL) {
                // Ctrl-D drops a pending form and exits from the main prompt.
                if (buffer != NULL) {
                    discard = 1;
                }
                break;
            }

            // Interactive line editing keeps its in-session history even when
            // persistence is disabled; piped input is recorded only for the
            // file, so a script-driven session can be replayed too.
            if (input[0] != '\0' && (interactive || persist_history)) {
                add_history(input);
            } else if (input[0] == '\0' && buffer != NULL) {
                // An empty line abandons the unfinished form.
                discard = 1;
                free(input);
                break;
            }

            size_t line_len = strlen(input);
            size_t needed = buffer_len + line_len + 2;
            if (needed > buffer_cap) {
                char *grown = realloc(buffer, needed);
                if (grown == NULL) {
                    free(input);
                    free(buffer);
                    if (persist_history) {
                        write_history(history_path);
                    }
                    gl_call_stack_cleanup();
                    gl_destroy_memory_heap();
                    free(eval_exprs);
                    return 1;
                }
                buffer = grown;
                buffer_cap = needed;
            }
            if (buffer_len > 0) {
                buffer[buffer_len++] = '\n';
            }
            memcpy(buffer + buffer_len, input, line_len + 1);
            buffer_len += line_len;

            int empty_line = input[0] == '\0';
            balance += __gl_bracket_balance(input, &in_string);
            free(input);

            if (empty_line) {
                break;
            }
            // An open string literal continues on the next line too.
            need_more = balance > 0 || in_string;
        }

        if (discard || buffer == NULL) {
            free(buffer);
            if (discard == 0) {
                break;
            }
            continue;
        }

        gl_parser_t parser = gl_make_parser(buffer, "<repl>");

        gl_value_t *res = gl_parse_and_eval(&parser);

        gl_parser_destroy(&parser);

        if (res == NULL) {
            failed = 1;
        }
        gl_value_print(res);

        free(buffer);
    }
    if (persist_history) {
        write_history(history_path);
    }
    gl_call_stack_cleanup();
    gl_destroy_memory_heap();
    free(eval_exprs);
    return failed ? 1 : 0;
}
