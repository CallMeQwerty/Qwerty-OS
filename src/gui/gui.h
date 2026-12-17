#ifndef QWERTY_GUI_GUI_H
#define QWERTY_GUI_GUI_H

#include "kernel/multiboot.h"

/* Switches to 1024x768 graphics and runs the desktop forever.
 * Returns 0 only if there is no usable display adapter (still in text mode then). */
int gui_run(const struct multiboot_info *mbi);

#endif
