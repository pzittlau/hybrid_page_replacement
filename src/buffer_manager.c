#define _POSIX_C_SOURCE 200809L

#include "buffer_manager.h"
#include "common.h"
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdbool.h>

// ascii hypr for [hy]brid [p]age [r]eplacement
#define HEADER_PAGE_MAGIC 0x68797072
#define HEADER_PAGE_NUM 0

// A simple and fast hash function for page_id_t.
// https://github.com/jonmaiga/mx3
static inline uint64_t hash_page_id(page_id_t x) {
    x ^= x >> 32;
    x *= 0xbea225f9eb34556d;
    x ^= x >> 29;
    x *= 0xbea225f9eb34556d;
    x ^= x >> 32;
    x *= 0xbea225f9eb34556d;
    x ^= x >> 29;
    return x;
}

// Employs open addressing with linear probing for cache efficiency. The
// capacity is always a power of two to replace expensive division with bitwise
// masking.
//
// Returns true if found (index_out = location of key).
// Returns false if not found (index_out = location where it SHOULD be
// inserted).
static bool page_map_find(BufferManager* bm, page_id_t page_id, size_t* index_out) {
    ASSERT(bm != NULL, "BufferManager is NULL in page_map_find");
    ASSERT(index_out != NULL, "index_out is NULL in page_map_find");
    uint64_t hash = hash_page_id(page_id);
    size_t index = hash & (bm->page_map_capacity - 1);

    for (size_t i = 0; i < bm->page_map_capacity; i++) {
        const size_t probe_index = (index + i) & (bm->page_map_capacity - 1);
        PageMapEntry* entry = &bm->page_map[probe_index];

        if (entry->page_id == page_id) {
            *index_out = probe_index;
            return true;
        }
        
        // With backward shifting, we guarantee that we stop at the first invalid entry.
        // There are no tombstones to skip over.
        if (entry->page_id == INVALID_PAGE_ID) {
            *index_out = probe_index;
            return false;
        }
    }
    PANIC("Page map is full (logic error in hash table sizing).");
    return false;
}

// Removes an entry using Backward Shifting to fill the hole.
// This ensures the probe chain is preserved for subsequent elements.
// When an entry is removed, subsequent entries in the probe chain 
// might become "unreachable" if a hole is left behind. Backward 
// shifting moves these entries back to fill the gap, preserving the 
// chain integrity without the performance penalty of tombstones.
static void page_map_remove(BufferManager* bm, page_id_t page_id) {
    ASSERT(bm != NULL, "BufferManager is NULL in page_map_remove");
    size_t i;
    if (!page_map_find(bm, page_id, &i)) {
        return;
    }

    // Mark the slot 'i' as empty (create the hole)
    bm->page_map[i].page_id = INVALID_PAGE_ID;
    
    size_t j = i;
    size_t mask = bm->page_map_capacity - 1;

    while (true) {
        // Scan forward to 'j'
        j = (j + 1) & mask;
        
        // If we hit an empty slot, the probe chain is finished. We are done.
        if (bm->page_map[j].page_id == INVALID_PAGE_ID) {
            break;
        }

        // Check if the element at 'j' needs to be moved to 'i' (the hole).
        // An element needs to move if its "ideal" position is at or before 'i' (cyclically),
        // meaning it was originally pushed to 'j' because of a collision that involved 'i'.
        // If its ideal position is strictly between 'i' and 'j', it belongs where it is 
        // (or further down), so we skip it.
        
        uint64_t ideal = hash_page_id(bm->page_map[j].page_id) & mask;
        
        // Check if ideal is strictly inside the cyclic interval (i, j]
        bool is_in_proper_range;
        if (i < j) {
            is_in_proper_range = (ideal > i && ideal <= j);
        } else {
            // Wrap around case: interval is (i, capacity) U [0, j]
            is_in_proper_range = (ideal > i || ideal <= j);
        }

        // If the element is NOT in its proper range relative to the hole, 
        // it means it belongs earlier (at 'i' or before), so we shift it back.
        if (!is_in_proper_range) {
            bm->page_map[i] = bm->page_map[j];
            bm->page_map[j].page_id = INVALID_PAGE_ID;
            i = j; // The hole moves to 'j'
        }
    }
}

// Performs stateless I/O using specific offsets.
static void write_page_to_disk(BufferManager* bm, page_id_t page_id, void* data) {
    ASSERT(bm != NULL, "BufferManager is NULL in write_page_to_disk");
    ASSERT(data != NULL, "data is NULL in write_page_to_disk");
    uint8_t kind = PAGE_ID_GET_KIND(page_id);
    uint16_t device_id = PAGE_ID_GET_DEVICE(page_id);
    uint64_t page_num = PAGE_ID_GET_PAGE_NUM(page_id);

    int fd = bm->devices[kind][device_id].fd;
    if (fd < 0) {
        PANIC("Attempted to write to an unconfigured device.");
    }

    off_t offset = page_num * PAGE_SIZE;
    ssize_t bytes_written = pwrite(fd, data, PAGE_SIZE, offset);
    ASSERT(bytes_written == PAGE_SIZE, "Disk write failed");
    // TODO: implement loop for ensuring write
    // TODO: what about fsync?
}

static void read_page_from_disk(BufferManager* bm, page_id_t page_id, void* buffer) {
    ASSERT(bm != NULL, "BufferManager is NULL in read_page_from_disk");
    ASSERT(buffer != NULL, "buffer is NULL in read_page_from_disk");
    uint8_t kind = PAGE_ID_GET_KIND(page_id);
    uint16_t device_id = PAGE_ID_GET_DEVICE(page_id);
    uint64_t page_num = PAGE_ID_GET_PAGE_NUM(page_id);

    int fd = bm->devices[kind][device_id].fd;
    if (fd < 0) {
        PANIC("Attempted to read from an unconfigured device.");
    }

    off_t offset = page_num * PAGE_SIZE;
    ssize_t bytes_read = pread(fd, buffer, PAGE_SIZE, offset);
    ASSERT(bytes_read == PAGE_SIZE, "Disk read failed");
    // TODO: implement loop for ensuring read
}

// Returns the index of a victim frame. Flushes the victim if dirty.
// By prioritizing the free list, we avoid unnecessary I/O. 
static size_t find_victim(BufferManager* bm) {
    ASSERT(bm != NULL, "BufferManager is NULL in find_victim");
    // If we have free frames, use them first.
    if (bm->num_free_frames > 0) {
        size_t frame_idx = bm->first_free_frame;
        uint8_t* page_ptr = bm->page_pool + (frame_idx * PAGE_SIZE);
        bm->first_free_frame = *(size_t*)page_ptr;
        bm->num_free_frames--;
        return frame_idx;
    }

    // Run CLOCK algorithm
    while (true) {
        Frame* frame = &bm->frames[bm->clock_hand];
        
        // Increment clock hand (with branch instead of modulo)
        size_t current_hand = bm->clock_hand;
        bm->clock_hand++;
        if (bm->clock_hand >= bm->num_frames) {
            bm->clock_hand = 0;
        }

        if (frame->pin_count > 0) {
            continue;
        }

        if (frame->usage_count == 1) {
            // Second chance.
            frame->usage_count = 0;
            continue;
        }

        // Found victim at current_hand
        if (frame->is_dirty) {
            write_page_to_disk(bm, frame->page_id, bm->page_pool + (current_hand * PAGE_SIZE));
            frame->is_dirty = false;
        }

        page_map_remove(bm, frame->page_id);
        
        return current_hand;
    }
}

BufferManager* bm_create(size_t num_frames, DeviceConfig* devices, size_t num_devices) {
    ASSERT(num_frames > 0, "num_frames must be greater than 0");
    BufferManager* bm = calloc(1, sizeof(BufferManager));
    if (!bm) return NULL;

    bm->num_frames = num_frames;
    
    // Initialize devices registry to -1 (unconfigured)
    for (int k = 0; k < DEVICE_KIND_COUNT; k++) {
        for (int d = 0; d < MAX_DEVICES_PER_KIND; d++) {
            bm->devices[k][d].fd = -1;
            bm->devices[k][d].num_pages_allocated = 1; // Start at 1 (0 is header)
        }
    }

    // Open devices and read headers
    if (devices && num_devices > 0) {
        for (size_t i = 0; i < num_devices; i++) {
            DeviceConfig* conf = &devices[i];
            // TODO: what about direct I/O?
            int fd = open(conf->path, O_RDWR | O_CREAT, 0644);
            if (fd < 0) {
                perror("Failed to open database file");
                free(bm);
                return NULL;
            }
            
            bm->devices[conf->device_type][conf->device_id].fd = fd;

            // Read Header Page
            DiskHeaderPage header;
            memset(&header, 0, sizeof(DiskHeaderPage)); 
            ssize_t bytes_read = pread(fd, &header, sizeof(DiskHeaderPage), 0);
            if (bytes_read == 0) {
                // New file, initialize header
                header.magic = HEADER_PAGE_MAGIC;
                header.page_size = PAGE_SIZE;
                header.num_pages_allocated = 1; // Page 0 is header, data starts at 1
                ssize_t written = pwrite(fd, &header, sizeof(DiskHeaderPage), 0);
                ASSERT(written == sizeof(DiskHeaderPage), "Failed to write header page");
                int fsync_res = fsync(fd);
                ASSERT(fsync_res == 0, "Failed to fsync header page");
            } else if (bytes_read == sizeof(DiskHeaderPage)) {
                // Existing file
                if (header.magic != HEADER_PAGE_MAGIC || header.page_size != PAGE_SIZE) {
                    PANIC("Invalid database file header.");
                }
                bm->devices[conf->device_type][conf->device_id].num_pages_allocated = header.num_pages_allocated;
            } else {
                PANIC("Partial device header read.");
            }
        }
    }

    // Memory Allocation
    bm->frames = calloc(num_frames, sizeof(Frame));
    bm->page_pool = aligned_alloc(PAGE_SIZE, num_frames * PAGE_SIZE); // Aligned for O_DIRECT potentially
    if (!bm->frames || !bm->page_pool) {
        bm_destroy(bm);
        return NULL;
    }

    // Free List Init
    bm->num_free_frames = num_frames;
    bm->first_free_frame = 0;
    for (size_t i = 0; i < num_frames; i++) {
        size_t* next_frame_ptr = (size_t*)(bm->page_pool + (i * PAGE_SIZE));
        *next_frame_ptr = (i + 1 < num_frames) ? (i + 1) : (size_t)-1;
    }

    // Hash Map Init
    size_t capacity = num_frames * 2;
    if (capacity < 16) capacity = 16;
    // Ensure power of two
    size_t power = 1;
    while (power < capacity) power <<= 1;
    bm->page_map_capacity = power;
    
    bm->page_map = calloc(bm->page_map_capacity, sizeof(PageMapEntry));
    if (!bm->page_map) {
        bm_destroy(bm);
        return NULL;
    }

    ASSERT(bm->page_pool != NULL, "Page pool allocation failed");
    ASSERT(bm->frames != NULL, "Frames allocation failed");
    ASSERT(bm->page_map != NULL, "Page map allocation failed");
    ASSERT(bm->num_free_frames == num_frames, "Free frames count mismatch at init");

    return bm;
}

void bm_checkpoint(BufferManager* bm) {
    ASSERT(bm != NULL, "BufferManager is NULL in bm_checkpoint");
    // Flush all dirty pages
    for (size_t i = 0; i < bm->num_frames; i++) {
        Frame* f = &bm->frames[i];
        if (f->page_id != INVALID_PAGE_ID && f->is_dirty) {
            write_page_to_disk(bm, f->page_id, bm->page_pool + (i * PAGE_SIZE));
            f->is_dirty = false;
        }
    }

    // Update Header Pages
    for (int k = 0; k < DEVICE_KIND_COUNT; k++) {
        for (int d = 0; d < MAX_DEVICES_PER_KIND; d++) {
            int fd = bm->devices[k][d].fd;
            if (fd >= 0) {
                DiskHeaderPage header;
                memset(&header, 0, sizeof(DiskHeaderPage));
                header.magic = HEADER_PAGE_MAGIC;
                header.page_size = PAGE_SIZE;
                header.num_pages_allocated = bm->devices[k][d].num_pages_allocated;
                ssize_t written = pwrite(fd, &header, sizeof(DiskHeaderPage), 0);
                ASSERT(written == sizeof(DiskHeaderPage), "Failed to write header page in checkpoint");
                int fsync_res = fsync(fd);
                ASSERT(fsync_res == 0, "Failed to fsync header page in checkpoint");
            }
        }
    }
}

void bm_destroy(BufferManager* bm) {
    if (!bm) return; // Allow NULL destroy for convenience

    // Flush everything before closing
    bm_checkpoint(bm);

    // Close files
    for (int k = 0; k < DEVICE_KIND_COUNT; k++) {
        for (int d = 0; d < MAX_DEVICES_PER_KIND; d++) {
            if (bm->devices[k][d].fd >= 0) {
                int close_res = close(bm->devices[k][d].fd);
                ASSERT(close_res == 0, "Failed to close device file");
            }
        }
    }

    free(bm->frames);
    free(bm->page_pool);
    free(bm->page_map);
    free(bm);
}

void* bm_fix_page(BufferManager* bm, page_id_t page_id) {
    ASSERT(bm != NULL, "BufferManager is NULL in bm_fix_page");
    size_t map_idx;
    
    // Check if page is in memory
    if (page_map_find(bm, page_id, &map_idx)) {
        size_t frame_idx = bm->page_map[map_idx].frame_idx;
        const int32_t old_pin_count = bm->frames[frame_idx].pin_count;
        bm->frames[frame_idx].pin_count++;
        ASSERT(bm->frames[frame_idx].pin_count == old_pin_count + 1, "Pin count overflow or logic error");
        ASSERT(bm->frames[frame_idx].page_id == page_id, "Page ID mismatch in map");
        bm->frames[frame_idx].usage_count = 1; // CLOCK hit
        return bm->page_pool + (frame_idx * PAGE_SIZE);
    }

    // Page Miss - Find a victim to evict
    size_t frame_idx = find_victim(bm); // Handles flushing if needed
    
    // Read page from disk
    void* page_ptr = bm->page_pool + (frame_idx * PAGE_SIZE);
    read_page_from_disk(bm, page_id, page_ptr);

    // Update Metadata
    Frame* frame = &bm->frames[frame_idx];
    frame->page_id = page_id;
    frame->pin_count = 1;
    frame->is_dirty = false;
    frame->usage_count = 1;

    // Update Hash Map
    // Re-find slot because eviction might have changed things (though unlikely
    // in single thread)
    bool found = page_map_find(bm, page_id, &map_idx);
    ASSERT(!found, "Page appeared in map during IO?");
    bm->page_map[map_idx].page_id = page_id;
    bm->page_map[map_idx].frame_idx = frame_idx;

    return page_ptr;
}

void bm_unfix_page(BufferManager* bm, void* page_ptr) {
    ASSERT(bm != NULL, "BufferManager is NULL in bm_unfix_page");
    if (!page_ptr) return;
    const size_t frame_idx = ((uint8_t*)page_ptr - bm->page_pool) / PAGE_SIZE;
    ASSERT(frame_idx < bm->num_frames, "Invalid page_ptr in bm_unfix_page.");

    Frame* frame = &bm->frames[frame_idx];
    ASSERT(frame->pin_count > 0, "Unfixing a page with pin_count 0.");
    const int32_t old_pin_count = frame->pin_count;
    frame->pin_count--;
    ASSERT(frame->pin_count == old_pin_count - 1, "Pin count decrement failed");
}

void* bm_alloc_and_fix_page(BufferManager* bm, DeviceKind device_type, uint16_t device_id, page_id_t* new_page_id_out) {
    ASSERT(bm != NULL, "BufferManager is NULL in bm_alloc_and_fix_page");
    ASSERT(new_page_id_out != NULL, "new_page_id_out is NULL in bm_alloc_and_fix_page");
    ASSERT(device_type < DEVICE_KIND_COUNT && device_id < MAX_DEVICES_PER_KIND, "Invalid device config");
    
    DeviceState* dev = &bm->devices[device_type][device_id];
    // If no file backing (e.g. pure RAM test), we might not have an FD, but we
    // still increment the counter for ID generation. In a strict persistent
    // mode, we should ASSERT(dev->fd >= 0).

    // Generate new Page ID
    uint64_t page_num = dev->num_pages_allocated++;
    page_id_t new_page_id = MAKE_PAGE_ID(device_type, device_id, page_num);
    *new_page_id_out = new_page_id;

    // Find free frame / Evict and initialize
    size_t frame_idx = find_victim(bm);
    void* page_ptr = bm->page_pool + (frame_idx * PAGE_SIZE);
    memset(page_ptr, 0, PAGE_SIZE);

    Frame* frame = &bm->frames[frame_idx];
    frame->page_id = new_page_id;
    frame->pin_count = 1;
    frame->is_dirty = true;
    frame->usage_count = 1;

    // Update Map
    size_t map_idx;
    page_map_find(bm, new_page_id, &map_idx);
    bm->page_map[map_idx].page_id = new_page_id;
    bm->page_map[map_idx].frame_idx = frame_idx;

    ASSERT(frame->pin_count == 1, "New page should have pin_count 1");
    ASSERT(frame->is_dirty == true, "New page should be dirty");
    ASSERT(frame->page_id == *new_page_id_out, "New page ID mismatch");

    return page_ptr;
}

void bm_mark_dirty(BufferManager* bm, void* page_ptr) {
    ASSERT(bm != NULL, "BufferManager is NULL in bm_mark_dirty");
    if (page_ptr == NULL) return;
    const size_t frame_idx = ((uint8_t*)page_ptr - bm->page_pool) / PAGE_SIZE;
    ASSERT(frame_idx < bm->num_frames, "Invalid page_ptr in bm_mark_dirty.");
    bm->frames[frame_idx].is_dirty = true;
}
