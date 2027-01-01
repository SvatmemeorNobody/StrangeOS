# StrangeOS — hardware, boot, and status

## What boots

- **Architecture:** x86_64 (64-bit)
- **Boot:** UEFI (standalone kernel EFI). Boots via `EFI/BOOT/BOOTX64.EFI` from a FAT ESP.
- **Firmware tested:** OVMF (QEMU). Real UEFI hardware is the target, but behavior depends on GOP/framebuffer and firmware.
- **Disk image:** partitioned `disk.img` (ESP FAT16 + data FAT32 + SFS). Built by `make`.

## Quick run (QEMU/OVMF)

```bash
make run
```

Needs `qemu-system-x86_64` and OVMF files in `ovmf/` (`OVMF_CODE.fd`, `OVMF_VARS.fd`).

Headless boot check:

```bash
make clean check
```

## Minimum / practical requirements

- x86_64 CPU (64-bit)
- UEFI firmware with GOP framebuffer
- RAM: 256 MB minimum practical (4 GB used by default QEMU config)
- Disk: boots from raw disk image (160 MB image build)
- Keyboard/mouse: PS/2 (and basic USB HID path present); PS/2 is the reliable path
- Network (optional): e1000 in QEMU
- Audio: Intel HDA driver exists but codec/audio is not working yet

## What works now

- UEFI boot, GOP framebuffer, desktop/GUI, window manager
- PS/2 keyboard/mouse, basic HID
- FAT32/SFS files, shell, editor/files/apps
- e1000 networking + DNS/TCP/TLS (BearSSL) + basic HTTP/HTTPS
- .self userland apps (ring3), dynamic ELF loading/LEmu groundwork (TLwSE)
- Russian trusted RSA root certs added for TLS

## Current limits (honest)

- Not Linux/Windows compatible. LEmu/WEmu are early compatibility layers, not full ABI.
- No stable USB stack for all devices, no Wi-Fi, no GPU 3D driver.
- No audio playback (HDA codec init fails).
- No real process isolation/VM, no SMP scheduler, limited syscall coverage.
- GOST TLS/crypto: Russian Trusted Root/Sub CA (RSA) certs added. Full GOST suites (GOST R 34.10-2012 signatures, GOST R 34.11-2012 Streebog hashes, Kuznyechik/Magma cipher suites) are **not implemented yet**; Streebog groundwork exists in `kernel/net/tls/gost/`.

## How close to Linux/Windows

- **Near Linux:** early. Can load/run some dynamic Linux ELF binaries via TLwSE/LEmu; far from general Linux app/desktop compatibility.
- **Near Windows:** very early. WEmu has PE/Win32 groundwork only; no real Windows app compatibility yet.
- **Best near-term target:** small native SSELF apps + small Linux CLI/X11 demos, not browsers/Firefox/real Win apps.
