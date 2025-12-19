#include "btree.h"
#include "buffer_manager.h"
#include "common.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h> // For malloc, free
#include <unistd.h>

BTree* btree_create(BufferManager* bm, PlacementHint hint) {
    ASSERT(bm != NULL, "BufferManager is NULL in btree_create");
    BTree* tree = malloc(sizeof(BTree));
    if (!tree) {
        return NULL;
    }
    tree->bm = bm;
    tree->height = 1;
    tree->num_splits = 0;

    // Allocate the initial root node, which is a leaf.
    page_id_t root_page_id;
    BNode* root_node = bm_alloc_and_fix_page(bm, hint.device_type, 0, &root_page_id);
    if (root_node == NULL) {
        free(tree);
        return NULL;
    }
    
    bnode_init(root_node, NODE_TYPE_LEAF);
    tree->root_page_id = root_page_id;

    bm_mark_dirty(tree->bm, root_node);
    bm_unfix_page(tree->bm, root_node);

    ASSERT(tree->root_page_id != INVALID_PAGE_ID, "Root page ID invalid after create");
    ASSERT(tree->height == 1, "Initial height should be 1");

    return tree;
}

void btree_destroy(BTree* tree) {
    if (tree) {
        // TODO: flush the buffer_manager
        free(tree);
    }
}

// Helper function to find the leaf page for a given key.
// Returns the leaf node fixed in the buffer pool. The caller is responsible
// for unfixing it.
// It holds a pin on the current node until the child ID is resolved, protecting
// against concurrent evictions during the descent.
static Status find_leaf(BTree* tree, slice_t key, 
                        BNode** leaf_node_out, page_id_t* leaf_page_id_out) {
    ASSERT(tree != NULL, "tree is NULL in find_leaf");
    ASSERT(leaf_node_out != NULL, "leaf_node_out is NULL in find_leaf");
    ASSERT(leaf_page_id_out != NULL, "leaf_page_id_out is NULL in find_leaf");
    page_id_t current_page_id = tree->root_page_id;

    while (true) {
        BNode* current_node = bm_fix_page(tree->bm, current_page_id);
        if (current_node == NULL) {
            return STATUS_ERROR;
        }

        if (current_node->header.node_type == NODE_TYPE_LEAF) {
            *leaf_node_out = current_node;
            *leaf_page_id_out = current_page_id;
            return STATUS_SUCCESS;
        }

        // It's an internal node, so traverse down.
        page_id_t child_page_id;
        if (bnode_lookup_child(current_node, key, &child_page_id) != STATUS_SUCCESS) {
            bm_unfix_page(tree->bm, current_node);
            return STATUS_ERROR;
        }
        bm_unfix_page(tree->bm, current_node);
        current_page_id = child_page_id;
    }
}

// Discovers the parent of a node by performing a fresh search from the root
// using the node's fence keys.
// We avoid storing parent pointers in the nodes themselves because it would
// significantly complicate structural changes and future concurrency
// implementations by creating bidirectional dependencies between pages.
//
// Returns STATUS_SUCCESS and populates parent_out if found.
// Returns STATUS_MISSING if the node is the root (has no parent).
// Returns STATUS_ERROR on other failures.
static Status btree_find_parent(BTree* tree, page_id_t target_page_id, page_id_t* parent_out) {
    ASSERT(tree != NULL, "tree is NULL in btree_find_parent");
    ASSERT(parent_out != NULL, "parent_out is NULL in btree_find_parent");
    if (target_page_id == tree->root_page_id) {
        return STATUS_MISSING;
    }

    // Determine the search key (Upper Fence of the target)
    BNode* target = bm_fix_page(tree->bm, target_page_id);
    if (!target) return STATUS_ERROR;

    bool is_infinity = false;
    uint8_t key_buf[PAGE_SIZE];
    slice_t search_key = { .data = key_buf, .len = 0 };

    if (target->header.upper_fence.offset == 0) {
        is_infinity = true;
    } else {
        slice_t fence;
        if (bnode_get_upper_fence(target, &fence) != STATUS_SUCCESS) {
            bm_unfix_page(tree->bm, target);
            return STATUS_ERROR;
        }
        // We must copy the key because we are about to unfix the target
        if (fence.len > PAGE_SIZE) {
            bm_unfix_page(tree->bm, target);
            return STATUS_ERROR; 
        }
        memcpy(key_buf, fence.data, fence.len);
        search_key.len = fence.len;
    }
    bm_unfix_page(tree->bm, target);

    // Search from Root
    page_id_t current_id = tree->root_page_id;
    while (true) {
        BNode* current = bm_fix_page(tree->bm, current_id);
        if (!current) return STATUS_ERROR;

        if (current->header.node_type == NODE_TYPE_LEAF) {
            // We reached a leaf without finding the target as a child.
            // This implies the tree structure is inconsistent or the target
            // provided doesn't exist in the tree.
            bm_unfix_page(tree->bm, current);
            return STATUS_ERROR;
        }

        page_id_t next_id;
        if (is_infinity) {
            // The target has +inf upper fence, so it must be along the right-most path.
            next_id = current->header.last_child;
        } else {
            // Look up which child covers the range including our search key.
            if (bnode_lookup_child(current, search_key, &next_id) != STATUS_SUCCESS) {
                bm_unfix_page(tree->bm, current);
                return STATUS_ERROR;
            }
        }

        if (next_id == target_page_id) {
            *parent_out = current_id;
            bm_unfix_page(tree->bm, current);
            return STATUS_SUCCESS;
        }

        // Descend
        bm_unfix_page(tree->bm, current);
        current_id = next_id;
    }
}

// Implements the primary balancing mechanism. When a node overflows, it is
// split into two, and a separator key is promoted to the parent. This process
// can recurse up to the root; if the root splits, a new root is created and the
// tree height increases.
static Status btree_split_node(BTree* tree, page_id_t node_page_id) {
    ASSERT(tree != NULL, "tree is NULL in btree_split_node");
    const uint64_t old_num_splits = tree->num_splits;
    // Find Parent
    page_id_t parent_page_id;
    Status parent_status = btree_find_parent(tree, node_page_id, &parent_page_id);
    
    // Handle Root Split (Height Growth)
    if (parent_status == STATUS_MISSING) {
        PlacementHint hint = bm_get_placement_hint(node_page_id);
        
        page_id_t new_root_id;
        BNode* new_root = bm_alloc_and_fix_page(tree->bm, hint.device_type, 0, &new_root_id);
        if (!new_root) return STATUS_ERROR;
        
        page_id_t sibling_id;
        BNode* sibling = bm_alloc_and_fix_page(tree->bm, hint.device_type, 0, &sibling_id);
        if (!sibling) {
            bm_unfix_page(tree->bm, new_root); 
            return STATUS_ERROR;
        }

        BNode* old_root = bm_fix_page(tree->bm, node_page_id);
        if (!old_root) {
            bm_unfix_page(tree->bm, new_root);
            bm_unfix_page(tree->bm, sibling);
            return STATUS_ERROR;
        }

        // Split old_root.
        // sibling = Low Keys (Left)
        // old_root = High Keys (Right)
        BNodeBuffer temp;
        slice_t middle_key;
        Separator sep = bnode_get_separator(old_root);
        bnode_split(old_root, sibling, &temp.node, sep.position, &middle_key);

        sibling->header.next_sibling = node_page_id;
        old_root->header.prev_sibling = sibling_id;

        // Initialize new root
        bnode_init(new_root, NODE_TYPE_INTERNAL);
        new_root->header.last_child = node_page_id;
        Status s = bnode_insert_child(new_root, middle_key, sibling_id);
        ASSERT(s == STATUS_SUCCESS, "Newly created root should have enough empty space");

        tree->root_page_id = new_root_id;
        tree->height++;
        tree->num_splits++;

        bm_mark_dirty(tree->bm, new_root);
        bm_mark_dirty(tree->bm, sibling);
        bm_mark_dirty(tree->bm, old_root);
        
        bm_unfix_page(tree->bm, old_root);
        bm_unfix_page(tree->bm, sibling);
        bm_unfix_page(tree->bm, new_root);

        ASSERT(tree->num_splits == old_num_splits + 1, "Split count did not increase");
        return STATUS_SUCCESS;
    } else if (parent_status != STATUS_SUCCESS) {
        return parent_status;
    }

    // Handle Non-Root Split
    BNode* parent = bm_fix_page(tree->bm, parent_page_id);
    if (!parent) return STATUS_ERROR;
    BNode* child = bm_fix_page(tree->bm, node_page_id);
    if (!child) {
        bm_unfix_page(tree->bm, parent);
        return STATUS_ERROR;
    }

    Separator sep = bnode_get_separator(child);
    
    // Check Parent Capacity
    if (!bnode_has_space_for(parent, sep.key_length, sizeof(page_id_t))) {
        bm_unfix_page(tree->bm, child);
        bm_unfix_page(tree->bm, parent);
        // Recursively split parent
        return btree_split_node(tree, parent_page_id);
    }

    // Execute Split
    PlacementHint hint = bm_get_placement_hint(node_page_id);
    page_id_t sibling_id;
    BNode* sibling = bm_alloc_and_fix_page(tree->bm, hint.device_type, 0, &sibling_id);
    if (!sibling) {
        bm_unfix_page(tree->bm, child);
        bm_unfix_page(tree->bm, parent);
        return STATUS_ERROR;
    }

    BNodeBuffer temp;
    slice_t middle_key;
    bnode_split(child, sibling, &temp.node, sep.position, &middle_key);
    ASSERT(middle_key.len == sep.key_length, "Got different middle key from separator");

    // Link to siblings
    sibling->header.prev_sibling = temp.node.header.prev_sibling;
    sibling->header.next_sibling = node_page_id;
    child->header.prev_sibling = sibling_id;
    child->header.next_sibling = temp.node.header.next_sibling; // gets reset in bnode_split
    if (sibling->header.prev_sibling != INVALID_PAGE_ID) {
        BNode* left_neighbor = bm_fix_page(tree->bm, sibling->header.prev_sibling);
        ASSERT(left_neighbor, "Couldn't load old_neighbor");
        left_neighbor->header.next_sibling = sibling_id;
        bm_mark_dirty(tree->bm, left_neighbor);
        bm_unfix_page(tree->bm, left_neighbor);
    }

    // Link in Parent
    Status s = bnode_insert_child(parent, middle_key, sibling_id);
    ASSERT(s == STATUS_SUCCESS, "Parent should have enough space to insert middle key");

    tree->num_splits++;

    bm_mark_dirty(tree->bm, parent);
    bm_mark_dirty(tree->bm, child);
    bm_mark_dirty(tree->bm, sibling);

    bm_unfix_page(tree->bm, sibling);
    bm_unfix_page(tree->bm, child);
    bm_unfix_page(tree->bm, parent);

    ASSERT(tree->num_splits == old_num_splits + 1, "Split count did not increase");
    return STATUS_SUCCESS;
}


Status btree_insert(BTree* tree, slice_t key, slice_t value, PlacementHint hint) {
    ASSERT(tree != NULL, "tree is NULL in btree_insert");
    (void)hint; 

    while (true) {
        page_id_t leaf_page_id;
        BNode* leaf_node;
        Status find_status = find_leaf(tree, key, &leaf_node, &leaf_page_id);
        if (find_status != STATUS_SUCCESS) return find_status;

        // Try Insert (handles Compaction internally)
        Status insert_status = bnode_insert(leaf_node, key, value);
        
        if (insert_status == STATUS_SUCCESS) {
            bm_mark_dirty(tree->bm, leaf_node);
            bm_unfix_page(tree->bm, leaf_node);
            return STATUS_SUCCESS;
        }
        
        if (insert_status == STATUS_EXISTS) {
            bm_unfix_page(tree->bm, leaf_node);
            return STATUS_EXISTS;
        }

        // Handle No Space -> Split and Restart
        if (insert_status == STATUS_NO_SPACE) {
            bm_unfix_page(tree->bm, leaf_node);
            Status split_status = btree_split_node(tree, leaf_page_id);
            if (split_status != STATUS_SUCCESS) {
                return split_status;
            }
            continue; // Restart loop
        }

        // Unexpected error
        bm_unfix_page(tree->bm, leaf_node);
        return insert_status;
    }
}

Status btree_upsert(BTree* tree, slice_t key, slice_t value, PlacementHint hint) {
    ASSERT(tree != NULL, "tree is NULL in btree_upsert");
    (void)hint; 

    while (true) {
        // Descend
        page_id_t leaf_page_id;
        BNode* leaf_node;
        Status find_status = find_leaf(tree, key, &leaf_node, &leaf_page_id);
        if (find_status != STATUS_SUCCESS) return find_status;

        // Try Upsert (handles Compaction internally)
        Status upsert_status = bnode_upsert(leaf_node, key, value);
        
        if (upsert_status == STATUS_SUCCESS) {
            bm_mark_dirty(tree->bm, leaf_node);
            bm_unfix_page(tree->bm, leaf_node);
            return STATUS_SUCCESS;
        }

        // Handle No Space -> Split and Restart
        if (upsert_status == STATUS_NO_SPACE) {
            bm_unfix_page(tree->bm, leaf_node);
            Status split_status = btree_split_node(tree, leaf_page_id);
            if (split_status != STATUS_SUCCESS) {
                return split_status;
            }
            continue; // Restart loop
        }

        // Unexpected error
        bm_unfix_page(tree->bm, leaf_node);
        return upsert_status;
    }
}

Status btree_lookup(BTree* tree, slice_t key, slice_t* value_out) {
    ASSERT(tree != NULL, "tree is NULL in btree_lookup");
    page_id_t leaf_page_id;
    BNode* leaf_node;
    Status find_status = find_leaf(tree, key, &leaf_node, &leaf_page_id);

    if (find_status != STATUS_SUCCESS) {
        return STATUS_MISSING;
    }

    Status lookup_status = bnode_lookup(leaf_node, key, value_out);

    bm_unfix_page(tree->bm, leaf_node);
    return lookup_status;
}

Status btree_delete(BTree* tree, slice_t key) {
    ASSERT(tree != NULL, "tree is NULL in btree_delete");
    page_id_t leaf_page_id;
    BNode* leaf_node;
    Status find_status = find_leaf(tree, key, &leaf_node, &leaf_page_id);

    if (find_status != STATUS_SUCCESS) {
        return find_status;
    }

    // Check if the key actually exists before trying to remove it
    // OPTIM: This lookup could likely be removed
    slice_t value_out; 
    Status lookup_status = bnode_lookup(leaf_node, key, &value_out);
    
    if (lookup_status == STATUS_MISSING) {
        bm_unfix_page(tree->bm, leaf_node);
        return STATUS_MISSING;
    }

    bnode_remove(leaf_node, key);
    bm_mark_dirty(tree->bm, leaf_node);
    bm_unfix_page(tree->bm, leaf_node);

    // TODO: Check for underflow.
    // If the node is less than X% full (e.g. 25% or 50%), we should try to 
    // merge it with a sibling or redistribute keys.
    // For now, we allow nodes to become sparse or even empty.

    return STATUS_SUCCESS;
}

// Safely releases the pin on the current page. This must be called before
// moving to the next sibling or destroying the iterator to prevent "pin leaks"
// in the buffer manager.
static void btree_iterator_unpin(BTreeIterator* iter) {
    ASSERT(iter != NULL, "iter is NULL in btree_iterator_unpin");
    if (iter->current_node) {
        bm_unfix_page(iter->tree->bm, iter->current_node);
        iter->current_node = NULL;
    }
    iter->current_page_id = INVALID_PAGE_ID;
}

static void btree_iterator_load_node(BTreeIterator* iter, page_id_t page_id) {
    ASSERT(iter != NULL, "iter is NULL in btree_iterator_load_node");
    if (iter->current_node) {
        bm_unfix_page(iter->tree->bm, iter->current_node);
    }
    iter->current_page_id = page_id;
    if (page_id != INVALID_PAGE_ID) {
        iter->current_node = bm_fix_page(iter->tree->bm, page_id);
    } else {
        iter->current_node = NULL;
    }
}

// Checks if the current key >= end (Exclusive).
// Using a slice comparison here ensures that the iterator respects the logical
// range even if it spans multiple pages. Returns true if out of bounds
// (iteration should stop).
static bool is_past_end(BTreeIterator* iter) {
    ASSERT(iter != NULL, "iter is NULL in is_past_end");
    if (iter->end.len == 0) return false; // +infinity
    
    slice_t key;
    if (bnode_get_key(iter->current_node, iter->current_slot_index, &key) != STATUS_SUCCESS) {
        return true; // Should not happen on valid iterator
    }
    return slice_compare(key, iter->end) >= 0;
}



// Common allocator and setup for iterators
static BTreeIterator* btree_iterator_alloc(BTree* tree, slice_t start, slice_t end) {
    size_t end_len = (end.data ? end.len : 0);
    
    BTreeIterator* iter = malloc(sizeof(BTreeIterator) + end_len);
    if (!iter) return NULL;

    iter->tree = tree;
    iter->current_node = NULL;
    iter->current_page_id = INVALID_PAGE_ID;
    iter->current_slot_index = 0;
    
    uint8_t* heap_ptr = (uint8_t*)(iter + 1);

    // Setup End
    if (end_len > 0) {
        memcpy(heap_ptr, end.data, end_len);
        iter->end = SLICE(heap_ptr, end_len);
    } else {
        iter->end = (slice_t){0};
    }
    return iter;
}

BTreeIterator* btree_iterator_create(BTree* tree, slice_t start, slice_t end) {
    ASSERT(tree != NULL, "tree is NULL in btree_iterator_create");
    
    BTreeIterator* iter = btree_iterator_alloc(tree, start, end);
    if (!iter) return NULL;

    // Position at >= start
    if (start.len == 0) {
        // Start at the very beginning of the tree
        page_id_t current_id = tree->root_page_id;
        while (true) {
            BNode* node = bm_fix_page(tree->bm, current_id);
            if (!node) { free(iter); return NULL; }
            
            if (node->header.node_type == NODE_TYPE_LEAF) {
                iter->current_node = node;
                iter->current_page_id = current_id;
                iter->current_slot_index = 0;
                break;
            } else {
                if (bnode_get_child(node, 0, NULL, &current_id) != STATUS_SUCCESS) {
                    bm_unfix_page(tree->bm, node);
                    free(iter);
                    return NULL;
                }
                bm_unfix_page(tree->bm, node);
            }
        }
    } else {
        // Seek to start
        if (find_leaf(tree, start, &iter->current_node, &iter->current_page_id) == STATUS_SUCCESS) {
            bnode_find_index(iter->current_node, start, &iter->current_slot_index);
        } else {
            btree_iterator_destroy(iter);
            return NULL;
        }
    }

    // Handle end-of-node case (if seek landed after the last key)
    if (iter->current_node && iter->current_slot_index >= iter->current_node->header.num_keys) {
        while (true) {
            page_id_t next_id = iter->current_node->header.next_sibling;
            btree_iterator_load_node(iter, next_id); // Unpins old node

            if (iter->current_node == NULL) break; // End of tree

            iter->current_slot_index = 0;
            if (iter->current_node->header.num_keys > 0) {
                break; // Found valid data
            }
        }
    }

    // Check end immediately
    if (iter->current_node && is_past_end(iter)) {
        btree_iterator_unpin(iter);
    }

    return iter;
}



void btree_iterator_destroy(BTreeIterator* iter) {
    if (iter) {
        btree_iterator_unpin(iter);
        free(iter);
    }
}

bool btree_iterator_is_valid(BTreeIterator* iter) {
    return iter && iter->current_node && 
           iter->current_slot_index < iter->current_node->header.num_keys;
}

Status btree_iterator_next(BTreeIterator* iter) {
    ASSERT(iter != NULL, "iter is NULL in btree_iterator_next");
    if (!btree_iterator_is_valid(iter)) return STATUS_ITERATOR_COMPLETE;

    iter->current_slot_index++;
    
    // Same Node
    if (iter->current_slot_index < iter->current_node->header.num_keys) {
        if (is_past_end(iter)) {
            btree_iterator_unpin(iter);
            return STATUS_ITERATOR_COMPLETE;
        }
        return STATUS_SUCCESS;
    }

    // Move to Next Node
    while (true) {
        page_id_t next_id = iter->current_node->header.next_sibling;
        btree_iterator_load_node(iter, next_id);

        if (iter->current_node == NULL) {
            return STATUS_ITERATOR_COMPLETE; // End of tree
        }

        iter->current_slot_index = 0;
        
        // If node is empty, loop to next sibling. 
        if (iter->current_node->header.num_keys > 0) {
            if (is_past_end(iter)) {
                btree_iterator_unpin(iter);
                return STATUS_ITERATOR_COMPLETE;
            }
            return STATUS_SUCCESS;
        }
    }
}



Status btree_iterator_get(BTreeIterator* iter, slice_t* key_out, slice_t* value_out) {
    ASSERT(iter != NULL, "iter is NULL in btree_iterator_get");
    if (!btree_iterator_is_valid(iter)) return STATUS_ERROR;
    return bnode_get(iter->current_node, iter->current_slot_index, key_out, value_out);
}
