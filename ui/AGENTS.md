# AGENTS.md — gramvanity/ui

> Language: **English** | [Русский](AGENTS.ru.md)

This document defines mandatory UI/UX, visual, and engineering invariants for the `gramvanity`
Control Center (`ui/web/`). Read this file before modifying any HTML, CSS, JS, SVG, or i18n asset
in `ui/`.

## 1. Visual system & strict constraints

- **Dual Theme System (`Auto / Dark / Light`)**:
  - **True-black OLED Dark**: pure black canvas (`#000000`) with generous negative space, subtle
    translucent surfaces (`rgba(255,255,255,0.024–0.062)`), hairline borders
    (`rgba(255,255,255,0.075–0.18)`), and warm Coral accent (`#eb8e7c` and soft derived tints).
  - **Warm Alabaster Light (`[data-theme="light"]`)**: warm paper canvas (`#F7F7F5`), flat white
    elevated capsules (`#FFFFFF`), `#F0F0ED` hover, `#E9E9E6` hairline dividers, dark-gray icons
    (`#3F3F3C`), unified opacity-based disabled controls, minimal subtle active gradients, barely
    perceptible shadows, and WCAG AA Coral text accent (`#B3422E` / `#9E3724`, `>= 4.5:1`) paired
    with warm coral graphic fills (`#E07562`). Pre-paint theme selection runs in `ui/web/theme.js`
    via `gv_theme`.
- **Restrained geometry & liquid glass**: circular icon buttons (`border-radius: 50%`), smooth
  capsule rows and switches, and an organic tactile Start/Stop orb (calm dark glass in Dark mode
  or frosted pearl glass in Light mode when idle, warm coral pulsing while active). Apply subtle
  liquid glass (`backdrop-filter: blur(...)` + delicate top highlight) **only** to elevated floating
  layers (modals, term-explanation popovers, quick sound popover, stacked `(i)` help) — never
  plastered onto flat static panels.
- **Anti-slop visual rules**:
  - **No neon glows** and **no double/garish focus borders**: zero-offset colored `box-shadow`
    halos are forbidden, and inputs/buttons must never stack a harsh `outline` over a rounded
    `border`. Use neutral elevation shadows and clean single-border/tint focus transitions.
  - **No bulky device cards**: compute device selection uses compact uniform capsule rows across
    the entire app.
  - **No repetitive ` · ` metadata spam**: avoid concatenating secondary metadata with ` · `
    everywhere; use clean two-line typography or right-aligned values.
  - **No nested matryoshka cards**: keep layouts flat without card-inside-card stacks carrying
    competing button bars and duplicate controls.
- **Motion levels**: smooth animations are enabled by default and controlled in Settings by a
  3-level switcher — **`Full` / `Fast` / `Off`**. `Off` disables transitions and pulsing while
  keeping instant state feedback.
- **Strict CSP**: `default-src 'self'; img-src 'self' data:; style-src 'self'; script-src 'self'`.
  - No inline `<script>`, no inline `onclick="..."`, no inline `style="..."` attributes in HTML.
  - No external CDNs or remote fonts. Self-host fonts in `ui/web/fonts/` and embed via `embed.go`.
  - No `innerHTML` in `ui/web/app.js`; build DOM nodes via `document.createElement` /
    `document.createElementNS`.
- **Contrast**: all text (including muted/secondary labels and hover/active button states) must
  meet WCAG AA (`>= 4.5:1`).

## 2. Hard anti-regression rules (NEVER violate)

### 2.1. Global component parity & layout shell
- **Top header + balanced two-pane layout**: use the minimalist top header (brand on the left, 4
  capsule tabs in the center: `Search`, `History`, `Logs`, `Devices`, plus circular Sound/Volume
  and Settings buttons on the right) and two balanced side-by-side panes across all screens (left:
  selection/list/primary control; right: full details and actions). Do not bring back the
  overloaded left sidebar or split `Search` and live `Monitor` into separate tabs.
- **Global parity (no partial fixes)**: when a control pattern is established or fixed (custom
  steppers without native browser spinners, segmented pill controls, capsule rows, tactile
  switches, unified device rows, unified mask/variants inspector), it **must** be applied
  consistently across the **entire application** — including dynamically generated JS blocks and
  modals. Never leave raw native `<input type="number">` spinners or unstyled controls in one
  screen while polishing another.

### 2.2. Zero layout shift / zero jitter & visibility rules
Nothing on screen may jump horizontally or vertically when toggling states, switching tabs,
clicking segmented controls, changing language, or flipping switches:
- **Reserve bold width on `.active` controls**: when `.seg-opt.active` (or any inline pill/tab
  button) uses heavier `font-weight: 600`, reserve its bold width upfront via an invisible
  `::after { content: attr(data-label); font-weight: 600; height: 0; overflow: hidden; visibility: hidden; }`
  on an `inline-grid` button so toggling active state causes **0 px** of horizontal shift.
- **Fixed geometry for stateful slots**: elements that toggle between idle and active states (e.g.
  the Search orb status/timer block) must keep a fixed height so nothing below them moves.
- **Fixed positions for core selectors**:
  - `UQ / EQ` multi-select stays fixed in its natural position on the wallet mode row.
  - `AND / OR` (`И / ИЛИ`) inside a target stays fixed in place and becomes clearly `disabled` when
    only one of prefix/suffix is filled — never hide/show it dynamically on typing.
- **Disabled vs hidden rule**: actions that are **temporarily unavailable** (conditions not met,
  search running, checkbox unchecked) **must** be visibly marked `disabled`. Elements that are
  **technically inapplicable** to the chosen mode/devices (e.g. `Activate` outside `tg-wallet`, CPU
  threads without CPU selected, GPU power when CPU-only) are **hidden**.
- **Mainnet-only UI & silent `w5addr`**: do not show a `Mainnet / Testnet` switcher in the UI
  (testnet is CLI-only). Do not show a `w5addr` toggle or explicit technical `w5addr` labels in the
  GUI (verification is always enabled; show calm `Verified` status and a clear warning banner if
  unverified).
- **Stable scrollbar gutter**: keep `html { scrollbar-gutter: stable; }` so switching between short
  and tall tabs never shifts the layout horizontally.
- **No unnecessary full DOM rebuilds**: toggling a switch, sliding volume, or saving settings must
  NEVER trigger `loadLang()`, wipe/re-render forms, or reset scroll positions when the language has
  not changed. Even when language *does* change, update `[data-i18n]` text nodes in place instead
  of destroying and recreating form DOM trees.

### 2.3. SVG icon discipline
- One uniform outline family: `viewBox="0 0 24 24"`, `fill="none"`, `stroke="currentColor"`,
  **`stroke-width="2"`**, `stroke-linecap="round"`, `stroke-linejoin="round"`.
- Every icon must be mathematically and optically centered at `(12, 12)` inside `24×24`. Always
  verify symmetric coordinates (e.g., dual elements equidistant from `x=12` and `y=12`).
- Keep all icons in the centralized `<svg><defs><symbol>` sprite in `index.html`; never use
  Unicode glyphs or emoji (`✓`, `×`, `⚙`) as UI icons.
- Decorative icons next to text take `aria-hidden="true"`; icon-only buttons require `aria-label`.

### 2.4. Multi-resolution responsive tokens
Never hardcode static pixel dimensions for one monitor size. Scale typography, shell max-width,
control heights, spacing, and icon optical sizes through `:root` CSS custom properties with
`@media` breakpoints (`<= 960px`, `1080p` default, `>= 1680px` wide, `>= 2300px` 2K/4K).

### 2.5. Typography & numeric formatting
- `--font-display` (`Geist`, self-hosted): brand mark and primary numeric telemetry/counters
  (speed, timer).
- `--font-sans`: all interface labels, controls, and prose.
- `--font-mono`: strictly for cryptographic addresses, hex lock keys, pattern tokens, and raw logs
  — never as decorative styling on ordinary UI labels.
- Thousands separator: narrow non-breaking space (`\u202F`, e.g. `1 428 500`) in both EN and RU.
- Indices use `#` (never `№`); percentages round to at most 1 decimal with trailing `.0` stripped;
  live numbers use `font-variant-numeric: tabular-nums`.

### 2.6. Contextual `(i)` help, modals, sound & silent instant-apply
- **Editorial `info-modal-card` & independent stack**: keep the `info-modal-card` visual design
  (coral circular `(i)` badge in header, intro text, token–description rows, accent vertical-line
  note). Opening `(i)` from inside an already open modal (e.g. Activation) **must** render on an
  independent top `z-index` layer above it and close independently (`×` / `Esc`) without losing the
  parent modal's state.
- **Thoughtful `(i)` placement**: place `(i)` only where domain or non-obvious behavior genuinely
  needs explanation — do not clutter every self-explanatory control.
- **Uniform modals & domain accuracy**: keep modal layouts homogeneous (especially the 2-step
  `tg-wallet` Activation modal). Activation funding text uses **`0.05 GRAM`** (not TON), keeps
  the local-only trust note and collapsible check details. Seed phrase modal uses a 3-column
  numbered word grid with clipboard warning, danger copy button, and immediate DOM wipe on close.
- **Unified mask/variants inspector**: available in Search setup, active Search, and History — with
  search input, pagination (`Prev / Next`) when > 5 variants, inner scroll, 1-click pattern
  simplification hints (`A–D` rule, merging patterns like `[A-D]x, [A-D]y` → `[xy]` and ranges),
  per-variant disable toggle, and per-variant counts in `Each` mode.
- **Device speed & logs**: Devices shows **one** averaged speed block with individual benchmark
  runs hidden inside a collapsible (`Collapsed / Expanded`) block. Logs support clickable
  technical terms opening liquid-glass explanations, auto-collapsed technical path spoilers, and
  copyable address pills.
- **Sound & silent instant-apply**: provide a sound on/off toggle, **volume slider**, and sound
  test (in Settings and in the quick header popover). Settings apply immediately without spamming
  a `Saved` badge or toast on every click.
- **No duplicate or dead UI**: do not reintroduce duplicate checkpoint modals in History (use one
  collapsible limits block inside the detail pane) or unused legacy chrome (such as Presets).

### 2.7. Interactive UI preview files (`temp/`)
When the user asks for visual options or a UI preview before editing the real app, create a
standalone HTML preview file under `temp/` (gitignored, never inside `ui/web/` so `embed.go` is not
polluted) using the exact OLED tokens from `ui/web/app.css`. Every preview file **must** follow
this structure:
1. **Current state ("As it is now")** — visual reproduction of the existing UI block(s).
2. **Proposed Option 1**
3. **Proposed Option 2**
4. *(Additional options if requested)*

Always provide **at least 2** proposed options unless the user specifies an exact count.

## 3. Future backlog

- *(Completed)* Legacy presets backend (`presets.go`, `/api/v1/presets`, preset tests) removed.

## 4. Verification before finishing any UI change

```bash
go vet ./ui/...
go test -count=1 ./ui/...
go build -o ui/gramvanity-ui.exe ./ui/cmd/gramvanity-ui
.agents/skills/impeccable/scripts/impeccable.cmd detect --json ui/web/index.html
```

- `TestI18nKeyAndPlaceholderParity` in `ui/web/i18n_test.go` must pass (100% EN/RU parity).
- `impeccable detect` must report `[]` (0 findings).
