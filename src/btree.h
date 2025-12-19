#ifndef BTREE_H
#define BTREE_H

#include "bnode.h"
#include "buffer_manager.h"
#include "common.h"
#include "slice.h"

// The B-Tree structure acts as a logical coordinator. It does not store data
// directly; instead, it holds the entry point (root) and relies on the Buffer
// Manager to translate logical page IDs into memory-resident pointers.
typedef struct {
    page_id_t      root_page_id;
    BufferManager* bm;
    uint64_t       num_splits;
    uint16_t       height;     // Current height of the tree (1 = root is leaf)
} BTree;

// Creates a new tree by allocating a single leaf node. This ensures that the
// tree is always in a valid state for lookups and inserts from the moment of
// creation.
BTree* btree_create(BufferManager* bm, PlacementHint hint);

void   btree_destroy(BTree* tree);

Status btree_lookup(BTree* tree, slice_t key, slice_t* value_out);

// Navigates to the correct leaf and attempts insertion.
// If the leaf is full, the function triggers a split-and-restart loop, ensuring
// that the tree remains balanced and sorted without requiring complex recursive
// state management in the hot path.
Status btree_insert(BTree* tree, slice_t key, slice_t value, PlacementHint hint);

// Specialized version of insert that handles existing keys. It utilizes the
// node-level upsert logic to potentially overwrite data in-place, minimizing
// heap fragmentation.
Status btree_upsert(BTree* tree, slice_t key, slice_t value, PlacementHint hint);

// Performs a logical deletion. In this implementation, space is reclaimed
// lazily during the next compaction or split. Underflow (merging nodes) is
// currently not implemented to keep the structural logic simple and
// high-performance.
Status btree_delete(BTree* tree, slice_t key);

// Tracks state for sequential range scans. To maintain zero-copy 
// access to the data, the iterator keeps its current page frame 
// pinned in the buffer pool. This prevents the buffer manager 
// from evicting the data while the caller is processing it.
typedef struct {
    BTree* tree;
    page_id_t current_page_id;
    uint16_t current_slot_index;
    BNode* current_node;
    slice_t end; // Exclusive boundary
} BTreeIterator;

// Creates a forward iterator for the range [start, end).
// Positions the iterator at the first key >= start.
// Use btree_iterator_next() to iterate.
// If start is empty, starts from the beginning of the tree.
// If end is empty, goes until the end of the tree.
BTreeIterator* btree_iterator_create(BTree* tree, slice_t start, slice_t end);
void btree_iterator_destroy(BTreeIterator* iter);
// Checks if the iterator is still pointing to a valid entry.
bool btree_iterator_is_valid(BTreeIterator* iter);
// Moves to the next entry. Returns STATUS_SUCCESS or STATUS_ITERATOR_COMPLETE.
Status btree_iterator_next(BTreeIterator* iter);
// Gets the key and value at the current iterator position.
Status btree_iterator_get(BTreeIterator* iter, slice_t* key_out, slice_t* value_out);

#endif // BTREE_H
