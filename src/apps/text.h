#ifndef QWERTY_APPS_TEXT_H
#define QWERTY_APPS_TEXT_H

#include <stdint.h>

/* A text in memory with a caret, a selection and a history to undo: what the Text Editor edits.
 * There is no window in here, so that make hosttest can run it.
 *
 * The bytes are those of the file, in one block, and only an edit changes them. A line ends with
 * LF or with CR LF, which counts as one character: the caret is never in the middle of it. Every
 * other byte is a character of its own, whatever it means in the file. A place in the text is
 * the number of bytes before it.
 *
 * Functions that return an int return 0, a TEXT_ERR_ or a VFS_ERR_ code. After an error the text,
 * the caret and the selection are as they were. */

#define TEXT_MAX (1024u * 1024)                 /* bytes in a text, at most */
#define TEXT_TAB 8                              /* a tab goes on to the next multiple of this */
/* Bytes in the history, at most: deleting the whole of the largest text can be undone. */
#define TEXT_HISTORY_MAX (TEXT_MAX + 4096)

enum text_error {
    TEXT_ERR_TOO_LARGE = 1,                     /* more than TEXT_MAX */
    TEXT_ERR_NOT_TEXT,                          /* the file has a zero byte */
    TEXT_ERR_NOT_WRITTEN,                       /* a file took only a part of the text */
    TEXT_ERR_NO_UNDO,                           /* there is nothing to undo */
    TEXT_ERR_NO_REDO,
};

/* Words for a person, for the codes above and those of the VFS, as vfs_error_text has them. */
const char *text_error_text(int error);

struct text_edit;                               /* a step of the history */

struct text {
    char *bytes;                                /* not a string: there is no NUL */
    uint32_t len, room;
    uint32_t caret;
    uint32_t anchor;                            /* the selection goes from here to the caret */
    uint32_t lines;                             /* at least 1: one more than there are LFs */
    int crlf;                                   /* Enter makes CR LF, as in the file, not LF */

    /* The module's own. */
    uint32_t goal;                              /* the column that Up and Down keep to */
    uint32_t line, line_at;                     /* a line and its start: others are near it */
    struct text_edit *oldest;                   /* the history; NULL if it is empty */
    struct text_edit *done;                     /* the one to undo next; later ones are undone */
    uint32_t history;                           /* bytes that the history takes */
    int run;                                    /* what the next edit can go on with */
    uint32_t version, last_version;             /* every edit gives the text a new number */
    uint32_t saved;                             /* the number of the text that was saved */
};

/* An empty text, without any memory from the heap. */
void text_init(struct text *t);
void text_free(struct text *t);
/* Makes bytes, a block from the heap with room bytes, t's text and frees the old one. It counts as
 * saved, and its history is empty. */
void text_take(struct text *t, char *bytes, uint32_t len, uint32_t room);

/* ---------- places ---------- */

/* The place where a line starts, the first is 0; one after the last counts as the last. */
uint32_t text_line_start(struct text *t, uint32_t line);
/* The end of the line that starts at start, before its LF or CR LF. */
uint32_t text_line_end(const struct text *t, uint32_t start);
/* The line and the column of a place, both from 0. */
void text_where(struct text *t, uint32_t at, uint32_t *line, uint32_t *column);
/* The place in a line that is nearest to a column. */
uint32_t text_at(struct text *t, uint32_t line, uint32_t column);
/* How many columns c takes when it is shown at a column. */
static inline uint32_t text_width(char c, uint32_t column)
{
    return c == '\t' ? TEXT_TAB - column % TEXT_TAB : 1;
}

/* ---------- the caret and the selection ---------- */

/* The ends of the selection; the same place if nothing is selected. */
uint32_t text_from(const struct text *t);
uint32_t text_to(const struct text *t);

enum text_step {
    TEXT_LEFT,                                  /* a character back */
    TEXT_RIGHT,
    TEXT_UP,                                    /* count lines up, in the same column */
    TEXT_DOWN,
    TEXT_LINE_START,
    TEXT_LINE_END,
    TEXT_START,                                 /* of the whole text */
    TEXT_END,
};

/* Moves the caret. With select, what it passes is selected, added to what was; without, nothing
 * is selected any more, and Left and Right go to that end of what was. */
void text_move(struct text *t, enum text_step step, uint32_t count, int select);
/* Puts the caret at a place that text_at returned. */
void text_put_caret(struct text *t, uint32_t at, int select);
void text_select_all(struct text *t);

/* ---------- edits ---------- */

/* Each edit is a step that text_undo takes back, but characters typed one after another are one
 * step, and so are characters deleted one after another in the same direction. */

/* Puts len bytes in the place of the selection, or at the caret, which is after them then. */
int text_insert(struct text *t, const char *bytes, uint32_t len);
/* The same with one character that was typed. */
int text_type(struct text *t, char c);
/* A new line, with the line end that the file has. */
int text_enter(struct text *t);
/* Deletes the selection, or else the character before the caret, or with forward the one after
 * it. It works without memory, too. */
void text_erase(struct text *t, int forward);

/* What was copied, and which line ends the text had that it came from. */
struct clip {
    char *bytes;
    uint32_t len;
    int crlf;
};

/* Copies the selection to *c. If nothing is selected, *c stays as it is. */
int text_copy(const struct text *t, struct clip *c);
/* The same, and deletes it. */
int text_cut(struct text *t, struct clip *c);
/* Inserts *c. From a text with other line ends, they become those of t. */
int text_paste(struct text *t, const struct clip *c);

/* ---------- undo and redo ---------- */

/* The history takes up to TEXT_HISTORY_MAX bytes. When it is full, the oldest steps go. An edit
 * that is larger than that empties it, and so does one that finds no memory for its step or for
 * the text: with a gap the history would give back a wrong text. */

/* Takes back the last step, with the caret and the selection as they were before it, or returns
 * TEXT_ERR_NO_UNDO. It needs no memory. */
int text_undo(struct text *t);
/* Does the step again that was undone last, or returns TEXT_ERR_NO_REDO. The next edit drops all
 * that could be done again. It needs no memory. */
int text_redo(struct text *t);
/* Empties the history, for something else that needs its memory. Returns 1, or 0 if it was empty
 * already. */
int text_forget(struct text *t);

/* The text as it is now has been saved. The next edit starts a new step, so that undoing can stop
 * here. */
void text_mark_saved(struct text *t);
/* Is it another text than the one that was loaded or saved last? Undoing and redoing can lead back
 * to that one; typing the same again does not. Returns 1 or 0. */
int text_changed(const struct text *t);

#endif
