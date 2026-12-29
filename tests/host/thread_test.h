#ifndef QWERTY_TESTS_HOST_THREAD_TEST_H
#define QWERTY_TESTS_HOST_THREAD_TEST_H

#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

/* What the files of thread_test share. The machine is in thread_test.c, and its paging in mmu.c. */

#define WORKERS     5
#define MIB         (1024u * 1024)

/* A machine with so many page frames of RAM, from 1 MiB on. The first of them are in the direct map
 * for real, for the page tables. */
#define RAM_START   0x100000u
#define REAL_FRAMES 256u
#define MUCH_RAM    (3 * 1024 * MIB / 4096 - REAL_FRAMES)
void make_ram(uint32_t frames);

extern unsigned seed;
unsigned rnd(unsigned n);                       /* less than n */

/* Starts so many threads with entry(0), entry(1) ... and waits for their end. */
void run(void (*entry)(void *arg), int count);

/* Blocks of the heap and stacks that are not given back yet. */
extern int allocations, stacks;

/* How the panic that has to come begins. */
extern const char *expected;

#define CHECK(ok, ...)                                          \
    do {                                                        \
        if (!(ok)) {                                            \
            printf("      seed %u, line %d: ", seed, __LINE__); \
            printf(__VA_ARGS__);                                \
            printf("\n");                                       \
            fflush(stdout);                                     \
            _exit(1);                                           \
        }                                                       \
    } while (0)

/* Address spaces and copies from and to programs, in space_test.c. */
void test_mmu(void);
void test_first_flush(void);
void test_spaces(void);
void test_space_loads(void);
void test_space_ranges(void);
void test_space_memory(void);
void test_space_memory_goes(void);
void test_space_reserve(void);
void test_space_low_memory(void);
void test_copies(void);
void test_strings(void);
void test_space_mistakes(void);

/* Programs, in process_test.c. */
void test_programs(void);
void test_programs_left_alone(void);
void test_programs_stopped(void);
void test_program_fails_to_start(void);
void test_console_put_too_often(void);

#endif
