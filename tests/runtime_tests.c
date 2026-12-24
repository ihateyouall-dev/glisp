#include "ast.h"
#include "builtins.h"
#include "callstack.h"
#include "env.h"
#include "memory.h"
#include "parser.h"
#include "repl_history.h"
#include "runtime/eval.h"
#include "test.h"
#include "value.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#else
#include <unistd.h>
#endif

#ifdef _WIN32
static int gl_test_setenv(const char *name, const char *value) { return _putenv_s(name, value); }

static void gl_test_unsetenv(const char *name) { _putenv_s(name, ""); }
#else
static int gl_test_setenv(const char *name, const char *value) { return setenv(name, value, 1); }

static void gl_test_unsetenv(const char *name) { unsetenv(name); }
#endif

static int gl_test_chdir(const char *path) {
#ifdef _WIN32
    return _chdir(path);
#else
    return chdir(path);
#endif
}

static int gl_test_make_temp(char *path, size_t size) {
#ifdef _WIN32
    const char *dir = getenv("TEMP");
    if (dir == NULL) {
        dir = ".";
    }
    snprintf(path, size, "%s\\glisp_io_test_%ld.txt", dir, (long)_getpid());
    // GLisp strings interpret backslashes as C escapes, so the path embedded
    // into source below has to use forward slashes.
    for (char *p = path; *p != '\0'; ++p) {
        if (*p == '\\') {
            *p = '/';
        }
    }
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return -1;
    }
    fclose(f);
    return 0;
#else
    snprintf(path, size, "/tmp/glisp_io_test_XXXXXX");
    int fd = mkstemp(path);
    if (fd == -1) {
        return -1;
    }
    close(fd);
    return 0;
#endif
}

int test_status = 0;

// The history-path tests mutate process environment variables, so they snapshot
// and restore whatever the test process inherited.
static void __test_save_env(const char *name, char *buf, size_t size, int *was_set) {
    const char *value = getenv(name);

    *was_set = value != NULL;
    if (value != NULL) {
        snprintf(buf, size, "%s", value);
    }
}

static void __test_restore_env(const char *name, const char *buf, int was_set) {
    if (was_set) {
        gl_test_setenv(name, buf);
    } else {
        gl_test_unsetenv(name);
    }
}

void test_repl_history(void) {
    char buf[GL_REPL_HISTORY_PATH_MAX];
    char saved_override[GL_REPL_HISTORY_PATH_MAX] = "";
    char saved_state[GL_REPL_HISTORY_PATH_MAX] = "";
    char saved_home[GL_REPL_HISTORY_PATH_MAX] = "";
    char saved_appdata[GL_REPL_HISTORY_PATH_MAX] = "";
    char saved_history[GL_REPL_HISTORY_PATH_MAX] = "";
    int had_override = 0;
    int had_state = 0;
    int had_home = 0;
    int had_appdata = 0;
    int had_history = 0;
    char base[GL_REPL_HISTORY_PATH_MAX];
    char parent[GL_REPL_HISTORY_PATH_MAX];
    char file_path[GL_REPL_HISTORY_PATH_MAX];
    struct stat info;

    __test_save_env("GLISP_HISTORY_FILE", saved_override, sizeof saved_override, &had_override);
    __test_save_env("GLISP_HISTORY", saved_history, sizeof saved_history, &had_history);
#if defined(_WIN32)
    __test_save_env("APPDATA", saved_appdata, sizeof saved_appdata, &had_appdata);
#else
    __test_save_env("XDG_STATE_HOME", saved_state, sizeof saved_state, &had_state);
    __test_save_env("HOME", saved_home, sizeof saved_home, &had_home);
#endif

    // 1. GLISP_HISTORY_FILE overrides every platform default.
    gl_test_setenv("GLISP_HISTORY_FILE", "/tmp/glisp_history_override");
    TEST(gl_repl_history_resolve_path(buf, sizeof buf) != NULL, "history path resolves");
    TEST(strcmp(buf, "/tmp/glisp_history_override") == 0, "history file override wins");

    // 2. An empty override falls back to the platform state directory.
    gl_test_setenv("GLISP_HISTORY_FILE", "");
#if defined(_WIN32)
    gl_test_setenv("APPDATA", "C:\\Users\\test\\AppData\\Roaming");
    gl_repl_history_resolve_path(buf, sizeof buf);
    TEST(strcmp(buf, "C:\\Users\\test\\AppData\\Roaming\\glisp\\history") == 0,
         "history path uses APPDATA on Windows");
    gl_test_setenv("APPDATA", "");
#else
    gl_test_setenv("XDG_STATE_HOME", "/home/test/.state");
    gl_repl_history_resolve_path(buf, sizeof buf);
    TEST(strcmp(buf, "/home/test/.state/glisp/history") == 0, "history path uses XDG_STATE_HOME");
    gl_test_setenv("XDG_STATE_HOME", "");
    gl_test_setenv("HOME", "/home/test");
    gl_repl_history_resolve_path(buf, sizeof buf);
    TEST(strcmp(buf, "/home/test/.local/state/glisp/history") == 0,
         "history path falls back to HOME");
    gl_test_setenv("HOME", "");
#endif

    TEST(strcmp(gl_repl_history_resolve_path(buf, sizeof buf), ".glisp_history") == 0,
         "history path falls back to the current directory");
    TEST(gl_repl_history_resolve_path(buf, 8) == NULL,
         "history path reports a buffer that cannot hold the fallback");

    // 3. GLISP_HISTORY selects persistence.
    gl_test_unsetenv("GLISP_HISTORY");
    TEST(gl_repl_history_is_enabled() == 1, "history is enabled by default");
    gl_test_setenv("GLISP_HISTORY", "0");
    TEST(gl_repl_history_is_enabled() == 0, "GLISP_HISTORY=0 disables history");
    gl_test_setenv("GLISP_HISTORY", "OFF");
    TEST(gl_repl_history_is_enabled() == 0, "GLISP_HISTORY=off disables history");
    gl_test_setenv("GLISP_HISTORY", "false");
    TEST(gl_repl_history_is_enabled() == 0, "GLISP_HISTORY=false disables history");
    gl_test_setenv("GLISP_HISTORY", "1");
    TEST(gl_repl_history_is_enabled() == 1, "GLISP_HISTORY=1 keeps history");
    gl_test_setenv("GLISP_HISTORY", "yes");
    TEST(gl_repl_history_is_enabled() == 1, "unrecognized GLISP_HISTORY keeps history");

    // 4. Missing parent directories are created; a bare file name needs none.
    TEST(gl_repl_history_ensure_parent_dir("glisp_history_plain_file") == 0,
         "history path without a parent needs no directory");
#if defined(_WIN32)
    const char *temp_dir = getenv("TEMP");
    if (temp_dir == NULL) {
        temp_dir = ".";
    }
    snprintf(base, sizeof base, "%s\\glisp_hist_%ld", temp_dir, (long)_getpid());
    snprintf(parent, sizeof parent, "%s\\nested", base);
    snprintf(file_path, sizeof file_path, "%s\\history", parent);
#else
    snprintf(base, sizeof base, "/tmp/glisp_hist_%ld", (long)getpid());
    snprintf(parent, sizeof parent, "%s/nested", base);
    snprintf(file_path, sizeof file_path, "%s/history", parent);
#endif
    TEST(gl_repl_history_ensure_parent_dir(file_path) == 0,
         "history parent directories are created");
    TEST(stat(parent, &info) == 0 && (info.st_mode & S_IFMT) == S_IFDIR,
         "history parent directory exists");
#if defined(_WIN32)
    _rmdir(parent);
    _rmdir(base);
#else
    rmdir(parent);
    rmdir(base);
#endif

    // Restore the inherited environment for the remaining suites.
    __test_restore_env("GLISP_HISTORY_FILE", saved_override, had_override);
    __test_restore_env("GLISP_HISTORY", saved_history, had_history);
#if defined(_WIN32)
    __test_restore_env("APPDATA", saved_appdata, had_appdata);
#else
    __test_restore_env("XDG_STATE_HOME", saved_state, had_state);
    __test_restore_env("HOME", saved_home, had_home);
#endif
}

static gl_value_t *eval_str(const char *src) {
    gl_parser_t parser = gl_make_parser(src, "");
    gl_value_t *res = gl_parse_and_eval(&parser);
    gl_parser_destroy(&parser);
    return res;
}

static gl_value_t *eval_expr(const char *src) {
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    gl_value_t *res = NULL;
    if (node) {
        res = gl_eval(node);
        gl_ast_destroy(node);
    }
    gl_parser_destroy(&parser);
    return res;
}

// Evaluates SRC with stderr redirected to a temporary file, then copies the
// captured diagnostics into OUT so a test can assert on the message.
static gl_value_t *eval_str_capture_stderr(const char *src, char *out, size_t out_size) {
    if (out_size == 0) {
        return eval_str(src);
    }
    out[0] = '\0';

    FILE *capture = tmpfile();
    if (capture == NULL) {
        return eval_str(src);
    }

    fflush(stderr);
#ifdef _WIN32
    int saved = _dup(_fileno(stderr));
    if (saved < 0) {
        fclose(capture);
        return eval_str(src);
    }
    if (_dup2(_fileno(capture), _fileno(stderr)) != 0) {
        _close(saved);
        fclose(capture);
        return eval_str(src);
    }
#else
    int saved = dup(fileno(stderr));
    if (saved < 0) {
        fclose(capture);
        return eval_str(src);
    }
    if (dup2(fileno(capture), fileno(stderr)) < 0) {
        close(saved);
        fclose(capture);
        return eval_str(src);
    }
#endif

    gl_value_t *res = eval_str(src);
    fflush(stderr);
#ifdef _WIN32
    _dup2(saved, _fileno(stderr));
    _close(saved);
#else
    dup2(saved, fileno(stderr));
    close(saved);
#endif

    rewind(capture);
    size_t got = fread(out, 1, out_size - 1, capture);
    out[got] = '\0';
    fclose(capture);
    return res;
}

static gl_value_t *__test_tail_call_site(gl_location_t called_at, gl_function_args_t *args) {
    (void)called_at;
    (void)args;

    gl_location_t churn = {.src = "churn", .unit_name = "churn", .line = 1, .column = 999};
    gl_ast_node_t *nodes[10000];
    for (size_t i = 0; i < sizeof(nodes) / sizeof(nodes[0]); ++i) {
        nodes[i] = gl_ast_make_nil(churn);
    }
    gl_call_frame_t frame = gl_call_stack_current_frame();
    int valid = frame.has_call_site && frame.location.unit_name != NULL &&
                strcmp(frame.location.unit_name, "audit-frame") == 0;
    for (size_t i = 0; i < sizeof(nodes) / sizeof(nodes[0]); ++i) {
        gl_ast_destroy(nodes[i]);
    }
    return gl_value_make_bool(valid);
}

static void test_tail_call_site_snapshot(void) {
    gl_env_set_fun((gl_env_t *)gl_global_env->val, "__test-tail-call-site",
                   gl_value_make_builtin(__test_tail_call_site));
    const char *src = "(defmacro audit-frame-step () (quote (audit-frame-target))) "
                      "(defun audit-frame-target () (__test-tail-call-site)) "
                      "(defun audit-frame-source () (audit-frame-step)) "
                      "(audit-frame-source)";
    gl_parser_t parser = gl_make_parser(src, "audit-frame");
    gl_value_t *res = gl_parse_and_eval(&parser);
    TEST(res != NULL && gl_value_get_bool(res), "a tail macro frame keeps its call-site location");
    gl_parser_destroy(&parser);
}

// Prints VAL into a temporary file and returns the text, which is how the
// printer's output can be checked without touching stdout.
static char *capture_fprint(gl_value_t *val) {
    FILE *file = tmpfile();
    if (file == NULL) {
        return NULL;
    }
    gl_value_fprint(file, val);

    long size = ftell(file);
    rewind(file);
    char *text = malloc((size_t)size + 1);
    size_t read = fread(text, 1, (size_t)size, file);
    text[read] = '\0';
    fclose(file);
    return text;
}

void test_value_copy(void) {
    gl_value_t *val = gl_value_make_int(42);
    gl_value_t *copy = gl_value_copy(val);

    TEST(val != copy, "Copy has another address");
    TEST(val->val != copy->val, "Copy value has another address");

    TEST(val->type == copy->type, "Copy has same value type");
    TEST((*(int64_t *)val->val) == (*(int64_t *)copy->val), "Copy has same value");
}

// Values held only in C locals are invisible to the collector, so anything kept
// across an allocation is pushed as a temporary root.
void test_cyclic_values(void) {
    size_t mark = gl_gc_root_mark();

    gl_value_t *vec = gl_value_make_vector();
    gl_gc_push_root(vec);
    gl_value_vector_push_back(gl_value_get_vector(vec), vec);
    gl_gc_collect();

    char *text = capture_fprint(vec);
    TEST(text != NULL && strcmp(text, "{#<cycle>}") == 0,
         "a vector containing itself prints a marker");
    free(text);

    TEST(gl_value_compare(vec, vec) == 0, "a cyclic value equals itself");

    gl_value_t *vec_copy = gl_value_copy(vec);
    gl_gc_push_root(vec_copy);
    gl_value_vector_t *copied = gl_value_get_vector(vec_copy);
    TEST(copied->size == 1, "the copy keeps the element");
    TEST(*gl_value_vector_at(copied, 0) == vec_copy, "the copy is cyclic itself, not truncated");

    gl_value_vector_push_back(copied, gl_value_make_int(1));
    TEST(gl_value_get_vector(vec)->size == 1, "mutating the copy leaves the original alone");

    gl_gc_roots_release(mark);

    // A mutual cycle between two vectors.
    mark = gl_gc_root_mark();
    gl_value_t *left = gl_value_make_vector();
    gl_gc_push_root(left);
    gl_value_t *right = gl_value_make_vector();
    gl_gc_push_root(right);
    gl_value_vector_push_back(gl_value_get_vector(left), right);
    gl_value_vector_push_back(gl_value_get_vector(right), left);
    gl_gc_collect();
    text = capture_fprint(left);
    TEST(text != NULL && strcmp(text, "{{#<cycle>}}") == 0, "a mutual cycle prints a marker");
    free(text);
    gl_gc_roots_release(mark);

    // A loop that starts after the first cons cell exercises detached cdr cycles.
    mark = gl_gc_root_mark();
    gl_value_t *head = gl_value_make_cons_raw(gl_value_make_int(0), gl_value_make_nil());
    gl_gc_push_root(head);
    gl_value_t *middle = gl_value_make_cons_raw(gl_value_make_int(1), gl_value_make_nil());
    gl_gc_push_root(middle);
    gl_value_t *tail = gl_value_make_cons_raw(gl_value_make_int(2), middle);
    gl_gc_push_root(tail);
    gl_value_get_cons(head)->cdr = middle;
    gl_value_get_cons(middle)->cdr = tail;
    gl_gc_collect();
    text = capture_fprint(head);
    TEST(text != NULL && strstr(text, "#<cycle>") != NULL, "a detached cons cycle prints a marker");
    free(text);
    gl_value_t *cycle_copy = gl_value_copy(head);
    gl_gc_push_root(cycle_copy);
    gl_value_t *copy_middle = gl_value_get_cons(cycle_copy)->cdr;
    gl_value_t *copy_tail = gl_value_get_cons(copy_middle)->cdr;
    TEST(gl_value_get_cons(copy_tail)->cdr == copy_middle, "copy preserves a detached cons cycle");
    int forward = gl_value_compare(head, cycle_copy);
    int reverse = gl_value_compare(cycle_copy, head);
    TEST(forward == -reverse, "detached cons cycles compare antisymmetrically");
    gl_gc_roots_release(mark);

    // A hash map holding itself.
    mark = gl_gc_root_mark();
    gl_value_t *map = gl_value_make_hashmap();
    gl_gc_push_root(map);
    gl_value_hashmap_insert(gl_value_get_hashmap(map), "self", map);
    gl_gc_collect();
    gl_value_t *map_copy = gl_value_copy(map);
    gl_gc_push_root(map_copy);
    TEST(*gl_value_hashmap_get(gl_value_get_hashmap(map_copy), "self") == map_copy,
         "a copied map is cyclic itself");
    gl_gc_roots_release(mark);

    // Deep acyclic copies remain independent beyond the old depth limit.
    mark = gl_gc_root_mark();
    gl_value_t *deep = gl_value_make_int(1);
    gl_gc_push_root(deep);
    gl_value_t *deep2 = gl_value_make_int(1);
    gl_gc_push_root(deep2);
    for (int i = 0; i < 600; ++i) {
        deep = gl_value_make_cons_raw(deep, gl_value_make_nil());
        gl_gc_push_root(deep);
        deep2 = gl_value_make_cons_raw(deep2, gl_value_make_nil());
        gl_gc_push_root(deep2);
    }
    text = capture_fprint(deep);
    TEST(text != NULL, "a deep value prints without overflowing");
    free(text);
    TEST(gl_value_compare(deep, deep2) == 0, "deep values compare equal");
    gl_value_t *deep_copy = gl_value_copy(deep);
    gl_gc_push_root(deep_copy);
    TEST(gl_value_compare(deep, deep_copy) == 0, "a deep copy starts equal to its source");
    gl_value_t *leaf_parent = deep_copy;
    for (int i = 0; i < 599; ++i) {
        leaf_parent = gl_value_get_cons(leaf_parent)->car;
    }
    gl_value_get_cons(leaf_parent)->car = gl_value_make_int(2);
    TEST(gl_value_compare(deep, deep_copy) != 0, "deep copies do not alias the source");
    gl_gc_roots_release(mark);

    // A shared child stays shared inside a copied graph, but not with the source.
    mark = gl_gc_root_mark();
    gl_value_t *shared = gl_value_make_vector();
    gl_gc_push_root(shared);
    gl_value_vector_push_back(gl_value_get_vector(shared), gl_value_make_int(1));
    gl_value_t *dag = gl_value_make_vector();
    gl_gc_push_root(dag);
    gl_value_vector_push_back(gl_value_get_vector(dag), shared);
    gl_value_vector_push_back(gl_value_get_vector(dag), shared);
    gl_value_t *dag_copy = gl_value_copy(dag);
    gl_gc_push_root(dag_copy);
    gl_value_t *copy_first = *gl_value_vector_at(gl_value_get_vector(dag_copy), 0);
    gl_value_t *copy_second = *gl_value_vector_at(gl_value_get_vector(dag_copy), 1);
    TEST(copy_first == copy_second && copy_first != shared, "shared child topology is preserved");
    gl_value_vector_push_back(gl_value_get_vector(copy_first), gl_value_make_int(2));
    TEST(gl_value_get_vector(shared)->size == 1 && gl_value_get_vector(copy_second)->size == 2,
         "mutating a copied DAG leaves the source alone");
    gl_gc_roots_release(mark);
}

void test_robustness(void) {
    // A self-containing value has no tree form, so eval reports it instead of
    // recursing until the stack is gone.
    TEST(eval_str("(set robust-v {}) (push robust-v robust-v) (eval robust-v)") == NULL,
         "eval of a cyclic value reports an error");

    // A long list converts iteratively; the result is then rejected as code.
    TEST(eval_str("(eval (range 0 5000))") == NULL, "eval of a long list reports an error");

    // write-string checks its argument instead of asserting inside the getter.
    TEST(eval_str("(write-string nil)") == NULL, "write-string rejects a non-string");

    // A predicate is arbitrary code: it may collect garbage or mutate the
    // collection being sorted. The elements stay alive either way.
    TEST(strcmp(gl_value_get_string(eval_str(
                    "(set robust-s {5 4 3 2 1}) "
                    "(to-string (sort robust-s (lambda (a b) "
                    "(if (> (len robust-s) 1) (pop robust-s)) (pragma gc-collect) (< a b))))")),
                "{1 2 3 4 5}") == 0,
         "sort survives a predicate that mutates and collects");

    // Marking is iterative, so a deeply nested value survives a collection.
    size_t mark = gl_gc_root_mark();
    gl_value_t *deep = gl_value_make_int(0);
    for (int i = 0; i < 80000; ++i) {
        deep = gl_value_make_cons_raw(deep, gl_value_make_nil());
    }
    gl_gc_push_root(deep);
    gl_gc_collect();

    // Walk back down: each level wraps the previous value in its car.
    size_t levels = 0;
    gl_value_t *cur = deep;
    while (cur->type == GL_VAL_CONS) {
        cur = gl_value_get_cons(cur)->car;
        ++levels;
    }
    TEST(levels == 80000 && gl_value_get_int(cur) == 0,
         "a deeply nested value survives a collection");
    gl_gc_roots_release(mark);
}

// Nested closures whose environments also form a parent chain: tracing used to
// recurse once per environment parent, so 75000 links overflowed the C stack
// during a collection.
void test_deep_closure_chain(void) {
    static const char *const previous = "__test_gc_closure_previous";

    size_t mark = gl_gc_root_mark();
    gl_value_t *closure = gl_value_make_function("base", NULL, NULL, gl_global_env);
    gl_value_t *outer = gl_global_env;

    for (size_t i = 0; i < 75000; ++i) {
        gl_value_t *env = gl_value_make_env(gl_make_env(outer));
        gl_env_bind_param((gl_env_t *)env->val, previous, closure);
        closure = gl_value_make_function("wrap", NULL, NULL, env);
        outer = env;
    }

    // Only the youngest closure is rooted; every older closure is reachable
    // through the chain the collector has to trace.
    gl_gc_push_root(closure);
    gl_gc_collect();

    size_t depth = 0;
    gl_value_t *cur = closure;
    while (cur != NULL && cur->type == GL_VAL_FUNCTION) {
        gl_value_t *env = gl_value_get_function(cur)->closure;
        if (env == NULL || env->type != GL_VAL_ENV) {
            break;
        }
        gl_value_t *older = gl_env_get_var((gl_env_t *)env->val, previous);
        if (older == NULL) {
            break;
        }
        cur = older;
        ++depth;
    }
    TEST(depth == 75000, "a chain of 75000 nested closures survives a forced collection");
    TEST(cur != NULL && cur->type == GL_VAL_FUNCTION &&
             strcmp(gl_value_get_function(cur)->name, "base") == 0,
         "the oldest closure in the chain is still reachable");

    // Dropping the only root frees the whole chain through the sweep, which
    // must not overflow either.
    gl_gc_roots_release(mark);
    gl_gc_collect();
}

void test_audit_fixes(void) {
    // quote returns literals as written, including the elements of arrays.
    eval_str("(defvar quoted-a 1)");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string (quote [quoted-a]))")), "[quoted-a]") == 0,
         "quote keeps array elements unevaluated");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string (quote {quoted-a}))")), "{quoted-a}") == 0,
         "quote keeps vector elements unevaluated");

    // A missing consequent gives nil in every position, as documented.
    TEST(eval_str("(if t)")->type == GL_VAL_NIL, "if without a consequent is nil");
    eval_str("(defun if-tail () (if t))");
    TEST(eval_str("(if-tail)")->type == GL_VAL_NIL,
         "if without a consequent is nil in tail position");

    // Chained comparisons check every neighbouring pair.
    TEST(gl_value_get_bool(eval_str("(< 1 2 3)")) == 1, "chained less-than holds");
    TEST(gl_value_get_bool(eval_str("(< 1 3 2)")) == 0, "chained less-than fails on the last pair");
    TEST(gl_value_get_bool(eval_str("(> 3 2 1)")) == 1, "chained greater-than holds");
    TEST(gl_value_get_bool(eval_str("(> 3 1 2)")) == 0,
         "chained greater-than fails on the last pair");
    TEST(gl_value_get_bool(eval_str("(<= 1 2 2)")) == 1, "chained less-or-equal holds");
    TEST(gl_value_get_bool(eval_str("(>= 2 2 1)")) == 1, "chained greater-or-equal holds");

    // Malformed forms are reported instead of silently returning nil.
    TEST(eval_str("(for)") == NULL, "for without a spec is an error");
    TEST(eval_str("(set late 1 2)") == NULL, "set rejects extra arguments");
    TEST(eval_str("(progn 1 . 2)") == NULL, "progn rejects an improper argument list");
    eval_str("(defmacro proper-macro (x) x)");
    TEST(eval_str("(proper-macro 7 . 99)") == NULL, "Macro rejects an improper argument list");
    eval_str("(defun improper-macro-call () (proper-macro 7 . 99))");
    TEST(eval_str("(improper-macro-call)") == NULL, "Tail macro rejects an improper argument list");
    eval_str("(defun improper-tail-if () (if t . 5))");
    TEST(eval_str("(improper-tail-if)") == NULL, "tail if rejects an improper argument list");
    eval_str("(defun improper-tail-progn () (progn 1 . 2))");
    TEST(eval_str("(improper-tail-progn)") == NULL, "tail progn rejects an improper argument list");
    TEST(eval_str("(defun improper-defun () . 5)") == NULL,
         "defun rejects an improper argument list");
    TEST(eval_str("(defmacro improper-macro () . 5)") == NULL,
         "defmacro rejects an improper argument list");
    TEST(eval_str("(lambda (x . y) x)") == NULL, "lambda rejects an improper parameter list");
    TEST(eval_str("(let ((x 1) . 2) x)") == NULL, "let rejects an improper binding list");
    TEST(eval_str("(let* ((x 1) . 2) x)") == NULL, "let* rejects an improper binding list");
    TEST(eval_str("(set improper-set 1 . 2)") == NULL, "set rejects an improper argument list");
    TEST(eval_str("(set-global improper-set 1 . 2)") == NULL,
         "set-global rejects an improper argument list");
    TEST(eval_str("(defvar improper-var 1 . 2)") == NULL,
         "defvar rejects an improper argument list");
    TEST(eval_str("(defconst improper-constant 1 . 2)") == NULL,
         "defconst rejects an improper argument list");
    TEST(eval_str("(while nil . 2)") == NULL, "while rejects an improper argument list");
    TEST(eval_str("(pragma gc-collect . 2)") == NULL, "pragma rejects an improper argument list");
    TEST(eval_str("(for (x (list 1)) 1 . 2)") == NULL, "for rejects an improper argument list");
    TEST(eval_str("(add-to-list improper-list 1 . 2)") == NULL,
         "add-to-list rejects an improper argument list");

    // The standard library edge cases found by the audit.
    TEST(eval_str("(flatten nil)")->type == GL_VAL_NIL, "flatten of nil is nil");
    TEST(eval_str("(flatten (list (list)))")->type == GL_VAL_NIL, "flatten drops empty lists");
    TEST(gl_value_get_bool(eval_str("(approx= (/ 1.0 0.0) 1)")) == 0,
         "an infinity is not approximately a finite number");
    TEST(gl_value_get_bool(eval_str("(approx= (/ 1.0 0.0) (/ 1.0 0.0))")) == 1,
         "an infinity is approximately itself");
    TEST(gl_value_get_bool(eval_str("(approx= (/ 0.0 0.0) 1)")) == 0,
         "NaN is never approximately equal");
    TEST(gl_value_get_bool(eval_str("(approx= 1 1.0000001)")) == 1,
         "close numbers stay approximately equal");
    TEST(gl_value_get_bool(eval_str("(= (hypot (/ 1.0 0.0) (/ 1.0 0.0)) (/ 1.0 0.0))")) == 1,
         "hypot of infinities is an infinity");
    TEST(gl_value_get_bool(eval_str("(approx= (hypot 3 4) 5.0)")) == 1, "hypot still works");
    TEST(gl_value_get_bool(eval_str("(frac? 0.0000000001)")) == 1,
         "a tiny fraction is still a fraction");
    TEST(gl_value_get_bool(eval_str("(frac? 2.0)")) == 0, "a whole float has no fraction");
    TEST(gl_value_get_bool(eval_str("(approx= (asinh -2) (- (asinh 2)))")) == 1,
         "asinh is odd for negative arguments");
}

void test_parallel_let(void) {
    eval_str("(defvar outer-z 5)");

    // Initializers run in the enclosing scope, so the closure sees the outer
    // binding, not the one the same let is about to create.
    TEST(gl_value_get_int(eval_str("(let ((outer-z 1) (f (lambda () outer-z))) (f))")) == 5,
         "let initializers see the enclosing scope");

    TEST(eval_str("(let ((pl-a 1) (pl-b (+ pl-a 1))) pl-b)") == NULL,
         "let bindings are not visible to each other");
    TEST(gl_value_get_int(eval_str("(let* ((pl-a 1) (pl-b (+ pl-a 1))) pl-b)")) == 2,
         "let* still binds sequentially");

    TEST(gl_value_get_int(
             eval_str("(let ((shadowed 1)) (let ((shadowed 2) (other shadowed)) other))")) == 1,
         "an inner let does not see its own bindings");

    // A parameter shadows the constant t, so it is writable.
    eval_str("(defun writable-t (t) (set t 1) t)");
    TEST(gl_value_get_int(eval_str("(writable-t 5)")) == 1, "a parameter shadows a constant");
    TEST(eval_str("(set-global t 4)") == NULL, "set-global still refuses a constant");
}

void test_long_double_math(void) {
    // The libm calls are the long double ones. How far exp can go depends on
    // the platform - on Apple Silicon long double is a double - so only the
    // round trip is asserted, plus that a large argument yields a number
    // instead of a crash.
    TEST(gl_value_get_bool(eval_str("(approx= (log (exp 100)) 100)")) == 1,
         "exp and log round-trip in long double");
    TEST(eval_str("(number? (exp 1000))") != NULL, "exp of a large argument returns a number");
    TEST(gl_value_get_bool(eval_str("(approx= (sqrt 2) 1.4142135623730951)")) == 1,
         "sqrt keeps long double precision");
    TEST(gl_value_get_bool(eval_str("(approx= (pow 2 10) 1024.0)")) == 1, "pow still works");
    TEST(gl_value_get_bool(eval_str("(approx= (sin 0) 0.0)")) == 1, "sin still works");
    TEST(gl_value_get_bool(eval_str("(approx= (floor -2.5) -3.0)")) == 1, "floor still works");
}

void test_second_audit_fixes(void) {
    // A long list must not cost one C frame per element when parsed syntax is
    // converted into runtime data.
    size_t elements = 50000;
    size_t text_size = elements * 2 + 4;
    char *text = malloc(text_size);
    TEST(text != NULL, "deep list text allocated");
    if (text != NULL) {
        char *p = text;
        *p++ = '(';
        for (size_t i = 0; i < elements; ++i) {
            p += sprintf(p, i + 1 < elements ? "1 " : "1");
        }
        *p++ = ')';
        *p = '\0';

        size_t source_size = strlen(text) + 64;
        char *source = malloc(source_size);
        TEST(source != NULL, "deep list source allocated");
        if (source != NULL) {
            sprintf(source, "(len (read \"%s\"))", text);
            TEST(gl_value_get_int(eval_str(source)) == (int64_t)elements,
                 "a long list converts from syntax without recursion");
            free(source);
        }
        free(text);
    }

    // A failing element of an array literal aborts the literal instead of
    // storing NULL.
    TEST(eval_str("(sort [1 (car 1) 3])") == NULL, "a failing array literal element is an error");

    // A failing &optional default aborts the call instead of unwinding twice.
    eval_str("(defun opt-boom () (undefined-thing))");
    eval_str("(defun opt-f (&optional (opt-x (opt-boom))) 1)");
    TEST(eval_str("(opt-f)") == NULL, "a failing optional default is an error");
    TEST(gl_value_get_int(eval_str("(opt-f 7)")) == 1, "an optional default is skipped when given");
    // The failure propagates through the enclosing form instead of yielding a value.
    TEST(eval_str("(progn (opt-f) 99)") == NULL, "a failing optional default aborts the caller");
    eval_str("(defun opt-r (&optional (opt-x (opt-boom)) &rest opt-r) 1)");
    TEST(eval_str("(opt-r)") == NULL, "a failing optional default before &rest is an error");
    eval_str("(defun opt-2 (opt-a &optional (opt-b 1) (opt-c (opt-boom))) 1)");
    TEST(eval_str("(opt-2 1 2)") == NULL, "a failing later optional default is an error");
    // Defaults see earlier parameters, and a tail call still propagates the error.
    eval_str("(defun opt-e (opt-a &optional (opt-b (+ opt-a 1)) (opt-c (* opt-b 2))) opt-c)");
    TEST(gl_value_get_int(eval_str("(opt-e 5)")) == 12, "optional defaults see earlier parameters");
    eval_str("(defun opt-t () (opt-f))");
    TEST(eval_str("(opt-t)") == NULL, "a failing optional default in a tail call is an error");

    // for walks a snapshot: a body that grows or shrinks the collection neither
    // loops forever nor skips elements.
    eval_str("(defvar for-v (vector 1 2 3 4))");
    eval_str("(for (for-x for-v) (push for-v 9))");
    TEST(gl_value_get_int(eval_str("(len for-v)")) == 8,
         "for ignores elements pushed while running");
    eval_str("(defvar for-w (vector 1 2 3 4))");
    eval_str("(for (for-x for-w) (pop for-w))");
    TEST(gl_value_get_int(eval_str("(len for-w)")) == 0,
         "for visits every original element when popping");

    // A global constant cannot be overwritten through a shadowing local.
    eval_str("(defconst sg-k 1)");
    TEST(eval_str("((lambda (sg-k) (set-global sg-k 5)) 2)") == NULL,
         "set-global refuses a global constant hidden by a local");
    TEST(gl_value_get_int(eval_str("sg-k")) == 1, "the global constant keeps its value");
    eval_str("(defconst dc-k 1)");
    TEST(eval_str("((lambda (dc-k) (defconst dc-k 5)) 2)") == NULL,
         "defconst refuses to redefine a hidden constant");
    TEST(gl_value_get_int(eval_str("dc-k")) == 1, "defconst left the constant unchanged");
    TEST(eval_str("(set-global sg-k 1 2)") == NULL, "set-global rejects extra arguments");

    // function requires a callable, not just a bound name.
    eval_str("(defvar fn-x 5)");
    TEST(eval_str("(function fn-x)") == NULL, "function rejects a plain variable");

    // add-to-list with append keeps an improper tail.
    eval_str("(defvar atl-x (cons 1 2))");
    eval_str("(add-to-list atl-x 9 t)");
    TEST(gl_value_get_int(eval_str("(car atl-x)")) == 1, "add-to-list append keeps the head");
    TEST(gl_value_get_int(eval_str("(car (cdr atl-x))")) == 9, "add-to-list appends the element");
    TEST(gl_value_get_int(eval_str("(cdr (cdr atl-x))")) == 2,
         "add-to-list keeps the improper tail");

    // An improper tail is still an element, so the duplicate scan must see it.
    eval_str("(defvar atl-dup (cons 1 2))");
    TEST(gl_value_compare(eval_str("(add-to-list atl-dup 2 t)"), eval_str("(cons 1 2)")) == 0,
         "add-to-list appends only when the improper tail is not a duplicate");
    TEST(gl_value_get_int(eval_str("(car atl-dup)")) == 1,
         "add-to-list keeps the head when the improper tail duplicates");
    TEST(gl_value_get_int(eval_str("(cdr atl-dup)")) == 2,
         "add-to-list keeps the improper tail when it duplicates");
    eval_str("(defvar atl-dup-head (cons 1 2))");
    TEST(gl_value_compare(eval_str("(add-to-list atl-dup-head 2)"), eval_str("(cons 1 2)")) == 0,
         "add-to-list prepends only when the improper tail is not a duplicate");

    // Reader and math edge cases.
    TEST(strcmp(gl_value_get_string(eval_str("\"a\\\"b\"")), "a\"b") == 0,
         "an escaped quote does not end a string");
    TEST(eval_str("(last nil)")->type == GL_VAL_NIL, "last of nil is nil");
    TEST(gl_value_get_bool(eval_str("(= (tanh 20000) 1.0)")) == 1,
         "tanh saturates instead of returning NaN");
    TEST(gl_value_get_bool(eval_str("(= (tanh -20000) -1.0)")) == 1, "tanh saturates negatively");
    TEST(gl_value_get_bool(eval_str("(= (trunc 10000000000000000000.0) 10000000000000000000.0)")) ==
             1,
         "trunc passes through values too large for an integer");

    // Comparisons are a total order: they agree in both directions and sort is
    // deterministic regardless of the input order.
    TEST(gl_value_get_bool(eval_str("(< (quote a) 1)")) ==
             gl_value_get_bool(eval_str("(> 1 (quote a))")),
         "less-than and mirrored greater-than agree");
    TEST(gl_value_compare(eval_str("(sort (list 3 1 \"b\" (quote a)))"),
                          eval_str("(sort (list \"b\" (quote a) 3 1))")) == 0,
         "sort is deterministic for mixed types");
    TEST(gl_value_compare(eval_str("(sort (list (/ 0.0 0.0) 2 1))"),
                          eval_str("(sort (list 1 2 (/ 0.0 0.0)))")) == 0,
         "sort is deterministic with NaN");
    TEST(gl_value_get_bool(eval_str("(= (/ 0.0 0.0) (/ 0.0 0.0))")) == 0,
         "NaN is not equal to itself");
    TEST(gl_value_get_bool(eval_str("(<= (/ 0.0 0.0) (/ 0.0 0.0))")) == 0,
         "NaN is unordered in <=");
    TEST(gl_value_get_bool(eval_str("(>= 1 (/ 0.0 0.0))")) == 0, "NaN is unordered in >=");
    TEST(gl_value_get_bool(eval_str("(< (list 1 2) (list 1 2 3))")) == 1,
         "a list prefix sorts first");
    TEST(gl_value_get_bool(eval_str("(> (list 1 2 3) (list 1 2))")) == 1,
         "a longer list sorts after its prefix");

    // The stdlib loops no longer call predicates that copy their argument.
    TEST(gl_value_get_int(eval_str("(len (take (range 0 2000) 2000))")) == 2000,
         "take still works");
    TEST(gl_value_get_int(eval_str("(len (drop (range 0 2000) 10))")) == 1990, "drop still works");
    TEST(gl_value_get_int(eval_str("(len (flatten (range 0 2000)))")) == 2000,
         "flatten still works");
    TEST(gl_value_get_int(eval_str("(len (string-pad-left \"x\" 2000))")) == 2000,
         "string-pad-left still works");

    // A long parent chain is traced iteratively: one C frame per environment
    // would overflow the stack here.
    gl_value_t *parent = gl_global_env;
    gl_value_t *env = NULL;
    size_t root_mark = gl_gc_root_mark();
    for (size_t i = 0; i < 100000; ++i) {
        env = gl_value_make_env(gl_make_env(parent));
        parent = env;
    }
    gl_gc_push_root(env);
    gl_gc_collect();
    gl_gc_roots_release(root_mark);
    TEST(1, "GC traces a deep environment chain iteratively");
}

void test_math_audit_fixes(void) {
    // Inverse hyperbolic functions stay accurate for integer, huge and tiny
    // arguments instead of dividing integers or cancelling.
    TEST(gl_value_get_bool(eval_str("(approx= (acoth -2) -0.5493061443340548)")) == 1,
         "acoth of an integer");
    TEST(gl_value_get_bool(eval_str("(approx= (acsch 100) 0.009999833334166664)")) == 1,
         "acsch of an integer");
    TEST(gl_value_get_bool(eval_str("(> (acoth (pow 10.0 300)) 0.0)")) == 1,
         "acoth of a huge number does not round to zero");
    TEST(gl_value_get_bool(eval_str("(= (acoth (/ 1.0 0.0)) 0.0)")) == 1, "acoth of infinity");
    TEST(gl_value_get_bool(eval_str("(= (asinh 0.00000000000000000001) 0.00000000000000000001)")) ==
             1,
         "asinh of a tiny number keeps its digits");
    TEST(gl_value_get_bool(eval_str("(= (atanh 0.00000000000000000001) 0.00000000000000000001)")) ==
             1,
         "atanh of a tiny number keeps its digits");
    // 1e100 is representable even where long double is double, and the huge
    // branch computes log(2x) there.
    TEST(gl_value_get_bool(eval_str("(approx= (acosh (pow 10.0 100)) 230.95165647996452)")) == 1,
         "acosh does not overflow for a huge argument");
    TEST(gl_value_get_bool(eval_str("(approx= (asinh (pow 10.0 100)) 230.95165647996452)")) == 1,
         "asinh does not overflow for a huge argument");

    // A NaN input must neither reach a domain assertion nor the sign-mirroring
    // recursion: every inverse hyperbolic function returns NaN for NaN.
    TEST(gl_value_get_bool(eval_str("(not (= (asinh (/ 0.0 0.0)) (asinh (/ 0.0 0.0))))")) == 1,
         "asinh of NaN is NaN");
    TEST(gl_value_get_bool(eval_str("(not (= (acosh (/ 0.0 0.0)) (acosh (/ 0.0 0.0))))")) == 1,
         "acosh of NaN is NaN");
    TEST(gl_value_get_bool(eval_str("(not (= (atanh (/ 0.0 0.0)) (atanh (/ 0.0 0.0))))")) == 1,
         "atanh of NaN is NaN");
    TEST(gl_value_get_bool(eval_str("(not (= (acoth (/ 0.0 0.0)) (acoth (/ 0.0 0.0))))")) == 1,
         "acoth of NaN is NaN");
    TEST(gl_value_get_bool(eval_str("(not (= (asech (/ 0.0 0.0)) (asech (/ 0.0 0.0))))")) == 1,
         "asech of NaN is NaN");
    TEST(gl_value_get_bool(eval_str("(not (= (acsch (/ 0.0 0.0)) (acsch (/ 0.0 0.0))))")) == 1,
         "acsch of NaN is NaN");

    // The infinities take their limits instead of asserting or overflowing.
    TEST(gl_value_get_bool(eval_str("(= (asinh (/ -1.0 0.0)) (/ -1.0 0.0))")) == 1,
         "asinh of negative infinity is negative infinity");
    TEST(gl_value_get_bool(eval_str("(= (acosh (/ 1.0 0.0)) (/ 1.0 0.0))")) == 1,
         "acosh of positive infinity is positive infinity");
    TEST(gl_value_get_bool(eval_str("(not (= (acosh (/ -1.0 0.0)) (acosh (/ -1.0 0.0))))")) == 1,
         "acosh of negative infinity is NaN");
    TEST(gl_value_get_bool(eval_str("(not (= (atanh (/ 1.0 0.0)) (atanh (/ 1.0 0.0))))")) == 1,
         "atanh of infinity is NaN");
    TEST(gl_value_get_bool(eval_str("(= (asech (/ 1.0 0.0)) 0.0)")) == 1,
         "asech of positive infinity is zero");
    TEST(gl_value_get_bool(eval_str("(= (acsch (/ 1.0 0.0)) 0.0)")) == 1,
         "acsch of positive infinity is zero");

    TEST(gl_value_get_bool(eval_str("(= (rem 5.0 (/ 1.0 0.0)) 5.0)")) == 1,
         "rem with an infinite divisor");
    TEST(gl_value_get_bool(eval_str("(= (mod 5.0 (/ 1.0 0.0)) 5.0)")) == 1,
         "mod with an infinite divisor");
    TEST(gl_value_get_bool(eval_str("(= (coth (/ 1.0 0.0)) 1.0)")) == 1, "coth of infinity");
    TEST(gl_value_get_bool(
             eval_str("(= (hypot (/ 1.0 0.0) (/ 0.0 0.0)) (hypot (/ 0.0 0.0) (/ 1.0 0.0)))")) == 1,
         "hypot of an infinity and NaN does not depend on the order");
    TEST(gl_value_get_bool(eval_str("(= (/ 1.0 (abs -0.0)) (/ 1.0 0.0))")) == 1,
         "abs drops the sign of negative zero");
    TEST(gl_value_get_bool(eval_str("(= (/ 1.0 (abs -5.5)) (/ 1.0 5.5))")) == 1,
         "abs of a negative float");
    TEST(gl_value_get_bool(eval_str("(approx= (string->number (string-repeat \"9\" 5000)) 1.0)")) ==
             0,
         "a huge integer is not approximately one");
    TEST(gl_value_get_bool(eval_str("(approx= 1 1)")) == 1, "approx= still accepts equal values");

    TEST(gl_value_get_bool(eval_str("(= (sinh 0.00000000000000000001) 0.00000000000000000001)")) ==
             1,
         "sinh keeps tiny nonzero arguments");
    TEST(gl_value_get_bool(eval_str("(= (tanh 0.00000000000000000001) 0.00000000000000000001)")) ==
             1,
         "tanh keeps tiny nonzero arguments");
    TEST(gl_value_get_bool(
             eval_str("(= (* (csch 0.00000000000000000001) 0.00000000000000000001) 1.0)")) == 1,
         "csch keeps its tiny finite result");
    TEST(gl_value_get_bool(
             eval_str("(= (* (coth 0.00000000000000000001) 0.00000000000000000001) 1.0)")) == 1,
         "coth keeps its tiny finite result");
    TEST(gl_value_get_bool(eval_str("(= (/ 1.0 (sinh -0.0)) (/ -1.0 0.0))")) == 1,
         "sinh preserves negative zero");
    TEST(gl_value_get_bool(
             eval_str("(= (float 9712212091651463981376) 9712212091651463981376.0)")) == 1,
         "bigint to float rounds like a decimal literal");
    TEST(gl_value_get_bool(eval_str(
             "(not (= (rem (/ 1.0 0.0) (/ 1.0 0.0)) (rem (/ 1.0 0.0) (/ 1.0 0.0))))")) == 1,
         "remainder of two infinities is NaN");
    TEST(gl_value_get_bool(eval_str(
             "(not (= (mod (/ 1.0 0.0) (/ 1.0 0.0)) (mod (/ 1.0 0.0) (/ 1.0 0.0))))")) == 1,
         "modulo of two infinities is NaN");

    // Callables and non-finite floats print as something meaningful.
    TEST(strcmp(gl_value_get_string(eval_str("(to-string car)")), "#<builtin>") == 0,
         "a builtin prints with a tag");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string if)")), "#<special-form>") == 0,
         "a special form prints with a tag");
    TEST(gl_value_get_bool(
             eval_str("(string-starts-with? (to-string (lambda (x) x)) \"#<function\")")) == 1,
         "a function prints with a tag");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string (/ 1.0 0.0))")), "inf") == 0,
         "an infinity prints without a fractional suffix");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string (/ -1.0 0.0))")), "-inf") == 0,
         "a negative infinity prints as -inf");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string (/ 0.0 0.0))")), "nan") == 0,
         "NaN prints as nan");
    TEST(gl_value_get_bool(eval_str("(not (string-ends-with? (to-string (/ 0.0 0.0)) \".0\"))")) ==
             1,
         "NaN prints without a fractional suffix");
}

void test_batch_audit_fixes(void) {
    // An improper list flattens its tail as an atom instead of failing.
    TEST(gl_value_compare(eval_str("(flatten (cons 1 2))"), eval_str("(list 1 2)")) == 0,
         "flatten keeps an improper tail");
    TEST(eval_str("(flatten (list 1 (list 2 3) 4))")->type == GL_VAL_CONS,
         "flatten still descends into nested lists");

    // A macro used in tail position must not retain its expansions: the loop
    // still returns the right value while running in bounded memory.
    eval_str("(defmacro tailstep (n acc) `(tail-loop ,n ,acc))");
    eval_str("(defun tail-loop (n acc) (if (= n 0) acc (tailstep (- n 1) (+ acc 1))))");
    TEST(gl_value_get_int(eval_str("(tail-loop 20000 0)")) == 20000,
         "a macro in a tail loop still counts correctly");

    // Exact integers compare with floats without rounding.
    TEST(gl_value_get_bool(eval_str(
             "(= 1267650600228229401496703205377 1267650600228229401496703205376.0)")) == 0,
         "a bignum is not equal to the float it rounds to");
    TEST(gl_value_get_bool(eval_str(
             "(< 1267650600228229401496703205376.0 1267650600228229401496703205377)")) == 1,
         "a bignum sorts after the float below it");
    TEST(gl_value_get_bool(eval_str("(= 9007199254740993 9007199254740992.0)")) == 0,
         "an int is not equal to the float it rounds to");
    TEST(gl_value_get_bool(eval_str("(= (/ 1.0 0.0) 100000000000000000000)")) == 0,
         "a finite integer is not equal to an infinity");
    TEST(gl_value_get_bool(eval_str("(= 1 1.0)")) == 1, "an int still equals its float");
    TEST(gl_value_get_bool(eval_str("(< -2 -1.5)")) == 1, "negative int and float compare");

    // Anonymous functions are distinguished by identity and opaque values get
    // a stable order, so a comparison is antisymmetric.
    TEST(gl_value_get_bool(eval_str("(= (lambda (x) x) (lambda (x) x))")) == 0,
         "distinct anonymous lambdas are not equal");
    TEST(gl_value_get_bool(eval_str("(let ((a (hash)) (b (hash))) (not (= (< a b) (< b a))))")) ==
             1,
         "map order is antisymmetric");
    TEST(gl_value_get_bool(eval_str(
             "(not (= (< (typeof 1) (typeof \"s\")) (< (typeof \"s\") (typeof 1))))")) == 1,
         "typeid order is antisymmetric");
    TEST(gl_value_get_bool(eval_str("(let ((f (lambda (x) x)) (g (lambda (y) y))) "
                                    "(not (= (< f g) (< g f))))")) == 1,
         "function order is antisymmetric");

    // Improper lists are rejected instead of silently losing their tail.
    TEST(eval_str("(sort (cons 3 2))") == NULL, "sort rejects an improper list");
    TEST(eval_str("(apply + (cons 1 2))") == NULL, "apply rejects an improper list");

    // hash-copy returns an independent map, like every Lisp call does.
    eval_str("(defvar hc (hash))");
    eval_str("(hash-set hc \"a\" (vector 1))");
    eval_str("(defvar hc2 (hash-copy hc))");
    eval_str("(push (hash-get hc2 \"a\") 2)");
    TEST(gl_value_get_int(eval_str("(len (hash-get hc \"a\"))")) == 1,
         "hash-copy does not share the values");

    // A trailing dot is not a float, matching string->number.
    TEST(eval_str("(read \"1.\")")->type == GL_VAL_SYMBOL, "a trailing dot does not make a float");
    TEST(eval_str("(string->number \"1.\")")->type == GL_VAL_NIL,
         "string->number rejects a trailing dot");

    // Underflow to a subnormal is not an overflow error.
    char subnormal[5000];
    size_t at = 0;
    subnormal[at++] = '0';
    subnormal[at++] = '.';
    for (size_t i = 0; i < 4931; ++i) {
        subnormal[at++] = '0';
    }
    subnormal[at++] = '1';
    subnormal[at] = '\0';
    char subnormal_src[5200];
    snprintf(subnormal_src, sizeof(subnormal_src), "(> %s 0.0)", subnormal);
    TEST(eval_str(subnormal_src) != NULL, "a subnormal float literal parses");
}

void test_gc_stress_roots(void) {
    // A collection inside a callback must not free values the runtime holds
    // only in C locals.
    gl_value_t *got = eval_str("(sort (list 3 1 2) (lambda (a b) (pragma gc-collect) (< a b)))");
    TEST(got != NULL && gl_value_compare(got, eval_str("(list 1 2 3)")) == 0,
         "sort survives a collection in its comparator");
    got = eval_str("(map (lambda (x) (pragma gc-collect) (* x 2)) (list 1 2 3))");
    TEST(got != NULL && gl_value_compare(got, eval_str("(list 2 4 6)")) == 0,
         "map survives a collection in its callback");
    got = eval_str("(filter (lambda (x) (pragma gc-collect) (> x 1)) (list 1 2 3))");
    TEST(got != NULL && gl_value_compare(got, eval_str("(list 2 3)")) == 0,
         "filter survives a collection in its predicate");
    got = eval_str("(let ((a (progn (pragma gc-collect) (list 1 2))) "
                   "(b (progn (pragma gc-collect) (list 3)))) (append a b))");
    TEST(got != NULL && gl_value_compare(got, eval_str("(list 1 2 3)")) == 0,
         "let survives a collection between initializers");

    eval_str("(defmacro gc-macro (x) (pragma gc-collect) x)");
    TEST(gl_value_get_int(eval_str("(gc-macro 42)")) == 42,
         "a macro survives a collection while expanding");

    eval_str("(defun gc-opt (&optional (x (progn (pragma gc-collect) 7))) x)");
    TEST(gl_value_get_int(eval_str("(gc-opt)")) == 7, "an optional default survives a collection");

    TEST(eval_str("(for (x (list 1 2 3)) (pragma gc-collect))")->type == GL_VAL_NIL,
         "for survives a collection in its body");
    eval_str("(defvar gc-atl (list 1))");
    TEST(gl_value_compare(eval_str("(add-to-list gc-atl 2)"), eval_str("(list 2 1)")) == 0,
         "add-to-list survives a collection");
}

void test_call_args_pool(void) {
    // A 16-argument call fits one inline frame; a 17-argument call has to take
    // the heap fallback. Both must bind every parameter in order.
    eval_str("(defun pool-args16 (a b c d e f g h i j k l m n o p) "
             "(list a b c d e f g h i j k l m n o p))");
    TEST(gl_value_compare(eval_str("(pool-args16 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16)"),
                          eval_str("(list 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16)")) == 0,
         "a 16-argument call binds its arguments in order");

    eval_str("(defun pool-args17 (a b c d e f g h i j k l m n o p q) "
             "(list a b c d e f g h i j k l m n o p q))");
    TEST(gl_value_compare(eval_str("(pool-args17 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17)"),
                          eval_str("(list 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17)")) == 0,
         "a 17-argument call falls back to the heap path");

    eval_str("(defun pool-rest (&rest xs) xs)");
    TEST(gl_value_compare(eval_str("(pool-rest 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16)"),
                          eval_str("(list 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16)")) == 0,
         "&rest collects 16 pooled arguments");
    TEST(gl_value_get_int(
             eval_str("(len (pool-rest 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17))")) == 17,
         "&rest collects 17 arguments through the heap path");

    // Arguments still evaluate left to right, and a nested call takes its own
    // frame while the outer arguments are still being built.
    eval_str("(defvar pool-order 0)");
    eval_str("(defun pool-next () (set pool-order (+ pool-order 1)) pool-order)");
    eval_str("(defun pool-pair (a b) (list a b))");
    TEST(gl_value_compare(eval_str("(progn (set pool-order 0) "
                                   "(pool-pair (pool-next) (pool-next)))"),
                          eval_str("(list 1 2)")) == 0,
         "pooled arguments are evaluated left to right");
    eval_str("(defun pool-double (x) (* x 2))");
    TEST(gl_value_get_int(eval_str("(pool-double (pool-double (pool-double 1)))")) == 8,
         "nested calls take separate frames");

    // More live frames than the pool holds: the fallback keeps the call correct.
    eval_str("(defun pool-nest (n) (if (= n 0) 0 (pool-double (pool-nest (- n 1)))))");
    TEST(gl_value_get_int(eval_str("(pool-nest 40)")) == 0,
         "a call that outgrows the frame pool still works");

    // A failed argument or body must release its frame, so the next call of
    // another shape still binds the right values.
    eval_str("(defun pool-fail () (undefined-pool-thing))");
    int failed_calls = 0;
    for (int i = 0; i < 8; ++i) {
        if (eval_str("(pool-pair 1 (pool-fail))") == NULL) {
            ++failed_calls;
        }
    }
    TEST(failed_calls == 8, "a failing argument aborts every call");
    TEST(gl_value_compare(eval_str("(pool-pair 3 4)"), eval_str("(list 3 4)")) == 0,
         "a failed argument leaves no stale argument slots");

    eval_str("(defun pool-body-fail (x) (undefined-pool-thing))");
    TEST(eval_str("(pool-body-fail 1)") == NULL, "a failing body reports the call");
    TEST(gl_value_get_int(eval_str("(pool-double 5)")) == 10,
         "a failed body leaves no stale argument slots");

    eval_str("(defun pool-tail (n acc) (if (= n 0) acc (pool-tail (- n 1) (+ acc 1))))");
    TEST(gl_value_get_int(eval_str("(pool-tail 100 0)")) == 100,
         "a tail call reuses the pooled argument path");

    // 200000 calls must stay in bounded memory: the frame pool is fixed and a
    // collection leaves no live values behind.
    eval_str("(defvar pool-count 0)");
    eval_str("(defun pool-inc (x) (+ x 1))");
    eval_str("(pragma gc-collect)");
    int64_t heap_before = gl_value_get_int(eval_str("(pragma gc-allocated)"));
    TEST(gl_value_get_bool(eval_str("(progn (while (< pool-count 200000) "
                                    "(set pool-count (pool-inc pool-count))) "
                                    "(= pool-count 200000))")) == 1,
         "200000 calls count correctly");
    eval_str("(pragma gc-collect)");
    int64_t heap_after = gl_value_get_int(eval_str("(pragma gc-allocated)"));
    TEST(heap_after <= heap_before + 64, "200000 calls do not grow the heap");
}

void test_singletons(void) {
    gl_value_t *nil1 = gl_value_make_nil();
    gl_value_t *nil2 = gl_value_make_nil();
    TEST(nil1 == nil2, "nil is a singleton");

    gl_value_t *t1 = gl_value_make_bool(1);
    gl_value_t *t2 = gl_value_make_bool(1);
    TEST(t1 == t2, "t is a singleton");

    gl_value_t *nil_copy = gl_value_copy(nil1);
    TEST(nil_copy == nil1, "copying nil returns the singleton");

    gl_value_t *t_copy = gl_value_copy(t1);
    TEST(t_copy == t1, "copying t returns the singleton");
}

void test_derived_envs(void) {
    gl_env_t *global = gl_make_global_env();
    gl_env_t *derived = gl_make_env(gl_value_make_env(global));

    TEST(gl_env_get_var(global, "t"), "Global variable access");
    TEST(gl_env_get_fun(global, "defun"), "Global function access");
    TEST(gl_env_get_var(derived, "t"), "Derived variable access");
    TEST(gl_env_get_fun(derived, "defun"), "Derived function access");
    TEST(gl_env_get_var(global, "t")->val, "Global variable value access");
    TEST(gl_env_get_fun(global, "defun")->val, "Global function value access");
    TEST(gl_env_get_var(derived, "t")->val, "Derived variable value access");
    TEST(gl_env_get_fun(derived, "defun")->val, "Derived function value access");

    gl_env_destroy(derived);
}

void test_symbol_hash_lookup(void) {
    gl_location_t loc = {0};
    const char *name = "lookup-perf-target";
    gl_ast_node_t *sym = gl_ast_make_symbol(name, loc);
    gl_ast_node_t *copy = gl_ast_copy(sym);
    uint64_t hash = gl_ast_symbol_hash(sym);

    TEST(hash == gl_hash_str(name), "an AST symbol caches the FNV-1a hash of its name");
    TEST(copy != NULL && gl_ast_symbol_hash(copy) == hash,
         "a copied AST symbol keeps its cached hash");

    // Zero is the "not computed yet" sentinel: the accessor must fill it in.
    copy->symbol_hash = 0;
    TEST(gl_ast_symbol_hash(copy) == hash, "a cleared symbol hash is recomputed on demand");

    gl_ast_node_t *other = gl_ast_make_symbol("lookup-perf-other", loc);
    TEST(gl_ast_symbol_hash(other) != hash, "distinct names cache distinct hashes");

    gl_env_t *global = gl_make_global_env();
    gl_env_t *inner = gl_make_env(gl_value_make_env(global));

    gl_value_t *bound = gl_value_make_int(7);
    gl_env_set_var(inner, name, bound);
    TEST(gl_env_get_var_hashed(inner, name, hash) == bound,
         "hashed variable lookup finds a shadowing local binding");
    TEST(gl_env_get_var_hashed(inner, "lookup-perf-missing", gl_hash_str("lookup-perf-missing")) ==
             NULL,
         "hashed variable lookup reports an unbound name");

    gl_env_set_fun(global, "lookup-perf-fn", gl_value_make_builtin(gl_builtin_add));
    uint64_t fun_hash = gl_hash_str("lookup-perf-fn");
    TEST(gl_env_get_fun_hashed(inner, "lookup-perf-fn", fun_hash) != NULL,
         "hashed function lookup walks to the global frame");

    // A nearer variable shadows an outer function of the same name.
    gl_env_set_var(inner, "lookup-perf-fn", gl_value_make_int(11));
    TEST(gl_env_get_callable_hashed(inner, "lookup-perf-fn", fun_hash) ==
             gl_env_get_var_hashed(inner, "lookup-perf-fn", fun_hash),
         "hashed callable lookup prefers the nearer variable binding");

    gl_ast_destroy(other);
    gl_ast_destroy(copy);
    gl_ast_destroy(sym);
    gl_env_destroy(inner);
    // The parent GL_VAL_ENV owns the global frame and releases it with the heap.
}

void test_array_and_vector_eval(void) {
    gl_value_t *arr = eval_str("[1 (+ 2 3) 6]");
    TEST(arr != NULL, "Eval array not null");
    if (arr == NULL) {
        return;
    }
    TEST(arr->type == GL_VAL_ARRAY, "Eval array type");
    gl_value_array_t *a = gl_value_get_array(arr);
    TEST(a->size == 3, "Array size");
    TEST(gl_value_get_int(a->data[0]) == 1, "Array elem 0");
    TEST(gl_value_get_int(a->data[1]) == 5, "Array elem 1");
    TEST(gl_value_get_int(a->data[2]) == 6, "Array elem 2");

    gl_value_t *vec = eval_str("{10 (* 2 3) 30}");
    TEST(vec != NULL, "Eval vector not null");
    if (vec == NULL) {
        return;
    }
    TEST(vec->type == GL_VAL_VECTOR, "Eval vector type");
    gl_value_vector_t *v = gl_value_get_vector(vec);
    TEST(v->size == 3, "Vector size");
    TEST(gl_value_get_int(*gl_value_vector_at(v, 0)) == 10, "Vector elem 0");
    TEST(gl_value_get_int(*gl_value_vector_at(v, 1)) == 6, "Vector elem 1");
    TEST(gl_value_get_int(*gl_value_vector_at(v, 2)) == 30, "Vector elem 2");
}

void test_array_vector_predicates(void) {
    gl_value_t *r1 = eval_str("(array? [1 2 3])");
    TEST(gl_value_get_bool(r1) == 1, "array? on array");

    gl_value_t *r2 = eval_str("(array? {1 2 3})");
    TEST(gl_value_get_bool(r2) == 0, "array? on vector");

    gl_value_t *r3 = eval_str("(vector? {1 2 3})");
    TEST(gl_value_get_bool(r3) == 1, "vector? on vector");

    gl_value_t *r4 = eval_str("(vector? [1 2 3])");
    TEST(gl_value_get_bool(r4) == 0, "vector? on array");
}

void test_array_vector_constructors(void) {
    gl_value_t *arr = eval_str("(array 10 20 30)");
    TEST(arr->type == GL_VAL_ARRAY, "(array ...) creates array");
    gl_value_array_t *a = gl_value_get_array(arr);
    TEST(a->size == 3, "Array constructor size");
    TEST(gl_value_get_int(a->data[1]) == 20, "Array constructor elem 1");

    gl_value_t *vec = eval_str("(vector 100 200)");
    TEST(vec->type == GL_VAL_VECTOR, "(vector ...) creates vector");
    gl_value_vector_t *v = gl_value_get_vector(vec);
    TEST(v->size == 2, "Vector constructor size");
    TEST(gl_value_get_int(*gl_value_vector_at(v, 0)) == 100, "Vector constructor elem 0");
}

void test_array_vector_operations(void) {
    // len
    gl_value_t *l1 = eval_str("(len [1 2 3 4 5])");
    TEST(gl_value_get_int(l1) == 5, "len array");

    gl_value_t *l2 = eval_str("(len {1 2 3})");
    TEST(gl_value_get_int(l2) == 3, "len vector");

    // get
    gl_value_t *g1 = eval_str("(get [10 20 30] 1)");
    TEST(gl_value_get_int(g1) == 20, "get array");

    gl_value_t *g2 = eval_str("(get {10 20 30} 2)");
    TEST(gl_value_get_int(g2) == 30, "get vector");

    // set-at on array
    eval_str("(set a [1 2 3])");
    eval_str("(set-at a 1 99)");
    gl_value_t *elem_a = eval_str("(get a 1)");
    TEST(gl_value_get_int(elem_a) == 99, "set-at array");

    // set-at on vector
    eval_str("(set v {10 20 30})");
    eval_str("(set-at v 0 42)");
    gl_value_t *elem_v = eval_str("(get v 0)");
    TEST(gl_value_get_int(elem_v) == 42, "set-at vector");

    // push on vector
    eval_str("(push v 40 50)");
    gl_value_t *v_len = eval_str("(len v)");
    TEST(gl_value_get_int(v_len) == 5, "push increased vector len");
    gl_value_t *v_last = eval_str("(get v 4)");
    TEST(gl_value_get_int(v_last) == 50, "push added elements");

    // pop on vector
    gl_value_t *popped = eval_str("(pop v)");
    TEST(gl_value_get_int(popped) == 50, "pop returns popped element");
    gl_value_t *v_len_after_pop = eval_str("(len v)");
    TEST(gl_value_get_int(v_len_after_pop) == 4, "pop decreased vector len");
}

void test_array_vector_comparison(void) {
    gl_value_t *eq1 = eval_str("(= [1 2 3] [1 2 3])");
    TEST(gl_value_get_bool(eq1) == 1, "Array equality");

    gl_value_t *eq2 = eval_str("(= [1 2 3] [1 2 4])");
    TEST(gl_value_get_bool(eq2) == 0, "Array inequality");

    gl_value_t *eq3 = eval_str("(= {1 2 3} {1 2 3})");
    TEST(gl_value_get_bool(eq3) == 1, "Vector equality");

    gl_value_t *eq4 = eval_str("(= {1 2 3} {1 2 4})");
    TEST(gl_value_get_bool(eq4) == 0, "Vector inequality");

    gl_value_t *eq5 = eval_str("(= [1 2] {1 2})");
    TEST(gl_value_get_bool(eq5) == 0, "Array and vector not equal");
}

void test_array_vector_gc(void) {
    eval_str("(progn (set gcv {1 2 3}) (set gca [4 5 6]) (pragma gc-collect))");
    gl_value_t *v = eval_str("gcv");
    TEST(v->type == GL_VAL_VECTOR, "Vector survives GC");
    TEST(gl_value_get_vector(v)->size == 3, "Vector size after GC");

    gl_value_t *a = eval_str("gca");
    TEST(a->type == GL_VAL_ARRAY, "Array survives GC");
    TEST(gl_value_get_array(a)->size == 3, "Array size after GC");
}

void test_hashmap(void) {
    gl_value_t *empty = eval_str("(hash)");
    TEST(empty->type == GL_VAL_HASHMAP, "hash creates a hashmap");
    TEST(gl_value_get_hashmap(empty)->size == 0, "New hashmap is empty");
    TEST(gl_value_get_int(eval_str("(len (hash))")) == 0, "Empty hashmap len");

    eval_str("(set hm (hash))");
    eval_str("(hash-set hm \"name\" \"glisp\")");
    TEST(strcmp(gl_value_get_string(eval_str("(hash-get hm \"name\")")), "glisp") == 0,
         "get returns stored value");
    TEST(gl_value_get_int(eval_str("(len hm)")) == 1, "len after set");

    TEST(eval_str("(hash-get hm \"missing\")")->type == GL_VAL_NIL, "get missing key is nil");
    TEST(gl_value_get_int(eval_str("(hash-get hm \"missing\" 7)")) == 7, "get default value");

    TEST(gl_value_get_bool(eval_str("(hash-has? hm \"name\")")) == 1, "has? on present key");
    TEST(gl_value_get_bool(eval_str("(hash-has? hm \"missing\")")) == 0, "has? on missing key");

    eval_str("(hash-set hm \"name\" \"other\")");
    TEST(strcmp(gl_value_get_string(eval_str("(hash-get hm \"name\")")), "other") == 0,
         "set replaces existing key");
    TEST(gl_value_get_int(eval_str("(len hm)")) == 1, "len after replacement");

    TEST(gl_value_get_bool(eval_str("(hash-delete hm \"name\")")) == 1, "delete returns t");
    TEST(gl_value_get_bool(eval_str("(hash-delete hm \"name\")")) == 0, "delete of missing key");
    TEST(gl_value_get_int(eval_str("(len hm)")) == 0, "len after delete");

    TEST(gl_value_get_int(eval_str("(let ((m (hash))) (hash-set m \"a\" 1) (hash-set m \"b\" 2) "
                                   "(len (hash-keys m)))")) == 2,
         "keys length");

    TEST(gl_value_get_int(eval_str("(let ((m (hash))) (hash-set m \"a\" 1) "
                                   "(hash-get m \"a\"))")) == 1,
         "hashmap in let binding");

    eval_str("(set gc-hm (hash))");
    eval_str("(hash-set gc-hm \"k\" (list 1 2 3))");
    eval_str("(pragma gc-collect)");
    gl_value_t *gc_hm = eval_str("gc-hm");
    TEST(gc_hm->type == GL_VAL_HASHMAP, "Hashmap survives GC");
    TEST(gl_value_get_int(eval_str("(len gc-hm)")) == 1, "Hashmap len after GC");
    TEST(gl_value_get_int(eval_str("(car (hash-get gc-hm \"k\"))")) == 1,
         "Hashmap contents after GC");
}

void test_name_suggestions(void) {
    gl_env_t *global = (gl_env_t *)gl_global_env->val;

    char *suggestion = gl_env_suggest_name(global, "lenght");
    TEST(suggestion != NULL && strcmp(suggestion, "length") == 0, "suggests length for lenght");
    free(suggestion);

    suggestion = gl_env_suggest_name(global, "printn");
    TEST(suggestion != NULL && strcmp(suggestion, "print") == 0, "suggests print for printn");
    free(suggestion);

    suggestion = gl_env_suggest_name(global, "cont");
    TEST(suggestion != NULL && strcmp(suggestion, "cond") == 0, "suggests cond for cont");
    free(suggestion);

    suggestion = gl_env_suggest_name(global, "zzz");
    TEST(suggestion == NULL, "no suggestion for a name that is far from everything");
    free(suggestion);

    suggestion = gl_env_suggest_name(global, "qqqqq");
    TEST(suggestion == NULL, "no suggestion for a name with nothing close");
    free(suggestion);

    // The search crosses frames: a local binding is suggested from an inner one.
    gl_env_t *inner = gl_make_env(gl_global_env);
    gl_env_set_var(inner, "local-counter", gl_value_make_int(1));
    suggestion = gl_env_suggest_name(inner, "local-counterr");
    TEST(suggestion != NULL && strcmp(suggestion, "local-counter") == 0,
         "suggests a binding from an enclosing frame");
    free(suggestion);
    gl_env_destroy(inner);
}

void test_std_integer_math(void) {
    TEST(gl_value_get_int(eval_str("(mod 10 3)")) == 1, "mod of positive numbers");
    TEST(gl_value_get_int(eval_str("(mod -10 3)")) == 2, "mod follows the divisor sign");
    TEST(gl_value_get_int(eval_str("(mod 10 -3)")) == -2, "mod with a negative divisor");
    TEST(gl_value_get_int(eval_str("(mod -10 -3)")) == -1, "mod of two negatives");
    TEST(gl_value_get_bool(eval_str("(int? (mod 10 3))")) == 1, "mod of ints stays an int");

    TEST(gl_value_get_int(eval_str("(rem 10 3)")) == 1, "rem of positive numbers");
    TEST(gl_value_get_int(eval_str("(rem -10 3)")) == -1, "rem follows the dividend sign");
    TEST(gl_value_get_int(eval_str("(rem 10 -3)")) == 1, "rem with a negative divisor");
    TEST(gl_value_get_bool(eval_str("(int? (rem 10 3))")) == 1, "rem of ints stays an int");

    TEST(gl_value_get_bool(eval_str("(approx= (mod 5.5 2) 1.5)")) == 1, "mod of floats");
    TEST(gl_value_get_bool(eval_str("(approx= (rem -5.5 2) -1.5)")) == 1, "rem of floats");
}

static int __gl_has_text(gl_value_t *val, const char *expected) {
    char *text = gl_value_to_string(val);
    int same = text != NULL && strcmp(text, expected) == 0;
    free(text);
    return same;
}

void test_arithmetic_builtins(void) {
    TEST(gl_value_get_int(eval_str("(% 10 3)")) == 1, "modulo of positive numbers");
    TEST(gl_value_get_int(eval_str("(% -10 3)")) == -1, "modulo keeps the dividend sign");
    TEST(gl_value_get_int(eval_str("(int 2.9)")) == 2, "int truncates toward zero");
    TEST(gl_value_get_int(eval_str("(int -2.9)")) == -2, "int truncates negatives toward zero");
    TEST(gl_value_get_int(eval_str("(int 7)")) == 7, "int of an int is unchanged");
    TEST(gl_value_get_bool(eval_str("(approx= (float 2) 2.0)")) == 1, "float widens an int");
    TEST(gl_value_get_int(eval_str("(+ 1 2 3 4)")) == 10, "addition of several arguments");
    TEST(gl_value_get_int(eval_str("(- 10 3 2)")) == 5, "left associative subtraction");
    TEST(gl_value_get_int(eval_str("(/ 7 2)")) == 3, "integer division truncates");
    TEST(eval_expr("(/ 1 0)") == NULL, "division by integer zero is an error");
    TEST(eval_expr("(% 1 0)") == NULL, "modulo by zero is an error");
    TEST(__gl_has_text(eval_expr("(+ 9223372036854775807 1)"), "9223372036854775808"),
         "addition overflow promotes to a bignum");
    TEST(__gl_has_text(eval_expr("(- 0 9223372036854775807 2)"), "-9223372036854775809"),
         "subtraction overflow promotes to a bignum");
    TEST(__gl_has_text(eval_expr("(* 9223372036854775807 2)"), "18446744073709551614"),
         "multiplication overflow promotes to a bignum");
    TEST(__gl_has_text(eval_expr("(- (- 0 9223372036854775807 1))"), "9223372036854775808"),
         "negation overflow promotes to a bignum");
    TEST(__gl_has_text(eval_expr("(/ (- 0 9223372036854775807 1) -1)"), "9223372036854775808"),
         "division overflow promotes to a bignum");
    TEST(gl_value_get_int(eval_expr("(% (- 0 9223372036854775807 1) -1)")) == 0,
         "remainder of the minimum int by -1 is zero");
    TEST(eval_expr("(int (* 1.0 10000000000.0 1000000000000.0))") == NULL,
         "int conversion overflow is an error");
    TEST(eval_expr("(int (/ 0.0 0.0))") == NULL, "int conversion of NaN is an error");
    TEST(gl_value_get_int(eval_str("(+ 9223372036854775806 1)")) == INT64_MAX,
         "addition up to the limit stays exact");
}

void test_bignum_arithmetic(void) {
    TEST(__gl_has_text(eval_str("(* 99999999999999999999 99999999999999999999)"),
                       "9999999999999999999800000000000000000001"),
         "big multiplication is exact");
    TEST(__gl_has_text(eval_str("(/ 100000000000000000000 3)"), "33333333333333333333"),
         "big division is exact");
    TEST(gl_value_get_int(eval_str("(% 100000000000000000000 7)")) == 2, "big remainder is exact");
    TEST(gl_value_get_int(eval_str("(% -100000000000000000000 7)")) == -2,
         "big remainder keeps the dividend sign");
    TEST(__gl_has_text(eval_str("(- 0 9223372036854775808)"), "-9223372036854775808"),
         "a bignum result that fits is reduced to int");
    TEST(gl_value_get_int(eval_str("(- 9223372036854775808 9223372036854775807)")) == 1,
         "mixed bignum and int subtraction");
    TEST(gl_value_get_bool(eval_str("(= 4294967296 0)")) == 0,
         "equality does not truncate integers to 32 bits");
    TEST(gl_value_get_bool(eval_str("(< 4294967296 4294967297)")) == 1,
         "comparison does not truncate integers to 32 bits");
    TEST(gl_value_get_bool(eval_str("(> 9223372036854775808 9223372036854775807)")) == 1,
         "bignum compares above the int64 limit");
    TEST(gl_value_get_bool(eval_str("(< -9223372036854775809 -9223372036854775808)")) == 1,
         "negative bignum compares below the int64 limit");
    TEST(gl_value_get_bool(
             eval_str("(approx= (float 9223372036854775808) 9223372036854775808.0)")) == 1,
         "float conversion accepts bignums");
    TEST(eval_expr("(int 9223372036854775808)") == NULL,
         "int conversion rejects an out-of-range bignum");
    TEST(__gl_has_text(
             eval_str("(factorial 100)"),
             "933262154439441526816992388562667004907159682643816214685929638952175999932299"
             "15608941463976156518286253697920827223758251185210916864000000000000000000000000"),
         "factorial of 100 is exact");
    TEST(__gl_has_text(eval_str("(typeof (factorial 100))"), "bignum"),
         "a large factorial has the bignum type");
    TEST(gl_value_get_bool(eval_str("(int? (factorial 100))")) == 1,
         "bignums satisfy the integer predicate");
    TEST(gl_value_get_bool(eval_str("(bignum? 1)")) == 0, "small integers are not bignums");
    TEST(gl_value_get_int(eval_str("(mod (factorial 50) 97)")) == 65,
         "floored mod keeps bignum precision");
    TEST(gl_value_get_int(eval_str("(rem (factorial 50) 97)")) == 65,
         "remainder keeps bignum precision");
    TEST(gl_value_get_int(eval_str("(gcd (factorial 100) (- (factorial 100) 1))")) == 1,
         "gcd handles bignums");
    TEST(gl_value_get_bool(eval_str("(= (gcd (factorial 30) (factorial 29)) (factorial 29))")) == 1,
         "gcd of bignums does not overflow");
    TEST(gl_value_get_bool(eval_str("(= (lcm (factorial 30) (factorial 29)) (factorial 30))")) == 1,
         "lcm of bignums does not overflow");
    TEST(__gl_has_text(
             eval_str("(lcm 100000000000000000000000000000 40000000000000000000000000000)"),
             "200000000000000000000000000000"),
         "lcm of large integers stays exact");
    TEST(__gl_has_text(eval_str("(factorial 30)"), "265252859812191058636308480000000"),
         "factorial of 30 is an exact bignum");
    TEST(gl_value_get_bool(eval_str("(= (min 340282366920938463463374607431768211456 5) 5)")) == 1,
         "min compares a bignum exactly");
    TEST(gl_value_get_bool(eval_str("(= (max 340282366920938463463374607431768211456 5) "
                                    "340282366920938463463374607431768211456)")) == 1,
         "max returns the bignum above the int range");
    TEST(gl_value_get_bool(eval_str("(= (min (- 0 340282366920938463463374607431768211456) 5) "
                                    "(- 0 340282366920938463463374607431768211456))")) == 1,
         "min keeps the negative bignum");
    TEST(__gl_has_text(eval_str("(string->number \"9223372036854775808\")"), "9223372036854775808"),
         "string->number produces bignums");
    TEST(__gl_has_text(eval_str("(string->number \"-9223372036854775809\")"),
                       "-9223372036854775809"),
         "string->number accepts negative bignums");
}

void test_comparison_builtins(void) {
    TEST(gl_value_get_bool(eval_str("(> 3 2)")) == 1, "greater than");
    TEST(gl_value_get_bool(eval_str("(> 2 3)")) == 0, "greater than is false");
    TEST(gl_value_get_bool(eval_str("(>= 3 3)")) == 1, "greater or equal");
    TEST(gl_value_get_bool(eval_str("(<= 2 3)")) == 1, "less or equal");
    TEST(gl_value_get_bool(eval_str("(<= 3 2)")) == 0, "less or equal is false");
    TEST(gl_value_get_bool(eval_str("(< 1 1.5)")) == 1, "mixed int and float compare");
    TEST(gl_value_get_bool(eval_str("(< \"abc\" \"abd\")")) == 1, "strings compare by content");
    TEST(gl_value_get_bool(eval_str("(= 'a 'a)")) == 1, "symbols compare by name");
    TEST(gl_value_get_bool(eval_str("(= 1 1.0)")) == 1, "int and float compare numerically");
}

void test_sequence_aliases(void) {
    TEST(gl_value_get_int(eval_str("(length (list 1 2 3))")) == 3, "length alias");
    TEST(gl_value_get_int(eval_str("(nth (list 10 20) 1)")) == 20, "nth alias");
    TEST(gl_value_get_int(eval_str("(aref [10 20] 1)")) == 20, "aref alias");
    TEST(gl_value_get_int(eval_str("(aset [1 2] 0 9)")) == 9, "aset returns the new value");
    TEST(gl_value_get_int(eval_str("(let ((v [1 2])) (aset v 0 9) (get v 0))")) == 9,
         "aset mutates in place");
    TEST(gl_value_get_int(eval_str("(len (vector-push {1} 2 3))")) == 3, "vector-push alias");
    TEST(gl_value_get_int(eval_str("(vector-pop {1 2})")) == 2, "vector-pop alias");
}

void test_math_builtins(void) {
    TEST(gl_value_get_bool(eval_str("(approx= (sqrt 9) 3.0)")) == 1, "sqrt");
    TEST(gl_value_get_bool(eval_str("(approx= (pow 2 10) 1024.0)")) == 1, "pow");
    TEST(gl_value_get_bool(eval_str("(approx= (exp 0) 1.0)")) == 1, "exp of zero");
    TEST(gl_value_get_bool(eval_str("(approx= (exp2 10) 1024.0)")) == 1, "exp2");
    TEST(gl_value_get_bool(eval_str("(approx= (log 1) 0.0)")) == 1, "log of one");
    TEST(gl_value_get_bool(eval_str("(approx= (log2 8) 3.0)")) == 1, "log2");
    TEST(gl_value_get_bool(eval_str("(approx= (floor 2.7) 2.0)")) == 1, "floor");
    TEST(gl_value_get_bool(eval_str("(approx= (floor -2.5) -3.0)")) == 1, "floor of a negative");
    TEST(gl_value_get_bool(eval_str("(approx= (ceil 2.1) 3.0)")) == 1, "ceil");
    TEST(gl_value_get_bool(eval_str("(approx= (ceil -2.5) -2.0)")) == 1, "ceil of a negative");
    TEST(gl_value_get_bool(eval_str("(approx= (round 2.5) 3.0)")) == 1,
         "round half away from zero");
    TEST(gl_value_get_bool(eval_str("(approx= (round -2.5) -3.0)")) == 1, "round a negative half");
    TEST(gl_value_get_bool(eval_str("(approx= (sin 0) 0.0)")) == 1, "sin of zero");
    TEST(gl_value_get_bool(eval_str("(approx= (cos 0) 1.0)")) == 1, "cos of zero");
    TEST(gl_value_get_bool(eval_str("(approx= (atan2 1 1) (/ PI 4))")) == 1, "atan2");
    TEST(gl_value_get_bool(eval_str("(approx= (fma 2 3 4) 10.0)")) == 1, "fma");
    TEST(gl_value_get_bool(eval_str("(approx= (copysign 3 -1) -3.0)")) == 1, "copysign");
    TEST(gl_value_get_bool(eval_str("(approx= (copysign -3 1) 3.0)")) == 1,
         "copysign of a negative");
}

void test_bitwise_builtins(void) {
    TEST(gl_value_get_int(eval_str("(logand 12 10)")) == 8, "logand");
    TEST(gl_value_get_int(eval_str("(logior 12 10)")) == 14, "logior");
    TEST(gl_value_get_int(eval_str("(logxor 12 10)")) == 6, "logxor");
    TEST(gl_value_get_int(eval_str("(lognot 0)")) == -1, "lognot of zero");
    TEST(gl_value_get_bool(eval_str("(= (lognot (lognot 5)) 5)")) == 1, "double lognot");
}

void test_std_iteration(void) {
    eval_str("(set each-sum 0)");
    eval_str("(each (lambda (x) (set each-sum (+ each-sum x))) (list 1 2 3 4))");
    TEST(gl_value_get_int(eval_str("each-sum")) == 10, "each visits every element");
    TEST(eval_str("(each (lambda (x) x) (list 1))")->type == GL_VAL_NIL, "each returns nil");

    eval_str("(set each-vec 0)");
    eval_str("(each (lambda (x) (set each-vec (+ each-vec x))) {1 2 3})");
    TEST(gl_value_get_int(eval_str("each-vec")) == 6, "each over a vector");

    eval_str("(set each-str 0)");
    eval_str("(each (lambda (c) (set each-str (+ each-str 1))) \"abc\")");
    TEST(gl_value_get_int(eval_str("each-str")) == 3, "each over a string");

    TEST(gl_value_get_int(eval_str("(reduce (lambda (a b) (+ a b)) [1 2 3] 10)")) == 16,
         "reduce over an array with an initial value");
    TEST(gl_value_get_int(eval_str("(len (map 1+ (range 0 4)))")) == 4,
         "map over a generated list");
}

void test_std_math_functions(void) {
    TEST(gl_value_get_int(eval_str("(factorial 5)")) == 120, "factorial");
    TEST(gl_value_get_int(eval_str("(factorial 0)")) == 1, "factorial of zero");
    TEST(gl_value_get_int(eval_str("(gcd 12 18)")) == 6, "gcd");
    TEST(gl_value_get_int(eval_str("(lcm 4 6)")) == 12, "lcm");
    TEST(gl_value_get_int(eval_str("(lcm 0 5)")) == 0, "lcm with zero");
    TEST(gl_value_get_bool(eval_str("(approx= (hypot 3 4) 5.0)")) == 1, "hypot");
    TEST(gl_value_get_bool(eval_str("(approx= (lerp 0 10 0.5) 5.0)")) == 1, "lerp");
    TEST(gl_value_get_bool(eval_str("(approx= (trunc 2.9) 2.0)")) == 1, "trunc");
    TEST(gl_value_get_bool(eval_str("(approx= (trunc -2.9) -2.0)")) == 1, "trunc of a negative");
    TEST(gl_value_get_int(eval_str("(signum -5)")) == -1, "signum of a negative");
    TEST(gl_value_get_int(eval_str("(signum 0)")) == 0, "signum of zero");
    TEST(gl_value_get_int(eval_str("(signum 5)")) == 1, "signum of a positive");
    TEST(gl_value_get_bool(eval_str("(approx= (deg->rad 180) PI)")) == 1, "degrees to radians");
    TEST(gl_value_get_bool(eval_str("(approx= (rad->deg PI) 180.0)")) == 1, "radians to degrees");
    TEST(gl_value_get_bool(eval_str("(approx= (cbrt 27) 3.0)")) == 1, "cube root");
    TEST(gl_value_get_bool(eval_str("(approx= (cbrt -8) -2.0)")) == 1, "cube root of a negative");

    TEST(gl_value_get_bool(eval_str("(approx= (tan 0) 0.0)")) == 1, "tan");
    TEST(gl_value_get_bool(eval_str("(approx= (cot (/ PI 4)) 1.0)")) == 1, "cot");
    TEST(gl_value_get_bool(eval_str("(approx= (sec 0) 1.0)")) == 1, "sec");
    TEST(gl_value_get_bool(eval_str("(approx= (csc (/ PI 2)) 1.0)")) == 1, "csc");
    TEST(gl_value_get_bool(eval_str("(approx= (asin 1) (/ PI 2))")) == 1, "asin");
    TEST(gl_value_get_bool(eval_str("(approx= (acos 1) 0.0)")) == 1, "acos of one");
    TEST(gl_value_get_bool(eval_str("(approx= (atan 1) (/ PI 4))")) == 1, "atan");
    TEST(gl_value_get_bool(eval_str("(approx= (acot 1) (/ PI 4))")) == 1, "acot");
    TEST(gl_value_get_bool(eval_str("(approx= (asec 1) 0.0)")) == 1, "asec of one");
    TEST(gl_value_get_bool(eval_str("(approx= (acsc 1) (/ PI 2))")) == 1, "acsc of one");

    TEST(gl_value_get_bool(eval_str("(approx= (sinh 0) 0.0)")) == 1, "sinh of zero");
    TEST(gl_value_get_bool(eval_str("(approx= (cosh 0) 1.0)")) == 1, "cosh of zero");
    TEST(gl_value_get_bool(eval_str("(approx= (tanh 0) 0.0)")) == 1, "tanh of zero");
    TEST(gl_value_get_bool(eval_str("(approx= (coth 1) (/ 1.0 (tanh 1)))")) == 1, "coth");
    TEST(gl_value_get_bool(eval_str("(approx= (sech 0) 1.0)")) == 1, "sech of zero");
    TEST(gl_value_get_bool(eval_str("(approx= (csch 1) (/ 1.0 (sinh 1)))")) == 1, "csch");
    TEST(gl_value_get_bool(eval_str("(approx= (asinh 0) 0.0)")) == 1, "asinh of zero");
    TEST(gl_value_get_bool(eval_str("(approx= (acosh 1) 0.0)")) == 1, "acosh of one");
    TEST(gl_value_get_bool(eval_str("(approx= (atanh 0.5) (* 0.5 (log 3)))")) == 1, "atanh");
    TEST(gl_value_get_bool(eval_str("(approx= (acoth 2) (atanh (/ 1.0 2)))")) == 1, "acoth");
    TEST(gl_value_get_bool(eval_str("(approx= (asech 1) 0.0)")) == 1, "asech of one");
    TEST(gl_value_get_bool(eval_str("(approx= (acsch 1) (asinh 1))")) == 1, "acsch");

    TEST(gl_value_get_bool(eval_str("(frac? 2.5)")) == 1, "frac? of a fractional value");
    TEST(gl_value_get_bool(eval_str("(frac? 2.0)")) == 0, "frac? of a whole float");
    TEST(gl_value_get_bool(eval_str("(frac? 2)")) == 0, "frac? of an int");
    TEST(gl_value_get_bool(eval_str("(natural? 0)")) == 1, "natural? of zero");
    TEST(gl_value_get_bool(eval_str("(natural? -1)")) == 0, "natural? of a negative");
    TEST(gl_value_get_bool(eval_str("(natural? 2.5)")) == 0, "natural? of a fraction");

    TEST(gl_value_get_int(eval_str("(min 3 5)")) == 3, "min");
    TEST(gl_value_get_int(eval_str("(max 3 5)")) == 5, "max");
    TEST(gl_value_get_int(eval_str("(min 3)")) == 3, "min of one argument");
    TEST(gl_value_get_int(eval_str("(max 3)")) == 3, "max of one argument");
    TEST(gl_value_get_int(eval_str("(min 5 2 8 1 9)")) == 1, "min of many arguments");
    TEST(gl_value_get_int(eval_str("(max 5 2 8 3 9)")) == 9, "max of many arguments");
    TEST(gl_value_get_int(eval_str("(max -5 -2 -9)")) == -2, "max of negative arguments");
    TEST(gl_value_get_float(eval_str("(min 2 1.5)")) == 1.5, "min mixes int and float");
    TEST(eval_expr("(min)") == NULL, "min requires an argument");
    TEST(gl_value_get_int(eval_str("(clamp 10 0 5)")) == 5, "clamp above the range");
    TEST(gl_value_get_int(eval_str("(clamp -1 0 5)")) == 0, "clamp below the range");
    TEST(gl_value_get_int(eval_str("(clamp 3 0 5)")) == 3, "clamp inside the range");
    TEST(gl_value_get_int(eval_str("(1+ 41)")) == 42, "1+");
    TEST(gl_value_get_int(eval_str("(1- 43)")) == 42, "1-");
    TEST(gl_value_get_bool(eval_str("(even? 4)")) == 1, "even?");
    TEST(gl_value_get_bool(eval_str("(odd? 4)")) == 0, "odd? of an even number");
    TEST(gl_value_get_bool(eval_str("(approx= (abs -7) 7)")) == 1, "abs of a negative");
}

void test_std_predicates(void) {
    TEST(gl_value_get_bool(eval_str("(instanceof? int-t 5)")) == 1, "instanceof? match");
    TEST(gl_value_get_bool(eval_str("(instanceof? string-t 5)")) == 0, "instanceof? mismatch");
    TEST(gl_value_get_bool(eval_str("(int? 5)")) == 1, "int?");
    TEST(gl_value_get_bool(eval_str("(int? 5.0)")) == 0, "int? of a float");
    TEST(gl_value_get_bool(eval_str("(float? 5.0)")) == 1, "float?");
    TEST(gl_value_get_bool(eval_str("(number? 5.0)")) == 1, "number? of a float");
    TEST(gl_value_get_bool(eval_str("(string? \"x\")")) == 1, "string?");
    TEST(gl_value_get_bool(eval_str("(symbol? 'x)")) == 1, "symbol?");
    TEST(gl_value_get_bool(eval_str("(nil? nil)")) == 1, "nil?");
    TEST(gl_value_get_bool(eval_str("(function? car)")) == 1, "function? of a builtin");
    TEST(gl_value_get_bool(eval_str("(function? (lambda (x) x))")) == 1, "function? of a lambda");
    TEST(gl_value_get_bool(eval_str("(list? (list 1))")) == 1, "list?");
    TEST(gl_value_get_bool(eval_str("(array? [1])")) == 1, "array?");
    TEST(gl_value_get_bool(eval_str("(vector? {1})")) == 1, "vector?");
    TEST(gl_value_get_bool(eval_str("(hash? (hash))")) == 1, "hash?");
    TEST(gl_value_get_bool(eval_str("(collection? {1})")) == 1, "collection?");
    TEST(gl_value_get_bool(eval_str("(collection? 1)")) == 0, "collection? of an int");
    TEST(gl_value_get_bool(eval_str("(file? *stdout*)")) == 1, "file?");
    TEST(gl_value_get_bool(eval_str("(type= 1 2)")) == 1, "type= of same-typed values");
    TEST(gl_value_get_bool(eval_str("(type= 1 \"a\")")) == 0, "type= of different types");
    TEST(gl_value_get_bool(eval_str("(type= int-t float-t)")) == 1,
         "type= compares the type of its arguments, so two typeids match");
    TEST(gl_value_get_bool(eval_str("(null? nil)")) == 1, "null? alias");

    TEST(gl_value_get_bool(eval_str("(number? (/ 1.0 0.0))")) == 1, "number? of infinity");
    TEST(gl_value_get_bool(eval_str("(number? (pow 10 40))")) == 1, "number? of a large float");
    TEST(gl_value_get_bool(eval_str("(number? \"x\")")) == 0, "number? of a string");
    TEST(gl_value_get_bool(eval_str("(number? 123456789012345678901234567890)")) == 1,
         "number? of a bignum");

    // The predicates must answer for every value kind, not only the
    // common case, so this matrix sweeps each predicate over one value of every
    // kind. The masks say which kinds a predicate must accept.
    enum {
        PRED_NIL = 1u << 0,
        PRED_INT = 1u << 1,
        PRED_BIGNUM = 1u << 2,
        PRED_FLOAT = 1u << 3,
        PRED_SYMBOL = 1u << 4,
        PRED_STRING = 1u << 5,
        PRED_CONS = 1u << 6,
        PRED_ARRAY = 1u << 7,
        PRED_VECTOR = 1u << 8,
        PRED_HASHMAP = 1u << 9,
        PRED_BUILTIN = 1u << 10,
        PRED_FUNCTION = 1u << 11,
        PRED_SPECFORM = 1u << 12,
        PRED_MACRO = 1u << 13,
        PRED_TYPEID = 1u << 14,
        PRED_FILE = 1u << 15
    };

    typedef struct {
        const char *expr;
        const char *kind;
        const char *typeid;
        unsigned mask;
    } predicate_value_t;

    typedef struct {
        const char *name;
        unsigned mask;
    } predicate_case_t;

    const predicate_value_t values[] = {
        {"nil", "nil", "nil-t", PRED_NIL},
        {"1", "int", "int-t", PRED_INT},
        {"123456789012345678901234567890", "bignum", "bignum-t", PRED_BIGNUM},
        {"1.5", "float", "float-t", PRED_FLOAT},
        {"'x", "symbol", "symbol-t", PRED_SYMBOL},
        {"\"x\"", "string", "string-t", PRED_STRING},
        {"(list 1)", "list", "list-t", PRED_CONS},
        {"[1]", "array", "array-t", PRED_ARRAY},
        {"{1}", "vector", "vector-t", PRED_VECTOR},
        {"(hash)", "hashmap", "hashmap-t", PRED_HASHMAP},
        {"car", "builtin", "function-t", PRED_BUILTIN},
        {"(lambda (x) x)", "function", "function-t", PRED_FUNCTION},
        {"defun", "special form", "function-t", PRED_SPECFORM},
        {"predicate-test-macro", "macro", "macro-t", PRED_MACRO},
        {"int-t", "typeid", "typeid-t", PRED_TYPEID},
        {"*stdout*", "file", "file-t", PRED_FILE},
    };

    const predicate_case_t predicates[] = {
        {"typeid?", PRED_TYPEID},
        {"int?", PRED_INT | PRED_BIGNUM},
        {"bignum?", PRED_BIGNUM},
        {"float?", PRED_FLOAT},
        {"number?", PRED_INT | PRED_BIGNUM | PRED_FLOAT},
        {"string?", PRED_STRING},
        {"symbol?", PRED_SYMBOL},
        {"nil?", PRED_NIL},
        {"function?", PRED_FUNCTION | PRED_BUILTIN | PRED_SPECFORM},
        {"macro?", PRED_MACRO},
        {"list?", PRED_CONS},
        {"array?", PRED_ARRAY},
        {"vector?", PRED_VECTOR},
        {"hash?", PRED_HASHMAP},
        {"collection?", PRED_CONS | PRED_ARRAY | PRED_VECTOR},
        {"file?", PRED_FILE},
    };

    TEST(eval_str("(defmacro predicate-test-macro () 1)") != NULL,
         "define a macro for the predicate matrix");

    const size_t value_count = sizeof(values) / sizeof(values[0]);
    const size_t predicate_count = sizeof(predicates) / sizeof(predicates[0]);

    for (size_t p = 0; p < predicate_count; ++p) {
        int all = 1;
        char failure[160] = "";
        for (size_t v = 0; v < value_count; ++v) {
            char src[192];
            snprintf(src, sizeof(src), "(%s %s)", predicates[p].name, values[v].expr);
            gl_value_t *res = eval_str(src);
            int expected = (predicates[p].mask & values[v].mask) != 0;
            if (res == NULL || gl_value_get_bool(res) != expected) {
                all = 0;
                snprintf(failure, sizeof(failure), " (first mismatch: %s on %s)",
                         predicates[p].name, values[v].kind);
                break;
            }
        }
        char msg[224];
        snprintf(msg, sizeof(msg), "%s answers for every value kind%s", predicates[p].name,
                 all ? "" : failure);
        TEST(all, msg);
    }

    int all = 1;
    char failure[160] = "";
    for (size_t v = 0; v < value_count; ++v) {
        char src[192];
        snprintf(src, sizeof(src), "(instanceof? %s %s)", values[v].typeid, values[v].expr);
        gl_value_t *res = eval_str(src);
        if (res == NULL || gl_value_get_bool(res) != 1) {
            all = 0;
            snprintf(failure, sizeof(failure), " (first mismatch: %s)", values[v].kind);
            break;
        }
    }
    char msg[224];
    snprintf(msg, sizeof(msg), "instanceof? matches every value kind's typeid%s",
             all ? "" : failure);
    TEST(all, msg);

    all = 1;
    failure[0] = '\0';
    for (size_t v = 0; v < value_count; ++v) {
        char src[192];
        snprintf(src, sizeof(src), "(instanceof? string-t %s)", values[v].expr);
        gl_value_t *res = eval_str(src);
        int expected = values[v].mask == PRED_STRING;
        if (res == NULL || gl_value_get_bool(res) != expected) {
            all = 0;
            snprintf(failure, sizeof(failure), " (first mismatch: %s)", values[v].kind);
            break;
        }
    }
    snprintf(msg, sizeof(msg), "instanceof? rejects every other value kind%s", all ? "" : failure);
    TEST(all, msg);

    all = 1;
    failure[0] = '\0';
    for (size_t v = 0; v < value_count; ++v) {
        char src[192];
        snprintf(src, sizeof(src), "(type= %s %s)", values[v].expr, values[v].expr);
        gl_value_t *res = eval_str(src);
        if (res == NULL || gl_value_get_bool(res) != 1) {
            all = 0;
            snprintf(failure, sizeof(failure), " (first mismatch: %s)", values[v].kind);
            break;
        }
    }
    snprintf(msg, sizeof(msg), "type= sees each value as its own type%s", all ? "" : failure);
    TEST(all, msg);

    all = 1;
    failure[0] = '\0';
    for (size_t v = 0; v < value_count; ++v) {
        char src[192];
        snprintf(src, sizeof(src), "(type= %s nil)", values[v].expr);
        gl_value_t *res = eval_str(src);
        int expected = values[v].mask == PRED_NIL;
        if (res == NULL || gl_value_get_bool(res) != expected) {
            all = 0;
            snprintf(failure, sizeof(failure), " (first mismatch: %s)", values[v].kind);
            break;
        }
    }
    snprintf(msg, sizeof(msg), "type= separates nil from every other kind%s", all ? "" : failure);
    TEST(all, msg);

    TEST(gl_value_get_bool(eval_str("(type= car defun)")) == 1,
         "type= treats builtins and special forms as functions");

    char diag[512];
    gl_value_t *bad_instance = eval_str_capture_stderr("(instanceof? \"x\" 5)", diag, sizeof(diag));
    TEST(bad_instance == NULL, "instanceof? rejects a non-typeid argument");
    TEST(strstr(diag, "TYPE must be typeid") != NULL,
         "the instanceof? type error keeps its message");
}

void test_std_list_accessors(void) {
    TEST(gl_value_get_int(eval_str("(last (list 1 2 3))")) == 3, "last");
    TEST(gl_value_get_int(eval_str("(caar (list (list 1 2) 3))")) == 1, "caar");
    TEST(gl_value_get_int(eval_str("(cadr (list 1 2 3))")) == 2, "cadr");
    TEST(gl_value_get_int(eval_str("(car (cdar (list (list 1 2))))")) == 2, "cdar");
    TEST(gl_value_get_int(eval_str("(car (cddr (list 1 2 3)))")) == 3, "cddr");
    TEST(gl_value_get_int(eval_str("(caddr (list 1 2 3))")) == 3, "caddr");
    TEST(gl_value_get_int(eval_str("(identity 42)")) == 42, "identity");
    TEST(gl_value_get_int(eval_str("(id 42)")) == 42, "id alias");
}

void test_std_io_helpers(void) {
    char path[512];
    if (gl_test_make_temp(path, sizeof(path)) != 0) {
        TEST(0, "create temporary io file");
        return;
    }

    char src[1024];
    snprintf(src, sizeof(src), "(set io-helper (open \"%s\" \"w\"))", path);
    TEST(eval_str(src) != NULL, "open a file for the io helpers");

    TEST(gl_value_get_int(eval_str("(write 7 io-helper)")) == 1, "write returns the byte count");
    TEST(eval_str("(write-each (list 8 9) io-helper)")->type == GL_VAL_NIL,
         "write-each returns nil");
    TEST(eval_str("(fprint io-helper \"x\")") != NULL, "fprint writes");
    TEST(eval_str("(fprintln io-helper \"y\")") != NULL, "fprintln writes a line");
    TEST(eval_str("(feprintln io-helper \"z\")")->type == GL_VAL_NIL, "feprintln writes a line");
    TEST(gl_value_get_bool(eval_str("(closed? io-helper)")) == 0, "closed? on an open file");
    eval_str("(close io-helper)");
    TEST(gl_value_get_bool(eval_str("(closed? io-helper)")) == 1, "closed? on a closed file");

    snprintf(src, sizeof(src), "(set io-helper (open \"%s\" \"r\"))", path);
    eval_str(src);
    gl_value_t *line = eval_str("(read-line io-helper)");
    TEST(line != NULL && line->type == GL_VAL_STRING &&
             strcmp(gl_value_get_string(line), "789xy") == 0,
         "the io helpers wrote the expected first line");
    line = eval_str("(read-line io-helper)");
    TEST(line != NULL && line->type == GL_VAL_STRING && strcmp(gl_value_get_string(line), "z") == 0,
         "feprintln starts a new line");
    eval_str("(close io-helper)");
    remove(path);
}

void test_logic_forms(void) {
    TEST(gl_value_get_bool(eval_str("(and)")) == 1, "and without operands is true");
    TEST(eval_str("(or)")->type == GL_VAL_NIL, "or without operands is nil");
    TEST(gl_value_get_bool(eval_str("(and 1 2)")) == 1, "and of true operands");
    TEST(gl_value_get_bool(eval_str("(and 1 nil)")) == 0, "and stops at nil");
    TEST(gl_value_get_bool(eval_str("(or nil 3)")) == 1, "or of a true operand");
    TEST(eval_str("(or nil nil)")->type == GL_VAL_NIL, "or of only nil");

    // Both forms short-circuit, so the undefined call is never reached.
    TEST(eval_str("(and nil (undefined-thing))")->type == GL_VAL_NIL, "and short-circuits");
    TEST(gl_value_get_bool(eval_str("(or t (undefined-thing))")) == 1, "or short-circuits");

    // A failure inside a reached operand has to propagate instead of crashing.
    TEST(eval_expr("(and (undefined-thing) t)") == NULL, "and reports a failing operand");
    TEST(eval_expr("(or (undefined-thing) t)") == NULL, "or reports a failing operand");
}

void test_copy(void) {
    eval_str("(set copy-source {1 2})");
    eval_str("(set copy-alias copy-source)");
    eval_str("(push copy-alias 3)");
    TEST(gl_value_get_int(eval_str("(len copy-source)")) == 3, "assignment aliases a vector");

    eval_str("(set copy-source {1 2})");
    eval_str("(set copy-made (copy copy-source))");
    eval_str("(push copy-made 3)");
    TEST(gl_value_get_int(eval_str("(len copy-source)")) == 2, "copy keeps the source unchanged");
    TEST(gl_value_get_int(eval_str("(len copy-made)")) == 3, "copy is independently mutable");

    eval_str("(set copy-nested (list {1 2}))");
    eval_str("(set copy-nested2 (copy copy-nested))");
    eval_str("(push (car copy-nested2) 3)");
    TEST(gl_value_get_int(eval_str("(len (car copy-nested))")) == 2, "copy is deep for lists");
    TEST(gl_value_get_int(eval_str("(len (car copy-nested2))")) == 3, "nested copy is mutable");

    eval_str("(set copy-map (hash))");
    eval_str("(hash-set copy-map \"k\" {1})");
    eval_str("(set copy-map2 (copy copy-map))");
    eval_str("(push (hash-get copy-map2 \"k\") 2)");
    TEST(gl_value_get_int(eval_str("(len (hash-get copy-map \"k\"))")) == 1,
         "copy is deep for hash maps");

    TEST(gl_value_get_int(eval_str("(copy 5)")) == 5, "copy of an int");
    TEST(strcmp(gl_value_get_string(eval_str("(copy \"abc\")")), "abc") == 0, "copy of a string");
    TEST(eval_str("(copy nil)")->type == GL_VAL_NIL, "copy of nil");
}

void test_argument_copies(void) {
    eval_str("(defun arg-push (v) (push v 9) v)");
    eval_str("(defun arg-push-first (l) (push (car l) 9) l)");
    eval_str("(defun arg-push-second (l) (push (car (cdr l)) 9) l)");
    eval_str("(defun arg-push-rest (&rest l) (push (car l) 9) l)");
    eval_str("(defun arg-aset (a) (aset a 0 9) a)");
    eval_str("(defun arg-hash (h) (hash-set h \"k\" 9) h)");
    eval_str("(defun arg-same (l) l)");

    eval_str("(set arg-vec {1 2})");
    eval_str("(arg-push arg-vec)");
    TEST(gl_value_get_int(eval_str("(len arg-vec)")) == 2, "a call copies a vector");
    eval_str("(arg-push-rest arg-vec)");
    TEST(gl_value_get_int(eval_str("(len arg-vec)")) == 2, "a rest parameter copies a vector");

    eval_str("(set arg-arr (array 1 2))");
    eval_str("(arg-aset arg-arr)");
    TEST(gl_value_get_int(eval_str("(get arg-arr 0)")) == 1, "a call copies an array");

    eval_str("(set arg-map (hash))");
    eval_str("(hash-set arg-map \"k\" 1)");
    eval_str("(arg-hash arg-map)");
    TEST(gl_value_get_int(eval_str("(hash-get arg-map \"k\")")) == 1, "a call copies a hash map");

    eval_str("(set arg-list (cons arg-vec nil))");
    eval_str("(arg-push-first arg-list)");
    TEST(gl_value_get_int(eval_str("(len arg-vec)")) == 2, "a call copies a vector inside a list");
    eval_str("(arg-push-second (cons 1 arg-list))");
    TEST(gl_value_get_int(eval_str("(len arg-vec)")) == 2, "a call copies a vector in a tail");

    eval_str("(set arg-quoted '(1 {1 2}))");
    eval_str("(arg-push-second arg-quoted)");
    TEST(gl_value_get_int(eval_str("(len (car (cdr arg-quoted)))")) == 2,
         "a call copies a vector inside a quoted list");

    eval_str("(set arg-appended (cons 1 nil))");
    eval_str("(add-to-list arg-appended arg-vec t)");
    eval_str("(arg-push-second arg-appended)");
    TEST(gl_value_get_int(eval_str("(len arg-vec)")) == 2,
         "a call copies a vector appended by add-to-list");

    eval_str("(set arg-plain (cons 1 (cons \"a\" nil)))");
    TEST(eval_str("(arg-same arg-plain)") == eval_str("arg-plain"), "a call shares a plain list");
    eval_str("(set arg-literal '(1 (2 3) x))");
    TEST(eval_str("(arg-same arg-literal)") == eval_str("arg-literal"),
         "a call shares a quoted list");
    TEST(eval_str("(arg-same arg-list)") != eval_str("arg-list"),
         "a call does not share a list with a vector");
}

void test_float_printing(void) {
    TEST(strcmp(gl_value_get_string(eval_str("(to-string 1.5)")), "1.5") == 0,
         "float prints short");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string 3.14)")), "3.14") == 0,
         "float keeps its digits");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string 1.0)")), "1.0") == 0,
         "integral float keeps the point");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string -0.5)")), "-0.5") == 0,
         "negative float prints with its sign");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string (+ 0.1 0.2))")), "0.3") == 0,
         "float does not show binary noise");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string 1000000.0)")), "1000000.0") == 0,
         "large integral float stays in fixed form");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string (/ 1.0 3.0))")), "0.333333333333333") == 0,
         "float keeps fifteen significant digits");

    // Non-finite floats have one canonical, documented spelling each.
    TEST(strcmp(gl_value_get_string(eval_str("(to-string (/ 1.0 0.0))")), "inf") == 0,
         "positive infinity prints as inf");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string (/ -1.0 0.0))")), "-inf") == 0,
         "negative infinity prints as -inf");
    TEST(strcmp(gl_value_get_string(eval_str("(to-string (/ 0.0 0.0))")), "nan") == 0,
         "NaN prints as nan");
}

void test_typeid(void) {
    TEST(gl_value_get_bool(eval_str("(= (typeof 42) int-t)")) == 1, "typeof int");
    TEST(gl_value_get_bool(eval_str("(= (typeof 3.14) float-t)")) == 1, "typeof float");
    TEST(gl_value_get_bool(eval_str("(= (typeof \"abc\") string-t)")) == 1, "typeof string");
    TEST(gl_value_get_bool(eval_str("(= (typeof 'sym) symbol-t)")) == 1, "typeof symbol");
    TEST(gl_value_get_bool(eval_str("(= (typeof nil) nil-t)")) == 1, "typeof nil");
    TEST(gl_value_get_bool(eval_str("(= (typeof (list 1 2)) list-t)")) == 1, "typeof list");
    TEST(gl_value_get_bool(eval_str("(= (typeof [1 2]) array-t)")) == 1, "typeof array");
    TEST(gl_value_get_bool(eval_str("(= (typeof {1 2}) vector-t)")) == 1, "typeof vector");
    TEST(gl_value_get_bool(eval_str("(= (typeof (function print)) function-t)")) == 1,
         "typeof function");
    TEST(gl_value_get_bool(eval_str("(= (typeof (lambda (x) x)) function-t)")) == 1,
         "typeof lambda");
    TEST(gl_value_get_bool(eval_str("(= (typeof (typeof 1)) typeid-t)")) == 1, "typeof typeid");

    TEST(gl_value_get_bool(eval_str("(typeid? int-t)")) == 1, "typeid? true");
    TEST(gl_value_get_bool(eval_str("(typeid? (typeof 42))")) == 1, "typeid? on typeof result");
    TEST(gl_value_get_bool(eval_str("(typeid? 42)")) == 0, "typeid? false on int");

    TEST(gl_value_get_bool(eval_str("(= (typeof 42) float-t)")) == 0, "int-t != float-t");
    TEST(gl_value_get_bool(eval_str("(= (typeof 42) nil)")) == 0, "typeid != nil");
    TEST(gl_value_get_bool(eval_str("(= (typeof 42) \"int\")")) == 0, "typeid != string");
    TEST(gl_value_get_bool(eval_str("(= (typeof 42) 42)")) == 0, "typeid != number");
}

void test_strings(void) {
    TEST(strcmp(gl_value_get_string(eval_str("(string-append \"foo\" \"bar\" \"baz\")")),
                "foobarbaz") == 0,
         "string-append concatenates every argument");
    TEST(strcmp(gl_value_get_string(eval_str("(string-append)")), "") == 0,
         "string-append with no arguments");
    TEST(strcmp(gl_value_get_string(eval_str("(string-append \"a\" (to-string 12))")), "a12") == 0,
         "string-append with to-string");

    TEST(strcmp(gl_value_get_string(eval_str("(substring \"abcdef\" 2 4)")), "cd") == 0,
         "substring with end");
    TEST(strcmp(gl_value_get_string(eval_str("(substring \"abcdef\" 3)")), "def") == 0,
         "substring defaults to end of string");
    TEST(strcmp(gl_value_get_string(eval_str("(substring \"abcdef\" 0 0)")), "") == 0,
         "substring of empty range");

    // The native scan behind the string helpers: it walks the haystack in
    // place instead of copying a slice for every candidate position.
    TEST(gl_value_get_int(eval_str("(string-search \"hello\" \"ll\")")) == 2,
         "string-search match");
    TEST(gl_value_get_int(eval_str("(string-search \"hello\" \"h\")")) == 0,
         "string-search at start");
    TEST(gl_value_get_int(eval_str("(string-search \"hello\" \"\")")) == 0,
         "string-search empty needle");
    TEST(eval_str("(string-search \"hello\" \"z\")")->type == GL_VAL_NIL,
         "string-search absent needle");
    TEST(eval_str("(string-search \"he\" \"hello\")")->type == GL_VAL_NIL,
         "string-search needle longer than haystack");
    TEST(gl_value_get_int(eval_str("(string-search \"hello\" \"l\" 3)")) == 3,
         "string-search start offset");
    TEST(eval_str("(string-search \"hello\" \"l\" 4)")->type == GL_VAL_NIL,
         "string-search start past the last match");
    TEST(gl_value_get_int(eval_str("(string-search \"hello\" \"\" 5)")) == 5,
         "string-search empty needle at the end");
    TEST(eval_expr("(string-search \"abc\" \"a\" 4)") == NULL, "string-search start out of bounds");
    TEST(eval_expr("(string-search \"abc\" \"a\" -1)") == NULL, "string-search negative start");

    TEST(strcmp(gl_value_get_string(eval_str("(string-upcase \"aBc1\")")), "ABC1") == 0,
         "string-upcase");
    TEST(strcmp(gl_value_get_string(eval_str("(string-downcase \"aBc1\")")), "abc1") == 0,
         "string-downcase");

    TEST(gl_value_get_int(eval_str("(string->number \"42\")")) == 42, "string->number int");
    TEST(gl_value_get_int(eval_str("(string->number \"-7\")")) == -7, "string->number negative");
    TEST(gl_value_get_bool(eval_str("(= (typeof (string->number \"2.5\")) float-t)")) == 1,
         "string->number float type");
    TEST(gl_value_get_bool(eval_str("(approx= (string->number \"2.5\") 2.5)")) == 1,
         "string->number float value");
    TEST(eval_str("(string->number \"\")")->type == GL_VAL_NIL, "string->number empty");
    TEST(eval_str("(string->number \"abc\")")->type == GL_VAL_NIL, "string->number text");
    TEST(eval_str("(string->number \"12abc\")")->type == GL_VAL_NIL,
         "string->number trailing text");
    TEST(eval_str("(string->number \"1e9\")")->type == GL_VAL_NIL, "string->number exponent");
    TEST(eval_str("(string->number \"1.\")")->type == GL_VAL_NIL, "string->number bare dot");
    TEST(__gl_has_text(eval_str("(string->number \"99999999999999999999999\")"),
                       "99999999999999999999999"),
         "string->number large integer becomes a bignum");

    // String payloads carry their length, so get/len on a huge string stay O(1).
    TEST(gl_value_get_int(eval_str("(len (string-repeat \"ab\" 60000))")) == 120000,
         "len of a long string");
    TEST(strcmp(gl_value_get_string(eval_str("(get (string-repeat \"ab\" 60000) 119999)")), "b") ==
             0,
         "get at the end of a long string");
    TEST(gl_value_get_int(eval_str("(len (string-trim (string-repeat \" \" 50000)))")) == 0,
         "trim scans a long run of spaces");
    TEST(gl_value_get_int(eval_str("(len (format \"{}\" (string-repeat \"x\" 100000)))")) == 100000,
         "format substitutes a long argument");
    TEST(strcmp(gl_value_get_string(eval_str("(substring (string-repeat \"xy\" 50000) 99999)")),
                "y") == 0,
         "substring at the end of a long string");
}

void test_std_strings(void) {
    TEST(gl_value_get_int(eval_str("(string-index \"hello\" \"ll\")")) == 2, "string-index match");
    TEST(gl_value_get_int(eval_str("(string-index \"hello\" \"h\")")) == 0,
         "string-index at start");
    TEST(gl_value_get_int(eval_str("(string-index \"hello\" \"\")")) == 0,
         "string-index empty needle");
    TEST(eval_str("(string-index \"hello\" \"z\")")->type == GL_VAL_NIL,
         "string-index absent needle");
    TEST(eval_str("(string-index \"he\" \"hello\")")->type == GL_VAL_NIL,
         "string-index needle longer than haystack");

    TEST(gl_value_get_bool(eval_str("(string-contains? \"hello\" \"ell\")")) == 1,
         "string-contains? match");
    TEST(gl_value_get_bool(eval_str("(string-contains? \"hello\" \"z\")")) == 0,
         "string-contains? absent needle");

    TEST(gl_value_get_bool(eval_str("(= (string-split \"a,b,c\" \",\") "
                                    "(list \"a\" \"b\" \"c\"))")) == 1,
         "string-split single character separator");
    TEST(gl_value_get_bool(eval_str("(= (string-split \"a::b::c\" \"::\") "
                                    "(list \"a\" \"b\" \"c\"))")) == 1,
         "string-split multi-character separator");
    TEST(gl_value_get_bool(eval_str("(= (string-split \"a,\" \",\") (list \"a\" \"\"))")) == 1,
         "string-split trailing separator");
    TEST(gl_value_get_bool(eval_str("(= (string-split \"abc\" \",\") (list \"abc\"))")) == 1,
         "string-split without separator");
    TEST(gl_value_get_bool(eval_str("(= (string-split \"\" \",\") (list \"\"))")) == 1,
         "string-split empty string");

    TEST(strcmp(gl_value_get_string(eval_str("(string-join (list \"a\" \"b\") \"-\")")), "a-b") ==
             0,
         "string-join with separator");
    TEST(strcmp(gl_value_get_string(eval_str("(string-join (list 1 2 3) \"-\")")), "1-2-3") == 0,
         "string-join converts with to-string");
    TEST(strcmp(gl_value_get_string(eval_str("(string-join (list \"a\") \"-\")")), "a") == 0,
         "string-join single element");
    TEST(strcmp(gl_value_get_string(eval_str("(string-join nil \"-\")")), "") == 0,
         "string-join empty list");
    TEST(strcmp(
             gl_value_get_string(eval_str("(string-join (string-split \"a::b::c\" \"::\") \"-\")")),
             "a-b-c") == 0,
         "string-join of string-split result");

    TEST(eval_str("(string-split \"a,b\" \"\")") == NULL, "string-split empty separator");

    TEST(gl_value_get_bool(eval_str("(string-starts-with? \"hello\" \"he\")")) == 1,
         "string-starts-with? match");
    TEST(gl_value_get_bool(eval_str("(string-starts-with? \"hello\" \"lo\")")) == 0,
         "string-starts-with? mismatch");
    TEST(gl_value_get_bool(eval_str("(string-starts-with? \"he\" \"hello\")")) == 0,
         "string-starts-with? longer prefix");
    TEST(gl_value_get_bool(eval_str("(string-ends-with? \"hello\" \"lo\")")) == 1,
         "string-ends-with? match");
    TEST(gl_value_get_bool(eval_str("(string-ends-with? \"hello\" \"\")")) == 1,
         "string-ends-with? empty suffix");
    TEST(gl_value_get_bool(eval_str("(string-ends-with? \"hello\" \"he\")")) == 0,
         "string-ends-with? mismatch");

    TEST(strcmp(gl_value_get_string(eval_str("(string-repeat \"ab\" 3)")), "ababab") == 0,
         "string-repeat");
    TEST(strcmp(gl_value_get_string(eval_str("(string-repeat \"ab\" 0)")), "") == 0,
         "string-repeat zero");

    TEST(strcmp(gl_value_get_string(eval_str("(string-replace \"a-b-c\" \"-\" \"+\")")), "a+b+c") ==
             0,
         "string-replace every occurrence");
    TEST(strcmp(gl_value_get_string(eval_str("(string-replace \"aaa\" \"aa\" \"b\")")), "ba") == 0,
         "string-replace left to right");
    TEST(strcmp(gl_value_get_string(eval_str("(string-replace \"abc\" \"z\" \"y\")")), "abc") == 0,
         "string-replace without a match");

    TEST(strcmp(gl_value_get_string(eval_str("(string-trim \"  hi  \")")), "hi") == 0,
         "string-trim removes both ends");
    TEST(gl_value_get_bool(eval_str("(string-whitespace? \" \")")) == 1,
         "string-whitespace? space");
    TEST(gl_value_get_bool(eval_str("(string-whitespace? \"\\t\")")) == 1,
         "string-whitespace? tab");
    TEST(gl_value_get_bool(eval_str("(string-whitespace? \"\\n\")")) == 1,
         "string-whitespace? newline");
    TEST(gl_value_get_bool(eval_str("(string-whitespace? \"\\r\")")) == 1,
         "string-whitespace? carriage return");
    TEST(gl_value_get_bool(eval_str("(string-whitespace? \"x\")")) == 0,
         "string-whitespace? letter");
    TEST(gl_value_get_bool(eval_str("(string-whitespace? \"  \")")) == 0,
         "string-whitespace? rejects two characters");
    TEST(gl_value_get_bool(eval_str("(string-whitespace? \"\")")) == 0,
         "string-whitespace? rejects the empty string");
    TEST(strcmp(gl_value_get_string(eval_str("(string-trim-left \"  hi  \")")), "hi  ") == 0,
         "string-trim-left");
    TEST(strcmp(gl_value_get_string(eval_str("(string-trim-right \"  hi  \")")), "  hi") == 0,
         "string-trim-right");
    TEST(gl_value_get_int(eval_str("(len (string-trim \"   \"))")) == 0, "string-trim blank");

    TEST(strcmp(gl_value_get_string(eval_str("(format \"{} has {}\" \"cart\" 3)")), "cart has 3") ==
             0,
         "format substitutes placeholders");
    TEST(strcmp(gl_value_get_string(eval_str("(format \"plain\")")), "plain") == 0,
         "format without placeholders");
    TEST(strcmp(gl_value_get_string(eval_str("(format \"{}{}\" 1 2)")), "12") == 0,
         "format adjacent placeholders");
    TEST(eval_expr("(format \"{}\")") == NULL, "format with too few arguments");

    TEST(strcmp(gl_value_get_string(eval_str("(string-pad-left \"7\" 3)")), "  7") == 0,
         "string-pad-left");
    TEST(strcmp(gl_value_get_string(eval_str("(string-pad-right \"7\" 3)")), "7  ") == 0,
         "string-pad-right");
    TEST(strcmp(gl_value_get_string(eval_str("(string-pad-left \"abcd\" 2)")), "abcd") == 0,
         "string-pad-left keeps longer strings");

    TEST(gl_value_get_int(eval_str("(len (string-lines \"a\\nb\\nc\"))")) == 3,
         "string-lines count");
    TEST(strcmp(gl_value_get_string(eval_str("(car (string-lines \"a\\nb\"))")), "a") == 0,
         "string-lines first line");
    TEST(gl_value_get_int(eval_str("(len (string-lines \"a\\nb\\n\"))")) == 3 - 1,
         "string-lines drops one trailing empty line");
    TEST(gl_value_get_int(eval_str("(len (string-lines \"a\\r\\nb\\r\\n\"))")) == 2,
         "string-lines accepts carriage returns");
    TEST(eval_str("(string-lines \"\")")->type == GL_VAL_NIL, "string-lines of an empty string");
    TEST(gl_value_get_int(eval_str("(len (string-lines \"single\"))")) == 1,
         "string-lines of one line");

    // The helpers are linear: 20000 pieces, occurrences, or haystack bytes are
    // enough to catch a per-position substring copy or a double join.
    TEST(gl_value_get_int(eval_str("(len (string-split (string-repeat \"ab,\" 20000) \",\"))")) ==
             20001,
         "string-split of 20000 pieces");
    TEST(gl_value_get_int(
             eval_str("(len (string-replace (string-repeat \"ab,\" 20000) \",\" \"-\"))")) == 60000,
         "string-replace of 20000 occurrences");
    TEST(gl_value_get_int(eval_str("(string-index (string-append (string-repeat \"a\" 20000) "
                                   "\"bc\") \"bc\")")) == 20000,
         "string-index at the end of a 20000-byte haystack");
    TEST(eval_str("(string-index (string-repeat \"a\" 20000) \"b\")")->type == GL_VAL_NIL,
         "string-index scans a 20000-byte haystack without a match");
    TEST(gl_value_get_int(
             eval_str("(len (string-lines (string-repeat \"abcdefghij\\n\" 20000)))")) == 20000,
         "string-lines of 20000 lines");
}

void test_range(void) {
    TEST(gl_value_get_int(eval_str("(len (range 0 5))")) == 5, "range length");
    TEST(gl_value_get_int(eval_str("(car (range 0 5))")) == 0, "range starts at the first bound");
    TEST(gl_value_get_int(eval_str("(car (range 1 4))")) == 1, "range with a non-zero start");
    TEST(gl_value_get_int(eval_str("(len (range 0 10 3))")) == 4, "range with a step");
    TEST(gl_value_get_int(eval_str("(car (range 0 10 3))")) == 0, "range step starts correctly");
    TEST(gl_value_get_bool(eval_str("(= (range 5 0 -2) (list 5 3 1))")) == 1, "range counts down");
    TEST(eval_str("(range 0 0)")->type == GL_VAL_NIL, "empty range");
    TEST(eval_expr("(range 0 5 0)") == NULL, "range rejects a zero step");
    TEST(gl_value_get_int(eval_str("(len (map 1+ (range 0 100)))")) == 100, "range feeds map");
}

void test_list_helpers(void) {
    TEST(gl_value_get_int(eval_str("(len (take (list 1 2 3 4) 2))")) == 2, "take length");
    TEST(gl_value_get_int(eval_str("(car (take (list 1 2 3) 5))")) == 1, "take clamps to length");
    TEST(eval_str("(take (list 1 2) 0)")->type == GL_VAL_NIL, "take of zero");
    TEST(eval_str("(take nil 3)")->type == GL_VAL_NIL, "take of nil");

    TEST(gl_value_get_int(eval_str("(car (drop (list 1 2 3 4) 2))")) == 3, "drop first element");
    TEST(gl_value_get_int(eval_str("(len (drop (list 1 2 3 4) 2))")) == 2, "drop length");
    TEST(eval_str("(drop (list 1 2) 5)")->type == GL_VAL_NIL, "drop past the end");

    TEST(gl_value_get_int(eval_str("(len (zip (list 1 2 3) (list \"a\" \"b\")))")) == 2,
         "zip stops at the shorter list");
    TEST(gl_value_get_int(eval_str("(car (car (zip (list 1 2) (list 3 4))))")) == 1,
         "zip first of the first pair");
    TEST(gl_value_get_int(eval_str("(car (cdr (car (zip (list 1 2) (list 3 4)))))")) == 3,
         "zip second of the first pair");
    TEST(gl_value_get_int(eval_str("(len (zip (vector 1 2 3) (array 4 5)))")) == 2,
         "zip accepts a vector and an array");
    TEST(gl_value_get_int(eval_str("(car (cdr (car (cdr (zip (list 1 2) (vector 7 8))))))")) == 8,
         "zip mixes a list with a vector");

    TEST(gl_value_get_int(eval_str("(len (flatten (list 1 (list 2 (list 3 4)) 5)))")) == 5,
         "flatten nested lists");
    TEST(gl_value_get_int(eval_str("(car (flatten (list (list 1 2) 3)))")) == 1,
         "flatten keeps order");
}

void test_stdlib_gaps(void) {
    // list.lisp
    TEST(gl_value_get_bool(eval_str("(= (nthcdr (list 1 2 3 4) 2) (list 3 4))")) == 1,
         "nthcdr skips the prefix");
    TEST(eval_str("(nthcdr (list 1 2) 5)")->type == GL_VAL_NIL, "nthcdr past the end");
    TEST(gl_value_get_bool(eval_str("(= (list-tail (list 1 2 3) 1) (list 2 3))")) == 1,
         "list-tail returns the suffix");
    TEST(eval_str("(list-tail (list 1) 2)")->type == GL_VAL_NIL, "list-tail past the end");
    TEST(gl_value_get_int(eval_str("(list-ref (list 7 8 9) 1)")) == 8,
         "list-ref returns the element");
    TEST(eval_expr("(list-ref (list 1) 5)") == NULL, "list-ref rejects an out-of-range index");
    TEST(gl_value_get_bool(eval_str("(= (last-pair (list 1 2 3)) (list 3))")) == 1,
         "last-pair returns the final cons");
    TEST(gl_value_get_int(eval_str("(cdr (last-pair (cons 1 2)))")) == 2,
         "last-pair keeps an improper tail");
    TEST(eval_expr("(last-pair nil)") == NULL, "last-pair rejects nil");
    TEST(gl_value_get_bool(eval_str("(= (remove 2 (list 1 2 3 2)) (list 1 3))")) == 1,
         "remove drops every match");
    TEST(gl_value_get_bool(eval_str("(= (remove 9 (list 1 2)) (list 1 2))")) == 1,
         "remove without a match");
    TEST(gl_value_get_bool(eval_str("(= (delete \"a\" (list \"a\" \"b\")) (list \"b\"))")) == 1,
         "delete behaves like remove");
    TEST(eval_str("(delete 1 nil)")->type == GL_VAL_NIL, "delete of nil");
    TEST(gl_value_get_int(eval_str("(count 2 (list 1 2 2 3))")) == 2, "count matches");
    TEST(gl_value_get_int(eval_str("(count 9 (list 1 2))")) == 0, "count without a match");
    TEST(gl_value_get_int(eval_str("(sum (list 1 2 3))")) == 6, "sum adds");
    TEST(gl_value_get_int(eval_str("(sum nil)")) == 0, "sum of nil");
    TEST(gl_value_get_bool(eval_str("(= (sum (list 1 2.5)) 3.5)")) == 1, "sum promotes to float");
    TEST(gl_value_get_bool(
             eval_str("(= (take-while (lambda (x) (< x 3)) (list 1 2 3 1)) (list 1 2))")) == 1,
         "take-while keeps the matching prefix");
    TEST(eval_str("(take-while (lambda (x) (< x 0)) (list 1 2))")->type == GL_VAL_NIL,
         "take-while with no match");
    TEST(gl_value_get_bool(
             eval_str("(= (drop-while (lambda (x) (< x 3)) (list 1 2 3 1)) (list 3 1))")) == 1,
         "drop-while skips the matching prefix");
    TEST(eval_str("(drop-while (lambda (x) t) (list 1 2))")->type == GL_VAL_NIL,
         "drop-while dropping everything");

    // strings.lisp
    TEST(gl_value_get_bool(eval_str("(symbol? (string->symbol \"foo\"))")) == 1,
         "string->symbol returns a symbol");
    TEST(gl_value_get_bool(eval_str("(= (string->symbol \"foo\") 'foo)")) == 1,
         "string->symbol names the symbol");
    TEST(eval_expr("(string->symbol \"foo bar\")") == NULL, "string->symbol rejects two forms");
    TEST(eval_expr("(string->symbol \"123\")") == NULL, "string->symbol rejects a number");
    TEST(strcmp(gl_value_get_string(eval_str("(symbol->string 'foo)")), "foo") == 0,
         "symbol->string returns the name");
    TEST(eval_expr("(symbol->string \"foo\")") == NULL, "symbol->string rejects a string");
    TEST(gl_value_get_bool(eval_str("(= (string->list \"abc\") (list \"a\" \"b\" \"c\"))")) == 1,
         "string->list splits into characters");
    TEST(eval_str("(string->list \"\")")->type == GL_VAL_NIL, "string->list of an empty string");
    TEST(strcmp(gl_value_get_string(eval_str("(list->string (list \"a\" \"b\"))")), "ab") == 0,
         "list->string joins characters");
    TEST(strcmp(gl_value_get_string(eval_str("(list->string nil)")), "") == 0,
         "list->string of nil");
    TEST(eval_expr("(list->string (list 1))") == NULL, "list->string rejects non-strings");
    TEST(gl_value_get_int(eval_str("(string-count \"banana\" \"a\")")) == 3, "string-count counts");
    TEST(gl_value_get_int(eval_str("(string-count \"aaaa\" \"aa\")")) == 2,
         "string-count does not overlap");
    TEST(gl_value_get_int(eval_str("(string-count \"abc\" \"z\")")) == 0,
         "string-count without a match");
    TEST(eval_expr("(string-count \"abc\" \"\")") == NULL, "string-count rejects an empty needle");
    TEST(gl_value_get_int(eval_str("(string-index-right \"abcabc\" \"bc\")")) == 4,
         "string-index-right finds the last match");
    TEST(eval_str("(string-index-right \"abc\" \"z\")")->type == GL_VAL_NIL,
         "string-index-right without a match");
    TEST(gl_value_get_int(eval_str("(string-index-right \"abc\" \"\")")) == 3,
         "string-index-right of an empty needle");
    TEST(strcmp(gl_value_get_string(eval_str("(string-capitalize \"hello world\")")),
                "Hello World") == 0,
         "string-capitalize upcases each word");
    TEST(strcmp(gl_value_get_string(eval_str("(string-capitalize \"hELLO wORLD\")")),
                "Hello World") == 0,
         "string-capitalize downcases the rest");
    TEST(gl_value_get_int(eval_str("(len (string-capitalize \"\"))")) == 0,
         "string-capitalize of an empty string");

    // math.lisp
    TEST(gl_value_get_int(eval_str("(expt 2 10)")) == 1024, "expt of small integers");
    TEST(gl_value_get_bool(eval_str("(bignum? (expt 2 100))")) == 1,
         "expt of a large integer is a bignum");
    TEST(gl_value_get_bool(eval_str("(= (expt 2 100) (* 1267650600228229401496703205376 1))")) == 1,
         "expt is exact");
    TEST(gl_value_get_int(eval_str("(expt 2 0)")) == 1, "expt of zero");
    TEST(eval_expr("(expt 0 0)") == NULL, "expt of zero to zero fails");
    TEST(gl_value_get_bool(eval_str("(= (expt 2 -1) 0.5)")) == 1, "expt of a negative power");
    TEST(gl_value_get_int(eval_str("(isqrt 15)")) == 3, "isqrt floors");
    TEST(gl_value_get_int(eval_str("(isqrt 16)")) == 4, "isqrt of a perfect square");
    TEST(gl_value_get_int(eval_str("(isqrt 0)")) == 0, "isqrt of zero");
    TEST(gl_value_get_bool(
             eval_str("(= (isqrt (expt 1000000000000 10)) (expt 1000000000000 5))")) == 1,
         "isqrt is exact for bignums");
    TEST(eval_expr("(isqrt -1)") == NULL, "isqrt rejects a negative number");
    TEST(eval_expr("(isqrt 2.0)") == NULL, "isqrt rejects a float");

    // hash.lisp
    TEST(eval_str("(set gaps-hash (hash))") != NULL, "create a hash for hash-has-key?");
    TEST(eval_str("(hash-set gaps-hash \"a\" 1)") != NULL, "insert a hash key");
    TEST(gl_value_get_bool(eval_str("(hash-has-key? gaps-hash \"a\")")) == 1,
         "hash-has-key? finds a key");
    TEST(gl_value_get_bool(eval_str("(hash-has-key? gaps-hash \"b\")")) == 0,
         "hash-has-key? reports a missing key");

    // to-list/to-array/to-vector already cover the vector and array converters.
    TEST(gl_value_get_bool(eval_str("(= (to-list [1 2]) (list 1 2))")) == 1,
         "to-list covers vector->list");
    TEST(gl_value_get_bool(eval_str("(= (to-list (array 1 2)) (list 1 2))")) == 1,
         "to-list covers array->list");
    TEST(gl_value_get_bool(eval_str("(= (to-vector (list 1 2)) (vector 1 2))")) == 1,
         "to-vector covers list->vector");
    TEST(gl_value_get_bool(eval_str("(= (to-array [1 2]) (array 1 2))")) == 1,
         "to-array covers vector->array");
}

// The list is longer than the evaluator's recursion limit, so these helpers have
// to use loops: a recursive map or filter would stop with a depth error.
void test_long_lists(void) {
    eval_str("(defun build-list (n acc) (if (= n 0) acc (build-list (- n 1) (cons n acc))))");
    eval_str("(set big-list (build-list 1200 nil))");

    TEST(gl_value_get_int(eval_str("(len big-list)")) == 1200, "long list length");
    TEST(gl_value_get_int(eval_str("(len (map 1+ big-list))")) == 1200, "map over a long list");
    TEST(gl_value_get_int(eval_str("(car (map 1+ big-list))")) == 2, "map keeps the order");
    TEST(gl_value_get_int(eval_str("(len (filter even? big-list))")) == 600,
         "filter over a long list");
    TEST(gl_value_get_int(eval_str("(len (append big-list (list 1 2)))")) == 1202,
         "append a long list");
    TEST(gl_value_get_int(eval_str("(car (member 1100 big-list))")) == 1100,
         "member of a long list");
    TEST(gl_value_get_bool(eval_str("(all? (lambda (x) t) big-list)")) == 1,
         "all? over a long list");
}

// The collections below are run on 20000 elements: a quadratic loop would not
// finish inside the suite, so correct results here are a linearity check too.
void test_stdlib_linearity(void) {
    TEST(eval_str("(set linear-list (range 0 20000))") != NULL, "build the 20000 element list");

    // flatten: empty, nested, and improper inputs keep their documented shape.
    TEST(eval_str("(flatten nil)")->type == GL_VAL_NIL, "flatten of nil is nil");
    TEST(eval_str("(flatten (list (list)))")->type == GL_VAL_NIL,
         "flatten of an empty nested list is nil");
    TEST(gl_value_get_bool(
             eval_str("(= (flatten (list 1 (list 2 (list 3 4)) 5)) (list 1 2 3 4 5))")) == 1,
         "flatten keeps nested order");
    TEST(gl_value_get_bool(eval_str("(= (flatten (cons 1 2)) (list 1 2))")) == 1,
         "flatten keeps an improper tail");
    TEST(gl_value_get_bool(eval_str("(= (flatten (list (cons 1 2) 3)) (list 1 2 3))")) == 1,
         "flatten keeps an improper tail inside a list");
    TEST(gl_value_get_int(eval_str("(len (flatten linear-list))")) == 20000,
         "flatten stays linear over 20000 elements");

    // map/filter/take/drop must walk the same 20000 element list without
    // resegmenting or copying its remaining tail on every step.
    TEST(gl_value_get_int(eval_str("(len (map identity linear-list))")) == 20000,
         "map stays linear over 20000 elements");
    TEST(gl_value_get_int(eval_str("(car (map identity (list 7 8)))")) == 7,
         "map keeps the first element");
    TEST(gl_value_get_int(eval_str("(len (filter (lambda (x) (> x 19998)) linear-list))")) == 1,
         "filter stays linear over 20000 elements");
    TEST(gl_value_get_int(eval_str("(len (take linear-list 20000))")) == 20000,
         "take stays linear over 20000 elements");
    TEST(gl_value_get_int(eval_str("(len (drop linear-list 10000))")) == 10000,
         "drop stays linear over 20000 elements");

    // any? and all? used to reject a proper list when the predicate stopped the
    // walk before the end; the remainder is a proper list, not an improper tail.
    TEST(gl_value_get_bool(eval_str("(any? even? (list 2 4 6))")) == 1,
         "any? accepts a proper list that matches early");
    TEST(gl_value_get_bool(eval_str("(all? odd? (list 1 3 5))")) == 1,
         "all? accepts a proper list that fails early");

    // The pad helpers repeat spaces by doubling, so a wide pad is linear.
    TEST(gl_value_get_int(eval_str("(len (string-pad-left \"x\" 20000))")) == 20000,
         "string-pad-left stays linear");
    TEST(gl_value_get_int(eval_str("(len (string-pad-right \"x\" 20000))")) == 20000,
         "string-pad-right stays linear");
    TEST(strcmp(gl_value_get_string(eval_str("(get (string-pad-left \"x\" 20000) 19999)")), "x") ==
             0,
         "string-pad-left puts the text on the right");
    TEST(strcmp(gl_value_get_string(eval_str("(get (string-pad-right \"x\" 20000) 0)")), "x") == 0,
         "string-pad-right puts the text on the left");
    TEST(strcmp(gl_value_get_string(eval_str("(string-pad-left \"abc\" 2)")), "abc") == 0,
         "string-pad-left does not truncate");
}

void test_alist(void) {
    eval_str("(set sample-alist (list (cons \"a\" 1) (cons \"b\" 2)))");

    TEST(gl_value_get_int(eval_str("(cdr (assoc \"a\" sample-alist))")) == 1, "assoc finds a key");
    TEST(eval_str("(assoc \"z\" sample-alist)")->type == GL_VAL_NIL, "assoc miss is nil");
    TEST(gl_value_get_int(eval_str("(alist-get \"b\" sample-alist)")) == 2, "alist-get value");
    TEST(gl_value_get_int(eval_str("(alist-get \"z\" sample-alist 99)")) == 99,
         "alist-get default");
    TEST(eval_str("(alist-get \"z\" sample-alist)")->type == GL_VAL_NIL,
         "alist-get without default");
    TEST(gl_value_get_int(eval_str("(len (alist-delete \"a\" sample-alist))")) == 1,
         "alist-delete removes the pair");
    TEST(strcmp(gl_value_get_string(eval_str("(car (car (alist-delete \"a\" sample-alist)))")),
                "b") == 0,
         "alist-delete keeps the rest");
    TEST(strcmp(gl_value_get_string(
                    eval_str("(car (cdr (assoc 2 (list (list 1 \"one\") (list 2 \"two\")))))")),
                "two") == 0,
         "assoc compares with the language equality");
}

void test_hash_helpers(void) {
    eval_str("(set helper-map (hash))");
    eval_str("(hash-set helper-map \"a\" 1)");
    eval_str("(hash-set helper-map \"b\" 2)");

    TEST(gl_value_get_bool(eval_str("(hash? helper-map)")) == 1, "hash? on a map");
    TEST(gl_value_get_bool(eval_str("(hash? (list 1))")) == 0, "hash? on a list");

    TEST(gl_value_get_int(eval_str("(len (hash-values helper-map))")) == 2, "hash-values length");
    TEST(gl_value_get_int(eval_str("(len (hash->alist helper-map))")) == 2, "hash->alist length");
    TEST(gl_value_get_int(eval_str("(cdr (car (hash->alist helper-map)))")) >= 1,
         "hash->alist pairs hold values");

    eval_str("(set helper-sum 0)");
    eval_str("(hash-each (lambda (k v) (set helper-sum (+ helper-sum v))) helper-map)");
    TEST(gl_value_get_int(eval_str("helper-sum")) == 3, "hash-each visits every value");
    TEST(eval_str("(hash-each (lambda (k v) v) helper-map)")->type == GL_VAL_NIL,
         "hash-each returns nil");

    TEST(gl_value_get_int(eval_str("(len (sort-by car (hash->alist helper-map)))")) == 2,
         "hash entries can be sorted");

    eval_str("(set merge-left (hash))");
    eval_str("(hash-set merge-left \"x\" 1)");
    eval_str("(hash-set merge-left \"y\" 2)");
    eval_str("(set merge-right (hash))");
    eval_str("(hash-set merge-right \"y\" 20)");
    eval_str("(hash-set merge-right \"z\" 3)");
    eval_str("(set merged (hash-merge merge-left merge-right))");

    TEST(gl_value_get_int(eval_str("(len merged)")) == 3, "hash-merge entry count");
    TEST(gl_value_get_int(eval_str("(alist-get \"y\" (hash->alist merged))")) == 20,
         "hash-merge prefers the later map");
    TEST(gl_value_get_int(eval_str("(alist-get \"x\" (hash->alist merged))")) == 1,
         "hash-merge keeps earlier keys");
    TEST(gl_value_get_int(eval_str("(len merge-left)")) == 2, "hash-merge leaves its inputs alone");
    TEST(gl_value_get_int(eval_str("(len (hash-merge))")) == 0, "hash-merge of nothing");

    eval_str("(set copy-source (hash))");
    eval_str("(hash-set copy-source \"k\" 1)");
    eval_str("(set copy-target (hash-copy copy-source))");
    eval_str("(hash-set copy-target \"extra\" 2)");
    TEST(gl_value_get_int(eval_str("(len copy-source)")) == 1,
         "hash-copy does not alias the source");
    TEST(gl_value_get_int(eval_str("(len copy-target)")) == 2,
         "hash-copy is independently mutable");
}

void test_sort(void) {
    TEST(gl_value_get_int(eval_str("(get (sort [3 1 2]) 0)")) == 1, "sort array");
    TEST(gl_value_get_int(eval_str("(get (sort [3 1 2]) 2)")) == 3, "sort array last element");

    TEST(strcmp(gl_value_get_string(
                    eval_str("(car (sort-by (lambda (s) (len s)) (list \"ccc\" \"a\" \"bb\")))")),
                "a") == 0,
         "sort-by orders by the key");
    TEST(gl_value_get_int(
             eval_str("(car (car (sort-by car (list (list 2 \"b\") (list 1 \"a\")))))")) == 1,
         "sort-by with a builtin key");
    TEST(gl_value_get_bool(eval_str("(= (sort-by (lambda (x) 0) (list 3 1 2)) (list 3 1 2))")) == 1,
         "sort-by keeps equal keys in order");
    TEST(gl_value_get_int(eval_str("(get (sort-by (lambda (x) (- 0 x)) [3 1 2]) 0)")) == 3,
         "sort-by preserves the array type");
    TEST(eval_str("(sort-by identity nil)")->type == GL_VAL_NIL, "sort-by of nil");

    TEST(gl_value_get_int(eval_str("(car (sort (list 3 1 2) >))")) == 3, "sort with a predicate");
    TEST(gl_value_get_int(eval_str("(car (sort (list 1 2 3) (lambda (a b) nil)))")) == 1,
         "sort with an all-false predicate keeps the order");
    TEST(strcmp(gl_value_get_string(eval_str("(car (sort (list \"bb\" \"a\" \"ccc\") "
                                             "(lambda (a b) (< (len a) (len b)))))")),
                "a") == 0,
         "sort compares by a computed key");
    TEST(gl_value_get_int(eval_str("(car (car (sort (list (list 2 \"b\") (list 1 \"a\")) "
                                   "(lambda (x y) (< (car x) (car y))))))")) == 1,
         "sort with a predicate over records");
    TEST(eval_expr("(sort (list 1 2) (lambda (a b) (car 1)))") == NULL,
         "a failing predicate aborts the sort");
    TEST(gl_value_get_int(eval_str("(len (sort nil >))")) == 0, "sort of nil with a predicate");
    TEST(gl_value_get_int(eval_str("(car (sort '(3 1 2)))")) == 1, "sort list");
    TEST(gl_value_get_int(eval_str("(get (sort {5 4 6}) 1)")) == 5, "sort vector");
    TEST(strcmp(gl_value_get_string(eval_str("(get (sort (list \"b\" \"a\" \"c\")) 0)")), "a") == 0,
         "sort strings");
    TEST(eval_str("(sort nil)")->type == GL_VAL_NIL, "sort nil");
    TEST(gl_value_get_int(eval_str("(let ((v {3 1 2})) (sort v) (get v 0))")) == 3,
         "sort leaves the source collection unchanged");
}

// The type ranks define a total order across value kinds; every ordered
// comparison must agree with its mirror, and exactly one of <, > or = holds.
static int __test_total_order_pair(const char *lhs, const char *rhs) {
    char source[1024];
    int written = snprintf(source, sizeof(source),
                           "(let ((a %s) (b %s)) "
                           "(and (= (< a b) (> b a)) "
                           "(= (> a b) (< b a)) "
                           "(= (<= a b) (>= b a)) "
                           "(= (>= a b) (<= b a)) "
                           "(= (<= a b) (or (< a b) (= a b))) "
                           "(= (>= a b) (or (> a b) (= a b))) "
                           "(= (+ (if (< a b) 1 0) (if (> a b) 1 0) (if (= a b) 1 0)) 1)))",
                           lhs, rhs);
    if (written < 0 || (size_t)written >= sizeof(source)) {
        return 0;
    }
    gl_value_t *res = eval_str(source);
    return res != NULL && gl_value_get_bool(res) == 1;
}

// IEEE leaves NaN unordered: no ordered comparison with it may be true, while
// gl_value_compare still gives sorting a deterministic place for it.
static int __test_nan_unordered(const char *lhs, const char *rhs) {
    char source[512];
    int written = snprintf(source, sizeof(source),
                           "(let ((a %s) (b %s)) "
                           "(and (not (< a b)) (not (< b a)) "
                           "(not (> a b)) (not (> b a)) "
                           "(not (<= a b)) (not (<= b a)) "
                           "(not (>= a b)) (not (>= b a)) "
                           "(not (= a b)) (not (= b a))))",
                           lhs, rhs);
    if (written < 0 || (size_t)written >= sizeof(source)) {
        return 0;
    }
    gl_value_t *res = eval_str(source);
    return res != NULL && gl_value_get_bool(res) == 1;
}

void test_total_value_order(void) {
    const char *numbers[] = {"1", "1.5", "(pow 10 40)"};
    const char *kinds[] = {"nil", "\"text\"", "'sym",   "(list 1)",
                           "[1]", "{1}",      "(hash)", "(lambda (x) x)"};

    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); ++i) {
        for (size_t j = 0; j < sizeof(kinds) / sizeof(kinds[0]); ++j) {
            char label[160];
            snprintf(label, sizeof(label), "%s orders consistently with %s", numbers[i], kinds[j]);
            TEST(__test_total_order_pair(numbers[i], kinds[j]), label);
        }
    }

    // A shorter proper prefix sorts first, exactly like arrays and vectors; a
    // longer list must not also sort before its prefix.
    TEST(gl_value_get_bool(eval_str("(< (list 1) (list 1 2))")) == 1, "a list prefix sorts first");
    TEST(gl_value_get_bool(eval_str("(< (list 1 2) (list 1))")) == 0,
         "a longer list does not sort before its prefix");
    TEST(gl_value_get_bool(eval_str("(> (list 1 2) (list 1))")) == 1,
         "a longer list sorts after its prefix");
    TEST(gl_value_get_bool(eval_str("(<= (list 1) (list 1 2))")) == 1,
         "a list prefix is less than or equal to the longer list");
    TEST(gl_value_get_bool(eval_str("(= (list 1) (list 1 2))")) == 0,
         "a list prefix is not equal to the longer list");
    TEST(gl_value_get_bool(eval_str("(< (list 1 (list 2)) (list 1 (list 2) 3))")) == 1,
         "a nested list prefix sorts first");
    TEST(gl_value_get_bool(eval_str("(< (list 1 (list 2) 3) (list 1 (list 2)))")) == 0,
         "a nested longer list does not sort before its prefix");
    TEST(gl_value_get_bool(eval_str("(< [1] [1 2])")) == 1, "an array prefix sorts first");
    TEST(gl_value_get_bool(eval_str("(< [1 2] [1])")) == 0,
         "a longer array does not sort before its prefix");
    TEST(gl_value_get_bool(eval_str("(< {1} {1 2})")) == 1, "a vector prefix sorts first");
    TEST(gl_value_get_bool(eval_str("(< {1 2} {1})")) == 0,
         "a longer vector does not sort before its prefix");

    // NaN is unordered by every comparison but still has a deterministic place
    // in the sort order: after every other number.
    const char *nan = "(/ 0.0 0.0)";
    const char *nan_others[] = {"1",        "1.5", "(pow 10 40)", "nil",    "\"text\"",      "'sym",
                                "(list 1)", "[1]", "{1}",         "(hash)", "(lambda (x) x)"};
    for (size_t i = 0; i < sizeof(nan_others) / sizeof(nan_others[0]); ++i) {
        char label[160];
        snprintf(label, sizeof(label), "NaN is unordered with %s", nan_others[i]);
        TEST(__test_nan_unordered(nan, nan_others[i]), label);
    }
    TEST(__test_nan_unordered(nan, nan), "NaN is unordered with itself");
    TEST(gl_value_compare(eval_str("(sort (vector (/ 0.0 0.0) 2 \"a\" 1))"),
                          eval_str("(sort (vector 1 \"a\" 2 (/ 0.0 0.0)))")) == 0,
         "sorting with NaN does not depend on the input order");
    TEST(gl_value_compare(eval_str("(sort (list (/ 0.0 0.0) 2 1 nil 'sym))"),
                          eval_str("(sort (list 'sym nil 1 2 (/ 0.0 0.0)))")) == 0,
         "sorting a list with NaN does not depend on the input order");
    TEST(
        strcmp(gl_value_get_string(eval_str("(to-string (get (sort (vector 2 (/ 0.0 0.0) 1)) 2))")),
               "nan") == 0,
        "NaN sorts after finite numbers");

    // Mixed-type sorts have one fixed order, so swapping the input order cannot
    // change the relative order of the values.
    TEST(gl_value_get_bool(eval_str("(= (sort (vector \"a\" 1)) (sort (vector 1 \"a\")))")) == 1,
         "a mixed-type vector sorts deterministically");
    TEST(gl_value_get_bool(eval_str(
             "(= (sort (list \"a\" 1 nil 'sym [2])) (sort (list [2] 'sym nil 1 \"a\")))")) == 1,
         "a mixed-type list sorts deterministically");

    // A boolean key partitions the collection without reordering either group.
    TEST(gl_value_get_bool(eval_str("(= (sort-by even? '(1 2 3 4 5 6)) (list 1 3 5 2 4 6))")) == 1,
         "sort-by groups a boolean key stably");
    TEST(gl_value_get_bool(eval_str("(= (sort-by even? '(6 5 4 3 2 1)) (list 5 3 1 6 4 2))")) == 1,
         "sort-by keeps a reversed boolean partition stable");
    TEST(gl_value_get_bool(
             eval_str("(= (filter even? (sort-by even? '(1 2 3 4 5 6))) (list 2 4 6))")) == 1,
         "sort-by keeps evens in their original order");
    TEST(gl_value_get_bool(
             eval_str("(= (filter even? (sort-by even? '(6 5 4 3 2 1))) (list 6 4 2))")) == 1,
         "sort-by keeps reversed evens in their original order");
}

void test_let(void) {
    TEST(gl_value_get_int(eval_str("(let ((x 10) (y 20)) (+ x y))")) == 30, "Basic let");

    eval_str("(set x 1)");
    TEST(gl_value_get_int(eval_str("(let ((x 2) (y x)) y)")) == 1, "Parallel let evaluation");

    TEST(gl_value_get_int(eval_str("(let ((a 100)) (let ((b 200) (a 300)) (+ a b)))")) == 500,
         "Nested let shadowing");

    TEST(eval_str("(let (z) z)")->type == GL_VAL_NIL, "Bare symbol in let binds to nil");

    TEST(gl_value_get_int(eval_str("(let () 42)")) == 42, "Empty let bindings");

    TEST(eval_str("(let ((x 1)))")->type == GL_VAL_NIL, "Empty let body returns nil");

    TEST(gl_value_get_int(eval_str(
             "(let ((count 0)) (set count (+ count 5)) (set count (+ count 10)) count)")) == 15,
         "Mutation with set in let");

    eval_str("(defun make-adder (n) (let ((base n)) (lambda (x) (+ base x))))");
    eval_str("(set add5 (make-adder 5))");
    TEST(gl_value_get_int(eval_str("(add5 10)")) == 15, "Closure over let variable");
}

void test_let_star(void) {
    TEST(gl_value_get_int(eval_str("(let* ((x 10) (y 20)) (+ x y))")) == 30, "Basic let*");

    eval_str("(set x 1)");
    TEST(gl_value_get_int(eval_str("(let* ((x 2) (y x)) y)")) == 2, "Sequential let* evaluation");

    TEST(gl_value_get_int(eval_str("(let* ((a 5) (a (+ a 10))) a)")) == 15,
         "let* sequential shadowing");

    TEST(gl_value_get_int(
             eval_str("(let* ((a 1) (b (+ a 1)) (c (+ b 1)) (d (+ c 1))) (+ a b c d))")) == 10,
         "let* chained bindings");
}

void test_cons(void) {
    gl_value_t *c1 = eval_str("(cons 1 2)");
    TEST(c1 != NULL && c1->type == GL_VAL_CONS, "cons creates cons cell");
    TEST(gl_value_get_int(eval_str("(car (cons 1 2))")) == 1, "car of cons");
    TEST(gl_value_get_int(eval_str("(cdr (cons 1 2))")) == 2, "cdr of cons");

    TEST(gl_value_get_int(eval_str("(car (cons 42 nil))")) == 42, "car of cons with nil");
    TEST(eval_str("(cdr (cons 42 nil))")->type == GL_VAL_NIL, "cdr of cons with nil is nil");
}

void test_apply(void) {
    TEST(gl_value_get_int(eval_str("(apply + [1 2 3])")) == 6, "apply + on array");
    TEST(gl_value_get_int(eval_str("(apply * {2 3 4})")) == 24, "apply * on vector");
    TEST(gl_value_get_int(eval_str("(apply + 10 20 [1 2 3])")) == 36, "apply + with prefix args");
    TEST(gl_value_get_int(eval_str("(apply + 5 {10 20})")) == 35, "apply + with vector and prefix");

    eval_str("(defun test-sub (a b) (- a b))");
    TEST(gl_value_get_int(eval_str("(apply test-sub [10 3])")) == 7,
         "apply user function on array");
    TEST(gl_value_get_int(eval_str("(apply test-sub (list 10 3))")) == 7,
         "apply user function on list");
}

void test_read_eval(void) {
    TEST(gl_value_get_int(eval_str("(eval '(+ 1 2))")) == 3, "Eval of quoted form");

    TEST(gl_value_get_int(eval_str("(eval (read \"(+ 1 2)\"))")) == 3, "Eval of read form");

    char *printed = gl_value_to_string(eval_str("(read \"'(1 2)\")"));
    TEST(strcmp(printed, "(quote (1 2))") == 0, "Read keeps quote as data");
    free(printed);

    printed = gl_value_to_string(eval_str("(read \"#'f\")"));
    TEST(strcmp(printed, "(function f)") == 0, "Read keeps function sugar as data");
    free(printed);

    gl_value_t *arr = eval_str("(read \"[1 2]\")");
    TEST(arr->type == GL_VAL_ARRAY, "Read array type");
    TEST(gl_value_get_array(arr)->size == 2, "Read array size");
    TEST(gl_value_get_int(gl_value_get_array(arr)->data[1]) == 2, "Read array element");

    TEST(eval_str("(read \"{1 2}\")")->type == GL_VAL_VECTOR, "Read vector type");

    TEST(eval_str("(eval (read \"(defun sq (x) (* x x))\"))") != NULL, "Eval defines a function");
    TEST(gl_value_get_int(eval_str("(eval (read \"(sq 5)\"))")) == 25,
         "Eval calls a defined function");

    TEST(gl_value_get_int(eval_str("(let ((x 4)) (eval (read \"(* x x)\")))")) == 16,
         "Eval sees let binding");

    TEST(gl_value_get_bool(eval_str("(eq (eval \"a\\\\b\") \"a\\\\b\")")) == 1,
         "Eval preserves string contents");

    printed = gl_value_to_string(eval_str("(read \"(1 (2 3) [4 5] {6})\")"));
    TEST(strcmp(printed, "(1 (2 3) [4 5] {6})") == 0, "Read preserves nested syntax");
    free(printed);

    TEST(gl_value_get_int(eval_str("(get (eval (read \"[1 (+ 1 2)]\")) 1)")) == 3,
         "Eval of a read array");
    TEST(gl_value_get_bool(eval_str("(= (eval (read \"{1 2}\")) {1 2})")) == 1,
         "Eval of a read vector");
    TEST(eval_expr("(eval car)") == NULL, "Eval rejects a builtin");

    TEST(eval_str("(read \"\")")->type == GL_VAL_NIL, "Empty input reads as nil");
    TEST(gl_value_get_int(eval_str("(read \"1 2\")")) == 1, "Trailing text is ignored");

    TEST(eval_expr("(read \"(1 2\")") == NULL, "Read reports a syntax error");
    TEST(eval_expr("(eval sq)") == NULL, "Eval rejects a function");
}

void test_quasiquote(void) {
    TEST(gl_value_get_bool(eval_str("(= `(1 2 3) '(1 2 3))")) == 1, "quasiquote literal list");
    TEST(eval_str("`()")->type == GL_VAL_NIL, "quasiquote empty list");

    eval_str("(set qq-x 10)");
    TEST(gl_value_get_bool(eval_str("(= `(1 ,qq-x 3) '(1 10 3))")) == 1, "unquote");
    TEST(gl_value_get_bool(eval_str("(= `(1 ,@(list 2 3) 4) '(1 2 3 4))")) == 1,
         "unquote-splicing a list");
    TEST(gl_value_get_bool(eval_str("(= `(1 ,@[2 3] 4) '(1 2 3 4))")) == 1,
         "unquote-splicing an array");
    TEST(gl_value_get_bool(eval_str("(= `(1 ,@{2 3} 4) '(1 2 3 4))")) == 1,
         "unquote-splicing a vector");
    TEST(gl_value_get_bool(eval_str("(= `(1 ,@nil 2) '(1 2))")) == 1, "unquote-splicing nil");

    TEST(gl_value_get_bool(eval_str("(= `(a `(b ,qq-x)) '(a (quasiquote (b (unquote qq-x)))))")) ==
             1,
         "nested quasiquote keeps inner unquote as data");
    TEST(gl_value_get_bool(eval_str("(= `[,qq-x 2] [10 2])")) == 1, "unquote in an array");
    TEST(gl_value_get_bool(eval_str("(= `{,qq-x 2} {10 2})")) == 1, "unquote in a vector");
    TEST(gl_value_get_bool(eval_str("(= `[,@(list 1 2) 3] [1 2 3])")) == 1,
         "unquote-splicing in an array");

    TEST(eval_expr("`,@(list 1 2)") == NULL, "splicing outside a sequence fails");
    TEST(eval_expr(",qq-x") == NULL, "unquote outside quasiquote fails");
    TEST(eval_expr(",@(list 1)") == NULL, "unquote-splicing outside quasiquote fails");
    TEST(eval_expr("`(1 ,@42)") == NULL, "splicing a non-sequence fails");
    TEST(eval_expr("`(1 ,@(cons 1 2))") == NULL, "splicing an improper list fails");
}

void test_macros(void) {
    TEST(eval_str("(defmacro my-unless (test &rest body) `(if ,test nil (progn ,@body)))") != NULL,
         "defmacro defines a macro");
    TEST(gl_value_get_int(eval_str("(my-unless nil 1 2)")) == 2, "macro expands and evaluates");
    TEST(gl_value_get_int(eval_str("(let ((n 5)) (my-unless nil n))")) == 5,
         "macro expansion sees the caller environment");

    TEST(gl_value_get_bool(eval_str("(macro? my-unless)")) == 1, "macro? on a macro");
    TEST(gl_value_get_bool(eval_str("(function? my-unless)")) == 0, "macro is not a function");
    TEST(gl_value_get_bool(eval_str("(= (typeof my-unless) macro-t)")) == 1, "typeof macro");
    TEST(gl_value_get_bool(eval_str("(= my-unless my-unless)")) == 1, "macro identity equality");
    TEST(gl_value_get_bool(eval_str("(macro? (id my-unless))")) == 1,
         "copying a macro preserves its type");

    char *printed = gl_value_to_string(eval_str("(macroexpand-1 '(my-unless nil 1 2))"));
    TEST(strcmp(printed, "(if nil nil (progn 1 2))") == 0, "macroexpand-1 expands one step");
    free(printed);

    printed = gl_value_to_string(eval_str("(macroexpand-1 '(1 2))"));
    TEST(strcmp(printed, "(1 2)") == 0, "macroexpand-1 leaves non-macros alone");
    free(printed);

    eval_str("(defmacro m1 (x) `(m2 ,x))");
    eval_str("(defmacro m2 (x) `(+ ,x 1))");
    printed = gl_value_to_string(eval_str("(macroexpand '(m1 41))"));
    TEST(strcmp(printed, "(+ 41 1)") == 0, "macroexpand expands repeatedly");
    free(printed);
    TEST(gl_value_get_int(eval_str("(m1 41)")) == 42, "nested macro evaluates");

    eval_str("(defmacro with-temp (value &rest body) "
             "  (let ((tmp (gensym \"tmp\"))) `(let ((,tmp ,value)) ,@body)))");
    TEST(gl_value_get_int(eval_str("(let ((tmp 7)) (with-temp 1 tmp))")) == 7,
         "gensym prevents macro capture");
    TEST(gl_value_get_int(eval_str("(with-temp 5 (+ 1 2))")) == 3, "macro body forms");

    TEST(gl_value_get_int(
             eval_str("(let ((n 3)) (defmacro local-m (x) `(+ ,x 10)) (local-m n))")) == 13,
         "local macro is callable in its scope");
    TEST(eval_expr("(local-m 1)") == NULL, "local macro is not visible outside its scope");

    TEST(eval_expr("(apply my-unless (list nil 1))") == NULL, "apply rejects a macro");

    eval_str("(defmacro no-args () 1)");
    TEST(eval_expr("(no-args 2)") == NULL, "macro arity is checked");

    eval_str("(defmacro endless-macro () '(endless-macro))");
    TEST(eval_expr("(endless-macro)") == NULL, "runaway macro expansion reports an error");

    eval_str("(defmacro endless-tail () '(endless-tail))");
    eval_str("(defun tail-macro-loop () (endless-tail))");
    TEST(eval_expr("(tail-macro-loop)") == NULL, "runaway tail macro expansion reports an error");

    // A macro call is expanded once and reused: the loop must still run every
    // iteration, and redefining the macro must discard the cached expansion.
    eval_str("(defmacro cached-bump (place) `(set ,place (+ ,place 1)))");
    TEST(gl_value_get_int(eval_str("(let ((i 0) (n 0)) "
                                   "(while (< i 1000) (cached-bump n) (set i (+ i 1))) n)")) ==
             1000,
         "a macro cached in a loop counts every iteration");
    TEST(gl_value_get_int(eval_str("(let ((i 0) (n 0)) "
                                   "(while (< i 100) "
                                   "(cond ((= (% i 2) 0) (incf n)) (t (incf n 2))) "
                                   "(set i (+ i 1))) n)")) == 150,
         "cond and incf cached in a loop count every iteration");

    eval_str("(defmacro cached-redef () 1)");
    eval_str("(defun cached-redef-call () (cached-redef))");
    TEST(gl_value_get_int(eval_str("(cached-redef-call)")) == 1,
         "a macro call uses its cached expansion");
    eval_str("(defmacro cached-redef () 2)");
    TEST(gl_value_get_int(eval_str("(cached-redef-call)")) == 2,
         "redefining a macro invalidates the cached expansion");

    TEST(gl_value_get_int(
             eval_str("(set cached-i 0) (set cached-ok t) "
                      "(while (< cached-i 200) "
                      "  (defmacro cached-redef () cached-i) "
                      "  (if (not (= (cached-redef-call) cached-i)) (set cached-ok nil)) "
                      "  (defun cached-redef () nil) (pragma gc-collect) "
                      "  (set cached-i (+ cached-i 1))) (if cached-ok cached-i -1)")) == 200,
         "Macro redefinition survives allocator address reuse");

    eval_str("(defmacro cached-runaway () '(cached-runaway))");
    eval_str("(defun cached-runaway-call () (cached-runaway))");
    TEST(eval_expr("(cached-runaway-call)") == NULL,
         "a recursive macro still hits the expansion limit");

    // The cache holds syntax, not values: a self-containing value passed through
    // a cached expansion is the same value afterwards.
    eval_str("(set cached-cycle {})");
    eval_str("(push cached-cycle cached-cycle)");
    eval_str("(defmacro cached-hold (x) x)");
    eval_str("(defun cached-hold-value () (cached-hold cached-cycle))");
    TEST(gl_value_compare(eval_str("(cached-hold-value)"), eval_str("cached-cycle")) == 0,
         "a cached expansion leaves a self-containing value intact");
    TEST(eval_str("(eval cached-cycle)") == NULL,
         "a self-containing value still cannot be evaluated as code");
}

void test_load_relative(void) {
    gl_value_t *r1 = eval_str("(load \"tests/load_test/top.lisp\")");
    TEST(r1 != NULL, "load top.lisp succeeds");
    TEST(gl_value_get_int(eval_str("(top-marker)")) == 12346,
         "top.lisp successfully loaded nested/sub.lisp relatively");

    gl_value_t *r2 = eval_str("(load \"tests/load_test/nested/relative_up.lisp\")");
    TEST(r2 != NULL, "load relative_up.lisp succeeds");
    TEST(gl_value_get_int(eval_str("(sibling-marker)")) == 999,
         "relative_up.lisp successfully loaded ../sibling.lisp relatively");
}

void test_load_failure(void) {
    char path[512];
    int created = gl_test_make_temp(path, sizeof(path));
    TEST(created == 0, "create temporary load file");
    if (created != 0) {
        return;
    }

    FILE *file = fopen(path, "w");
    TEST(file != NULL, "write temporary load file");
    if (!file) {
        remove(path);
        return;
    }
    fputs("(undefined-function 1)", file);
    fclose(file);

    char src[512];
    snprintf(src, sizeof(src), "(load \"%s\")", path);
    TEST(eval_str(src) == NULL, "failed load returns NULL");
    TEST(!gl_call_stack_initialized || gl_call_stack.size == 0, "failed load leaves no call frame");
    TEST(gl_value_get_int(eval_str("(+ 1 2)")) == 3, "evaluation after failed load");

    file = fopen(path, "w");
    TEST(file != NULL, "rewrite temporary load file");
    if (file) {
        fputs("(set after-load 7)", file);
        fclose(file);
    }
    TEST(eval_str(src) != NULL, "load after failed load");
    TEST(gl_value_get_int(eval_str("after-load")) == 7, "later load evaluated");

    remove(path);
}

void test_stdlib(void) {
    TEST(gl_load_stdlib() == 0, "gl_load_stdlib succeeds");

    // Core predicates
    TEST(gl_value_get_bool(eval_str("(null? nil)")) == 1, "null? on nil");
    TEST(gl_value_get_bool(eval_str("(null? 1)")) == 0, "null? on non-nil");
    TEST(gl_value_get_bool(eval_str("(not t)")) == 0, "not t");
    TEST(gl_value_get_bool(eval_str("(not nil)")) == 1, "not nil");
    TEST(gl_value_get_bool(eval_str("(zero? 0)")) == 1, "zero? on 0");
    TEST(gl_value_get_bool(eval_str("(zero? 5)")) == 0, "zero? on 5");
    TEST(gl_value_get_bool(eval_str("(pos? 5)")) == 1, "pos? on 5");
    TEST(gl_value_get_bool(eval_str("(pos? -5)")) == 0, "pos? on -5");
    TEST(gl_value_get_bool(eval_str("(neg? -5)")) == 1, "neg? on -5");
    TEST(gl_value_get_bool(eval_str("(neg? 5)")) == 0, "neg? on 5");
    TEST(gl_value_get_bool(eval_str("(even? 4)")) == 1, "even? on 4");
    TEST(gl_value_get_bool(eval_str("(even? 5)")) == 0, "even? on 5");
    TEST(gl_value_get_bool(eval_str("(odd? 5)")) == 1, "odd? on 5");
    TEST(gl_value_get_bool(eval_str("(odd? 4)")) == 0, "odd? on 4");
    TEST(gl_value_get_int(eval_str("(id 42)")) == 42, "id function");

    // Math
    TEST(gl_value_get_int(eval_str("(1+ 5)")) == 6, "1+");
    TEST(gl_value_get_int(eval_str("(1- 5)")) == 4, "1-");
    TEST(gl_value_get_int(eval_str("(abs -10)")) == 10, "abs negative");
    TEST(gl_value_get_int(eval_str("(abs 10)")) == 10, "abs positive");
    TEST(gl_value_get_int(eval_str("(min 3 7)")) == 3, "min");
    TEST(gl_value_get_int(eval_str("(max 3 7)")) == 7, "max");
    TEST(gl_value_get_int(eval_str("(clamp 5 10 20)")) == 10, "clamp lower");
    TEST(gl_value_get_int(eval_str("(clamp 15 10 20)")) == 15, "clamp middle");
    TEST(gl_value_get_int(eval_str("(clamp 25 10 20)")) == 20, "clamp upper");

    // List
    TEST(gl_value_get_int(eval_str("(cadr (list 1 2 3))")) == 2, "cadr");
    TEST(gl_value_get_int(eval_str("(caddr (list 1 2 3))")) == 3, "caddr");
    TEST(gl_value_get_bool(eval_str("(= (reverse (list 1 2 3)) (list 3 2 1))")) == 1, "reverse");
    TEST(gl_value_get_bool(eval_str("(= (append (list 1 2) (list 3 4)) (list 1 2 3 4))")) == 1,
         "append");
    TEST(gl_value_get_int(eval_str("(car (member 2 (list 1 2 3)))")) == 2, "member found");
    TEST(eval_str("(member 5 (list 1 2 3))")->type == GL_VAL_NIL, "member not found");

    // Conversions
    TEST(gl_value_get_bool(eval_str("(= (to-array (list 1 2 3)) [1 2 3])")) == 1, "to-array");
    TEST(gl_value_get_bool(eval_str("(= (to-vector [1 2 3]) {1 2 3})")) == 1, "to-vector");
    TEST(gl_value_get_bool(eval_str("(= (to-list [1 2 3]) (list 1 2 3))")) == 1, "to-list");

    // Higher-order functions
    // map
    TEST(gl_value_get_bool(eval_str("(= (map 1+ (list 1 2 3)) (list 2 3 4))")) == 1, "map on list");
    TEST(gl_value_get_bool(eval_str("(= (map 1+ [1 2 3]) [2 3 4])")) == 1, "map on array");
    TEST(gl_value_get_bool(eval_str("(= (map 1+ {1 2 3}) {2 3 4})")) == 1, "map on vector");

    // filter
    TEST(gl_value_get_bool(eval_str("(= (filter even? (list 1 2 3 4 5 6)) (list 2 4 6))")) == 1,
         "filter on list");
    TEST(gl_value_get_bool(eval_str("(= (filter even? [1 2 3 4 5 6]) [2 4 6])")) == 1,
         "filter on array");
    TEST(gl_value_get_bool(eval_str("(= (filter odd? {1 2 3 4 5 6}) {1 3 5})")) == 1,
         "filter on vector");
    TEST(gl_value_get_bool(eval_str(
             "(= (map (lambda (c) (string-append c c)) \"ab\") (list \"aa\" \"bb\"))")) == 1,
         "map on string yields a list");
    TEST(gl_value_get_bool(
             eval_str("(= (filter (lambda (c) (not (= c \"b\"))) \"abcb\") \"ac\")")) == 1,
         "filter on string yields a string");
    TEST(eval_str("(map 1+ (hash))") == NULL, "map on a hash map is a type error");
    TEST(eval_str("(filter even? (hash))") == NULL, "filter on a hash map is a type error");
    TEST(eval_str("(map 1+ 42)") == NULL, "map on an integer is a type error");

    // reduce
    TEST(gl_value_get_int(eval_str("(reduce + (list 1 2 3 4) 0)")) == 10, "reduce + on list");
    TEST(gl_value_get_int(eval_str("(reduce * [1 2 3 4] 1)")) == 24, "reduce * on array");
    TEST(gl_value_get_int(eval_str("(reduce min {5 2 8 1 9} 999)")) == 1, "reduce min on vector");

    // any? / all?
    TEST(gl_value_get_bool(eval_str("(any? even? [1 3 5 6])")) == 1, "any? true");
    TEST(gl_value_get_bool(eval_str("(any? even? [1 3 5 7])")) == 0, "any? false");
    TEST(gl_value_get_bool(eval_str("(all? even? [2 4 6 8])")) == 1, "all? true");
    TEST(gl_value_get_bool(eval_str("(all? even? [2 4 5 8])")) == 0, "all? false");
}

void test_pragma(void) {
    // gc-allocated returns integer >= 0
    gl_value_t *alloc = eval_str("(pragma gc-allocated)");
    TEST(alloc != NULL && alloc->type == GL_VAL_INT, "pragma gc-allocated returns int");
    TEST(gl_value_get_int(alloc) >= 0, "pragma gc-allocated >= 0");

    // gc-collect returns nil
    gl_value_t *coll = eval_str("(pragma gc-collect)");
    TEST(coll != NULL && coll->type == GL_VAL_NIL, "pragma gc-collect returns nil");

    // gc-enabled?
    TEST(gl_value_get_bool(eval_str("(pragma gc-enabled?)")) == 1,
         "pragma gc-enabled? initially true");

    // gc-toggle without args flips flag
    TEST(gl_value_get_bool(eval_str("(pragma gc-toggle)")) == 0, "pragma gc-toggle flips to false");
    TEST(gl_value_get_bool(eval_str("(pragma gc-enabled?)")) == 0, "pragma gc-enabled? is false");
    TEST(gl_value_get_bool(eval_str("(pragma gc-toggle)")) == 1,
         "pragma gc-toggle flips back to true");
    TEST(gl_value_get_bool(eval_str("(pragma gc-enabled?)")) == 1, "pragma gc-enabled? is true");

    // gc-toggle with arg sets flag explicitly
    TEST(gl_value_get_bool(eval_str("(pragma gc-toggle nil)")) == 0, "pragma gc-toggle nil");
    TEST(gl_value_get_bool(eval_str("(pragma gc-enabled?)")) == 0, "pragma gc-enabled? after nil");
    TEST(gl_value_get_bool(eval_str("(pragma gc-toggle t)")) == 1, "pragma gc-toggle t");
    TEST(gl_value_get_bool(eval_str("(pragma gc-enabled?)")) == 1, "pragma gc-enabled? after t");
}

void test_cond(void) {
    // Empty cond returns nil
    gl_value_t *v_empty = eval_str("(cond)");
    TEST(v_empty != NULL && v_empty->type == GL_VAL_NIL, "cond empty");

    // Single matching clause
    gl_value_t *v1 = eval_str("(cond (t 42))");
    TEST(v1 != NULL && gl_value_get_int(v1) == 42, "cond (t 42)");

    // First matching clause chosen
    gl_value_t *v2 = eval_str("(cond ((= 1 1) \"first\") ((= 2 2) \"second\"))");
    TEST(v2 != NULL && strcmp(v2->val, "first") == 0, "cond first match");

    // Second matching clause chosen
    gl_value_t *v3 = eval_str("(cond ((= 1 2) \"first\") ((= 2 2) \"second\"))");
    TEST(v3 != NULL && strcmp(v3->val, "second") == 0, "cond second match");

    // No matching clause returns nil
    gl_value_t *v_nomatch = eval_str("(cond ((= 1 2) 10) ((= 3 4) 20))");
    TEST(v_nomatch != NULL && v_nomatch->type == GL_VAL_NIL, "cond no match returns nil");

    // 'else' clause
    gl_value_t *v_else = eval_str("(cond ((= 1 2) \"no\") (else \"yes\"))");
    TEST(v_else != NULL && strcmp(v_else->val, "yes") == 0, "cond else clause");

    // Single-expression clause returns condition value
    gl_value_t *v_single = eval_str("(cond (nil) (55))");
    TEST(v_single != NULL && gl_value_get_int(v_single) == 55, "cond single-expression clause");

    // Multi-expression clause body (evaluated in sequence)
    gl_value_t *v_multi = eval_str("(let ((x 1)) (cond (t (set x (+ x 10)) (set x (* x 2)) x)))");
    TEST(v_multi != NULL && gl_value_get_int(v_multi) == 22, "cond multi-expression body");

    // Short-circuit: false branch expressions are not evaluated
    eval_str("(set test_flag 0)");
    eval_str("(cond (nil (set test_flag 99)) (t (set test_flag 1)))");
    TEST(gl_value_get_int(eval_str("test_flag")) == 1, "cond short-circuit");
}

void test_optional_and_rest(void) {
    // 1. Bare &optional parameter defaults to nil
    eval_str("(defun opt1 (a &optional b) (list a b))");
    TEST(gl_value_get_bool(eval_str("(= (opt1 1) (list 1 nil))")) == 1, "opt bare omitted");
    TEST(gl_value_get_bool(eval_str("(= (opt1 1 2) (list 1 2))")) == 1, "opt bare provided");

    // 2. &optional with default value
    eval_str("(defun opt2 (a &optional (b 10)) (+ a b))");
    TEST(gl_value_get_int(eval_str("(opt2 5)")) == 15, "opt default omitted");
    TEST(gl_value_get_int(eval_str("(opt2 5 20)")) == 25, "opt default provided");

    // 3. &optional default referencing earlier parameter
    eval_str("(defun rect (w &optional (h w)) (list w h))");
    TEST(gl_value_get_bool(eval_str("(= (rect 7) (list 7 7))")) == 1,
         "opt default referencing param");
    TEST(gl_value_get_bool(eval_str("(= (rect 7 3) (list 7 3))")) == 1, "opt default overridden");

    // 4. Multiple &optional parameters
    eval_str("(defun multi-opt (a &optional (b 2) (c 3)) (+ a (* b c)))");
    TEST(gl_value_get_int(eval_str("(multi-opt 1)")) == 7, "multi-opt 1 arg");
    TEST(gl_value_get_int(eval_str("(multi-opt 1 10)")) == 31, "multi-opt 2 args");
    TEST(gl_value_get_int(eval_str("(multi-opt 1 10 5)")) == 51, "multi-opt 3 args");

    // 5. Basic &rest
    eval_str("(defun rest-fn (&rest args) args)");
    TEST(eval_str("(rest-fn)")->type == GL_VAL_NIL, "rest empty is nil");
    TEST(gl_value_get_bool(eval_str("(= (rest-fn 1 2 3) (list 1 2 3))")) == 1,
         "rest non-empty list");

    // 6. Required + &rest
    eval_str("(defun req-rest (first &rest others) (list first others))");
    TEST(gl_value_get_bool(eval_str("(= (req-rest 10) (list 10 nil))")) == 1, "req-rest no rest");
    TEST(gl_value_get_bool(eval_str("(= (req-rest 10 20 30) (list 10 (list 20 30)))")) == 1,
         "req-rest with rest");

    // 7. Required + &optional + &rest
    eval_str("(defun full-fn (a &optional (b 100) &rest c) (list a b c))");
    TEST(gl_value_get_bool(eval_str("(= (full-fn 1) (list 1 100 nil))")) == 1, "full-fn 1 arg");
    TEST(gl_value_get_bool(eval_str("(= (full-fn 1 2) (list 1 2 nil))")) == 1, "full-fn 2 args");
    TEST(gl_value_get_bool(eval_str("(= (full-fn 1 2 3 4) (list 1 2 (list 3 4)))")) == 1,
         "full-fn 4 args");

    // 8. Anonymous lambda with &optional and &rest
    TEST(gl_value_get_int(eval_str("((lambda (x &optional (y 5)) (+ x y)) 10)")) == 15,
         "lambda &optional");
    TEST(gl_value_get_bool(eval_str("(= ((lambda (&rest r) r) 1 2) (list 1 2))")) == 1,
         "lambda &rest");

    // 9. apply with &rest function
    TEST(gl_value_get_bool(eval_str("(= (apply rest-fn [1 2 3 4]) (list 1 2 3 4))")) == 1,
         "apply with &rest");
}

void test_for(void) {
    // 1. Iterating over list
    eval_str("(set sum 0)");
    eval_str("(for (x (list 1 2 3 4)) (set sum (+ sum x)))");
    TEST(gl_value_get_int(eval_str("sum")) == 10, "for over list");

    // 2. Iterating over array
    eval_str("(set sum 0)");
    eval_str("(for (x [10 20 30]) (set sum (+ sum x)))");
    TEST(gl_value_get_int(eval_str("sum")) == 60, "for over array");

    // 3. Iterating over vector
    eval_str("(set out {})");
    eval_str("(for (x {1 2 3}) (push out (* x 2)))");
    TEST(gl_value_get_bool(eval_str("(= out {2 4 6})")) == 1, "for over vector");

    // 4. Iterating over string
    eval_str("(set count 0)");
    eval_str("(for (ch \"hello\") (set count (+ count 1)))");
    TEST(gl_value_get_int(eval_str("count")) == 5, "for over string");

    // 5. Empty collections do not execute body
    eval_str("(set ran 0)");
    eval_str("(for (x nil) (set ran 1))");
    TEST(gl_value_get_int(eval_str("ran")) == 0, "for over nil");

    eval_str("(for (x []) (set ran 1))");
    TEST(gl_value_get_int(eval_str("ran")) == 0, "for over empty array");

    // 6. for returns nil
    gl_value_t *v_ret = eval_str("(for (x [1 2 3]) x)");
    TEST(v_ret != NULL && v_ret->type == GL_VAL_NIL, "for returns nil");

    // 7. Scoping: variable is local to for loop
    eval_str("(set i 999)");
    eval_str("(for (i [1 2 3]) nil)");
    TEST(gl_value_get_int(eval_str("i")) == 999, "for variable does not leak");
}

void test_update_macros(void) {
    eval_str("(set upd-counter 0)");
    TEST(gl_value_get_int(eval_str("(incf upd-counter)")) == 1, "incf returns the new value");
    TEST(gl_value_get_int(eval_str("upd-counter")) == 1, "incf updates the binding");
    TEST(gl_value_get_int(eval_str("(incf upd-counter 10)")) == 11, "incf with a delta");
    TEST(gl_value_get_int(eval_str("(decf upd-counter)")) == 10, "decf returns the new value");
    TEST(gl_value_get_int(eval_str("(decf upd-counter 4)")) == 6, "decf with a delta");
    TEST(gl_value_get_int(eval_str("upd-counter")) == 6, "decf updates the binding");

    // The macro expands to set, so it updates locals as well as globals.
    TEST(gl_value_get_int(eval_str("(let ((n 1)) (incf n 2) n)")) == 3, "incf on a let binding");
    eval_str("(defun bump (n) (incf n) n)");
    TEST(gl_value_get_int(eval_str("(bump 41)")) == 42, "incf on a parameter");

    // The delta is evaluated once, not once per mention.
    eval_str("(set upd-evals 0)");
    eval_str("(defun next-delta () (set upd-evals (+ upd-evals 1)) 5)");
    TEST(gl_value_get_int(eval_str("(let ((n 0)) (incf n (next-delta)) n)")) == 5,
         "incf applies the delta");
    TEST(gl_value_get_int(eval_str("upd-evals")) == 1, "incf evaluates the delta once");
}

void test_control_forms(void) {
    TEST(eval_expr("(let ((i 0)) (while (< i 3) (len 5)))") == NULL,
         "While stops when the body fails");
    TEST(eval_expr("(while (len 5) 0)") == NULL, "While stops when the condition fails");
    TEST(gl_value_get_int(eval_str("(let ((i 0)) (while (< i 3) (set i (+ i 1))) i)")) == 3,
         "While still runs normally");

    eval_str("(defun cond-count (n) (cond ((= n 0) 0) (else (cond-count (- n 1)))))");
    TEST(gl_value_get_int(eval_str("(cond-count 5000)")) == 0,
         "tail recursion through cond runs in constant stack");
    TEST(gl_value_get_int(eval_str("(when t 1 2 3)")) == 3, "When returns last body value");
    gl_value_t *when_nil = eval_str("(when nil 1)");
    TEST(when_nil != NULL && when_nil->type == GL_VAL_NIL, "When false returns nil");

    eval_str("(set when_ran 0)");
    eval_str("(when nil (set when_ran 1))");
    TEST(gl_value_get_int(eval_str("when_ran")) == 0, "When false skips body");

    TEST(gl_value_get_int(eval_str("(unless nil 1 2 3)")) == 3, "Unless returns last body value");
    gl_value_t *unless_nil = eval_str("(unless t 1)");
    TEST(unless_nil != NULL && unless_nil->type == GL_VAL_NIL, "Unless true returns nil");

    eval_str("(set unless_ran 0)");
    eval_str("(unless t (set unless_ran 1))");
    TEST(gl_value_get_int(eval_str("unless_ran")) == 0, "Unless true skips body");

    TEST(gl_value_get_int(eval_str("(case 2 (1 10) (2 20) (3 30))")) == 20, "Case matching key");
    TEST(gl_value_get_int(eval_str("(case 9 (1 10) (else 99))")) == 99, "Case else clause");
    gl_value_t *case_nil = eval_str("(case 9 (1 10) (2 20))");
    TEST(case_nil != NULL && case_nil->type == GL_VAL_NIL, "Case no match returns nil");
    TEST(gl_value_get_int(eval_str("(case 1 (1 10) (1 20))")) == 10, "Case first match wins");
    TEST(gl_value_get_int(eval_str("(case 2 ((+ 1 1) 20) (else 99))")) == 20, "Case evaluated key");

    eval_str("(set case_ran 0)");
    eval_str("(case 1 (1 (set case_ran 1)) (2 (set case_ran 2)))");
    TEST(gl_value_get_int(eval_str("case_ran")) == 1, "Case skips other bodies");

    eval_str("(set case_val_calls 0)");
    eval_str("(case (progn (set case_val_calls (+ case_val_calls 1)) 2) (1 10) (2 20))");
    TEST(gl_value_get_int(eval_str("case_val_calls")) == 1, "Case evaluates its value once");

    eval_str("(set case_key_calls 0)");
    TEST(gl_value_get_int(
             eval_str("(case 2 ((progn (set case_key_calls (+ case_key_calls 1)) 1) 10) "
                      "        ((progn (set case_key_calls (+ case_key_calls 1)) 2) 20) "
                      "        ((progn (set case_key_calls (+ case_key_calls 1)) 3) 30))")) == 20,
         "Case evaluates keys until the match");
    TEST(gl_value_get_int(eval_str("case_key_calls")) == 2, "Case skips later keys");

    eval_str("(set cond_calls 0)");
    TEST(gl_value_get_int(eval_str(
             "(cond ((progn (set cond_calls (+ cond_calls 1)) nil) 1) (else cond_calls))")) == 1,
         "Cond evaluates a test once");

    eval_str("(set dot_count_calls 0)");
    eval_str("(dotimes (i (progn (set dot_count_calls (+ dot_count_calls 1)) 3) nil))");
    TEST(gl_value_get_int(eval_str("dot_count_calls")) == 1, "Dotimes evaluates count once");

    eval_str("(set dot_seq nil)");
    eval_str("(dotimes (i 3) (set dot_seq (cons i dot_seq)))");
    TEST(gl_value_get_bool(eval_str("(= dot_seq (list 2 1 0))")) == 1, "Dotimes counter values");
    TEST(gl_value_get_int(eval_str("(dotimes (i 4 i))")) == 3, "Dotimes result sees final binding");

    eval_str("(set dot_ran 0)");
    gl_value_t *dot_nil = eval_str("(dotimes (i 0) (set dot_ran 1))");
    TEST(gl_value_get_int(eval_str("dot_ran")) == 0, "Dotimes zero count skips body");
    TEST(dot_nil != NULL && dot_nil->type == GL_VAL_NIL, "Dotimes zero count returns nil");
    TEST(gl_value_get_int(eval_str("(dotimes (i 0 i))")) == 0,
         "Dotimes zero count result sees binding");

    TEST(eval_str("(dotimes (i 1.5) nil)") == NULL, "Dotimes non-integer count fails");
    TEST(eval_str("(dotimes (i -1) nil)") == NULL, "Dotimes negative count fails");
    TEST(eval_str("(dotimes (t 1) nil)") == NULL, "Dotimes does not shadow constants");

    TEST(gl_value_get_int(eval_str("(let ((n 10)) (when t n))")) == 10, "When sees let binding");
    TEST(gl_value_get_int(eval_str("(let ((n 10)) (dotimes (i 1 n)))")) == 10,
         "Dotimes sees let binding");
    TEST(gl_value_get_int(eval_str("(let ((n 10)) (dotimes (i 1) (set n (+ n 1))) n)")) == 11,
         "Dotimes body sees let binding");
}

void test_add_to_list(void) {
    // 1. Add to uninitialized / nil variable
    eval_str("(set my_l nil)");
    eval_str("(add-to-list my_l 10)");
    TEST(gl_value_get_bool(eval_str("(= my_l (list 10))")) == 1, "add-to-list to nil");

    // 2. Add to beginning by default (cons)
    eval_str("(add-to-list my_l 20)");
    TEST(gl_value_get_bool(eval_str("(= my_l (list 20 10))")) == 1, "add-to-list prepends");

    // 3. Do not add duplicate
    eval_str("(add-to-list my_l 10)");
    TEST(gl_value_get_bool(eval_str("(= my_l (list 20 10))")) == 1,
         "add-to-list ignores duplicate");

    // 4. Add to end when append is true
    eval_str("(add-to-list my_l 30 t)");
    TEST(gl_value_get_bool(eval_str("(= my_l (list 20 10 30))")) == 1, "add-to-list appends");

    // 5. Quoted symbol syntax
    eval_str("(add-to-list 'my_l 40)");
    TEST(gl_value_get_bool(eval_str("(= my_l (list 40 20 10 30))")) == 1,
         "add-to-list with quoted symbol");

    // 6. Return value is the updated list
    gl_value_t *ret = eval_str("(add-to-list my_l 50)");
    TEST(ret != NULL && gl_value_get_bool(eval_str("(= my_l (list 50 40 20 10 30))")) == 1,
         "add-to-list returns updated list");

    // 7. Scoping: updates local binding in let
    eval_str("(set outer (list 1 2))");
    eval_str("(let ((outer (list 10 20))) (add-to-list outer 30) (assert (= outer (list 30 10 "
             "20))))");
    TEST(gl_value_get_bool(eval_str("(= outer (list 1 2))")) == 1,
         "add-to-list respects lexical scope");
}

void test_defconst(void) {
    // 1. Defining a constant and reading it
    gl_value_t *v = eval_str("(defconst pi 3.14159)");
    TEST(v != NULL && v->type == GL_VAL_FLOAT, "defconst evaluates and returns value");
    TEST(eval_str("pi") != NULL && gl_value_get_float(eval_str("pi")) > 3.14,
         "defconst variable access");

    // 2. defconst with optional docstring
    gl_value_t *v_doc = eval_str("(defconst MY_CONST 42 \"A docstring\")");
    TEST(v_doc != NULL && gl_value_get_int(eval_str("MY_CONST")) == 42, "defconst with docstring");

    // 3. defconstant alias
    gl_value_t *v_alias = eval_str("(defconstant e 2.71828)");
    TEST(v_alias != NULL && gl_value_get_float(eval_str("e")) > 2.7,
         "defconstant alias defines constant");

    // 4. Modifying constant via set fails
    TEST(eval_expr("(set PI 3.0)") == NULL, "set on constant fails");
    TEST(eval_expr("(set E 2.0)") == NULL, "set on defconstant fails");
    TEST(eval_expr("(set t nil)") == NULL, "set on built-in t fails");
    TEST(eval_expr("(set nil 1)") == NULL, "set on built-in nil fails");
    TEST(eval_expr("(set else nil)") == NULL, "set on built-in else fails");

    // 5. Modifying constant via set-global fails
    TEST(eval_expr("(set-global PI 3.0)") == NULL, "set-global on constant fails");
    TEST(eval_expr("(set-global t nil)") == NULL, "set-global on built-in t fails");
    TEST(eval_expr("(set-global int-t 42)") == NULL, "set-global on built-in typeid fails");

    // 6. Redefining constant via defconst fails
    TEST(eval_expr("(defconst PI 3.0)") == NULL, "re-defining constant fails");
    TEST(eval_expr("(defconst t 1)") == NULL, "defconst on built-in t fails");

    // 7. Modifying constant via add-to-list fails
    eval_str("(defconst CONST_LIST '(1 2))");
    TEST(eval_expr("(add-to-list 'CONST_LIST 3)") == NULL, "add-to-list on constant fails");
    TEST(eval_expr("(add-to-list 'nil 3)") == NULL, "add-to-list on nil fails");

    // 8. Binding constant in let / let* / for fails
    TEST(eval_expr("(let ((t 10)) t)") == NULL, "binding t in let fails");
    TEST(eval_expr("(let* ((nil 10)) nil)") == NULL, "binding nil in let* fails");
    TEST(eval_expr("(let ((PI 10)) PI)") == NULL, "binding constant in let fails");
    TEST(eval_expr("(for (t '(1 2 3)) t)") == NULL, "binding t in for fails");
    TEST(eval_expr("(for (PI '(1 2 3)) PI)") == NULL, "binding constant in for fails");

    // 9. Built-in constants remain unaffected
    TEST(gl_value_get_bool(eval_str("t")) == 1, "t is still true");
    TEST(eval_str("nil")->type == GL_VAL_NIL, "nil is still nil");
    TEST(eval_str("int-t")->type == GL_VAL_TYPEID, "int-t is still typeid");
}

void test_autoload_stdlib(void) {
    // 1. Loading from directory path in GLISP_STD_PATH
    gl_test_setenv("GLISP_STD_PATH", "std");
    TEST(gl_load_stdlib() == 0, "autoload std from directory in GLISP_STD_PATH");
    TEST(gl_value_get_int(eval_str("(id 42)")) == 42, "id function available after autoload");

    // 2. Loading from file path in GLISP_STD_PATH
    gl_test_setenv("GLISP_STD_PATH", "std/std.lisp");
    TEST(gl_load_stdlib() == 0, "autoload std from file in GLISP_STD_PATH");

    // 3. Fallback to GLISP_STD alias
    gl_test_unsetenv("GLISP_STD_PATH");
    gl_test_setenv("GLISP_STD", "std");
    TEST(gl_load_stdlib() == 0, "autoload std from GLISP_STD alias");

    // 4. Fallback without env vars (relative path or GLISP_SOURCE_DIR)
    gl_test_unsetenv("GLISP_STD");
    TEST(gl_load_stdlib() == 0, "autoload std from default fallback");

    // 5. Invalid path returns failure code (-1)
    gl_test_setenv("GLISP_STD_PATH", "nonexistent_dir_12345");
    TEST(gl_load_stdlib() == -1, "autoload std returns -1 on nonexistent path");
    gl_test_unsetenv("GLISP_STD_PATH");
}

void test_defvar(void) {
    TEST(gl_value_get_int(eval_str("(defvar dv-init 1) dv-init")) == 1,
         "defvar initializes a value");
    TEST(gl_value_get_int(eval_str("(defvar dv-init 2) dv-init")) == 1,
         "defvar keeps an existing value");
    TEST(gl_value_get_int(eval_str("(set dv-init 3) (defvar dv-init 4) dv-init")) == 3,
         "defvar keeps a later set");

    eval_str("(set dv-side 0)");
    TEST(gl_value_get_int(eval_str("(defvar dv-bound 10)")) == 10, "defvar binds a new value");
    TEST(gl_value_get_int(eval_str("(defvar dv-bound (set dv-side 1))")) == 10,
         "defvar returns an existing value");
    TEST(gl_value_get_int(eval_str("dv-side")) == 0,
         "defvar does not evaluate init when the variable is bound");

    gl_value_t *empty = eval_str("(defvar dv-empty)");
    TEST(empty != NULL && empty->type == GL_VAL_NIL, "defvar without init binds nil");
    TEST(gl_value_get_bool(eval_str("(nil? dv-empty)")) == 1, "uninitialized defvar is nil");

    eval_str("(set dv-outer 5)");
    TEST(gl_value_get_int(eval_str("(let ((dv-outer 7)) (defvar dv-from-local dv-outer))")) == 7,
         "defvar evaluates init in the current environment");
    TEST(gl_value_get_int(eval_str("dv-from-local")) == 7, "defvar from a local scope is global");

    eval_str("(defun dv-in-function () (defvar dv-global 42))");
    eval_str("(dv-in-function)");
    TEST(gl_value_get_int(eval_str("dv-global")) == 42,
         "defvar inside a function defines a global");

    eval_str("(set dv-shadow \"global\")");
    TEST(strcmp(gl_value_get_string(
                    eval_str("(let ((dv-shadow \"local\")) (defvar dv-shadow \"new\") dv-shadow)")),
                "local") == 0,
         "defvar leaves a local binding untouched");
    TEST(strcmp(gl_value_get_string(eval_str("dv-shadow")), "global") == 0,
         "defvar leaves an existing global value");

    eval_str("(defun dv-local-only () (let ((dv-only \"local\")) (defvar dv-only \"new\")))");
    eval_str("(dv-local-only)");
    TEST(strcmp(gl_value_get_string(eval_str("dv-only")), "new") == 0,
         "defvar defines a global even when a local variable shadows it");

    TEST(eval_expr("(defvar t 1)") == NULL, "defvar rejects constants");
    TEST(eval_expr("(defvar PI 1)") == NULL, "defvar rejects stdlib constants");
    TEST(eval_expr("(defvar 1 2)") == NULL, "defvar requires a symbol name");
    TEST(eval_expr("(defvar)") == NULL, "defvar requires a name");
    TEST(eval_expr("(defvar dv-bad 1 2)") == NULL, "defvar docstring must be a string");
    TEST(eval_expr("(defvar dv-bad 1 \"doc\" 2)") == NULL, "defvar rejects extra arguments");
    TEST(gl_value_get_int(eval_str("(defvar dv-doc 1 \"doc\")")) == 1,
         "defvar accepts a docstring");
}

void test_io(void) {
    char path[512];
    int created = gl_test_make_temp(path, sizeof(path));
    TEST(created == 0, "create temporary file");
    if (created != 0) {
        return;
    }

    char src[512];

    snprintf(src, sizeof(src), "(set io-file (open \"%s\" \"w+\"))", path);
    gl_value_t *file = eval_str(src);
    TEST(file != NULL && file->type == GL_VAL_FILE, "open file with w+ mode");
    if (file == NULL || file->type != GL_VAL_FILE) {
        remove(path);
        return;
    }
    TEST(gl_value_get_bool(eval_str("(open? io-file)")) == 1, "open? on open file");

    TEST(gl_value_get_int(eval_str("(file-mode io-file)")) == (GL_FILE_READ | GL_FILE_WRITE),
         "file-mode returns read|write");
    TEST(gl_value_get_bool(eval_str("(readable? io-file)")) == 1, "readable? on w+ file");
    TEST(gl_value_get_bool(eval_str("(writable? io-file)")) == 1, "writable? on w+ file");
    TEST(gl_value_get_bool(eval_str("(appendable? io-file)")) == 0, "appendable? on w+ file");
    TEST(gl_value_get_bool(eval_str("(file-mode? io-file (logior file-read file-write))")) == 1,
         "file-mode? matches read|write");

    TEST(gl_value_get_int(eval_str("(write-string \"hello\" io-file)")) == 5,
         "write-string returns bytes written");
    TEST(eval_str("(flush io-file)") != NULL, "flush on open file");

    TEST(gl_value_get_bool(eval_str("(close io-file)")) == 1, "close file");
    TEST(gl_value_get_bool(eval_str("(open? io-file)")) == 0, "open? on closed file");
    TEST(gl_value_get_int(eval_str("(file-mode io-file)")) == (GL_FILE_READ | GL_FILE_WRITE),
         "file-mode survives close");
    TEST(gl_value_get_bool(eval_str("(readable? io-file)")) == 0,
         "readable? is nil on a closed file");
    TEST(gl_value_get_bool(eval_str("(writable? io-file)")) == 0,
         "writable? is nil on a closed file");
    TEST(gl_value_get_bool(eval_str("(appendable? io-file)")) == 0,
         "appendable? is nil on a closed file");
    TEST(eval_expr("(eof? io-file)") == NULL, "eof? on closed file fails");
    TEST(eval_expr("(flush io-file)") == NULL, "flush on closed file fails");
    TEST(eval_expr("(open? 1)") == NULL, "open? rejects non-file");
    TEST(eval_expr("(eof? 1)") == NULL, "eof? rejects non-file");
    TEST(eval_expr("(file-mode 1)") == NULL, "file-mode rejects non-file");

    snprintf(src, sizeof(src), "(set io-file (open \"%s\" \"rb\"))", path);
    TEST(eval_str(src) != NULL, "open file with binary read mode");
    TEST(gl_value_get_int(eval_str("(file-mode io-file)")) == GL_FILE_READ,
         "file-mode returns read for rb");
    TEST(gl_value_get_bool(eval_str("(readable? io-file)")) == 1, "readable? on rb file");
    TEST(gl_value_get_bool(eval_str("(writable? io-file)")) == 0, "writable? on rb file");
    gl_value_t *line = eval_str("(read-line io-file)");
    TEST(line != NULL && line->type == GL_VAL_STRING &&
             strcmp(gl_value_get_string(line), "hello") == 0,
         "read back written contents");
    gl_value_t *eof_line = eval_str("(read-line io-file)");
    TEST(eof_line != NULL && eof_line->type == GL_VAL_NIL, "read-line returns nil at EOF");
    TEST(gl_value_get_bool(eval_str("(eof? io-file)")) == 1, "eof? is true after EOF");
    eval_str("(close io-file)");

    snprintf(src, sizeof(src), "(set io-file (open \"%s\" (logior file-read file-write)))", path);
    TEST(eval_str(src) != NULL, "open with integer read|write mode");
    TEST(gl_value_get_int(eval_str("(file-mode io-file)")) == (GL_FILE_READ | GL_FILE_WRITE),
         "file-mode from integer mode");
    eval_str("(close io-file)");

    snprintf(src, sizeof(src), "(set io-file (open-read \"%s\"))", path);
    TEST(eval_str(src) != NULL, "open-read helper");
    TEST(gl_value_get_bool(eval_str("(readable? io-file)")) == 1, "open-read is readable");
    eval_str("(close io-file)");

    snprintf(src, sizeof(src), "(set io-file (open-append \"%s\"))", path);
    TEST(eval_str(src) != NULL, "open-append helper");
    TEST(gl_value_get_bool(eval_str("(writable? io-file)")) == 1, "append file is writable");
    TEST(gl_value_get_bool(eval_str("(appendable? io-file)")) == 1, "append file is appendable");
    TEST(gl_value_get_bool(eval_str("(readable? io-file)")) == 0, "append file is not readable");
    eval_str("(close io-file)");
    TEST(gl_value_get_bool(eval_str("(appendable? io-file)")) == 0,
         "appendable? is nil after an append stream is closed");

    snprintf(src, sizeof(src), "(set io-file (open-write \"%s\"))", path);
    TEST(eval_str(src) != NULL, "open-write helper");
    TEST(gl_value_get_int(eval_str("(file-mode io-file)")) == GL_FILE_WRITE,
         "open-write mode is write");
    eval_str("(close io-file)");

    snprintf(src, sizeof(src), "(set io-file (open-read-write \"%s\"))", path);
    TEST(eval_str(src) != NULL, "open-read-write helper");
    TEST(gl_value_get_int(eval_str("(file-mode io-file)")) == (GL_FILE_READ | GL_FILE_WRITE),
         "open-read-write mode is read|write");
    eval_str("(close io-file)");

    // Every documented mode string opens, with the suffixes in either order.
    const char *valid_modes[] = {"r",   "rb",  "r+", "rb+", "r+b", "w",  "wb", "w+",
                                 "wb+", "w+b", "a",  "ab+", "a+b", "a+", "ab", "+"};
    for (size_t i = 0; i < sizeof(valid_modes) / sizeof(valid_modes[0]); ++i) {
        snprintf(src, sizeof(src), "(set io-file (open \"%s\" \"%s\"))", path, valid_modes[i]);
        gl_value_t *opened = eval_str(src);
        char message[64];
        snprintf(message, sizeof(message), "open accepts mode \"%s\"", valid_modes[i]);
        TEST(opened != NULL && opened->type == GL_VAL_FILE, message);
        if (opened != NULL) {
            eval_str("(close io-file)");
        }
    }

    // The lone "+" is shorthand for read/write without truncation.
    snprintf(src, sizeof(src), "(set io-file (open \"%s\" \"+\"))", path);
    TEST(eval_str(src) != NULL, "open accepts the + shorthand");
    TEST(gl_value_get_int(eval_str("(file-mode io-file)")) == (GL_FILE_READ | GL_FILE_WRITE),
         "the + shorthand maps to read|write");
    TEST(gl_value_get_bool(eval_str("(readable? io-file)")) == 1, "+ file is readable");
    TEST(gl_value_get_bool(eval_str("(writable? io-file)")) == 1, "+ file is writable");
    eval_str("(close io-file)");

    // A malformed mode is a syntax error that names the accepted grammar.
    snprintf(src, sizeof(src), "(open \"%s\" \"rw\")", path);
    char diag[1024];
    gl_value_t *invalid = eval_str_capture_stderr(src, diag, sizeof(diag));
    TEST(invalid == NULL, "open rejects mode rw");
    TEST(strstr(diag, "expected \"r\", \"w\" or \"a\"") != NULL,
         "the mode error lists the accepted base modes");
    TEST(strstr(diag, "optionally followed by \"+\" and/or \"b\"") != NULL,
         "the mode error describes the accepted suffixes");
    TEST(strstr(diag, "lone \"+\"") != NULL, "the mode error mentions the + shorthand");

    const char *invalid_modes[] = {"rw", "wr", "rr", "r++", "rbb", "r+b+", "b", "+b", ""};
    for (size_t i = 0; i < sizeof(invalid_modes) / sizeof(invalid_modes[0]); ++i) {
        snprintf(src, sizeof(src), "(open \"%s\" \"%s\")", path, invalid_modes[i]);
        char message[64];
        snprintf(message, sizeof(message), "open rejects mode \"%s\"", invalid_modes[i]);
        TEST(eval_expr(src) == NULL, message);
    }

    snprintf(src, sizeof(src), "(open \"%s\" 0)", path);
    TEST(eval_expr(src) == NULL, "open rejects zero integer mode");
    snprintf(src, sizeof(src), "(open \"%s\" 8)", path);
    TEST(eval_expr(src) == NULL, "open rejects unknown mode bits");

    TEST(gl_value_get_bool(eval_str("(function? printf)")) == 1, "printf is a function");
    TEST(gl_value_get_bool(eval_str("(function? fprintf)")) == 1, "fprintf is a function");
    TEST(gl_value_get_bool(eval_str("(function? printf-err)")) == 1, "printf-err is a function");

    snprintf(src, sizeof(src), "(set io-file (open-write \"%s\"))", path);
    TEST(eval_str(src) != NULL, "open file for fprintf test");
    TEST(eval_str("(fprintf io-file \"{} {}\\n\" 1 2)") != NULL, "fprintf writes formatted output");
    TEST(eval_str("(apply fprintf io-file \"{}\" (list 42))") != NULL,
         "fprintf works through apply");
    eval_str("(close io-file)");

    snprintf(src, sizeof(src), "(set io-file (open-read \"%s\"))", path);
    TEST(eval_str(src) != NULL, "reopen file after fprintf");
    gl_value_t *formatted = eval_str("(read-line io-file)");
    TEST(formatted != NULL && formatted->type == GL_VAL_STRING &&
             strcmp(gl_value_get_string(formatted), "1 2") == 0,
         "fprintf substitutes placeholders");
    gl_value_t *applied = eval_str("(read-line io-file)");
    TEST(applied != NULL && applied->type == GL_VAL_STRING &&
             strcmp(gl_value_get_string(applied), "42") == 0,
         "fprintf result through apply");
    eval_str("(close io-file)");

    remove(path);
}

void test_update_stream_io(void) {
    char path[512];
    TEST(gl_test_make_temp(path, sizeof(path)) == 0, "create a temp file for update streams");

    char src[1024];
    snprintf(src, sizeof(src), "(defvar us (open \"%s\" \"w\"))", path);
    TEST(eval_str(src) != NULL, "open the temp file for writing");
    TEST(eval_str("(write-string \"one\\ntwo\\n\" us)") != NULL, "write two lines");
    eval_str("(close us)");

    snprintf(src, sizeof(src), "(set us (open \"%s\" \"r+\"))", path);
    TEST(eval_str(src) != NULL, "reopen the temp file for update");
    TEST(strcmp(gl_value_get_string(eval_str("(read-line us)")), "one") == 0,
         "read the first line");
    TEST(eval_str("(write-string \"XY\" us)") != NULL, "a write after a read succeeds");
    eval_str("(close us)");

    snprintf(src, sizeof(src), "(set us (open \"%s\" \"r\"))", path);
    eval_str(src);
    TEST(strcmp(gl_value_get_string(eval_str("(read-line us)")), "one") == 0,
         "the first line is intact");
    TEST(strcmp(gl_value_get_string(eval_str("(read-line us)")), "XYo") == 0,
         "the write landed right after the first line");
    eval_str("(close us)");

    // A line with an embedded NUL byte cannot be represented as a string, so it
    // is an error instead of a silent truncation.
    FILE *binary = fopen(path, "wb");
    TEST(binary != NULL, "open the temp file for binary bytes");
    if (binary != NULL) {
        fwrite("ab\0cd\n", 1, 6, binary);
        fclose(binary);
    }
    snprintf(src, sizeof(src), "(set us (open \"%s\" \"rb\"))", path);
    eval_str(src);
    TEST(eval_str("(read-line us)") == NULL, "a line with a NUL byte is an error");
    eval_str("(close us)");

    remove(path);
}

void test_string_escapes(void) {
    TEST(gl_value_get_int(eval_str("(len \"a\\nb\")")) == 3, "newline escape");
    TEST(gl_value_get_int(eval_str("(len \"\\x41\\x42\")")) == 2, "hex escapes");
    TEST(strcmp(gl_value_get_string(eval_str("\"\\x41\\x42\"")), "AB") == 0, "hex escape value");

    // An escaped quote is part of the string, not its terminator.
    TEST(gl_value_get_int(eval_str("(len \"a\\\"b\")")) == 3, "escaped quote length");
    TEST(strcmp(gl_value_get_string(eval_str("\"a\\\"b\"")), "a\"b") == 0, "escaped quote value");
    TEST(eval_str("(println \"a\\\"b\")")->type == GL_VAL_NIL, "println handles an escaped quote");

    // A NUL escape cannot be represented in a NUL-terminated string, so it is
    // rejected instead of silently truncating the literal.
    char diag[1024];
    gl_value_t *nul = eval_str_capture_stderr("(len \"a\\0b\")", diag, sizeof(diag));
    TEST(nul == NULL, "a \\0 escape in a string literal is a syntax error");
    TEST(strstr(diag, "NUL") != NULL, "the rejected NUL escape error mentions the NUL byte");
    nul = eval_str_capture_stderr("(len \"a\\x00b\")", diag, sizeof(diag));
    TEST(nul == NULL, "a \\x00 escape in a string literal is a syntax error");
    TEST(strstr(diag, "NUL") != NULL, "the rejected \\x00 error mentions the NUL byte");

    nul = eval_str_capture_stderr("(len \"a\\400b\")", diag, sizeof(diag));
    TEST(nul == NULL, "An octal escape wrapping to NUL is a syntax error");
    TEST(strstr(diag, "NUL") != NULL, "Wrapped octal escape diagnostic names NUL");
    TEST(gl_value_get_int(eval_str("(len \"a\\377b\")")) == 3,
         "Nonzero octal byte preserves the string");

    // A backslash before "0" is an ordinary backslash character, not a NUL.
    TEST(strcmp(gl_value_get_string(eval_str("\"\\\\0\"")), "\\0") == 0,
         "an escaped backslash before 0 is not a NUL escape");
}

void test_gc_stress(void) {
    TEST(eval_str("(defun gc-default (&optional (x 7)) x)") != NULL,
         "define function for GC stress");
    TEST(eval_str("(set gc-i 0)") != NULL, "initialize GC stress counter");
    TEST(eval_str("(set gc-acc nil)") != NULL, "initialize GC stress accumulator");

    gl_value_t *loop = eval_str("(while (< gc-i 3000) (gc-default) "
                                "  (set gc-acc (cons gc-i gc-acc)) (set gc-i (+ gc-i 1)))");
    TEST(loop != NULL, "GC stress loop completes");

    TEST(gl_value_get_int(eval_str("gc-i")) == 3000, "GC stress counter value");
    TEST(gl_value_get_int(eval_str("(len gc-acc)")) == 3000, "GC stress accumulator length");
    TEST(gl_value_get_int(eval_str("(gc-default)")) == 7, "optional default survives GC");
}

void test_call_resolution(void) {
    TEST(gl_value_get_int(eval_str("(let ((f (lambda (x) (* x 2)))) (f 21))")) == 42,
         "local binding is callable");

    eval_str("(defun shadow-target (x) (+ x 1))");
    TEST(gl_value_get_int(
             eval_str("(let ((shadow-target (lambda (x) (* x 2)))) (shadow-target 21))")) == 42,
         "local binding shadows a global function");
    TEST(gl_value_get_int(eval_str("(shadow-target 41)")) == 42, "global function still works");

    eval_str("(defun f (x) x)");
    TEST(gl_value_get_int(eval_str("(car (map 1+ '(1 2)))")) == 2,
         "stdlib parameters shadow a global function with the same name");
}

void test_list_hofs_large(void) {
    TEST(eval_str("(set hof-list nil)") != NULL, "initialize large HOF list");
    TEST(eval_str("(set hof-i 0)") != NULL, "initialize large HOF counter");
    TEST(eval_str("(while (< hof-i 1000) (set hof-list (cons hof-i hof-list)) "
                  "(set hof-i (+ hof-i 1)))") != NULL,
         "build large HOF list");

    TEST(gl_value_get_int(eval_str("(len (map 1+ hof-list))")) == 1000, "map on 1000 elements");
    TEST(gl_value_get_int(eval_str("(len (filter even? hof-list))")) == 500,
         "filter on 1000 elements");
    TEST(gl_value_get_int(eval_str("(len (append hof-list '(99)))")) == 1001,
         "append on 1000 elements");
    TEST(gl_value_get_int(eval_str("(len (member 0 hof-list))")) == 1, "member on 1000 elements");
}

void test_gensym(void) {
    TEST(gl_value_get_bool(eval_str("(symbol? (gensym))")) == 1, "gensym returns a symbol");
    TEST(gl_value_get_bool(eval_str("(= (gensym) (gensym))")) == 0, "gensym values are unique");
    TEST(gl_value_get_bool(eval_str("(= (gensym \"x\") (gensym \"x\"))")) == 0,
         "gensym uniqueness does not depend on the prefix");
    TEST(gl_value_get_bool(eval_str("(string-contains? (to-string (gensym \"tmp\")) \"tmp\")")) ==
             1,
         "gensym keeps the requested prefix");
    TEST(gl_value_get_bool(eval_str("(string-starts-with? (to-string (gensym)) \" \")")) == 1,
         "gensym has a hidden leading marker");

    TEST(eval_expr("(gensym 42)") == NULL, "gensym rejects a non-string prefix");

    eval_str("(set gensym-value (gensym))");
    TEST(gl_value_get_bool(eval_str("(= gensym-value (read (to-string gensym-value)))")) == 0,
         "gensym is not readable back to the same symbol");
}

void test_recursion(void) {
    eval_str("(defun endless (n) (+ 1 (endless (+ n 1))))");
    TEST(eval_str("(endless 0)") == NULL, "runaway recursion reports an error");

    eval_str("(defun countdown (n) (if (= n 0) 0 (+ 1 (countdown (- n 1)))))");
    TEST(gl_value_get_int(eval_str("(countdown 100)")) == 100, "bounded recursion works");
    TEST(eval_str("(countdown 1000000)") == NULL, "deep recursion reports an error");

    TEST(eval_str("(assert t)")->type == GL_VAL_NIL, "a passing assert returns nil");
    TEST(eval_str("(assert t \"message\")")->type == GL_VAL_NIL,
         "a passing assert with a message returns nil");
    TEST(gl_value_get_int(eval_str("(if (assert t) 1 2)")) == 2,
         "a passing assert is nil, so it is not truthy");
    TEST(eval_str("(+ 1 (assert nil) 3)") == NULL, "argument after a failing one is cleaned up");

    eval_str("(defun count-down (n) (if (= n 0) 0 (count-down (- n 1))))");
    TEST(gl_value_get_int(eval_str("(count-down 5000)")) == 0,
         "tail recursion runs in constant stack");
    TEST(gl_value_get_int(eval_str("(let ((i 0)) (dotimes (k 5000) (set i k)) i)")) == 4999,
         "deep loop with set");
}

void test_malformed_forms(void) {
    TEST(eval_str("(if)") == NULL, "if without a condition is an error");
    TEST(eval_str("(while)") == NULL, "while without a condition is an error");
    TEST(eval_str("(set)") == NULL, "set without operands is an error");
    TEST(eval_str("(set no-such-target)") == NULL, "set without a value is an error");
    TEST(eval_str("(set-global)") == NULL, "set-global without operands is an error");
    TEST(eval_str("(quote)") == NULL, "quote without an argument is an error");
    TEST(eval_str("(quote 1 2)") == NULL, "quote rejects extra arguments");
    TEST(eval_str("(function)") == NULL, "function without an argument is an error");
    TEST(eval_str("(function missing-name)") == NULL, "function rejects an unknown name");
    TEST(eval_str("(function + 1)") == NULL, "function rejects extra arguments");
    TEST(eval_str("(function (1 2))") == NULL, "function rejects a failing expression");
    TEST(eval_str("(defun broken-fn)") == NULL, "defun without parameters is an error");
    TEST(eval_str("(defmacro broken-macro)") == NULL, "defmacro without parameters is an error");
    TEST(eval_str("(lambda)") == NULL, "lambda without parameters is an error");
}

// Diagnostics are rendered to stderr, so the tests below capture it and assert
// on the text the user would actually see.
void test_error_messages(void) {
    char diag[8192];

    // A type error keeps its long-standing prefix and names a small scalar.
    gl_value_t *res = eval_str_capture_stderr("(car 1)", diag, sizeof(diag));
    TEST(res == NULL, "car rejects an int");
    TEST(strstr(diag, "Argument type mismatch. Expected list, got int (1)") != NULL,
         "a type error names the offending int");

    res = eval_str_capture_stderr("(car 1.5)", diag, sizeof(diag));
    TEST(res == NULL, "car rejects a float");
    TEST(strstr(diag, "Expected list, got float (1.5)") != NULL,
         "a type error names the offending float");

    res = eval_str_capture_stderr("(car (quote abc))", diag, sizeof(diag));
    TEST(res == NULL, "car rejects a symbol");
    TEST(strstr(diag, "Expected list, got symbol (abc)") != NULL,
         "a type error names the offending symbol");

    res = eval_str_capture_stderr("(car \"abc\")", diag, sizeof(diag));
    TEST(res == NULL, "car rejects a string");
    TEST(strstr(diag, "Expected list, got string (\"abc\")") != NULL,
         "a type error names the offending string");

    res = eval_str_capture_stderr("(car nil)", diag, sizeof(diag));
    TEST(res == NULL, "car rejects nil");
    TEST(strstr(diag, "Expected list, got nil") != NULL, "a type error names nil by name");

    // Collections are never printed: only the type is safe to report.
    res = eval_str_capture_stderr("(car (vector 1 2))", diag, sizeof(diag));
    TEST(res == NULL, "car rejects a vector");
    TEST(strstr(diag, "Expected list, got vector") != NULL,
         "a type error names a collection type without printing it");

    // A long string is not safe to print either: the message stays short.
    res = eval_str_capture_stderr(
        "(set error-long-str \"0123456789012345678901234567890123456789\")\n"
        "(car error-long-str)",
        diag, sizeof(diag));
    TEST(res == NULL, "car rejects a long string");
    TEST(strstr(diag, "Expected list, got string") != NULL,
         "a type error still names a long string's type");
    TEST(strstr(diag, "0123456789") == NULL, "a long string's value is not printed");

    // A builtin error inside a user function reports the Lisp call site.
    eval_str_capture_stderr("(defun trace-car-fn (x) (car x))\n(trace-car-fn 1)", diag,
                            sizeof(diag));
    TEST(strstr(diag, "at - ") != NULL, "a builtin error inside a user function shows a trace");
    TEST(strstr(diag, "(trace-car-fn)") != NULL, "the trace names the user function");

    // ... including when the function was reached through apply, which used to
    // push a frame without any call site and print no trace at all.
    eval_str_capture_stderr(
        "(defun trace-apply-fn (x) (car x))\n(apply (function trace-apply-fn) (list 1))", diag,
        sizeof(diag));
    TEST(strstr(diag, "at - ") != NULL,
         "a builtin error inside a function called through apply shows a trace");
    TEST(strstr(diag, "(trace-apply-fn)") != NULL,
         "the trace names the function called through apply");

    // Malformed special forms name what is missing at the offending token.
    res = eval_str_capture_stderr("(for)", diag, sizeof(diag));
    TEST(res == NULL, "for without a binding list is an error");
    TEST(strstr(diag, "for requires a binding list and a body") != NULL,
         "for without operands names its missing pieces");

    res = eval_str_capture_stderr("(for x)", diag, sizeof(diag));
    TEST(res == NULL, "for rejects a bare variable");
    TEST(strstr(diag, ":1:6:") != NULL, "for points at the malformed binding");
    TEST(strstr(diag, "for binding must be a list of a variable name and a collection") != NULL,
         "for explains the expected binding shape");

    res = eval_str_capture_stderr("(for (x))", diag, sizeof(diag));
    TEST(res == NULL, "for rejects a binding without a collection");
    TEST(strstr(diag, "for binding requires a collection: (variable collection)") != NULL,
         "for names the missing collection");

    res = eval_str_capture_stderr("(for (x 1 2))", diag, sizeof(diag));
    TEST(res == NULL, "for rejects extra binding elements");
    TEST(strstr(diag, ":1:11:") != NULL, "for points at the first extra binding token");
    TEST(strstr(diag, "for binding takes exactly a variable name and a collection") != NULL,
         "for explains the extra binding element");

    res = eval_str_capture_stderr("(set error-no-value)", diag, sizeof(diag));
    TEST(res == NULL, "set without a value is an error");
    TEST(strstr(diag, "set requires a value") != NULL, "set names only the missing value");
    TEST(strstr(diag, "variable name and a value") == NULL,
         "set does not claim the variable name is missing");

    res = eval_str_capture_stderr("(let)", diag, sizeof(diag));
    TEST(res == NULL, "let without bindings is an error");
    TEST(strstr(diag, "let requires a bindings list") != NULL,
         "let names only the missing bindings list");

    res = eval_str_capture_stderr("(pragma)", diag, sizeof(diag));
    TEST(res == NULL, "pragma without a directive is an error");
    TEST(strstr(diag, "Syntax error: pragma requires a directive name") != NULL,
         "pragma reports its missing directive as a syntax error");
    TEST(strstr(diag, "Arity error") == NULL, "pragma no longer reports a bare arity error");

    res = eval_str_capture_stderr("(quote 1 2)", diag, sizeof(diag));
    TEST(res == NULL, "quote rejects extra arguments");
    TEST(strstr(diag, ":1:10:") != NULL, "quote points at the first extra operand");

    res = eval_str_capture_stderr("(function + 1)", diag, sizeof(diag));
    TEST(res == NULL, "function rejects extra arguments");
    TEST(strstr(diag, ":1:13:") != NULL, "function points at the first extra operand");
}

// Builds a list form nested DEPTH levels deep around the atom 1.
static char *__nested_form_src(size_t depth) {
    char *src = malloc(depth * 2 + 2);
    size_t at = 0;
    for (size_t i = 0; i < depth; ++i) {
        src[at++] = '(';
    }
    src[at++] = '1';
    for (size_t i = 0; i < depth; ++i) {
        src[at++] = ')';
    }
    src[at] = '\0';
    return src;
}

void test_reader_nesting_limit(void) {
    // The limit counts enclosing forms: exactly 1000 levels are accepted, and
    // only deeper input is rejected, as docs/language.md documents.
    char *src = __nested_form_src(1000);
    gl_parser_t parser = gl_make_parser(src, "");
    gl_ast_node_t *node = gl_parser_parse(&parser);
    TEST(node != NULL, "a form nested exactly 1000 levels deep is accepted");
    gl_ast_destroy(node);
    gl_parser_destroy(&parser);
    free(src);

    src = __nested_form_src(1001);
    parser = gl_make_parser(src, "");
    node = gl_parser_parse(&parser);
    TEST(node == NULL, "a form nested deeper than 1000 levels is rejected");
    gl_parser_destroy(&parser);
    free(src);
}

void test_param_lifetime(void) {
    // The frame that holds the parameter outlives the anonymous function that
    // declared it, so the frame must keep the function alive with it.
    TEST(eval_str("(set keep-param ((lambda (n) (lambda () n)) 42))") != NULL,
         "capture a parameter of an anonymous function");
    TEST(eval_str("(defun param-spin (i) (if (< i 20000) (param-spin (+ i 1)) i))") != NULL,
         "define a recursive helper");
    TEST(eval_str("(param-spin 0)") != NULL, "force collections");
    gl_gc_collect();
    gl_value_t *kept = eval_str("(keep-param)");
    TEST(kept != NULL && gl_value_get_int(kept) == 42, "captured parameter survives a collection");

    // set on a parameter updates the frame slot, and the closure observes it.
    TEST(eval_str("(defun count-up (n) (lambda () (set n (+ n 1))))") != NULL,
         "define a closure over a parameter");
    TEST(eval_str("(set tally (count-up 10))") != NULL, "create the closure");
    gl_value_t *first = eval_str("(tally)");
    TEST(first != NULL && gl_value_get_int(first) == 11, "set updates a parameter");
    gl_value_t *second = eval_str("(tally)");
    TEST(second != NULL && gl_value_get_int(second) == 12, "set updates the same parameter again");
}

void test_file_name_owned(void) {
    char path[512];
    int created = gl_test_make_temp(path, sizeof(path));
    TEST(created == 0, "create temporary file for the name ownership test");
    if (created != 0) {
        return;
    }

    char src[1024];
    snprintf(src, sizeof(src), "(set owned-file (open \"%s\" \"r\"))", path);
    TEST(eval_str(src) != NULL, "open file for the name ownership test");

    // The path string is garbage after the call; the file value must still
    // hold a readable copy of it once the collector has run.
    gl_gc_collect();
    gl_value_t *file = eval_str("owned-file");
    TEST(file != NULL && file->type == GL_VAL_FILE, "file value stays bound");
    if (file != NULL && file->type == GL_VAL_FILE) {
        TEST(strcmp(gl_value_get_file(file)->name, path) == 0, "file name survives a collection");
    }

    eval_str("(close owned-file)");
    remove(path);
}

// Builds "<open>0 1 ... n-1<close>" wrapped in (length ...).
static char *__big_literal_src(const char *open, const char *close, size_t n) {
    size_t cap = n * 8 + 64;
    char *src = malloc(cap);
    size_t len = (size_t)snprintf(src, cap, "(length %s", open);
    for (size_t i = 0; i < n; ++i) {
        len += (size_t)snprintf(src + len, cap - len, "%zu ", i % 1000);
    }
    snprintf(src + len, cap - len, "%s)", close);
    return src;
}

void test_large_literals(void) {
    // Large literals allocate far past the GC threshold while being converted;
    // partially built lists/arrays must stay rooted and never hold NULL.
    const size_t n = 200000;
    const char *opens[] = {"(quote (", "[", "{"};
    const char *closes[] = {"))", "]", "}"};
    const char *names[] = {"long quoted list converts", "large array literal converts",
                           "large vector literal converts"};
    for (int k = 0; k < 3; ++k) {
        char *src = __big_literal_src(opens[k], closes[k], n);
        gl_value_t *res = eval_str(src);
        TEST(res != NULL && gl_value_get_int(res) == (long long)n, names[k]);
        free(src);
    }
    gl_value_t *nested = eval_str("(length (quote ([1 2] {3 4} (5 6))))");
    TEST(nested != NULL && gl_value_get_int(nested) == 3, "quoted list of collections converts");
}

static void test_cli_argv(void) {
    gl_value_t *initial = eval_str("*argv*");
    TEST(initial != NULL && initial->type == GL_VAL_NIL, "argv is nil without script arguments");

    char *args[] = {"alpha", "beta"};
    gl_set_argv(2, args);
    TEST(gl_value_get_int(eval_str("(len *argv*)")) == 2, "argv list length");
    gl_value_t *first = eval_str("(car *argv*)");
    gl_value_t *second = eval_str("(car (cdr *argv*))");
    TEST(first != NULL && first->type == GL_VAL_STRING &&
             strcmp(gl_value_get_string(first), "alpha") == 0,
         "argv first argument");
    TEST(second != NULL && second->type == GL_VAL_STRING &&
             strcmp(gl_value_get_string(second), "beta") == 0,
         "argv second argument");

    gl_set_argv(0, NULL);
    gl_value_t *empty = eval_str("*argv*");
    TEST(empty != NULL && empty->type == GL_VAL_NIL, "empty argv is nil");
}

int main(void) {
#ifdef GLISP_SOURCE_DIR
    gl_test_chdir(GLISP_SOURCE_DIR);
#endif
    test_derived_envs();
    test_symbol_hash_lookup();
    test_cyclic_values();
    test_value_copy();
    test_singletons();
    test_repl_history();

    gl_init_global_env();
    gl_load_stdlib();
    test_tail_call_site_snapshot();
    test_array_and_vector_eval();
    test_large_literals();
    test_array_vector_predicates();
    test_array_vector_constructors();
    test_array_vector_operations();
    test_array_vector_comparison();
    test_array_vector_gc();
    test_hashmap();
    test_name_suggestions();
    test_std_integer_math();
    test_arithmetic_builtins();
    test_bignum_arithmetic();
    test_comparison_builtins();
    test_sequence_aliases();
    test_math_builtins();
    test_bitwise_builtins();
    test_std_iteration();
    test_std_math_functions();
    test_std_predicates();
    test_std_list_accessors();
    test_std_io_helpers();
    test_logic_forms();
    test_copy();
    test_argument_copies();
    test_float_printing();
    test_typeid();
    test_strings();
    test_std_strings();
    test_range();
    test_list_helpers();
    test_stdlib_gaps();
    test_long_lists();
    test_stdlib_linearity();
    test_alist();
    test_hash_helpers();
    test_sort();
    test_total_value_order();
    test_let();
    test_let_star();
    test_cons();
    test_apply();
    test_read_eval();
    test_quasiquote();
    test_macros();
    test_load_relative();
    test_load_failure();
    test_stdlib();
    test_autoload_stdlib();
    test_pragma();
    test_cond();
    test_optional_and_rest();
    test_for();
    test_update_macros();
    test_control_forms();
    test_add_to_list();
    test_defconst();
    test_defvar();
    test_io();
    test_update_stream_io();
    test_string_escapes();
    test_gc_stress();
    test_call_resolution();
    test_list_hofs_large();
    test_gensym();
    test_recursion();
    test_parallel_let();
    test_long_double_math();
    test_second_audit_fixes();
    test_math_audit_fixes();
    test_batch_audit_fixes();
    test_gc_stress_roots();
    test_audit_fixes();
    test_robustness();
    test_deep_closure_chain();
    test_malformed_forms();
    test_error_messages();
    test_reader_nesting_limit();
    test_param_lifetime();
    test_file_name_owned();
    test_cli_argv();
    test_call_args_pool();

    gl_destroy_memory_heap();
    return test_status;
}
