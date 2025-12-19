#include "btree.h"
#include "buffer_manager.h"
#include "common.h"
#include "test_common.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// Helper to clean up test files
static void cleanup_test_files(void) {
    unlink("test_btree.db");
}

// Helper to create a standard test BM backed by a file
static BufferManager* create_test_bm(size_t num_frames) {
    static DeviceConfig devices[] = {
        { .device_type = DEVICE_KIND_RAM, .device_id = 0, .path = "test_btree.db" }
    };
    // Re-create file fresh
    cleanup_test_files();
    return bm_create(num_frames, devices, 1);
}

// Helper to generate formatted keys and values
static void make_kv(int i, char* key_buf, char* val_buf) {
    sprintf(key_buf, "key-%06d", i);
    sprintf(val_buf, "val-%06d", i);
}

TEST_CASE(test_btree_init_destroy) {
    BufferManager* bm = create_test_bm(100);
    TEST_ASSERT(bm != NULL);

    PlacementHint hint = { .device_type = DEVICE_KIND_RAM };
    BTree* tree = btree_create(bm, hint);
    TEST_ASSERT(tree != NULL);
    TEST_ASSERT(tree->root_page_id != INVALID_PAGE_ID);
    TEST_ASSERT(tree->height == 1);
    TEST_ASSERT(tree->num_splits == 0);

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_simple_insert_lookup) {
    BufferManager* bm = create_test_bm(100);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    slice_t key = SLICE_LITERAL("hello");
    slice_t value = SLICE_LITERAL("world");

    TEST_ASSERT(btree_insert(tree, key, value, (PlacementHint){DEVICE_KIND_RAM}) == STATUS_SUCCESS);

    slice_t val_out;
    TEST_ASSERT(btree_lookup(tree, key, &val_out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(val_out, value));

    TEST_ASSERT(btree_lookup(tree, SLICE_LITERAL("foo"), &val_out) == STATUS_MISSING);

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_sequential_insert) {
    BufferManager* bm = create_test_bm(100);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    const int num_items = 500;
    char key_buf[32];
    char val_buf[32];

    // Insert 0..499
    for (int i = 0; i < num_items; i++) {
        make_kv(i, key_buf, val_buf);
        Status s = btree_insert(tree, SLICE(key_buf, strlen(key_buf)), 
                                SLICE(val_buf, strlen(val_buf)), 
                                (PlacementHint){DEVICE_KIND_RAM});
        TEST_ASSERT_MSG(s == STATUS_SUCCESS, "Insert failed in sequential test");
    }

    // Verify 0..499
    for (int i = 0; i < num_items; i++) {
        make_kv(i, key_buf, val_buf);
        slice_t out;
        Status s = btree_lookup(tree, SLICE(key_buf, strlen(key_buf)), &out);
        TEST_ASSERT_MSG(s == STATUS_SUCCESS, "Lookup failed in sequential test");
        TEST_ASSERT(slices_equal(out, SLICE(val_buf, strlen(val_buf))));
    }

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_reverse_insert) {
    BufferManager* bm = create_test_bm(100);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    const int num_items = 500;
    char key_buf[32];
    char val_buf[32];

    // Insert 499..0
    for (int i = num_items - 1; i >= 0; i--) {
        make_kv(i, key_buf, val_buf);
        Status s = btree_insert(tree, SLICE(key_buf, strlen(key_buf)), 
                                SLICE(val_buf, strlen(val_buf)), 
                                (PlacementHint){DEVICE_KIND_RAM});
        TEST_ASSERT_MSG(s == STATUS_SUCCESS, "Insert failed in reverse test");
    }

    // Verify 0..499
    for (int i = 0; i < num_items; i++) {
        make_kv(i, key_buf, val_buf);
        slice_t out;
        Status s = btree_lookup(tree, SLICE(key_buf, strlen(key_buf)), &out);
        TEST_ASSERT_MSG(s == STATUS_SUCCESS, "Lookup failed in reverse test");
        TEST_ASSERT(slices_equal(out, SLICE(val_buf, strlen(val_buf))));
    }

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_split_stress_height_growth) {
    BufferManager* bm = create_test_bm(1000);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    const int num_items = 20000; 
    char key_buf[32];
    char val_buf[32];

    // Insert
    for (int i = 0; i < num_items; i++) {
        make_kv(i, key_buf, val_buf);
        Status s = btree_insert(tree, SLICE(key_buf, strlen(key_buf)), 
                                SLICE(val_buf, strlen(val_buf)), 
                                (PlacementHint){DEVICE_KIND_RAM});
        TEST_ASSERT_MSG(s == STATUS_SUCCESS, "Insert failed in large stress test");
    }

    // Verify structural properties
    TEST_ASSERT_MSG(tree->height == 3, "Tree height should have grown");
    TEST_ASSERT_MSG(tree->num_splits > 0, "Splits should have occurred");

    // Verify
    for (int i = 0; i < num_items; i++) {
        make_kv(i, key_buf, val_buf);
        slice_t out;
        Status s = btree_lookup(tree, SLICE(key_buf, strlen(key_buf)), &out);
        if (s != STATUS_SUCCESS) {
            printf("Failed index: %d\n", i);
        }
        TEST_ASSERT_MSG(s == STATUS_SUCCESS, "Lookup failed in large stress test");
        TEST_ASSERT(slices_equal(out, SLICE(val_buf, strlen(val_buf))));
    }

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_random_inserts) {
    BufferManager* bm = create_test_bm(10000);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    const int num_items = 128*1024;
    // Use a fixed seed for reproducibility
    srand(42);
    
    // Keep track of inserted keys to verify them later
    // We'll just store the integers to save space
    int* inserted_keys = malloc(num_items * sizeof(int));
    
    char key_buf[32];
    char val_buf[32];

    for (int i = 0; i < num_items; i++) {
        int k = rand() % 100000000;
        inserted_keys[i] = k;
        
        make_kv(k, key_buf, val_buf);
        
        Status s = btree_insert(tree, SLICE(key_buf, strlen(key_buf)), 
                                SLICE(val_buf, strlen(val_buf)), 
                                (PlacementHint){DEVICE_KIND_RAM});
        
        // STATUS_EXISTS is acceptable for random keys
        if (s != STATUS_SUCCESS && s != STATUS_EXISTS) {
            TEST_ASSERT_MSG(false, "Insert failed (not STATUS_EXISTS)");
        }
    }

    // Verify all
    for (int i = 0; i < num_items; i++) {
        int k = inserted_keys[i];
        make_kv(k, key_buf, val_buf);
        
        slice_t out;
        Status s = btree_lookup(tree, SLICE(key_buf, strlen(key_buf)), &out);
        TEST_ASSERT_MSG(s == STATUS_SUCCESS, "Lookup failed for random key");
        TEST_ASSERT(slices_equal(out, SLICE(val_buf, strlen(val_buf))));
    }

    free(inserted_keys);
    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_duplicate_insert) {
    BufferManager* bm = create_test_bm(100);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    slice_t key = SLICE_LITERAL("dup");
    slice_t v1 = SLICE_LITERAL("1");
    slice_t v2 = SLICE_LITERAL("2");

    TEST_ASSERT(btree_insert(tree, key, v1, (PlacementHint){DEVICE_KIND_RAM}) == STATUS_SUCCESS);
    TEST_ASSERT(btree_insert(tree, key, v2, (PlacementHint){DEVICE_KIND_RAM}) == STATUS_EXISTS);

    slice_t out;
    TEST_ASSERT(btree_lookup(tree, key, &out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(out, v1));

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_delete_basic) {
    BufferManager* bm = create_test_bm(100);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    slice_t key = SLICE_LITERAL("key");
    slice_t value = SLICE_LITERAL("value");

    // Insert and Delete
    TEST_ASSERT(btree_insert(tree, key, value, (PlacementHint){DEVICE_KIND_RAM}) == STATUS_SUCCESS);
    TEST_ASSERT(btree_delete(tree, key) == STATUS_SUCCESS);

    // Verify it's gone
    slice_t out;
    TEST_ASSERT(btree_lookup(tree, key, &out) == STATUS_MISSING);

    // Delete non-existent
    TEST_ASSERT(btree_delete(tree, key) == STATUS_MISSING);

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_insert_delete_many) {
    BufferManager* bm = create_test_bm(100);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    const int num_items = 1000;
    char key_buf[32];
    char val_buf[32];

    // Insert
    for (int i = 0; i < num_items; i++) {
        make_kv(i, key_buf, val_buf);
        TEST_ASSERT(btree_insert(tree, SLICE(key_buf, strlen(key_buf)), 
                           SLICE(val_buf, strlen(val_buf)), 
                           (PlacementHint){DEVICE_KIND_RAM}) == STATUS_SUCCESS);
    }

    // Delete even numbers
    for (int i = 0; i < num_items; i += 2) {
        make_kv(i, key_buf, val_buf);
        Status s = btree_delete(tree, SLICE(key_buf, strlen(key_buf)));
        TEST_ASSERT_MSG(s == STATUS_SUCCESS, "Delete failed");
    }

    // Verify
    for (int i = 0; i < num_items; i++) {
        make_kv(i, key_buf, val_buf);
        slice_t out;
        Status s = btree_lookup(tree, SLICE(key_buf, strlen(key_buf)), &out);
        
        if (i % 2 == 0) {
            TEST_ASSERT_MSG(s == STATUS_MISSING, "Deleted key still found");
        } else {
            TEST_ASSERT_MSG(s == STATUS_SUCCESS, "Kept key missing");
            TEST_ASSERT(slices_equal(out, SLICE(val_buf, strlen(val_buf))));
        }
    }

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_upsert) {
    BufferManager* bm = create_test_bm(100);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    slice_t key = SLICE_LITERAL("key");
    slice_t val1 = SLICE_LITERAL("value_one");
    slice_t val2 = SLICE_LITERAL("value_two_larger");
    slice_t val3 = SLICE_LITERAL("val3");

    // Upsert (Insert new)
    TEST_ASSERT(btree_upsert(tree, key, val1, (PlacementHint){DEVICE_KIND_RAM}) == STATUS_SUCCESS);
    
    slice_t out;
    TEST_ASSERT(btree_lookup(tree, key, &out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(out, val1));

    // Upsert (Update larger)
    TEST_ASSERT(btree_upsert(tree, key, val2, (PlacementHint){DEVICE_KIND_RAM}) == STATUS_SUCCESS);
    
    TEST_ASSERT(btree_lookup(tree, key, &out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(out, val2));

    // Upsert (Update smaller)
    TEST_ASSERT(btree_upsert(tree, key, val3, (PlacementHint){DEVICE_KIND_RAM}) == STATUS_SUCCESS);
    
    TEST_ASSERT(btree_lookup(tree, key, &out) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(out, val3));

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_iterator_empty) {
    BufferManager* bm = create_test_bm(100);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    BTreeIterator* iter = btree_iterator_create(tree, (slice_t){0}, (slice_t){0});
    TEST_ASSERT(iter != NULL);
    TEST_ASSERT(!btree_iterator_is_valid(iter));

    btree_iterator_destroy(iter);
    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_iterator_single_page) {
    BufferManager* bm = create_test_bm(100);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    slice_t k1 = SLICE_LITERAL("key1");
    slice_t v1 = SLICE_LITERAL("val1");
    slice_t k2 = SLICE_LITERAL("key2");
    slice_t v2 = SLICE_LITERAL("val2");

    btree_insert(tree, k1, v1, (PlacementHint){DEVICE_KIND_RAM});
    btree_insert(tree, k2, v2, (PlacementHint){DEVICE_KIND_RAM});

    BTreeIterator* iter = btree_iterator_create(tree, (slice_t){0}, (slice_t){0});
    TEST_ASSERT(btree_iterator_is_valid(iter));
    
    slice_t k, v;
    TEST_ASSERT(btree_iterator_get(iter, &k, &v) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(k, k1));
    TEST_ASSERT(slices_equal(v, v1));

    TEST_ASSERT(btree_iterator_next(iter) == STATUS_SUCCESS);
    TEST_ASSERT(btree_iterator_is_valid(iter));
    TEST_ASSERT(btree_iterator_get(iter, &k, &v) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(k, k2));
    TEST_ASSERT(slices_equal(v, v2));

    TEST_ASSERT(btree_iterator_next(iter) == STATUS_ITERATOR_COMPLETE);
    TEST_ASSERT(!btree_iterator_is_valid(iter));
    btree_iterator_destroy(iter);

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_iterator_multi_page) {
    BufferManager* bm = create_test_bm(1000);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    const int num_items = 2000;
    char key_buf[32];
    char val_buf[32];

    // Insert
    for (int i = 0; i < num_items; i++) {
        make_kv(i, key_buf, val_buf);
        btree_insert(tree, SLICE(key_buf, strlen(key_buf)), 
                           SLICE(val_buf, strlen(val_buf)), 
                           (PlacementHint){DEVICE_KIND_RAM});
    }

    // Forward Iteration
    BTreeIterator* iter = btree_iterator_create(tree, (slice_t){0}, (slice_t){0});
    int count = 0;
    while (btree_iterator_is_valid(iter)) {
        slice_t k, v;
        TEST_ASSERT(btree_iterator_get(iter, &k, &v) == STATUS_SUCCESS);
        
        make_kv(count, key_buf, val_buf);
        TEST_ASSERT_MSG(slices_equal(k, SLICE(key_buf, strlen(key_buf))), "Iterator Key Mismatch Forward");
        
        count++;
        Status s = btree_iterator_next(iter);
        if (s == STATUS_ITERATOR_COMPLETE) break;
    }
    TEST_ASSERT(count == num_items);
    btree_iterator_destroy(iter);

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_btree_iterator_seek) {
    BufferManager* bm = create_test_bm(100);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});

    slice_t k10 = SLICE_LITERAL("key10");
    slice_t k20 = SLICE_LITERAL("key20");
    slice_t k30 = SLICE_LITERAL("key30");

    btree_insert(tree, k10, SLICE_LITERAL("val"), (PlacementHint){DEVICE_KIND_RAM});
    btree_insert(tree, k20, SLICE_LITERAL("val"), (PlacementHint){DEVICE_KIND_RAM});
    btree_insert(tree, k30, SLICE_LITERAL("val"), (PlacementHint){DEVICE_KIND_RAM});

    BTreeIterator* iter;
    slice_t k, v;

    // Exact match
    iter = btree_iterator_create(tree, k20, (slice_t){0});
    TEST_ASSERT(btree_iterator_is_valid(iter));
    TEST_ASSERT(btree_iterator_get(iter, &k, &v) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(k, k20));
    btree_iterator_destroy(iter);

    // Lower bound match
    iter = btree_iterator_create(tree, SLICE_LITERAL("key15"), (slice_t){0});
    TEST_ASSERT(btree_iterator_is_valid(iter));
    TEST_ASSERT(btree_iterator_get(iter, &k, &v) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(k, k20));
    btree_iterator_destroy(iter);

    // Bounded search
    iter = btree_iterator_create(tree, k20, k30);
    TEST_ASSERT(btree_iterator_is_valid(iter));
    TEST_ASSERT(btree_iterator_get(iter, &k, &v) == STATUS_SUCCESS);
    TEST_ASSERT(slices_equal(k, k20));
    TEST_ASSERT(btree_iterator_next(iter) == STATUS_ITERATOR_COMPLETE); // k30 is exclusive upper bound
    TEST_ASSERT(!btree_iterator_is_valid(iter));
    btree_iterator_destroy(iter);

    // Past end
    iter = btree_iterator_create(tree, SLICE_LITERAL("key40"), (slice_t){0});
    TEST_ASSERT(!btree_iterator_is_valid(iter));
    btree_iterator_destroy(iter);

    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();
}

int main(void) {
    TEST_RUN(test_btree_init_destroy);
    TEST_RUN(test_btree_simple_insert_lookup);
    TEST_RUN(test_btree_duplicate_insert);
    TEST_RUN(test_btree_sequential_insert);
    TEST_RUN(test_btree_reverse_insert);
    TEST_RUN(test_btree_split_stress_height_growth);
    TEST_RUN(test_btree_random_inserts);
    TEST_RUN(test_btree_delete_basic);
    TEST_RUN(test_btree_insert_delete_many);
    TEST_RUN(test_btree_upsert);
    TEST_RUN(test_btree_iterator_empty);
    TEST_RUN(test_btree_iterator_single_page);
    TEST_RUN(test_btree_iterator_multi_page);
    TEST_RUN(test_btree_iterator_seek);

    cleanup_test_files();
    TEST_SUMMARY();
}
