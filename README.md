# StrangeOS

StrangeOS is a hobby 64-bit **UEFI-standalone** operating system for x86_64.

It is not a Linux distro and not a bootloader shell toy: it boots through UEFI, exits boot services early, and takes over the machine. The kernel owns the hardware, GUI, scheduler, drivers, filesystem, and userland runtime.
Made by a 13 year old! Current Budget: 0 $ // 0 rub
You can try to support this project by promoting it!!

## Screenshots

![StrangeOS desktop](docs/screenshots/desktop.png)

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

The build produces the kernel image and a bootable `disk.img` layout (when building locally with the full toolchain/assets).

Useful targets/checks from the full dev environment:

```bash
make clean check
```
(if it fails to build please download the release they are guaranteed to work with the makefile configs)
## Running

StrangeOS is usually tested under QEMU/OVMF. A normal local run uses OVMF firmware and the generated disk image.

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



# CONTACT  Niknikdev@kovati.ru
