# Widget toolkit

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

`gui/widget.c` draws controls in the theme's colors and handles their mouse and keyboard
input, so an app builds a window from widgets instead of drawing it by hand.
[Components](../design/README.md#components) in the design guidelines describes how each widget
looks; this file describes how they work.

| Widget | Constructor | `value` |
| --- | --- | --- |
| Label | `widget_label(p, wd, x, y, w, text)` | - |
| Button | `widget_button(p, wd, x, y, w, text)` | - |
| Checkbox | `widget_checkbox(p, wd, x, y, text, checked)` | 1 checked, 0 not |
| Radio group | `widget_radio(p, wd, x, y, options, count, selected)` | Index of the chosen option |
| Segmented control | `widget_segmented(p, wd, x, y, options, count, selected)` | Index of the chosen option |
| Slider | `widget_slider(p, wd, x, y, w, min, max, value)` | `min` to `max` |
| Text field | `widget_textfield(p, wd, x, y, w, buf, max_len)` | The caret, 0 to the text's length |
| List | `widget_list(p, wd, x, y, w, rows, items, count, selected)` | Index of the selected item |
| Scrollbar | `widget_scrollbar(p, wd, x, y, h, total, page, value)` | The first line in view, 0 to `total - page` |
| Swatch group | `widget_swatches(p, wd, x, y, colors, count, selected)`, `widget_accent_swatches(p, wd, x, y, selected)` | Index of the chosen color |
| View | `widget_view(p, wd, x, y, w, h, view)` | - |

- **Panels.** A window's widgets live in a `struct widget_panel`, a list in the order they
  were added, which is also the order Tab moves the focus in. The app owns the memory of the
  panel and the widgets, usually as static variables, so the toolkit allocates nothing.
  `widget_panel_init(p, win)` empties a panel and ties it to its window, after `wm_create`;
  the window's `destroy` callback calls it with `NULL`, so that nothing repaints through
  the freed window. Where widgets overlap, the one added last is painted on top and takes
  the mouse.
- **Constructors.** Each fills in a `struct widget` and adds it to the end of the panel,
  enabled, visible and without callbacks. Positions are content coordinates. A width of 0
  or less fits the text; the other sizes come from the design guidelines, as constants in
  `widget.c`. Texts, option and item arrays and color lists are not copied. A radio group,
  segmented control or swatch group without options takes no input, and a slider
  takes any `int` range: its arithmetic, and a scrollbar's, uses a 64-bit product and the
  CPU's 64-by-32-bit `div`, as there is no libgcc.
- **Text fields.** The app owns the text: `buf` holds up to `max_len` characters and the
  NUL, and the field edits it in place, so the app reads the text there. The field keeps
  the caret (`value`) and the first character in view (`scroll`). If the app shortens the
  text in place without `widget_set_text`, the field draws and edits within the text's
  length all the same, and puts the caret right on the next key.
  `widget_set_placeholder` sets what it shows while it is empty.
- **Lists and scrollbars.** A list shows `rows` of its `count` items from `scroll` on.
  With more items than rows it draws a scrollbar inside its right border, from the same
  code as a standalone scrollbar, which `bar_of` describes for both: the track, the first
  line in view, the lines in view and in all. A standalone scrollbar only reports where
  the user scrolled to; the app scrolls its view from `on_change`, and calls `widget_set_lines`
  when the number of lines changes. `widget_set_rect` can make it narrower, as over the
  Terminal's text. With nothing to scroll it takes no input. A list without items has nothing
  to choose, but it takes the focus, so that the keys work once it gets some. A thumb that
  fills its track, as in a list of one row, cannot be dragged, so a list that may overflow
  needs at least 2 rows.
- **Rows.** A list shows an array of texts, or asks the app: `widget_on_row(wd, fn, user)` sets
  a function that fills in a `struct widget_row` for one item, with a 16x16 icon, the text and
  a `detail` of up to 15 characters at the right end, such as a size. The icon and the detail
  are optional. The function runs while the list is drawn, for the rows in view only, so an app
  can keep thousands of items in its own way and format them as they are shown. It must only
  look things up.
- **Long text.** `widget_shorten(out, text, max)` puts `...` in place of the middle of a text
  that is longer than `max` characters. A list does this with the text of a row.
  `widget_compose(out, width, before, name, after)` puts a line together and shortens only the
  name in it, for a message or a question of Files or the Text Editor. Such a line, and the text
  of a list's row, has at most `WIDGET_LINE_MAX` characters, 128, which fill 1024 pixels: in a
  larger [resolution](graphics.md#resolution) a wider window shows no more of a long name.
- **Views.** A view is a border with whole lines of 16 pixels in it that the app draws, such as the
  text in the Text Editor. Its `struct widget_view_class` has three callbacks: `draw` paints the
  lines from `wd->scroll` on, clipped to `widget_view_area` and one pixel to the left of it for a
  caret; `key` gets every key but Shift+Tab, Tab, Enter and Space too, with `KEY_SHIFT` and
  `KEY_CTRL`, and returns 1 for those it uses; and `mouse` gets a press beside the scrollbar and
  the moves until the button is let go, also outside the view. The toolkit has the background, the
  border, the focus and the scrollbar, with the code for a list. The app says how many lines there
  are (`widget_set_lines`) and which should show (`widget_show_line`, `widget_scroll_to`), and
  repaints the view after a change (`widget_repaint`).
- **Swatch groups.** `widget_accent_swatches` shows the accent options of
  `theme_accents`, so `value` indexes that table; `widget_swatches` takes any array of
  `0xRRGGBB` colors.
- **Window callbacks.** A window whose `data` is its panel uses `widget_window_draw`,
  `widget_window_mouse` and `widget_window_key` as its class's callbacks. A window that
  draws more than its widgets, or has its own keys, calls `widget_panel_draw`,
  `widget_panel_mouse` and `widget_panel_key` from its own callbacks instead;
  `widget_panel_key` returns 0 for a key that no widget used.

```c
static struct widget_panel panel;
static struct widget title, dark, accent, name_field, apply;
static char name[16] = "qwerty";

static void apply_clicked(struct widget *wd, void *user)
{
    (void)wd;
    (void)user;
    theme_set_mode(dark.value ? THEME_DARK : THEME_LIGHT);
    theme_set_accent(&theme_accents[accent.value]);
}

static const struct window_class appearance_class = {
    .draw = widget_window_draw,
    .mouse = widget_window_mouse,
    .key = widget_window_key,
};

void appearance_open(void)
{
    struct window *w = wm_create(&appearance_class, "Appearance", 100, 100, 240, 172, &panel);
    if (!w)
        return;
    widget_panel_init(&panel, w);
    widget_label(&panel, &title, 12, 12, 0, "Appearance");
    widget_set_style(&title, WIDGET_HEADING);
    widget_checkbox(&panel, &dark, 12, 36, "Dark theme", 0);
    widget_accent_swatches(&panel, &accent, 12, 64, 0);
    widget_textfield(&panel, &name_field, 12, 100, 216, name, sizeof(name) - 1);
    widget_button(&panel, &apply, 148, 136, 80, "Apply");
    widget_set_style(&apply, WIDGET_PRIMARY);
    widget_on_click(&apply, apply_clicked, NULL);
}
```

- **Callbacks.** `widget_on_click(wd, fn, user)` sets what a button runs when it is
  clicked, with the mouse, Space or Enter. `widget_on_change(wd, fn, user)` sets what runs
  after the user changed the value of any other widget, with `wd->value` already the new
  value: for a text field, after each edit of its text, and for a list, after the
  selection changed, not after a scroll. `widget_on_submit(wd, fn, user)` sets what Enter
  runs in a text field or a list; without it, Enter there runs the primary button. In a list
  a double click on an item runs it too, and `wd->value` is the item: the first press
  selected it. If the items changed in between, the second press selects like a first one.
  Each gets the widget and the `user` pointer given with it. A callback is the last thing an
  input path does, so it may change widgets and hide or destroy its window.
- **Changes from the app.** `widget_set_text`, `widget_set_style` (`WIDGET_HEADING` and
  `WIDGET_MUTED` for labels, `WIDGET_PRIMARY` for the one default button),
  `widget_set_value` (kept in range, without `on_change`; a list scrolls the item into
  view), `widget_set_items`, `widget_set_rect`, `widget_set_placeholder`,
  `widget_set_enabled`, `widget_set_visible` and `widget_focus`, which shows the focus ring
  only if it showed before, so not after a click. `widget_set_items` gives a list other items
  and another count, and keeps the selected one in the row where it was, as far as the items
  allow, so that the view does not jump. `widget_set_rect` moves a widget or changes its size,
  for a window's `resize` callback: a list then shows as many whole rows as fit. On a text
  field, `widget_set_text` copies the text into the buffer, cut
  to `max_len`, and puts the caret at the end; after changing the buffer in place, the app
  passes the buffer itself. A disabled or hidden widget loses the focus, the hover and a
  press, and Tab and the mouse skip it.
- **Repainting.** Every change, from the app or from input, repaints only the widget that
  changed: `wm_invalidate_content` on its bounds, 4 pixels wider on each side for a widget
  that can show the focus ring. `widget_panel_draw(p, damage)` draws the visible widgets
  that overlap the damage, each with the clip narrowed to that area, and reads their colors
  from the theme, so a theme switch needs nothing from the apps.
- **Mouse.** The panel tracks the widget under the pointer and the widget that got the
  press, each with its part there: the option of a radio group, segmented control or
  swatch group, the item of a list, or a scrollbar's thumb or track. A press moves the
  focus to the widget, or clears it on empty space, and shows the widget pressed. Some
  widgets act on the press: a slider's thumb jumps under the pointer and follows it from
  then on, a text field puts its caret in the nearest gap between characters, a list
  selects the item, a scrollbar's track scrolls a page, and its thumb follows the pointer
  from where it was grabbed (`grab`). While the button is held, the widget looks pressed
  only while the pointer is over it, over the same part. The release is a click, toggle
  or choice only over the widget and part that got the press. `WM_MOUSE_CANCEL` ends the
  press without one. When a list scrolls or a scrollbar moves, the hover of that widget
  goes until the next move, because a different item or no thumb is under the pointer
  now. The second press of a double click belongs to the widget that got the first
  (`clicked`): if another one is there by then, such as the button that took the place of a
  question's, the press does nothing. The same goes for a later press at that place that came
  before the screen showed the other one (`unseen`), or the new items of the same list
  (`refilled`). After a first press that missed every widget, the second counts.
- **Questions.** A window whose question appears, or changes while it is open, calls
  `widget_panel_ask` with its safe answer, such as Cancel, so that the question gets an answer
  of its own. The safe answer gets the focus, and takes a press at once. A button that is
  held loses its press, and a press on anything else counts only if it came later than the time of
  a double click (`WM_DOUBLE_CLICK_TICKS`, half a second) after the question was on the screen, and
  after the end of the last press, wherever on the screen that was. Counting clicks would not do,
  because a third quick press counts as a first one. The panel does not see every press, because one
  can be on another window, or ignored because the click before it closed the window that was there.
  Nor does it know when a repaint is over. So it tells the [window manager](window-manager.md) that
  there is a question, with `wm_ask`, and `wm_press_answers` says whether a press can answer it.
  When the question is over, the window calls `widget_panel_ask` with `NULL`, and every press counts
  again.
- **Hover.** A move without a button, or a release, makes the widget under the pointer
  hovered. `WM_MOUSE_LEAVE`, which the window manager sends when the pointer leaves the
  content area or the window is hidden under it, ends the hover; `WM_MOUSE_CANCEL` ends
  the hover and any press.
- **Keyboard.** `widget_panel_key` takes the keys from the [keyboard driver](drivers.md). A
  focused view gets them first, all but Shift+Tab, and so does a focused text field, all but Tab
  and Shift+Tab: it inserts the characters from space to `~` at the caret, up to `max_len`,
  deletes with Backspace and `KEY_DELETE`, moves the caret with
  Left, Right, Home and End, and runs `on_submit` on Enter. Then Tab and Shift+Tab move the
  focus round the widgets that can take it; Space clicks the focused button or toggles the
  focused checkbox; Enter runs the `on_submit` of the focused list, if it has one, or clicks
  the focused button, else the primary button (a disabled one takes Enter and does nothing),
  else acts like Space; the arrows, Home and End step
  through the values of the focused radio group, segmented control, slider, list,
  scrollbar or swatch group, and stop at the ends. The design guidelines'
  [shared rules](../design/README.md#components) list them by widget.
- **Keys that are held down.** What a press does can put the focus on something else, so
  its repeats (`keyboard_repeated`) could act there. Enter and Space therefore act once for each
  press outside a text field or a view, and these two take only the repeats of a key that was
  pressed in them (`key_focus`): Space held on New folder in Files puts no spaces into the name.
  The arrows, Home and End repeat only in the widget that got the press, and not any more after a
  question: a resolution that was chosen with an arrow is not chosen again when Settings goes back
  while the key is still held.
  A repeat that no widget would use is left to the window only if the press was, too (`key_used`):
  Backspace held in the path of Files does not go up a folder once a click has taken the focus
  from the path.
- **Focus ring.** Each panel has one focused widget. Its ring shows once a key has been
  used and while the window has the focus: `draw` checks `wm_focused()`, and a focus change
  repaints the whole window. A click moves the focus but hides the ring until the next key;
  a click between widgets leaves none focused. A list shows the focus with a 2 px border
  instead of the ring, under the same rule. A text field and a view show their border whenever
  they have the focus in the focused window, after a click too, and so does the caret in them.

The System and Welcome windows are columns of labels. The Widgets window
(`apps/widgets.c`), which the start menu and the shell's `widgets` command open, shows
every widget but the view, which the Text Editor has: a text field that takes 40 characters,
more than it shows, and that its submit action empties in place, a list of the twelve months with six rows, an icon and the
number of days in each, a scrollbar on its own and the accent swatches. Its status line shows
the last change, or the month that Enter or a double click opened, and its "Disable controls"
checkbox disables the rest. The [GUI tests](tests.md#gui-tests) drive it.
