#include "bnode.h"
#include "common.h"
#include <stdio.h>
#include <string.h>

void bnode_init(BNode* const node, BNodeType node_type) {
    ASSERT(node != NULL, "node is NULL in bnode_init");
    ASSERT(node_type < NODE_TYPE_COUNT , "btree_node_init: undefined node type");
    // Zeroing the page ensures deterministic disk images and prevents leaking
    // "ghost data" from previous allocations into the database file.
    memset((void*)node, 0, PAGE_SIZE);
    node->header.free_space_end = DATA_BYTES;
    node->header.node_type = node_type;
    node->header.prev_sibling = INVALID_PAGE_ID;
    node->header.next_sibling = INVALID_PAGE_ID;
    ASSERT(node->header.num_keys == 0, "New node should have 0 keys");
    ASSERT(node->header.heap_used == 0, "New node should have 0 heap used");
    ASSERT(node->header.free_space_end == DATA_BYTES, "New node should have full free space");
}

// Helper to write a key-value pair to the node's heap and updates the slot
// at the given index to point to it. The caller is responsible for ensuring
// there is enough space and for managing the slot array (e.g., making room
// for a new slot).
static void store_key_value(BNode* const node, BNodeUInt index, slice_t key, slice_t value) {
    ASSERT(node != NULL, "node is NULL in store_key_value");
    const size_t data_len = key.len + value.len;
    node->header.free_space_end -= data_len;
    node->header.heap_used += data_len + sizeof(Slot);
    uint8_t* dest_ptr = bnode_data(node) + node->header.free_space_end;
    memcpy(dest_ptr, key.data, key.len);
    memcpy(dest_ptr + key.len, value.data, value.len);

    // Create/update the slot at the given index
    node->slots[index] = (Slot){
        .offset = node->header.free_space_end,
        .key_length = (BNodeUInt)key.len,
        .value_length = (BNodeUInt)value.len
    };
}

Status bnode_insert(BNode* const node, slice_t key, slice_t value) {
    ASSERT(node != NULL, "node is NULL in bnode_insert");
    ASSERT(node->header.node_type == NODE_TYPE_LEAF, "bnode_insert called on an internal node.");
    ASSERT(bnode_is_in_fences(node, key), "Key is outside of the node's fences for insert.");
    
    const BNodeUInt old_num_keys = node->header.num_keys;
    BNodeUInt index;
    if (bnode_find_index(node, key, &index)) {
        return STATUS_EXISTS;
    }

    // Check space (including potential compaction)
    size_t required_space = sizeof(Slot) + key.len + value.len;
    if (header_free_space(node->header) < required_space) {
        if (header_free_space_after_compaction(node->header) < required_space) {
            return STATUS_NO_SPACE;
        }
        bnode_compact(node);
    }

    // Make room for the new slot
    memmove(&node->slots[index + 1], 
            &node->slots[index], 
            (node->header.num_keys - index) * sizeof(Slot));
    store_key_value(node, index, key, value);

    node->header.num_keys++;
    ASSERT(node->header.num_keys == old_num_keys + 1, "Key count did not increase");
    BNodeUInt check_index;
    ASSERT(bnode_find_index(node, key, &check_index), "Inserted key not found");
    return STATUS_SUCCESS;
}

Status bnode_insert_child(BNode* const node, slice_t key, page_id_t child_id) {
    ASSERT(node != NULL, "node is NULL in bnode_insert_child");
    ASSERT(node->header.node_type == NODE_TYPE_INTERNAL, "bnode_insert_child called on a leaf node.");
    ASSERT(bnode_is_in_fences(node, key), "Key is outside of the node's fences for insert child.");
    
    BNodeUInt index;
    if (bnode_find_index(node, key, &index)) {
        return STATUS_EXISTS;
    }

    slice_t value = SLICE(&child_id, sizeof(page_id_t));
    
    // Check space (including potential compaction)
    size_t required_space = sizeof(Slot) + key.len + value.len;
    if (header_free_space(node->header) < required_space) {
        if (header_free_space_after_compaction(node->header) < required_space) {
            return STATUS_NO_SPACE;
        }
        bnode_compact(node);
    }
    
    memmove(&node->slots[index + 1], 
            &node->slots[index], 
            (node->header.num_keys - index) * sizeof(Slot));
    store_key_value(node, index, key, value);
    
    node->header.num_keys++;
    return STATUS_SUCCESS;
}

Status bnode_upsert(BNode* const node, slice_t key, slice_t value) {
    ASSERT(node != NULL, "node is NULL in bnode_upsert");
    ASSERT(node->header.node_type == NODE_TYPE_LEAF, "bnode_upsert called on an internal node.");
    ASSERT(bnode_is_in_fences(node, key), "Key is outside of the node's fences for upsert.");

    BNodeUInt index;
    bool found = bnode_find_index(node, key, &index);

    // Update Case
    if (found) {
        Slot* slot = &node->slots[index];
        const size_t old_len = slot->key_length + slot->value_length;
        const size_t new_len = key.len + value.len;

        // Reuse space if new data fits in old space
        if (new_len <= old_len) {
            uint8_t* ptr = bnode_data(node) + slot->offset;
            memcpy(ptr, key.data, key.len);
            memcpy(ptr + key.len, value.data, value.len);
            slot->key_length = (BNodeUInt)key.len;
            slot->value_length = (BNodeUInt)value.len;
            node->header.heap_used -= (old_len - new_len);
            return STATUS_SUCCESS;
        }

        // New data is larger. Check for contiguous space.
        if (header_free_space(node->header) >= new_len) {
            // Allocate new chunk at the end
            node->header.free_space_end -= new_len;
            uint8_t* ptr = bnode_data(node) + node->header.free_space_end;
            memcpy(ptr, key.data, key.len);
            memcpy(ptr + key.len, value.data, value.len);
            slot->offset = node->header.free_space_end;
            slot->key_length = (BNodeUInt)key.len;
            slot->value_length = (BNodeUInt)value.len;
            node->header.heap_used += (new_len - old_len);
            return STATUS_SUCCESS;
        }

        // Not enough contiguous space. Check if compaction can help.
        if (header_free_space_after_compaction(node->header) + old_len < new_len) {
            return STATUS_NO_SPACE;
        }

        // Compaction will succeed.
        node->header.heap_used = node->header.heap_used - old_len + new_len;
        // Update slot to new dimensions, pointing to safe garbage (offset 0)
        slot->key_length = (BNodeUInt)key.len;
        slot->value_length = (BNodeUInt)value.len;
        slot->offset = 0;
        bnode_compact(node);
        
        // Overwrite the garbage with real data.
        uint8_t* ptr = bnode_data(node) + slot->offset;
        memcpy(ptr, key.data, key.len);
        memcpy(ptr + key.len, value.data, value.len);

        return STATUS_SUCCESS;
    }

    // Insert Case
    const size_t required_space = sizeof(Slot) + key.len + value.len;
    if (header_free_space(node->header) < required_space) {
        if (header_free_space_after_compaction(node->header) < required_space) {
            return STATUS_NO_SPACE;
        }
        bnode_compact(node);
    }

    memmove(&node->slots[index + 1], 
            &node->slots[index], 
            (node->header.num_keys - index) * sizeof(Slot));
    store_key_value(node, index, key, value);

    node->header.num_keys++;
    return STATUS_SUCCESS;
}

Status bnode_lookup(BNode const* const node, slice_t key, slice_t* const value_out) {
    ASSERT(node != NULL, "node is NULL in bnode_lookup");
    ASSERT(node->header.node_type == NODE_TYPE_LEAF, "called on a non-leaf node.");
    ASSERT(bnode_is_in_fences(node, key), "Key is outside of the node's fences for lookup.");
    BNodeUInt index;
    bool found = bnode_find_index(node, key, &index);

    if (!found) {
        return STATUS_MISSING;
    }

    return bnode_get_value(node, index, value_out);
}
Status bnode_lookup_child(BNode const* const node, slice_t key, page_id_t* const child_out) {
    ASSERT(node != NULL, "node is NULL in bnode_lookup_child");
    ASSERT(node->header.node_type == NODE_TYPE_INTERNAL, "called on a non-internal node.");
    ASSERT(bnode_is_in_fences(node, key), "Key is outside of the node's fences for child lookup.");

    BNodeUInt index;
    bnode_find_index(node, key, &index);

    if (index == node->header.num_keys) {
        // The search key is >= all keys in the node, so it belongs
        // in the subtree pointed to by the right-most child pointer.
        if (child_out) {
            *child_out = node->header.last_child;
        }
        return STATUS_SUCCESS;
    }
    return bnode_get_value_child(node, index, child_out);
}

Status bnode_get(BNode const* const node, BNodeUInt index,
                 slice_t* const key_out, slice_t* const value_out) {
    ASSERT(node != NULL, "node is NULL in bnode_get");
    if (index >= node->header.num_keys) {
        return STATUS_MISSING;
    }
    
    const Slot slot = node->slots[index];
    if (key_out != NULL) {
        key_out->data = bnode_data(node) + slot.offset;
        key_out->len = slot.key_length;
    }
    if (value_out != NULL) {
        value_out->data = bnode_data(node) + slot.offset + slot.key_length;
        value_out->len = slot.value_length;
    }
    return STATUS_SUCCESS;
}

Status bnode_get_child(const BNode *const node, BNodeUInt index,
                       slice_t *const key_out, page_id_t *const child_out) {
    ASSERT(node != NULL, "node is NULL in bnode_get_child");
    ASSERT(node->header.node_type == NODE_TYPE_INTERNAL, "called on a non-internal node.");
    slice_t value_slice;
    Status status = bnode_get(node, index, key_out, &value_slice);
    if (status != STATUS_SUCCESS) {
        return status;
    }
    ASSERT(value_slice.len == sizeof(page_id_t), "The value in an internal node must be a page_id_t.");
    if (child_out) {
        memcpy(child_out, value_slice.data, sizeof(page_id_t));
    }
    return STATUS_SUCCESS;
}

Status bnode_get_key(BNode const* const node, BNodeUInt index, slice_t* const key_out) {
    ASSERT(node != NULL, "node is NULL in bnode_get_key");
    if (index >= node->header.num_keys) {
        return STATUS_MISSING;
    }
    const Slot slot = node->slots[index];
    if (key_out) {
        key_out->data = bnode_data((BNode*)node) + slot.offset;
        key_out->len = slot.key_length;
    }
    return STATUS_SUCCESS;
}

Status bnode_get_value(BNode const* const node, BNodeUInt index, slice_t* const value_out) {
    ASSERT(node != NULL, "node is NULL in bnode_get_value");
    if (index >= node->header.num_keys) {
        return STATUS_MISSING;
    }
    const Slot slot = node->slots[index];
    if (value_out) {
        value_out->data = bnode_data((BNode*)node) + slot.offset + slot.key_length;
        value_out->len = slot.value_length;
    }
    return STATUS_SUCCESS;
}

Status bnode_get_value_child(BNode const* const node, BNodeUInt index, page_id_t* const child_out) {
    ASSERT(node != NULL, "node is NULL in bnode_get_value_child");
    ASSERT(node->header.node_type == NODE_TYPE_INTERNAL, "called on a non-internal node.");
    slice_t value_slice;
    Status status = bnode_get_value(node, index, &value_slice);
    if (status != STATUS_SUCCESS) {
        return status;
    }
    ASSERT(value_slice.len == sizeof(page_id_t), "The value in an internal node must be a page_id_t.");
    if (child_out) {
        memcpy(child_out, value_slice.data, sizeof(page_id_t));
    }
    return STATUS_SUCCESS;
}

bool bnode_find_index(BNode const* const node, slice_t key, BNodeUInt* const index_out) {
    ASSERT(node != NULL, "node is NULL in bnode_find_index");
    ASSERT(index_out != NULL, "index_out is NULL in bnode_find_index");
    // A simple linear search for now.
    for (BNodeUInt i = 0; i < node->header.num_keys; i++) {
        slice_t current_key;
        Status s = bnode_get_key(node, i, &current_key);
        ASSERT(s == STATUS_SUCCESS, "Failed to get key in bnode_find_index");
        int cmp = slice_compare( current_key, key);
        if (cmp >= 0) {
            *index_out = i;
            return cmp == 0;
        }
    }

    // The key is larger than all keys in the node.
    *index_out = node->header.num_keys;
    return false;
}

void bnode_remove(BNode* const node, slice_t key) {
    ASSERT(node != NULL, "node is NULL in bnode_remove");
    BNodeUInt index;
    const BNodeUInt old_num_keys = node->header.num_keys;
    if (bnode_find_index(node, key, &index)) {
        bnode_remove_at(node, index);
        ASSERT(node->header.num_keys == old_num_keys - 1, "Key count did not decrease");
    }
}

void bnode_remove_at(BNode* const node, BNodeUInt index) {
    ASSERT(node != NULL, "node is NULL in bnode_remove_at");
    if (index >= node->header.num_keys) {
        return;
    }

    const Slot slot = node->slots[index];
    node->header.heap_used -= (slot.key_length + slot.value_length + sizeof(Slot));
    // Shift the subsequent slots to the left to overwrite the removed slot.
    memmove(&node->slots[index], 
            &node->slots[index + 1],
            (node->header.num_keys - index - 1) * sizeof(Slot));

    node->header.num_keys--;
}

void bnode_compact(BNode* const node) {
    ASSERT(node != NULL, "node is NULL in bnode_compact");
    const BNodeUInt should = header_free_space_after_compaction(node->header);
    BNodeBuffer buffer_wrapper;
    BNode* buffer = &buffer_wrapper.node;

    bnode_init(buffer, node->header.node_type);
    // Preserve structural pointers
    if (node->header.node_type == NODE_TYPE_INTERNAL) {
        buffer->header.last_child = node->header.last_child;
    }
    buffer->header.next_sibling = node->header.next_sibling;
    buffer->header.prev_sibling = node->header.prev_sibling;

    // Copy fences from the old node to the clean buffer first. This re-writes
    // them contiguously on the buffer's heap.
    slice_t fence_key;
    if (bnode_get_lower_fence(node, &fence_key) == STATUS_SUCCESS) {
        bnode_set_lower_fence(buffer, fence_key);
    }
    if (bnode_get_upper_fence(node, &fence_key) == STATUS_SUCCESS) {
        bnode_set_upper_fence(buffer, fence_key);
    }

    // Copy all slots from the original node to the buffer.
    // This will write the heap data contiguously in the buffer, compacting it.
    bnode_copy_range(buffer, node, 0, 0, node->header.num_keys);
    memcpy(node, buffer, PAGE_SIZE);

    ASSERT(should == header_free_space(node->header), "Compaction failed to reclaim expected space");
}

void bnode_split(BNode* const old_node, BNode* const new_sibling,
                      BNode* const buffer, BNodeUInt position,
                      slice_t* const middle_key_out) {
    ASSERT(old_node != NULL, "old_node is NULL in bnode_split");
    ASSERT(new_sibling != NULL, "new_sibling is NULL in bnode_split");
    ASSERT(buffer != NULL, "buffer is NULL in bnode_split");
    ASSERT(middle_key_out != NULL, "middle_key_out is NULL in bnode_split");
    ASSERT(position < old_node->header.num_keys, "slot index out-of-bound");
    if (old_node->header.node_type == NODE_TYPE_INTERNAL) {
         ASSERT(old_node->header.num_keys >= 1, "Cannot split empty internal node");
    }

    memcpy(buffer, old_node, PAGE_SIZE);
    Status s = bnode_get_key(buffer, position, middle_key_out); // promoted key
    ASSERT(s == STATUS_SUCCESS, "Failed to get promoted key in bnode_split");

    // Re-initialize nodes
    const BNodeType node_type = buffer->header.node_type;
    bnode_init(old_node, node_type);
    bnode_init(new_sibling, node_type);

    slice_t original_lower_fence, original_upper_fence;
    // Left Node (new_sibling)
    // original_lower_fence < key <= middle_key
    if (bnode_get_lower_fence(buffer, &original_lower_fence) == STATUS_SUCCESS) {
        bnode_set_lower_fence(new_sibling, original_lower_fence);
    }
    bnode_set_upper_fence(new_sibling, *middle_key_out);


    // Right Node (old_node)
    // middle_key < key <= original_upper_fence
    bnode_set_lower_fence(old_node, *middle_key_out);
    if (bnode_get_upper_fence(buffer, &original_upper_fence) == STATUS_SUCCESS) {
        bnode_set_upper_fence(old_node, original_upper_fence);
    }

    if (node_type == NODE_TYPE_LEAF) {
        bnode_copy_range(new_sibling, buffer, 0, 0, position + 1);
        bnode_copy_range(old_node, buffer, 0, position + 1, buffer->header.num_keys - position - 1);
    } else { // NODE_TYPE_INTERNAL
        ASSERT(node_type == NODE_TYPE_INTERNAL, "trying to split internal node");
        bnode_copy_range(new_sibling, buffer, 0, 0, position);
        s = bnode_get_value_child(buffer, position, &new_sibling->header.last_child);
        ASSERT(s == STATUS_SUCCESS, "Failed to get child pointer for left node last_child");
        bnode_copy_range(old_node, buffer, 0, position + 1, buffer->header.num_keys - position - 1);
        old_node->header.last_child = buffer->header.last_child;
    }
    ASSERT(new_sibling->header.num_keys + old_node->header.num_keys + (node_type == NODE_TYPE_INTERNAL ? 1 : 0) == buffer->header.num_keys, "Split lost keys");
    ASSERT(header_free_space(new_sibling->header) > 0, "New Left node full after split");
    ASSERT(header_free_space(old_node->header) > 0, "Old Right node full after split");
}

Separator bnode_get_separator(BNode const* const node) {
    ASSERT(node != NULL, "node is NULL in bnode_get_separator");
    BNodeUInt num_keys = node->header.num_keys;
    if (num_keys == 0) {
        return (Separator){0, 0};
    }
    if (num_keys == 1) {
        return (Separator){
            .position = 0,
            .key_length = node->slots[0].key_length,
        };
    }

    // Use heap_used / 2 as the target to split the volume of data evenly.
    const size_t target = node->header.heap_used / 2;
    size_t current_size = 0;
    BNodeUInt split_index = 0;

    // Find the index where cumulative size crosses half
    for (BNodeUInt i = 0; i < num_keys; i++) {
        const Slot s = node->slots[i];
        current_size += sizeof(Slot) + s.key_length + s.value_length;
        
        split_index = i;
        if (current_size >= target) {
            break;
        }
    }

    // Ensure we don't leave the right node completely empty if possible.
    // For leaves: left=[0, pos], right=[pos+1, end].
    // If pos == num_keys - 1, right is empty.
    if (split_index >= num_keys - 1) {
        split_index = num_keys - 2;
    }

    return (Separator){
        .position = split_index,
        .key_length = node->slots[split_index].key_length,
    };
}

bool bnode_has_space_for(BNode const* const node, size_t key_len, size_t value_len) {
    ASSERT(node != NULL, "node is NULL in bnode_has_space_for");
    const size_t required_space = sizeof(Slot) + key_len + value_len;
    return header_free_space(node->header) >= required_space;
}

void bnode_copy_range(BNode* const dest, const BNode* const src, 
                      BNodeUInt dest_start_index, BNodeUInt src_start_index, 
                      BNodeUInt num_slots) {
    ASSERT(dest != NULL, "dest is NULL in bnode_copy_range");
    ASSERT(src != NULL, "src is NULL in bnode_copy_range");
    if (num_slots == 0) {
        return;
    }
    const BNodeUInt old_dest_keys = dest->header.num_keys;

    DEBUG_SCOPE({
        size_t required_heap_space = 0;
        for (BNodeUInt i = 0; i < num_slots; i++) {
            const Slot slot = src->slots[src_start_index + i];
            required_heap_space += slot.key_length + slot.value_length;
        }
        const size_t required_total_space = (num_slots * sizeof(Slot)) + required_heap_space;
        ASSERT(header_free_space(dest->header) >= required_total_space, "Not enough space in destination.");
    });
    
    // Make room in the destination's slot array for the new slots.
    memmove(&dest->slots[dest_start_index + num_slots],
            &dest->slots[dest_start_index],
            (dest->header.num_keys - dest_start_index) * sizeof(Slot));

    // Copy the heap data and create the new slots one by one.
    for (BNodeUInt i = 0; i < num_slots; i++) {
        const BNodeUInt current_src_idx = src_start_index + i;
        const BNodeUInt current_dest_idx = dest_start_index + i;

        const Slot src_slot = src->slots[current_src_idx];
        const size_t data_len = src_slot.key_length + src_slot.value_length;
        dest->header.free_space_end -= data_len;
        dest->header.heap_used += data_len + sizeof(Slot);
        memcpy(bnode_data(dest) + dest->header.free_space_end,
               bnode_data(src) + src_slot.offset,
               data_len);
        dest->slots[current_dest_idx] = (Slot){
            .offset = dest->header.free_space_end,
            .key_length = src_slot.key_length,
            .value_length = src_slot.value_length
        };
    }
    dest->header.num_keys += num_slots;
    ASSERT(dest->header.num_keys == old_dest_keys + num_slots, "Copy range failed to update num_keys correctly");
}

// Fence keys are stored at the end of the heap, just like normal 
// key-value pairs. However, fences are immutable once written to the 
// heap; updating a fence simply orphans the old bytes and writes new 
// ones, requiring compaction to reclaim the space.
static void set_fence(BNode* const node, slice_t key, Fence* const fence) {
    ASSERT(node != NULL, "node is NULL in set_fence");
    ASSERT(header_free_space(node->header) >= key.len, "Not enough space to set fence key.");

    node->header.free_space_end -= key.len;
    node->header.heap_used += key.len;
    uint8_t* dest_ptr = bnode_data(node) + node->header.free_space_end;
    memcpy(dest_ptr, key.data, key.len);

    fence->offset = node->header.free_space_end;
    fence->length = (BNodeUInt)key.len;
}

void bnode_set_lower_fence(BNode* const node, slice_t key) {
    set_fence(node, key, &node->header.lower_fence);
}

void bnode_set_upper_fence(BNode* const node, slice_t key) {
    set_fence(node, key, &node->header.upper_fence);
}

// Maps a fence pointer to a slice. An offset of 0 is a special marker
// representing "infinity" (negative for lower, positive for upper).
static Status get_fence(BNode const* const node, const Fence* const fence, slice_t* const key_out) {
    ASSERT(node != NULL, "node is NULL in get_fence");
    ASSERT(key_out != NULL, "key_out is NULL in get_fence");
    if (fence->offset == 0) {
        return STATUS_MISSING; // Represents +/- infinity
    }
    key_out->data = bnode_data(node) + fence->offset;
    key_out->len = fence->length;
    return STATUS_SUCCESS;
}

Status bnode_get_lower_fence(BNode const* const node, slice_t* const key_out) {
    return get_fence(node, &node->header.lower_fence, key_out);
}

Status bnode_get_upper_fence(BNode const* const node, slice_t* const key_out) {
    return get_fence(node, &node->header.upper_fence, key_out);
}

bool bnode_is_in_fences(BNode const* const node, slice_t key) {
    ASSERT(node != NULL, "node is NULL in bnode_is_in_fences");
    slice_t lower_key;
    if (bnode_get_lower_fence(node, &lower_key) == STATUS_SUCCESS) {
        if (slice_compare(key, lower_key) <= 0) { // key <= lower_key
            return false;
        }
    }

    slice_t upper_key;
    if (bnode_get_upper_fence(node, &upper_key) == STATUS_SUCCESS) {
        if (slice_compare(key, upper_key) > 0) { // key > upper_key
            return false;
        }
    }
    return true;
}
