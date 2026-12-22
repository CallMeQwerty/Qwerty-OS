#ifndef QWERTY_GUI_SETTINGS_FILE_H
#define QWERTY_GUI_SETTINGS_FILE_H

#include "drivers/timer.h"

#include <stdint.h>

/* Keeps the settings on the disk: the theme, the accent, the wallpaper, the resolution, the clock
 * format and the mouse speed. The file is text, one name=value line for each of them, with the
 * names and values that the shell's commands take. docs/architecture/apps.md describes it.
 *
 * Nobody has to report a change: settings_file_update compares the settings with what it saw
 * last, so it does not matter whether UI Settings or the shell changed one. */

#define SETTINGS_DISK "/disk"
#define SETTINGS_PATH SETTINGS_DISK "/settings.txt"

/* Reads the file and applies it, before the desktop starts. A setting whose line is missing or
 * makes no sense keeps its default. Prints nothing. */
void settings_file_load(void);
/* Call it once the desktop, or the shell without one, is about to run: from now on changes are
 * saved. What the start made of the file is not a change, such as another resolution than the
 * one in it. */
void settings_file_watch(void);

/* How long the settings must stay as they are before they are saved, so that dragging a slider
 * does not write for every step. */
#define SETTINGS_FILE_SETTLE (TIMER_HZ / 2)
/* Saves if the settings changed and then stayed the same for this many ticks. The event loop
 * calls it all the time. If saving fails, the next change tries it again. */
void settings_file_update(uint32_t settle);
/* Saves at once what is not saved yet, before the machine goes off. Returns -1 if that fails, and
 * 0 without a disk. */
int settings_file_save(void);

/* Is there a disk to save on? */
int settings_file_has_disk(void);
/* Why the file could not be read or saved the last time, as "<path>: <reason>", or NULL if it
 * could. The text is good until the next attempt. */
const char *settings_file_error(void);

/* Functions called after every attempt to save, up to LISTENERS_MAX (lib/listeners.h): UI
 * Settings says how it went. Adding returns -1 if the list is full or being called, as
 * listeners_add does; the caller panics then. */
int settings_file_add_listener(void (*fn)(void)) __attribute__((warn_unused_result));
void settings_file_remove_listener(void (*fn)(void));

#endif
