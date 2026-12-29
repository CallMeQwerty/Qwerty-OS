/* Runs on Linux under tests/host/program_test.py, which plays the kernel, and only there: to Linux
 * the numbers of our system calls mean something else, such as chmod.
 *
 * It makes every call, with arguments that the test knows, and looks at the results. */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <qwerty/sys.h>

static uint32_t zeros[2000];
static uint32_t data[3] = { 1, 2, 3 };
static const char text[] = "constant";

static void say(const char *s)
{
    sys_write(SYS_HANDLE_OUT, s, strlen(s));
}

static void check(int ok, const char *what)
{
    if (ok)
        return;
    say("FAIL ");
    say(what);
    say("\n");
    sys_exit(1);
}
#define CHECK(what) check(what, #what)

static void test_start(int argc, char **argv, char **env)
{
    uint32_t flags;
    __asm__ ("pushf; pop %0" : "=r"(flags));
    CHECK(!(flags & 0x400));                    /* the direction flag */
    for (int i = 0; i < 2000; i++)
        CHECK(zeros[i] == 0);
    CHECK(data[0] == 1 && data[2] == 3 && strcmp(text, "constant") == 0);
    CHECK(argc == 4 && strcmp(argv[0], "/bin/calls") == 0 && strcmp(argv[1], "one") == 0);
    CHECK(argv[2][0] == '\0' && strcmp(argv[3], "with a space") == 0 && !argv[4]);
    CHECK(strcmp(env[0], "HOME=/disk") == 0 && strcmp(env[1], "EMPTY=") == 0 && !env[2]);
    CHECK(strcmp(getenv("HOME"), "/disk") == 0 && strcmp(getenv("EMPTY"), "") == 0);
    CHECK(!getenv("HOM") && !getenv("HOME=") && !getenv("NONE"));
}

/* The results and what the test puts into memory are other values for each call. */
static void test_calls(void)
{
    static char *const args[] = { "a", "b", NULL };
    static char *const env[] = { "C=d", NULL };
    char buf[16];
    uint64_t now = 0;
    int64_t offset = -5000000000;
    int32_t status = -7;
    void *address = NULL;
    struct sys_stat st;
    struct sys_date date;
    static struct sys_dirent entries[3];

    CHECK(sys_sleep(4000000000u) == 0);
    CHECK(sys_time(&now) == 0 && now == 0x123456789ABCull);
    CHECK(sys_date(&date) == 0 && date.year == 2026 && date.month == 12 && date.day == 29 &&
          date.hour == 13 && date.minute == 14 && date.second == 15);
    CHECK(sys_spawn("/bin/x", args, env, (int32_t[3]){ 0, -1, 7 }) == 40);
    CHECK(sys_wait(40, &status, 0) == SYS_ENDED_NOT_YET && status == -7);
    CHECK(sys_wait(40, &status, SYS_WAIT_FOREVER) == SYS_ENDED_FAULT && status == 14);
    CHECK(sys_wait(41, NULL, 1500) == SYS_ENDED_EXIT);
    CHECK(sys_open("/file", SYS_OPEN_READ | SYS_OPEN_WRITE | SYS_OPEN_CREATE) == 42);
    memset(buf, 'x', sizeof(buf));
    CHECK(sys_read(42, buf, 10) == 5 && memcmp(buf, "bytesx", 6) == 0);
    CHECK(sys_seek(42, &offset, SYS_SEEK_END) == 0 && offset == 6000000000);
    CHECK(sys_truncate(42, 3000000000u) == 0);
    CHECK(sys_stat("/there", &st) == 0 && st.type == SYS_TYPE_FILE && st.size == 4000000001u);
    CHECK(sys_fstat(1, &st) == 0 && st.type == SYS_TYPE_CONSOLE && st.size == 0);
    CHECK(sys_readdir(43, entries, 3) == 2 && entries[0].type == SYS_TYPE_DIR &&
          strcmp(entries[0].name, "first") == 0 && entries[1].size == 77 &&
          strcmp(entries[1].name, "second") == 0 && entries[2].name[0] == '\0');
    CHECK(sys_close(42) == 0);
    CHECK(sys_mkdir("/made") == 0);
    CHECK(sys_unlink("/gone") == SYS_ERR_NOT_FOUND);
    CHECK(sys_rmdir("/full") == SYS_ERR_NOT_EMPTY);
    CHECK(sys_rename("/old", "/new") == 0);
    CHECK(sys_same("/a.txt", "/A.TXT") == 1);
    CHECK(sys_chdir("..") == 0);
    CHECK(sys_getcwd(buf, sizeof(buf)) == 5 && strcmp(buf, "/disk") == 0);
    CHECK(sys_map(8192, &address) == 0 && address == (void *)0xB0000000u);
    CHECK(sys_unmap(address, 4096) == 0);
}

/* What only a 32-bit program shows. The rest of the library has tests in libc_test.c. */
static void test_library(void)
{
    volatile uint64_t a = 0xFEDCBA9876543210u, b = 1000, c = 0x123456789u;
    volatile int64_t d = -7000000000, e = 3;
    char *end;
    CHECK(a / b == 0x413EA68D6E2A08u && a % b == 720);
    CHECK(a / c == 0xE0000000u && a % c == 0x96543210u);
    CHECK(d / e == -2333333333 && d % e == -1);
    CHECK(__builtin_popcountll(a) == 32 && __builtin_popcount((unsigned)c) == 14);
    CHECK(__builtin_ctzll(a << 30) == 34 && __builtin_ffsll(a << 30) == 35);
    CHECK(__builtin_clrsbll(d) == 30 && __builtin_clrsb((int)e) == 29);
    CHECK(sizeof(long) == 4 && LONG_MAX == INT_MAX && ULONG_MAX == UINT32_MAX);
    CHECK(strtol("-2147483648", &end, 10) == LONG_MIN && errno == 0 && !*end);
    CHECK(strtol("2147483647", NULL, 10) == LONG_MAX && errno == 0);
    CHECK(strtol("2147483648", NULL, 10) == LONG_MAX && errno == ERANGE);
    errno = 0;
    CHECK(strtol("-2147483649", NULL, 10) == LONG_MIN && errno == ERANGE);
    errno = 0;
    CHECK(strtoul("-4294967295", NULL, 10) == 1 && errno == 0);
    CHECK(strtoul("4294967296", NULL, 10) == ULONG_MAX && errno == ERANGE);

    /* These have 64 bits also here, where a long has 32. */
    long long (*volatile size)(long long) = llabs;      /* not the compiler's own */
    errno = 0;
    CHECK(strtoll("9223372036854775807", NULL, 10) == LLONG_MAX && errno == 0);
    CHECK(strtoll("-9223372036854775808", NULL, 10) == LLONG_MIN && errno == 0);
    CHECK(strtoull("18446744073709551615", NULL, 10) == ULLONG_MAX && errno == 0);
    CHECK(strtoll("9223372036854775808", NULL, 10) == LLONG_MAX && errno == ERANGE);
    errno = 0;
    CHECK(strtoll("-9223372036854775809", NULL, 10) == LLONG_MIN && errno == ERANGE);
    errno = 0;
    CHECK(strtoull("18446744073709551616", NULL, 10) == ULLONG_MAX && errno == ERANGE);
    errno = 0;
    CHECK(atoll("-5000000000") == -5000000000 && size(-5000000000) == 5000000000);
    lldiv_t parts = lldiv(d, e);
    CHECK(parts.quot == -2333333333 && parts.rem == -1);
}

/* The rest is in malloc_test.c. The test answers SYS_MAP with the address of area, then with no
 * memory. */
static void test_malloc(void)
{
    static _Alignas(4096) char area[65536];
    char *p = malloc(100), *q = calloc(25, 4);
    CHECK(p == area + 16 && q == p + 128 && (uintptr_t)q % 16 == 0);
    memset(p, 'x', 100);
    for (int i = 0; i < 100; i++)
        CHECK(q[i] == 0);
    p = realloc(p, 50000);
    CHECK(p == q + 128 && p[0] == 'x' && p[99] == 'x');
    CHECK(!malloc(100000) && errno == ENOMEM);
    errno = 0;
    CHECK(!calloc(0x10000, 0x10001) && errno == ENOMEM);
    errno = 0;
    free(q);
    free(p);
}

/* The rest is in printf_test.c and stdio_test.c. Here the arguments are on a 32-bit stack, where a
 * conversion that takes too few or too many of them spoils those behind it. */
static void test_stdio(void)
{
    char s[100];
    int n = snprintf(s, sizeof(s), "%lld %d %f %s %llx %n%ld %c %hhu %zu %p", -5000000000, 1, 2.5,
                     "text", 0x123456789ABCDEFull, &(int){ 0 }, LONG_MIN, 'c', 257, sizeof(s),
                     (void *)0xB0000000u);
    CHECK(strcmp(s, "-5000000000 1 %f text 123456789abcdef %n-2147483648 c 1 100 0xb0000000") == 0);
    CHECK(n == (int)strlen(s));

    printf("%s %5.2d%%", "to the console,", 7);
    CHECK(puts("") == 0);

    FILE *f = fopen("/data", "r+");
    CHECK(f && fgets(s, sizeof(s), f) && strcmp(s, "one\n") == 0);
    CHECK(ftell(f) == 4 && fseek(f, -1, SEEK_END) == 0);
    CHECK(fprintf(f, "%u", UINT32_MAX) == 10 && fclose(f) == 0);
}

static void last(void)
{
    /* The compiler counts on a stack that is aligned at each call. In a function that is called so,
     * the frame begins 8 bytes below such a place. main aligns its own. */
    CHECK((uintptr_t)__builtin_frame_address(0) % 16 == 8);
    printf("last");                             /* exit writes it, after this */
}

static void first(void)
{
    say("first\n");
}

static_assert(sizeof(void *) == 4, "a program has 32 bits");

/* Returns 1 if the check is there and lets the program go on. */
static int check_this(int n)
{
    int looked = 0;
    assert(++looked && n != 100 % 7);
    return looked;
}

#define NDEBUG
#include <assert.h>

/* The same without the check. */
static int check_nothing(int n)
{
    int looked = 0;
    assert(++looked && n != 100 % 7);
    return looked + n - n;
}

int main(int argc, char **argv, char **env)
{
    if (argc == 2 && strcmp(argv[1], "divide") == 0) {
        volatile uint64_t zero = 0;
        return (int)(5 / zero);                 /* the kernel has to notice this */
    }
    if (argc == 2) {
        CHECK(check_nothing(2) == 0 && check_this(1) == 1);
        say("it goes on\n");
        check_this(2);
        return 0;                               /* not reached */
    }
    test_start(argc, argv, env);
    test_calls();
    test_library();
    test_malloc();
    test_stdio();
    CHECK(atexit(last) == 0 && atexit(first) == 0);
    say("done\n");
    return -3;
}
