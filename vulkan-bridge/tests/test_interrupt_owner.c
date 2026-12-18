/* Real queued vblank delivery: mismatched host must leave pending work for
 * the registered owner, and unregistered cooperative hosts still work. */
#include "cellGcmSys.h"
#include "ps3emu/guest_call.h"
#include "../../../ps3recomp/runtime/platform/win32_compat.h"
#include <pthread.h>
#include <stdlib.h>
#include <stdio.h>
uint8_t* vm_base;
uint32_t ppu_vm_size;
extern void vm_write32(uint32_t, uint32_t);
extern void ppu_gcm_pump(void);
static unsigned calls;
static void callback(uint32_t opd, uint64_t a, uint64_t b, uint64_t c,
                     uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h)
{ if (opd != 0x1000 || !a) abort(); calls++; }
static void* other_thread(void* unused) { ppu_gcm_pump(); return NULL; }
int main(void)
{
    ppu_vm_size = 0x10000; vm_base = calloc(1, ppu_vm_size);
    vm_write32(0x1000, 0x2000);
    g_ps3_guest_caller = callback;
    cellGcmSetVBlankHandler((CellGcmVBlankHandler)(uintptr_t)0x1000);
    cellGcmSetHostInterruptDispatcher(GetCurrentThreadId(), NULL);
    cellGcmTickVBlank();
    pthread_t other;
    if (pthread_create(&other, NULL, other_thread, NULL) || pthread_join(other, NULL)) abort();
    if (calls) { puts("FAIL mismatched thread stole callback"); return 1; }
    ppu_gcm_pump();
    if (calls != 1) { puts("FAIL owner failed to deliver preserved callback"); return 1; }
    ppu_gcm_pump();
    if (calls != 1) { puts("FAIL duplicate callback"); return 1; }
    cellGcmSetHostInterruptDispatcher(0, NULL);
    cellGcmTickVBlank(); ppu_gcm_pump();
    if (calls != 2) { puts("FAIL cooperative pump"); return 1; }
    puts("interrupt owner: PASS (mismatch preserves, owner delivers once, cooperative works)");
    free(vm_base);
    return 0;
}
