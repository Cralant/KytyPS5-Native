#ifndef EMULATOR_SRC_LIBS_HMD2PICTURE_H_
#define EMULATOR_SRC_LIBS_HMD2PICTURE_H_

#include "graphics/host_gpu/renderer/image/imageInfo.h"
#include "graphics/shader/shaderBindings.h"

#include <array>
#include <cstdint>
#include <cstring>

// What a title gives the headset's reprojection to show, read from its structures.
namespace Libs::Hmd2 {

constexpr uint32_t REPROJECTION_LAYER_TYPE_VR3D  = 0x10; // a texture per eye
constexpr uint32_t REPROJECTION_LAYER_TYPE_VR2D  = 0x12; // one flat texture for both eyes
constexpr uint32_t REPROJECTION_MAX_SOURCE_COUNT = 5;

// One layer of a registered SceHmd2ReprojectionBuffer.
struct SceHmd2ReprojectionSource {
	uint32_t    layerType;
	uint32_t    data[73]; // VR3D: srcL texture, srcR texture, ...; VR2D: src texture, ...
	const void* option;
};
static_assert(sizeof(SceHmd2ReprojectionSource) == 304);
static_assert(offsetof(SceHmd2ReprojectionSource, option) == 296);

// What a flip of the headset port shows. The textures are kept as the title described them: the layer (the eyes can be
// two layers of one array) and the DCC are in the descriptor.
struct ReprojectionPicture {
	std::array<std::array<uint32_t, 8>, 2> textures {};
	uint32_t                               count  = 0;     // textures in use; 0: no picture
	bool                                   stereo = false; // both eyes, from two textures or side by side in one
	uint32_t                               width  = 0;     // of one texture
	uint32_t                               height = 0;
	uint64_t                               pixel_format = 0; // SceVideoOutPixelFormat with the textures' bits
};

// `textures` points to the layer's descriptors. False, with the reason, for what cannot be shown.
[[nodiscard]] inline bool ReadReprojectionPicture(uint32_t layer_type, const void* textures, ReprojectionPicture& out,
                                                  const char** why) {
	out = {};
	if (layer_type != REPROJECTION_LAYER_TYPE_VR3D && layer_type != REPROJECTION_LAYER_TYPE_VR2D) {
		*why = "an unknown layer type";
		return false;
	}
	const bool                                     vr3d = layer_type == REPROJECTION_LAYER_TYPE_VR3D;
	std::array<Graphics::ShaderTextureResource, 2> t {};
	std::memcpy(t.data(), textures, sizeof(t[0]) * (vr3d ? 2 : 1));
	ReprojectionPicture p;
	p.stereo = vr3d;
	// The same texture twice: both eyes side by side in it.
	p.count  = vr3d && std::memcmp(&t[0], &t[1], sizeof(t[0])) != 0 ? 2 : 1;
	p.width  = t[0].Width5() + 1u;
	p.height = t[0].Height5() + 1u;
	for (uint32_t i = 0; i < p.count; i++) {
		if (t[i].IsNull()) {
			*why = "a texture without an address";
			return false;
		}
		if (t[i].Width5() + 1u != p.width || t[i].Height5() + 1u != p.height || t[i].Format() != t[0].Format()) {
			*why = "eye textures of different sizes or formats";
			return false;
		}
		std::memcpy(p.textures[i].data(), t[i].fields, sizeof(t[i].fields));
	}
	// Eye textures are RGBA ordered; they are shown through the matching SDR format.
	for (const auto& policy: Graphics::VIDEO_OUT_FORMAT_POLICIES) {
		if (policy.info.guest_format == t[0].Format() && (policy.pixel_format & 0xff000000u) == 0x22000000u &&
		    !Graphics::IsHdrVideoOutPixelFormat(policy.pixel_format)) {
			p.pixel_format = policy.pixel_format;
			break;
		}
	}
	if (p.pixel_format == 0) {
		*why = "a texture format that is not shown";
		return false;
	}
	out = p;
	return true;
}

} // namespace Libs::Hmd2

#endif // EMULATOR_SRC_LIBS_HMD2PICTURE_H_
