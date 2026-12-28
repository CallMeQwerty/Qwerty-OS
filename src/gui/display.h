#ifndef QWERTY_GUI_DISPLAY_H
#define QWERTY_GUI_DISPLAY_H

/* The screen resolution: the modes the display adapter offers, and the one in use. UI Settings
 * chooses it. The desktop starts in the default mode, or in one that was kept before.
 *
 * A mode that is chosen later is on trial first, because the monitor may not show it: if nobody
 * calls display_keep in time, the last mode that was kept comes back by itself, whatever has
 * become of UI Settings. */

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
/* The mode on the screen, as an index into the list, or -1 in text mode. The chosen one may have
 * failed. */
int display_current(void);
/* The mode that the desktop started in, or the last one that was kept since: the one to save, and
 * to go back to. 0x0 in text mode. */
struct display_mode display_kept(void);

/* Chooses a mode, listed or not. Before display_start it is the one to start with. Afterwards
 * the switch waits for display_update, so that a mouse or key callback can choose a mode: the
 * windows do not move while one of them handles its input. */
void display_choose(struct display_mode mode);
/* Switches to the mode chosen since the last call, if there is one, and runs the listeners,
 * also if it failed: then the screen stays in the mode it had. If it worked, the mode is on trial
 * from now on, unless it is the one that was kept. A trial whose time is over ends here, so the
 * event loop calls this all the time, between two events. */
void display_update(void);

/* How long a mode is on trial. */
#define DISPLAY_TRIAL_SECONDS 15
/* The seconds until the mode on trial goes, rounded up, so at least 1; or 0 if none is on
 * trial. */
int display_seconds_left(void);
/* Ends the trial: the mode on the screen is kept. Does nothing without a trial, or if another
 * switch is waiting, because the answer was not about that one. Runs no listeners. */
void display_keep(void);
/* Chooses the mode that was kept again, if another one is on trial or waits for display_update.
 * If it cannot be reached any more, the trial ends all the same, and the screen stays as it is;
 * display_kept is still the old one. */
void display_go_back(void);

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
