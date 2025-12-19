#ifndef BNODE_H
#define BNODE_H

// Calculated as the remaining space after the fixed-size header. This area is
// shared between the growing slot array (front-to-back) and the variable-length
// heap (back-to-front).
#define DATA_BYTES (PAGE_SIZE - sizeof(BNodeHeader))

#include "common.h"
#include "slice.h"
#include <stdbool.h>

typedef uint16_t BNodeUInt;

typedef enum {
    NODE_TYPE_LEAF = 0,
    NODE_TYPE_INTERNAL = 1,
    NODE_TYPE_COUNT = 2,
} __attribute__ ((__packed__))BNodeType ;

// Slot defines a level of indirection between the sorted index and the physical
// data on the heap. This allows us to keep the slot array sorted by key
// for binary search without moving large, variable-length data blobs during
// insertions or deletions.
// TODO: For internal node val_length is not needed. Create seperate slot types.
typedef struct {
    BNodeUInt offset;
    BNodeUInt key_length;
    BNodeUInt value_length; // = 8 in internal nodes (representing a `page_id_t`)
} Slot;

// Fence keys define the logical boundaries of a node. 
// They are used to validate that keys belong in this specific subtree 
// during traversals and to guide structural changes like splits.
// If `offset` is zero, the fence represents infinity (-infinity for
// the lower fence, +infinity for the upper fence). 
typedef struct {
    BNodeUInt offset;
    BNodeUInt length;
} Fence;

typedef struct {
    // In an internal node with N keys, there are N+1 children. last_child 
    // represents the pointer for all keys greater than the highest key in 
    // the slot array.
    page_id_t  last_child;
    page_id_t  next_sibling;
    page_id_t  prev_sibling;
    Fence lower_fence; // exclusive boundary (key > lower)
    Fence upper_fence; // inclusive boundary (key <= upper)
    BNodeUInt  num_keys;
    BNodeUInt  free_space_end; // Marks the current "top" of the heap
    BNodeUInt  heap_used; // Tracks total valid data + slot overhead
    BNodeType  node_type;
} BNodeHeader;

// BNode implements a Slotted Page layout.
// The sorted slots grow forward from the end of the header, while the Heap
// (storing the actual key/value data in arbitrary order) grows backward from
// the end of the page.
//
//                                              free_space_end
//                                                           |
//                                                          \|/
// -----------------------------------------------------------------------------
// | BNodeHeader | Slot 0 | Slot 1 |      free space         | cell 1 | cell 0 |
// -----------------------------------------------------------------------------
//
typedef struct {
    BNodeHeader header;
    Slot slots[];
} BNode ;

// A union to easily allocate a page-sized BNode on the stack.
typedef union {
    BNode node;
    uint8_t page[PAGE_SIZE];
} BNodeBuffer;

// Wipes the page to prevent stale data leakage and initializes the heap
// boundary to the very end of the page.
void bnode_init(BNode* const node, BNodeType node_type);

// Inserts a key-value pair while maintaining the sorted invariant of the 
// slot array. If contiguous free space is insufficient but total free space 
// allows, it triggers an internal compaction.
Status bnode_insert(BNode* const node, slice_t key, slice_t value);

// Specialization for internal nodes where the value is always a fixed-size 
// page reference.
Status bnode_insert_child(BNode* const node, slice_t key, page_id_t child_id);

// Updates an existing key or inserts a new one. To minimize heap movement, 
// it attempts to overwrite data in-place if the new value fits within the 
// old allocation.
Status bnode_upsert(BNode* const node, slice_t key, slice_t value);

Status bnode_lookup(BNode const* const node, slice_t key, slice_t* const value_out);

// Resolves which child pointer to follow for a given key.
// If the key is greater than all keys in the node, it returns the 
// right-most 'last_child' pointer.
Status bnode_lookup_child(BNode const* const node, slice_t key, page_id_t* const child_out);

Status bnode_get(BNode const* const node, BNodeUInt index,
                 slice_t* const key_out, slice_t* const value_out);

Status bnode_get_child(BNode const* const node, BNodeUInt index,
                       slice_t *const key_out, page_id_t* const child_out);

Status bnode_get_key(BNode const* const node, BNodeUInt index, slice_t* const key_out);

Status bnode_get_value(BNode const* const node, BNodeUInt index, slice_t* const value_out);

Status bnode_get_value_child(BNode const* const node, BNodeUInt index, page_id_t* const child_out);

// Performs a lower-bound search for the first key >= the input.
// This is the primary primitive for all node-level operations.
// Returns true if they key is in the range of the node, false otherwise.
// The `index_out` parameter is always populated with the found index.
bool bnode_find_index(BNode const* const node, slice_t key, BNodeUInt* const index_out);

void bnode_remove(BNode* const node, slice_t key);

// Performs a "lazy" removal by shifting the slot array. 
// The heap data is not moved; it becomes "garbage" that will be 
// reclaimed during the next compaction or split. This keeps deletions 
// $O(N)$ relative to the number of keys rather than $O(PAGE\_SIZE)$.
void bnode_remove_at(BNode* const node, BNodeUInt index);

// Reorganizes the node by copying all valid entries to a temporary 
// buffer and then back to the page. This eliminates fragmentation 
// caused by updates or deletions.
void bnode_compact(BNode* const node);

// Redistributes entries between two nodes. By utilizing an intermediate buffer
// and selectively copying ranges into the nodes, it ensures that both the
// original node and its new sibling are perfectly compacted after the split,
// maximizing future write capacity.
//
// The 'old_node' (the node being split) retains the upper half of the keys.
// The 'new_sibling' receives the lower half of the keys.
//
// `split_at_index` is the index of the entry that separates the two ranges.
// `middle_key_out` is a slice pointing to the promoted key *within the
// temp_buffer*. The caller MUST copy this key before the temp_buffer is reused.
void bnode_split(BNode* const old_node, BNode* const new_sibling, 
                 BNode* const buffer, BNodeUInt split_at_index,
                 slice_t* const middle_key_out);

// Metadata used to identify a split point that balances the physical
// byte-volume of two nodes. This is critical for B-Trees with variable-length
// data to prevent nodes from becoming physically unbalanced despite having an
// equal number of keys.
typedef struct {
    BNodeUInt position;   // Index of the entry where the split should occur.
    BNodeUInt key_length; // Cached length for parent-level pointer logic.
} Separator;

// Identifies a split point based on data volume.
// Because keys and values vary in size, splitting at the N/2-th key would lead
// to unbalanced physical nodes. By targeting 50% of the used heap bytes, we
// ensure that both resulting nodes have similar free space available for future
// writes.
Separator bnode_get_separator(BNode const* const node);

bool bnode_has_space_for(BNode const* const node, size_t key_len, size_t value_len);

// Batch copies entries between nodes. This is used during splits and 
// merges to populate the new page structure efficiently.
void bnode_copy_range(BNode* const dest, const BNode* const src, 
                      BNodeUInt dest_start_index, BNodeUInt src_start_index, 
                      BNodeUInt num_slots);
// Return a pointer that points to the first byte after the header.
static inline uint8_t* bnode_data(BNode const* const node) {
    return (uint8_t*)node->slots;
}

// Sets the node's fence key, storing it on the heap.
void bnode_set_lower_fence(BNode* const node, slice_t key);
// Sets the node's fence key, storing it on the heap.
void bnode_set_upper_fence(BNode* const node, slice_t key);

// Gets the node's fence key. Returns STATUS_MISSING if the fence is -infinity.
Status bnode_get_lower_fence(BNode const* const node, slice_t* const key_out);
// Gets the node's fence key. Returns STATUS_MISSING if the fence is +infinity.
Status bnode_get_upper_fence(BNode const* const node, slice_t* const key_out);

// Checks if a key is within the node's boundaries: (lower_fence < key <= upper_fence)
bool bnode_is_in_fences(BNode const* const node, slice_t key);

static inline BNodeUInt slot_key_start(Slot slot) { return slot.offset; }
static inline BNodeUInt slot_key_end(Slot slot) {
    return slot_key_start(slot) + slot.key_length; 
}
static inline BNodeUInt slot_value_start(Slot slot) { return slot_key_end(slot); }
static inline BNodeUInt slot_value_end(Slot slot) {
    return slot_value_start(slot) + slot.value_length; 
}

static inline BNodeUInt header_free_space_start(BNodeHeader header) {
    return header.num_keys * sizeof(Slot); 
}
static inline BNodeUInt header_free_space(BNodeHeader header) {
    return header.free_space_end - header_free_space_start(header);
}
static inline BNodeUInt header_free_space_after_compaction(BNodeHeader header) {
    return DATA_BYTES - header.heap_used; 
}

#endif // BNODE_H
