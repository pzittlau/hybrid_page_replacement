#include "buffer_manager.h"
#include "common.h"
#include "test_common.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// Helper to clean up test files
static void cleanup_test_files(void) {
    unlink("test_ram.db");
    unlink("test_ssd.db");
}

TEST_CASE(test_bm_create_destroy) {
    cleanup_test_files();
    
    DeviceConfig devices[] = {
        { .device_type = DEVICE_KIND_RAM, .device_id = 0, .path = "test_ram.db" }
    };
    
    const size_t num_frames = 10;
    BufferManager* bm = bm_create(num_frames, devices, 1);
    TEST_ASSERT(bm != NULL);
    bm_destroy(bm);
    
    cleanup_test_files();
}

TEST_CASE(test_bm_capacity_is_power_of_two) {
    // No devices needed for this check
    BufferManager* bm1 = bm_create(10, NULL, 0);
    TEST_ASSERT(bm1 != NULL);
    TEST_ASSERT(bm1->page_map_capacity == 32);
    TEST_ASSERT((bm1->page_map_capacity > 0) && ((bm1->page_map_capacity & (bm1->page_map_capacity - 1)) == 0));
    bm_destroy(bm1);

    BufferManager* bm2 = bm_create(16, NULL, 0);
    TEST_ASSERT(bm2 != NULL);
    TEST_ASSERT(bm2->page_map_capacity == 32);
    bm_destroy(bm2);
    
    BufferManager* bm3 = bm_create(33, NULL, 0);
    TEST_ASSERT(bm3 != NULL);
    TEST_ASSERT(bm3->page_map_capacity == 128);
    bm_destroy(bm3);
}

TEST_CASE(test_bm_free_list_initialization) {
    const size_t num_frames = 20;
    BufferManager* bm = bm_create(num_frames, NULL, 0);
    TEST_ASSERT(bm != NULL);
    TEST_ASSERT(bm->num_free_frames == num_frames);
    TEST_ASSERT(bm->first_free_frame == 0);

    size_t current_idx = bm->first_free_frame;
    size_t count = 0;
    while (current_idx != (size_t)-1 && count <= num_frames) {
        TEST_ASSERT(current_idx < num_frames);
        count++;
        uint8_t* page_ptr = bm->page_pool + (current_idx * PAGE_SIZE);
        current_idx = *(size_t*)page_ptr;
    }

    TEST_ASSERT(count == num_frames);
    TEST_ASSERT(current_idx == (size_t)-1);

    bm_destroy(bm);
}

TEST_CASE(test_bm_alloc_one_page) {
    cleanup_test_files();
    DeviceConfig devices[] = {
        { .device_type = DEVICE_KIND_RAM, .device_id = 0, .path = "test_ram.db" }
    };

    const size_t num_frames = 10;
    BufferManager* bm = bm_create(num_frames, devices, 1);
    TEST_ASSERT(bm != NULL);

    page_id_t page_id;
    void* page_ptr = bm_alloc_and_fix_page(bm, DEVICE_KIND_RAM, 0, &page_id);
    TEST_ASSERT(page_ptr != NULL);
    TEST_ASSERT(page_id != INVALID_PAGE_ID);
    TEST_ASSERT(bm->num_free_frames == num_frames - 1);

    void* fixed_ptr = bm_fix_page(bm, page_id);
    TEST_ASSERT(fixed_ptr == page_ptr);
    
    // Unfix both
    bm_unfix_page(bm, page_ptr);
    bm_unfix_page(bm, fixed_ptr);

    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_bm_fix_unfix) {
    cleanup_test_files();
    DeviceConfig devices[] = {
        { .device_type = DEVICE_KIND_RAM, .device_id = 0, .path = "test_ram.db" }
    };
    const size_t num_frames = 10;
    BufferManager* bm = bm_create(num_frames, devices, 1);
    
    page_id_t page_id;
    void* page_ptr = bm_alloc_and_fix_page(bm, DEVICE_KIND_RAM, 0, &page_id);
    TEST_ASSERT(page_ptr != NULL);
    
    bm_fix_page(bm, page_id); // pin_count = 2
    bm_unfix_page(bm, page_ptr); // pin_count = 1
    bm_unfix_page(bm, page_ptr); // pin_count = 0
    
    void* fixed_ptr = bm_fix_page(bm, page_id);
    TEST_ASSERT(fixed_ptr == page_ptr); // Should still be in memory
    bm_unfix_page(bm, fixed_ptr);

    bm_destroy(bm);
    cleanup_test_files();
}

TEST_CASE(test_bm_persistence) {
    cleanup_test_files();
    DeviceConfig devices[] = {
        { .device_type = DEVICE_KIND_RAM, .device_id = 0, .path = "test_ram.db" }
    };
    
    page_id_t saved_page_id;
    const char* test_data = "Persistence Test Data";

    // Create BM, alloc page, write data, destroy BM
    {
        BufferManager* bm = bm_create(10, devices, 1);
        void* page = bm_alloc_and_fix_page(bm, DEVICE_KIND_RAM, 0, &saved_page_id);
        strcpy((char*)page, test_data);
        bm_mark_dirty(bm, page);
        bm_unfix_page(bm, page);
        bm_destroy(bm); // Should flush dirty page to disk
    }

    // Re-open BM, fix page, verify data
    {
        BufferManager* bm = bm_create(10, devices, 1);
        void* page = bm_fix_page(bm, saved_page_id);
        TEST_ASSERT(page != NULL);
        TEST_ASSERT(strcmp((char*)page, test_data) == 0);
        bm_unfix_page(bm, page);
        bm_destroy(bm);
    }

    cleanup_test_files();
}

TEST_CASE(test_bm_eviction) {
    cleanup_test_files();
    DeviceConfig devices[] = {
        { .device_type = DEVICE_KIND_RAM, .device_id = 0, .path = "test_ram.db" }
    };
    
    const size_t num_frames = 3; // Small buffer to force eviction quickly
    BufferManager* bm = bm_create(num_frames, devices, 1);

    page_id_t p1, p2, p3, p4;
    void *ptr1, *ptr2, *ptr3;

    // Fill buffer (3 frames)
    ptr1 = bm_alloc_and_fix_page(bm, DEVICE_KIND_RAM, 0, &p1);
    strcpy((char*)ptr1, "Page 1");
    bm_mark_dirty(bm, ptr1);
    bm_unfix_page(bm, ptr1); // usage_count = 1

    ptr2 = bm_alloc_and_fix_page(bm, DEVICE_KIND_RAM, 0, &p2);
    strcpy((char*)ptr2, "Page 2");
    bm_mark_dirty(bm, ptr2);
    bm_unfix_page(bm, ptr2); // usage_count = 1

    ptr3 = bm_alloc_and_fix_page(bm, DEVICE_KIND_RAM, 0, &p3);
    strcpy((char*)ptr3, "Page 3");
    bm_mark_dirty(bm, ptr3);
    bm_unfix_page(bm, ptr3); // usage_count = 1

    void* ptr4 = bm_alloc_and_fix_page(bm, DEVICE_KIND_RAM, 0, &p4);
    strcpy((char*)ptr4, "Page 4");
    bm_unfix_page(bm, ptr4);

    void* ptr1_reloaded = bm_fix_page(bm, p1);
    TEST_ASSERT(strcmp((char*)ptr1_reloaded, "Page 1") == 0);
    bm_unfix_page(bm, ptr1_reloaded);

    bm_destroy(bm);
    cleanup_test_files();
}

int main(void) {
    TEST_RUN(test_bm_create_destroy);
    TEST_RUN(test_bm_capacity_is_power_of_two);
    TEST_RUN(test_bm_free_list_initialization);
    TEST_RUN(test_bm_alloc_one_page);
    TEST_RUN(test_bm_fix_unfix);
    TEST_RUN(test_bm_persistence);
    TEST_RUN(test_bm_eviction);
    
    TEST_SUMMARY();
}
