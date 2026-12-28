#pragma once
// What a title makes felt, for controllers with one plain motor in each hand, which do not follow a frequency. A knock becomes one push, only as long
// as the knock itself: a menu's tick (12 ms at full scale, PPSA01317) is subtle on a DualSense and was a long buzz here as a push of 45 ms at full
// strength. By the feel test a push of 25 ms is felt from 0.77 on. What goes on runs far below that.
#include <algorithm>
#include <cmath>

struct HandDrive {
	static constexpr double SHORT_MS = 25, LONG_MS = 45, APART_MS = 66; // a push, one of a knock that lasts, and the least from one to the next
	static constexpr float  FLOOR = 0.18f, CEILING = 0.35f;             // of what goes on

	float  trough = 0;     // how low it has been lately: a knock stands out from that, and it is what goes on
	double last   = 0;     // ms
	double knock  = -1000; // when the last one began
	float  push   = 0, struck = 0;
	bool   over   = true;  // it has let go since: what stays strong is a tone, not one knock after the other
	double run_ms = 40;    // how long the motor is to run by itself with what Next returned

	// `strength`: the strongest since the last call, 0 to 1. Returns how strong the motor is to run from now on.
	float Next(float strength, double now) {
		const float dt = static_cast<float>(std::clamp(now - last, 0.0, 100.0));
		last           = now;
		over           = over || strength < struck * 0.7f;
		if (strength > 0.10f && strength > trough * 1.8f + 0.06f && now - knock > APART_MS && (over || strength > struck * 1.3f)) {
			knock  = now;
			struck = strength;
			over   = false;
			push   = 0.50f + 0.30f * std::min(strength, 1.0f);
		}
		trough            = strength < trough ? strength : trough + (strength - trough) * (1.0f - std::exp(-dt / 110.0f));
		const double since = now - knock;
		struck             = std::max(struck, since < SHORT_MS ? strength : 0.0f);
		if (since < SHORT_MS || (since < LONG_MS && strength > struck * 0.7f)) {
			run_ms = since < SHORT_MS ? SHORT_MS - since : LONG_MS - since;
			return push;
		}
		run_ms = 40;
		if (since < APART_MS || trough < 0.02f) { return 0; } // (a pause sets the push off, and its end is no hum)
		return FLOOR + (CEILING - FLOOR) * std::pow(std::min(trough, 1.0f), 0.7f);
	}
};
