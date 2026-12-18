/* Real Vulkan attachments/cache + the existing guard in one ELF. This proves
 * terminal pre-consumption refusals, not admission of logical completion. */
#define _GNU_SOURCE
#include "../bridge/rsx_vk_bridge.h"
#include "../bridge/rsx_vk_engine_observer.h"
#include "../../../ps3recomp/libs/video/cellGcmSys.h"
#include "mode9_access_probe.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>


#define REQUIRE(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); abort(); \
} } while (0)

uint8_t* vm_base;
uint32_t ppu_vm_size;
int cellGcmResolveLocatedChecked(int, uint32_t, uint32_t*);
void rsx_draw_engine_guest_read(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
int rsx_draw_engine_bridge_dump_clear(uint32_t, const char*);
#define W 1280u
#define H 720u
#define OFF 0x740000u
#define SIZE 0x3A0000u
#define M(m,v) rsx_vkb_method(0,(m),(v))

static void observer(uint32_t op, uint32_t loc, uint32_t off, uint64_t span)
{
    mode9_probe_event guard;
    REQUIRE(mode9_access_probe_snapshot(&guard) == 1);
    REQUIRE(guard.generation == 1 && guard.index == 2 && guard.location == 0 &&
           guard.offset == OFF && guard.allocation_size == SIZE && guard.pitch == 5120 &&
           guard.compression == 9 && guard.base == 0 && guard.bank == 3 && guard.bound == 1);
    uint32_t ea;
    if (!cellGcmResolveLocatedChecked(loc == 0, off, &ea))
        mode9_access_probe_unsupported(0xAFFEu, off, span, (uintptr_t)__builtin_return_address(0));
    uint64_t begin = 0xC0000000ull + guard.offset, end = begin + guard.allocation_size;
    if (ea >= end || (span <= UINT64_MAX - ea && (uint64_t)ea + span <= begin)) return;
    mode9_access_probe_unsupported(0xA000u + op, ea, span,
                                  (uintptr_t)__builtin_return_address(0));
}

/* scenario 0 is a genuine whole-clear control. Other scenarios invalidate
 * provenance using guest state while exercising the same real GPU backend. */
static void setup(unsigned scenario)
{
    if (scenario == 2) REQUIRE(setenv("PS3RECOMP_ENG_RECT_CLEAR", "0", 1) == 0);
    REQUIRE(cellGcmInit(0x10000, 0x100000, 0x20000000) == 0);
    REQUIRE(cellGcmMapEaIoAddress(0xC0700000u, 0x800000u, 0x400000u) == 0);
    rsx_vkb_set_strict(1);
    REQUIRE(rsx_vkb_init(W, H, "observer-refusal-fixture") == 0);
    rsx_vkb_display_buffer(0, 0, 5120, W, H);
    M(0x0194, 0xFEED0000u); M(0x0198, 0xFEED0000u);
    M(0x0210, 0); M(0x0214, OFF); M(0x020C, 5120); M(0x022C, 5120);
    M(0x0208, scenario == 9 ? 0x090A3148u : 0x090A0148u);
    M(0x0220, 1);
    M(0x0200, ((scenario == 4 ? W / 2 : W) << 16) | (scenario == 5 ? 8u : 0));
    M(0x0204, H << 16);
    M(0x08C0, (scenario == 2 ? W / 2 : W) << 16); M(0x08C4, H << 16);
    M(0x032C, scenario == 1 ? 0 : 0xFF);
    M(0x1D8C, scenario == 6 ? 0xFFFFFF01u : 0xFFFFFF00u);
    M(0x1D90, 0x00333333u); M(0x1D94, scenario == 7 ? 0xF1 : 0xF3);
}

static void verify_image(const char* path)
{
    FILE* f = fopen(path, "rb"); REQUIRE(f);
    char magic[3]; unsigned w, h, maximum;
    REQUIRE(fscanf(f, "%2s%u%u%u", magic, &w, &h, &maximum) == 4);
    REQUIRE(!strcmp(magic, "P6") && w == W && h == H && maximum == 255);
    fgetc(f);
    for (unsigned p = 0; p < W * H; p++) {
        unsigned char rgb[3]; REQUIRE(fread(rgb, 1, 3, f) == 3);
        REQUIRE(rgb[0] == 0x33 && rgb[1] == 0x33 && rgb[2] == 0x33);
    }
    fclose(f);
}

int main(int argc, char** argv)
{
    REQUIRE(argc == 2 && argv[1][0] == '/');
    REQUIRE(mkdir(argv[1], 0700) == 0 || access(argv[1], F_OK) == 0);
    vm_base = mmap(NULL, 1ull << 32, PROT_READ | PROT_WRITE,
                   MAP_SHARED | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    REQUIRE(vm_base != MAP_FAILED); ppu_vm_size = UINT32_MAX;
    uint8_t* backing = vm_base + 0xC0000000ull + OFF;
    for (unsigned scenario = 0; scenario < 10; scenario++) {
        memset(backing, 0xA5, SIZE);
        pid_t child = fork(); REQUIRE(child >= 0);
        if (!child) {
            unsetenv("TJ_MODE9_ACCESS_PROBE");
            setup(scenario);
            if (scenario == 3)
                REQUIRE(rsx_draw_engine_bridge_exercise_observer(16) == 0); /* NULL rect callback */
            else if (scenario == 8)
                REQUIRE(rsx_draw_engine_bridge_exercise_observer(15) == 15); /* resize/fail/evict/reuse */
            else
                REQUIRE(rsx_draw_engine_bridge_exercise_observer(0) == (scenario == 0));
            rsx_vkb_shutdown(); _exit(0);
        }
        int status; REQUIRE(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
        for (unsigned i = 0; i < SIZE; i++) REQUIRE(backing[i] == 0xA5);
        printf("PASS clear provenance scenario %u (backing unchanged)\n", scenario);
    }
    for (unsigned op = 1; op <= 15; op++) {
        memset(backing, 0xA5, SIZE);
        char events_path[4096], image_path[4096];
        snprintf(events_path, sizeof events_path, "%s/gpu-%u.bin", argv[1], op);
        snprintf(image_path, sizeof image_path, "%s/control-%u.ppm", argv[1], op);
        unlink(events_path); unlink(image_path);
        pid_t child = fork(); REQUIRE(child >= 0);
        if (!child) {
            setup(0);
            uint32_t first = rsx_draw_engine_bridge_exercise_observer(VKB_OBS_TEXTURE_CACHE);
            REQUIRE(first && first == rsx_draw_engine_bridge_exercise_observer(VKB_OBS_TEXTURE_CACHE));
            REQUIRE(rsx_draw_engine_bridge_dump_clear(0, image_path) == 0);
            verify_image(image_path);
            REQUIRE(setenv("TJ_MODE9_ACCESS_PROBE", events_path, 1) == 0);
            mode9_access_probe_tile(2, 0, OFF, SIZE, 5120, 9, 0, 3, 1);
            mode9_probe_event snapshot; REQUIRE(mode9_access_probe_snapshot(&snapshot) == 1);
            rsx_draw_engine_bridge_set_access_observer(observer);
            if (op == 15) /* MAIN IO alias resolves to the exact same protected LOCAL EA. */
                rsx_draw_engine_guest_read(1, 0x840000, 5120, W, H);
            else
                rsx_draw_engine_bridge_exercise_observer(op);
            _exit(100);
        }
        int status; REQUIRE(waitpid(child, &status, 0) == child && WIFEXITED(status));
        REQUIRE(WEXITSTATUS(status) == 87);
        int fd = open(events_path, O_RDONLY); REQUIRE(fd >= 0);
        mode9_probe_event e[2]; REQUIRE(read(fd, e, sizeof e) == sizeof e);
        char tail; REQUIRE(read(fd, &tail, 1) == 0); close(fd);
        REQUIRE(e[0].event == MODE9_EVENT_ARM && e[1].event == MODE9_EVENT_UNSUPPORTED);
        unsigned expected_op = op == 15 ? VKB_OBS_GUEST_POINTER : op;
        REQUIRE(e[1].signal_code == 0xA000u + expected_op && e[1].generation == e[0].generation);
        for (unsigned i = 0; i < SIZE; i++) REQUIRE(backing[i] == 0xA5);
        printf("PASS GPU observer %u terminal-before-consumption (cache seeded, real grey GPU image, exact epoch, backing unchanged)\n", op);
    }
    puts("GPU observer boundary: PASS; device_initializations=25 provenance_controls=10 observer_controls=15; logical completion admission remains REFUSED");
    REQUIRE(munmap(vm_base, 1ull << 32) == 0);
    return 0;
}
