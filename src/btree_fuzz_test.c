#include "btree.h"
#include "buffer_manager.h"
#include "common.h"
#include "test_common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <inttypes.h>

static void cleanup_test_files(void) {
    unlink("fuzz_btree.db");
}

static BufferManager* create_fuzz_bm(size_t num_frames) {
    static DeviceConfig devices[] = {
        { .device_type = DEVICE_KIND_RAM, .device_id = 0, .path = "fuzz_btree.db" }
    };
    cleanup_test_files();
    return bm_create(num_frames, devices, 1);
}

// Generates a random byte buffer [min_len, max_len]
static void make_random_blob(uint8_t** buf_out, size_t* len_out, size_t min_len, size_t max_len) {
    size_t len = min_len + (rand() % (max_len - min_len + 1));
    *buf_out = malloc(len);
    *len_out = len;
    for (size_t i = 0; i < len; i++) {
        (*buf_out)[i] = (uint8_t)(rand() % 256);
    }
}

// Test 1: Fixed Integers (High Volume)

static void make_key_int(uint64_t id, uint8_t* buf) {
    uint64_t id_be = __builtin_bswap64(id);
    memcpy(buf, &id_be, sizeof(uint64_t));
}

static void verify_range_int(BTree* tree, uint64_t* ground_truth, int key_space_size, 
                             int start_id, int end_id) {
    uint8_t start_buf[sizeof(uint64_t)];
    uint8_t end_buf[sizeof(uint64_t)];
    make_key_int(start_id, start_buf);
    make_key_int(end_id, end_buf);

    BTreeIterator* iter = btree_iterator_create(tree, 
        SLICE(start_buf, sizeof(uint64_t)), 
        SLICE(end_buf, sizeof(uint64_t)));
    TEST_ASSERT(iter != NULL);

    int count = 0;
    for (int i = start_id; i < end_id; i++) {
        if (ground_truth[i] != 0) {
            if (!btree_iterator_is_valid(iter)) {
                fprintf(stderr, "[Error] Iterator ended prematurely at id %d\n", i);
                abort();
            }
            slice_t key, val;
            btree_iterator_get(iter, &key, &val);
            
            uint64_t id_be;
            memcpy(&id_be, key.data, sizeof(uint64_t));
            if ((int)__builtin_bswap64(id_be) != i) abort();
            
            uint64_t v;
            memcpy(&v, val.data, sizeof(uint64_t));
            if (v != ground_truth[i]) abort();

            btree_iterator_next(iter);
            count++;
        }
    }
    
    // Ensure iterator is exhausted
    if (btree_iterator_is_valid(iter)) {
        fprintf(stderr, "[Error] Iterator yielded extra items.\n");
        abort();
    }
    btree_iterator_destroy(iter);
}

TEST_CASE(test_btree_fuzz_fixed_int) {
    const int NUM_OPS = 1024 * 1024 * 4;
    const int KEY_SPACE = NUM_OPS / 16;
    const int VERIFY_INTERVAL = NUM_OPS / 100;

    uint64_t* ground_truth = calloc(KEY_SPACE, sizeof(uint64_t));
    TEST_ASSERT(ground_truth != NULL);

    BufferManager* bm = create_fuzz_bm(1000);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});
    srand(123456);

    uint8_t key_buf[8];

    for (int i = 0; i < NUM_OPS; i++) {
        if (i % VERIFY_INTERVAL == 0 && i > 0) {
             printf("\r[ %3d%% ] Op %d/%d (H:%d, S:%lu)", 
                   (int)((100.0 * i) / NUM_OPS), i, NUM_OPS, tree->height, tree->num_splits);
             fflush(stdout);
             verify_range_int(tree, ground_truth, KEY_SPACE, 0, KEY_SPACE);
        }

        int r = rand() % 100;
        // 70% Upsert, 20% Delete, 10% Range
        if (r < 70) {
            int id = rand() % KEY_SPACE;
            uint64_t val = (uint64_t)rand() | 1; 
            make_key_int(id, key_buf);
            
            Status s = btree_upsert(tree, SLICE(key_buf, 8), SLICE(&val, 8), (PlacementHint){DEVICE_KIND_RAM});
            if (s != STATUS_SUCCESS) abort();
            ground_truth[id] = val;
        } else if (r < 90) {
            int id = rand() % KEY_SPACE;
            make_key_int(id, key_buf);
            Status s = btree_delete(tree, SLICE(key_buf, 8));
            if (ground_truth[id] != 0 && s != STATUS_SUCCESS) abort();
            if (ground_truth[id] == 0 && s != STATUS_MISSING) abort();
            ground_truth[id] = 0;
        } else {
            int start = rand() % KEY_SPACE;
            int len = (rand() % 1000) + 1;
            int end = start + len;
            if (end > KEY_SPACE) end = KEY_SPACE;
            verify_range_int(tree, ground_truth, KEY_SPACE, start, end);
        }
    }

    verify_range_int(tree, ground_truth, KEY_SPACE, 0, KEY_SPACE);

    btree_destroy(tree);
    bm_destroy(bm);
    free(ground_truth);
    cleanup_test_files();

    printf("\x1b[2K"); // clear line
}

// Test 2: Random Blobs (Structural Stress)

typedef struct {
    slice_t key;
    slice_t val;
    bool exists;
    // Ownership
    uint8_t* key_buf;
    uint8_t* val_buf;
} ShadowEntry;

static int cmp_shadow(const void* a, const void* b) {
    const ShadowEntry* sa = (const ShadowEntry*)a;
    const ShadowEntry* sb = (const ShadowEntry*)b;
    return slice_compare(sa->key, sb->key);
}

static void verify_range_blob(BTree* tree, ShadowEntry* shadow, int num_entries,
                              int start_idx, int end_idx) {
    slice_t start = shadow[start_idx].key;
    slice_t end = (end_idx < num_entries) ? shadow[end_idx].key : (slice_t){0};

    BTreeIterator* iter = btree_iterator_create(tree, start, end);
    TEST_ASSERT(iter != NULL);

    for (int i = start_idx; i < end_idx; i++) {
        if (shadow[i].exists) {
            if (!btree_iterator_is_valid(iter)) {
                fprintf(stderr, "[Error] Forward Blob Iterator ended prematurely at idx %d\n", i);
                fflush(stderr);
                abort();
            }
            slice_t k, v;
            btree_iterator_get(iter, &k, &v);
            if (!slices_equal(k, shadow[i].key)) {
                fprintf(stderr, "[Error] Forward Blob Key Mismatch at idx %d\n", i);
                abort();
            }
            if (!slices_equal(v, shadow[i].val)) {
                fprintf(stderr, "[Error] Forward Blob Val Mismatch at idx %d\n", i);
                abort();
            }
            btree_iterator_next(iter);
        }
    }

    if (btree_iterator_is_valid(iter)) {
        fprintf(stderr, "[Error] Blob Iterator yielded extra items\n");
        abort();
    }
    btree_iterator_destroy(iter);
}

TEST_CASE(test_btree_fuzz_random_blob) {
    const int NUM_OPS = 1024 * 1024;
    const int VERIFY_INTERVAL = NUM_OPS / 100;
    const int NUM_KEYS = NUM_OPS / 4;
    const int KEY_MIN_LENGTH = 16;
    const int KEY_MAX_LENGTH = 128;
    const int VALUE_MIN_LENGTH = 32;
    const int VALUE_MAX_LENGTH = 1024;

    // Generate Unique Keys
    ShadowEntry* shadow = calloc(NUM_KEYS, sizeof(ShadowEntry));
    for (int i = 0; i < NUM_KEYS; i++) {
        size_t len;
        uint8_t* buf;
        make_random_blob(&buf, &len, KEY_MIN_LENGTH, KEY_MAX_LENGTH);
        shadow[i].key_buf = buf;
        shadow[i].key = SLICE(buf, len);
        shadow[i].exists = false;
    }

    // Sort Shadow DB by key to enable range scans
    qsort(shadow, NUM_KEYS, sizeof(ShadowEntry), cmp_shadow);

    BufferManager* bm = create_fuzz_bm(1000);
    BTree* tree = btree_create(bm, (PlacementHint){DEVICE_KIND_RAM});
    srand(999);

    for (int i = 0; i < NUM_OPS; i++) {
        if (i % VERIFY_INTERVAL == 0 && i > 0) {
             printf("\r[ %3d%% ] Op %d/%d (H:%d, S:%lu)", 
                   (int)((100.0 * i) / NUM_OPS), i, NUM_OPS, tree->height, tree->num_splits);
             fflush(stdout);
             verify_range_blob(tree, shadow, NUM_KEYS, 0, NUM_KEYS);
        }

        int r = rand() % 100;
        int idx = rand() % NUM_KEYS;

        // 70% Upsert
        if (r < 70) {
            size_t vlen;
            uint8_t* vbuf;
            make_random_blob(&vbuf, &vlen, VALUE_MIN_LENGTH, VALUE_MAX_LENGTH);

            // Update Shadow
            if (shadow[idx].val_buf) free(shadow[idx].val_buf);
            shadow[idx].val_buf = vbuf;
            shadow[idx].val = SLICE(vbuf, vlen);
            shadow[idx].exists = true;

            // Apply to Tree
            Status s = btree_upsert(tree, shadow[idx].key, shadow[idx].val, (PlacementHint){DEVICE_KIND_RAM});
            if (s != STATUS_SUCCESS) {
                fprintf(stderr, "Upsert failed at %d\n", i);
                abort();
            }
        } 
        // 20% Delete
        else if (r < 90) {
            Status s = btree_delete(tree, shadow[idx].key);
            if (shadow[idx].exists && s != STATUS_SUCCESS) abort();
            if (!shadow[idx].exists && s != STATUS_MISSING) abort();
            shadow[idx].exists = false;
        } 
        // 10% Range
        else {
            int start = rand() % NUM_KEYS;
            int len = (rand() % 500) + 1;
            int end = start + len;
            if (end > NUM_KEYS) end = NUM_KEYS;
            verify_range_blob(tree, shadow, NUM_KEYS, start, end);
        }
    }

    verify_range_blob(tree, shadow, NUM_KEYS, 0, NUM_KEYS);

    // Cleanup
    for (int i = 0; i < NUM_KEYS; i++) {
        free(shadow[i].key_buf);
        if (shadow[i].val_buf) free(shadow[i].val_buf);
    }
    free(shadow);
    btree_destroy(tree);
    bm_destroy(bm);
    cleanup_test_files();

    printf("\x1b[2K"); // clear line
}

int main(void) {
    TEST_RUN(test_btree_fuzz_fixed_int);
    TEST_RUN(test_btree_fuzz_random_blob);
    TEST_SUMMARY();
}
