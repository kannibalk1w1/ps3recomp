# Opt-in from ps3recomp; upstream remains a pinned, isolated object bundle.
find_program(GRAPHICS_BASH bash REQUIRED)
find_program(GRAPHICS_CLANG clang REQUIRED)
find_program(GRAPHICS_CLANGXX clang++ REQUIRED)
set(GRAPHICS_BUNDLE "${CMAKE_CURRENT_BINARY_DIR}/bundle/rsx_vk_engine_bundle.o")
# Pinned inputs (README.md): upstream ps3recomp e85647a and Vulkan-Headers 27673755.
get_filename_component(GRAPHICS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(PS3RECOMP_UPSTREAM_DIR "${GRAPHICS_ROOT}/ps3recomp-upstream" CACHE PATH
    "sp00nznet/ps3recomp checkout at e85647a for the Vulkan bridge bundle")
set(VULKAN_HEADERS_DIR "${GRAPHICS_ROOT}/research/Vulkan-Headers" CACHE PATH
    "KhronosGroup/Vulkan-Headers checkout at 27673755 for the Vulkan bridge bundle")
foreach(dir PS3RECOMP_UPSTREAM_DIR VULKAN_HEADERS_DIR)
    if(NOT EXISTS "${${dir}}/.git")
        message(FATAL_ERROR "Vulkan bridge: ${dir} (${${dir}}) is not a git checkout; see ${CMAKE_CURRENT_SOURCE_DIR}/README.md")
    endif()
endforeach()
file(GLOB GRAPHICS_UPSTREAM_INPUTS CONFIGURE_DEPENDS
    "${PS3RECOMP_UPSTREAM_DIR}/libs/video/*.c"
    "${PS3RECOMP_UPSTREAM_DIR}/libs/video/*.cpp"
    "${PS3RECOMP_UPSTREAM_DIR}/libs/video/*.h")
add_custom_command(OUTPUT "${GRAPHICS_BUNDLE}"
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/bundle/rsx_draw_engine.c"
               "${CMAKE_CURRENT_BINARY_DIR}/bundle/rsx_vulkan_backend.c"
               "${CMAKE_CURRENT_BINARY_DIR}/bundle/rsx_fp_decompiler.c"
    COMMAND "${CMAKE_COMMAND}" -E env
        "CC=${GRAPHICS_CLANG}" "CXX=${GRAPHICS_CLANGXX}"
        "BUNDLE_OUT=${CMAKE_CURRENT_BINARY_DIR}/bundle"
        "PS3RECOMP_UPSTREAM_DIR=${PS3RECOMP_UPSTREAM_DIR}" "VULKAN_HEADERS_DIR=${VULKAN_HEADERS_DIR}"
        "${GRAPHICS_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/bundle/build-bundle.sh"
    DEPENDS ${GRAPHICS_UPSTREAM_INPUTS}
        bundle/build-bundle.sh bundle/exports.txt bundle/redefine.txt
        patches/upstream-bridge-evidence.patch
        patches/upstream-logical-observer.patch bridge/rsx_vk_engine_observer.h
        patches/upstream-render-parity.patch
        patches/upstream-feedback-blend.patch patches/upstream-clip-origin.patch
        patches/upstream-transfer-blend.patch
        patches/upstream-post-aa.patch patches/upstream-render-scale.patch patches/upstream-depth-sample.patch patches/upstream-scale-box.patch patches/upstream-gpu-copy.patch patches/upstream-texture-hook.patch patches/upstream-gpu-kick.patch patches/upstream-defer-destroy.patch patches/upstream-merge-passes.patch patches/upstream-cpu-hot-paths.patch patches/upstream-program-cache.patch patches/upstream-vector-fetch.patch patches/upstream-live-quality.patch patches/upstream-surface-crop.patch patches/upstream-clear-channels.patch patches/upstream-kick-buffers.patch patches/upstream-ui-layer.patch patches/upstream-fsr.patch patches/upstream-wide.patch patches/upstream-stale-blend.patch patches/upstream-frame-rings.patch patches/upstream-depth-feedback.patch patches/upstream-hud.patch patches/upstream-bulk-constants.patch patches/upstream-constant-rows.patch patches/upstream-kept-geometry.patch patches/upstream-state-once.patch patches/upstream-shared-sets.patch bridge/rsx_vk_post_aa.spv.h bridge/rsx_vk_depth_argb.spv.h bridge/rsx_vk_box_down.spv.h bridge/rsx_vk_sharp_up.spv.h bridge/rsx_vk_fsr1.spv.h
    VERBATIM)
set_source_files_properties("${GRAPHICS_BUNDLE}" PROPERTIES
    GENERATED TRUE EXTERNAL_OBJECT TRUE)
add_library(ps3recomp_vulkan_bridge STATIC
    bridge/rsx_vk_bridge.c bridge/rsx_vk_bridge_tap.c "${GRAPHICS_BUNDLE}")
target_include_directories(ps3recomp_vulkan_bridge PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/bridge"
    "${CMAKE_CURRENT_SOURCE_DIR}/../libs/video")
target_link_libraries(ps3recomp_vulkan_bridge PUBLIC ps3recomp_runtime)
foreach(component SPIRV glslang SPIRV-Tools-opt SPIRV-Tools glslang-default-resource-limits)
    string(MAKE_C_IDENTIFIER "${component}" component_id)
    find_library(GRAPHICS_${component_id} NAMES "${component}" REQUIRED)
    target_link_libraries(ps3recomp_vulkan_bridge PUBLIC "${GRAPHICS_${component_id}}")
endforeach()
set_target_properties(ps3recomp_vulkan_bridge PROPERTIES LINKER_LANGUAGE CXX)

if(PS3RECOMP_BUILD_GRAPHICS_TESTS)
    enable_testing()
    add_executable(test_graphics_fifo tests/test_fifo_tap_vk.c tests/host_stubs.c tests/host_comdat.cpp)
    add_executable(test_graphics_bridge tests/test_bridge_vk.c tests/host_stubs.c)
    add_executable(test_graphics_fog_dummy tests/test_fog_dummy_vk.c tests/host_stubs.c)
    add_executable(test_graphics_postprocess_transfer tests/test_postprocess_transfer_vk.c tests/host_stubs.c)
    foreach(test test_graphics_fifo test_graphics_bridge test_graphics_fog_dummy test_graphics_postprocess_transfer)
        target_include_directories(${test} PRIVATE
            "${PS3RECOMP_UPSTREAM_DIR}/libs/video")
        target_link_libraries(${test} PRIVATE ps3recomp_vulkan_bridge)
        set_target_properties(${test} PROPERTIES LINKER_LANGUAGE CXX)
        add_test(NAME ${test} COMMAND ${test})
        set_tests_properties(${test} PROPERTIES TIMEOUT 60)
    endforeach()
    add_test(NAME test_graphics_development_policy COMMAND test_graphics_fog_dummy --development-profile)
    set_tests_properties(test_graphics_bridge PROPERTIES ENVIRONMENT
        "GRAPHICS_DIAG_TEST_PATH=${CMAKE_CURRENT_BINARY_DIR}/diagnostic-clear.ppm")
    add_executable(test_graphics_fp_fog_layout tests/test_fp_fog_layout.c
        "${CMAKE_CURRENT_BINARY_DIR}/bundle/rsx_fp_decompiler.c")
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/bundle/rsx_fp_decompiler.c"
        PROPERTIES GENERATED TRUE)
    add_dependencies(test_graphics_fp_fog_layout ps3recomp_vulkan_bridge)
    target_include_directories(test_graphics_fp_fog_layout PRIVATE
        "${PS3RECOMP_UPSTREAM_DIR}/include"
        "${PS3RECOMP_UPSTREAM_DIR}/libs/video")
    target_link_libraries(test_graphics_fp_fog_layout PRIVATE m)
    add_test(NAME test_graphics_fp_fog_layout COMMAND test_graphics_fp_fog_layout)
    add_executable(test_graphics_shader_packer tests/probe_shader_packer.c)
    target_include_directories(test_graphics_shader_packer PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../libs/video")
    target_link_libraries(test_graphics_shader_packer PRIVATE ps3recomp_runtime)
    add_test(NAME test_graphics_shader_packer COMMAND test_graphics_shader_packer)
    add_executable(test_graphics_reset_image tests/test_reset_image.c)
    target_include_directories(test_graphics_reset_image PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../libs/video")
    target_link_libraries(test_graphics_reset_image PRIVATE ps3recomp_runtime)
    add_test(NAME test_graphics_reset_image COMMAND test_graphics_reset_image)
    add_executable(test_graphics_interrupt_owner tests/test_interrupt_owner.c tests/host_stubs.c)
    target_include_directories(test_graphics_interrupt_owner PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../libs/video")
    target_link_libraries(test_graphics_interrupt_owner PRIVATE ps3recomp_runtime)
    add_test(NAME test_graphics_interrupt_owner COMMAND test_graphics_interrupt_owner)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../runtime/memory/mode9_access_probe.h")
        # Compile just GCM with the opt-in seam; the test supplies a recording
        # probe and links the normal runtime, leaving production diagnostics off.
        add_executable(test_graphics_tile_probe_lifecycle
            tests/test_tile_probe_lifecycle.c tests/host_stubs.c
            "${CMAKE_CURRENT_SOURCE_DIR}/../libs/video/cellGcmSys.c")
        target_compile_definitions(test_graphics_tile_probe_lifecycle PRIVATE
            PS3RECOMP_MODE9_ACCESS_PROBE)
        target_link_libraries(test_graphics_tile_probe_lifecycle PRIVATE ps3recomp_runtime)
        add_test(NAME test_graphics_tile_probe_lifecycle COMMAND test_graphics_tile_probe_lifecycle)
        add_executable(test_graphics_gpu_observer_boundary
            tests/test_gpu_observer_boundary.c tests/host_stubs.c
            "${CMAKE_CURRENT_SOURCE_DIR}/../runtime/memory/mode9_access_probe.c"
            tests/io_wrappers.c)
        target_include_directories(test_graphics_gpu_observer_boundary PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/../runtime/memory")
        target_compile_definitions(test_graphics_gpu_observer_boundary PRIVATE
            PS3RECOMP_MODE9_ACCESS_PROBE)
        target_link_libraries(test_graphics_gpu_observer_boundary PRIVATE ps3recomp_vulkan_bridge)
        foreach(wrapped read write pread pwrite fread fwrite _exit mmap mprotect munmap
                send recv sendto recvfrom setsockopt getsockopt process_vm_readv
                getaddrinfo gethostbyname)
            target_link_options(test_graphics_gpu_observer_boundary PRIVATE "-Wl,--wrap=${wrapped}")
        endforeach()
        set_target_properties(test_graphics_gpu_observer_boundary PROPERTIES LINKER_LANGUAGE CXX)
        add_test(NAME test_graphics_gpu_observer_boundary COMMAND test_graphics_gpu_observer_boundary
            "${CMAKE_CURRENT_BINARY_DIR}/gpu-observer-events")
        set_tests_properties(test_graphics_gpu_observer_boundary PROPERTIES TIMEOUT 90)
    endif()
endif()
