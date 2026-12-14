# StrangeOS 0.4 (Early)

## Version

- `kernel/lib/version.h`: major 0, minor 4, patch 0, string `"0.4"`.
- UI text uses `STRANGEOS_VERSION_STRING`; the old hardcoded `" 0.32"`
  strings in the Start menu and login screen were removed.

## What is new in the working tree

### WEmu (basic Windows PE32+)

- Console, heap, CRT, file, time, locale, codepage, registry, WinSock TCP,
  and basic GUI/GDI/dialog-subset APIs are implemented in
  `kernel/exec/wemu.c`.
- `FindFirstFileA/W`, `FindNextFileA/W`, `FindClose` with wildcards.
- In-memory registry with `/WEMU_REG.TXT` persistence.
- Settings has an in-Settings WEmu Manager panel (not a separate app).

### LEmu (Linux ELF layer)

- Static ELF64 Linux program loading, `/LAYERS/LEMU`, LEmu Manager in
  Settings, and `layers/pull` runtime libraries remain as previously
  documented. Dynamic glibc/musl execution is still incomplete.

### Settings, notifications, update

- System customization (accent, corner radius, titlebar height, shadow,
  wallpaper style) persists in `SYSCONF.CFG` and is restored at boot.
- System tab shows version, build, uptime, RAM, heap, disk, drivers,
  windows, display, network, WEmu, and theme statistics.
- Native apps can call `wm_notify()` / `wm_notify_from()`.
- System Update (Latest Stable) is confirmed-only, never automatic, and
  replaces `EFI/BOOT/BOOTX64.EFI` with a verified PE32+ x86-64 `.EFI`
  downloaded from GitHub Releases/latest.

## Scope

- No full Win10/UWP/.NET/Chromium, no real DLL loading, no full WinSock
  concurrency/TLS, no persistent ACL registry, no full modern browser.
- No auto-update, no signed-update verification, no A/B rollback partition.
- Nothing in this document is a release claim; no push was performed.
