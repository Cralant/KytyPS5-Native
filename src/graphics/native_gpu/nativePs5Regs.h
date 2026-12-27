#ifndef EMULATOR_GRAPHICS_NATIVE_GPU_NATIVEPS5REGS_H_
#define EMULATOR_GRAPHICS_NATIVE_GPU_NATIVEPS5REGS_H_

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace Libs::Graphics::NativeGpu {

// KYTY_NATIVE_GPU_PS5_REGS, read here for everyone who acts on it: the graphics VMID's registers (nativeShadow.cpp,
// InitPs5Regs, which describes each setting) and the KFD process's memory policy (gemBacking.h, KfdAlignDwordWanted).
inline constexpr uint32_t kPs5GfxPipe = 1u, kPs5Accum = 2u, kPs5KfdGds = 4u, kPs5ShMem = 8u, kPs5Hqd = 16u, kPs5Golden = 32u,
                          kPs5Align = 64u;
// The list in primary mode when the variable is unset or empty. A list of its own replaces it whole: one without "align"
// leaves the alignment mode as amdgpu and KFD set it.
inline constexpr const char* kPs5RegsDefault = "hqd,kfd_gds,shmem,align";

// The settings `value` (the variable, null when unset) asks for; `unknown`, when given, gets the names it does not know,
// separated by commas.
inline uint32_t ParsePs5Regs(const char* value, bool primary, std::string* unknown = nullptr) {
	if ((value == nullptr || value[0] == '\0') && primary) {
		value = kPs5RegsDefault;
	}
	if (value == nullptr) {
		return 0;
	}
	static constexpr std::pair<std::string_view, uint32_t> kNames[] = {
	    {"0", 0u},
	    {"all", kPs5GfxPipe | kPs5Accum | kPs5KfdGds},
	    {"1", kPs5GfxPipe | kPs5Accum | kPs5KfdGds},
	    {"gfx_pipe", kPs5GfxPipe},
	    {"accum", kPs5Accum},
	    {"kfd_gds", kPs5KfdGds},
	    {"shmem", kPs5ShMem},
	    {"hqd", kPs5Hqd},
	    {"golden", kPs5Golden},
	    {"align", kPs5Align}};
	uint32_t               regs = 0;
	const std::string_view list = value;
	for (size_t pos = 0; pos <= list.size();) {
		const size_t           end  = std::min(list.find(',', pos), list.size());
		const std::string_view name = list.substr(pos, end - pos);
		pos                         = end + 1;
		const auto* it = std::find_if(std::begin(kNames), std::end(kNames), [&](const auto& n) { return name == n.first; });
		if (it != std::end(kNames)) {
			regs |= it->second;
		} else if (!name.empty() && unknown != nullptr) {
			*unknown += (unknown->empty() ? "" : ",") + std::string(name);
		}
	}
	return regs;
}

// The settings of this process.
inline uint32_t Ps5RegsWanted(std::string* unknown = nullptr) {
	const char* primary = std::getenv("KYTY_NATIVE_GPU_PRIMARY");
	return ParsePs5Regs(std::getenv("KYTY_NATIVE_GPU_PS5_REGS"), primary != nullptr && primary[0] != '\0' && primary[0] != '0', unknown);
}

} // namespace Libs::Graphics::NativeGpu

#endif
