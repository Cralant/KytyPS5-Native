// SPDX-License-Identifier: GPL-2.0-only
#ifndef EMULATOR_SRC_GRAPHICS_NATIVE_GPU_NATIVESHADERPATCHES_H_
#define EMULATOR_SRC_GRAPHICS_NATIVE_GPU_NATIVESHADERPATCHES_H_
#include <cstdint>
#include <optional>
namespace Libs::Graphics {
struct Shader;
namespace NativeGpu {
struct NativeVgprPlan {
	uint32_t original_count, resource1;
};
inline std::optional<NativeVgprPlan> PlanNativeVgprs(uint32_t resource1, uint32_t wave_size,
                                                     uint32_t extra) {
	if (wave_size != 32 && wave_size != 64) return std::nullopt;
	const uint32_t granule  = wave_size == 32 ? 8 : 4;
	const uint32_t original = ((resource1 & 0x3fu) + 1) * granule;
	if (original > 256 || extra > 256 - original) return std::nullopt;
	const uint32_t encoded = (original + extra + granule - 1) / granule - 1;
	return NativeVgprPlan {original, (resource1 & ~0x3fu) | encoded};
}
// Original shaders are untouched unless native primary mode needs a supported
// replacement. Patched code is immutable, GPU-mapped, cached and process-lived.
bool PrepareNativeShader(Shader* shader, uint32_t* patched_size);
// Patched copies live in host memory at 0xFC00000000-0xFF00000000 (the arena, or a mapping each): not guest memory,
// and a read of it through the guest paths fails.
inline bool PatchedShaderAddress(uint64_t address) {
	return address >= 0x000000FC00000000ULL && address < 0x000000FF00000000ULL;
}
// For an address in that range: true, with the code hash of the title's shader the copy was made from (FNV-1a 64 over
// its first 64 dwords; 0 when the address holds no patched copy or the title's code is shorter). False elsewhere.
bool PatchedShaderTitleHash(uint64_t address, uint64_t* hash);
} // namespace NativeGpu
} // namespace Libs::Graphics
#endif
