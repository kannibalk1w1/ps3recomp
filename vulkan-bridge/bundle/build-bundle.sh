#!/usr/bin/env bash
# Build the upstream (e85647a) Vulkan RSX backend + shared draw engine as ONE
# isolated relocatable object whose only global definitions are an explicit
# whitelist. Upstream sources are read in place and never modified.
#
# Output: out/rsx_vk_engine_bundle.o, plus reports:
#   out/undefined.txt   symbols the bundle needs from its host (patched runtime + libc/libs)
#   out/exported.txt    the global symbols the bundle defines after localisation
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
R="$(cd "$HERE/../../.." && pwd)"
# Pinned inputs, next to this ps3recomp checkout by default (see README.md):
#   PS3RECOMP_UPSTREAM_DIR  sp00nznet/ps3recomp at e85647a (read only)
#   VULKAN_HEADERS_DIR      KhronosGroup/Vulkan-Headers at 27673755
U="${PS3RECOMP_UPSTREAM_DIR:-$R/ps3recomp-upstream}"
VKH="${VULKAN_HEADERS_DIR:-$R/research/Vulkan-Headers}"
for d in "$U" "$VKH"; do
  [ -d "$d/.git" ] || [ -f "$d/.git" ] || { echo "missing pinned checkout $d: see vulkan-bridge/README.md" >&2; exit 1; }
done
V="$U/libs/video"
OUT="${BUNDLE_OUT:-$HERE/out}"; OBJ="$OUT/obj"
mkdir -p "$OBJ"
PIN=e85647a33ce5f9391788f0e3f52ab395a7fe6a89
test "$(git -C "$U" rev-parse HEAD)" = "$PIN" || { echo "Unexpected upstream revision" >&2; exit 1; }
git -C "$U" diff --quiet HEAD -- libs/video include || { echo "Upstream video/headers modified" >&2; exit 1; }
VK_HEADERS_PIN=27673755cc88467e5d201001df7152475275a97f
test "$(git -C "$VKH" rev-parse HEAD)" = "$VK_HEADERS_PIN" || { echo "Unexpected Vulkan headers revision" >&2; exit 1; }
git -C "$VKH" diff --quiet HEAD -- include || { echo "Vulkan headers modified" >&2; exit 1; }
# Derivative lives in ignored output, never in the pinned source checkout.
cp "$V/rsx_draw_engine.c" "$OUT/rsx_draw_engine.c"
cp "$V/rsx_fp_decompiler.c" "$OUT/rsx_fp_decompiler.c"
cp "$V/rsx_vulkan_backend.c" "$OUT/rsx_vulkan_backend.c"
cp "$V/rsx_vertex_compact.c" "$OUT/rsx_vertex_compact.c"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-bridge-evidence.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-logical-observer.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-render-parity.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-feedback-blend.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-clip-origin.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-transfer-blend.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-post-aa.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-render-scale.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-depth-sample.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-scale-box.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-gpu-copy.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-texture-hook.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-gpu-kick.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-defer-destroy.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-merge-passes.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-cpu-hot-paths.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-program-cache.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-vector-fetch.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-live-quality.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-surface-crop.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-clear-channels.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-kick-buffers.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-ui-layer.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-fsr.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-wide.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-stale-blend.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-frame-rings.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-depth-feedback.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-hud.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-bulk-constants.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-constant-rows.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-kept-geometry.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-state-once.patch"
patch --silent -d "$OUT" -p1 < "$HERE/../patches/upstream-shared-sets.patch"
CC="${CC:-clang}"; CXX="${CXX:-clang++}"
INC=(-I"$U/include" -I"$V" -I"$HERE/../bridge" -I"$U/runtime/spu" -I"$VKH/include" -isystem /usr/include/SDL2)
DEF=(-DGLSLANG_IS_SHARED_LIBRARY=1 -DPS3RECOMP_RSX_VULKAN -D_GNU_SOURCE -DPS3RECOMP_HAVE_SPIRV_TRANSLATION=1)
CFL=(-O2 -fPIC -fno-strict-aliasing -ffp-contract=off -msse4.1 -Wall -Wextra -Wno-unused-parameter)

C_SRCS=(rsx_vulkan_backend rsx_draw_engine rsx_dispatch rsx_vertex_fetch rsx_texture_layout rsx_vertex_compact rsx_tiling rsx_fp_decompiler rsx_vp_decompiler)
objs=()
for f in "${C_SRCS[@]}"; do
  src="$V/$f.c"
  if [ "$f" = rsx_draw_engine ]; then src="$OUT/rsx_draw_engine.c"; fi
  if [ "$f" = rsx_fp_decompiler ]; then src="$OUT/rsx_fp_decompiler.c"; fi
  if [ "$f" = rsx_vulkan_backend ]; then src="$OUT/rsx_vulkan_backend.c"; fi
  if [ "$f" = rsx_vertex_compact ]; then src="$OUT/rsx_vertex_compact.c"; fi
  "$CC" -c -std=gnu17 "${CFL[@]}" "${DEF[@]}" "${INC[@]}" "$src" -o "$OBJ/$f.o" 2> "$OBJ/$f.log"
  objs+=("$OBJ/$f.o")
done
"$CXX" -c -std=gnu++20 -O2 -fPIC -fno-strict-aliasing -ffp-contract=off -msse4.1 "${DEF[@]}" "${INC[@]}" \
  "$V/rsx_shader_spirv.cpp" -o "$OBJ/rsx_shader_spirv.o" 2> "$OBJ/rsx_shader_spirv.log"
objs+=("$OBJ/rsx_shader_spirv.o")

ld -r -o "$OUT/bundle.raw.o" "${objs[@]}"
# Localised C++ COMDAT signatures still participate in linker deduplication.
# Give every private global definition (including every weak COMDAT signature)
# a bundle-specific name BEFORE localisation, so a host template instantiation
# cannot discard a section to which a local relocation still points.
nm -g --defined-only "$OUT/bundle.raw.o" > "$OUT/defined.raw.txt"
awk 'NR==FNR { keep[$1]=1; next } NF >= 3 && !($3 in keep) { print $3, "rsx_vkb_private_" $3 }' \
  "$HERE/exports.txt" "$OUT/defined.raw.txt" > "$OUT/private-redefine.txt"
objcopy --redefine-syms="$OUT/private-redefine.txt" "$OUT/bundle.raw.o" "$OUT/bundle.private.o"
# Keep only the bridge surface global; everything else (decompilers, dispatch,
# helpers, rsx_set_backend callers' private statics) becomes file-local, so it
# can never collide with or be resolved against the patched runtime's
# identically named but differently shaped symbols.
# Upstream's references to runtime symbols whose patched counterpart is absent
# or ABI-different are redirected to bridge-owned names (see redefine.txt):
# rsx_set_backend/rsx_get_backend would otherwise hand the patched runtime
# upstream's SHORTER rsx_backend struct (no bind_vertex_texture /
# defer_texture_label), which the patched FIFO would read past the end of.
objcopy --redefine-syms="$HERE/redefine.txt" --keep-global-symbols="$HERE/exports.txt" \
  "$OUT/bundle.private.o" "$OUT/rsx_vk_engine_bundle.o"
nm -u "$OUT/rsx_vk_engine_bundle.o" | awk '{print $2}' | sort -u > "$OUT/undefined.txt"
nm -g --defined-only "$OUT/rsx_vk_engine_bundle.o" | awk '{print $3}' | sort -u > "$OUT/exported.txt"
{
  echo "upstream=$PIN"
  echo "vulkan_headers=$VK_HEADERS_PIN"
  "$CC" --version | head -1
  "$CXX" --version | head -1
  ld --version | head -1
  sha256sum "$HERE/../patches/upstream-bridge-evidence.patch" "$HERE/../patches/upstream-logical-observer.patch" "$HERE/../patches/upstream-render-parity.patch" "$HERE/../patches/upstream-feedback-blend.patch" "$HERE/../patches/upstream-clip-origin.patch" "$HERE/../patches/upstream-transfer-blend.patch" "$HERE/../patches/upstream-post-aa.patch" "$HERE/../patches/upstream-render-scale.patch" "$HERE/../patches/upstream-depth-sample.patch" "$HERE/../patches/upstream-scale-box.patch" "$HERE/../patches/upstream-gpu-copy.patch" "$HERE/../patches/upstream-texture-hook.patch" "$HERE/../patches/upstream-gpu-kick.patch" "$HERE/../patches/upstream-defer-destroy.patch" "$HERE/../patches/upstream-merge-passes.patch" "$HERE/../patches/upstream-cpu-hot-paths.patch" "$HERE/../bridge/rsx_vk_post_aa.spv.h" "$HERE/../bridge/rsx_vk_depth_argb.spv.h" "$HERE/../bridge/rsx_vk_box_down.spv.h" "$HERE/../bridge/rsx_vk_engine_observer.h" "$HERE/exports.txt" "$HERE/redefine.txt" "$OUT/rsx_vk_engine_bundle.o"
} > "$OUT/manifest.txt"
echo "bundle: $(wc -l < "$OUT/exported.txt") exported, $(wc -l < "$OUT/undefined.txt") undefined"
