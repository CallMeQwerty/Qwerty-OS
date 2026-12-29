/* Compares the C library for programs, sdk/lib, with the one of this computer: both have to give
 * the same results for the same input. libc_names.h gives ours other names, such as q_strlen. */
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

void *q_memset(void *, int, size_t);
void *q_memcpy(void *, const void *, size_t);
void *q_memmove(void *, const void *, size_t);
int q_memcmp(const void *, const void *, size_t);
void *q_memchr(const void *, int, size_t);
size_t q_strlen(const char *);
size_t q_strnlen(const char *, size_t);
int q_strcmp(const char *, const char *);
int q_strncmp(const char *, const char *, size_t);
int q_strcasecmp(const char *, const char *);
int q_strncasecmp(const char *, const char *, size_t);
char *q_strcpy(char *, const char *);
char *q_strncpy(char *, const char *, size_t);
char *q_strcat(char *, const char *);
char *q_strncat(char *, const char *, size_t);
char *q_strchr(const char *, int);
char *q_strrchr(const char *, int);
char *q_strstr(const char *, const char *);
size_t q_strspn(const char *, const char *);
size_t q_strcspn(const char *, const char *);
char *q_strpbrk(const char *, const char *);
char *q_strtok(char *, const char *);
char *q_strerror(int);
const char *sys_error_text(int);
int q_isalnum(int), q_isalpha(int), q_isblank(int), q_iscntrl(int), q_isdigit(int), q_isgraph(int);
int q_islower(int), q_isprint(int), q_ispunct(int), q_isspace(int), q_isupper(int);
int q_isxdigit(int), q_tolower(int), q_toupper(int);
int q_atoi(const char *);
long q_atol(const char *);
long long q_atoll(const char *);
long q_strtol(const char *, char **, int);
long long q_strtoll(const char *, char **, int);
unsigned long q_strtoul(const char *, char **, int);
unsigned long long q_strtoull(const char *, char **, int);
int q_abs(int);
long q_labs(long);
long long q_llabs(long long);
div_t q_div(int, int);
ldiv_t q_ldiv(long, long);
lldiv_t q_lldiv(long long, long long);
int q_rand(void);
void q_srand(unsigned);
void q_qsort(void *, size_t, size_t, int (*)(const void *, const void *));
void *q_bsearch(const void *, const void *, size_t, size_t, int (*)(const void *, const void *));
uint64_t q_udivmoddi4(uint64_t, uint64_t, uint64_t *);
int64_t q_divmoddi4(int64_t, int64_t, int64_t *);
uint64_t q_udivdi3(uint64_t, uint64_t);
uint64_t q_umoddi3(uint64_t, uint64_t);
int64_t q_divdi3(int64_t, int64_t);
int64_t q_moddi3(int64_t, int64_t);
int q_popcountsi2(uint32_t), q_popcountdi2(uint64_t), q_ctzdi2(uint64_t), q_ffsdi2(uint64_t);
int q_clrsbsi2(int32_t), q_clrsbdi2(int64_t);
extern int q_errno;

#define CHECK(ok, ...) do { \
        if (!(ok)) { \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #ok); \
            printf(__VA_ARGS__); \
            printf("\n"); \
            exit(1); \
        } \
    } while (0)

/* The sorting once more, with a size that ends at 65535, to reach arrays that fill all memory. */
#define size_t  uint16_t
#define qsort   qsort_16
#define bsearch bsearch_16
#include "../../sdk/lib/sort.c"
#undef size_t
#undef qsort
#undef bsearch

/* Always the same numbers, so that a failure comes again. */
static uint32_t random_state = 1;

static uint32_t rnd(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

static int sign(int n)
{
    return (n > 0) - (n < 0);
}

/* A string in memory of exactly its size, so that the sanitizer sees a read behind it. Few
 * different letters, so that two strings often begin alike. */
static char *text(const char *letters, size_t max)
{
    size_t len = rnd() % (max + 1);
    char *s = malloc(len + 1);
    for (size_t i = 0; i < len; i++)
        s[i] = letters[rnd() % strlen(letters)];
    s[len] = '\0';
    return s;
}

/* ---------- string.h ---------- */

static void test_compare(void)
{
    for (int i = 0; i < 200000; i++) {
        char *a = text("abAB\xE1", 8), *b = text("abAB\xE1", 3);
        size_t n = rnd() % 10, both = strlen(a) < strlen(b) ? strlen(a) : strlen(b);
        int c = "abAB\xE1z"[rnd() % 7];         /* or the NUL */
        if (rnd() % 2)
            c = (unsigned char)c;
        CHECK(q_strlen(a) == strlen(a), "'%s'", a);
        CHECK(q_strnlen(a, n) == strnlen(a, n), "'%s' %zu", a, n);
        CHECK(sign(q_strcmp(a, b)) == sign(strcmp(a, b)), "'%s' '%s'", a, b);
        CHECK(sign(q_strncmp(a, b, n)) == sign(strncmp(a, b, n)), "'%s' '%s' %zu", a, b, n);
        CHECK(sign(q_strcasecmp(a, b)) == sign(strcasecmp(a, b)), "'%s' '%s'", a, b);
        CHECK(sign(q_strncasecmp(a, b, n)) == sign(strncasecmp(a, b, n)), "'%s' '%s' %zu", a, b, n);
        CHECK(sign(q_memcmp(a, b, both)) == sign(memcmp(a, b, both)), "'%s' '%s'", a, b);
        CHECK(q_strchr(a, c) == strchr(a, c), "'%s' %d", a, c);
        CHECK(q_strrchr(a, c) == strrchr(a, c), "'%s' %d", a, c);
        CHECK(q_memchr(a, c, strlen(a)) == memchr(a, c, strlen(a)), "'%s' %d", a, c);
        CHECK(q_strstr(a, b) == strstr(a, b), "'%s' '%s'", a, b);
        CHECK(q_strspn(a, b) == strspn(a, b), "'%s' '%s'", a, b);
        CHECK(q_strcspn(a, b) == strcspn(a, b), "'%s' '%s'", a, b);
        CHECK(q_strpbrk(a, b) == strpbrk(a, b), "'%s' '%s'", a, b);
        /* Without a NUL: whoever is told the length must not look behind it. */
        size_t len = strlen(a);
        char *bare = memcpy(malloc(len + 1), a, len);
        bare = realloc(bare, len ? len : 1);
        CHECK(q_strnlen(bare, len) == len && q_memchr(bare, 'z', len) == NULL, "'%s'", a);
        CHECK(q_strncmp(bare, a, len) == 0 && q_strncasecmp(bare, a, len) == 0, "'%s'", a);
        free(bare);
        free(a);
        free(b);
    }
}

/* Both do the same to two buffers of the same content, which have to be the same afterwards. */
static void test_copy(void)
{
    enum { SIZE = 64 };
    for (int i = 0; i < 100000; i++) {
        char *ours = malloc(SIZE), *theirs = malloc(SIZE);
        char *a = text("abc", 20), *b = text("abc", 20);
        size_t n = rnd() % 25, from = rnd() % 32, to = rnd() % 32, len = rnd() % 33;
        for (int k = 0; k < SIZE; k++)
            ours[k] = theirs[k] = (char)rnd();
        int what = i % 7;
        char *result;
        switch (what) {
        case 0:
            result = q_strcpy(ours, a);
            strcpy(theirs, a);
            break;
        case 1:
            result = q_strncpy(ours, a, n);
            strncpy(theirs, a, n);
            break;
        case 2:
            strcpy(ours, a);
            strcpy(theirs, a);
            result = q_strcat(ours, b);
            strcat(theirs, b);
            break;
        case 3:
            strcpy(ours, a);
            strcpy(theirs, a);
            result = q_strncat(ours, b, n);
            strncat(theirs, b, n);
            break;
        case 4:
            result = (char *)q_memmove(ours + to, ours + from, len) - to;
            memmove(theirs + to, theirs + from, len);
            break;
        case 5:
            result = (char *)q_memcpy(ours + to, a, strlen(a)) - to;
            memcpy(theirs + to, a, strlen(a));
            break;
        default:
            result = (char *)q_memset(ours + to, (int)n - 5, len) - to;
            memset(theirs + to, (int)n - 5, len);
        }
        CHECK(result == ours, "case %d", what);
        CHECK(memcmp(ours, theirs, SIZE) == 0, "case %d, '%s' '%s' %zu", what, a, b, n);
        free(ours);
        free(theirs);
        free(a);
        free(b);
    }
}

/* A source without a NUL, of exactly the length that the function may read. */
static void test_copy_bare(void)
{
    for (size_t n = 0; n < 40; n++) {
        char *source = malloc(n ? n : 1), ours[60] = "ab", theirs[60] = "ab";
        memset(source, 'x', n ? n : 1);
        CHECK(q_strncat(ours, source, n) == ours && strlen(ours) == n + 2, "%zu", n);
        CHECK(memcmp(ours, strncat(theirs, source, n), sizeof(ours)) == 0, "%zu", n);
        CHECK(q_strncpy(ours, source, n) == ours, "%zu", n);
        CHECK(memcmp(ours, memcpy(theirs, source, n), sizeof(ours)) == 0, "%zu", n);
        free(source);
    }
}

static void test_strtok(void)
{
    for (int i = 0; i < 50000; i++) {
        char *ours = text("ab,;", 12), *theirs = strdup(ours);
        const char *any = i % 2 ? "," : ",;";
        char *q = q_strtok(ours, any), *t = strtok(theirs, any);
        for (int more = 0; more < 3; more += !t) {      /* also after the end */
            CHECK(!q == !t && (!q || (strcmp(q, t) == 0 && q - ours == t - theirs)), "%d", i);
            q = q_strtok(NULL, any);
            t = strtok(NULL, any);
        }
        free(ours);
        free(theirs);
    }
}

/* ---------- ctype.h ---------- */

static void test_ctype(void)
{
    for (int c = EOF; c < 256; c++) {
        CHECK(!q_isalnum(c) == !isalnum(c) && !q_isalpha(c) == !isalpha(c), "%d", c);
        CHECK(!q_isblank(c) == !isblank(c) && !q_iscntrl(c) == !iscntrl(c), "%d", c);
        CHECK(!q_isdigit(c) == !isdigit(c) && !q_isgraph(c) == !isgraph(c), "%d", c);
        CHECK(!q_islower(c) == !islower(c) && !q_isprint(c) == !isprint(c), "%d", c);
        CHECK(!q_ispunct(c) == !ispunct(c) && !q_isspace(c) == !isspace(c), "%d", c);
        CHECK(!q_isupper(c) == !isupper(c) && !q_isxdigit(c) == !isxdigit(c), "%d", c);
        CHECK(q_tolower(c) == tolower(c) && q_toupper(c) == toupper(c), "%d", c);
    }
}

/* ---------- stdlib.h ---------- */

/* long has 64 bits here and 32 in a program; tests/host/program checks its limits there. */
static void compare_number(const char *s, int base)
{
#define COMPARE(name) do { \
        char *q_end, *t_end; \
        q_errno = errno = 0; \
        long long q = (long long)q_##name(s, &q_end, base), t = (long long)name(s, &t_end, base); \
        CHECK(q == t && q_end == t_end, "'%s' in base %d: %lld", s, base, q); \
        CHECK(q_errno == (errno == ERANGE ? 1002 : 0), "'%s' in base %d", s, base); \
        CHECK((long long)q_##name(s, NULL, base) == t, "'%s' in base %d", s, base); \
    } while (0)
    COMPARE(strtol);
    COMPARE(strtoll);
    COMPARE(strtoul);
    COMPARE(strtoull);
}

static void test_numbers(void)
{
    static const char *const cases[] = {
        "", " ", "-", "+", "+-1", "0", "-0", "0x", "0xg", "0x1g", "-0X1F", "08", "010",
        " \t\n\v\f\r7", "9223372036854775807", "9223372036854775808",
        "-9223372036854775808",
        "-9223372036854775809", "18446744073709551615", "18446744073709551616",
        "-18446744073709551615", "-18446744073709551616", "99999999999999999999999x",
        "0xffffffffffffffff", "0x10000000000000000", "zz", "ZZ", "1 2", "- 1", "--1",
    };
    static const int bases[] = { 0, 2, 8, 10, 16, 36 };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        for (size_t b = 0; b < sizeof(bases) / sizeof(bases[0]); b++)
            compare_number(cases[i], bases[b]);
    for (int i = 0; i < 200000; i++) {
        char *s = text(i % 2 ? "0123456789" : " +-0x19afz", i % 2 ? 22 : 8);
        compare_number(s, bases[rnd() % 6]);
        /* What does not fit is undefined for these. */
        if (strlen(s) < 10)
            CHECK(q_atoi(s) == atoi(s) && q_atol(s) == atol(s) && q_atoll(s) == atoll(s), "%s", s);
        free(s);
    }
    static const int wrong[] = { 1, 37, -1, -10, INT_MIN, INT_MAX };
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        q_errno = 0;
        CHECK(q_strtol("1", NULL, wrong[i]) == 0 && q_errno == 12, "base %d", wrong[i]);
    }
}

/* Numbers of any length in bits, and often close to a power of 2. */
static uint64_t number(void)
{
    uint64_t n = (uint64_t)rnd() << 32 | rnd();
    int bits = (int)(rnd() % 64);
    return rnd() % 2 ? n >> bits : (1ull << bits) - 2 + rnd() % 4;
}

static void test_division(void)
{
    for (int i = 0; i < 2000000; i++) {
        uint64_t a = number(), b = number(), rest;
        int64_t c = (int64_t)a, d = (int64_t)b, signed_rest;
        if (b == 0)
            continue;
        CHECK(q_udivmoddi4(a, b, &rest) == a / b && rest == a % b, "%#lx / %#lx", a, b);
        CHECK(q_udivdi3(a, b) == a / b && q_umoddi3(a, b) == a % b, "%#lx / %#lx", a, b);
        if (c == INT64_MIN && d == -1)
            continue;
        CHECK(q_divmoddi4(c, d, &signed_rest) == c / d && signed_rest == c % d, "%ld / %ld", c, d);
        CHECK(q_divdi3(c, d) == c / d && q_moddi3(c, d) == c % d, "%ld / %ld", c, d);
    }
    div_t i = q_div(-7, 2);
    ldiv_t l = q_ldiv(7, -2);
    lldiv_t ll = q_lldiv(-7000000000, 3000000000);
    CHECK(i.quot == -3 && i.rem == -1 && l.quot == -3 && l.rem == 1, "div");
    CHECK(ll.quot == -2 && ll.rem == -1000000000, "lldiv");
    CHECK(q_abs(-5) == 5 && q_abs(5) == 5 && q_labs(-5) == 5 && q_llabs(-5000000000) == 5000000000,
          "abs");
}

/* What gcc calls for its builtins. __builtin_ctzll knows no answer for 0. */
static void test_bits(void)
{
    for (int i = 0; i < 200000; i++) {
        uint64_t n = i ? number() : 0;
        uint32_t low = (uint32_t)n;
        CHECK(q_popcountsi2(low) == __builtin_popcount(low), "%#x", low);
        CHECK(q_popcountdi2(n) == __builtin_popcountll(n), "%#lx", n);
        CHECK(!n || q_ctzdi2(n) == __builtin_ctzll(n), "%#lx", n);
        CHECK(q_ffsdi2(n) == __builtin_ffsll((int64_t)n), "%#lx", n);
        for (int minus = 0; minus < 2; minus++, n = ~n, low = ~low) {
            CHECK(q_clrsbsi2((int32_t)low) == __builtin_clrsb((int32_t)low), "%#x", low);
            CHECK(q_clrsbdi2((int64_t)n) == __builtin_clrsbll((int64_t)n), "%#lx", n);
        }
    }
}

static size_t compared;

static int by_number(const void *a, const void *b)
{
    unsigned char x = *(const unsigned char *)a, y = *(const unsigned char *)b;
    compared++;
    return (x > y) - (x < y);
}

/* Elements of 1 to 12 bytes. The first byte counts for the order, and the rest follows from it, so
 * that a mixed-up element shows. */
static void test_sort(void)
{
    for (int i = 0; i < 20000; i++) {
        size_t count = rnd() % 40, size = 1 + rnd() % 12, range = 1 + rnd() % 60;
        unsigned char *a = malloc(count * size + 1), *b = malloc(count * size + 1);
        for (size_t k = 0; k < count; k++) {
            unsigned char first = (unsigned char)(2 * (rnd() % range));
            for (size_t n = 0; n < size; n++)
                a[k * size + n] = (unsigned char)(first + n * 7);
        }
        memcpy(b, a, count * size);
        q_qsort(a, count, size, by_number);
        qsort(b, count, size, by_number);
        CHECK(memcmp(a, b, count * size) == 0, "%zu elements of %zu", count, size);
        for (unsigned key = 0; key < 130; key++) {
            unsigned char k = (unsigned char)key;
            unsigned char *q = q_bsearch(&k, a, count, size, by_number);
            CHECK(!q == !bsearch(&k, a, count, size, by_number), "%u of %zu", key, count);
            CHECK(!q || (*q == k && (size_t)(q - a) % size == 0), "%u of %zu", key, count);
        }
        free(a);
        free(b);
    }
    /* In order, backwards and all the same: none of them may take much longer. 100000 elements need
     * about 3.4 million comparisons. */
    enum { MANY = 100000 };
    unsigned char *many = malloc(MANY);
    for (int kind = 0; kind < 3; kind++) {
        for (int i = 0; i < MANY; i++)
            many[i] = (unsigned char)(kind == 0 ? i / 400 : kind == 1 ? 255 - i / 400 : 7);
        compared = 0;
        q_qsort(many, MANY, 1, by_number);
        CHECK(compared < 4000000, "%zu comparisons for kind %d", compared, kind);
        for (int i = 1; i < MANY; i++)
            CHECK(many[i - 1] <= many[i], "kind %d", kind);
    }
    for (unsigned count = 32766; count < 65536; count += count < 32771 ? 1 : 4681) {
        for (unsigned i = 0; i < count; i++)
            many[i] = (unsigned char)rnd();
        compared = 0;
        qsort_16(many, (uint16_t)count, 1, by_number);
        CHECK(compared < 2200000, "%zu comparisons for %u elements", compared, count);
        for (unsigned i = 1; i < count; i++)
            CHECK(many[i - 1] <= many[i], "%u of %u elements", i, count);
        unsigned char *last = bsearch_16(&many[count - 1], many, (uint16_t)count, 1, by_number);
        CHECK(last && *last == many[count - 1], "the last of %u elements", count);
    }
    free(many);
}

static void test_random(void)
{
    enum { DRAWS = 160000 };
    int first[8], counts[16] = { 0 }, last = 0, again = 0;
    for (int i = 0; i < 8; i++)
        first[i] = q_rand();
    q_srand(2);
    CHECK(q_rand() != first[0], "another start");
    q_srand(1);
    for (int i = 0; i < 8; i++)
        CHECK(q_rand() == first[i], "the same start");
    for (int i = 0; i < DRAWS; i++) {
        int n = q_rand();
        CHECK(n >= 0, "%d", n);
        counts[n % 16]++;
        again += n % 16 == last % 16;
        last = n;
    }
    /* A simple generator has numbers that come equally often, but in a fixed order. */
    CHECK(abs(again - DRAWS / 16) < DRAWS / 160, "%d times the same again", again);
    for (int i = 0; i < 16; i++)
        CHECK(abs(counts[i] - DRAWS / 16) < DRAWS / 160, "%d came %d times", i, counts[i]);
}

/* ---------- errors ---------- */

/* program_test.py compares the texts with those of the kernel. */
static void test_errors(void)
{
    CHECK(strcmp(q_strerror(1), sys_error_text(-1)) == 0, "strerror(1)");
    CHECK(strcmp(q_strerror(0), "no error") == 0 && strcmp(q_strerror(-1), "unknown error") == 0,
          "strerror(-1): %s", q_strerror(-1));
    CHECK(strcmp(q_strerror(999), "unknown error") == 0, "strerror(999)");
    CHECK(strcmp(q_strerror(1002), "the result is too large") == 0, "ERANGE");
}

int main(void)
{
    test_compare();
    test_copy();
    test_copy_bare();
    test_strtok();
    test_ctype();
    test_numbers();
    test_division();
    test_bits();
    test_sort();
    test_random();
    test_errors();
    printf("All tests of the C library passed.\n");
    return 0;
}
