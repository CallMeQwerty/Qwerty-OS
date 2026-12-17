# Qwerty OS design guidelines

This is the design system for the Qwerty OS desktop. It records the current look as
named tokens and sets the rules for the theme engine
([#7](https://github.com/CallMeQwerty/Qwerty-OS/issues/7)), the widget toolkit
([#8](https://github.com/CallMeQwerty/Qwerty-OS/issues/8)) and the other v0.3.0 desktop
work. The current values come from `src/gui/`.

The visual direction is modern and flat.

## Principles

- **Flat fills.** Solid rectangles only: no gradients, shadows, bevels or rounded
  corners. The wallpaper gradient is the one exception.
- **One accent color.** The accent marks the focused window, the selection and the
  default action. Everything else is a neutral grey.
- **Clear focus.** The focused window has an accent title bar and a red close button.
  Every other window is grey. Inside a window, keyboard focus is a 2 px accent ring.
- **Pixel-aligned text.** One 8x16 font, drawn at whole pixels. No scaling, no
  anti-aliasing, no bold.
- **4 px grid.** Sizes, gaps and padding are multiples of 4 px. Exceptions: 1 and 2 px
  strokes (borders, edges) and the 18 px panel line height.
- **Readable.** Text has at least 4.5:1 contrast against its background. Borders and
  state indicators have at least 3:1 (see [Contrast](#contrast)).
- **Colors come from the theme.** Drawing code reads tokens; it never uses a literal
  color.

## Color tokens

Tokens use kebab-case here and snake_case in code: `surface-text` is
`surface_text`. A token named `<x>-text` is the text color drawn on `<x>`.

"Light" is the current look. "Dark" is the proposed dark theme for #7.

### Desktop and windows

| Token | Light | Dark | Used for |
|---|---|---|---|
| `wallpaper-top` | `#102850` | `#0B1730` | Wallpaper gradient, top row |
| `wallpaper-bottom` | `#3C6EA0` | `#1F3D63` | Wallpaper gradient, reached at the taskbar |
| `desktop-text` | `#AAC8EB` | `#C8D6E8` | Version label on the wallpaper |
| `frame` | `#181820` | `#0A0A0F` | Window border |
| `title-active` | `#2D5FA8` | `#2D5FA8` | Title bar of the focused window |
| `title-inactive` | `#696973` | `#3C3C48` | Title bar of other windows |
| `title-text` | `#FFFFFF` | `#FFFFFF` | Window titles and the close glyph |
| `danger` | `#C43C2E` | `#C43C2E` | Close button of the focused window |
| `close-inactive` | `#8C8C96` | `#3C3C48` | Close button of other windows |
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

The Terminal window uses the 16 VGA text colors, so it looks like the text console
at boot. The background is black unless a program sets another one. Both themes use
the same palette. "On black" is the contrast of each color as text on the default
background; the tuned palette is the proposed fix (see [Contrast](#contrast)).

| # | Name | VGA (current) | On black | Tuned (proposed) |
|---|---|---|---|---|
| 0 | black | `#000000` | background | same |
| 1 | blue | `#0000AA` | 1.58:1 **fails** | `#5F5FFF` (4.57:1) |
| 2 | green | `#00AA00` | 6.75:1 | same |
| 3 | cyan | `#00AAAA` | 7.33:1 | same |
| 4 | red | `#AA0000` | 2.71:1 **fails** | `#EC0000` (4.57:1) |
| 5 | magenta | `#AA00AA` | 3.29:1 **fails** | `#D000D0` (4.59:1) |
| 6 | brown | `#AA5500` | 4.01:1 **fails** | `#B85C00` (4.57:1) |
| 7 | light grey | `#AAAAAA` | 9.04:1 | same |
| 8 | dark grey | `#555555` | 2.82:1 **fails** | `#767676` (4.62:1) |
| 9 | light blue | `#5555FF` | 4.13:1 **fails** | `#8888FF` (7.01:1) |
| 10 | light green | `#55FF55` | 15.82:1 | same |
| 11 | light cyan | `#55FFFF` | 17.13:1 | same |
| 12 | light red | `#FF5555` | 6.68:1 | same |
| 13 | light magenta | `#FF55FF` | 8.00:1 | same |
| 14 | yellow | `#FFFF55` | 19.69:1 | same |
| 15 | white | `#FFFFFF` | 21.00:1 | same |

### Planned tokens for widgets (#8)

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
| `taskbar-button-hover` | `#4E4E5C` | `#3A3A46` | Taskbar button under the mouse |

### Accent

The accent is one base color. The tokens that carry it are set from it:

| Token | Rule | Default (blue) |
|---|---|---|
| `accent`, `title-active` | The accent | `#2D5FA8` |
| `accent-hover`, `taskbar-button-active` | 8 % toward white; blue keeps its original value | `#3C6EB4` |
| `accent-pressed` | 20 % toward black | `#244C86` |
| `surface-accent` | Light: the accent. Dark: 50 % toward white | `#2D5FA8`, dark `#96AFD4` |

The logo uses the same two blues: a `#2D5FA8` keycap with a `#3C6EB4` top face.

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

## Contrast

Targets follow WCAG 2.2 level AA: 4.5:1 for text (success criterion 1.4.3) and 3:1
for borders and state indicators (1.4.11). The 8x16 font never counts as large text,
so 4.5:1 applies to all text. Ratios use the WCAG relative luminance formula.

### Text

| Pair | Light | Dark |
|---|---|---|
| `title-text` on `title-active` | 6.34:1 | 6.34:1 |
| `title-text` on `title-inactive` | 5.43:1 | 10.87:1 |
| `title-text` on `danger` (close glyph) | 5.21:1 | 5.21:1 |
| `title-text` on `close-inactive` | 3.33:1 **fails** | 10.87:1 |
| `surface-text` on `surface` | 14.33:1 | 12.53:1 |
| `surface-accent` on `surface` | 5.48:1 | 6.96:1 |
| `desktop-text` on the wallpaper behind it | 3.18:1 **fails** | 7.58:1 |
| `taskbar-accent` on `taskbar` | 7.81:1 | 8.63:1 |
| `taskbar-text` on `taskbar` (clock) | 16.89:1 | 18.66:1 |
| `taskbar-text` on `taskbar-button-active` | 5.15:1 | 5.15:1 |
| `taskbar-text` on `taskbar-button` | 10.22:1 | 13.43:1 |
| `taskbar-text-dim` on `taskbar-button-closed` | 4.98:1 | 5.08:1 |
| Terminal: light grey on black (default) | 9.04:1 | 9.04:1 |
| Terminal: light cyan on black (boot banner) | 17.13:1 | 17.13:1 |
| Terminal: white on red (panic screen) | 7.75:1 | 7.75:1 |
| Planned: `taskbar-text` on `taskbar-button-hover` | 8.18:1 | 11.21:1 |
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

### Failing pairs and fixes

These change pixels, so they land with the theme engine (#7), not before.

1. **Close glyph on `close-inactive`, 3.33:1.** Draw the close button of inactive
   windows flat: no fill, so the glyph sits on `title-inactive` at 5.43:1. On hover
   it fills with `danger`, as on the focused window. The dark theme already does
   this (`close-inactive` equals `title-inactive`).
2. **`desktop-text` on the wallpaper, 3.18:1.** The label sits on the lightest part of
   the gradient (`#3B6C9E`). Use `#FFFFFF`: 5.49:1.
3. **Six terminal colors on black.** Blue, red, magenta, brown, dark grey and light
   blue are under 4.5:1 as text on the default black background. The shell only uses
   light grey, light cyan and white on red, which all pass. The tuned palette above
   lifts the six colors to 4.5:1 or more on black. The tuned blue, red, magenta, brown
   and dark grey also keep white text on them at 4.5:1 or more, so the panic screen
   (white on red) still passes at 4.60:1. Offer "Classic VGA colors" as an option in
   UI Settings (#11).

## Typography

- **Font.** The 8x16 VGA ROM font (code page 437), copied from the VGA adapter at boot
  before the switch to graphics. It is the only font: one size, one weight.
- **Placement.** Text is drawn at whole pixels. A string is 8 px per character wide
  and 16 px high. Only the glyph pixels are drawn, so text takes the color of
  whatever is behind it. The terminal is the exception: it paints each cell's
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

The wallpaper fills the 736 px above the taskbar. Each row is a linear blend from
`wallpaper-top` to `wallpaper-bottom`.

The cursor is a 12 x 19 arrow with its hot spot at the tip (0, 0). It is drawn
straight onto the screen, above everything else.

### Off-grid values

Some current values are not on the 4 px grid. Fixing them moves pixels, so it waits
for #7. The v0.3.0 mockup below uses the targets.

| Value | Now | Target |
|---|---|---|
| `content-pad` | 10 px | 12 px |
| `taskbar-label-x` | 14 px | 12 px, inside the start button |
| `taskbar-button-x` | 110 px | 124 px, after a 112 px start button and an 8 px gap |
| `taskbar-button-gap` | 10 px | 8 px |
| `taskbar-button-pad` | 10 px | 12 px |
| Clock text | 6 px into an 84 px area | Right-aligned, 12 px from the edge |
| `desktop-label-bottom` | 26 px (10 px gap under the text) | 28 px (12 px gap) |

## States

### Windows

| State | Title bar | Close button | Keyboard input |
|---|---|---|---|
| Focused (top of the stack) | `title-active` | `danger` | Goes to this window |
| Inactive | `title-inactive` | `close-inactive`; flat after fix 1 | None |
| Closed | Not drawn | - | None |

Clicking anywhere on a window raises and focuses it. Only one window is focused at a
time.

### Taskbar buttons

| Window | Background | Label | Click |
|---|---|---|---|
| Focused | `taskbar-button-active` | `taskbar-text` | Hides the window |
| Open, not focused | `taskbar-button` | `taskbar-text` | Raises and focuses it |
| Closed | `taskbar-button-closed` | `taskbar-text-dim` | Opens and focuses it |

With the start menu (#10), closed apps leave the taskbar and open from the menu
instead.

### Hover and pressed (planned for #8)

| Element | Hover | Pressed |
|---|---|---|
| Primary button | `accent-hover` | `accent-pressed` |
| Secondary button | `control-hover` | `control-pressed` |
| Close button | `danger`, also on inactive windows | `danger-pressed` |
| Taskbar button (open or closed) | `taskbar-button-hover` | `taskbar-button-active` |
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

## Target look for v0.3.0

![Mockup of the v0.3.0 desktop: an inactive Terminal window, a focused Settings window with theme, accent, checkbox, slider and text field controls, and a taskbar with a start button](assets/desktop-v0.3.0.svg)

- A start button with the keycap logo opens the start menu (#10). Window buttons
  follow it on the 4 px grid.
- The Settings window (#11) shows the planned widgets: a category list, primary and
  secondary buttons, accent swatches with the focus ring, checkboxes, a slider and a
  text field. Apply is in its hover state under the mouse.
- The inactive Terminal window has the flat close button from fix 1, and the version
  label uses the fixed `desktop-text`.
