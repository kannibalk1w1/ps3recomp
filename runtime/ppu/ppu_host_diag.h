/*
 * ps3recomp - PPU boot-harness host diagnostics on POSIX
 *
 * ppu_loader.cpp / ppu_hle.cpp carry opt-in host diagnostics (env-gated
 * backtraces resolved through function_table, "rva" lines for a symbolizer)
 * written against three Win32 debug-help calls. platform/win32_compat.h
 * deliberately does not provide them, so this header supplies real POSIX
 * implementations for the PPU harness only. None of them touches guest
 * state; they only observe the host stack and loaded modules.
 *
 *   RtlCaptureStackBackTrace(skip, n, frames, hash)
 *       glibc backtrace(). Frame 0 is the caller, as on Windows: this
 *       function's own frame is dropped, then `skip` more.
 *   GetModuleHandleA(NULL)
 *       The main executable's mapping base, the dladdr() dli_fbase
 *       equivalent: load bias plus the first PT_LOAD vaddr. For a PIE (the
 *       Linux default) `addr - base` is the ELF virtual address that
 *       llvm-symbolizer / addr2line expect, as an RVA is on Windows.
 *       Named modules are not supported and return NULL.
 *   GetModuleHandleExA(FROM_ADDRESS | UNCHANGED_REFCOUNT, addr, &module)
 *       dladdr(addr)->dli_fbase. Any other flag combination fails with
 *       ERROR_INVALID_PARAMETER instead of guessing.
 *
 * On Windows this header is empty: the call sites use <windows.h>.
 */
#ifndef PS3RECOMP_PPU_HOST_DIAG_H
#define PS3RECOMP_PPU_HOST_DIAG_H

#ifndef _WIN32
#include "../platform/win32_compat.h"
#include <dlfcn.h>
#include <execinfo.h>
#include <link.h>
#include <stddef.h>
#include <stdint.h>

typedef void* HMODULE;
#ifndef GET_MODULE_HANDLE_EX_FLAG_PIN
#  define GET_MODULE_HANDLE_EX_FLAG_PIN                0x00000001u
#  define GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT 0x00000002u
#  define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS       0x00000004u
#endif

/* noinline: the dropped frame must be exactly this function's. */
static __attribute__((noinline, unused)) unsigned short
RtlCaptureStackBackTrace(unsigned long skip, unsigned long count, void** frames,
                         unsigned long* hash)
{
    enum { PPU_HOST_BT_MAX = 128 };
    void* raw[PPU_HOST_BT_MAX];
    if (hash) *hash = 0;
    if (!frames || count == 0) return 0;
    if (skip >= PPU_HOST_BT_MAX - 1) return 0;
    unsigned long drop = skip + 1;              /* this function + caller-requested */
    unsigned long want = drop + (count < PPU_HOST_BT_MAX - drop ? count : PPU_HOST_BT_MAX - drop);
    int got = backtrace(raw, (int)want);
    if (got <= (int)drop) return 0;
    unsigned long n = (unsigned long)got - drop;
    if (n > count) n = count;
    unsigned long h = 0;
    for (unsigned long i = 0; i < n; i++) {
        frames[i] = raw[drop + i];
        h += (unsigned long)(uintptr_t)frames[i];
    }
    if (hash) *hash = (unsigned long)(uint32_t)h;  /* Windows: sum of the captured addresses */
    return (unsigned short)(n > 0xFFFFu ? 0xFFFFu : n);
}

static int ppu_host__main_base_cb(struct dl_phdr_info* info, size_t size, void* out)
{
    (void)size;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        if (info->dlpi_phdr[i].p_type == PT_LOAD) {
            Dl_info module;
            const void* address = (const void*)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
            if (dladdr(address, &module)) *(void**)out = module.dli_fbase;
            return 1;                           /* first object is the executable */
        }
    }
    return 1;
}

static inline __attribute__((unused)) HMODULE GetModuleHandleA(const char* name)
{
    if (name) { SetLastError(ERROR_INVALID_PARAMETER); return NULL; }
    void* base = NULL;
    dl_iterate_phdr(ppu_host__main_base_cb, &base);
    return (HMODULE)base;
}

static inline __attribute__((unused)) BOOL GetModuleHandleExA(DWORD flags, LPCSTR address,
                                                              HMODULE* module)
{
    if (!module) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    *module = NULL;
    if (flags != (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                  GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    Dl_info info;
    if (!dladdr((const void*)address, &info) || !info.dli_fbase) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *module = (HMODULE)info.dli_fbase;          /* no refcount: dladdr takes none */
    return TRUE;
}
#endif /* !_WIN32 */

#endif /* PS3RECOMP_PPU_HOST_DIAG_H */
