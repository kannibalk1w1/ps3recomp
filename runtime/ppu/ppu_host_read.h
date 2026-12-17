/* Best-effort host reads for optional crash diagnostics only. In particular,
 * a reserved guest address is not necessarily committed/readable. Ask the
 * kernel to copy instead of dereferencing it in a crash-reporting path. */
#ifndef PS3RECOMP_PPU_HOST_READ_H
#define PS3RECOMP_PPU_HOST_READ_H
#include <stddef.h>
#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <sys/uio.h>
#include <unistd.h>
#endif

static inline bool ppu_host_read(const void* source, void* dest, size_t size)
{
#ifdef _WIN32
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), source, dest, size, &copied) && copied == size;
#elif defined(__linux__)
    struct iovec local = {dest, size};
    struct iovec remote = {const_cast<void*>(source), size};
    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == (ssize_t)size;
#else
    /* No fault-safe implementation on this host: explicitly skip diagnostics. */
    (void)source; (void)dest; (void)size;
    return false;
#endif
}
#endif
