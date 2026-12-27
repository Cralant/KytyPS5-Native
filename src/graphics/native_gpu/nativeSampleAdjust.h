// SPDX-License-Identifier: GPL-2.0-only
#ifndef EMULATOR_SRC_GRAPHICS_NATIVE_GPU_NATIVESAMPLEADJUST_H_
#define EMULATOR_SRC_GRAPHICS_NATIVE_GPU_NATIVESAMPLEADJUST_H_

#include <cstdint>
#include <span>
#include <string_view>

// The PS5's sample and gather opcodes with the adjustment flag (ImageOps.cpp, the _a entries): each is its ordinary gfx10
// opcode with bit 7 set, which is bit 0 of the instruction's first word. gfx1013's public ISA has none of them. A title
// that used the forms from 0xa8 up hung the gfx ring without the rewrite to the ordinary form (huntyh, #36). 0xa0 and 0xa5
// run on the BC-250 and give what 0x20 and 0x25 give (tools/bc250-native-probe/sample_adjust_probe.py; one mip, bilinear, no
// LOD or gradients), so they are left alone; one title we run without the rewrite has them (PPSA38500, seen in the shader
// scan; whether each was drawn is not shown). 0xa1 and 0xa6 were seen neither to run nor to hang. The ordinary form keeps the
// operands and the length; that it does what the PS5 does with the flag is not proven.
namespace Libs::Graphics::NativeGpu {

// KYTY_NATIVE_GPU_SAMPLE_ADJUST: which forms are rewritten.
enum class SampleAdjustForms : uint8_t {
	None,   // 0
	FromA8, // 1 or unset: the compare, offset and gather forms, 0xa0-0xa6 left as they are
	All,    // all: every form
};

// *unknown: the value is none of these (the default is used).
constexpr SampleAdjustForms ParseSampleAdjust(const char* value, bool* unknown = nullptr) {
	const std::string_view v = value != nullptr ? value : "";
	if (unknown != nullptr) *unknown = false;
	if (v == "0") return SampleAdjustForms::None;
	if (v.empty() || v == "1") return SampleAdjustForms::FromA8;
	if (v == "all") return SampleAdjustForms::All;
	if (unknown != nullptr) *unknown = true;
	return SampleAdjustForms::FromA8;
}

// image_sample_*_a 0xa0-0xbe and image_gather4_*_a 0xc0-0xde.
constexpr bool IsSampleAdjustOpcode(uint32_t op) {
	const uint32_t low = op & 7u;
	return op >= 0xa0u && op <= 0xdeu && (low == 0u || low == 1u || low == 5u || low == 6u);
}

constexpr bool SampleAdjustWanted(uint32_t op, SampleAdjustForms forms) {
	return forms != SampleAdjustForms::None && IsSampleAdjustOpcode(op) && (forms == SampleAdjustForms::All || op >= 0xa8u);
}

// Rewrites the wanted forms in `code` to their ordinary ones, in place and without moving a word. is_start(dw): whether an
// instruction begins there. Returns how many there were.
template <typename IsStart>
uint32_t RewriteSampleAdjust(std::span<uint32_t> code, SampleAdjustForms forms, IsStart&& is_start) {
	uint32_t sites = 0;
	if (forms == SampleAdjustForms::None) return sites;
	for (uint32_t dw = 0; dw < code.size(); ++dw) {
		const uint32_t w = code[dw];
		if ((w >> 26u) != 0x3cu || !is_start(dw)) continue; // MIMG
		if (SampleAdjustWanted(((w >> 18u) & 0x7fu) | ((w & 1u) << 7u), forms)) {
			code[dw] = w & ~1u;
			++sites;
		}
	}
	return sites;
}

// How many forms from 0xa8 up, on which a title hung the GPU, `code` has.
template <typename IsStart>
uint32_t CountHangingSamples(std::span<const uint32_t> code, IsStart&& is_start) {
	uint32_t sites = 0;
	for (uint32_t dw = 0; dw < code.size(); ++dw) {
		const uint32_t w = code[dw];
		sites += (w >> 26u) == 0x3cu && is_start(dw) && SampleAdjustWanted(((w >> 18u) & 0x7fu) | ((w & 1u) << 7u), SampleAdjustForms::FromA8) ? 1u : 0u;
	}
	return sites;
}

} // namespace Libs::Graphics::NativeGpu
#endif
