#ifndef COMMON_H
#define COMMON_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

// Maximum is 64KiB because of the usage of `uint16_t` inside the nodes.
#define PAGE_SIZE 4096

// The page_id_t is a 64-bit global identifier. It encodes the storage tier, the
// specific device within that tier, and the physical page offset. This allows
// the B-Tree to span multiple heterogeneous devices without needing separate
// mapping tables for different storage classes.
//
// Layout: [ 4 bits: Kind | 4 bits: Device | 56 bits: Page Number ]
typedef uint64_t page_id_t;

#define K_BITS 4
#define D_BITS 4
#define P_BITS 56

#define P_MASK ( (1ULL << P_BITS) - 1 )
#define D_MASK ( (1ULL << D_BITS) - 1 )
#define K_MASK ( (1ULL << K_BITS) - 1 )

#define P_SHIFT 0
#define D_SHIFT P_BITS
#define K_SHIFT (P_BITS + D_BITS)

#define MAKE_PAGE_ID(kind, device, page_num) ( \
    (((uint64_t)(kind)      & K_MASK) << K_SHIFT) | \
    (((uint64_t)(device)    & D_MASK) << D_SHIFT) | \
    (((uint64_t)(page_num)  & P_MASK) << P_SHIFT)   \
)

#define PAGE_ID_GET_KIND(pid)      ((uint8_t) (((pid) >> K_SHIFT) & K_MASK))
#define PAGE_ID_GET_DEVICE(pid)    ((uint16_t)(((pid) >> D_SHIFT) & D_MASK))
#define PAGE_ID_GET_PAGE_NUM(pid)  ((uint64_t)(((pid) >> P_SHIFT) & P_MASK))
// Page ID 0 is reserved as a null/invalid marker.
#define INVALID_PAGE_ID ((page_id_t)0)

// Defines the storage hierarchy. The order represents the intended performance
// characteristics, though the buffer manager treats them as distinct address
// spaces.
typedef enum {
    DEVICE_KIND_RAM   = 0,
    DEVICE_KIND_NVM   = 1,
    DEVICE_KIND_NVME  = 2,
    DEVICE_KIND_SSD   = 3,
    DEVICE_KIND_HDD   = 4,
    DEVICE_KIND_COUNT = 5,
} DeviceKind;

// Define DEBUG, e.g., with -DDEBUG=1 in CFLAGS, to enable assertions.
#ifdef DEBUG
    #define ASSERT(expr, fmt, ...) \
        do { \
            if (!(expr)) { \
                fprintf(stderr, "Assertion failed: %s\n  In file: %s\n  Function: %s\n  Line: %d\n  Message: ", \
                    #expr, __FILE__, __func__, __LINE__); \
                fprintf(stderr, fmt, ##__VA_ARGS__); \
                fprintf(stderr, "\n"); \
                fflush(stderr); \
                abort(); \
            } \
        } while (0)
    
    // Executes the given code block only when DEBUG is enabled.
    #define DEBUG_SCOPE(code) do { code } while (0)
#else
    #define ASSERT(expr, ...) ((void)0)
    #define DEBUG_SCOPE(code) ((void)0)
#endif // DEBUG

// A 'panic' style assert that is always active, regardless of DEBUG.
#define PANIC(fmt, ...) \
    do { \
        fprintf(stderr, "Fatal Error (Panic): "); \
        fprintf(stderr, fmt, ##__VA_ARGS__); \
        fprintf(stderr, "\n  In file: %s\n  Function: %s\n  Line: %d\n", \
            __FILE__, __func__, __LINE__); \
        fflush(stderr); \
        abort(); \
    } while (0)

// Standardized return codes for all fallible operations.
// SUCCESS is always 0, allowing for simple 'if (status)' checks for errors.
typedef enum {
    STATUS_SUCCESS = 0,
    STATUS_ERROR = 1,
    STATUS_MISSING = 2,
    STATUS_EXISTS = 3,
    STATUS_NO_SPACE = 4,
    STATUS_ITERATOR_COMPLETE = 5,
    // Sentinel value representing the total number of status codes.
    STATUS_COUNT = 6,
} Status;

#endif // COMMON_H

