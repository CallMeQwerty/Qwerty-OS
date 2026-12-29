# Qwerty OS design guidelines

This is the design system for the Qwerty OS desktop. It records the current look as
named tokens and sets the rules for the theme engine
([#7](https://github.com/CallMeQwerty/Qwerty-OS/issues/7)) in v0.2.0, and for the widget
toolkit ([#8](https://github.com/CallMeQwerty/Qwerty-OS/issues/8)) and the other v0.3.0
desktop work. The current values come from `src/gui/`.

The visual direction is modern and flat.

## Principles

- **Flat fills.** Solid rectangles only: no gradients, shadows, bevels or rounded
  corners. The wallpaper is the one exception: it may be a gradient (see
  [Wallpapers](#wallpapers)).
- **One accent color.** The accent marks the focused window, the selection and the
  default action. Everything else is a neutral grey.
- **Clear focus.** The focused window has an accent title bar and a red close button.
  Every other window is grey. Inside a window, keyboard focus is a 2 px accent ring.
- **Pixel-aligned text.** One 8x16 font, drawn at whole pixels. No scaling, no
  anti-aliasing, no bold.
- **4 px grid.** Sizes, gaps and padding are multiples of 4 px. Exceptions, which are
  not to be rounded to the grid:
  - 1 and 2 px strokes (borders, edges)
  - 2 px insets and gaps, such as the gap inside the focus ring, the scrollbar thumb
    inset and the start menu's rows inside its border
  - offsets that center a glyph or a smaller part inside a grid-sized box, such as the
    title at y = 4, the slider track at y + 6 and list text 2 px below the row top
  - the 18 px panel line height
- **Readable.** Text has at least 4.5:1 contrast against its background. Borders and
  state indicators have at least 3:1 (see [Contrast](#contrast)).
- **Colors come from the theme.** Drawing code reads tokens; it never uses a literal
  color. The wallpapers keep their colors in their own table (see
  [Wallpapers](#wallpapers)).

## Color tokens

Tokens use kebab-case here and snake_case in code: `surface-text` is
`surface_text`. A token named `<x>-text` is the text color drawn on `<x>`.

"Light" is the default theme and "Dark" the dark theme; `src/gui/theme.c` builds both
from these columns. The [Settings window](#settings-window) switches them, and so does the
shell: `theme light|dark`, `accent <name>` with a name from the [accent options](#accent) in
lower case, and `wallpaper <name>` with a name from the [wallpapers](#wallpapers).

### Desktop and windows

| Token | Light | Dark | Used for |
|---|---|---|---|
| `desktop-text` | `#FFFFFF` | `#C8D6E8` | Version label on the wallpaper; the [wallpapers](#wallpapers) have their own colors |
| `frame` | `#181820` | `#8C8C96` | Window border; in the dark theme it outlines windows against the wallpaper |
| `title-active` | `#2D5FA8` | `#2D5FA8` | Title bar of the focused window |
| `title-inactive` | `#696973` | `#3C3C48` | Title bar of other windows |
| `title-text` | `#FFFFFF` | `#FFFFFF` | Window titles and the title-bar button glyphs |
| `danger` | `#C43C2E` | `#C43C2E` | Close button of the focused window, and of any window under the mouse |
| `danger-pressed` | `#9D3025` | `#9D3025` | Close button held down |
| `surface` | `#EEEEF2` | `#23232C` | Window content panel |
| `surface-text` | `#1E1E24` | `#E6E6EC` | Text in panels; the caret; the border of a swatch under the mouse |
| `surface-accent` | `#2D5FA8` | `#96AFD4` | Headings in panels; focus rings and borders, checked and chosen marks, the selected list row, a dragged scrollbar thumb |

### Taskbar

| Token | Light | Dark | Used for |
|---|---|---|---|
| `taskbar` | `#1C1C26` | `#121218` | Taskbar background |
| `taskbar-edge` | `#505060` | `#34343F` | 1 px line on top of the taskbar |
| `taskbar-text` | `#FFFFFF` | `#FFFFFF` | Button labels and the clock |
| `taskbar-text-dim` | `#9696A0` | `#8C8C96` | Labels of minimized windows |
| `taskbar-accent` | `#7FB2FF` | `#7FB2FF` | The start button's "Qwerty OS" label at rest |
| `taskbar-button` | `#40404C` | `#2E2E38` | Button of an open window |
| `taskbar-button-hover` | `#4E4E5C` | `#3A3A46` | Any taskbar button under the mouse, the start button too |
| `taskbar-button-active` | `#3C6EB4` | `#3C6EB4` | Button of the focused window; any taskbar button held down; the start button while its menu is open |
| `taskbar-button-closed` | `#282832` | `#1C1C24` | Button of a minimized window |

### Cursor

| Token | Light | Dark | Used for |
|---|---|---|---|
| `cursor-outline` | `#000000` | `#000000` | Arrow outline |
| `cursor-fill` | `#FFFFFF` | `#FFFFFF` | Arrow fill |

### Terminal palette

The Terminal window uses the 16 VGA colors, so it looks like the text console at
boot. The background is black unless a program sets another one. Both themes use the
same palette.

The terminal looks up a cell's text color (low attribute nibble) and its background
(high nibble) separately. Backgrounds use the classic VGA values. Text uses them too,
except for six colors that are under 4.5:1 on black as classic VGA text: those use
tuned values (see [Pairs fixed in #58](#pairs-fixed-in-58)). "On black" is the
contrast of the text color on the default background.

| # | Name | Text | On black | Background (classic VGA) |
|---|---|---|---|---|
| 0 | black | `#000000` | background | `#000000` |
| 1 | blue | `#5F5FFF` (classic `#0000AA`: 1.58:1) | 4.57:1 | `#0000AA` |
| 2 | green | `#00AA00` | 6.75:1 | `#00AA00` |
| 3 | cyan | `#00AAAA` | 7.33:1 | `#00AAAA` |
| 4 | red | `#EC0000` (classic `#AA0000`: 2.71:1) | 4.57:1 | `#AA0000` |
| 5 | magenta | `#D000D0` (classic `#AA00AA`: 3.29:1) | 4.59:1 | `#AA00AA` |
| 6 | brown | `#B85C00` (classic `#AA5500`: 4.01:1) | 4.57:1 | `#AA5500` |
| 7 | light grey | `#AAAAAA` | 9.04:1 | `#AAAAAA` |
| 8 | dark grey | `#767676` (classic `#555555`: 2.82:1) | 4.62:1 | `#555555` |
| 9 | light blue | `#8888FF` (classic `#5555FF`: 4.13:1) | 7.01:1 | `#5555FF` |
| 10 | light green | `#55FF55` | 15.82:1 | `#55FF55` |
| 11 | light cyan | `#55FFFF` | 17.13:1 | `#55FFFF` |
| 12 | light red | `#FF5555` | 6.68:1 | `#FF5555` |
| 13 | light magenta | `#FF55FF` | 8.00:1 | `#FF55FF` |
| 14 | yellow | `#FFFF55` | 19.69:1 | `#FFFF55` |
| 15 | white | `#FFFFFF` | 21.00:1 | `#FFFFFF` |

### Tokens for widgets (#8)

These are theme fields. `accent`, `accent-hover` and `accent-pressed` are set from the
accent (see [Accent](#accent)) since the theme engine (#7); the others came with the widget
toolkit (#8) and are the same for every accent. The minimize and maximize buttons of the
title bar (#9) use `accent-hover` and `accent-pressed` too, and the start menu (#10) uses
`surface-accent` and `field` for its selected row, like a chosen segment.

| Token | Light | Dark | Used for |
|---|---|---|---|
| `accent` | `#2D5FA8` | `#2D5FA8` | Primary button |
| `accent-hover` | `#3C6EB4` | `#3C6EB4` | Primary button under the mouse |
| `accent-pressed` | `#244C86` | `#244C86` | Primary button held down |
| `accent-text` | `#FFFFFF` | `#FFFFFF` | Text on any accent fill; the check mark on a swatch |
| `control` | `#DCDCE4` | `#34343F` | Secondary button, segment; slider and scrollbar track; inside disabled boxes, text fields, lists and swatches |
| `control-hover` | `#CFCFD9` | `#3E3E4A` | Secondary button or segment under the mouse; list row under the mouse |
| `control-pressed` | `#C2C2CE` | `#484856` | Secondary button or segment held down |
| `control-border` | `#767680` | `#8C8C96` | Border of text fields, checkboxes, radio buttons, lists and swatches; scrollbar thumb |
| `field` | `#FFFFFF` | `#1A1A22` | Inside text fields, checkboxes, radio buttons and lists; check mark; text of the chosen segment and the selected list row |
| `surface-text-muted` | `#5A5A66` | `#A0A0AC` | Muted labels: hints, placeholders; hovered scrollbar thumb |
| `text-disabled` | `#8C8C96` | `#6E6E7A` | Text and marks of disabled controls |

The checked, chosen, selected and focused marks use `surface-accent`: the accent in the
light theme and the lighter accent in the dark one, where the accent itself is too dark
against the dark surface, fields and controls.

### Accent

The accent is one base color. The tokens that carry it are set from it:

| Token | Rule | Default (blue) |
|---|---|---|
| `accent`, `title-active` | The accent | `#2D5FA8` |
| `accent-hover`, `taskbar-button-active` | 8 % toward white; blue keeps its original value | `#3C6EB4` |
| `accent-pressed` | 20 % toward black | `#244C86` |
| `surface-accent` | Light: the accent. Dark: 50 % toward white | `#2D5FA8`, dark `#96AFD4` |

Each channel moves that share of the way and is rounded to the nearest whole value, ties
to even. That gives the values in the table of accent options below.

The logo uses tokens only: a `title-active` keycap with an `accent-hover` top face, a
white Q, and the wordmark in `accent-hover`.

The accent options, which Settings offers as swatches. Red is left out because it means
danger. Each option keeps white text at 4.6:1 or more on `accent` and `accent-hover`.

| Name | `accent` | `accent-hover` | `accent-pressed` | Dark `surface-accent` | White on accent | Accent on light `surface` |
|---|---|---|---|---|---|---|
| Blue | `#2D5FA8` | `#3C6EB4` | `#244C86` | `#96AFD4` | 6.34:1 | 5.48:1 |
| Teal | `#16756F` | `#29807B` | `#125E59` | `#8ABAB7` | 5.51:1 | 4.77:1 |
| Green | `#26703E` | `#377B4D` | `#1E5A32` | `#92B89E` | 6.05:1 | 5.23:1 |
| Purple | `#6A4AA8` | `#7658AF` | `#553B86` | `#B4A4D4` | 6.65:1 | 5.75:1 |
| Orange | `#B04E12` | `#B65C25` | `#8D3E0E` | `#D8A688` | 5.32:1 | 4.60:1 |
| Pink | `#A8336E` | `#AF437A` | `#862958` | `#D499B6` | 6.24:1 | 5.40:1 |

### Wallpapers

The wallpaper fills the desktop above the taskbar. There are six: Settings chooses one from
a list, with a preview, and so does the shell's `wallpaper <name>` command. Horizon, the
first, is the default: the desktop's original gradient. Images come with BMP and JPEG
decoding in v0.7.0.

Each wallpaper has a light and a dark version, and the theme picks one, as it does for
every other color. Fixed colors could not serve both themes: the dark theme's light grey
`frame` outlines the windows only on a wallpaper with a relative luminance of at most
0.055, while the light versions reach 0.15 so that the light theme does not look dim.

| Name | Kind | Light | Dark |
|---|---|---|---|
| Horizon | Gradient | `#102850` to `#3C6EA0` | `#0B1730` to `#1F3D63` |
| Dusk | Gradient | `#1E1A3C` to `#844E74` | `#110E22` to `#3A2338` |
| Lagoon | Gradient | `#0A2A2E` to `#2A6E68` | `#06191B` to `#163C3A` |
| Blueprint | Pattern: 1 px lines every 32 px | `#1F4A7A`, lines `#3A6698` | `#0E1E33`, lines `#1C3556` |
| Pegboard | Pattern: 2 x 2 px dots every 16 px on brown | `#4E3D2C`, dots `#6E5840` | `#221A12`, dots `#3E3124` |
| Slate | Solid | `#3E4A5C` | `#1A2029` |

- **Gradients** are vertical. Each row is a linear blend from the top color to the
  bottom one, which is reached at the top edge of the taskbar. A solid wallpaper is a
  gradient between two equal colors.
- **Patterns** are flat: a background, and a tile of solid rectangles in a detail color
  that repeats from the top left corner of the screen. Tiles are on the 4 px grid and
  strokes are 1 or 2 px, and every rectangle lies inside its tile. Blueprint's 32 x 32
  tile has a line through its middle each way, so the grid is centered, with margins of
  16 and 15 px on every side. Pegboard's 16 x 16 tile has a dot in its middle, at (7, 7).
- **Varied.** No two wallpapers share both a hue and a kind: the two blues are a gradient
  (Horizon) and a grid (Blueprint); Dusk is purple, Lagoon teal, Pegboard brown and Slate
  grey.
- **Calm.** The detail color is a small step from the background, 1.35:1 to 1.54:1, so
  the pattern stays quiet behind the windows. It is decoration and has no contrast
  minimum.
- **Dark enough.** In the light theme the limit is a relative luminance of 0.18, so that
  `desktop-text` keeps 4.5:1 and the light `surface` 3:1; the lightest color used is
  0.15. In the dark theme the limit is 0.055, so that the `frame` keeps 3:1; the lightest
  color used is 0.045.

Contrast on every wallpaper. The label column is `desktop-text` against every wallpaper
color in the label's rows (y 710 to 725, and at the target `desktop-label-bottom` of
28 px, y 708 to 723), across the whole width, so it holds for a version string of any
length. The outline column is the window's outline against both wallpaper colors: the
`surface` in the light theme and the `frame` in the dark theme (see
[Borders and indicators](#borders-and-indicators)).

| Wallpaper | Label, light | Label, dark | Outline, light (`surface`) | Outline, dark (`frame`) |
|---|---|---|---|---|
| Horizon | 5.49:1 | 7.58:1 | 4.62:1 | 3.31:1 |
| Dusk | 6.45:1 | 9.77:1 | 5.46:1 | 4.27:1 |
| Lagoon | 6.11:1 | 8.30:1 | 5.14:1 | 3.62:1 |
| Blueprint | 5.94:1 | 8.41:1 | 5.14:1 | 3.73:1 |
| Pegboard | 6.70:1 | 8.53:1 | 5.79:1 | 3.78:1 |
| Slate | 8.98:1 | 11.10:1 | 7.76:1 | 4.92:1 |

Every pair passes, so the label stays `desktop-text` on every wallpaper. A new wallpaper
that cannot stay dark enough would need its own label color.

## Contrast

Targets follow WCAG 2.2 level AA: 4.5:1 for text (success criterion 1.4.3) and 3:1
for borders and state indicators (1.4.11). The 8x16 font never counts as large text,
so 4.5:1 applies to all text. Ratios use the WCAG relative luminance formula.

### Text

| Pair | Light | Dark |
|---|---|---|
| `title-text` on `title-active` (title and button glyphs of the focused window) | 6.34:1 | 6.34:1 |
| `title-text` on `title-inactive` (title and button glyphs of other windows) | 5.43:1 | 10.87:1 |
| `title-text` on `danger` (close glyph: focused window, or under the mouse) | 5.21:1 | 5.21:1 |
| `title-text` on `danger-pressed` (close glyph held down) | 7.28:1 | 7.28:1 |
| `title-text` on `accent-hover` (minimize or maximize glyph under the mouse) | 5.15:1 | 5.15:1 |
| `title-text` on `accent-pressed` (minimize or maximize glyph held down) | 8.56:1 | 8.56:1 |
| `surface-text` on `surface` | 14.33:1 | 12.53:1 |
| `surface-accent` on `surface` | 5.48:1 | 6.96:1 |
| `desktop-text` on the wallpaper behind it (worst row of the worst [wallpaper](#wallpapers), Horizon) | 5.49:1 | 7.58:1 |
| `taskbar-accent` on `taskbar` (start button at rest) | 7.81:1 | 8.63:1 |
| `taskbar-text` on `taskbar` (clock) | 16.89:1 | 18.66:1 |
| `taskbar-text` on `taskbar-button-active` (focused window; any taskbar button while pressed; start button with the menu open) | 5.15:1 | 5.15:1 |
| `taskbar-text` on `taskbar-button` | 10.22:1 | 13.43:1 |
| `taskbar-text` on `taskbar-button-hover` (any hovered taskbar button, minimized ones and the start button included) | 8.18:1 | 11.21:1 |
| `taskbar-text-dim` on `taskbar-button-closed` (minimized window, not hovered) | 4.98:1 | 5.08:1 |
| `accent-text` on `accent-hover` (the keycap's Q) | 5.15:1 | 5.15:1 |
| `surface-text` on `surface` (start menu row and its icon) | 14.33:1 | 12.53:1 |
| `field` on `surface-accent` (selected start menu row and its icon) | 6.34:1 | 7.72:1 |
| Terminal: light grey on black (default) | 9.04:1 | 9.04:1 |
| Terminal: light cyan on black (boot banner) | 17.13:1 | 17.13:1 |
| Terminal: white on red (panic screen) | 7.75:1 | 7.75:1 |
| Terminal: any text color but black, on black | 4.57:1 or more | 4.57:1 or more |
| `surface-text` on `field` (text fields and lists) | 16.58:1 | 13.91:1 |
| `surface-text-muted` on `field` (placeholders) | 6.80:1 | 6.68:1 |

The widgets' own pairs are in [Widgets](#widgets) below.

The title-bar rows with an accent token are for blue. With the other accents, white keeps
4.62:1 or more on `accent-hover` (orange is the lowest) and 7.43:1 or more on
`accent-pressed`. The same holds for the taskbar's `taskbar-button-active` and the keycap's
Q, and the selected start menu row keeps 5.32:1 (orange, light theme) or more.

`text-disabled` is below 4.5:1 on purpose (2.88:1 on light `surface`). WCAG exempts
disabled controls, and the low contrast is what marks them as disabled.

Two labels change color with the button state, because they would fail on the hover
and pressed fills:

- A minimized window's label is `taskbar-text-dim` only at rest. On
  `taskbar-button-hover` it would be 2.79:1 (light) and 3.37:1 (dark), and on
  `taskbar-button-active` 1.76:1 and 1.55:1, so it switches to `taskbar-text` while hovered
  or pressed.
- The start button's label is `taskbar-accent` only at rest. On
  `taskbar-button-active` it would be 2.38:1, so it switches to `taskbar-text` while
  hovered, pressed or open.

### Widgets

Every text and state pair of the widgets (#8), as they draw them. Text needs 4.5:1, the
border of a box and every mark that shows a state (checked, chosen, focused, the slider's
value) 3:1.

| Widget and state | Pair | Light | Dark |
|---|---|---|---|
| Label | `surface-text` on `surface` | 14.33:1 | 12.53:1 |
| Heading label | `surface-accent` on `surface` | 5.48:1 | 6.96:1 |
| Muted label | `surface-text-muted` on `surface` | 5.87:1 | 6.02:1 |
| Primary button at rest | `accent-text` on `accent` | 6.34:1 | 6.34:1 |
| Primary button hovered | `accent-text` on `accent-hover` | 5.15:1 | 5.15:1 |
| Primary button pressed | `accent-text` on `accent-pressed` | 8.56:1 | 8.56:1 |
| Secondary button, segment at rest | `surface-text` on `control` | 12.16:1 | 9.89:1 |
| Secondary button, segment hovered | `surface-text` on `control-hover` | 10.72:1 | 8.48:1 |
| Secondary button, segment pressed | `surface-text` on `control-pressed` | 9.40:1 | 7.23:1 |
| Chosen segment | `field` on `surface-accent` | 6.34:1 | 7.72:1 |
| Chosen segment against the others | `surface-accent` against `control` | 4.65:1 | 5.49:1 |
| Checkbox, radio button at rest: border | `control-border` against `field` / `surface` | 4.49:1 / 3.88:1 | 5.19:1 / 4.68:1 |
| Hovered or pressed box, chosen radio button: border | `surface-accent` against `field` / `surface` | 6.34:1 / 5.48:1 | 7.72:1 / 6.96:1 |
| Checked box | `surface-accent` against `surface` | 5.48:1 | 6.96:1 |
| Check mark | `field` on `surface-accent` | 6.34:1 | 7.72:1 |
| Radio dot | `surface-accent` on `field` | 6.34:1 | 7.72:1 |
| Slider thumb and fill | `surface-accent` against `surface` | 5.48:1 | 6.96:1 |
| Slider fill on its track | `surface-accent` on `control` | 4.65:1 | 5.49:1 |
| Focus ring | `surface-accent` against `surface` | 5.48:1 | 6.96:1 |
| Text field, list: text | `surface-text` on `field` | 16.58:1 | 13.91:1 |
| Text field: placeholder | `surface-text-muted` on `field` | 6.80:1 | 6.68:1 |
| Text field: caret | `surface-text` against `field` | 16.58:1 | 13.91:1 |
| Text field, list at rest: border | `control-border` against `field` / `surface` | 4.49:1 / 3.88:1 | 5.19:1 / 4.68:1 |
| Focused text field or list: border | `surface-accent` against `field` / `surface` | 6.34:1 / 5.48:1 | 7.72:1 / 6.96:1 |
| List row under the mouse | `surface-text` on `control-hover` | 10.72:1 | 8.48:1 |
| Selected list row | `field` on `surface-accent` | 6.34:1 | 7.72:1 |
| Selected row against the others, plain / under the mouse | `surface-accent` against `field` / `control-hover` | 6.34:1 / 4.10:1 | 7.72:1 / 4.71:1 |
| Scrollbar thumb | `control-border` on `control` | 3.30:1 | 3.69:1 |
| Scrollbar thumb under the mouse | `surface-text-muted` on `control` | 4.99:1 | 4.75:1 |
| Scrollbar thumb dragged | `surface-accent` on `control` | 4.65:1 | 5.49:1 |
| Swatch: border | `control-border` against `surface` | 3.88:1 | 4.68:1 |
| Swatch under the mouse or held: border | `surface-text` against `surface` | 14.33:1 | 12.53:1 |
| Swatch check mark | `accent-text` on the swatch's accent | 5.32:1 or more | 5.32:1 or more |
| Any disabled text or mark | `text-disabled` on `surface` / `control` | 2.88:1 / 2.44:1 | 3.10:1 / 2.44:1 |

The rows with an accent token are for blue. Every accent passes. The lowest values across
the six are below: orange in the light theme, and pink in the dark one, except the two
`accent-text` rows, where orange is the lowest in both.

| Pair | Light | Dark |
|---|---|---|
| `surface-accent` against `surface` (headings, rings, borders, checked marks) | 4.60:1 | 6.70:1 |
| `field` on `surface-accent` (check mark, chosen segment, selected row) | 5.32:1 | 7.43:1 |
| `surface-accent` on `control` (chosen segment, slider fill, dragged thumb) | 3.90:1 | 5.28:1 |
| `surface-accent` against `control-hover` (selected row next to a hovered one) | 3.44:1 | 4.53:1 |
| `accent-text` on `accent-hover` (primary button hovered) | 4.62:1 | 4.62:1 |
| `accent-text` on `accent` (primary button, swatch check mark) | 5.32:1 | 5.32:1 |

The chosen segment was planned as `accent` with `accent-text`. In the dark theme `accent`
stands out from the other segments (`control`) only 1.94:1, so it uses `surface-accent`
with `field` text instead, like a checked box. In the light theme the two are the same
colors: the accent with white text. The selected list row was planned as `accent` too, and
uses `surface-accent` with `field` for the same reason: against the dark `field`, `accent`
is only 2.60:1 (purple) to 3.25:1 (orange).

A swatch's own color does not reach 3:1 against the dark `surface` (2.34:1 for purple to
2.93:1 for orange), so every swatch has a 1 px `control-border` border, which does. In the
light theme the accents reach 4.60:1 on their own, and the border keeps both themes alike.

Disabled controls are exempt, as above. These fills do not reach 3:1 against what is around
them and do not need to, because something else shows the control and its state:

- `control` against `surface` (1.18:1 light, 1.27:1 dark): a secondary button and an
  unchosen segment are shown by their text. The slider's value is shown by its thumb and
  fill, and as text next to it (see [Slider](#slider)), not by the rest of its track. A
  scrollbar's track is shown by its thumb, which reaches 3.30:1 on the track and 3.88:1
  against the panel.
- `accent` against the dark `surface` (2.46:1): a primary button is shown by its text.
- The hover and pressed fills against the rest fill (`control-hover` against `control`:
  1.13:1 light, 1.17:1 dark, and against `field` in a list: 1.55:1 and 1.64:1): they follow
  the mouse and add to what the text shows. Each keeps its text above 4.5:1.

### Borders and indicators

| Pair | Light | Dark |
|---|---|---|
| `control-border` against `surface` | 3.88:1 | 4.68:1 |
| `control-border` against `field` | 4.49:1 | 5.19:1 |
| Scrollbar thumb (`control-border`) on its track (`control`) | 3.30:1 | 3.69:1 |
| Hovered thumb (`surface-text-muted`) on its track (`control`) | 4.99:1 | 4.75:1 |
| Focus ring, checked box, slider, selected start menu row (`surface-accent`) against `surface` | 5.48:1 | 6.96:1 |
| Start button with its menu open (`taskbar-button-active`) against `taskbar` | 3.28:1 | 3.63:1 |
| Slider fill (`surface-accent`) on its track (`control`) | 4.65:1 | 5.49:1 |
| Check mark (`field`) on `surface-accent` | 6.34:1 | 7.72:1 |
| Window and start menu outline against Horizon, top / bottom color; the other [wallpapers](#wallpapers) keep more | 12.59:1 / 4.62:1 (`surface`) | 5.35:1 / 3.31:1 (`frame`) |

The hover and pressed fills of the title-bar buttons are feedback under the pointer, not a
state the user has to find, so they are not held to 3:1. They differ from the title bar
mostly in hue: by luminance, `accent-hover` is 1.23:1 against `title-active` and 1.05:1
against light `title-inactive`, and `danger` 1.04:1 against light `title-inactive`; across
the accents the fills range from 1.01:1 (pink hover on light `title-inactive`) to 2.35:1
(orange hover on dark `title-inactive`). The glyph on them stays above 4.5:1 in every
state. The same holds for the focused window's close button at rest: with the orange
accent, `danger` is 1.02:1 against `title-active`, and its x 5.21:1.

With the other accents, the start button keeps 3.04:1 (purple, light theme) or more against
the taskbar while its menu is open. Its hover fill, `taskbar-button-hover`, is 2.07:1
(light) and 1.66:1 (dark) against `taskbar`: feedback under the pointer, like the
title-bar buttons, while the label's change from `taskbar-accent` to `taskbar-text` shows
it too. The keycap is the logo, which needs no contrast: its square is 2.67:1 against the
light `taskbar` and drops to 1.23:1 on `taskbar-button-active`, while the Q on the top face
keeps 5.15:1.

In the light theme the dark frame blends into the top of Horizon (1.21:1), but the light
surface carries the window's shape. The dark surface does not (1.14:1 against Horizon's
top color), so the dark theme uses a light grey frame. A darker grey such as `#5A5A66`
would fall to 1.62:1 against Horizon's bottom color.

### Pairs fixed in #58

Three text pairs were below 4.5:1 until #58. Every text pair above now passes in both
themes.

1. **Close glyph of other windows, 3.33:1.** Their close button had its own grey fill
   (`#8C8C96` in the light theme). It is now flat: no fill, so the glyph sits on
   `title-inactive` at 5.43:1. On hover (#8) it fills with `danger`, as on the
   focused window. The dark theme looked flat already, because its fill was the
   title bar color.
2. **`desktop-text` on the wallpaper, 3.18:1.** The label sits on the lightest part of
   the gradient (`#3B6C9E`). It was `#AAC8EB` and is now `#FFFFFF`: 5.49:1.
3. **Six terminal colors on black.** Blue, red, magenta, brown, dark grey and light
   blue were under 4.5:1 as text on the default black background. Text now uses the
   tuned values in the [Terminal palette](#terminal-palette), which lift them to
   4.5:1 or more. Backgrounds, which the `color` command lets anyone set, keep the
   classic values: as backgrounds the tuned values would make common pairs worse
   (light grey on blue would drop from 5.72:1 to 1.98:1, and yellow on red from
   7.27:1 to 4.31:1). Tuning the text has a cost too: 18 pairs that passed before now
   fall below 4.5:1, each a tuned color as text on a lighter background (blue on light
   grey drops from 5.72:1 to 1.98:1, blue on yellow from 12.46:1 to 4.31:1). Tuning
   the backgrounds as well loses the same 18 pairs, while text on the default black
   background, by far the most common case, now always passes. The panic screen (white
   on classic red) stays at 7.75:1. Settings could offer "Classic VGA colors" as an
   option later.

## Typography

- **Font.** The 8x16 VGA ROM font (code page 437), copied from the VGA adapter at boot
  before the switch to graphics. It is the only font: one size, one weight.
- **Placement.** Text is drawn at whole pixels. A string is 8 px per character wide
  and 16 px high. Only the glyph pixels are drawn, so whatever is behind the text
  shows through around them. The terminal is the exception: it paints each cell's
  background.
- **Line height.** 18 px in panels (16 px glyph and 2 px leading). 16 px in the
  terminal, where cells touch as in VGA text mode: 80 x 25 cells, 640 x 400 px.
- **Title bars.** The title starts 8 px inside the frame (x = 10) and is centered
  on the 24 px title bar height (y = 4). It is clipped 4 px before the first title-bar
  button. A window that is busy for more than half a second says with what after a colon:
  "Terminal: cp". Its taskbar button keeps the title alone.
- **Buttons.** Labels are centered vertically: (height - 16) / 2, which is 4 px on a
  24 px button. Taskbar labels are left-aligned 12 px in; widget buttons center the
  label.
- **Terminal caret.** An 8 x 2 px underline on rows 13 and 14 of the cell, like the
  VGA cursor, in the cell's text color.
- **Wording.** Sentence case for titles, labels and buttons: "Mouse speed", not
  "Mouse Speed". Window titles are short nouns: "Terminal", "Settings".
- **Length.** A title has room for (frame width - 76) / 8 characters, or
  (frame width - 56) / 8 on a window without a maximize button; the rest is clipped. A
  taskbar button clips the title 12 px before its right edge: 12 characters at the full
  120 px, 5 at the narrowest 64 px. Names that users give, such as those of files, can be
  longer than any room for them. Such a name gets `...` in place of its middle, so that its
  start and its end, with the extension, still show: in the rows of a [list](#list), and in a
  message, where only the name is shortened and the words around it stay whole. Nothing else
  truncates text: keep titles and labels short enough to fit.

## Icons

- **Bitmaps.** Small icons are 1-bit bitmaps on the pixel grid, like the mouse cursor
  in `src/gui/gfx.c`: each pixel is on or off, and an icon with several colors is one
  bitmap per color. Colors come from tokens. No vector shapes, smooth diagonals or
  anti-aliasing.
- **Drawing.** `gfx_bitmap` draws a 1-bit bitmap in one color (#8); the check mark uses
  it. The cursor is drawn straight onto the screen, not into the back buffer, so it keeps
  its own drawing code.
- **Keycap** (start button). 16 x 16: a `title-active` square, a 12 x 11
  `accent-hover` top face at (2, 1), and a 6 x 7 `accent-text` (white) Q at (5, 3).
- **App icons** (start menu). 16 x 16 bitmaps with 1 px strokes, drawn in the row's text
  color: `surface-text`, or `field` on the selected row. Terminal is a window with a
  2 px title bar and a `>_` prompt; System a chip with three pins on each side; Welcome a
  speech bubble with an i; Widgets three sliders with their thumbs at different places;
  Settings a gear with eight teeth and a round hole; Files a folder with a tab at the top left;
  Text Editor a sheet with lines of text and a pencil across its right side.
  They are in `src/gui/icons.c`, with the keycap.
- **List icons.** The same kind of bitmap, 16 x 16, in the row's text color: the folder of the
  Files app for a folder, and a page with a folded corner and three lines of text for a file.
- **Title-bar glyphs.** In `title-text`, in an 8 x 8 box centered on the 16 x 16 button,
  the size of the font's x: minimize is an 8 x 2 bar along the bottom; maximize is an
  8 x 8 window with a 2 px top and 1 px sides and bottom; restore is two 6 x 6 windows of
  the same kind, the front one at the bottom left and the back one 2 px right and 2 px up.
  The close glyph is the font's x.
- **Check mark** (checkbox, selected swatch). 10 x 7 with 2 px strokes, drawn at (3, 4)
  in a 16 x 16 checkbox in `field`, and at (7, 8) on a 24 x 24 swatch in `accent-text`.

## Metrics and anatomy

![Anatomy of a window, the taskbar, the clock and the mouse cursor, with sizes in pixels](assets/anatomy.svg)

### Window

| Token | Value | Notes |
|---|---|---|
| `border` | 2 px | Frame on all four sides, in `frame` |
| `title-h` | 24 px | Title bar height, top border included; the fill is 22 px |
| `title-pad` | 8 px | Title text inset from the inner edge of the frame |
| `close-size` | 16 px | Square title-bar buttons, centered on the title bar height |
| `close-margin` | 4 px | Gap between the title-bar buttons, and between the close button and the right border |
| `content-pad` | 10 px | Text inset in panels |
| `line-h` | 18 px | Line height in panels |

A window is `content width + 2 x border` wide and
`content height + title-h + border` high. The content panel starts at
(`border`, `title-h`) inside the frame.

The title bar ends in three buttons, right to left: close, maximize and minimize, each
`close-size` square and `close-margin` apart. A window that cannot be resized, such as the
Terminal with its fixed 80 x 25 grid, has no maximize button.

The first screen has two windows: the Terminal, which has the focus, and Welcome to its
right, both with their top edge at y = 40. System opens right below Welcome, in line with
its left edge, and covers neither.

These sizes belong to the window manager, not to the theme:

| Size | Value | Notes |
|---|---|---|
| Resize band | 4 px | From a resizable window's outer edge: the border and 2 px inside it |
| Resize corner | 12 px | Along either edge from a corner, the band resizes both edges |
| Smallest content | 160 x 64 px | Unless the window sets a larger minimum; room for the buttons and an 11-character title |
| Maximized frame | 1024 x 736 px | The desktop above the taskbar; the screen's width and its height less 32 px in another resolution |
| Double click | 0.5 s, 4 px | Two presses on the same title bar, or in the same window's content, at most this far apart |

### Taskbar and desktop

| Token | Value | Notes |
|---|---|---|
| `taskbar-h` | 32 px | Full screen width at the bottom; 1 px `taskbar-edge` on top |
| `start-button-x` | 4 px | Left edge of the [start button](#start-button), and of the start menu |
| `start-button-w` | 112 px | Start button width |
| `start-button-pad` | 8 px | Keycap inset in the start button, and the gap between the keycap and the label: keycap at x = 12, label at x = 36 |
| `taskbar-button-x` | 124 px | Left edge of the first window button, 8 px after the start button |
| `taskbar-button-w` | 120 px | Window button width, while they all fit |
| `taskbar-button-min-w` | 64 px | The narrowest a window button gets |
| `taskbar-button-gap` | 8 px | Gap between window buttons, and before the clock area |
| `taskbar-button-inset` | 4 px | Space above and below a button, which makes it 24 px high; the start menu's gap above the taskbar |
| `taskbar-button-pad` | 12 px | Label inset in a window button, on both sides |
| `start-menu-w` | 160 px | [Start menu](#start-menu) width |
| `start-menu-row-h` | 24 px | Height of a start menu row |
| `clock-w` | 84 px | Clock area at the right end, for the 24-hour `HH:MM:SS`; the 12-hour clock's area is 3 characters (24 px) wider, to the left |
| `clock-pad` | 6 px | Clock text inset; the time then ends 14 px from the edge in both formats |
| `desktop-label-margin` | 12 px | Version label inset from the right edge |
| `desktop-label-bottom` | 26 px | Version label top, measured up from the taskbar |

The wallpaper fills the 736 px above the taskbar; see [Wallpapers](#wallpapers).

The window buttons share the room from x = 124 to 8 px before the clock area, x = 932
(x = 908 with the 12-hour clock): six fit at 120 px. With more windows they get narrower,
all the same width, rounded down to the 4 px grid: seven are 108 px (104 px with the 12-hour
clock), eleven 64 px. Eleven is as many as fit at the narrowest, with either clock; the
windows after the first eleven, oldest first, have no button until some close, and open from
the start menu. That keeps the buttons off the clock at any number of windows.

The clock shows the time in one of two formats, which [Settings](#settings-window) and the
shell's `clock 12|24` command choose; the System window's clock line follows the same
format:

| Format | Example | Characters |
|---|---|---|
| 24-hour (default) | `14:05:09` | 8 |
| 12-hour | ` 2:05:09 PM`; midnight is `12:00:00 AM`, noon `12:00:00 PM` | 11: a one-digit hour is padded with a space, so the width stays the same all day |

The cursor is a 12 x 19 arrow with its hot spot at the tip (0, 0). It is drawn
straight onto the screen, above everything else.

### Off-grid values

Some current values are not on the 4 px grid. Fixing them moves pixels, so the theme
engine (#7) leaves them as they are. The v0.3.0 mockup below uses the targets.

| Value | Now | Target |
|---|---|---|
| `content-pad` | 10 px | 12 px |
| Clock text | 6 px into an 84 px area | Right-aligned, 12 px from the edge |
| `desktop-label-bottom` | 26 px (10 px gap under the text) | 28 px (12 px gap) |

## States

### Windows

| State | Title bar | Close button | Keyboard input |
|---|---|---|---|
| Focused (top of the stack) | `title-active` | `danger` | Goes to this window |
| Inactive | `title-inactive` | Flat: no fill, the glyph on `title-inactive` | None |
| Minimized | Not drawn; its taskbar button stays | - | None |
| Closed | Not drawn | - | None |

Clicking anywhere on a window raises and focuses it. Only one window is focused at a
time. A maximized window fills the desktop above the taskbar, shows the restore glyph
instead of maximize, and cannot be dragged or resized; the restore button or a double
click on its title bar puts it back. Minimize and maximize are flat in every window at
rest.

### Taskbar buttons

| Window | Background | Label | Click |
|---|---|---|---|
| Focused | `taskbar-button-active` | `taskbar-text` | Minimizes the window |
| Open, not focused | `taskbar-button` | `taskbar-text` | Raises and focuses it |
| Minimized | `taskbar-button-closed` | `taskbar-text-dim`; `taskbar-text` while hovered or pressed | Shows it again, and focuses it |
| Closed | No button | - | - |

A closed app leaves the taskbar and opens again from the [start menu](#start-menu). The
Terminal, whose close button only hides it so that the panic screen can use it, leaves the
taskbar too. The buttons are in the order the windows opened, so an app opened again gets
its button at the end. A button acts when the left button goes up over it, like every
other button.

### Hover and pressed

The title-bar buttons, the widgets, the taskbar and the start menu have these states.

| Element | Hover | Pressed |
|---|---|---|
| Primary button | `accent-hover` | `accent-pressed` |
| Secondary button | `control-hover` | `control-pressed` |
| Segment, not the chosen one | `control-hover` | `control-pressed` |
| Checkbox, radio button | Border `surface-accent` | Border `surface-accent` |
| Swatch | Border `surface-text` | Border `surface-text` |
| List row | `control-hover` | Selects the row |
| Scrollbar thumb | `surface-text-muted` | `surface-accent` while dragged |
| Close button | `danger`, also on inactive windows | `danger-pressed` |
| Minimize and maximize buttons | `accent-hover`, also on inactive windows | `accent-pressed` |
| Taskbar button, open or minimized; the focused window's does not change | `taskbar-button-hover`, label `taskbar-text` | `taskbar-button-active`, label `taskbar-text` |
| Start button | `taskbar-button-hover`, label `taskbar-text` | `taskbar-button-active`, label `taskbar-text`; also while the menu is open |
| Start menu row | Selected: `surface-accent`, name and icon `field` | No change; launches on release |

- States change color only, never size or position.
- Pressed lasts while the button is held and the pointer is over the control; moved off,
  it shows the control at rest. The action runs on release, and only if the pointer is
  still over the control (for a radio group, a segmented control or a swatch group, over
  the same option).
- A press acts at once where it moves something: it selects a list row, puts a text
  field's caret under the pointer, moves a slider's thumb there, and pages a scrollbar.
  A dragged thumb stays `surface-accent` until the release, wherever the pointer goes.
- A press within half a second after a click at the same place does nothing if the click put
  something else there: it closed or maximized a window, or opened the start menu or an app. Nor
  does a later one that came before the screen showed that.
- Clicks and keys count by when they came, in that order, not by when the desktop gets to them. So
  a slow computer or a long repaint changes nothing about what they do. A question takes
  every answer but the safe one, such as Cancel, only half a second after it came into view: after
  it was painted, and after a window or a menu that could cover it went away.
- Disabled controls ignore hover and press.
- Hover shows while the pointer is over the control with no button held, and after a
  release over it. It ends when the pointer leaves the control or its window, when the
  window is minimized, or when the start menu opens, which takes the mouse until it closes.

## Components

The widget toolkit (#8) has the label, button, checkbox, radio group, segmented control,
slider, text field, list, scrollbar and swatch group, and a view for text. The Widgets app,
from the start menu or the shell's `widgets` command, opens a window with every widget but the
view, and its "Disable controls" checkbox shows them disabled.
[Architecture](../architecture/widgets.md) describes the API.

Shared rules:

- **Focus ring.** 2 px of `surface-accent`, 2 px outside the control's bounds. Leave
  4 px free around every focusable control. Text fields, lists and views show focus with
  their border instead. The ring shows once a key has been pressed in the window, whether a
  control or the window itself uses it, and while the window has the focus. A click moves the
  focus to the control but hides the ring until the next key; a click between controls
  leaves none focused. Text fields and views are the exception: their border and caret show as
  soon as they have the focus, after a click too, because the caret shows where typing goes.
- **Disabled.** `control` background where the control has one, `text-disabled` text and
  marks, no hover, press or focus.
- **Spacing.** 4 px between a label and the control below it, 8 px between related
  controls, 16 px between groups, 12 px from the panel edge.
- **Keyboard.** Tab moves the focus to the next control that can take it, in the order
  the app added them, and round to the first; Shift+Tab goes back. Labels and disabled or
  hidden controls are skipped. Space clicks the focused button or toggles the focused
  checkbox. Enter clicks the focused button; anywhere else it clicks the window's primary
  button, its default action, and in a window without one it acts like Space. While the
  primary button is disabled, Enter outside other buttons does nothing. A text field
  takes the characters, Space among them, and Enter if it has a submit action. So does a
  list that opens its items: Enter opens the selected one. Holding Enter or Space down acts
  once, so that it cannot answer what comes next. The
  arrows, Home and End change the focused radio group, segmented control, slider, list,
  scrollbar or swatch group, or move a text field's caret.

### Label

- **Use.** A line of text in a panel: a heading, a value that changes, a hint.
- **Size.** 16 px high. As wide as its text, or as wide as the app says, which a label
  whose text changes needs so that a longer old text is repainted.
- **Styles.** Normal `surface-text`; heading `surface-accent`; muted
  `surface-text-muted`; disabled `text-disabled`.
- **Keyboard.** None: a label never takes the focus.

### Button

- **Size.** 24 px high, at least 80 px wide, width a multiple of 4. Without a width it
  is its text plus 12 px on each side, rounded up to 4 px, and at least 80 px.
- **Padding.** 12 px left and right; the label is centered.
- **Variants.** Primary: `accent` with `accent-text`, for the default action (Enter);
  at most one per window. Secondary: `control` with `surface-text`.
- **What cannot be undone.** A button that destroys something is never the primary one. It
  asks first, in the window, and names what will go. The question has no primary button, and
  its Cancel has the focus, so that Enter does no harm (see [Files window](#files-window)).
- **States.** As in [Hover and pressed](#hover-and-pressed); focused adds the focus ring
  around the button. Disabled: `control` with `text-disabled`, for both variants.
- **Keyboard.** Space and Enter click it.

### Checkbox

- **Size.** 16 x 16 box. The label starts 8 px to the right, on the same top line.
  Stacked checkboxes are 24 px apart. The box and the label both take the click.
- **Unchecked.** `field` with a 1 px `control-border`.
- **Checked.** `surface-accent` fill with the 2 px check mark in `field`.
- **Hover and pressed.** The border of an unchecked box turns `surface-accent`. The
  click toggles the box on release.
- **Focused.** The focus ring goes around the box and the label.
- **Disabled.** Unchecked: `control` with a 1 px `text-disabled` border. Checked:
  `text-disabled` fill with the check mark in `field`.
- **Keyboard.** Space toggles it.

### Radio group

- **Use.** One choice out of a few options, in a column, when the choice needs more room
  than a segmented control or reads better as a list.
- **Size.** Each option is a 16 x 16 box with its label 8 px to the right; options are
  24 px apart. The box is square, like every shape here: no circles.
- **Colors.** Box `field` with a 1 px `control-border`. The chosen option has a
  `surface-accent` border and an 8 x 8 `surface-accent` dot in the middle.
- **Hover and pressed.** The border of the option under the pointer turns
  `surface-accent`. The option is chosen on release.
- **Focused.** One focus ring, around the chosen option's box and label.
- **Disabled.** Boxes `control` with a `text-disabled` border; the dot `text-disabled`.
- **Keyboard.** Up and Left choose the option above, Down and Right the one below, Home
  and End the first and the last. The choice stops at the ends.

### Segmented control

- **Use.** A choice of two to four options that applies at once, such as the theme. It
  chooses; it does not run an action, so it does not count as a primary button.
- **Size.** 24 px high. Segments are as wide as the widest label plus 12 px on each side,
  rounded up to 4 px, at least 80 px, all the same width, and touch, with no gap.
- **Colors.** The chosen segment `surface-accent` with `field` text: the accent with
  white text in the light theme, and the lighter accent with dark text in the dark theme
  (see [Widgets](#widgets) for why). The others `control` with `surface-text`.
- **Hover and pressed.** An unchosen segment under the mouse is `control-hover`, and
  `control-pressed` while held; it is chosen on release. The chosen segment does not
  change.
- **Focused.** One focus ring around the whole control.
- **Disabled.** `control` with `text-disabled`; the chosen segment `text-disabled` with
  `field` text.
- **Keyboard.** Left and Right move the choice, Home and End go to the first and the
  last. Up and Down are left to the window.

### Slider

- **Size.** 16 px high, at least 96 px wide. The track is 4 px high, at y + 6.
  The thumb is 8 x 16; its left edge goes from the slider's left edge at the lowest value
  to 8 px before its right edge at the highest.
- **Colors.** Track `control`; the filled part left of the thumb and the thumb itself
  in `surface-accent`.
- **States.** No hover color: the thumb is already the strongest color in the control.
  A press on the track moves the thumb's middle under the pointer, and the thumb follows
  the pointer until the button goes up, also beyond the ends. Focused adds the focus ring
  around the thumb. Disabled: fill and thumb in `text-disabled`.
- **Keyboard.** Left and Down step down by one, Right and Up step up, Home and End jump
  to the ends.
- **Value.** A slider always shows its value as text, in a label next to it. The track
  is only 1.18:1 (light) and 1.27:1 (dark) against the panel, so where the value sits in
  the range must not depend on seeing the track's far end.

### Text field

- **Use.** One line of text that the user types, such as a name. The app owns the text
  and sets how many characters it may have.
- **Size.** 24 px high; the width comes from the layout. It shows (width - 16) / 8 whole
  characters; longer text scrolls sideways, as little as it takes to keep the caret in
  view, and leaves no room empty after the text while some of it is out of view.
- **Padding.** Text 8 px from the left edge and 4 px from the top.
- **Colors.** `field` background, 1 px `control-border`, `surface-text`; while it is
  empty, the placeholder in `surface-text-muted`.
- **Focused.** The border becomes 2 px of `surface-accent`, drawn inward so the text
  does not move, and the caret shows: a 1 x 16 px bar in `surface-text`, in the last
  pixel column before the character after it, which the font leaves empty. Both show as
  soon as the field has the focus, after a click too. The caret does not blink.
- **Mouse.** A press puts the caret in the gap between characters nearest to the
  pointer. No hover color: the field already looks like a place to type.
- **Disabled.** `control` background, 1 px `text-disabled` border, text and placeholder
  in `text-disabled`, no caret.
- **Keyboard.** Characters go in at the caret; a full field drops them. Backspace
  deletes the character before the caret, Delete the one after it. Left and Right move
  the caret one character, Home and End to the start and the end. Enter runs the field's
  submit action, or the window's primary button if it has none. Tab moves on; Up and
  Down are left to the window.
- **Selection.** Not yet. Selected text will look as it does in a [view](#view).

### List

- **Use.** One choice out of more items than a radio group holds, or out of items that
  change, such as the pages of Settings or the files in a folder.
- **Size.** Rows are 20 px high inside a 1 px border; the app sets how many show, or the
  height, and as many whole rows as fit do. Text starts 8 px in from the list's left edge and
  2 px below the row top, and ends 8 px before the right edge or the scrollbar.
- **Icon and detail.** A row can have a 16 x 16 icon before the text, 8 px apart, and a short
  detail against its right end, such as a size. At least 16 px stay free between the text and
  the detail. Give either to all rows of a kind, or to none.
- **Long text.** A text that does not fit is shortened in its middle (see
  [Typography](#typography)).
- **Colors.** `field` background, 1 px `control-border`, `surface-text`. The selected
  row is `surface-accent` with `field` text (see [Widgets](#widgets) for why), whether or
  not the list has the focus. The icon and the detail have the color of the row's text in
  every state, so they keep its contrast.
- **Hover and pressed.** The row under the mouse is `control-hover`. A press selects the
  row at once. When the list scrolls, the row under the pointer changes, so the hover
  waits for the next move.
- **Opening.** Where an item can be opened, a double click on it or Enter opens it. A single
  click only selects, and so does a double click if the items change between its two presses.
- **Focused.** The border becomes 2 px of `surface-accent`, drawn inward, once the
  keyboard has been used, like the focus ring. An empty list can have the focus too.
- **Changing items.** When the items change under the user, the selected one stays selected
  and in its row, as far as the new items allow.
- **Overflow.** With more items than rows, a [scrollbar](#scrollbar) inside the right
  border scrolls them, and the rows are 12 px narrower. Scrolling does not change the
  selection.
- **Disabled.** `control` background, 1 px `text-disabled` border, text in
  `text-disabled`; the selected row `text-disabled` with `field` text; the thumb
  `text-disabled`.
- **Keyboard.** Up and Down select the item above and below, Home and End the first and
  the last; the selection stops at the ends. The list scrolls as little as it takes to
  show the selected item, also when a key finds it out of view. Left and Right are left
  to the window.

### Scrollbar

- **Size.** 12 px wide; in a list, inside its right border, as tall as the rows. The
  thumb is 8 px wide, 2 px inside the track on every side, and as long as the share of
  the content in view, but at least 24 px. No arrow buttons.
- **Colors.** Track `control`, thumb `control-border`. Hovered thumb
  `surface-text-muted`; dragged thumb `surface-accent`. Disabled: thumb `text-disabled`.
- **Behavior.** Dragging the thumb scrolls, and the thumb keeps its place under the
  pointer. A press on the track above or below the thumb scrolls one page, as many lines
  as are in view, that way. Holding the button does not repeat it.
- **On its own.** A scrollbar can stand next to a view that the app draws. It then takes
  the focus like other controls, with the focus ring around the whole scrollbar: Up and
  Down scroll one line, Home and End to the start and the end. With nothing to scroll it
  takes no focus and no clicks. A list's scrollbar does not take the focus; the list does.
- **Over the Terminal.** While the Terminal is scrolled back, a scrollbar covers its last column.
  It is as wide as the column, 8 px, with a 4 px thumb, so that a line of 79 characters can still
  be read. At the end of the output there is none.
- **Short tracks.** A track shorter than 28 px leaves no room for the 24 px thumb to move:
  it fills the track and cannot be dragged. A list that may overflow needs at least 2
  rows.

### View

- **Use.** Several lines that the user edits, such as the text in the Text Editor.
- **Size.** Lines of 16 px, 8 px in from the left and the right edge and 4 px from the top. The
  app sets the height, and as many whole lines as fit show.
- **Colors.** `field` background, 1 px `control-border`, `surface-text`. Focused, the border and
  the caret are like a [text field's](#text-field). The caret does not blink.
- **Selection.** Selected text is `field` on `surface-accent`, like the selected list row. The end
  of a line is one more cell, so that a selected empty line shows too.
- **Overflow.** With more lines than fit, a [scrollbar](#scrollbar) inside the right border
  scrolls them. Lines do not wrap: one that is wider than the view goes on out of sight, and the
  view follows the caret sideways, as little as it takes. There is no scrollbar for that.
- **Tabs and unknown characters.** A tab goes on to the next multiple of 8 columns. A byte that
  the font has no character for is a hollow box of 5 x 8 px in the color of the text.
- **Mouse.** A press puts the caret in the gap between characters nearest to the pointer, and
  dragging selects. Past an edge, each move of the mouse scrolls by as many lines or columns as
  the pointer is away. No hover color.
- **Disabled.** `control` background, 1 px `text-disabled` border, text in `text-disabled`,
  selected text `field` on `text-disabled`, no caret.
- **Keyboard.** A view takes every key but Shift+Tab, which goes back to the control before it:
  Tab is a character of the text.

### Swatch group

- **Use.** One color out of a few, such as the accent in UI Settings. It fills from the
  accent options by default, or takes any list of colors on which `accent-text` keeps
  3:1.
- **Size.** 24 x 24 swatches in a row, 8 px apart.
- **Colors.** Each swatch is its color with a 1 px `control-border` border (see
  [Widgets](#widgets) for why). The chosen swatch has the 10 x 7 check mark in
  `accent-text` in its middle, at (7, 8).
- **Hover and pressed.** The border of the swatch under the pointer or held down turns
  `surface-text`. A swatch is chosen on release, as a radio option is.
- **Focused.** One focus ring, around the chosen swatch.
- **Disabled.** Like disabled checkboxes: `control` with a 1 px `text-disabled` border,
  and the chosen one `text-disabled` with the check mark in `field`.
- **Keyboard.** Left and Up choose the swatch before, Right and Down the one after, Home
  and End the first and the last. The choice stops at the ends.

### Start button

- **Size.** 112 x 24 at x = 4, inset 4 px from the top and bottom of the taskbar like
  the window buttons. Window buttons start 8 px after it, at x = 124.
- **Content.** The keycap icon at x = 12 and the label "Qwerty OS" at x = 36, both
  8 px below the top of the taskbar.
- **States.** At rest: no fill, label `taskbar-accent`. Hover: `taskbar-button-hover`.
  Pressed and while the menu is open: `taskbar-button-active`. The label is
  `taskbar-text` in every state but rest.
- **Click.** On release over the button it opens the [start menu](#start-menu). While the
  menu is open, a press on the button closes the menu, like any press outside it.

### Start menu

- **Use.** Lists the apps, to open one or bring its window to the front. Every app is in
  it, in a fixed order: Terminal, Files, Text Editor, System, Welcome, Widgets, Settings.
- **Size.** 160 px wide (`start-menu-w`), with its left edge on the start button's
  (x = 4) and its bottom edge 4 px above the taskbar. A 2 px `frame` border, then the rows,
  2 px inside the border: 24 px high each (`start-menu-row-h`) and as wide as the menu
  inside the border and the gap. With seven apps it is 176 px high, y 556 to 731.
- **Rows.** The app's 16 x 16 icon at x = 12 and its name at x = 36, in line with the start
  button's keycap and label, both 4 px below the row's top. A name longer than the row is
  clipped 8 px before its end.
- **Colors.** A window's frame around a `surface` panel, rows in `surface-text`. The
  selected row is `surface-accent` with its name and icon in `field`, like a chosen
  segment: the accent with white in the light theme, the lighter accent with dark text in
  the dark theme.
- **Mouse.** The row under the pointer is selected, and stays selected when the pointer
  leaves the menu. A row launches on release, if the pointer is still over the row it went
  down on. A press anywhere outside the menu closes it and does nothing else.
- **Keyboard.** The Windows key and Ctrl+Esc open the menu, whichever window has the focus,
  and close it if it is open. Opened this way it has the first row selected, wherever the
  pointer is, so Enter launches the first app. The Windows key acts on release, and only if
  no other key was pressed in between; Ctrl+Esc acts on the press. While the menu is open it
  takes every key. Down selects the next row, or the first if none is selected; Up the one
  before, or the last; both stop at the ends. Home and End select the first and the last
  row, Enter launches the selected app, and Escape closes the menu.
- **Launch.** The menu closes, and the app opens, or its window comes to the front with
  the focus if it is open already, minimized or not.

## Settings window

![The Settings window on its Appearance page in the light theme: the list of pages on the left, the theme's segmented control, the accent swatches with the chosen accent's name, and the note at the bottom](../../tests/gui/reference/settings.png)

- **Use.** The Settings app, in the start menu with a gear icon, changes the theme, the accent
  color, the wallpaper, the resolution, the mouse speed and the clock format. A change applies at
  once, so there is no Apply or Cancel button, and is saved by itself. Only a new resolution asks
  whether to keep it, because the monitor may not show it.
- **Note.** One line at the bottom of the window says what happens to the changes:

  | When | Text | Color |
  |---|---|---|
  | Saved | Changes apply at once and are saved in /disk/settings.txt. | `surface-text-muted` |
  | Without a disk | No disk: changes apply at once and last until the restart. | `surface-text-muted` |
  | Saving or reading failed | Not saved. /disk/settings.txt: the disk is full. | `surface-text` |

  A failure is no dialog: the choice is in effect, and there is nothing to answer.
- **Size.** 488 x 220 content, opened at (264, 244). It cannot be resized: the layout is
  fixed, so it has no maximize button.
- **Layout.** As in the [v0.3.0 mockup](#target-look-for-v030): a list of the pages, 136 px
  wide and 8 rows high, at (12, 12), and the page shown 16 px to its right, from x = 164.
  A page starts with its name as a heading at y = 12, then has a group or two: a label, and
  4 px below it the control, at y = 44 and 64, and 16 px after the first group at y = 104
  and 124. The note is at (12, 192), under the list.
- **Pages.**

  | Page | Controls |
  |---|---|
  | Appearance | Theme: a segmented control, Light and Dark. Accent color: the six accent swatches, and 16 px after them the chosen accent's name, so the choice does not rest on color alone |
  | Wallpaper | A list of the six wallpapers, 136 px wide and 6 rows high, and 16 px to its right a 160 x 122 preview, as high as the list: the wallpaper drawn as the desktop draws it, in the current theme, inside a 1 px `control-border` border |
  | Display | A list of the resolutions that the display offers, smallest first, 136 px wide and 5 rows high, and 12 px below it the muted hint "The default is 1024x768." After a change, the question whether to keep it, 8 px to the right of the list |
  | Mouse | Mouse speed: a slider from 1 to 10, 200 px wide, with its value 12 px after it, and below it the muted hint "The default is 5." |
  | Clock | Format: a segmented control, 24-hour and 12-hour (see [Taskbar and desktop](#taskbar-and-desktop)) |

- **Resolution.** Choosing one in the list applies it at once, with the arrow keys too, and asks
  whether to keep it. Windows that would be outside a smaller desktop move in, and move back with
  the larger one. If a resolution cannot be used, the screen stays as it is,
  the list selects the one in use again, and the hint gives the reason in `surface-text`: "Not
  enough memory for 1920x1080." or "The display does not support 1920x1080." It goes with the
  next change that works, and when the page is opened again.
- **Keep this resolution?** The question is 168 px wide, at x = 308, and looks like this:

  | y | Text |
  |---|---|
  | 44 | Keep this resolution? |
  | 64 | Two buttons, 80 px wide and 8 px apart: Keep, Go back |
  | 100 | Going back to |
  | 118 | 1024x768 in 15 s |

  It names the resolution that was kept last, and the seconds count down. At the end, or with Go
  back, Escape, or when Settings is closed or minimized, that one comes back: nobody has to see
  anything for it. Go back has the focus, and as with Delete in [Files](#files-window), a click on
  Keep does not count within half a second of another click, or of the question's appearance on the
  screen. With the keyboard,
  Keep is Shift+Tab and Enter. No button is the primary one. The list of resolutions stays on, under
  the same rule for clicks, and choosing another one asks again; the list of pages is disabled until
  the answer. If Settings hangs over an edge of the new desktop, all of it moves in. Only a
  resolution that was kept is saved.
- **Mouse speed.** The pointer moves speed / 5 pixels for each count the mouse reports. 5,
  the default, moves it one to one, as before there was a setting; 1 moves it a fifth as
  far and 10 twice as far. A slow speed carries what is left of a pixel over to the next
  movement, so slow movements are not lost.
- **Keyboard.** Tab moves from the list of pages to the controls of the page shown, and on
  round to the list; the controls of the other pages are hidden, and Tab skips them. Up and
  Down on the list switch the page at once, as a click does.
- **Following the shell.** While the window is open, its controls show the settings as they
  are: the shell's `theme`, `accent`, `wallpaper`, `mouse` and `clock` commands move them
  too.

The window uses pairs from the tables above only. Its own elements:

| Element | Pair | Light | Dark |
|---|---|---|---|
| Labels, the question, the accent's name, the speed's value, why a resolution failed | `surface-text` on `surface` | 14.33:1 | 12.53:1 |
| Page headings | `surface-accent` on `surface` | 5.48:1 | 6.96:1 |
| Note and hint | `surface-text-muted` on `surface` | 5.87:1 | 6.02:1 |
| Preview border | `control-border` against `surface` | 3.88:1 | 4.68:1 |
| Preview border against the wallpaper in it, lowest (Horizon) | `control-border` against the wallpaper | 1.19:1 | 3.31:1 |
| The 12-hour clock | `taskbar-text` on `taskbar` | 16.89:1 | 18.66:1 |

The headings' row is for blue; with the other accents they keep the values of the heading
label in [Widgets](#widgets), 4.60:1 or more.

The preview is decoration, like the wallpaper. In the light theme every wallpaper stands out
from `surface` by 4.62:1 or more on its own. In the dark theme the dark wallpapers do not
(1.05:1 for Slate), so the border outlines the preview: 4.68:1 against the panel and 3.31:1
or more against the wallpaper inside.

## Files window

![The Files window in the light theme: the Up button and the path, buttons for a new folder, renaming and deleting, a list with folders before files and the sizes of the files on the right, and the number of items at the bottom](../../tests/gui/reference/files.png)

- **Use.** The Files app, second in the start menu, shows one folder at a time, `/` first. It
  creates, renames and deletes, and opens a file in the app for it.
- **Size.** 520 x 356 content, which shows 12 rows, opened at (252, 132). It can be resized,
  down to 440 x 176 with 3 rows; the path, the list and the status line take the width.
- **Layout.** 12 px from the edges, top to bottom: the Up button and 8 px after it the path
  field, at y = 12; the buttons "New folder", "Rename" and "Delete" at y = 44, 8 px apart; the
  list at y = 76; and 8 px below it the status line.
- **List.** Folders first, then files, each by name without regard to letter case. Folders and
  files have their [icons](#icons), so the kind does not rest on the order alone. The detail is
  a file's size, rounded down: "17 B", "1.5 KiB", "3.6 MiB". One entry is always selected,
  unless the folder is empty. After going up it is the folder one came from.
- **Status line.** The number of items, in `surface-text-muted`. A message takes its place in
  `surface-text` until the next choice or action: what it is about, a colon, and what is wrong
  in the words of the system, as in "notes: already exists".
- **Mouse.** A click selects, a double click opens.
- **Keyboard.** The list has the focus when the window opens. Up, Down, Home and End select,
  Enter opens, Backspace goes up and Delete asks to delete. Tab goes on to the path and the
  buttons. In the path field, Enter goes to the path that was typed, or opens it if it is a
  file, and Escape brings the old text back.
- **New folder and Rename.** The question takes the place of the three buttons: "New folder:"
  or "Rename to:", a text field with the focus, a primary button (Create or Rename) and Cancel.
  Renaming starts with the old name. The rest of the window is disabled so long, but stays in
  view. The primary button is disabled while the field is empty. A name that cannot be used
  stays in the field, with the reason in the status line. A name that exists is refused:
  renaming never replaces a file. Escape cancels.
- **Deleting.** The question takes the place of the path and the buttons, because there is no
  trash. It names the entry and says how many items go with it, at any depth:
  `Delete "docs" and the 5 items in it?`, `Delete the empty folder "old"?` or
  `Delete "notes.txt"?`. Below it are Delete, Cancel and "This cannot be undone." Neither button
  is primary, and Cancel has the focus, so Enter cancels, and so does Escape. If something is
  added, removed, moved or renamed in it, or a file gets another size, before the answer, Delete
  asks again, with the new number and "files have changed since, look again" in the status line.
  A click on Delete counts only if there was no other click, anywhere on the screen, in the half
  second before it, and the question was on the screen for that long, too. So quick clicks, however
  many, cannot answer a question that nobody has read. Cancel always works at once.
- **Changes from elsewhere.** The list follows changes that the shell makes within a second, but
  not while a question is open. If the folder itself is removed, the window shows the nearest
  folder above that is left, and says so in the status line.

It uses the widgets above and no colors of its own.

## Text Editor window

![The Text Editor in the light theme: the path of the file, the buttons Save and Save as, a text of several lines with a part of it selected, a scrollbar, and the line and column of the caret at the bottom](../../tests/gui/reference/editor-dragged.png)

- **Use.** The Text Editor, third in the start menu, edits one text file. The start menu opens it
  with an empty text, and Files with a file.
- **Size.** 692 x 440 content, which shows 20 lines of 80 characters beside the scrollbar, opened at
  (280, 84). It can be resized, down to 440 x 168 with 3 lines; the text takes the width and the
  height.
- **Layout.** 12 px from the edges, top to bottom: the path of the file at y = 16; the buttons
  "Save" and "Save as" at y = 44, 8 px apart; the text, a [view](#view), at y = 76; and 8 px below
  it the status line.
- **Path.** "New file" for a text without a file. While there are changes, " (not saved)" follows,
  until they are saved or undone. It follows also when the file is no longer there, within a second,
  until the text is saved or the file is back. A path that is too long is shortened in its middle,
  never what follows it.
- **Status line.** The caret's line and column, from 1, in `surface-text-muted`. A message takes
  its place in `surface-text` until the next key or press in the text: the file's name, a colon,
  and what happened, as in "notes.txt: saved", "notes.txt: not a text file" or "notes.txt: nothing
  to undo".
- **Keyboard.** The text has the focus when the window opens. The arrows, Home, End, Page Up and
  Page Down move the caret; Ctrl+Home and Ctrl+End go to the start and the end of the text. With
  Shift they select. Left and Right without Shift go to that end of a selection. Up and Down keep
  the column, also past shorter lines. What is typed replaces the selection, and Backspace and
  Delete delete it. Ctrl+A selects everything, Ctrl+C copies, Ctrl+X cuts, Ctrl+V pastes and
  Ctrl+S saves. Ctrl+Z takes back the last step and Ctrl+Y does it again, and held down they go on.
  The caret and the selection come back too. What was typed without moving the caret is one step,
  up to the end of the line. There are no buttons for the two.
- **Save as.** The question takes the place of the buttons: "Save as:", a text field with the
  file's path and the focus, the primary button Save, and Cancel. A name without a slash in front
  goes into the folder of the file. A new text starts with "/". Save is disabled while the name is
  empty or ends in a slash. A name that cannot be used stays in the field, with the reason in the
  status line.
- **Questions.** They take the place of the path, with the answers below, and the text stays in
  view, disabled. Cancel has the focus, so Enter cancels, and so does Escape. No answer is primary.
  - Closing the window or opening another file with changes that are not saved: `Save the changes
    to "notes.txt"?`, or `Save the new file?`, with Save, Don't save and Cancel. If the file is
    gone, also without changes: `"notes.txt" is no longer there. Save it again?`, with the same
    answers.
  - Saving over a file that something else has changed since it was opened: `"notes.txt" has
    changed on the disk. Overwrite it?`, with Overwrite, Save as and Cancel. If it changes again
    before the answer, the editor asks again, and says so in the status line.
  - Saving under the name of another file: `"notes.txt" exists already. Replace it?`, with Replace
    and Cancel, which goes back to the name.
  - As in Files, only Cancel counts within half a second of the last click, or of the question's
    appearance.

It uses the widgets above and no colors of its own.

## Target look for v0.3.0

![Mockup of the v0.3.0 desktop: an inactive Terminal window, a focused Settings window with a segmented control, accent swatches, checkboxes, a slider and a text field, and a taskbar with a start button](assets/desktop-v0.3.0.svg)

- The start button is shown at rest; it opens the start menu (#10). Window buttons
  follow it on the 4 px grid.
- The Settings window (#11) shows the planned widgets: a category list, a segmented
  control, accent swatches with the focus ring, checkboxes, a slider, a text field,
  and secondary and primary buttons. Apply is in its hover state under the mouse. The
  [Settings window](#settings-window) as built keeps the list of pages and the page beside
  it, with one page per setting. It has no Apply or Cancel button, because every change
  applies at once, and no checkboxes or computer name, which no setting needs yet.
- The keycap and the check marks are drawn as 1-bit bitmaps.
- The inactive Terminal window has flat minimize and close buttons and no maximize
  button, since it cannot be resized. The focused Settings window has all three, with the
  close button in `danger`. The version label is white (`desktop-text`).
