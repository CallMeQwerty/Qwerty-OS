#include "fs/fat32/names.h"
#include "lib/kstring.h"

#include <stdint.h>

/* ---------- UTF-8 and UTF-16 ---------- */

int fat_to_utf16(const char *text, uint32_t len, uint16_t *out)
{
    const uint8_t *p = (const uint8_t *)text, *end = p + len;
    uint32_t n = 0;
    while (p < end) {
        uint32_t c = *p++, more = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
        static const uint32_t least[] = { 0, 0x80, 0x800, 0x10000 };
        if ((c >= 0x80 && c < 0xC0) || c >= 0xF8 || (uint32_t)(end - p) < more)
            return -1;
        c &= more ? 0x3Fu >> more : 0x7Fu;
        for (uint32_t i = 0; i < more; i++, p++) {
            if ((*p & 0xC0) != 0x80)
                return -1;
            c = c << 6 | (*p & 0x3F);
        }
        if (c < least[more] || (c >= 0xD800 && c < 0xE000) || c > 0x10FFFF ||
            n + (c > 0xFFFF) >= FAT_NAME_MAX)
            return -1;
        if (c > 0xFFFF) {
            out[n++] = (uint16_t)(0xD800 + ((c - 0x10000) >> 10));
            c = 0xDC00 + ((c - 0x10000) & 0x3FF);
        }
        out[n++] = (uint16_t)c;
    }
    return (int)n;
}

int fat_to_utf8(const uint16_t *units, uint32_t len, char *out, uint32_t size)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < len; i++) {
        uint32_t c = units[i];
        if (c >= 0xD800 && c < 0xE000) {
            if (c >= 0xDC00 || i + 1 == len || (units[i + 1] & 0xFC00) != 0xDC00)
                return -1;
            c = 0x10000 + ((c - 0xD800) << 10) + (units[++i] - 0xDC00u);
        }
        uint32_t more = c < 0x80 ? 0 : c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
        static const uint8_t lead[] = { 0, 0xC0, 0xE0, 0xF0 };
        if (n + more + 1 >= size)
            return -1;
        out[n++] = (char)(lead[more] | c >> (6 * more));
        while (more-- > 0)
            out[n++] = (char)(0x80 | (c >> (6 * more) & 0x3F));
    }
    out[n] = '\0';
    return (int)n;
}

/* ---------- comparing ---------- */

/* How to get from the lower case of a letter to the upper case. Where the two cases take turns,
 * EVEN means that the upper case has the even number, ODD that it has the odd one. */
#define EVEN 1
#define ODD  2

static const struct {
    uint16_t first, last;
    int16_t change;                             /* EVEN, ODD, or what to add */
} letters[] = {
    { 'a', 'z', -32 },
    { 0xE0, 0xF6, -32 },                        /* Latin-1, apart from the division sign */
    { 0xF8, 0xFE, -32 },
    { 0xFF, 0xFF, 0x178 - 0xFF },
    { 0x100, 0x12F, EVEN },                     /* Latin Extended-A */
    { 0x132, 0x137, EVEN },
    { 0x139, 0x148, ODD },
    { 0x14A, 0x177, EVEN },
    { 0x179, 0x17E, ODD },
    { 0x3AC, 0x3AC, 0x386 - 0x3AC },            /* Greek */
    { 0x3AD, 0x3AF, -37 },
    { 0x3B1, 0x3C1, -32 },
    { 0x3C3, 0x3CB, -32 },
    { 0x3CC, 0x3CC, 0x38C - 0x3CC },
    { 0x3CD, 0x3CE, -63 },
    { 0x430, 0x44F, -32 },                      /* Cyrillic */
    { 0x450, 0x45F, -80 },
    { 0x460, 0x481, EVEN },
    { 0x48A, 0x4BF, EVEN },
    { 0x4C1, 0x4CE, ODD },
    { 0x4CF, 0x4CF, 0x4C0 - 0x4CF },
    { 0x4D0, 0x52F, EVEN },
};

static uint16_t upper_case(uint16_t c)
{
    if (c < 0x80)
        return c >= 'a' && c <= 'z' ? c - 32 : c;
    for (uint32_t i = 1; i < sizeof(letters) / sizeof(letters[0]) && letters[i].first <= c; i++) {
        if (c > letters[i].last)
            continue;
        if (letters[i].change == EVEN)
            return c & ~1;
        if (letters[i].change == ODD)
            return c - !(c & 1);
        return (uint16_t)(c + letters[i].change);
    }
    return c;
}

int fat_names_equal(const uint16_t *a, uint32_t a_len, const uint16_t *b, uint32_t b_len)
{
    if (a_len != b_len)
        return 0;
    for (uint32_t i = 0; i < a_len; i++)
        if (a[i] != b[i] && upper_case(a[i]) != upper_case(b[i]))
            return 0;
    return 1;
}

/* ---------- making names ---------- */

static int is_one_of(uint16_t c, const char *list)
{
    for (; *list; list++)
        if (c == (uint8_t)*list)
            return 1;
    return 0;
}

int fat_check_name(const uint16_t *units, uint32_t len)
{
    if (len == 0 || units[len - 1] == '.' || units[len - 1] == ' ')
        return VFS_ERR_NAME;
    for (uint32_t i = 0; i < len; i++)
        if (units[i] < 0x20 || units[i] == 0x7F || units[i] >= 0xFFFE ||
            is_one_of(units[i], "\"*/:<>?\\|"))
            return VFS_ERR_NAME;
    return 0;
}

int fat_make_short(const uint16_t *units, uint32_t len, uint8_t *out)
{
    int whole = 1, same = 1;                    /* what the return value says */
    uint32_t i = 0, dot = len, n = 0, end = 8;
    memset(out, ' ', FAT_SHORT_SIZE);
    while (i < len && (units[i] == '.' || units[i] == ' '))
        i++;
    same = i == 0;
    for (uint32_t k = i; k < len; k++)
        if (units[k] == '.')
            dot = k;                            /* the last one */
    for (; i < len; i++) {
        uint16_t c = units[i];
        if (i == dot) {
            n = 8;
            end = FAT_SHORT_SIZE;
            continue;
        }
        if (c == ' ' || c == '.' || n == end) {
            same = 0;
            continue;
        }
        if (c >= 'a' && c <= 'z') {
            c -= 32;
            whole = 0;
        } else if (c >= 0x80 || is_one_of(c, "+,;=[]")) {
            c = '_';
            same = 0;
        }
        out[n++] = (uint8_t)c;
    }
    return !same ? -1 : whole;
}

static uint32_t count_digits(uint32_t number)
{
    uint32_t n = 1;
    while (number /= 10)
        n++;
    return n;
}

void fat_number_short(const uint8_t *base, uint32_t number, uint8_t *out)
{
    uint32_t digits = count_digits(number), at = 0;
    memcpy(out, base, FAT_SHORT_SIZE);
    while (at < 7 - digits && base[at] != ' ')
        at++;
    out[at] = '~';
    for (uint32_t i = digits; i > 0; i--, number /= 10)
        out[at + i] = (uint8_t)('0' + number % 10);
}

uint32_t fat_short_number(const uint8_t *base, const uint8_t *name)
{
    uint8_t made[FAT_SHORT_SIZE];
    uint32_t number = 0, at = 7;
    while (at > 0 && name[at] != '~')
        at--;
    for (at++; at < 8 && name[at] >= '0' && name[at] <= '9'; at++)
        number = number * 10 + (name[at] - '0');
    if (number == 0 || number > 999999)
        return 0;
    fat_number_short(base, number, made);
    return memcmp(made, name, FAT_SHORT_SIZE) == 0 ? number : 0;
}

/* ---------- short names on the disk ---------- */

/* Without a long name, the bytes from 0x80 on are in the character set of the DOS that wrote
 * them. This is code page 437, which Linux assumes too. */
static const uint16_t code_page_437[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, /* 80 */
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5, /* 88 */
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, /* 90 */
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192, /* 98 */
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, /* A0 */
    0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB, /* A8 */
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, /* B0 */
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510, /* B8 */
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, /* C0 */
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567, /* C8 */
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, /* D0 */
    0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580, /* D8 */
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, /* E0 */
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229, /* E8 */
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, /* F0 */
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0, /* F8 */
};

/* Adds the bytes of name from from to to, without the spaces at the end. */
static uint32_t add_part(const uint8_t *name, uint32_t from, uint32_t to, int lower, uint16_t *out,
                         uint32_t n)
{
    while (to > from && name[to - 1] == ' ')
        to--;
    for (uint32_t i = from; i < to; i++) {
        uint8_t c = i == 0 && name[0] == 0x05 ? 0xE5 : name[i]; /* 0xE5 means deleted there */
        if (c >= 0x80)
            out[n++] = code_page_437[c - 0x80];
        else if (c < 0x20 || c == 0x7F || c == '/')
            out[n++] = '_';
        else
            out[n++] = lower && c >= 'A' && c <= 'Z' ? c + 32 : c;
    }
    return n;
}

uint32_t fat_short_text(const uint8_t *name, uint8_t case_flags, uint16_t *out)
{
    uint32_t n = add_part(name, 0, 8, case_flags & 0x08, out, 0);
    uint32_t with_dot = add_part(name, 8, FAT_SHORT_SIZE, case_flags & 0x10, out, n + 1);
    if (with_dot > n + 1) {
        out[n] = '.';
        n = with_dot;
    }
    /* A damaged entry must not look like the directory itself or the one above it. */
    if (n == 0)
        out[n++] = '_';
    if (out[0] == '.' && (n == 1 || (n == 2 && out[1] == '.')))
        out[0] = '_';
    return n;
}

uint8_t fat_short_checksum(const uint8_t *name)
{
    uint8_t sum = 0;
    for (uint32_t i = 0; i < FAT_SHORT_SIZE; i++)
        sum = (uint8_t)((sum >> 1 | sum << 7) + name[i]);
    return sum;
}
