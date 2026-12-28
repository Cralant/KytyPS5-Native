#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETPRESSES_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETPRESSES_H_

#include "graphics/presentation/vrInput.h"

#include <cstdint>

namespace Libs::Vr {

// Everything that can be pressed on a controller of the headset, a bit each: its buttons and, above them, what a title gets by its place.
constexpr float    HAND_PRESSED = 0.1f;
constexpr uint32_t HAND_PRIMARY = 1u << 16u, HAND_SECONDARY = 1u << 17u, HAND_CLICK = 1u << 18u, HAND_OPTIONS = 1u << 19u, HAND_TRIGGER = 1u << 20u,
                   HAND_SQUEEZE = 1u << 21u;

[[nodiscard]] inline uint32_t HandPressed(const VrControllerInput& in) {
	return in.buttons | (in.primary ? HAND_PRIMARY : 0u) | (in.secondary ? HAND_SECONDARY : 0u) | (in.stick_click ? HAND_CLICK : 0u) | (in.menu ? HAND_OPTIONS : 0u) |
	       (in.trigger > HAND_PRESSED ? HAND_TRIGGER : 0u) | (in.squeeze > HAND_PRESSED ? HAND_SQUEEZE : 0u);
}

// Takes the presses `off` away.
inline void HandWithout(VrControllerInput& in, uint32_t off) {
	in.buttons &= ~off;
	in.primary     = in.primary && (off & HAND_PRIMARY) == 0;
	in.secondary   = in.secondary && (off & HAND_SECONDARY) == 0;
	in.stick_click = in.stick_click && (off & HAND_CLICK) == 0;
	in.menu        = in.menu && (off & HAND_OPTIONS) == 0;
	in.trigger     = (off & HAND_TRIGGER) != 0 ? 0.0f : in.trigger;
	in.squeeze     = (off & HAND_SQUEEZE) != 0 ? 0.0f : in.squeeze;
}

// What is down when the headset's app comes (back) was pressed while nobody saw it: it counts once it has been let go.
class HandsComeBack {
public:
	// `back`: the first state since the app was away.
	void Step(bool back, VrControllerInput (&hands)[2]) {
		for (int i = 0; i < 2; i++) {
			const uint32_t down = HandPressed(hands[i]);
			m_waiting[i]        = back ? down : m_waiting[i] & down;
			HandWithout(hands[i], m_waiting[i]);
		}
	}

private:
	uint32_t m_waiting[2] {};
};

} // namespace Libs::Vr

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETPRESSES_H_
