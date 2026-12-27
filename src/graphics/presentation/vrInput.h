#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_VRINPUT_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_VRINPUT_H_

#include "libs/hmd2.h"

#include <algorithm>

namespace Libs::Vr {

// A pose in the tracking space: metres, right-handed, +y up, -z forward (the OpenXR convention).
struct VrPose {
	bool  valid          = false;
	float orientation[4] = {0.0f, 0.0f, 0.0f, 1.0f}; // x, y, z, w
	float position[3]    = {0.0f, 0.0f, 0.0f};
};

// The pose b, given relative to the pose a, in the space that a is given in.
[[nodiscard]] inline VrPose Compose(const VrPose& a, const VrPose& b) {
	const auto [x, y, z, w]     = a.orientation;
	const auto [bx, by, bz, bw] = b.orientation;
	const auto [px, py, pz]     = b.position;
	// b's position rotated by a is p + w * t + a x t, with t = 2 * a x p.
	const float tx = 2.0f * (y * pz - z * py);
	const float ty = 2.0f * (z * px - x * pz);
	const float tz = 2.0f * (x * py - y * px);
	return {a.valid && b.valid,
	        {w * bx + x * bw + y * bz - z * by, w * by - x * bz + y * bw + z * bx,
	         w * bz + x * by - y * bx + z * bw, w * bw - x * bx - y * by - z * bz},
	        {a.position[0] + px + w * tx + y * tz - z * ty,
	         a.position[1] + py + w * ty + z * tx - x * tz,
	         a.position[2] + pz + w * tz + x * ty - y * tx}};
}

// Where the eyes look, as a direction in head space: x right, y up, -z straight ahead.
struct VrGaze {
	bool  valid        = false;
	float direction[3] = {0.0f, 0.0f, -1.0f};
};

// The direction an orientation (x, y, z, w) looks in.
[[nodiscard]] inline VrGaze GazeOf(const VrPose& pose) {
	const auto [x, y, z, w] = pose.orientation;
	return {pose.valid, {-2.0f * (x * z + w * y), -2.0f * (y * z - w * x), 2.0f * (x * x + y * y) - 1.0f}};
}

// The headset's optics as a title learns them: the tangents of one eye's field of view ("out" is the temporal side, the
// other eye mirrors it) and half the distance between the eyes. Without a headset, those of hmd2.h.
struct VrOptics {
	float out          = Hmd2::FOV_TAN_OUT;
	float in           = Hmd2::FOV_TAN_IN;
	float top          = Hmd2::FOV_TAN_TOP;
	float bottom       = Hmd2::FOV_TAN_BOTTOM;
	float eye_offset_m = Hmd2::EYE_OFFSET_M;
};

// A title gets one field of view for both eyes, a headset has one for each: the larger of the two on every side, so
// that neither eye sees past its picture. `left` and `right` hold the tangents to the left, right, top and bottom, all
// positive. False, and `out` as it was, for values no headset has.
[[nodiscard]] inline bool CombineEyes(const float (&left)[4], const float (&right)[4], float eye_distance_m, VrOptics& out) {
	const VrOptics o {std::max(left[0], right[1]), std::max(left[1], right[0]), std::max(left[2], right[2]),
	                  std::max(left[3], right[3]), eye_distance_m / 2.0f};
	const auto     tangent = [](float t) { return t > 0.3f && t < 3.0f; };
	if (!tangent(o.out) || !tangent(o.in) || !tangent(o.top) || !tangent(o.bottom) || !(eye_distance_m > 0.05f && eye_distance_m < 0.08f)) {
		return false;
	}
	out = o;
	return true;
}

// One headset controller. Sticks are -1..1 with +y up, the trigger and squeeze 0..1.
struct VrControllerInput {
	bool   connected = false;
	VrPose pose;
	float  trigger     = 0.0f;
	float  squeeze     = 0.0f;
	float  stick_x     = 0.0f;
	float  stick_y     = 0.0f;
	bool   primary     = false; // X on the left controller, A on the right one.
	bool   secondary   = false; // Y on the left controller, B on the right one.
	bool   stick_click = false;
	bool   menu        = false;
};

// Latest head pose; not valid, at the origin, while no headset session tracks the head.
[[nodiscard]] VrPose OpenXrGetHeadPose();

// The tracking origin in the stage space, whose floor is at y = 0; not valid without a stage.
[[nodiscard]] VrPose OpenXrGetOriginInStage();

// Where the eyes look now; not valid without an eye tracker or while it does not see the eyes. KYTY_VR_TEST_GAZE=<x>,<y>
// (tangents to the right and up) or =sweep (a circle in 12 s) stands in for one (test).
[[nodiscard]] VrGaze OpenXrGetGaze();

// The optics of the headset, or the defaults until one is measured.
[[nodiscard]] VrOptics OpenXrGetOptics();

// Latest state of the left (0) or right (1) controller. While it is not connected the caller keeps
// using the keyboard or gamepad.
[[nodiscard]] VrControllerInput OpenXrGetController(int hand);

} // namespace Libs::Vr

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_VRINPUT_H_
