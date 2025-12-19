#ifndef SLICE_H
#define SLICE_H

#include <stdint.h>
#include <string.h>
#include <stdbool.h>

// Provides an opaque view into a contiguous sequence of bytes without taking
// ownership of the underlying memory. This is the core mechanism for zero-copy
// data handling in the B-Tree, allowing keys and values to be read directly
// from the buffer manager's page frames.
typedef struct {
    const uint8_t* data;
    size_t         len;
} slice_t;

// Helper macro to create a slice from a pointer and length.
#define SLICE(ptr, length) ((slice_t){ .data = (const uint8_t*)(ptr), .len = (length) })

// Helper macro to create a slice from a C string literal.
// Example: DB_SLICE_LITERAL("my_key")
#define SLICE_LITERAL(literal) ((slice_t){ .data = (const uint8_t*)(literal), .len = (sizeof(literal) - 1) })

// Performs a lexicographical comparison. Slices are compared byte-by-byte. If
// one slice is a prefix of the other, the shorter slice is considered smaller.
// This ensures a consistent total ordering required for B-Tree keys.
// Returns: < 0 if a < b, 0 if a == b, > 0 if a > b.
static inline int slice_compare(slice_t a, slice_t b) {
    size_t min_len = (a.len < b.len) ? a.len : b.len;
    int cmp = memcmp(a.data, b.data, min_len);
    if (cmp == 0) {
        return (a.len < b.len) ? -1 : (a.len > b.len);
    }
    return cmp;
}

// Helper to compare two slices for equality
static inline bool slices_equal(slice_t s1, slice_t s2) {
    if (s1.len != s2.len) return false;
    return slice_compare(s1, s2) == 0;
}

#endif // SLICE_H
