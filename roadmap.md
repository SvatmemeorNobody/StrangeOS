# StrangeOS — roadmap

## Done / verified this week

- GUI boot restored end-to-end (`launching desktop...`).
- Theme engine power-up: hard shadow, border rings, title ticks, square buttons,
  `[rule]` overrides, ruled wallpaper. `themes/strangeos.sth` = **StrangeOS Paper**.
- **StrangeOS Paper verified by pixel probe** (PAPERPROBE PASS).
- Window `ttl` garbage bug fixed.

## Near term

1. **StrangeShell TUI** — toolbar buttons, status bar, keyboard nav, scrollback.
2. **Russian language** — CP1251 glyph table + UTF-8→CP1251 draw path.
3. **USB stick support** — xHCI enumeration → mass storage; DEVICES reporting
   becomes conditional; prefer USB input when present.
4. **Common icon** — generic device icon (USB-flavored) as a theme key.
5. **Custom cursors per theme**.
6. **GPU driver** — kernel SELF autorun file (`GPU.SELF`, ring-0 via `GPU.FULL`).

## Mid term

- Mysti browser: fetch/XHR → google.com.
- Audio (HDA codec), real hardware bring-up.
- StrangeShell remaining commands (help/<cmd>, completion, pipes).

## Long term

- Mysti: real browser (HTML/CSS/JS subset).
- TLS/HTTPS production paths.
- Installer / multi-partition story completion.
