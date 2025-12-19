#ifndef TEST_COMMON_H
#define TEST_COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "slice.h"

// --- Simple Test Framework ---

static int tests_run = 0;
static int tests_failed = 0;

// ANSI color codes for console output
#define KNRM  "\x1B[0m"
#define KRED  "\x1B[31m"
#define KGRN  "\x1B[32m"

// Macro to define a test function
#define TEST_CASE(name) static void name(void)

// Macro to run a test case and print its status. We track failures_before to
// detect if the TEST_ASSERT inside the function triggered
#define TEST_RUN(test) \
    do { \
        printf("[ RUN      ] %s", #test); \
        tests_run++; \
        int failures_before = tests_failed; \
        test(); \
        if (tests_failed == failures_before) { \
            printf("\r[     OK   ] %s\n", #test); \
        } \
    } while (0)

// Assertion macro that prints file and line on failure
// Note: This macro performs an early return from the test function to prevent
// "cascading".
#define TEST_ASSERT(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "\r%s[  FAILED  ] %s at %s:%d. Condition: %s%s\n", \
                    KRED, __func__, __FILE__, __LINE__, #condition, KNRM); \
            tests_failed++; \
            return; \
        } \
    } while (0)

// Assertion macro with a custom message
#define TEST_ASSERT_MSG(condition, message) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "\r%s[  FAILED  ] %s at %s:%d -- %s%s\n", \
                    KRED, __func__, __FILE__, __LINE__, message, KNRM); \
            tests_failed++; \
            return; \
        } \
    } while (0)

// Macro to print the final test summary
#define TEST_SUMMARY() \
    do { \
        printf("----------------------------------------\n"); \
        if (tests_failed == 0) { \
            printf("%s[  PASSED  ] %d tests.%s\n", KGRN, tests_run, KNRM); \
        } else { \
            printf("%s[  FAILED  ] %d/%d tests failed.%s\n", KRED, tests_failed, tests_run, KNRM); \
        } \
        return (tests_failed > 0); \
    } while (0)

#endif // TEST_COMMON_H
