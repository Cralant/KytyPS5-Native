#ifndef EMULATOR_SRC_LIBS_HMD2PICTURE_H_
#define EMULATOR_SRC_LIBS_HMD2PICTURE_H_

#include "graphics/host_gpu/renderer/image/imageInfo.h"
#include "graphics/shader/shaderBindings.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>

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

// The start of a layer as sceHmd2ReprojectionSetParamWithBuffer takes it (observed in PPSA01317): the textures lie 4
// bytes further than in a registered one. After them come the sampler, sizes and matrices, not read here.
struct SceHmd2ReprojectionSettingHead {
	uint32_t layerType;
	uint32_t reserved;
	uint32_t textures[2][8]; // VR3D: left, right; VR2D: the first one only
};
static_assert(offsetof(SceHmd2ReprojectionSettingHead, textures) == 8);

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

// The pictures given for flips to come, by buffer index and flip argument. Bounded: the oldest is overwritten. A title
// has at most 16 flips pending.
class FlipPictures {
public:
	void Set(int32_t index, int64_t flip_arg, const ReprojectionPicture& picture) {
		std::scoped_lock lock {m_mutex};
		Entry*           to = nullptr;
		for (auto& e: m_entries) {
			if (e.order != 0 && e.index == index && e.flip_arg == flip_arg) {
				to = &e;
				break;
			}
			if (to == nullptr || e.order < to->order) {
				to = &e;
			}
		}
		*to = {++m_order, index, flip_arg, picture};
	}
	// The picture of this flip, given once: a later flip with the same argument needs its own.
	[[nodiscard]] bool Take(int32_t index, int64_t flip_arg, ReprojectionPicture& out) {
		std::scoped_lock lock {m_mutex};
		for (auto& e: m_entries) {
			if (e.order != 0 && e.index == index && e.flip_arg == flip_arg) {
				out = e.picture;
				e   = {};
				return true;
			}
		}
		return false;
	}
	void Clear() {
		std::scoped_lock lock {m_mutex};
		m_entries = {};
	}

private:
	struct Entry {
		uint64_t            order    = 0; // 0: free
		int32_t             index    = 0;
		int64_t             flip_arg = 0;
		ReprojectionPicture picture;
	};
	std::mutex            m_mutex;
	std::array<Entry, 32> m_entries;
	uint64_t              m_order = 0;
};

} // namespace Libs::Hmd2

#endif // EMULATOR_SRC_LIBS_HMD2PICTURE_H_
