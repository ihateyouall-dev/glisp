#pragma once

/**
 * @file array.h
 * @brief Generic fixed-size array macros.
 */

#include "alloc.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Declares a fixed-size typed array named @p Name with elements of type @p T.
 *
 * Use ARRAY_DEFINE(T, Name) in exactly one translation unit. The array does not
 * own its elements; an optional destroy callback is invoked for each element
 * when the array is destroyed.
 */
#define ARRAY_DECLARE(T, Name)                                                                     \
    typedef struct {                                                                               \
        T *data;                                                                                   \
        size_t size;                                                                               \
        void (*destroy_fn)(T *);                                                                   \
    } Name##_t;                                                                                    \
    void Name##_init(Name##_t *arr, size_t size, void (*destroy_fn)(T *));                         \
    T *Name##_at(Name##_t *arr, size_t idx);                                                       \
    Name##_t *Name##_copy(Name##_t *arr);                                                          \
    void Name##_destroy(Name##_t *arr);

#define ARRAY_DEFINE(T, Name)                                                                      \
    void Name##_init(Name##_t *arr, size_t size, void (*destroy_fn)(T *)) {                        \
        if (size > SIZE_MAX / sizeof(T)) {                                                         \
            gl_alloc_fail();                                                                       \
        }                                                                                          \
        arr->data = size > 0 ? gl_xmalloc(sizeof(T) * size) : NULL;                                \
        arr->size = size;                                                                          \
        arr->destroy_fn = destroy_fn;                                                              \
    }                                                                                              \
    T *Name##_at(Name##_t *arr, size_t idx) {                                                      \
        assert(idx < arr->size);                                                                   \
        return &arr->data[idx];                                                                    \
    }                                                                                              \
    Name##_t *Name##_copy(Name##_t *arr) {                                                         \
        Name##_t *res = gl_xmalloc(sizeof(Name##_t));                                              \
        /* The elements are shared with the source, so the copy must not own                       \
           them: inheriting the destroy callback would free them twice. */                         \
        Name##_init(res, arr->size, NULL);                                                         \
        if (arr->size > 0 && arr->data) {                                                          \
            memcpy(res->data, arr->data, sizeof(T) * res->size);                                   \
        }                                                                                          \
        return res;                                                                                \
    }                                                                                              \
    void Name##_destroy(Name##_t *arr) {                                                           \
        if (!arr || !arr->data)                                                                    \
            return;                                                                                \
        for (size_t i = 0; i < arr->size; ++i) {                                                   \
            if (arr->destroy_fn) {                                                                 \
                arr->destroy_fn(arr->data + i);                                                    \
            }                                                                                      \
        }                                                                                          \
        free(arr->data);                                                                           \
        arr->size = 0;                                                                             \
        arr->data = NULL;                                                                          \
    }

#define ARRAY_DECLARE_DEFINE(T, Name)                                                              \
    ARRAY_DECLARE(T, Name)                                                                         \
    ARRAY_DEFINE(T, Name)
