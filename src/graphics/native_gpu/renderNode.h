#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace Libs::Graphics::NativeGpu {

// The PS5's APU by its PCI ids (vendor 1002): the BC-250 and a PS5 running Linux.
constexpr uint32_t kBc250DeviceId = 0x13feu;

inline bool IsPs5Apu(uint32_t vendor, uint32_t device) {
	return vendor == 0x1002u && (device == kBc250DeviceId || device == 0x13dau || device == 0x13fcu);
}

// A number in hex from a sysfs file, 0 without one.
inline uint32_t ReadSysfsHex(const std::string& path) {
	unsigned value = 0;
	if (std::FILE* f = std::fopen(path.c_str(), "re"); f != nullptr) {
		if (std::fscanf(f, "%x", &value) != 1) {
			value = 0;
		}
		std::fclose(f);
	}
	return value;
}

// The render node of the PS5's APU: the first one with its PCI ids under `drm_class`, wherever another GPU or a virtual
// device has put it. Without such an APU the first node there is, renderD128, as KYTY_NATIVE_GPU_GEM=1 by hand on
// another AMD GPU expects.
inline std::string FindRenderNode(const std::string& drm_class = "/sys/class/drm") {
	for (int minor = 128; minor < 192; minor++) {
		const std::string name   = "renderD" + std::to_string(minor);
		const std::string device = drm_class + "/" + name + "/device/";
		if (IsPs5Apu(ReadSysfsHex(device + "vendor"), ReadSysfsHex(device + "device"))) {
			return "/dev/dri/" + name;
		}
	}
	return "/dev/dri/renderD128";
}

inline const std::string& RenderNode() {
	static const std::string node = FindRenderNode();
	return node;
}

} // namespace Libs::Graphics::NativeGpu
