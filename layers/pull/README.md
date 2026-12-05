# LEmu dynamic libraries (runtime)

This folder contains the **actual runtime files** StrangeOS LEmu needs for dynamically linked Linux ELF binaries.

## What this is
- `runtime/` = real loader/lib binaries (committed to repo).
- `manifest.txt` = where each file maps inside `/LAYERS/LEMU`.
- `pull.sh` = optional host helper.

## Rules
- **ONLY WHEN INTERNET IS AVAILABLE** (when downloading).
- **Download/copy ONCE, keep on disk.** No boot download, no auto-download.
- StrangeOS Settings -> **Manage LEmu -> Download Dynamic Libraries** pulls these into `/LAYERS/LEMU`.

## In StrangeOS
Open **Settings -> System -> Manage LEmu -> Download Dynamic Libraries**.
Files are saved to `/LAYERS/LEMU` and stay there.

## Manual (host)
```sh
cd layers/pull
./pull.sh
```

## Layout in /LAYERS/LEMU
- `/lib/ld-musl-x86_64.so.1`
- `/lib64/ld-linux-x86-64.so.2`
- `/lib64/libc.so.6`
- `/lib64/libm.so.6`
- `/lib64/libdl.so.2`
- `/lib64/libpthread.so.0`
- `/lib64/librt.so.1`
