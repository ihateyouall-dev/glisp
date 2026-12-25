/**
 * @file memory.c
 * @brief Mark-and-sweep garbage collector and temporary roots.
 */

#include "memory.h"

#include "callstack.h"
#include "env.h"
#include "value.h"
#include "vm.h"

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

gl_memory_heap_t *gl_memory_heap = NULL;

const size_t GL_GC_THRESHOLD = 5000;
int gl_gc_enabled = 1;

// Collection runs when the heap exceeds this threshold. After a collection the
// threshold is raised to twice the live set so that a large but stable heap
// does not trigger a collection at every safe point (which would be O(n^2)).
static size_t gl_gc_threshold = GL_GC_THRESHOLD;
static int gl_gc_epoch = 0;

void gl_init_memory_heap(void) {
    gl_memory_heap = malloc(sizeof(gl_memory_heap_t));
    gl_memory_heap->allocated = 0;
    gl_memory_heap->head = NULL;
    gl_gc_threshold = GL_GC_THRESHOLD;
    gl_gc_epoch = 0;
}

static gl_value_vector_t gl_temp_roots;

// Temporary roots form a stack: mark before pushing, release back to the mark
// once the values are reachable through Lisp structures again.
size_t gl_gc_root_mark(void) { return gl_temp_roots.size; }

void gl_gc_push_root(gl_value_t *val) {
    if (val == NULL || val == gl_nil || val == gl_t) {
        return;
    }

    gl_value_vector_push_back(&gl_temp_roots, val);
}

void gl_gc_roots_release(size_t mark) {
    if (mark < gl_temp_roots.size) {
        gl_value_vector_resize(&gl_temp_roots, mark);
    }
}

void gl_gc_maybe_collect(void) {
    if (gl_gc_enabled && gl_memory_heap != NULL && gl_memory_heap->allocated > gl_gc_threshold) {
        gl_gc_collect();
    }
}

// Registration only links the value; collection is deferred to a safe point.
void gl_register_value(gl_value_t *val) {
    if (!val || val == gl_nil || val == gl_t) {
        return;
    }

    if (gl_memory_heap == NULL) {
        gl_init_memory_heap();
    }

    val->gc_marked = 0;
    val->shareable = 0;

    val->next_in_heap = gl_memory_heap->head;

    gl_memory_heap->head = val;
    ++gl_memory_heap->allocated;
}

// Marking uses an explicit worklist instead of the C stack: a deeply nested
// value (a list inside a list inside ...) would otherwise recurse once per
// level and overflow the stack on a value the language can build.
typedef struct {
    gl_value_t **items;
    size_t size;
    size_t capacity;
    int failed;
} gl_mark_stack_t;

static void __gl_trace_value(gl_mark_stack_t *stack, gl_value_t *val);
static void __gl_trace_env_raw(gl_mark_stack_t *stack, gl_env_t *raw);
static void __gl_trace_hashmap(gl_mark_stack_t *stack, gl_value_hashmap_t *map);

// Queues VAL for the drain loop and marks it now, so a value reachable by two
// paths is queued once. Returns zero when the queue cannot grow.
static int __gl_mark_push(gl_mark_stack_t *stack, gl_value_t *val) {
    if (val == NULL || val == gl_nil || val == gl_t || val->gc_marked == gl_gc_epoch) {
        return 1;
    }

    if (stack->size == stack->capacity) {
        size_t capacity = stack->capacity == 0 ? 64 : stack->capacity * 2;
        gl_value_t **grown = realloc(stack->items, capacity * sizeof(gl_value_t *));
        if (grown == NULL) {
            return 0;
        }
        stack->items = grown;
        stack->capacity = capacity;
    }

    val->gc_marked = gl_gc_epoch;
    stack->items[stack->size++] = val;
    return 1;
}

// Walks one armed value's payload, queueing its children.
static void __gl_trace_children(gl_mark_stack_t *stack, gl_value_t *val) {
    switch (val->type) {
    case GL_VAL_ENV:
        __gl_trace_env_raw(stack, val->val);
        break;
    case GL_VAL_CONS: {
        gl_value_cons_t *cons = val->val;
        if (cons) {
            __gl_trace_value(stack, cons->car);
            __gl_trace_value(stack, cons->cdr);
        }
        break;
    }
    case GL_VAL_FUNCTION:
    case GL_VAL_MACRO: {
        gl_function_t *func = val->val;
        if (func && func->closure) {
            __gl_trace_value(stack, func->closure);
        }
        if (func && func->chunk) {
            for (size_t i = 0; i < func->chunk->constants.size; ++i) {
                __gl_trace_value(stack, *gl_value_vector_at(&func->chunk->constants, i));
            }
        }
        break;
    }
    case GL_VAL_ARRAY: {
        gl_value_array_t *arr = val->val;
        if (arr && arr->data) {
            for (size_t i = 0; i < arr->size; ++i) {
                __gl_trace_value(stack, arr->data[i]);
            }
        }
        break;
    }
    case GL_VAL_VECTOR: {
        gl_value_vector_t *vec = val->val;
        if (vec && vec->data) {
            for (size_t i = 0; i < vec->size; ++i) {
                __gl_trace_value(stack, *gl_value_vector_at(vec, i));
            }
        }
        break;
    }
    case GL_VAL_HASHMAP: {
        __gl_trace_hashmap(stack, val->val);
        break;
    }
    default:
        break;
    }
}

// Environments use the same worklist: bindings may point to other environments
// even when their parent chains are short.
static void __gl_trace_value(gl_mark_stack_t *stack, gl_value_t *val) {
    if (val == NULL || val == gl_nil || val == gl_t || val->gc_marked == gl_gc_epoch) {
        return;
    }

    if (!stack->failed && !__gl_mark_push(stack, val)) {
        stack->failed = 1;
    }
}

// Processes queued values until the queue is empty.
static void __gl_mark_drain(gl_mark_stack_t *stack) {
    while (stack->size > 0 && !stack->failed) {
        gl_value_t *val = stack->items[--stack->size];
        __gl_trace_children(stack, val);
    }
}

static void __gl_trace_hashmap(gl_mark_stack_t *stack, gl_value_hashmap_t *map) {
    if (map == NULL || map->buckets == NULL) {
        return;
    }
    for (size_t i = 0; i < map->buckets_count; ++i) {
        gl_value_hashmapBucket_t *bucket = &map->buckets[i];

        for (size_t j = 0; j < bucket->size; ++j) {
            gl_value_hashmapEntry_t *entry = gl_value_hashmapBucket_at(bucket, j);
            if (entry && entry->value) {
                __gl_trace_value(stack, entry->value);
            }
        }
    }
}

static void __gl_trace_value_table(gl_mark_stack_t *stack, gl_value_table_t *table) {
    if (table == NULL || table->buckets == NULL) {
        return;
    }
    for (size_t i = 0, count = 0; i < table->buckets_count && count < table->size; ++i) {
        gl_value_tableBucket_t *bucket = &table->buckets[i];

        for (size_t j = 0; j < bucket->size; ++j) {
            gl_value_tableEntry_t *val = gl_value_tableBucket_at(bucket, j);
            if (val && val->value) {
                __gl_trace_value(stack, val->value);
            }
            ++count;
        }
    }
}

// The parent chain is followed iteratively: a closure chain built in a loop can
// be far deeper than the evaluator's own recursion limit, and one C frame per
// environment would overflow the stack during a collection.
static void __gl_trace_env_raw(gl_mark_stack_t *stack, gl_env_t *raw) {
    while (raw != NULL) {
        if (raw->variables) {
            __gl_trace_value_table(stack, raw->variables);
        }
        if (raw->functions) {
            __gl_trace_value_table(stack, raw->functions);
        }
        if (raw->constants) {
            __gl_trace_value_table(stack, raw->constants);
        }
        for (size_t i = 0; i < raw->param_count; ++i) {
            __gl_trace_value(stack, raw->params[i].value);
        }
        // The frame borrows the parameter names from this value, so it must
        // stay alive as long as the frame does.
        __gl_trace_value(stack, raw->param_owner);

        gl_value_t *parent = raw->parent;
        if (parent == NULL || parent->gc_marked == gl_gc_epoch) {
            break;
        }
        parent->gc_marked = gl_gc_epoch;
        raw = parent->val;
    }
}

// Mark-and-sweep: advance the epoch, trace roots, then free unmarked nodes.
// Old marks need clearing only when the epoch would overflow.
void gl_gc_collect(void) {
    if (gl_memory_heap == NULL) {
        return;
    }

    gl_value_t *current = gl_memory_heap->head;
    if (gl_gc_epoch == INT_MAX) {
        while (current != NULL) {
            current->gc_marked = 0;
            current = current->next_in_heap;
        }
        gl_gc_epoch = 0;
    }
    ++gl_gc_epoch;

    gl_mark_stack_t stack = {0};

    __gl_trace_value(&stack, gl_global_env);

    if (gl_call_stack_initialized && gl_call_stack.size > 0) {
        for (size_t i = 0; i < gl_call_stack.size; ++i) {
            gl_call_frame_t *frame = __gl_call_stack_at(&gl_call_stack, i);
            if (frame && frame->env) {
                __gl_trace_value(&stack, frame->env);
            }
        }
    }

    for (size_t i = 0; i < gl_temp_roots.size; ++i) {
        __gl_trace_value(&stack, gl_temp_roots.data[i]);
    }

    // All active VMs are chained through vm->prev; trace every level so that
    // values on an outer VM's stack survive while a nested call runs.
    for (gl_vm_t *vm = gl_active_vm; vm != NULL; vm = vm->prev) {
        for (size_t i = 0; i < vm->stack.size; ++i) {
            __gl_trace_value(&stack, *gl_value_vector_at(&vm->stack, i));
        }
        for (size_t i = 0; i < vm->frames.size; ++i) {
            gl_vm_frame_t *frame = gl_vm_frames_at(&vm->frames, i);
            for (size_t j = 0; j < frame->chunk->constants.size; ++j) {
                __gl_trace_value(&stack, *gl_value_vector_at(&frame->chunk->constants, j));
            }
            __gl_trace_value(&stack, frame->env);
            for (size_t j = 0; j < frame->local_envs.size; ++j) {
                __gl_trace_value(&stack, *gl_value_vector_at(&frame->local_envs, j));
            }
        }
    }

    __gl_mark_drain(&stack);
    free(stack.items);
    if (stack.failed) {
        // An incomplete trace cannot distinguish garbage from live values.
        return;
    }

    current = gl_memory_heap->head;
    gl_value_t *prev = NULL;

    while (current != NULL) {
        if (current->gc_marked != gl_gc_epoch) {
            gl_value_t *next = current->next_in_heap;

            if (prev == NULL) {
                gl_memory_heap->head = next;
            } else {
                prev->next_in_heap = next;
            }

            gl_value_destroy(&current);
            --gl_memory_heap->allocated;

            current = next;
        } else {
            prev = current;
            current = current->next_in_heap;
        }
    }

    size_t live = gl_memory_heap->allocated;
    gl_gc_threshold =
        live > GL_GC_THRESHOLD ? (live > SIZE_MAX / 2 ? SIZE_MAX : live * 2) : GL_GC_THRESHOLD;
}

void gl_destroy_memory_heap(void) {
    if (gl_memory_heap == NULL) {
        return;
    }

    gl_value_t *current = gl_memory_heap->head;
    while (current != NULL) {
        gl_value_t *next = current->next_in_heap;
        gl_value_destroy(&current);
        current = next;
    }

    free(gl_memory_heap);
    gl_memory_heap = NULL;
    gl_global_env = NULL;
    gl_gc_enabled = 1;

    gl_value_vector_destroy(&gl_temp_roots);

    if (gl_nil) {
        free(gl_nil);
        gl_nil = NULL;
    }
    if (gl_t) {
        free(gl_t);
        gl_t = NULL;
    }

    gl_destroy_sources();
}

typedef struct gl_source_entry_t {
    char *buf;
    char *unit_name;
    struct gl_source_entry_t *next;
} gl_source_entry_t;

static gl_source_entry_t *gl_source_list = NULL;

void gl_register_source(char *buf, char *unit_name) {
    gl_source_entry_t *entry = malloc(sizeof(gl_source_entry_t));
    entry->buf = buf;
    entry->unit_name = unit_name;
    entry->next = gl_source_list;
    gl_source_list = entry;
}

void gl_destroy_sources(void) {
    gl_source_entry_t *curr = gl_source_list;
    while (curr) {
        gl_source_entry_t *next = curr->next;
        free(curr->buf);
        free(curr->unit_name);
        free(curr);
        curr = next;
    }
    gl_source_list = NULL;
}
