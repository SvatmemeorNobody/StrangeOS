# LEmu dynamic-link pull files (0.35 demo)

This folder lists the **small runtime files needed for dynamically linked Linux x86_64 ELF programs** when running under StrangeOS **LEmu**.

**ONLY WHEN INTERNET IS AVAILABLE!!!**  
Download/copy once, then keep on disk. No re-download at boot. Files are small (basic set should be well under 100 MB).

## What this is for

LEmu can run static Linux ELF64 binaries today. For **dynamically linked** binaries, the Linux dynamic loader and shared libraries must exist inside the LEmu layer root:

- LEmu FULL maps Linux paths into: `/LAYERS/LEMU/`
- Example: `/lib64/ld-linux-x86-64.so.2` should exist as `/LAYERS/LEMU/lib64/ld-linux-x86-64.so.2`

## Minimal sets (pick one)

### musl (recommended, smallest)
- `/lib/ld-musl-x86_64.so.1` (musl dynamic loader; also provides libc)

### glibc (common, larger)
- `/lib64/ld-linux-x86-64.so.2`
- `/lib/x86_64-linux-gnu/libc.so.6` (or distro equivalent)
- `/lib/x86_64-linux-gnu/libm.so.6` (if needed)
- `/lib/x86_64-linux-gnu/libdl.so.2` (if needed)
- `/lib/x86_64-linux-gnu/libpthread.so.0` (if needed)

## Files in this folder

- `manifest.txt` - the expected paths/checklist.
- `pull.sh` - helper script to copy/download needed files **only when internet is available** (run on a Linux host, then copy into the StrangeOS image/layer).

## Safety

- No automatic downloads at boot.
- No background downloads.
- Only pull when you explicitly run the script and have internet.
