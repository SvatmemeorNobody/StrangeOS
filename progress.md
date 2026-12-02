# StrangeOS — progress

## What is verified working (this session)

- **Clean build.** No errors, no new warnings.
- **GUI boot restored** — ends `launching desktop...`, no faults.
- **StrangeOS Paper theme — RENDERED AND VERIFIED.** Boot log: `theme: active
  StrangeOS Paper`, all three themes load.
- **Pixel probe (`~/agents/strangeos/paperprobe.zsh`) — PASS.**
  - wallpaper bg exact `EDE6D6`, ruled grid lines exact, centre crease exact
    (ink + lit).
  - taskbar: 2 px brass (`C08A2E`) top rule over ink bar — exact.
  - window with StrangeShell open: titlebar ink rows = 30, paper title content
    present, hard shadow sampled.
- **Bug fixed this session:** window `ttl` came back as garbage
  (`-1908874354`) from `sth_rule_int` on the `strangeshell` rule.
  - root cause: the token-scan implementation in `sth_rule_get` (kernel/lib/theme/theme_sth.c).
  - fix: rewrote the scan (index-based, verified by re-running).
  - result: `ttl=26`, client rect `401,147,998,672` — window renders properly.
- **Battery icon: fix applied** (`kernel/gui/icons.c`, `icon_battery`) — the body
  cap was drawn at `x + w` (half outside the body); now inset (`x + w - 2`). Build
  clean, boot verified (no faults, desktop up, theme OK).
- **DEVICES: USB lines made honest** (`kernel.c` + `usb.{c,h}`) — dropped the
  hardcoded `keyboard usb found` / `mouse usb found` lines; now prints
  `devices: usb bus up (xhci)` only when `usb_ready()` (xHCI came up) is true.
  Verified in the last boot: no xHCI → no USB lines, clean boot.

## Current state by area

- **Theme engine:** extended (shadow/border/ticks/square buttons/rules/wallpaper
  `ruled`). Engine + `themes/strangeos.sth` (now = StrangeOS Paper) done.
- **StrangeShell / GUI:** window chrome now draws; paper theme verified via pixels.
- **USB:** stub only. `usb: xhci found` / `usb: hcd up`; HID = stub. DEVICES lines
  in `kernel.c` are hardcoded (ps/2 + usb) — real conditional reporting pending.
- **FS:** FAT32 + SFS + GPT + MBR, more FS probes added. Boot-verified.
- **Net/audio/GPU:** see STATE.md for the older detail.

## Open items

- StrangeShell TUI + Russian language (glyph table, rewrite).
- GPU driver as kernel SELF autorun file (`GPU.SELF` + ring 0 variant).
- USB stick support (mass storage) — start of work.
- Common icon (generic, e.g. USB-ish) — themeable.
- Custom cursors per theme.
- Mysti fetch/XHR → google.com.
- Real-hardware boot (no emulation).
