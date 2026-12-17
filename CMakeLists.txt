cmake_minimum_required(VERSION 3.20)
project(ps3recomp_runtime
    VERSION 0.3.0
    LANGUAGES C CXX
    DESCRIPTION "ps3recomp - Static recompilation runtime for PS3 games"
)

# ---------------------------------------------------------------------------
# Standards
# ---------------------------------------------------------------------------
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(PS3RECOMP_BUILD_TESTS "Build unit tests" OFF)
option(PS3RECOMP_RSX_VULKAN_BRIDGE "Build the pinned Linux Vulkan FIFO adapter" OFF)
option(PS3RECOMP_BUILD_GRAPHICS_TESTS "Build real Vulkan FIFO adapter tests" OFF)
# Compile the runtime library with the same private definitions the Tokyo
# Jungle title build adds (tokyojungle/CMakeLists.txt: image17 DMA callback,
# MAIN write gate, prompt art). The title's cellGcmSys requires the first two,
# so a standalone library build reproduces the title configuration only with
# this ON. OFF keeps the historical standalone behaviour.
option(PS3RECOMP_TITLE_RUNTIME_DEFS
       "Build ps3recomp_runtime with the Tokyo Jungle title's private defines" OFF)

# ---------------------------------------------------------------------------
# Collect source files
# ---------------------------------------------------------------------------

# HLE library sources
file(GLOB_RECURSE HLE_SOURCES
    "libs/system/*.c"
    "libs/filesystem/*.c"
    "libs/input/*.c"
    "libs/audio/*.c"
    "libs/video/*.c"
    "libs/network/*.c"
    "libs/spurs/*.c"
    "libs/sync/*.c"
    "libs/codec/*.c"
    "libs/font/*.c"
    "libs/misc/*.c"
    "libs/hardware/*.c"
)
# Exclude test harnesses (e.g. libs/video/tests/*): they define their own main().
list(FILTER HLE_SOURCES EXCLUDE REGEX "/tests/")

# Runtime core (syscalls, PPU, SPU, memory)
file(GLOB_RECURSE RUNTIME_SOURCES
    "runtime/*.c"
    "runtime/*.cpp"
)
# Exclude:
#  - test harnesses (runtime/*/tests/*): they have their own main() and #include
#    per-game generated headers (spu_recomp.h) that a plain library build lacks.
#  - the PPU boot scaffold (runtime/ppu/, runtime/host/): these are compiled
#    per-game against the lifter-generated ppu_recomp.h (and the game's RSX/D3D12
#    backend), not as part of the game-agnostic runtime library. See
#    docs/PPU_RECOMP.md.
list(FILTER RUNTIME_SOURCES EXCLUDE REGEX "/tests/|/runtime/ppu/|/runtime/host/")

# ---------------------------------------------------------------------------
# Static library
# ---------------------------------------------------------------------------
add_library(ps3recomp_runtime STATIC
    ${HLE_SOURCES}
    ${RUNTIME_SOURCES}
)

target_include_directories(ps3recomp_runtime PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

# HLE modules include their own headers
target_include_directories(ps3recomp_runtime PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/system"
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/filesystem"
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/input"
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/audio"
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/video"
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/network"
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/spurs"
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/sync"
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/codec"
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/font"
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/misc"
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/spu"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

if(PS3RECOMP_TITLE_RUNTIME_DEFS)
    target_compile_definitions(ps3recomp_runtime PRIVATE
        PS3RECOMP_SPU_DMA_IMAGE17_CALLBACK
        PS3RECOMP_SPU_MAIN_WRITE_GATE
        PS3RECOMP_PROMPT_ART)
endif()

# Platform-specific link libraries
if(WIN32)
    target_link_libraries(ps3recomp_runtime PRIVATE
        ws2_32      # Winsock for network modules
        xinput      # XInput for gamepad
        ole32       # COM for WASAPI audio
        bcrypt      # BCryptGenRandom for SSL RNG
    )
else()
    # POSIX hosts: cellPad/cellAudio select their SDL2 backends off Windows
    # (#include <SDL2/SDL.h>), the runtime uses pthreads throughout
    # (runtime/platform/win32_compat.c, sys_* syscalls, SPU/SPURS workers),
    # libm for the SPU/RSX float helpers and libdl for the glibc stack probe.
    # PUBLIC: a static archive carries no link dependencies of its own, so
    # every consumer must link these too.
    find_package(Threads REQUIRED)
    find_package(SDL2 CONFIG QUIET)
    if(NOT TARGET SDL2::SDL2)
        find_package(PkgConfig QUIET)
        if(PKG_CONFIG_FOUND)
            pkg_check_modules(PS3RECOMP_SDL2 IMPORTED_TARGET sdl2)
        endif()
        if(TARGET PkgConfig::PS3RECOMP_SDL2)
            add_library(SDL2::SDL2 ALIAS PkgConfig::PS3RECOMP_SDL2)
        else()
            message(FATAL_ERROR
                "SDL2 development files not found: the non-Windows cellPad and "
                "cellAudio backends require SDL2 (install SDL2 or set SDL2_DIR).")
        endif()
    endif()
    target_link_libraries(ps3recomp_runtime PUBLIC
        SDL2::SDL2 Threads::Threads m ${CMAKE_DL_LIBS})
endif()

# ---------------------------------------------------------------------------
# Compiler flags
# ---------------------------------------------------------------------------
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ps3recomp_runtime PRIVATE
        -Wall -Wextra -Wno-unused-parameter
        -fno-strict-aliasing
    )
elseif(MSVC)
    target_compile_options(ps3recomp_runtime PRIVATE
        /W3 /wd4100 /wd4244 /wd4267 /wd4996
        /Zc:__cplusplus
        /experimental:c11atomics   # Enable C11 <stdatomic.h> support
    )
    target_compile_definitions(ps3recomp_runtime PRIVATE
        _CRT_SECURE_NO_WARNINGS
    )
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(PS3RECOMP_BUILD_TESTS)
    include(CTest)
    if(WIN32)
        add_executable(test_d3d12_depth_sample
            libs/video/tests/test_d3d12_depth_sample.c
            libs/video/rsx_d3d12_depth_sample.c)
        target_link_libraries(test_d3d12_depth_sample PRIVATE d3d12 d3dcompiler)
        add_test(NAME d3d12_depth_sample COMMAND test_d3d12_depth_sample)
        set_tests_properties(d3d12_depth_sample PROPERTIES TIMEOUT 30)
    endif()
    add_executable(test_fp_decompiler
        libs/video/tests/test_fp_decompiler.c
        libs/video/rsx_fp_decompiler.c
        libs/video/rsx_vp_decompiler.c
    )
    target_include_directories(test_fp_decompiler PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/libs/video"
    )
    add_test(NAME fp_decompiler COMMAND test_fp_decompiler)
    add_executable(spu_interp_selftest
        runtime/spu/tests/spu_interp_selftest.c
        runtime/spu/spu_interp.c
    )
    target_include_directories(spu_interp_selftest PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/runtime/spu"
    )
    if(UNIX)
        target_link_libraries(spu_interp_selftest PRIVATE m)
    endif()
    add_test(NAME spu_interp_selftest COMMAND spu_interp_selftest)
    add_subdirectory(tests/sync_stress)
    add_subdirectory(tests/spurs_event_flag)
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
if(PS3RECOMP_RSX_VULKAN_BRIDGE)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "The staged Vulkan bridge currently supports Linux only")
    endif()
    if(PS3RECOMP_BUILD_GRAPHICS_TESTS)
        enable_testing()
    endif()
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../experiments/graphics"
                     "${CMAKE_CURRENT_BINARY_DIR}/graphics")
endif()

install(TARGETS ps3recomp_runtime
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
)

install(DIRECTORY include/ps3emu
    DESTINATION include
    FILES_MATCHING PATTERN "*.h"
)

# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------
message(STATUS "")
message(STATUS "ps3recomp runtime v${PROJECT_VERSION}")
message(STATUS "  C compiler:   ${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION}")
message(STATUS "  C++ compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  Build type:   ${CMAKE_BUILD_TYPE}")
message(STATUS "")
