# StrangeOS

StrangeOS is a hobby 64-bit **UEFI-standalone** operating system for x86_64.

It is not a Linux distro and not a bootloader shell toy: it boots through UEFI, exits boot services early, and takes over the machine. The kernel owns the hardware, GUI, scheduler, drivers, filesystem, networking, and userland runtime.

Made by a 13-year-old. Current budget: 0 $ / 0 ₽. If you like the project, sharing it helps a lot.
**Star the project if it boots cleanly for you, it will tell me if you are actually using it and help other tell if it is good without reading nearly 200k lines of code**

## Screenshots

![StrangeOS desktop](docs/screenshots/desktop.png)

*QEMU/OVMF boot screenshot (desktop).*

## Highlights

- UEFI boot, custom kernel (no Linux)
- Graphical desktop + shell + built-in apps
- StrangeFS / FAT support, userland `.self` apps
- Networking stack (TCP/HTTP/HTTPS/NHSS experiments)
- SCC (Strange C Compiler) and StELF userland experiments

## What’s in here

- `boot/` - UEFI boot entry
- `kernel/` - kernel: CPU/GDT/IDT/interrupts, memory, scheduler, drivers, GUI, apps, filesystem, networking, exec
- `userland/` - `.self` userland programs, libc/syscall ABI, tools
- `tools/` - build/support tools
- `chibicc/` - vendored C compiler frontend used by userland toolchain experiments
- `docs/` - extra docs
- `LICENSE` - StrangeOS license
- `LICENSE_SCOPE.md` - plain-English license scope

## Build

Typical build:

```bash
make
```

This produces the kernel image and a bootable `disk.img` (with the full local toolchain/assets).

Useful targets:

```bash
make clean check
```

If a local build fails, prefer a tagged release image/build config.

## Running

StrangeOS is usually tested under QEMU/OVMF:

```bash
make run
```

You can also flash `disk.img` to USB for real-hardware testing (UEFI).

## Userland (`.self`)

StrangeOS userland programs use the `.self` format. The kernel loader, syscall table/SysTable ABI, and packing tools live in:

- `kernel/exec/`
- `userland/lib/sysapi.h`
- `userland/lib/libstrange.*`
- `userland/tools/packself.py`

See `userland/SELF_README.md` for the minimal StELF/source drop notes.

## License

StrangeOS is **source-available with owner permission required** for most StrangeOS-owned code.

- Some parts are MIT carve-outs (see `LICENSE` section 3): EBS/boot handoff patterns, PIT timer setup/use, threading/scheduler basics, boot flow/early bring-up patterns.
- Most of the kernel and other StrangeOS-owned parts require explicit owner permission before use/modification/redistribution/basing work off them.
- Third-party components keep their own licenses.

Read `LICENSE` and `LICENSE_SCOPE.md` before using anything.



## Contact
If you want to chat GO INTO Discussions, clean and official inside Github.
If you need anything about License or permission for something send to !! TEMPORARILY UNAVAILABLE !! Niknikdev@kovati.ru
