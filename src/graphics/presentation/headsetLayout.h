#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLAYOUT_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLAYOUT_H_

#include <algorithm>
#include <cstdint>

// Where a title's headset picture goes in the image the headset runtime gets: both eyes side by side, each half as
// wide as the image. Pure arithmetic, no graphics types.
namespace Libs::Vr {

struct EyeRect {
	int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

// The tangents of one eye's field of view, all positive. "Out" is the temporal side, "in" the nasal side.
struct EyeTangents {
	float out = 1.0f, in = 1.0f, top = 1.0f, bottom = 1.0f;
};

// A flat picture (a film, a menu: one texture for both eyes) hangs straight ahead at FLAT_DISTANCE_M and is
// FLAT_HALF_WIDTH_TAN wide to each side. An eye's image is not centred on what is straight ahead (the nose side is
// narrower), so the middle of each half would send the two eyes apart: the rectangle is placed by the tangents.
inline constexpr float FLAT_DISTANCE_M     = 2.0f;
inline constexpr float FLAT_HALF_WIDTH_TAN = 0.7f;

// The rectangle of a flat picture of `width` x `height` in the half of eye `eye` (0 left, 1 right).
[[nodiscard]] inline EyeRect FlatPictureRect(int eye, uint32_t width, uint32_t height, uint32_t eye_width, uint32_t eye_height,
                                             const EyeTangents& fov, float eye_offset_m) {
	const float left    = eye == 0 ? fov.out : fov.in;
	const float right   = eye == 0 ? fov.in : fov.out;
	const float toward  = eye_offset_m / FLAT_DISTANCE_M; // each eye looks inwards to a point straight ahead of the nose
	const float centre  = left + (eye == 0 ? toward : -toward);
	const float half_h  = width != 0 ? FLAT_HALF_WIDTH_TAN * static_cast<float>(height) / static_cast<float>(width) : 0.0f;
	const float per_x   = static_cast<float>(eye_width) / (left + right);
	const float per_y   = static_cast<float>(eye_height) / (fov.top + fov.bottom);
	const auto  clamped = [](float v, uint32_t max) {
        return static_cast<int32_t>(std::clamp(v + 0.5f, 0.0f, static_cast<float>(max)));
	};
	const int32_t start = eye == 0 ? 0 : static_cast<int32_t>(eye_width);
	return {start + clamped((centre - FLAT_HALF_WIDTH_TAN) * per_x, eye_width), clamped((fov.top - half_h) * per_y, eye_height),
	        start + clamped((centre + FLAT_HALF_WIDTH_TAN) * per_x, eye_width), clamped((fov.top + half_h) * per_y, eye_height)};
}

// The largest size with a flat picture's shape that fits an image, in even numbers: for a headset app that hangs the
// picture in the room itself.
[[nodiscard]] inline EyeRect FitFlatPicture(uint32_t width, uint32_t height, uint32_t image_width, uint32_t image_height) {
	if (width == 0 || height == 0) {
		return {};
	}
	const uint64_t w = std::min<uint64_t>(image_width, uint64_t {image_height} * width / height);
	const uint64_t h = std::min<uint64_t>(image_height, w * height / width);
	return {0, 0, static_cast<int32_t>(w & ~1ull), static_cast<int32_t>(h & ~1ull)};
}

} // namespace Libs::Vr

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLAYOUT_H_
