#ifndef BUFFER_MANAGER_H
#define BUFFER_MANAGER_H

#include "common.h"
#include <stdbool.h>

#define MAX_DEVICES_PER_KIND (1 << D_BITS)

// Persistent metadata stored at the start of every device file (Page 0)
// This ensures that the buffer manager can recover the allocation state 
// and verify that the file was indeed created by this system and matches 
// the expected page size.
typedef struct {
    uint32_t magic;
    uint32_t page_size;
    uint64_t num_pages_allocated;
    uint8_t  padding[PAGE_SIZE - 16];
} __attribute__((packed)) DiskHeaderPage;


typedef struct {
    DeviceKind device_type; // The type (k bits)
    uint16_t   device_id;   // The ID (d bits)
    const char* path;       // e.g., "/mnt/nvme0/db.data" or "/dev/sda1"
} DeviceConfig;

// Provides a mechanism to direct allocations toward specific tiers 
// (e.g., NVM for hot data, HDD for cold data) without the B-Tree 
// needing to manage physical device file descriptors.
typedef struct {
    DeviceKind device_type;
} PlacementHint;

// Tracks the lifecycle of a page frame in RAM.
// The pin_count prevents active data from being evicted, while the usage_count
// enables a "second-chance" replacement algorithm, balancing implementation
// simplicity with high hit rates.
typedef struct {
    page_id_t page_id;
    int32_t   pin_count;
    bool      is_dirty;
    // TODO: support other replacement policies
    uint8_t   usage_count;
} Frame;

// Maps the sparse 64-bit page_id_t space to the dense, fixed-size 
// array of buffer frames. This enables $O(1)$ lookups for cached pages.
typedef struct {
    page_id_t page_id; // INVALID_PAGE_ID if slot is empty
    size_t    frame_idx;
} PageMapEntry;

// Internal state for a specific backing storage device
typedef struct {
    int      fd;                  // File descriptor
    uint64_t num_pages_allocated; // Tracks the highest page number used
} DeviceState;

typedef struct {
    size_t num_frames;
    Frame* frames;      // Array of frame metadata
    uint8_t* page_pool; // The actual buffer pool memory

    // Hash table for page lookup
    size_t page_map_capacity;
    PageMapEntry* page_map;

    // State for connected storage devices
    DeviceState devices[DEVICE_KIND_COUNT][MAX_DEVICES_PER_KIND];

    // A linked list of free frames, embedded within the page_pool itself.
    // This stores the index of the first free frame. The first 8 bytes of
    // the corresponding page in the pool then store the index of the next
    // free frame. (size_t)-1 indicates the end of the list.
    size_t first_free_frame;
    size_t num_free_frames;

    // For CLOCK replacement policy
    size_t clock_hand;
}BufferManager ;

// Initializes the global buffer pool and connects to the underlying 
// storage hierarchy. It performs a consistency check on all device 
// headers to prevent mounting incompatible database files.
BufferManager* bm_create(size_t num_frames, DeviceConfig* devices, size_t num_devices);

// Synchronizes all volatile state to persistent storage and releases 
// system resources.
void bm_destroy(BufferManager* bm);

// Forces a flush of the allocation counters and dirty pages to disk. 
// This creates a consistent on-disk state that can survive a crash.
void bm_checkpoint(BufferManager* bm);

// Requests access to a specific page. If the page is not in memory, a victim is
// selected for eviction and the data is loaded from disk. Incrementing the pin
// count ensures the pointer remains valid.
void* bm_fix_page(BufferManager* bm, page_id_t page_id);

// Decrements the pin count, signaling that the caller is done with the memory.
// Once the count reaches zero, the page becomes a candidate for eviction.
void bm_unfix_page(BufferManager* bm, void* page_ptr);

// Reserves a new physical page on the specified device tier. The page is
// immediately fixed in memory and zeroed out to ensure a clean state for the
// caller.
void* bm_alloc_and_fix_page(BufferManager* bm, DeviceKind device_type, 
                            uint16_t device_id, page_id_t* new_page_id);

// Informs the manager that the page content has changed. This is used 
// to avoid writing back clean pages during eviction.
void bm_mark_dirty(BufferManager* bm, void* page_ptr);

// Extracts the device info from a page_id.
static inline PlacementHint bm_get_placement_hint(page_id_t pid) {
    return (PlacementHint){
        .device_type = (DeviceKind)PAGE_ID_GET_KIND(pid),
    };
}

#endif // BUFFER_MANAGER_H
