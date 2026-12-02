# StrangeOS Roadmap

Versioning note: **0.32 is current**. Micros are internal/revision-level details, not public milestones.  
**0.33 is next. 0.4 is massive.** Paper (0.4 track) will receive full paper-like effects over multiple iterations — expect progressive improvements rather than a single drop.

---

## 0.32 — Current (stabilization, theme/polish, foundations)

### Delivered / in progress
- **Boot & persistence**
  - `make run-save` redone for disk-boot visibility: fresh `disk-run.img` and fresh NVRAM each run (copied from current `disk.img`/OVMF vars), login configured on data partition (`Nik` / `1010`) so the real boot/login flow from disk is observable each run.
- **Login & themes**
  - Login screen modernized and made theme-driven (Win11/RedOS-like structure, still fully customizable): themed gradients/blooms or paper surface, card/side-panel layout, avatar, modern fields/button, readable contrast.
  - Theme power increased: login radii/keys, wallpaper gradient overrides (`[wallpaper] col.a/col.b/col.c`), expanded `.sth` capacity (`STH_MAX_RULES` 128).
  - **Paper theme aligned end-to-end:** ruled paper desktop + paper-styled login (`[login]` in `themes/strangeos.sth`) with ink/brass palette and paper geometry.
- **Cursor & input**
  - Custom themed cursors and animations: styles `dot|arrow|cross|silverpoint|hand|ibeam` (`spiral|pen|nib|quill` aliases for silverpoint), animations `none|pulse|breathe|spin|glow|trail|sway|drift`.
  - Paper gets a dedicated spiral silverpoint cursor with sway animation.
  - Desktop input loop fixed (broken key/mouse handling repaired) so cursor moves/updates correctly; animated cursors redraw continuously. Applies to software and virtio-rendered paths.
- **Userland ABI (StELF / `.self`)**
  - **Terminal I/O exists** (SysTable slots 56–59): `term_putchar`, `term_getchar` (blocking), `term_readline`, `term_kbhit` (`st_putchar/st_getchar/st_readline/st_kbhit`).
  - **Window API exists** (slots 60–67): `win_open/close/poll_event/get_size/fill_rect/draw_string/present/set_title` (`st_win_*` wrappers, event structs/types in userland headers).
- **Mysti (ongoing groundwork)**
  - Fetch/parse/render pipeline improvements in progress (CSS/color/var handling, restyle/ext resource plumbing). Modern-site fidelity (Google/ya.ru) remains an active focus.

### Known gaps (0.32)
- Mysti external resource tick/fetch progression can stall in headless runs; ya.ru/Google visual/structural fidelity below target; Cyrillic glyph coverage limited.
- Desktop “scroll/pan/parallax/other effects” only partially implemented (cursor/click/post-login effects exist).
- Broader pending items: xHCI/USB mass storage, mmap/handoff edge case, audio playback, in-OS toolchain work.

---

## 0.33 — Next (usability, correctness, visible polish)

Focus: make the current system feel reliable and interactive, with measurable Mysti progress.

### Desktop & UX
- Cursor/input polish: smoother motion feel, hover/press states, per-theme cursor presets, animation timing tuned for responsiveness under software/virtio rendering.
- Desktop effects (scoped, shippable): wallpaper/parallax/scroll/pan behaviors where appropriate, subtle post-login and window interaction effects consistent with theme.
- Login refinements: clock/session hints (theme-configurable), better focus/keyboard affordances, accessibility/readability passes per theme.

### Themes
- More `.sth` expressiveness (without breaking existing themes): additional cursor/login/window/wallpaper controls, effect toggles/intensity keys, safer defaults.
- Theme QA: ensure built-in and custom themes (Paper, Win11-like, RedOS-like, Midnight Mac, etc.) remain coherent across desktop, login, and apps.

### Mysti & web
- Fix ext CSS/JS fetch/apply/tick progression; verify headless with fetch/apply logs and screenshots.
- Improve layout/CSS application (backgrounds, box/flex/sizing/positioning) and DOM/JS API coverage needed for Google/ya.ru structural fidelity (ad zone ignored in comparisons).
- Better diagnostics: clearer `MYSTI` traces for resource lifecycle and render state.

### Platform / quality
- Headless verification for key flows (boot/login/cursor/render regressions) via existing harnesses and log/pixel assertions.
- Triage and fix high-impact mmap/handoff and UI latency issues where feasible.

---

## 0.4 — Massive (Paper realism + major experience leap)

**Paper becomes a physical-feeling surface**, improved continuously over multiple releases/iterations. Plan for layered, incremental upgrades (not all-at-once).

### Paper: “real paper” effects (progressive)
- **Material & texture:** paper grain/fiber, subtle noise, tone variation, warm/cool paper stocks, aging/yellowing options.
- **Ink & writing:** ink bleed/feathering simulation, pressure/opacity variation, nib/pen stroke character, pencil/marker modes, drying/settle animations.
- **Surface & light:** soft shadows, page curl/edge wear, crease/fold realism, ambient occlusion-like depth cues, lighting response (theme-driven).
- **Layout metaphors:** ruled/grid/margin systems, notebook/drafting variants, paper layers/cards with physical spacing and cut-out shadows.
- **Interaction feedback:** tactile-feeling cursor/hover/press ripples, page-turn/slide motions, scroll-as-paper movement, drag/stack behaviors.
- **Performance-aware rendering:** scalable quality levels so effects work on software paths and improve with virtio/GPU-backed paths.

### Super animations (precompiled, alongside `.sth`)
- **Precompiled assets** (e.g. `.sta`) shipped next to themes for surexpect, high-fidelity motion (e.g. realistic **paper folding**, page turns/curls, creases).
- **Physics-driven playback** (stiffness/damping/mass/constraints) modulatable by interaction; **2D** and **3D** variants with software fallback and GPU/virgl acceleration where available.
- Design draft: `docs/SUPER_ANIMATIONS.md` (format/runtime/`.sth` integration/rollout). Implementation prepared incrementally across 0.33/0.4.

### System-wide (0.4 scope)
- Richer compositor/effects framework (animations, transitions, per-surface effects) driven by themes.
- Deeper app theming and visual consistency; expanded cursor/effect presets per theme.
- Mysti and app rendering improvements benefiting from the stronger UI/effects pipeline.

### Delivery approach
- Ship in **multiple improvements over time**: each iteration adds/ refines a subset of paper effects with verification, keeping themes configurable and fallbacks intact.
- Preserve usability and performance baselines while increasing visual fidelity.

---

## Tracking / notes
- Version labels: 0.32 (current), 0.33 (next), 0.4 (massive). Micros remain internal.
- Update this roadmap as features land, scope shifts, or new dependencies (GPU/xHCI/Mysti engine work) are resolved.
- Verification preference: logs, text assertions, framebuffer/pixel checks (headless where possible).
