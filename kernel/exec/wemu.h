#ifndef WEMU_H
#define WEMU_H

/* WEmu -- basic Windows PE compatibility layer.
 *
 * Loads a PE32+ (x86-64) executable, maps its sections, resolves imports
 * against a small Win32 API table implemented in the kernel, and runs the
 * entry point at ring 0 in a worker thread.  The kernel is compiled for the
 * Microsoft x64 ABI, which IS the Windows x64 calling convention, so an
 * imported function can be a plain C function.
 *
 * Scope, stated rather than implied: console programs that use the API set
 * in g_api (kernel32 basics, heap, a little msvcrt).  No GUI, no real TEB/SEH,
 * no DLL loading beyond the built-ins.
 */
int wemu_run(const char *path);
int wemu_run_args(const char *path, int argc, const char **argv);
int wemu_is_running(void);

#endif
