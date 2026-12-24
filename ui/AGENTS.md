# AGENTS.md — gramvanity/ui

> Language: **English** | [Русский](AGENTS.ru.md)

This document defines mandatory UI/UX, visual, and engineering invariants for the `gramvanity`
Control Center (`ui/web/`). Read this file before modifying any HTML, CSS, JS, SVG, or i18n asset
in `ui/`.

## 1. Visual system & strict constraints

- **Dark-first OLED palette**: true-black canvas (`#040405`), charcoal surfaces (`#09090b`,
  `#0e0e11`, `#15151a`), subtle borders (`rgba(255,255,255,0.065–0.19)`), soft Coral accent
  (`#eb8e7c`). Do not add a light theme until explicitly requested.
- **No neon glows**: zero-offset colored `box-shadow` halos (`dark-glow`) are forbidden. Use
  neutral elevation shadows, subtle top rim-lights (`inset 0 1px 0`), and restrained border tints.
- **Strict CSP**: `default-src 'self'; img-src 'self' data:; style-src 'self'; script-src 'self'`.
  - No inline `<script>`, no inline `onclick="..."`, no inline `style="..."` attributes in HTML.
  - No external CDNs or remote fonts. Self-host fonts in `ui/web/fonts/` and embed via `embed.go`.
  - No `innerHTML` in `ui/web/app.js`; build DOM nodes via `document.createElement` /
    `document.createElementNS`.
- **Contrast**: all text (including muted/secondary labels and hover/active button states) must
  meet WCAG AA (`>= 4.5:1`).

## 2. Hard anti-regression rules (NEVER violate)

### 2.1. Global component parity (no partial fixes)
When a control pattern is established or fixed (custom steppers without native browser spinners,
segmented pill controls, styled inputs, tactile switches, row cards), it **must** be applied
consistently across the **entire application** — including dynamically generated JS blocks such as
`.target-block`, candidate limits, and modals. Never leave raw native `<input type="number">`
spinners or unstyled controls in one screen while polishing another.

### 2.2. Zero layout shift / zero jitter on ANY interaction
Nothing on screen may jump horizontally or vertically when toggling states, switching tabs,
clicking segmented controls, changing language, or flipping switches:
- **Reserve bold width on `.active` controls**: when `.seg-opt.active` (or any inline pill/tab
  button) uses heavier `font-weight: 600`, reserve its bold width upfront via an invisible
  `::after { content: attr(data-label); font-weight: 600; height: 0; overflow: hidden; visibility: hidden; }`
  on an `inline-grid` button so toggling active state causes **0 px** of horizontal shift.
- **Fixed geometry for stateful slots**: elements that toggle between idle and active states (e.g.
  `.hero-meta` timer/status block in the left sidebar) must keep a fixed height so nothing below
  them moves.
- **Stable scrollbar gutter**: keep `html { scrollbar-gutter: stable; }` so switching between short
  and tall tabs never shifts the layout horizontally.
- **No unnecessary full DOM rebuilds**: toggling a switch (e.g. Notifications in the left rail) or
  saving settings must NEVER trigger `loadLang()` or wipe/re-render `#targetsList` when the
  language has not changed. Even when language *does* change, update `[data-i18n]` text nodes in
  place instead of destroying and recreating form DOM trees.

### 2.3. SVG icon discipline
- One uniform outline family: `viewBox="0 0 24 24"`, `fill="none"`, `stroke="currentColor"`,
  **`stroke-width="2"`**, `stroke-linecap="round"`, `stroke-linejoin="round"`.
- Every icon must be mathematically and optically centered at `(12, 12)` inside `24×24`. Always
  verify symmetric coordinates (e.g., dual elements equidistant from `x=12` and `y=12`).
- Keep all icons in the centralized `<svg><defs><symbol>` sprite in `index.html`; never use
  Unicode glyphs or emoji (`✓`, `×`, `⚙`) as UI icons.
- Decorative icons next to text take `aria-hidden="true"`; icon-only buttons require `aria-label`.

### 2.4. Multi-resolution responsive tokens
Never hardcode static pixel dimensions for one monitor size. Scale typography, sidebar width,
shell max-width, control heights, and icon optical sizes through `:root` CSS custom properties
with `@media` breakpoints (`<= 960px`, `1080p` default, `>= 1680px` wide, `>= 2300px` 2K/4K).

### 2.5. Typography & numeric formatting
- `--font-display` (`Unbounded`, self-hosted): brand mark and primary numeric telemetry/counters.
- `--font-sans`: all interface labels, controls, and prose.
- `--font-mono`: strictly for cryptographic addresses, hex lock keys, and raw logs — never as
  decorative styling on ordinary UI labels.
- Thousands separator: narrow non-breaking space (`\u202F`, e.g. `1 428 500`) in both EN and RU.
- Indices use `#` (never `№`); percentages round to at most 1 decimal with trailing `.0` stripped;
  live numbers use `font-variant-numeric: tabular-nums`.

### 2.6. Contextual `(i)` help & zero unexplained UI clutter
- Practically every setting, search parameter, target option, and quick-control toggle must carry
  a compact `(i)` button (`#ic-info`) that opens a blurred-backdrop explanation modal describing
  what the option is, what it does, and when to use it (localized in EN and RU).
- Do not surface unused or confusing UI chrome (such as the legacy Presets drawer) that duplicates
  existing `Defaults` + `History` workflows. Keep unused backend endpoints intact only for test
  compatibility unless explicitly asked to remove them.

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
