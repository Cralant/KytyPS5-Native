#ifndef EMULATOR_INCLUDE_EMULATOR_LIBS_PADSHAPING_H_
#define EMULATOR_INCLUDE_EMULATOR_LIBS_PADSHAPING_H_

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// What a controller profile's light brightness, stick dead zone and trigger start / end (libs/padProfiles.h) make of a
// value. Arithmetic only: no pad, no profile. Every function gives its input back at the default.
namespace Libs::Controller::PadShaping {

// Light brightness in percent, as the menu and the Decky plugin offer it. Medium and Dim are chosen, not measured on a PS5.
constexpr int kLightBright = 100;
constexpr int kLightMedium = 50;
constexpr int kLightDim    = 20;

// One channel of a color. A channel that is on stays on, so a dark color does not go out or change to another one.
constexpr uint8_t Light(uint8_t value, int percent) {
	if (percent >= 100 || value == 0) {
		return value;
	}
	return static_cast<uint8_t>(std::max(1, (value * std::max(percent, 0) + 50) / 100));
}

// The DualSense's own brightness of its player lights: 0 bright, 1 medium, 2 dim. The nearest one to a percentage.
constexpr uint8_t DualSenseLightLevel(int percent) {
	return percent > (kLightBright + kLightMedium) / 2 ? 0 : percent > (kLightMedium + kLightDim) / 2 ? 1 : 2;
}

// A stick (0-255 an axis, 128 the centre) behind a round dead zone of `percent` of its way. The rest of the way is
// stretched: the movement begins at 0 behind the zone. At the rim and beyond it (the corners) the stick is as it was.
inline std::array<int, 2> Stick(std::array<int, 2> stick, int percent) {
	if (percent <= 0) {
		return stick;
	}
	const double zone = std::min(percent, 99) / 100.0;
	const double x    = stick[0] - 128;
	const double y    = stick[1] - 128;
	const double way  = std::hypot(x, y) / 127.0;
	if (way <= zone) {
		return {128, 128};
	}
	if (way >= 1.0) {
		return stick;
	}
	const double scale = (way - zone) / ((1.0 - zone) * way);
	return {std::clamp(128 + static_cast<int>(std::lround(x * scale)), 0, 255),
	        std::clamp(128 + static_cast<int>(std::lround(y * scale)), 0, 255)};
}

// A trigger (0-255): nothing up to `start` percent of its way, a full pull from `end` percent on, the way between them
// stretched. Just behind the start it is at least 1: pressed. With both at the same place it is a button.
constexpr int Trigger(int value, int start, int end) {
	if (start <= 0 && end >= 100) {
		return value;
	}
	const int low  = (255 * std::max(start, 0) + 50) / 100;
	const int high = (255 * std::min(end, 100) + 50) / 100;
	if (value <= low) {
		return 0;
	}
	if (value >= high) {
		return 255;
	}
	return std::max(1, ((value - low) * 255 + (high - low) / 2) / (high - low));
}

} // namespace Libs::Controller::PadShaping

#endif /* EMULATOR_INCLUDE_EMULATOR_LIBS_PADSHAPING_H_ */
