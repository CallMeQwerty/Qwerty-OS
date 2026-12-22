#ifndef QWERTY_GUI_DISPLAY_H
#define QWERTY_GUI_DISPLAY_H

/* The screen resolution: the modes the display adapter offers, and the one in use. UI Settings
 * chooses it. The desktop starts in the default mode, or in one that was chosen before. */

struct display_mode {
    int w, h;
};

#define DISPLAY_DEFAULT_W 1024
#define DISPLAY_DEFAULT_H 768

/* Asks the adapter for its limits, lists the modes, and switches from text mode to the chosen
 * one, or to the default if the adapter does not offer it or the switch fails. Call it once,
 * before anything draws. Returns 1, or 0 if the default fails too; the adapter is in text mode
 * then. */
int display_start(void);

/* The common sizes, from 800x600 to 1920x1080, that the adapter offers, smallest first: at most
 * DISPLAY_MODES_MAX. */
#define DISPLAY_MODES_MAX 11
int display_mode_count(void);
struct display_mode display_mode_at(int i);
/* The mode on the screen, as an index into the list, or -1 in text mode. This is the one to
 * save: the chosen one may have failed. */
int display_current(void);

/* Chooses a mode, listed or not. Before display_start it is the one to start with. Afterwards
 * the switch waits for display_update, so that a mouse or key callback can choose a mode: the
 * windows do not move while one of them handles its input. */
void display_choose(struct display_mode mode);
/* Switches to the mode chosen since the last call, if there is one, and runs the listeners,
 * also if it failed: then the screen stays in the mode it had. The event loop calls it between
 * two events. */
void display_update(void);
/* Why the last switch failed, as a sentence for the user of at most DISPLAY_ERROR_LEN
 * characters, or NULL if it did not. */
const char *display_error(void);
/* Forgets that reason. Runs no listeners. */
void display_clear_error(void);
#define DISPLAY_ERROR_LEN 39

/* Functions called after every switch, up to LISTENERS_MAX (lib/listeners.h), in the order they
 * were added: the desktop's is the first, and puts the windows onto the new screen. Adding
 * returns -1 if the list is full or being called, as listeners_add does; the caller panics
 * then. */
int display_add_listener(void (*fn)(void)) __attribute__((warn_unused_result));
void display_remove_listener(void (*fn)(void));

#endif
