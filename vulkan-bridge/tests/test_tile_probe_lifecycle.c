/* Exercise the real GCM API with the diagnostic observer enabled, without a
 * renderer tap or Vulkan. The witness owner supplies epochs; this harness
 * records exact observer order/fields and reset-before-discard notifications. */
#include "../../../ps3recomp/libs/video/cellGcmSys.h"
#include "../../../ps3recomp/libs/video/rsx_gcm_tap.h"
#include "../../../ps3recomp/runtime/memory/mode9_access_probe.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

uint8_t* vm_base;
uint32_t ppu_vm_size;
extern void vm_write32(uint32_t, uint32_t);
extern void cellGcm_rsx_process_fifo(void);
static u32 alloc_context(u32 size, u32 alignment)
{
    static u32 next = 0x04000000;
    next = (next + alignment - 1) & ~(alignment - 1);
    u32 result = next; next += size; return result;
}
typedef struct {
    uint32_t index, location, offset, size, pitch, compression, base, bank, bound;
    unsigned sequence;
} observation;
static observation events[256];
static unsigned count, sequence, resets, last_reset_sequence;

void mode9_access_probe_tile(uint32_t index, uint32_t location, uint32_t offset,
                            uint32_t size, uint32_t pitch, uint32_t compression,
                            uint32_t base, uint32_t bank, uint32_t bound)
{
    if (count == sizeof events / sizeof events[0]) abort();
    events[count++] = (observation){index, location, offset, size, pitch,
                                   compression, base, bank, bound, ++sequence};
}
void mode9_access_probe_reset(void)
{ resets++; last_reset_sequence = ++sequence; }

static void require(int condition, const char* what)
{ if (!condition) { fprintf(stderr, "FAIL: %s\n", what); exit(1); } }
static observation last(void)
{ require(count != 0, "observer event exists"); return events[count - 1]; }

int main(void)
{
    vm_base = mmap(NULL, 1ull << 32, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (vm_base == MAP_FAILED) return 2;
    ppu_vm_size = 0xFFFFFFFFu;
    rsx_gcm_set_tap(NULL);
    require(cellGcmSetupContext(0, 0x10000, 0x100000, 0x20000000,
                                alloc_context, vm_write32) != 0, "real GCM init and FIFO context");
    require(resets == 1, "init explicitly retires probe epoch");
    require(count == CELL_GCM_MAX_TILE_COUNT, "init reports every cleared descriptor");
    require(last_reset_sequence < events[0].sequence, "reset occurs before replacement descriptors");
    require(!last().bound && !last().size, "init descriptor is unbound/empty");

    require(cellGcmSetTileInfo(2, 0, 0x740000, 0x3A0000, 5120, 9, 0x123, 3) == 0,
            "configure whole real observed mode9 allocation");
    observation tile = last();
    require(tile.index == 2 && tile.location == 0 && tile.offset == 0x740000 &&
            tile.size == 0x3A0000 && tile.pitch == 5120 && tile.compression == 9 &&
            tile.base == 0x123 && tile.bank == 3 && !tile.bound,
            "all nine descriptor fields survive configuration");
    require(cellGcmBindTile(2) == 0, "bind mode9 tile without renderer tap");
    observation bound = last();
    require(bound.bound && bound.size == 0x3A0000 && bound.base == 0x123 &&
            bound.sequence > tile.sequence, "bind observes full allocation including uncleared tail");
    require(0xC0000000ull + bound.offset + bound.size == 0xC0AE0000ull,
            "dynamic allocation end is C0AE0000 rather than logical clear end");

    unsigned before_flip = count, reset_before_flip = resets;
    require(cellGcmSetDisplayBuffer(0, 0, 5120, 1280, 720) == 0, "register headless display buffer");
    vm_write32(0x20000000u, 0xFEAD0000u);
    vm_write32(0x03002000u, 4);
    cellGcm_rsx_process_fifo();
    require(count == before_flip && resets == reset_before_flip,
            "FEAD context-only reset cannot retire still-bound tile epoch");

    unsigned previous = count;
    require(cellGcmBindTile(255) != 0 && count == previous, "invalid tile index produces no event");
    require(cellGcmUnbindTile(2) == 0, "unbind");
    tile = last();
    require(!tile.bound && tile.offset == 0x740000 && tile.sequence > bound.sequence,
            "unbind retains retired descriptor for epoch owner");
    require(cellGcmSetTile(2, 0, 0x900000, 0x200000, 2560, 9, 0x321, 2) == 0,
            "dynamic descriptor replacement");
    tile = last();
    require(tile.offset == 0x900000 && tile.size == 0x200000 && tile.pitch == 2560 &&
            tile.base == 0x321 && tile.bank == 2 && !tile.bound,
            "reconfiguration is observed with new range and tag base");
    require(cellGcmSetInvalidateTile(2) == 0, "invalidate");
    tile = last();
    require(tile.index == 2 && !tile.bound && !tile.offset && !tile.size && !tile.compression,
            "invalidate explicitly reports discarded descriptor");

    previous = count;
    cellGcmTerminate();
    require(resets == 2 && count == previous + CELL_GCM_MAX_TILE_COUNT,
            "terminate reset and all empty descriptors are observed");
    require(last_reset_sequence < events[previous].sequence, "terminate reset precedes replacement observations");
    require(cellGcmInit(0x10000, 0x100000, 0x20000000) == 0 && resets == 3,
            "reinit retires previous lifetime rather than reusing it");
    puts("tile probe lifecycle: PASS (nine fields, whole allocation, bind/reconfigure/unbind/invalidate/reset, no renderer)");
    munmap(vm_base, 1ull << 32);
    return 0;
}
