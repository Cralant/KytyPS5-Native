#ifndef EMULATOR_SRC_LIBS_HEADSETPAD_H_
#define EMULATOR_SRC_LIBS_HEADSETPAD_H_

#include "graphics/presentation/vrInput.h"
#include "libs/controller.h"
#include "libs/padData.h"
#include "libs/padShaping.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

// A headset's two controllers as one ordinary pad: for a title that does not open the Sense controllers' ports, like
// PPSA01317, which takes a pad or a wheel only. Buttons go by their meaning: the lower face button is Cross.
namespace Libs::Controller {

// One of the controllers behind the stick dead zone and the trigger's start and end of its profile, in percent (-1: no line). On a pad's
// scale, so that both kinds of title, and every kind of controller, get the same. Untouched without a setting.
inline void ShapeHand(Vr::VrControllerInput& hand, int zone, int start, int end) {
	if (zone > 0) {
		const auto to   = [](float v) { return 128 + static_cast<int>(std::lround(std::clamp(v, -1.0f, 1.0f) * 127.0f)); };
		const auto from = [](int v) { return static_cast<float>(v - 128) / 127.0f; };
		const auto way  = PadShaping::Stick({to(hand.stick_x), to(hand.stick_y)}, zone);
		hand.stick_x    = from(way[0]);
		hand.stick_y    = from(way[1]);
	}
	start = std::max(start, 0);
	end   = end < 0 ? 100 : end;
	if (start > 0 || end < 100) {
		const int pull = static_cast<int>(std::lround(std::clamp(hand.trigger, 0.0f, 1.0f) * 255.0f));
		hand.trigger   = static_cast<float>(PadShaping::Trigger(pull, start, end)) / 255.0f;
	}
}

// The left and the right one (controller.cpp).
struct HeadsetHands {
	Vr::VrControllerInput hand[2];
};
[[nodiscard]] HeadsetHands HeadsetControllers();

struct HeadsetPad {
	bool     connected = false;
	uint32_t buttons   = 0;
	uint8_t  left_x = 128, left_y = 128, right_x = 128, right_y = 128;
	uint8_t  l2 = 0, r2 = 0;
	uint64_t time = 0; // process time in us, when it was read
};

[[nodiscard]] inline HeadsetPad HeadsetAsPad(const Vr::VrControllerInput& left, const Vr::VrControllerInput& right) {
	HeadsetPad pad;
	pad.connected       = left.connected || right.connected;
	const uint32_t both = left.buttons | right.buttons;
	const auto     put  = [&](bool down, uint32_t button) { pad.buttons |= down ? button : 0u; };
	put((both & Vr::VR_BUTTON_A) != 0, PAD_BUTTON_CROSS);
	put((both & Vr::VR_BUTTON_B) != 0, PAD_BUTTON_CIRCLE);
	put((both & Vr::VR_BUTTON_X) != 0, PAD_BUTTON_SQUARE);
	put((both & Vr::VR_BUTTON_Y) != 0, PAD_BUTTON_TRIANGLE);
	put((both & Vr::VR_BUTTON_UP) != 0, PAD_BUTTON_UP);
	put((both & Vr::VR_BUTTON_DOWN) != 0, PAD_BUTTON_DOWN);
	put((both & Vr::VR_BUTTON_LEFT) != 0, PAD_BUTTON_LEFT);
	put((both & Vr::VR_BUTTON_RIGHT) != 0, PAD_BUTTON_RIGHT);
	put((both & Vr::VR_BUTTON_MENU) != 0, PAD_BUTTON_OPTIONS);
	put((both & Vr::VR_BUTTON_VIEW) != 0, PAD_BUTTON_TOUCH_PAD);
	put((left.buttons & Vr::VR_BUTTON_BUMPER) != 0, PAD_BUTTON_L1);
	put((right.buttons & Vr::VR_BUTTON_BUMPER) != 0, PAD_BUTTON_R1);
	put(left.stick_click, PAD_BUTTON_L3);
	put(right.stick_click, PAD_BUTTON_R3);
	const auto byte = [](float v) { return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
	pad.l2          = byte(left.trigger);
	pad.r2          = byte(right.trigger);
	put(pad.l2 >= 32, PAD_BUTTON_L2);
	put(pad.r2 >= 32, PAD_BUTTON_R2);
	pad.left_x  = byte(left.stick_x * 0.5f + 0.5f);
	pad.left_y  = byte(0.5f - left.stick_y * 0.5f); // (a pad's sticks count downwards)
	pad.right_x = byte(right.stick_x * 0.5f + 0.5f);
	pad.right_y = byte(0.5f - right.stick_y * 0.5f);
	return pad;
}

// Adds it to what player 1's own pad says: whichever is pushed further counts, so that both can lie ready.
inline void AddHeadsetPad(PadData& data, const HeadsetPad& pad) {
	if (!pad.connected) {
		return;
	}
	if (!data.connected) { // (no pad on this machine: its sticks say nothing)
		data.left_stick_x = data.left_stick_y = data.right_stick_x = data.right_stick_y = 128;
		data.analog_buttons_l2 = data.analog_buttons_r2 = 0;
		data.orientation_w                              = 1.0f;
	}
	const auto further = [](uint8_t& stick, uint8_t other) {
		if (std::abs(static_cast<int>(other) - 128) > std::abs(static_cast<int>(stick) - 128)) {
			stick = other;
		}
	};
	data.buttons |= pad.buttons;
	further(data.left_stick_x, pad.left_x);
	further(data.left_stick_y, pad.left_y);
	further(data.right_stick_x, pad.right_x);
	further(data.right_stick_y, pad.right_y);
	data.analog_buttons_l2 = std::max(data.analog_buttons_l2, pad.l2);
	data.analog_buttons_r2 = std::max(data.analog_buttons_r2, pad.r2);
	// A press of the touch pad comes with a finger on it, on the left half as for the other stand-ins.
	if ((pad.buttons & PAD_BUTTON_TOUCH_PAD) != 0 && data.touch_data.touch_num == 0) {
		data.touch_data.touch_num = 1;
		data.touch_data.touch[0]  = {.x = 480, .y = 540, .id = 0x7f, .reserve = {}};
	}
	data.timestamp         = std::max<uint64_t>(data.timestamp, pad.time); // (without a pad on the machine its time stands still)
	data.connected         = true;
	data.connected_count   = std::max<uint8_t>(data.connected_count, 1);
}

} // namespace Libs::Controller

#endif // EMULATOR_SRC_LIBS_HEADSETPAD_H_
