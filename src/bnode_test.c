#include "bnode.h"
#include "common.h"
#include "slice.h"
#include "test_common.h"
#include <stdio.h>

TEST_CASE(test_bnode_init) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;

    // Test initialization of a LEAF node
    bnode_init(node, NODE_TYPE_LEAF);
    TEST_ASSERT(node->header.node_type == NODE_TYPE_LEAF);
    TEST_ASSERT(node->header.num_keys == 0);
    TEST_ASSERT(node->header.heap_used == 0);
    TEST_ASSERT(node->header.free_space_end == DATA_BYTES);
    TEST_ASSERT(header_free_space(node->header) == DATA_BYTES);
    TEST_ASSERT(node->header.lower_fence.offset == 0);
    TEST_ASSERT(node->header.upper_fence.offset == 0);
    TEST_ASSERT(node->header.next_sibling == INVALID_PAGE_ID);
    TEST_ASSERT(node->header.prev_sibling == INVALID_PAGE_ID);

    // Test initialization of an INTERNAL node
    bnode_init(node, NODE_TYPE_INTERNAL);
    TEST_ASSERT(node->header.node_type == NODE_TYPE_INTERNAL);
    TEST_ASSERT(node->header.num_keys == 0);
    TEST_ASSERT(node->header.heap_used == 0);
    TEST_ASSERT(node->header.free_space_end == DATA_BYTES);
    TEST_ASSERT(node->header.last_child == 0);
    TEST_ASSERT(node->header.lower_fence.offset == 0);
    TEST_ASSERT(node->header.upper_fence.offset == 0);
    TEST_ASSERT(node->header.next_sibling == INVALID_PAGE_ID);
    TEST_ASSERT(node->header.prev_sibling == INVALID_PAGE_ID);
}

TEST_CASE(test_fence_set_get) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t lower_key = SLICE_LITERAL("fence_lower");
    slice_t upper_key = SLICE_LITERAL("fence_upper");

    bnode_set_lower_fence(node, lower_key);
    bnode_set_upper_fence(node, upper_key);
    
    slice_t retrieved_key;
    TEST_ASSERT(bnode_get_lower_fence(node, &retrieved_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(lower_key, retrieved_key));

    TEST_ASSERT(bnode_get_upper_fence(node, &retrieved_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(upper_key, retrieved_key));

    // Re-initializing a node clears fences.
    bnode_init(node, NODE_TYPE_LEAF);
    TEST_ASSERT(bnode_get_lower_fence(node, &retrieved_key) == STATUS_MISSING);
    TEST_ASSERT(bnode_get_upper_fence(node, &retrieved_key) == STATUS_MISSING);
}

TEST_CASE(test_leaf_insert_single) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t key = SLICE_LITERAL("test_key");
    slice_t value = SLICE_LITERAL("test_value");

    TEST_ASSERT(bnode_insert(node, key, value) == STATUS_SUCCESS);

    TEST_ASSERT(node->header.num_keys == 1);
    const size_t expected_heap_used = sizeof(Slot) + key.len + value.len;
    TEST_ASSERT(node->header.heap_used == expected_heap_used);

    slice_t k, v;
    bnode_get(node, 0, &k, &v);
    TEST_ASSERT(slices_equal(key, k));
    TEST_ASSERT(slices_equal(value, v));
    
    TEST_ASSERT(header_free_space(node->header) == header_free_space_after_compaction(node->header));
}

TEST_CASE(test_leaf_insert_empty_value) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t key = SLICE_LITERAL("test_key");
    slice_t value = SLICE_LITERAL("");

    TEST_ASSERT(bnode_insert(node, key, value) == STATUS_SUCCESS);

    TEST_ASSERT(node->header.num_keys == 1);
    const size_t expected_heap_used = sizeof(Slot) + key.len + value.len;
    TEST_ASSERT(node->header.heap_used == expected_heap_used);

    slice_t k, v;
    bnode_get(node, 0, &k, &v);
    TEST_ASSERT(slices_equal(key, k));
    TEST_ASSERT(slices_equal(value, v));

    TEST_ASSERT(header_free_space(node->header) == header_free_space_after_compaction(node->header));
}

TEST_CASE(test_leaf_lookup_single) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t key = SLICE_LITERAL("test_key");
    slice_t value = SLICE_LITERAL("test_value");

    TEST_ASSERT(bnode_insert(node, key, value) == STATUS_SUCCESS);

    slice_t value_out;
    TEST_ASSERT(bnode_lookup(node, key, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value, value_out));
}

TEST_CASE(test_leaf_insert_multiple) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t k1 = SLICE_LITERAL("key1");
    slice_t v1 = SLICE_LITERAL("value1");
    slice_t k2 = SLICE_LITERAL("key2");
    slice_t v2 = SLICE_LITERAL("value2");
    slice_t k3 = SLICE_LITERAL("key3");
    slice_t v3 = SLICE_LITERAL("value3");

    // Insert in non-sorted order
    TEST_ASSERT(bnode_insert(node, k1, v1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(node, k3, v3) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(node, k2, v2) == STATUS_SUCCESS);

    TEST_ASSERT(node->header.num_keys == 3);

    slice_t key_out;
    bnode_get_key(node, 0, &key_out);
    TEST_ASSERT(slices_equal(k1, key_out));
    bnode_get_key(node, 1, &key_out);
    TEST_ASSERT(slices_equal(k2, key_out));
    bnode_get_key(node, 2, &key_out);
    TEST_ASSERT(slices_equal(k3, key_out));

    slice_t value_out;
    TEST_ASSERT(bnode_lookup(node, k1, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(v1, value_out));
    TEST_ASSERT(bnode_lookup(node, k2, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(v2, value_out));
    TEST_ASSERT(bnode_lookup(node, k3, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(v3, value_out));
}

TEST_CASE(test_leaf_insert_duplicate) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t key = SLICE_LITERAL("test_key");
    slice_t value1 = SLICE_LITERAL("test_value");
    slice_t value2 = SLICE_LITERAL("exists");
    
    TEST_ASSERT(bnode_insert(node, key, value1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(node, key, value2) == STATUS_EXISTS);

    slice_t value_out;
    TEST_ASSERT(bnode_lookup(node, key, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value1, value_out));
}

TEST_CASE(test_leaf_insert_with_fences) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_LEAF);
    
    slice_t lower = SLICE_LITERAL("https://www.example.com/docs/prefix_test/");
    slice_t upper = SLICE_LITERAL("https://www.example.com/docs/prefix_test/upper");
    bnode_set_lower_fence(node, lower);
    bnode_set_upper_fence(node, upper);

    slice_t key = SLICE_LITERAL("https://www.example.com/docs/prefix_test/file1.txt");
    slice_t value = SLICE_LITERAL("test_value");

    TEST_ASSERT(bnode_is_in_fences(node, key));
    TEST_ASSERT(bnode_insert(node, key, value) == STATUS_SUCCESS);
    
    TEST_ASSERT(node->header.num_keys == 1);
    
    size_t expected_heap_used = lower.len + upper.len + sizeof(Slot) + key.len + value.len;
    TEST_ASSERT(node->header.heap_used == expected_heap_used);

    slice_t value_out;
    TEST_ASSERT(bnode_lookup(node, key, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value, value_out));
}

TEST_CASE(test_leaf_insert_out_of_space) {
    BNodeBuffer test_node;
    BNode* node = &test_node.node;
    bnode_init(node, NODE_TYPE_LEAF);

    char key_buf[20];
    char val_buf[20];
    int i = 0;

    while (true) {
        sprintf(key_buf, "key%d", i);
        sprintf(val_buf, "value%d", i);
        slice_t key = SLICE(key_buf, strlen(key_buf));
        slice_t value = SLICE(val_buf, strlen(val_buf));

        if (!bnode_has_space_for(node, key.len, value.len)) {
          // The node is now "full". Any further insertion would fail the
          // assertion inside bnode_insert. This is the success condition for
          // the test.
          break; 
        }

        bnode_insert(node, key, value);
        TEST_ASSERT(node->header.num_keys == (BNodeUInt)(i + 1));

        // Verify that all previously inserted keys are still lookup-able
        for (int j = 0; j <= i; j++) {
            char temp_key_buf[20];
            char temp_val_buf[20];
            sprintf(temp_key_buf, "key%d", j);
            sprintf(temp_val_buf, "value%d", j);
            slice_t temp_key = SLICE(temp_key_buf, strlen(temp_key_buf));
            slice_t expected_value = SLICE(temp_val_buf, strlen(temp_val_buf));
            
            slice_t value_out;
            TEST_ASSERT(bnode_lookup(node, temp_key, &value_out) == STATUS_SUCCESS);
            TEST_ASSERT(slices_equal(expected_value, value_out));
        }
        i++;
    }
}

TEST_CASE(test_leaf_remove_single) {
    BNodeBuffer test_node;
    BNode* node = &test_node.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t key = SLICE_LITERAL("test_key");
    slice_t value = SLICE_LITERAL("test_value");
    bnode_insert(node, key, value);

    slice_t value_out;
    TEST_ASSERT(bnode_lookup(node, key, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value, value_out));
    TEST_ASSERT(node->header.num_keys == 1);

    bnode_remove(node, key);
    TEST_ASSERT(node->header.num_keys == 0);
    TEST_ASSERT(node->header.heap_used == 0);
    TEST_ASSERT(bnode_lookup(node, key, &value_out) == STATUS_MISSING);
}

TEST_CASE(test_leaf_remove_multiple) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t k1 = SLICE_LITERAL("key1");
    slice_t v1 = SLICE_LITERAL("value1");
    slice_t k2 = SLICE_LITERAL("key2");
    slice_t v2 = SLICE_LITERAL("value2");
    slice_t k3 = SLICE_LITERAL("key3");
    slice_t v3 = SLICE_LITERAL("value3");

    TEST_ASSERT(bnode_insert(node, k1, v1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(node, k2, v2) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(node, k3, v3) == STATUS_SUCCESS);
    TEST_ASSERT(node->header.num_keys == 3);

    bnode_remove(node, k2);
    TEST_ASSERT(node->header.num_keys == 2);

    slice_t key_out;
    TEST_ASSERT(bnode_get_key(node, 0, &key_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(k1, key_out));
    TEST_ASSERT(bnode_get_key(node, 1, &key_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(k3, key_out));
    
    slice_t value_out;
    TEST_ASSERT(bnode_lookup(node, k1, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(v1, value_out));
    TEST_ASSERT(bnode_lookup(node, k3, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(v3, value_out));
    TEST_ASSERT(bnode_lookup(node, k2, &value_out) == STATUS_MISSING);

    // Trying to remove a non-existent key should do nothing.
    bnode_remove(node, k2);
    TEST_ASSERT(node->header.num_keys == 2);
}

TEST_CASE(test_leaf_remove_full_to_empty) {
    BNodeBuffer test_node;
    BNode* node = &test_node.node;
    bnode_init(node, NODE_TYPE_LEAF);

    // Use a fixed-size array to store keys, ensure it's large enough.
    const int max_keys = 200;
    slice_t keys[max_keys];
    char key_bufs[max_keys][20];
    char val_bufs[max_keys][20];
    int num_keys = 0;

    // Fill up the node
    while (num_keys < max_keys) {
        sprintf(key_bufs[num_keys], "key%d", num_keys);
        sprintf(val_bufs[num_keys], "value%d", num_keys);
        slice_t key = SLICE(key_bufs[num_keys], strlen(key_bufs[num_keys]));
        slice_t value = SLICE(val_bufs[num_keys], strlen(val_bufs[num_keys]));

        if (!bnode_has_space_for(node, key.len, value.len)) {
            break;
        }

        TEST_ASSERT(bnode_insert(node, key, value) == STATUS_SUCCESS);
        keys[num_keys] = key;
        num_keys++;
    }

    TEST_ASSERT(num_keys > 0); // Ensure we actually inserted something

    // Now remove all the keys in reverse order
    for (int i = num_keys - 1; i >= 0; i--) {
        bnode_remove(node, keys[i]);

        // Check that the removed key is gone
        slice_t value_out;
        TEST_ASSERT(bnode_lookup(node, keys[i], &value_out) == STATUS_MISSING);

        // Check that the remaining keys are still there
        for (int j = 0; j < i; j++) {
            TEST_ASSERT(bnode_lookup(node, keys[j], &value_out) == STATUS_SUCCESS);
        }
    }

    TEST_ASSERT(node->header.num_keys == 0);
    TEST_ASSERT(node->header.heap_used == 0);
}

TEST_CASE(test_leaf_copy_range_empty_src) {
    BNodeBuffer src_node_wrapper, dest_node_wrapper;
    BNode *src_node = &src_node_wrapper.node;
    BNode *dest_node = &dest_node_wrapper.node;
    bnode_init(src_node, NODE_TYPE_LEAF);
    bnode_init(dest_node, NODE_TYPE_LEAF);

    bnode_copy_range(dest_node, src_node, 0, 0, 0);

    TEST_ASSERT(dest_node->header.num_keys == 0);
    TEST_ASSERT(dest_node->header.heap_used == 0);
}

TEST_CASE(test_leaf_copy_range_basic) {
    BNodeBuffer src_node_wrapper, dest_node_wrapper;
    BNode *src_node = &src_node_wrapper.node;
    BNode *dest_node = &dest_node_wrapper.node;
    bnode_init(src_node, NODE_TYPE_LEAF);
    bnode_init(dest_node, NODE_TYPE_LEAF);

    TEST_ASSERT(bnode_insert(src_node, SLICE_LITERAL("key1"), SLICE_LITERAL("value1")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(src_node, SLICE_LITERAL("key2"), SLICE_LITERAL("value2")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(src_node, SLICE_LITERAL("key3"), SLICE_LITERAL("value3")) == STATUS_SUCCESS);

    const BNodeUInt initial_src_count = src_node->header.num_keys;
    const BNodeUInt initial_src_heap_used = src_node->header.heap_used;

    bnode_copy_range(dest_node, src_node, 0, 1, 2);

    TEST_ASSERT(dest_node->header.num_keys == 2);
    
    slice_t value_out;
    TEST_ASSERT(bnode_lookup(dest_node, SLICE_LITERAL("key2"), &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value_out, SLICE_LITERAL("value2")));
    TEST_ASSERT(bnode_lookup(dest_node, SLICE_LITERAL("key3"), &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value_out, SLICE_LITERAL("value3")));
    
    // Source node should be unchanged.
    TEST_ASSERT(src_node->header.num_keys == initial_src_count);
    TEST_ASSERT(src_node->header.heap_used == initial_src_heap_used);

    // Verify dest heap usage
    size_t expected_heap = (sizeof(Slot) * 2) + 
                           strlen("key2") + strlen("value2") +
                           strlen("key3") + strlen("value3");
    TEST_ASSERT(dest_node->header.heap_used == expected_heap);
}

TEST_CASE(test_leaf_copy_range_with_destination_offset) {
    BNodeBuffer src_wrapper, dest_wrapper;
    BNode *src = &src_wrapper.node;
    BNode *dest = &dest_wrapper.node;
    bnode_init(src, NODE_TYPE_LEAF);
    bnode_init(dest, NODE_TYPE_LEAF);

    TEST_ASSERT(bnode_insert(src, SLICE_LITERAL("key1"), SLICE_LITERAL("value1")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(src, SLICE_LITERAL("key2"), SLICE_LITERAL("value2")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(dest, SLICE_LITERAL("key0"), SLICE_LITERAL("value0")) == STATUS_SUCCESS);

    bnode_copy_range(dest, src, 1, 0, 2);

    TEST_ASSERT(dest->header.num_keys == 3);

    slice_t key_out, value_out;
    TEST_ASSERT(bnode_get(dest, 0, &key_out, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(key_out, SLICE_LITERAL("key0")));
    TEST_ASSERT(slices_equal(value_out, SLICE_LITERAL("value0")));
    
    TEST_ASSERT(bnode_get(dest, 1, &key_out, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(key_out, SLICE_LITERAL("key1")));
    TEST_ASSERT(slices_equal(value_out, SLICE_LITERAL("value1")));

    TEST_ASSERT(bnode_get(dest, 2, &key_out, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(key_out, SLICE_LITERAL("key2")));
    TEST_ASSERT(slices_equal(value_out, SLICE_LITERAL("value2")));
}

TEST_CASE(test_leaf_copy_range_zero_count) {
    BNodeBuffer src_wrapper, dest_wrapper;
    BNode *src = &src_wrapper.node;
    BNode *dest = &dest_wrapper.node;
    bnode_init(src, NODE_TYPE_LEAF);
    bnode_init(dest, NODE_TYPE_LEAF);
    TEST_ASSERT(bnode_insert(src, SLICE_LITERAL("key1"), SLICE_LITERAL("value1")) == STATUS_SUCCESS);

    // Copy 0 slots
    bnode_copy_range(dest, src, 0, 0, 0);

    TEST_ASSERT(dest->header.num_keys == 0);
    TEST_ASSERT(dest->header.heap_used == 0);
    TEST_ASSERT(src->header.num_keys == 1);
}

TEST_CASE(test_leaf_copy_range_inner) {
    BNodeBuffer src_wrapper, dest_wrapper;
    BNode *src = &src_wrapper.node;
    BNode *dest = &dest_wrapper.node;
    bnode_init(src, NODE_TYPE_LEAF);
    bnode_init(dest, NODE_TYPE_LEAF);

    TEST_ASSERT(bnode_insert(src, SLICE_LITERAL("key1"), SLICE_LITERAL("value1")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(src, SLICE_LITERAL("key2"), SLICE_LITERAL("value2")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(src, SLICE_LITERAL("key3"), SLICE_LITERAL("value3")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(src, SLICE_LITERAL("key4"), SLICE_LITERAL("value4")) == STATUS_SUCCESS);

    bnode_copy_range(dest, src, 0, 1, 2);

    TEST_ASSERT(dest->header.num_keys == 2);
    slice_t value_out;
    TEST_ASSERT(bnode_lookup(dest, SLICE_LITERAL("key2"), &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value_out, SLICE_LITERAL("value2")));
    TEST_ASSERT(bnode_lookup(dest, SLICE_LITERAL("key3"), &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value_out, SLICE_LITERAL("value3")));

    TEST_ASSERT(src->header.num_keys == 4);
}

TEST_CASE(test_leaf_split_basic) {
    BNodeBuffer left_wrapper, right_wrapper, buffer_wrapper;
    BNode *old_node = &left_wrapper.node;   // Will become High (Right)
    BNode *new_sibling = &right_wrapper.node; // Will become Low (Left)
    BNode *buffer = &buffer_wrapper.node;
    bnode_init(old_node, NODE_TYPE_LEAF);

    slice_t lower_fence = SLICE_LITERAL("key0");
    slice_t upper_fence = SLICE_LITERAL("keyZ");
    bnode_set_lower_fence(old_node, lower_fence);
    bnode_set_upper_fence(old_node, upper_fence);

    slice_t k1 = SLICE_LITERAL("key1");
    slice_t v1 = SLICE_LITERAL("value1");
    slice_t k2 = SLICE_LITERAL("key2");
    slice_t v2 = SLICE_LITERAL("value2");

    TEST_ASSERT(bnode_insert(old_node, k1, v1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(old_node, k2, v2) == STATUS_SUCCESS);
    
    slice_t middle_key;
    // Split after "key1" (position 0). 
    // New (Left): [key1]
    // Old (Right): [key2]
    bnode_split(old_node, new_sibling, buffer, 0, &middle_key);

    TEST_ASSERT(old_node->header.num_keys == 1);
    TEST_ASSERT(new_sibling->header.num_keys == 1);
    TEST_ASSERT(slices_equal(middle_key, k1));

    slice_t value_out;
    TEST_ASSERT(bnode_lookup(new_sibling, k1, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value_out, v1));
    TEST_ASSERT(bnode_lookup(old_node, k2, &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value_out, v2));

    // Check fences
    slice_t fence_key;
    // New Sibling (Left) should be (original lower, middle_key]
    TEST_ASSERT(bnode_get_lower_fence(new_sibling, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, lower_fence));
    TEST_ASSERT(bnode_get_upper_fence(new_sibling, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, middle_key));

    // Old Node (Right) should be (middle_key, original upper]
    TEST_ASSERT(bnode_get_lower_fence(old_node, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, middle_key));
    TEST_ASSERT(bnode_get_upper_fence(old_node, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, upper_fence));
}

TEST_CASE(test_leaf_split_minimum) {
    BNodeBuffer left_wrapper, right_wrapper, buffer_wrapper;
    BNode *old_node = &left_wrapper.node;
    BNode *new_sibling = &right_wrapper.node;
    BNode *buffer = &buffer_wrapper.node;
    bnode_init(old_node, NODE_TYPE_LEAF);

    TEST_ASSERT(bnode_insert(old_node, SLICE_LITERAL("key1"), SLICE_LITERAL("value1")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(old_node, SLICE_LITERAL("key2"), SLICE_LITERAL("value2")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(old_node, SLICE_LITERAL("key3"), SLICE_LITERAL("value3")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(old_node, SLICE_LITERAL("key4"), SLICE_LITERAL("value4")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(old_node, SLICE_LITERAL("key5"), SLICE_LITERAL("value5")) == STATUS_SUCCESS);

    slice_t middle_key;
    // Split at index 0. key1 is separator.
    // New (Left): [key1]
    // Old (Right): [key2, key3, key4, key5]
    bnode_split(old_node, new_sibling, buffer, 0, &middle_key);

    TEST_ASSERT(new_sibling->header.num_keys == 1);
    TEST_ASSERT(old_node->header.num_keys == 4);
    TEST_ASSERT(slices_equal(middle_key, SLICE_LITERAL("key1")));

    slice_t value_out;
    TEST_ASSERT(bnode_lookup(new_sibling, SLICE_LITERAL("key1"), &value_out) == STATUS_SUCCESS);
    
    TEST_ASSERT(bnode_lookup(old_node, SLICE_LITERAL("key2"), &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_lookup(old_node, SLICE_LITERAL("key5"), &value_out) == STATUS_SUCCESS);

    // Check fences
    slice_t fence_key;
    // New Sibling (Left) -> Upper = Middle
    TEST_ASSERT(bnode_get_upper_fence(new_sibling, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, middle_key));
    
    // Old Node (Right) -> Lower = Middle
    TEST_ASSERT(bnode_get_lower_fence(old_node, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, middle_key));
}

TEST_CASE(test_leaf_split_maximum) {
    BNodeBuffer left_wrapper, right_wrapper, buffer_wrapper;
    BNode *old_node = &left_wrapper.node;
    BNode *new_sibling = &right_wrapper.node;
    BNode *buffer = &buffer_wrapper.node;
    bnode_init(old_node, NODE_TYPE_LEAF);

    TEST_ASSERT(bnode_insert(old_node, SLICE_LITERAL("key1"), SLICE_LITERAL("value1")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(old_node, SLICE_LITERAL("key2"), SLICE_LITERAL("value2")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(old_node, SLICE_LITERAL("key3"), SLICE_LITERAL("value3")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(old_node, SLICE_LITERAL("key4"), SLICE_LITERAL("value4")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(old_node, SLICE_LITERAL("key5"), SLICE_LITERAL("value5")) == STATUS_SUCCESS);

    slice_t middle_key;
    // Split at index 3 (key4).
    // New (Left): [key1, key2, key3, key4]
    // Old (Right): [key5]
    bnode_split(old_node, new_sibling, buffer, 3, &middle_key);

    TEST_ASSERT(new_sibling->header.num_keys == 4);
    TEST_ASSERT(old_node->header.num_keys == 1);
    TEST_ASSERT(slices_equal(middle_key, SLICE_LITERAL("key4")));

    slice_t value_out;
    TEST_ASSERT(bnode_lookup(new_sibling, SLICE_LITERAL("key1"), &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_lookup(new_sibling, SLICE_LITERAL("key4"), &value_out) == STATUS_SUCCESS);

    TEST_ASSERT(bnode_lookup(old_node, SLICE_LITERAL("key5"), &value_out) == STATUS_SUCCESS);
}

TEST_CASE(test_leaf_compact_basic) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_LEAF);

    TEST_ASSERT(bnode_insert(node, SLICE_LITERAL("key1"), SLICE_LITERAL("value1")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(node, SLICE_LITERAL("key2"), SLICE_LITERAL("value2")) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(node, SLICE_LITERAL("key3"), SLICE_LITERAL("value3")) == STATUS_SUCCESS);
    
    bnode_remove(node, SLICE_LITERAL("key2"));
    
    const BNodeUInt initial_heap_used = node->header.heap_used;
    const BNodeUInt initial_free_space = header_free_space(node->header);
    const BNodeUInt free_space_after_compaction = header_free_space_after_compaction(node->header);
    
    TEST_ASSERT(initial_free_space < free_space_after_compaction);

    bnode_compact(node);

    TEST_ASSERT(node->header.heap_used == initial_heap_used);
    TEST_ASSERT(header_free_space(node->header) > initial_free_space);
    TEST_ASSERT(header_free_space(node->header) == free_space_after_compaction);
    TEST_ASSERT(node->header.num_keys == 2);

    slice_t value_out;
    TEST_ASSERT(bnode_lookup(node, SLICE_LITERAL("key1"), &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value_out, SLICE_LITERAL("value1")));
    TEST_ASSERT(bnode_lookup(node, SLICE_LITERAL("key2"), &value_out) == STATUS_MISSING);
    TEST_ASSERT(bnode_lookup(node, SLICE_LITERAL("key3"), &value_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value_out, SLICE_LITERAL("value3")));
}

TEST_CASE(test_leaf_compact_full_node) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_LEAF);

    char key_buf[20];
    char val_buf[20];
    int i = 0;

    // Fill up the node completely
    while (true) {
        sprintf(key_buf, "key%d", i);
        sprintf(val_buf, "value%d", i++);
        slice_t key = SLICE(key_buf, strlen(key_buf));
        slice_t value = SLICE(val_buf, strlen(val_buf));

        if (!bnode_has_space_for(node, key.len, value.len)) {
            break;
        }
        TEST_ASSERT(bnode_insert(node, key, value) == STATUS_SUCCESS);
    }

    const BNodeUInt original_free_space = header_free_space(node->header);
    const BNodeUInt original_heap_used = node->header.heap_used;
    const BNodeUInt original_free_space_end = node->header.free_space_end;

    // Compacting a full node with no orphaned data should not change its state.
    bnode_compact(node);

    TEST_ASSERT(header_free_space(node->header) == original_free_space);
    TEST_ASSERT(node->header.heap_used == original_heap_used);
    TEST_ASSERT(node->header.free_space_end == original_free_space_end);
}

TEST_CASE(test_internal_insert_single) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    slice_t key = SLICE_LITERAL("test_key");
    page_id_t child_id = 123;

    TEST_ASSERT(bnode_insert_child(node, key, child_id) == STATUS_SUCCESS);
    TEST_ASSERT(node->header.num_keys == 1);
    TEST_ASSERT(node->header.heap_used == (sizeof(Slot) + key.len + sizeof(page_id_t)));

    slice_t key_out;
    page_id_t child_out;
    TEST_ASSERT(bnode_get_child(node, 0, &key_out, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(key, key_out));
    TEST_ASSERT(child_id == child_out);

    TEST_ASSERT(header_free_space(node->header) == header_free_space_after_compaction(node->header));
}

TEST_CASE(test_internal_lookup_single) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    slice_t key = SLICE_LITERAL("test_key");
    page_id_t child_id = 123;

    TEST_ASSERT(bnode_insert_child(node, key, child_id) == STATUS_SUCCESS);
    page_id_t child_out;
    TEST_ASSERT(bnode_lookup_child(node, key, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_id == child_out);
}

TEST_CASE(test_internal_insert_multiple) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    slice_t k1 = SLICE_LITERAL("key1");
    page_id_t pid1 = 1;
    slice_t k2 = SLICE_LITERAL("key2");
    page_id_t pid2 = 2;
    slice_t k3 = SLICE_LITERAL("key3");
    page_id_t pid3 = 3;

    // Insert out of order
    TEST_ASSERT(bnode_insert_child(node, k1, pid1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(node, k3, pid3) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(node, k2, pid2) == STATUS_SUCCESS);

    TEST_ASSERT(node->header.num_keys == 3);

    page_id_t child_out;
    TEST_ASSERT(bnode_lookup_child(node, k1, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == pid1);
    TEST_ASSERT(bnode_lookup_child(node, k2, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == pid2);
    TEST_ASSERT(bnode_lookup_child(node, k3, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == pid3);
}

TEST_CASE(test_internal_lookup_inbetween) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    TEST_ASSERT(bnode_insert_child(node, SLICE_LITERAL("key1"), 1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(node, SLICE_LITERAL("key3"), 3) == STATUS_SUCCESS);

    page_id_t child_out;

    // Exact matches
    TEST_ASSERT(bnode_lookup_child(node, SLICE_LITERAL("key1"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 1);
    TEST_ASSERT(bnode_lookup_child(node, SLICE_LITERAL("key3"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 3);

    // In-between and boundary lookups
    TEST_ASSERT(bnode_lookup_child(node, SLICE_LITERAL("key0"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 1);
    TEST_ASSERT(bnode_lookup_child(node, SLICE_LITERAL("key2"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 3);
}

TEST_CASE(test_internal_lookup_upper) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    node->header.last_child = 20;
    TEST_ASSERT(bnode_insert_child(node, SLICE_LITERAL("key1"), 10) == STATUS_SUCCESS);

    page_id_t child_out;
    TEST_ASSERT(bnode_lookup_child(node, SLICE_LITERAL("key0"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 10);

    TEST_ASSERT(bnode_lookup_child(node, SLICE_LITERAL("key4"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 20);
}

TEST_CASE(test_internal_insert_duplicate) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    slice_t key = SLICE_LITERAL("test_key");
    TEST_ASSERT(bnode_insert_child(node, key, 100) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(node, key, 200) == STATUS_EXISTS);

    page_id_t child_out;
    TEST_ASSERT(bnode_get_value_child(node, 0, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 100); // Original value should be preserved.
}

TEST_CASE(test_internal_insert_with_fences) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);
    
    bnode_set_lower_fence(node, SLICE_LITERAL("a"));
    bnode_set_upper_fence(node, SLICE_LITERAL("z"));

    slice_t key = SLICE_LITERAL("key");
    page_id_t pid = 123;
    TEST_ASSERT(bnode_insert_child(node, key, pid) == STATUS_SUCCESS);
    TEST_ASSERT(node->header.num_keys == 1);

    page_id_t child_out;
    TEST_ASSERT(bnode_lookup_child(node, key, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == pid);
}

TEST_CASE(test_internal_insert_out_of_space) {
    BNodeBuffer test_node;
    BNode* node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    char key_buf[20];
    int i = 0;

    while (true) {
        sprintf(key_buf, "key%03d", i); // Use fixed width to ensure sorting
        slice_t key = SLICE(key_buf, strlen(key_buf));
        page_id_t child_id = (page_id_t)i;

        if (!bnode_has_space_for(node, key.len, sizeof(page_id_t))) {
            break; 
        }

        TEST_ASSERT(bnode_insert_child(node, key, child_id) == STATUS_SUCCESS);
        TEST_ASSERT(node->header.num_keys == (BNodeUInt)(i + 1));

        // Verify all previously inserted keys
        for (int j = 0; j <= i; j++) {
            char temp_key_buf[20];
            sprintf(temp_key_buf, "key%03d", j);
            slice_t temp_key = SLICE(temp_key_buf, strlen(temp_key_buf));
            page_id_t expected_child_id = (page_id_t)j;
            
            page_id_t child_out;
            TEST_ASSERT(bnode_lookup_child(node, temp_key, &child_out) == STATUS_SUCCESS);
            TEST_ASSERT(child_out == expected_child_id);
        }
        i++;
    }
}

TEST_CASE(test_internal_remove_single) {
    BNodeBuffer test_node;
    BNode* node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    slice_t key = SLICE_LITERAL("test_key");
    page_id_t pid = 123;
    TEST_ASSERT(bnode_insert_child(node, key, pid) == STATUS_SUCCESS);
    TEST_ASSERT(node->header.num_keys == 1);

    bnode_remove(node, key);
    TEST_ASSERT(node->header.num_keys == 0);
    TEST_ASSERT(node->header.heap_used == 0);
}

TEST_CASE(test_internal_remove_multiple) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    slice_t k1 = SLICE_LITERAL("key1");
    page_id_t pid1 = 1;
    slice_t k2 = SLICE_LITERAL("key2");
    page_id_t pid2 = 2;
    slice_t k3 = SLICE_LITERAL("key3");
    page_id_t pid3 = 3;

    TEST_ASSERT(bnode_insert_child(node, k1, pid1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(node, k2, pid2) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(node, k3, pid3) == STATUS_SUCCESS);
    TEST_ASSERT(node->header.num_keys == 3);

    bnode_remove(node, k2);
    TEST_ASSERT(node->header.num_keys == 2);

    slice_t key_out;
    page_id_t child_out;
    
    TEST_ASSERT(bnode_get_child(node, 0, &key_out, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(k1, key_out));
    TEST_ASSERT(child_out == pid1);

    TEST_ASSERT(bnode_get_child(node, 1, &key_out, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(k3, key_out));
    TEST_ASSERT(child_out == pid3);

    // Removing a non-existent key should not change anything.
    bnode_remove(node, k2);
    TEST_ASSERT(node->header.num_keys == 2);
}

TEST_CASE(test_internal_remove_with_fences) {
    BNodeBuffer test_node;
    BNode *node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);
    
    bnode_set_lower_fence(node, SLICE_LITERAL("a"));
    bnode_set_upper_fence(node, SLICE_LITERAL("z"));
    const BNodeUInt initial_heap = node->header.heap_used;

    TEST_ASSERT(bnode_insert_child(node, SLICE_LITERAL("key"), 123) == STATUS_SUCCESS);
    bnode_remove(node, SLICE_LITERAL("key"));
    
    TEST_ASSERT(node->header.num_keys == 0);
    TEST_ASSERT(node->header.heap_used == initial_heap);
}

TEST_CASE(test_internal_remove_full_to_empty) {
    BNodeBuffer test_node;
    BNode* node = &test_node.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    const int max_keys = 200;
    slice_t keys[max_keys];
    char key_bufs[max_keys][20];
    int num_keys = 0;

    // Fill up the node
    while (num_keys < max_keys) {
        sprintf(key_bufs[num_keys], "key%03d", num_keys);
        slice_t key = SLICE(key_bufs[num_keys], strlen(key_bufs[num_keys]));
        
        if (!bnode_has_space_for(node, key.len, sizeof(page_id_t))) {
            break;
        }

        TEST_ASSERT(bnode_insert_child(node, key, (page_id_t)num_keys) == STATUS_SUCCESS);
        keys[num_keys] = key;
        num_keys++;
    }

    TEST_ASSERT(num_keys > 0);

    // Remove all keys in reverse order
    for (int i = num_keys - 1; i >= 0; i--) {
        bnode_remove(node, keys[i]);
        TEST_ASSERT(node->header.num_keys == (BNodeUInt)i);
    }

    TEST_ASSERT(node->header.num_keys == 0);
    TEST_ASSERT(node->header.heap_used == 0);
}

TEST_CASE(test_internal_copy_range_empty_src) {
    BNodeBuffer src_wrapper, dest_wrapper;
    BNode *src = &src_wrapper.node;
    BNode *dest = &dest_wrapper.node;
    bnode_init(src, NODE_TYPE_INTERNAL);
    bnode_init(dest, NODE_TYPE_INTERNAL);

    bnode_copy_range(dest, src, 0, 0, 0);

    TEST_ASSERT(dest->header.num_keys == 0);
    TEST_ASSERT(dest->header.heap_used == 0);
}

TEST_CASE(test_internal_copy_range_basic) {
    BNodeBuffer src_wrapper, dest_wrapper;
    BNode *src = &src_wrapper.node;
    BNode *dest = &dest_wrapper.node;
    bnode_init(src, NODE_TYPE_INTERNAL);
    bnode_init(dest, NODE_TYPE_INTERNAL);

    TEST_ASSERT(bnode_insert_child(src, SLICE_LITERAL("key1"), 1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(src, SLICE_LITERAL("key2"), 2) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(src, SLICE_LITERAL("key3"), 3) == STATUS_SUCCESS);

    // Copy "key2" and "key3" from src to dest
    bnode_copy_range(dest, src, 0, 1, 2);

    TEST_ASSERT(dest->header.num_keys == 2);
    
    page_id_t child_out;
    TEST_ASSERT(bnode_lookup_child(dest, SLICE_LITERAL("key2"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 2);
    TEST_ASSERT(bnode_lookup_child(dest, SLICE_LITERAL("key3"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 3);
    
    TEST_ASSERT(src->header.num_keys == 3);
}

TEST_CASE(test_internal_copy_range_with_destination_offset) {
    BNodeBuffer src_wrapper, dest_wrapper;
    BNode *src = &dest_wrapper.node;
    BNode *dest = &src_wrapper.node;
    bnode_init(src, NODE_TYPE_INTERNAL);
    bnode_init(dest, NODE_TYPE_INTERNAL);

    TEST_ASSERT(bnode_insert_child(src, SLICE_LITERAL("key1"), 1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(src, SLICE_LITERAL("key2"), 2) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(dest, SLICE_LITERAL("key0"), 0) == STATUS_SUCCESS);

    bnode_copy_range(dest, src, 1, 0, 2);

    TEST_ASSERT(dest->header.num_keys == 3);

    slice_t key_out;
    page_id_t child_out;
    TEST_ASSERT(bnode_get_child(dest, 0, &key_out, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(key_out, SLICE_LITERAL("key0")) && child_out == 0);
    
    TEST_ASSERT(bnode_get_child(dest, 1, &key_out, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(key_out, SLICE_LITERAL("key1")) && child_out == 1);

    TEST_ASSERT(bnode_get_child(dest, 2, &key_out, &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(key_out, SLICE_LITERAL("key2")) && child_out == 2);
}

TEST_CASE(test_internal_copy_range_zero_count) {
    BNodeBuffer src_wrapper, dest_wrapper;
    BNode *src = &src_wrapper.node;
    BNode *dest = &dest_wrapper.node;
    bnode_init(src, NODE_TYPE_INTERNAL);
    bnode_init(dest, NODE_TYPE_INTERNAL);
    TEST_ASSERT(bnode_insert_child(src, SLICE_LITERAL("key1"), 1) == STATUS_SUCCESS);

    bnode_copy_range(dest, src, 0, 0, 0);

    TEST_ASSERT(dest->header.num_keys == 0);
    TEST_ASSERT(dest->header.heap_used == 0);
    TEST_ASSERT(src->header.num_keys == 1);
}

TEST_CASE(test_internal_copy_range_inner) {
    BNodeBuffer src_wrapper, dest_wrapper;
    BNode *src = &src_wrapper.node;
    BNode *dest = &dest_wrapper.node;
    bnode_init(src, NODE_TYPE_INTERNAL);
    bnode_init(dest, NODE_TYPE_INTERNAL);

    TEST_ASSERT(bnode_insert_child(src, SLICE_LITERAL("key1"), 1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(src, SLICE_LITERAL("key2"), 2) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(src, SLICE_LITERAL("key3"), 3) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(src, SLICE_LITERAL("key4"), 4) == STATUS_SUCCESS);

    // Copy "key2", "key3" from the middle of src
    bnode_copy_range(dest, src, 0, 1, 2);

    TEST_ASSERT(dest->header.num_keys == 2);
    page_id_t child_out;
    TEST_ASSERT(bnode_lookup_child(dest, SLICE_LITERAL("key2"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 2);
    TEST_ASSERT(bnode_lookup_child(dest, SLICE_LITERAL("key3"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 3);

    TEST_ASSERT(src->header.num_keys == 4);
}


TEST_CASE(test_internal_split_basic) {
    BNodeBuffer left_wrapper, right_wrapper, buffer_wrapper;
    BNode *old_node = &left_wrapper.node; // High (Right)
    BNode *new_sibling = &right_wrapper.node; // Low (Left)
    BNode *buffer = &buffer_wrapper.node;
    bnode_init(old_node, NODE_TYPE_INTERNAL);

    slice_t lower_fence = SLICE_LITERAL("key");
    slice_t upper_fence = SLICE_LITERAL("keyz");
    bnode_set_lower_fence(old_node, lower_fence);
    bnode_set_upper_fence(old_node, upper_fence);

    TEST_ASSERT(bnode_insert_child(old_node, SLICE_LITERAL("key1"), 1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(old_node, SLICE_LITERAL("key2"), 2) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(old_node, SLICE_LITERAL("key3"), 3) == STATUS_SUCCESS);
    old_node->header.last_child = 4;

    slice_t middle_key;
    // Split on "key2" (index 1).
    // key2 is promoted.
    // New (Left): Keys < key2. [key1]. last_child = 2 (pointer for key2 range).
    // Old (Right): Keys > key2. [key3]. last_child = 4.
    bnode_split(old_node, new_sibling, buffer, 1, &middle_key);

    TEST_ASSERT(slices_equal(middle_key, SLICE_LITERAL("key2")));
    TEST_ASSERT(new_sibling->header.num_keys == 1);
    TEST_ASSERT(old_node->header.num_keys == 1);
    
    // Check New Sibling (Left)
    page_id_t child_out;
    TEST_ASSERT(bnode_lookup_child(new_sibling, SLICE_LITERAL("key1"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 1);
    TEST_ASSERT(new_sibling->header.last_child == 2);

    // Check Old Node (Right)
    TEST_ASSERT(bnode_lookup_child(old_node, SLICE_LITERAL("key3"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 3);
    TEST_ASSERT(old_node->header.last_child == 4);

    // Check fences
    slice_t fence_key;
    // New Sibling (Left) -> Upper = Middle
    TEST_ASSERT(bnode_get_lower_fence(new_sibling, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, lower_fence));
    TEST_ASSERT(bnode_get_upper_fence(new_sibling, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, middle_key));

    // Old Node (Right) -> Lower = Middle
    TEST_ASSERT(bnode_get_lower_fence(old_node, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, middle_key));
    TEST_ASSERT(bnode_get_upper_fence(old_node, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, upper_fence));
}

TEST_CASE(test_internal_split_minimum) {
    BNodeBuffer left_wrapper, right_wrapper, buffer_wrapper;
    BNode *old_node = &left_wrapper.node;
    BNode *new_sibling = &right_wrapper.node;
    BNode *buffer = &buffer_wrapper.node;
    bnode_init(old_node, NODE_TYPE_INTERNAL);

    TEST_ASSERT(bnode_insert_child(old_node, SLICE_LITERAL("key1"), 1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(old_node, SLICE_LITERAL("key2"), 2) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(old_node, SLICE_LITERAL("key3"), 3) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(old_node, SLICE_LITERAL("key4"), 4) == STATUS_SUCCESS);
    old_node->header.last_child = 5;

    slice_t middle_key;
    // Split on "key2" (index 1).
    // New (Left): [key1]. Last = 2.
    // Old (Right): [key3, key4]. Last = 5.
    bnode_split(old_node, new_sibling, buffer, 1, &middle_key);

    TEST_ASSERT(slices_equal(middle_key, SLICE_LITERAL("key2")));
    TEST_ASSERT(new_sibling->header.num_keys == 1);
    TEST_ASSERT(old_node->header.num_keys == 2);
    TEST_ASSERT(new_sibling->header.last_child == 2);
    TEST_ASSERT(old_node->header.last_child == 5);

    // Check fences
    slice_t fence_key;
    TEST_ASSERT(bnode_get_upper_fence(new_sibling, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, middle_key));

    TEST_ASSERT(bnode_get_lower_fence(old_node, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, middle_key));
}

TEST_CASE(test_internal_split_maximum) {
    BNodeBuffer left_wrapper, right_wrapper, buffer_wrapper;
    BNode *old_node = &left_wrapper.node;
    BNode *new_sibling = &right_wrapper.node;
    BNode *buffer = &buffer_wrapper.node;
    bnode_init(old_node, NODE_TYPE_INTERNAL);

    TEST_ASSERT(bnode_insert_child(old_node, SLICE_LITERAL("key1"), 1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(old_node, SLICE_LITERAL("key2"), 2) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(old_node, SLICE_LITERAL("key3"), 3) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(old_node, SLICE_LITERAL("key4"), 4) == STATUS_SUCCESS);
    old_node->header.last_child = 5;

    slice_t middle_key;
    // Split on "key3" (index 2).
    // New (Left): [key1, key2]. Last = 3.
    // Old (Right): [key4]. Last = 5.
    bnode_split(old_node, new_sibling, buffer, 2, &middle_key);

    TEST_ASSERT(slices_equal(middle_key, SLICE_LITERAL("key3")));
    TEST_ASSERT(new_sibling->header.num_keys == 2);
    TEST_ASSERT(old_node->header.num_keys == 1);
    TEST_ASSERT(new_sibling->header.last_child == 3);
    TEST_ASSERT(old_node->header.last_child == 5);

    // Check fences
    slice_t fence_key;
    TEST_ASSERT(bnode_get_upper_fence(new_sibling, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, middle_key));

    TEST_ASSERT(bnode_get_lower_fence(old_node, &fence_key) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(fence_key, middle_key));
}

TEST_CASE(test_internal_compact_basic) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    TEST_ASSERT(bnode_insert_child(node, SLICE_LITERAL("key1"), 1) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(node, SLICE_LITERAL("key2"), 2) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert_child(node, SLICE_LITERAL("key3"), 3) == STATUS_SUCCESS);
    node->header.last_child = 4;

    bnode_remove(node, SLICE_LITERAL("key2"));

    const BNodeUInt initial_heap_used = node->header.heap_used;
    const BNodeUInt initial_free_space = header_free_space(node->header);
    const BNodeUInt free_space_after_compaction = header_free_space_after_compaction(node->header);

    TEST_ASSERT(initial_free_space < free_space_after_compaction);

    bnode_compact(node);

    TEST_ASSERT(node->header.heap_used == initial_heap_used);
    TEST_ASSERT(header_free_space(node->header) > initial_free_space);
    TEST_ASSERT(header_free_space(node->header) == free_space_after_compaction);
    TEST_ASSERT(node->header.num_keys == 2);

    page_id_t child_out;
    TEST_ASSERT(bnode_lookup_child(node, SLICE_LITERAL("key1"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 1);
    TEST_ASSERT(bnode_lookup_child(node, SLICE_LITERAL("key3"), &child_out) == STATUS_SUCCESS);
    TEST_ASSERT(child_out == 3);
    
    // Compaction should preserve the last_child pointer
    TEST_ASSERT(node->header.last_child == 4);
}

TEST_CASE(test_internal_compact_full_node) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_INTERNAL);

    char key_buf[20];
    int i = 0;

    // Fill up the node completely
    while (true) {
        sprintf(key_buf, "key%03d", i);
        slice_t key = SLICE(key_buf, strlen(key_buf));
        
        if (!bnode_has_space_for(node, key.len, sizeof(page_id_t))) {
            break;
        }
        TEST_ASSERT(bnode_insert_child(node, key, (page_id_t)i) == STATUS_SUCCESS);
        i++;
    }
    node->header.last_child = (page_id_t)i;

    const BNodeUInt original_free_space = header_free_space(node->header);
    const BNodeUInt original_heap_used = node->header.heap_used;
    const BNodeUInt original_free_space_end = node->header.free_space_end;

    bnode_compact(node);

    TEST_ASSERT(header_free_space(node->header) == original_free_space);
    TEST_ASSERT(node->header.heap_used == original_heap_used);
    TEST_ASSERT(node->header.free_space_end == original_free_space_end);
    TEST_ASSERT(node->header.last_child == (page_id_t)i);
}

TEST_CASE(test_leaf_upsert_insert_new) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t key = SLICE_LITERAL("key1");
    slice_t value = SLICE_LITERAL("value1");

    TEST_ASSERT(bnode_upsert(node, key, value) == STATUS_SUCCESS);
    TEST_ASSERT(node->header.num_keys == 1);
    
    slice_t val_out;
    TEST_ASSERT(bnode_lookup(node, key, &val_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(value, val_out));
}

TEST_CASE(test_leaf_upsert_update_fits_in_slot) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t key = SLICE_LITERAL("key1");
    slice_t val_initial = SLICE_LITERAL("long_value_string");
    slice_t val_update = SLICE_LITERAL("short");

    TEST_ASSERT(bnode_insert(node, key, val_initial) == STATUS_SUCCESS);
    const BNodeUInt initial_offset = node->slots[0].offset;
    const BNodeUInt initial_heap_used = node->header.heap_used;

    TEST_ASSERT(bnode_upsert(node, key, val_update) == STATUS_SUCCESS);
    
    // Should reuse the same offset/slot location (offset shouldn't change)
    TEST_ASSERT(node->slots[0].offset == initial_offset);
    // Heap used should decrease by the difference in lengths
    TEST_ASSERT(node->header.heap_used == initial_heap_used - (val_initial.len - val_update.len));

    slice_t val_out;
    TEST_ASSERT(bnode_lookup(node, key, &val_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(val_update, val_out));
}

TEST_CASE(test_leaf_upsert_update_larger_contiguous) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t key = SLICE_LITERAL("key1");
    slice_t val_initial = SLICE_LITERAL("short");
    slice_t val_update = SLICE_LITERAL("longer_value_string");

    TEST_ASSERT(bnode_insert(node, key, val_initial) == STATUS_SUCCESS);
    const BNodeUInt initial_offset = node->slots[0].offset;

    // Upsert with larger value. Since the node is empty otherwise, 
    // it should allocate new space at the end of free space.
    TEST_ASSERT(bnode_upsert(node, key, val_update) == STATUS_SUCCESS);

    // Should have moved to new location (lower offset value because heap grows down)
    TEST_ASSERT(node->slots[0].offset < initial_offset);
    TEST_ASSERT(node->slots[0].offset == node->header.free_space_end);

    slice_t val_out;
    TEST_ASSERT(bnode_lookup(node, key, &val_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(val_update, val_out));
}

TEST_CASE(test_leaf_upsert_update_larger_needs_compaction) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_LEAF);

    TEST_ASSERT(bnode_insert(node, SLICE_LITERAL("k1"), SLICE_LITERAL("v1")) == STATUS_SUCCESS);
    
    // DATA_BYTES is ~4000. Let's take 3000 bytes to push free_space_end down.
    char big_buf[3000];
    memset(big_buf, 'x', sizeof(big_buf));
    slice_t k2 = SLICE_LITERAL("k2");
    slice_t v2 = SLICE(big_buf, sizeof(big_buf));
    TEST_ASSERT(bnode_insert(node, k2, v2) == STATUS_SUCCESS);

    // Remove Key2. This orphans ~3000 bytes.
    bnode_remove(node, k2);

    // Upsert Key1 with something larger than contiguous space but smaller than total free.
    char medium_buf[2000];
    memset(medium_buf, 'y', sizeof(medium_buf));
    slice_t v1_new = SLICE(medium_buf, sizeof(medium_buf));

    // This should trigger compaction path inside upsert
    TEST_ASSERT(bnode_upsert(node, SLICE_LITERAL("k1"), v1_new) == STATUS_SUCCESS);

    slice_t val_out;
    TEST_ASSERT(bnode_lookup(node, SLICE_LITERAL("k1"), &val_out) == STATUS_SUCCESS);
    TEST_ASSERT(val_out.len == 2000);
    TEST_ASSERT(memcmp(val_out.data, medium_buf, 2000) == 0);
}

TEST_CASE(test_leaf_upsert_update_no_space) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_LEAF);

    // Fill node almost completely
    char medium_buf[2000];
    memset(medium_buf, 'y', sizeof(medium_buf));
    slice_t k1 = SLICE_LITERAL("k1");
    slice_t v_med = SLICE(medium_buf, sizeof(medium_buf));
    TEST_ASSERT(bnode_insert(node, k1, v_med) == STATUS_SUCCESS);
    TEST_ASSERT(bnode_insert(node, SLICE_LITERAL("k2"), v_med) == STATUS_SUCCESS);

    // Now try to update k1 to the big value.
    char big_buf[3000];
    memset(big_buf, 'a', sizeof(big_buf));
    slice_t v_big = SLICE(big_buf, sizeof(big_buf));
    TEST_ASSERT(bnode_upsert(node, k1, v_big) == STATUS_NO_SPACE);

    // Ensure old value is still there
    slice_t val_out;
    TEST_ASSERT(bnode_lookup(node, k1, &val_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(v_med, val_out));
}

TEST_CASE(test_leaf_upsert_stress_sequential_growth) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_LEAF);

    slice_t key = SLICE_LITERAL("growing_key");
    char val_buf[PAGE_SIZE];
    memset(val_buf, 'A', sizeof(val_buf));

    // Initial insert
    slice_t val = SLICE(val_buf, 10);
    TEST_ASSERT(bnode_insert(node, key, val) == STATUS_SUCCESS);

    // Grow value until space runs out
    // We step by a prime number to avoid aligning too perfectly
    for (size_t len = 20; len < PAGE_SIZE; len += 13) {
        val.len = len;
        Status s = bnode_upsert(node, key, val);
        if (s == STATUS_NO_SPACE) {
            break;
        }
        TEST_ASSERT(s == STATUS_SUCCESS);
        
        slice_t out;
        TEST_ASSERT(bnode_lookup(node, key, &out) == STATUS_SUCCESS);
        TEST_ASSERT(out.len == len);
        TEST_ASSERT(memcmp(out.data, val_buf, len) == 0);
    }
}

TEST_CASE(test_leaf_upsert_stress_compaction) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_LEAF);

    int num_keys = 50;
    char key_bufs[50][16];
    char val_bufs[50][16];
    
    // Fill node with keys
    for (int i = 0; i < num_keys; i++) {
        sprintf(key_bufs[i], "k%04d", i);
        sprintf(val_bufs[i], "v%04d", i);
        TEST_ASSERT(bnode_insert(node, SLICE(key_bufs[i], 5), SLICE(val_bufs[i], 5)) == STATUS_SUCCESS);
    }

    // Create holes by removing every second key
    for (int i = 0; i < num_keys; i += 2) {
        bnode_remove(node, SLICE(key_bufs[i], 5));
    }

    // Upsert remaining keys with larger values to force compaction. The
    // orphaned space from removals is fragmented.
    char large_val[100];
    memset(large_val, 'X', sizeof(large_val));
    
    for (int i = 1; i < num_keys; i += 2) {
        slice_t k = SLICE(key_bufs[i], 5);
        slice_t v = SLICE(large_val, sizeof(large_val));
        
        Status s = bnode_upsert(node, k, v);
        if (s == STATUS_NO_SPACE) break; 
        
        TEST_ASSERT(s == STATUS_SUCCESS);
        
        // Verify
        slice_t out;
        TEST_ASSERT(bnode_lookup(node, k, &out) == STATUS_SUCCESS);
        TEST_ASSERT(slices_equal(out, v));
    }
}

TEST_CASE(test_leaf_upsert_stress_random) {
    BNodeBuffer node_wrapper;
    BNode *node = &node_wrapper.node;
    bnode_init(node, NODE_TYPE_LEAF);

    const int NUM_OPS = 10000;
    const int NUM_KEYS = 30; 
    char key_bufs[30][10];
    for(int i=0; i<NUM_KEYS; i++) sprintf(key_bufs[i], "key%d", i);

    uint8_t val_storage[30][128]; 
    size_t val_lens[30] = {0};

    // Fixed seed for reproducibility
    srand(456);

    for (int op = 0; op < NUM_OPS; op++) {
        int k_idx = rand() % NUM_KEYS;
        slice_t k = SLICE(key_bufs[k_idx], strlen(key_bufs[k_idx]));
        
        size_t v_len = 1 + (rand() % 120);
        uint8_t v_buf[128];
        for(size_t b=0; b<v_len; b++) v_buf[b] = (uint8_t)rand();
        slice_t v = SLICE(v_buf, v_len);

        Status s = bnode_upsert(node, k, v);
        
        if (s == STATUS_NO_SPACE) {
            // Reset if full
            bnode_init(node, NODE_TYPE_LEAF);
            memset(val_lens, 0, sizeof(val_lens));
            continue;
        }
        TEST_ASSERT(s == STATUS_SUCCESS);

        memcpy(val_storage[k_idx], v_buf, v_len);
        val_lens[k_idx] = v_len;

        // Periodic Validation
        if (op % 100 == 0) {
            for (int i=0; i<NUM_KEYS; i++) {
                if (val_lens[i] > 0) {
                    slice_t lookup_k = SLICE(key_bufs[i], strlen(key_bufs[i]));
                    slice_t out;
                    Status ls = bnode_lookup(node, lookup_k, &out);
                    TEST_ASSERT(ls == STATUS_SUCCESS);
                    TEST_ASSERT(out.len == val_lens[i]);
                    TEST_ASSERT(memcmp(out.data, val_storage[i], out.len) == 0);
                }
            }
        }
    }
}

int main(void) {
    TEST_RUN(test_bnode_init);
    TEST_RUN(test_fence_set_get);
    TEST_RUN(test_leaf_insert_single);
    TEST_RUN(test_leaf_insert_empty_value);
    TEST_RUN(test_leaf_lookup_single);
    TEST_RUN(test_leaf_insert_multiple);
    TEST_RUN(test_leaf_insert_duplicate);
    TEST_RUN(test_leaf_insert_with_fences);
    TEST_RUN(test_leaf_insert_out_of_space);
    TEST_RUN(test_leaf_remove_single);
    TEST_RUN(test_leaf_remove_multiple);
    TEST_RUN(test_leaf_remove_full_to_empty);
    TEST_RUN(test_leaf_copy_range_empty_src);
    TEST_RUN(test_leaf_copy_range_basic);
    TEST_RUN(test_leaf_copy_range_with_destination_offset);
    TEST_RUN(test_leaf_copy_range_zero_count);
    TEST_RUN(test_leaf_copy_range_inner);
    TEST_RUN(test_leaf_split_basic);
    TEST_RUN(test_leaf_split_minimum);
    TEST_RUN(test_leaf_split_maximum);
    TEST_RUN(test_leaf_compact_basic);
    TEST_RUN(test_leaf_compact_full_node);
    TEST_RUN(test_internal_insert_single);
    TEST_RUN(test_internal_lookup_single);
    TEST_RUN(test_internal_insert_multiple);
    TEST_RUN(test_internal_lookup_inbetween);
    TEST_RUN(test_internal_lookup_upper);
    TEST_RUN(test_internal_insert_duplicate);
    TEST_RUN(test_internal_insert_with_fences);
    TEST_RUN(test_internal_insert_out_of_space);
    TEST_RUN(test_internal_remove_single);
    TEST_RUN(test_internal_remove_multiple);
    TEST_RUN(test_internal_remove_with_fences);
    TEST_RUN(test_internal_remove_full_to_empty);
    TEST_RUN(test_internal_copy_range_empty_src);
    TEST_RUN(test_internal_copy_range_basic);
    TEST_RUN(test_internal_copy_range_with_destination_offset);
    TEST_RUN(test_internal_copy_range_zero_count);
    TEST_RUN(test_internal_copy_range_inner);
    TEST_RUN(test_internal_split_basic);
    TEST_RUN(test_internal_split_minimum);
    TEST_RUN(test_internal_split_maximum);
    TEST_RUN(test_internal_compact_basic);
    TEST_RUN(test_internal_compact_full_node);
    TEST_RUN(test_leaf_upsert_insert_new);
    TEST_RUN(test_leaf_upsert_update_fits_in_slot);
    TEST_RUN(test_leaf_upsert_update_larger_contiguous);
    TEST_RUN(test_leaf_upsert_update_larger_needs_compaction);
    TEST_RUN(test_leaf_upsert_update_no_space);
    TEST_RUN(test_leaf_upsert_stress_sequential_growth);
    TEST_RUN(test_leaf_upsert_stress_compaction);
    TEST_RUN(test_leaf_upsert_stress_random);
    
    TEST_SUMMARY();
}
