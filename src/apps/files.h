#ifndef QWERTY_APPS_FILES_H
#define QWERTY_APPS_FILES_H

#include "gui/app.h"
#include "gui/wm.h"

/* The Files window: the folders and files of the virtual file system. It lists one folder,
 * goes into others and up again, makes folders, renames and deletes, and hands a file to the
 * app that opens it (app_for_file). The list follows what the shell or another app changes in
 * the folder within a second. */

/* The app, for the start menu. */
extern const struct app files_app;

/* Opens the Files window at "/", or returns it if it is open already. NULL if the heap is out
 * of memory. */
struct window *files_open(void);

/* Closes the folder that Files has open, if any. To be called before the disks stop: if the folder
 * was just removed, its space on the disk only comes free then. */
void files_let_go(void);

#endif
