#ifndef QWERTY_FS_FAT32_NAMES_H
#define QWERTY_FS_FAT32_NAMES_H

#include "fs/filesystem.h"

#include <stdint.h>

/* The names of FAT32. A file has a short name in the old 8.3 form, and nearly always a long one
 * in UTF-16. The rest of the kernel uses UTF-8. These functions only turn names from one form
 * into another and compare them; they know nothing of the disk.
 *
 * Long names keep the case they were given. For comparing, the letters of the Latin, Greek and
 * Cyrillic alphabets count as equal in upper and lower case. Any other character is equal only
 * to itself. */

#define FAT_NAME_MAX   255u                     /* units of UTF-16 in a long name */
#define FAT_SHORT_SIZE 11u                      /* bytes in a short name on the disk */
#define FAT_SHORT_TEXT 12u                      /* units of a short name with its dot */

/* Returns how many units the UTF-8 text takes, or -1 if it is not valid or they are more than
 * FAT_NAME_MAX, for which out has room. */
int fat_to_utf16(const char *text, uint32_t len, uint16_t *out);
/* The other way round, with a NUL. Returns the length, or -1 if the units are not valid UTF-16
 * or the text does not fit in size bytes. */
int fat_to_utf8(const uint16_t *units, uint32_t len, char *out, uint32_t size);

/* Are the names equal apart from the case of letters? */
int fat_names_equal(const uint16_t *a, uint32_t a_len, const uint16_t *b, uint32_t b_len);

/* The rules for new names: 0 or VFS_ERR_NAME. Not allowed are control characters, any of
 * " * / : < > ? \ | and a dot or a space at the end, which Windows would cut off. */
int fat_check_name(const uint16_t *units, uint32_t len);

/* Writes the short form of a name that fat_check_name allows. Returns 1 if that is the whole
 * name, 0 if the file also needs a long name but the short one says the same but for its case,
 * and -1 if it leaves something out: then it needs a number (fat_number_short). */
int fat_make_short(const uint16_t *units, uint32_t len, uint8_t *out);
/* Puts "~number" at the end of the first 8 bytes of a short name, or over their end. */
void fat_number_short(const uint8_t *base, uint32_t number, uint8_t *out);
/* The number that fat_number_short(base, number, ...) made name with, or 0 if it did not. */
uint32_t fat_short_number(const uint8_t *base, const uint8_t *name);

/* The short name on the disk as text: "README.TXT". case_flags is byte 12 of the entry, where
 * Windows says that a part is in lower case. Characters that no name may have become '_'.
 * Returns how many units, at least one. */
uint32_t fat_short_text(const uint8_t *name, uint8_t case_flags, uint16_t *out);
/* Ties the parts of a long name to their short name. */
uint8_t fat_short_checksum(const uint8_t *name);

#endif
