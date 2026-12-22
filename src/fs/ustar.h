#ifndef QWERTY_FS_USTAR_H
#define QWERTY_FS_USTAR_H

#include <stdint.h>

/* Unpacks archives in the ustar format, as 'tar --format=ustar' makes them. */

/* Does data start with the header of a ustar archive? Looks at its magic only. */
int ustar_detect(const uint8_t *data, uint32_t size);

/* Unpacks the files and directories of the archive into the file system at "/". An entry that
 * cannot be unpacked is left out, never written in part, and the ones after it follow. At a
 * damaged header it stops, because the next one cannot be found. Prints nothing if all went
 * well, else what was wrong with the first few entries and how much was unpacked. */
void ustar_unpack(const uint8_t *archive, uint32_t size);

#endif
