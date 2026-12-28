#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETMENUPAD_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETMENUPAD_H_

#include "graphics/presentation/vrInput.h"

#include <cmath>
#include <cstdint>
#include <utility>

namespace Libs::Vr {

// A headset's controllers as a pad for Kyty's menu, a title's dialogs and its keyboard, which take a pad's presses one by
// one, where a title reads its state (libs/headsetPad.h). Menu and View together are Options and Share together, which opens
// the menu from every pad; controllers without View have a press of the left stick for it while Menu is down.
class HeadsetMenuPad {
public:
	enum Button : uint32_t { SOUTH, EAST, WEST, NORTH, BACK, START, LEFT_SHOULDER, RIGHT_SHOULDER, UP, DOWN, LEFT, RIGHT, BUTTON_COUNT };

	// `held`: a menu or dialog has the pads. Otherwise only the buttons that open the menu are given. What was pressed before
	// it opened is not pressed in it. press(Button, bool down), releases first; stick(x, y): the right one, -1 to 1, +y up.
	template <typename Press, typename Stick>
	void Step(const VrControllerInput& left, const VrControllerInput& right, bool held, Press&& press, Stick&& stick) {
		const uint32_t now   = Pressed(left, right);
		const uint32_t given = (m_given & now) | (now & ~m_now & (held ? ~0u : Bit(BACK) | Bit(START)));
		const uint32_t was   = std::exchange(m_given, given);
		m_now                = now;
		for (const bool down: {false, true}) {
			for (uint32_t b = 0; b < BUTTON_COUNT; b++) {
				if (((was ^ given) & Bit(b)) != 0 && ((given & Bit(b)) != 0) == down) {
					press(static_cast<Button>(b), down);
				}
			}
		}
		const auto coarse = [held](float v) { return held && std::abs(v) > 0.2f ? std::round(v * 16.0f) / 16.0f : 0.0f; };
		const float x = coarse(right.stick_x), y = coarse(right.stick_y);
		if (x != m_x || y != m_y) {
			m_x = x;
			m_y = y;
			stick(x, y);
		}
	}

private:
	static constexpr uint32_t Bit(uint32_t button) { return 1u << button; }

	uint32_t Pressed(const VrControllerInput& left, const VrControllerInput& right) {
		const uint32_t both = left.buttons | right.buttons;
		uint32_t       out  = 0;
		const auto     put  = [&](bool down, Button button) { out |= down ? Bit(button) : 0u; };
		put((both & VR_BUTTON_A) != 0, SOUTH);
		put((both & VR_BUTTON_B) != 0, EAST);
		put((both & VR_BUTTON_X) != 0, WEST);
		put((both & VR_BUTTON_Y) != 0, NORTH);
		put((both & VR_BUTTON_MENU) != 0, START);
		const bool no_view = ((left.has | right.has) & VR_BUTTON_VIEW) == 0; // (with one, a player who runs with the stick pressed only wants Options)
		put((both & VR_BUTTON_VIEW) != 0 || (no_view && (both & VR_BUTTON_MENU) != 0 && left.stick_click), BACK);
		put((left.buttons & VR_BUTTON_BUMPER) != 0, LEFT_SHOULDER);
		put((right.buttons & VR_BUTTON_BUMPER) != 0, RIGHT_SHOULDER);
		// The left stick steps like the arrows, which not every controller has.
		const auto& hand = left.connected ? left : right;
		const float x = std::abs(hand.stick_x), y = std::abs(hand.stick_y);
		const float far  = m_stick != 0 ? 0.4f : 0.6f; // (it does not flutter around one value)
		uint32_t    push = 0;
		if (std::max(x, y) > far) {
			push = x > y ? Bit(hand.stick_x > 0.0f ? RIGHT : LEFT) : Bit(hand.stick_y > 0.0f ? UP : DOWN);
		}
		m_stick = push;
		put((both & VR_BUTTON_UP) != 0, UP);
		put((both & VR_BUTTON_DOWN) != 0, DOWN);
		put((both & VR_BUTTON_LEFT) != 0, LEFT);
		put((both & VR_BUTTON_RIGHT) != 0, RIGHT);
		return out | push;
	}

	uint32_t m_now = 0, m_given = 0, m_stick = 0;
	float    m_x = 0.0f, m_y = 0.0f;
};

} // namespace Libs::Vr

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETMENUPAD_H_
