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
  - 2 px insets and gaps, such as the gap inside the focus ring and the scrollbar
    thumb inset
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
from these columns. Until UI Settings (#11) exists, the shell switches them:
`theme light|dark`, `accent <name>` with a name from the [accent options](#accent) in
lower case, and `wallpaper <name>` with a name from the [wallpapers](#wallpapers).

### Desktop and windows

| Token | Light | Dark | Used for |
|---|---|---|---|
| `desktop-text` | `#FFFFFF` | `#C8D6E8` | Version label on the wallpaper; the [wallpapers](#wallpapers) have their own colors |
| `frame` | `#181820` | `#8C8C96` | Window border; in the dark theme it outlines windows against the wallpaper |
| `title-active` | `#2D5FA8` | `#2D5FA8` | Title bar of the focused window |
| `title-inactive` | `#696973` | `#3C3C48` | Title bar of other windows |
| `title-text` | `#FFFFFF` | `#FFFFFF` | Window titles and the close glyph |
| `danger` | `#C43C2E` | `#C43C2E` | Close button of the focused window |
| `surface` | `#EEEEF2` | `#23232C` | Window content panel |
| `surface-text` | `#1E1E24` | `#E6E6EC` | Text in panels |
| `surface-accent` | `#2D5FA8` | `#96AFD4` | Headings in panels; later focus rings and indicators |

### Taskbar

| Token | Light | Dark | Used for |
|---|---|---|---|
| `taskbar` | `#1C1C26` | `#121218` | Taskbar background |
| `taskbar-edge` | `#505060` | `#34343F` | 1 px line on top of the taskbar |
| `taskbar-text` | `#FFFFFF` | `#FFFFFF` | Button labels and the clock |
| `taskbar-text-dim` | `#9696A0` | `#8C8C96` | Labels of closed windows |
| `taskbar-accent` | `#7FB2FF` | `#7FB2FF` | The "Qwerty OS" label |
| `taskbar-button` | `#40404C` | `#2E2E38` | Button of an open window |
| `taskbar-button-active` | `#3C6EB4` | `#3C6EB4` | Button of the focused window |
| `taskbar-button-closed` | `#282832` | `#1C1C24` | Button of a closed window |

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

`accent`, `accent-hover` and `accent-pressed` are theme fields since the theme engine
(#7), set from the accent (see [Accent](#accent)); the widgets use them in #8. The other
tokens here are planned and come with #8.

| Token | Light | Dark | Used for |
|---|---|---|---|
| `accent` | `#2D5FA8` | `#2D5FA8` | Primary button, selection, checked state |
| `accent-hover` | `#3C6EB4` | `#3C6EB4` | Primary button under the mouse |
| `accent-pressed` | `#244C86` | `#244C86` | Primary button held down |
| `accent-text` | `#FFFFFF` | `#FFFFFF` | Text on any accent fill |
| `danger-pressed` | `#9D3025` | `#9D3025` | Close button held down |
| `control` | `#DCDCE4` | `#34343F` | Secondary button; slider and scrollbar track |
| `control-hover` | `#CFCFD9` | `#3E3E4A` | Secondary button under the mouse; list row under the mouse |
| `control-pressed` | `#C2C2CE` | `#484856` | Secondary button held down |
| `control-border` | `#767680` | `#8C8C96` | Border of text fields, checkboxes and lists; scrollbar thumb |
| `field` | `#FFFFFF` | `#1A1A22` | Background of text fields, checkboxes and lists |
| `surface-text-muted` | `#5A5A66` | `#A0A0AC` | Hints, placeholders, hovered scrollbar thumb |
| `text-disabled` | `#8C8C96` | `#6E6E7A` | Labels of disabled controls |
| `taskbar-button-hover` | `#4E4E5C` | `#3A3A46` | Taskbar button or start button under the mouse |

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

Accent options for UI Settings (#11). Red is left out because it means danger. Each
option keeps white text at 4.6:1 or more on `accent` and `accent-hover`.

| Name | `accent` | `accent-hover` | `accent-pressed` | Dark `surface-accent` | White on accent | Accent on light `surface` |
|---|---|---|---|---|---|---|
| Blue | `#2D5FA8` | `#3C6EB4` | `#244C86` | `#96AFD4` | 6.34:1 | 5.48:1 |
| Teal | `#16756F` | `#29807B` | `#125E59` | `#8ABAB7` | 5.51:1 | 4.77:1 |
| Green | `#26703E` | `#377B4D` | `#1E5A32` | `#92B89E` | 6.05:1 | 5.23:1 |
| Purple | `#6A4AA8` | `#7658AF` | `#553B86` | `#B4A4D4` | 6.65:1 | 5.75:1 |
| Orange | `#B04E12` | `#B65C25` | `#8D3E0E` | `#D8A688` | 5.32:1 | 4.60:1 |
| Pink | `#A8336E` | `#AF437A` | `#862958` | `#D499B6` | 6.24:1 | 5.40:1 |

### Wallpapers

The wallpaper fills the desktop above the taskbar. There are six, and the shell's
`wallpaper <name>` command chooses one until UI Settings (#11) can. Horizon, the first, is
the default: the desktop's original gradient. Images come with BMP and JPEG decoding in
v0.7.0.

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
| `title-text` on `title-active` | 6.34:1 | 6.34:1 |
| `title-text` on `title-inactive` (title; close glyph of other windows) | 5.43:1 | 10.87:1 |
| `title-text` on `danger` (close glyph) | 5.21:1 | 5.21:1 |
| `surface-text` on `surface` | 14.33:1 | 12.53:1 |
| `surface-accent` on `surface` | 5.48:1 | 6.96:1 |
| `desktop-text` on the wallpaper behind it (worst row of the worst [wallpaper](#wallpapers), Horizon) | 5.49:1 | 7.58:1 |
| `taskbar-accent` on `taskbar` (label; start button at rest) | 7.81:1 | 8.63:1 |
| `taskbar-text` on `taskbar` (clock) | 16.89:1 | 18.66:1 |
| `taskbar-text` on `taskbar-button-active` (focused window; any taskbar button while pressed; start button with the menu open) | 5.15:1 | 5.15:1 |
| `taskbar-text` on `taskbar-button` | 10.22:1 | 13.43:1 |
| `taskbar-text-dim` on `taskbar-button-closed` (closed window, not hovered) | 4.98:1 | 5.08:1 |
| Terminal: light grey on black (default) | 9.04:1 | 9.04:1 |
| Terminal: light cyan on black (boot banner) | 17.13:1 | 17.13:1 |
| Terminal: white on red (panic screen) | 7.75:1 | 7.75:1 |
| Terminal: any text color but black, on black | 4.57:1 or more | 4.57:1 or more |
| Planned: `taskbar-text` on `taskbar-button-hover` (any hovered taskbar button, closed ones and the start button included) | 8.18:1 | 11.21:1 |
| Planned: `accent-text` on `accent` | 6.34:1 | 6.34:1 |
| Planned: `accent-text` on `accent-hover` | 5.15:1 | 5.15:1 |
| Planned: `accent-text` on `accent-pressed` | 8.56:1 | 8.56:1 |
| Planned: `title-text` on `danger-pressed` | 7.28:1 | 7.28:1 |
| Planned: `surface-text` on `control` | 12.16:1 | 9.89:1 |
| Planned: `surface-text` on `control-hover` | 10.72:1 | 8.48:1 |
| Planned: `surface-text` on `control-pressed` | 9.40:1 | 7.23:1 |
| Planned: `surface-text` on `field` | 16.58:1 | 13.91:1 |
| Planned: `surface-text-muted` on `surface` | 5.87:1 | 6.02:1 |
| Planned: `surface-text-muted` on `field` | 6.80:1 | 6.68:1 |

`text-disabled` is below 4.5:1 on purpose (2.88:1 on light `surface`). WCAG exempts
disabled controls, and the low contrast is what marks them as disabled.

Two labels change color with the button state, because they would fail on the hover
and pressed fills:

- A closed window's label is `taskbar-text-dim` only at rest. On `taskbar-button-hover`
  it would be 2.79:1 (light) and 3.37:1 (dark), and on `taskbar-button-active` 1.76:1
  and 1.55:1, so it switches to `taskbar-text` while hovered or pressed.
- The start button's label is `taskbar-accent` only at rest. On
  `taskbar-button-active` it would be 2.38:1, so it switches to `taskbar-text` while
  hovered, pressed or open.

### Borders and indicators

| Pair | Light | Dark |
|---|---|---|
| `control-border` against `surface` | 3.88:1 | 4.68:1 |
| `control-border` against `field` | 4.49:1 | 5.19:1 |
| Scrollbar thumb (`control-border`) on its track (`control`) | 3.30:1 | 3.69:1 |
| Hovered thumb (`surface-text-muted`) on its track (`control`) | 4.99:1 | 4.75:1 |
| Focus ring, checked box, slider (`surface-accent`) against `surface` | 5.48:1 | 6.96:1 |
| Slider fill (`surface-accent`) on its track (`control`) | 4.65:1 | 5.49:1 |
| Check mark (`field`) on `surface-accent` | 6.34:1 | 7.72:1 |
| Window outline against Horizon, top / bottom color; the other [wallpapers](#wallpapers) keep more | 12.59:1 / 4.62:1 (`surface`) | 5.35:1 / 3.31:1 (`frame`) |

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
   on classic red) stays at 7.75:1. Offer "Classic VGA colors" as an option in UI
   Settings (#11).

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
  on the 24 px title bar height (y = 4).
- **Buttons.** Labels are centered vertically: (height - 16) / 2, which is 4 px on a
  24 px button. Taskbar labels are left-aligned 10 px in; widget buttons center the
  label.
- **Terminal caret.** An 8 x 2 px underline on rows 13 and 14 of the cell, like the
  VGA cursor, in the cell's text color.
- **Wording.** Sentence case for titles, labels and buttons: "Mouse speed", not
  "Mouse Speed". Window titles are short nouns: "Terminal", "Settings".
- **Length.** Nothing truncates text yet. A title has room for
  (frame width - 36) / 8 characters; keep titles and labels short enough to fit.

## Icons

- **Bitmaps.** Small icons are 1-bit bitmaps on the pixel grid, like the mouse cursor
  in `src/gui/gfx.c`: each pixel is on or off, and an icon with several colors is one
  bitmap per color. Colors come from tokens. No vector shapes, smooth diagonals or
  anti-aliasing.
- **Drawing.** `gfx` only draws fills and 8x16 glyphs today. #8 adds a small helper that
  draws a 1-bit bitmap in one color; the cursor can use it too.
- **Keycap** (start button). 16 x 16: a `title-active` square, a 12 x 11
  `accent-hover` top face at (2, 1), and a 6 x 7 white Q at (5, 3).
- **Check mark** (checkbox, selected swatch). 10 x 7 with 2 px strokes, drawn at (3, 4)
  in a 16 x 16 box: `field` in a checkbox, `accent-text` on a swatch.

## Metrics and anatomy

![Anatomy of a window, the taskbar, the clock and the mouse cursor, with sizes in pixels](assets/anatomy.svg)

### Window

| Token | Value | Notes |
|---|---|---|
| `border` | 2 px | Frame on all four sides, in `frame` |
| `title-h` | 24 px | Title bar height, top border included; the fill is 22 px |
| `title-pad` | 8 px | Title text inset from the inner edge of the frame |
| `close-size` | 16 px | Square close button, centered on the title bar height |
| `close-margin` | 4 px | Gap between the close button and the right border |
| `content-pad` | 10 px | Text inset in panels |
| `line-h` | 18 px | Line height in panels |

A window is `content width + 2 x border` wide and
`content height + title-h + border` high. The content panel starts at
(`border`, `title-h`) inside the frame.

### Taskbar and desktop

| Token | Value | Notes |
|---|---|---|
| `taskbar-h` | 32 px | Full screen width at the bottom; 1 px `taskbar-edge` on top |
| `taskbar-label-x` | 14 px | Left edge of the "Qwerty OS" label, centered vertically |
| `taskbar-button-x` | 110 px | Left edge of the first window button |
| `taskbar-button-w` | 120 px | Window button width |
| `taskbar-button-gap` | 10 px | Gap between window buttons |
| `taskbar-button-inset` | 4 px | Space above and below a window button, which makes it 24 px high |
| `taskbar-button-pad` | 10 px | Label inset in a window button |
| `clock-w` | 84 px | Clock area at the right end |
| `clock-pad` | 6 px | Clock text inset; `HH:MM:SS` then ends 14 px from the edge |
| `desktop-label-margin` | 12 px | Version label inset from the right edge |
| `desktop-label-bottom` | 26 px | Version label top, measured up from the taskbar |

The wallpaper fills the 736 px above the taskbar; see [Wallpapers](#wallpapers).

The cursor is a 12 x 19 arrow with its hot spot at the tip (0, 0). It is drawn
straight onto the screen, above everything else.

### Off-grid values

Some current values are not on the 4 px grid. Fixing them moves pixels, so the theme
engine (#7) leaves them as they are. The v0.3.0 mockup below uses the targets.

| Value | Now | Target |
|---|---|---|
| `content-pad` | 10 px | 12 px |
| `taskbar-label-x` | 14 px | The start button replaces the label: keycap at 12 px, label at 36 px |
| `taskbar-button-x` | 110 px | 124 px: 8 px after the start button, which spans x 4 to 116 |
| `taskbar-button-gap` | 10 px | 8 px |
| `taskbar-button-pad` | 10 px | 12 px |
| Clock text | 6 px into an 84 px area | Right-aligned, 12 px from the edge |
| `desktop-label-bottom` | 26 px (10 px gap under the text) | 28 px (12 px gap) |

## States

### Windows

| State | Title bar | Close button | Keyboard input |
|---|---|---|---|
| Focused (top of the stack) | `title-active` | `danger` | Goes to this window |
| Inactive | `title-inactive` | Flat: no fill, the glyph on `title-inactive` | None |
| Closed | Not drawn | - | None |

Clicking anywhere on a window raises and focuses it. Only one window is focused at a
time.

### Taskbar buttons

| Window | Background | Label | Click |
|---|---|---|---|
| Focused | `taskbar-button-active` | `taskbar-text` | Hides the window |
| Open, not focused | `taskbar-button` | `taskbar-text` | Raises and focuses it |
| Closed | `taskbar-button-closed` | `taskbar-text-dim`; `taskbar-text` while hovered or pressed | Opens and focuses it |

With the start menu (#10), closed apps leave the taskbar and open from the menu
instead.

### Hover and pressed (planned for #8)

| Element | Hover | Pressed |
|---|---|---|
| Primary button | `accent-hover` | `accent-pressed` |
| Secondary button | `control-hover` | `control-pressed` |
| Close button | `danger`, also on inactive windows | `danger-pressed` |
| Taskbar button (open or closed) | `taskbar-button-hover`, label `taskbar-text` | `taskbar-button-active`, label `taskbar-text` |
| Start button | `taskbar-button-hover`, label `taskbar-text` | `taskbar-button-active`, label `taskbar-text` |
| List row | `control-hover` | Selects the row |

- States change color only, never size or position.
- Pressed lasts while the button is held. The action runs on release, and only if the
  mouse is still over the control.
- Disabled controls ignore hover and press.

## Components (planned for #8)

Shared rules:

- **Focus ring.** 2 px of `surface-accent`, 2 px outside the control's bounds. Leave
  4 px free around every focusable control. Text fields and lists show focus with
  their border instead.
- **Disabled.** `control` background where the control has one, `text-disabled` text,
  no hover or press.
- **Spacing.** 4 px between a label and the control below it, 8 px between related
  controls, 16 px between groups, 12 px from the panel edge.

### Button

- **Size.** 24 px high, at least 80 px wide, width a multiple of 4.
- **Padding.** 12 px left and right; the label is centered.
- **Variants.** Primary: `accent` with `accent-text`, for the default action (Enter);
  at most one per window. Secondary: `control` with `surface-text`.
- **States.** As in [Hover and pressed](#hover-and-pressed-planned-for-8); focused
  adds the focus ring.

### Segmented control

- **Use.** A choice of two to four options that applies at once, such as the theme. It
  selects; it does not run an action, so it does not count as a primary button.
- **Size.** 24 px high. Segments are at least 80 px wide and touch, with no gap.
- **Colors.** Selected segment `accent` with `accent-text`; the others `control` with
  `surface-text`. An unselected segment under the mouse is `control-hover`.
- **Keyboard.** One focus ring around the whole control. Left and Right move the
  selection.

### Text field

- **Size.** 24 px high; the width comes from the layout.
- **Padding.** Text 8 px from the left edge and 4 px from the top.
- **Colors.** `field` background, 1 px `control-border`, `surface-text`;
  placeholder in `surface-text-muted`.
- **Focused.** The border becomes 2 px of `surface-accent`, drawn inward so the text
  does not move. The caret is a 1 x 16 px bar in `surface-text`.
- **Selection.** `accent` background with `accent-text`.

### Checkbox

- **Size.** 16 x 16 box. The label starts 8 px to the right, on the same top line.
  Stacked checkboxes are 24 px apart.
- **Unchecked.** `field` with a 1 px `control-border`.
- **Checked.** `surface-accent` fill with a 2 px check mark in `field`.
- **Hover.** The border turns `surface-accent`. Clicking the label also toggles the
  box.

### Slider

- **Size.** 16 px high, at least 96 px wide. The track is 4 px high, at y + 6.
  The thumb is 8 x 16.
- **Colors.** Track `control`; the filled part left of the thumb and the thumb itself
  in `surface-accent`.
- **States.** No hover color: the thumb is already the strongest color in the control.
  Focused adds the focus ring around the thumb. Left and Right step, Home and End
  jump to the ends.

### List

- **Size.** Rows are 20 px high. Text starts 8 px in and 2 px below the row top.
- **Colors.** `field` background, 1 px `control-border`, `surface-text`.
- **States.** Row under the mouse: `control-hover`. Selected row: `accent` with
  `accent-text`. Focused list: 2 px `surface-accent` border. Up and Down move the
  selection.
- **Overflow.** A list taller than its box gets a scrollbar inside the right border.

### Scrollbar

- **Size.** 12 px wide inside the scrolled box. The thumb is 8 px wide (2 px inset)
  and at least 24 px long. No arrow buttons.
- **Colors.** Track `control`, thumb `control-border`. Hovered thumb
  `surface-text-muted`; dragged thumb `surface-accent`.
- **Behavior.** Dragging the thumb scrolls; clicking the track moves one page.

### Start button (planned for #10)

- **Size.** 112 x 24 at x = 4, inset 4 px from the top and bottom of the taskbar like
  the window buttons. Window buttons start 8 px after it, at x = 124.
- **Content.** The keycap icon at x = 12 and the label "Qwerty OS" at x = 36, both
  8 px below the top of the taskbar.
- **States.** At rest: no fill, label `taskbar-accent`. Hover: `taskbar-button-hover`.
  Pressed and while the menu is open: `taskbar-button-active`. The label is
  `taskbar-text` in every state but rest.

## Target look for v0.3.0

![Mockup of the v0.3.0 desktop: an inactive Terminal window, a focused Settings window with a segmented control, accent swatches, checkboxes, a slider and a text field, and a taskbar with a start button](assets/desktop-v0.3.0.svg)

- The start button is shown at rest; it opens the start menu (#10). Window buttons
  follow it on the 4 px grid.
- The Settings window (#11) shows the planned widgets: a category list, a segmented
  control, accent swatches with the focus ring, checkboxes, a slider, a text field,
  and secondary and primary buttons. Apply is in its hover state under the mouse.
- The keycap and the check marks are drawn as 1-bit bitmaps.
- The inactive Terminal window has the flat close button, and the version label is
  white (`desktop-text`).
