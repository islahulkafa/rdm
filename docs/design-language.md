# Design Language

Practical UI and brand guidelines for Rapid Download Manager (`rdm`). All values below are grounded in the current Skia/D3D12 desktop implementation (`src/ui/`) and browser extension assets (`extension/`).

## Visual Principles

- **Native Windows utility density:** Clean, structured, IDM-inspired desktop layout built with crisp 1px borders, clear hierarchy, and no decorative chrome or emojis.
- **System-adaptive polarity:** Support `System`, `Dark`, and `Light` themes (`ThemeMode`). Never hardcode black or white text/backgrounds outside `ThemePalette`.
- **No silent truncation for readable prose:** Prefer word wrap (`DrawWrappedTextBox`) over ellipsis for messages, errors, descriptions, filenames in headers, and paths. Keep ellipsis strictly for fixed-height single-line chrome.
- **Predictable keyboard control:** Every dialog and primary window action must work without a mouse.

## Brand & Logo

The mark is a square with rounded top-left and bottom-right corners (`r = 28` on a `0..100` grid), split by two symmetrical transparent ribbons (`width = 12`).

| Property | Value |
| --- | --- |
| Source vector | `assets/rdm.svg` (`viewBox="0 0 100 100"`) |
| Scale / framing | `90%` (`5%` uniform transparent margin on all four sides: `translate(5 5) scale(0.9)`) |
| Fill gradient | Diagonal linear `(0, 0)` to `(100, 100)`: `#4EA8FF` (0%), `#247CE0` (50%), `#185AB5` (100%) |
| Ribbons & background | Fully transparent (legible on both light and dark surfaces) |
| Desktop icon | `assets/rdm.ico` (`16`, `24`, `32`, `48`, `64`, `256` px PNG entries; tracked via `OBJECT_DEPENDS` for `src/ui/platform/rdm.rc`) |
| Extension icons | `extension/icons/icon16.png`, `icon32.png`, `icon48.png`, `icon128.png` |
| In-app Skia draw | `DrawRdmLogo()` in `src/ui/widgets/widgets.cpp` |

Keep `assets/rdm.svg`, `assets/rdm.ico`, `extension/icons/*.png`, and `DrawRdmLogo()` in sync whenever the mark changes.

## Color Tokens (`ThemePalette`)

Defined in `src/ui/layout/theme.hpp` and `src/ui/layout/theme.cpp`.

### Surfaces & Borders

| Token | Dark (RGBA / Hex) | Light (RGBA / Hex) | Usage |
| --- | --- | --- | --- |
| `bg_sidebar` | `#191919` (`25, 25, 25`) | `#FFFFFF` (`255, 255, 255`) | Sidebar, dialog footer strip |
| `bg_canvas` | `#191919` (`25, 25, 25`) | `#FFFFFF` (`255, 255, 255`) | Inputs, inset list frames, preview sidebar |
| `bg_surface` | `#202020` (`32, 32, 32`) | `#F2F2F2` (`242, 242, 242`) | Main window & dialog clear surface |
| `bg_elevated` | `#2D2D2D` (`45, 45, 45`) | `#E8EAEE` (`232, 234, 238`) | Hover states, raised controls |
| `bg_selected` | `#005FB8` (`0, 95, 184`) | `#0066CC` (`0, 102, 204`) | Selected rows and active highlights |
| `border_subtle` | `#383838` (`56, 56, 56`) | `#D4D4D4` (`212, 212, 212`) | Separators, group boxes, card edges |
| `border_strong` | `#525252` (`82, 82, 82`) | `#A0A0A0` (`160, 160, 160`) | Focus rings, input borders, checkbox outlines |

### Text & Accent

| Token | Dark | Light | Usage |
| --- | --- | --- | --- |
| `text_primary` | `#F2F2F2` (`242, 242, 242`) | `#141414` (`20, 20, 20`) | Primary labels, headlines, row filenames |
| `text_secondary` | `#C4C4C4` (`196, 196, 196`) | `#444444` (`68, 68, 68`) | Form labels, metadata, subtitles |
| `text_muted` | `#9C9C9C` (`156, 156, 156`) | `#5E5E5E` (`94, 94, 94`) | Placeholders, hints, secondary paths |
| `accent_primary` | `#0067C0` (`0, 103, 192`) | `#0067C0` (`0, 103, 192`) | Primary buttons, checked controls, progress accent |
| `text_on_accent` | `#FFFFFF` (`255, 255, 255`) | `#FFFFFF` (`255, 255, 255`) | Text/glyphs on `accent_primary` or `status_error` |

### Semantic Status & Icon Tones

| Token | Dark | Light |
| --- | --- | --- |
| `status_downloading` | `#4EC969` (`78, 201, 105`) | `#107C10` (`16, 124, 16`) |
| `status_completed` | `#60B4F5` (`96, 180, 245`) | `#0067C0` (`0, 103, 192`) |
| `status_warning` | `#F0B848` (`240, 184, 72`) | `#9D5D00` (`157, 93, 0`) |
| `status_paused` | `#A0A0A0` (`160, 160, 160`) | `#606060` (`96, 96, 96`) |
| `status_error` | `#F26860` (`242, 104, 96`) | `#C42B1C` (`196, 43, 28`) |
| `icon_blue` | `#58AEF2` | `#0067C0` |
| `icon_green` | `#4EC969` | `#107C41` |
| `icon_orange` | `#E4B044` | `#C47C10` |
| `icon_red` | `#EC665E` | `#C42B1C` |
| `icon_teal` | `#44BAC4` | `#0E7A8A` |

Both palettes are verified against WCAG contrast requirements in `UiThemeTest.MeetsWcagContrastForDarkAndLightPalettes`.

## Typography (`UiFonts`)

Defined in `src/ui/windows/ui_fonts.hpp`, rendered with subpixel anti-aliasing and normal hinting.

| Role | Family | Logical Size | Usage |
| --- | --- | --- | --- |
| `title` | Segoe UI | `15 px` | Dialog/window titles, drag-and-drop overlay hints |
| `ui` | Segoe UI | `12 px` | Body copy, labels, buttons, table rows, inputs |
| `caption` | Segoe UI | `11 px` | Helper hints, status bar panes, chart/badge captions |
| `mono` | Consolas (fallback: Segoe UI) | `12 px` | Paths, keycaps, technical values |

## Layout & Spacing (`DialogMetrics`)

Defined in `src/ui/layout/widget_state.hpp`. All values are logical pixels (scaled by window DPI).

| Metric | Value | Usage |
| --- | --- | --- |
| `kMargin` | `12 px` | Compact window padding (e.g., `ProgressWindow`); standard dialogs use `16 px` outer body margins |
| `kFooterH` | `44 px` | Classic dialog footer height (`DrawClassicDialogFooter`) |
| `kInputH` | `26 px` | Single-line text inputs and dropdown triggers |
| `kButtonH` | `28 px` | Standard dialog and footer buttons (default widths: `92 px` primary, `88 px` cancel) |
| `kGroupPad` | `12 px` | Inner padding inside `DrawGroupBox` |
| `kGroupTopOffset` | `22 px` | Top content offset below group box title |
| `kRowGap` | `8 px` | Vertical spacing between form rows |
| `kSectionGap` | `10 px` | Vertical spacing between sections |

### Dynamic Vertical Stacking

When a control sits below variable-length text (for example, the checkbox below the headline and detail in `RemoveDialog`), compute its `y` position inside `Layout()` from the measured `WrapText()` line count so rendering and hit-testing always agree. Keep a `14 px` gap between message text and a following checkbox, clamped above `height - kFooterH`.

### Window State & Startup

- `Win32Window::Create` must set `minimized_ = true` when launching hidden (`--minimized`) with a tray icon.
- `Win32Window::RestorePlacementState` must defer `SW_SHOWMAXIMIZED` via `restore_maximized_` while `minimized_` is true so startup remains hidden in the tray, then maximize when restored from the tray.

## Text Wrapping vs. Ellipsis

Use the helpers in `src/ui/widgets/widgets.hpp`:

- **Word wrap (`WrapText` / `DrawWrappedTextBox`):** Default for readable prose and multi-line slots:
  - Dialog headlines, confirmations, and detail messages (`RemoveDialog`, `AboutDialog`, `ProgressWindow`)
  - Inline validation errors and footer errors (`DrawClassicDialogFooter`, `AddUrlDialog`, `SettingsDialog`)
  - Dialog header filenames, subtitles, and `Save to` paths (`DownloadCompleteDialog`, `PropertiesDialog`, `ProgressWindow`, `AboutDialog`)
  - Empty-view hints, selection summaries, and drag-and-drop overlays (`MainWindow`, `BatchDialog`, `SchedulerDialog`)
  - `WrapText` breaks on word boundaries and falls back to UTF-8-safe codepoint breaks when a single token (such as a long URL or filename) exceeds `max_width`.
- **Single-line with ellipsis (`EllipsizeText` / `DrawTextBox`):** Reserved for fixed-height single-line UI chrome:
  - Buttons, dropdown triggers, and tab labels
  - Main window table cells and column headers
  - Sidebar tree labels and menu items
  - Status bar panes
  - Fixed-height list preview rows (e.g., `BatchDialog` URL rows)
  - Scrollable single-line text inputs

## Motion & Responsiveness (`AnimTiming`)

Defined in `src/ui/layout/animation.hpp`. Use exponential decay (`AnimatedFloat`) and respect the system animation setting (`animations_enabled`).

| Constant | Lambda | Usage |
| --- | --- | --- |
| `kHoverInLambda` | `55.0` | Crisp hover-in transitions |
| `kFastLambda` | `34.0` | Standard control transitions |
| `kGlideLambda` | `26.0` | Smoother glide/fade transitions |

- Clamp `dt_sec` to `0.05 s` per frame.
- Throttle visible progress window repaints to `4 Hz` (`250 ms`); render zero frames when minimized or hidden.

## Keyboard & Interaction Standards

- **Main window:** `Ctrl+N` (Add URL), `Ctrl+B` (Batch download), `Ctrl+F` (Find/filter), `Ctrl+A` (Select all visible downloads; selects text when the search box is focused), `Up`/`Down`/`PageUp`/`PageDown`/`Home`/`End` (navigate rows; hold `Shift` with `Up`/`Down` to extend selection), `Enter` (open completed file or progress window), `Shift+F10`/`Menu` (row context menu), `Esc` (close open menu or clear search/selection), `Alt+Enter` (Properties), `Space` (Pause/Resume), `Del` (Remove selected).
- **Dialogs:** `Tab` / `Shift+Tab` cycles enabled focusable controls in visual order; `Enter` activates the focused/default action; `Esc` cancels/dismisses.
- **Native cursors:** Use `IBeam` over enabled text inputs, `SizeWE` over splitters and column resize dividers, and `Arrow` everywhere else (buttons, checkboxes, dropdowns, sidebar items, table rows). Do not use web-style hand cursors.
- **Hover and capture cleanup:** Every window and dialog wires `WM_MOUSELEAVE` (`TrackMouseEvent(TME_LEAVE)`) to clear hover states and reset the cursor, and `on_capture_lost` to clear pressed buttons, text selection drags, and scrollbar drags.
- **Checkboxes:** `14 x 14 px` box with `2 px` corner radius and `7 px` horizontal gap before the label.
- **Focus visibility:** Use the shared `DrawFocusRing()` helper (`1 px` `border_strong` outline) for **keyboard-only** focus (`Tab`/`Shift+Tab`/arrow keys); clear the ring on mouse clicks. Enabled text inputs keep their active border regardless.
- **Destructive actions:** Use `destructive = true` on `DrawToolbarButton` (e.g., Remove confirmation) and never bind destructive confirmation as an accidental silent action.

## Do / Don't Checklist

- **Do** read every color from `ThemePalette` and keep both Dark and Light palettes passing `UiThemeTest`.
- **Do** use `DrawWrappedTextBox` for messages, errors, descriptions, and paths; clip wrapped text to its rect.
- **Do** keep `Layout()` and `RenderOffscreen()` using identical coordinates for hit-testing and drawing.
- **Don't** put emojis in UI text, icons, tooltips, or messages.
- **Don't** truncate user-facing confirmation messages or error text with `...` when vertical space is available.
- **Don't** call `ShowWindow(hwnd, SW_SHOW*)` inside `RestorePlacementState` when the window is starting hidden.
- **Don't** hardcode screenshots or user filenames inside production source or `--selftest`.
