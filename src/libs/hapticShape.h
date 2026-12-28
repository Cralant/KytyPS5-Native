#ifndef EMULATOR_SRC_LIBS_HAPTICSHAPE_H_
#define EMULATOR_SRC_LIBS_HAPTICSHAPE_H_

#include <algorithm>
#include <cmath>
#include <cstddef>

// A title's haptic sound for a controller that takes no sound but short vibrations of a strength and a frequency, as OpenXR has them: what
// one hand's channel feels like now. Plain arithmetic, shared with the headset app for its feel test.
namespace Libs::Haptics {

struct Touch {
	float strength = 0.0f; // 0 to 1
	float hz       = 0.0f; // 0: none that means anything
};

class Shaper {
public:
	// The next samples of the channel, `stride` apart. Returns what is felt at their end, or, of a long piece, at the end of the strongest 5 ms in
	// it, as if it had come in short ones (PPSA01317: 256 samples): a knock at its start is over at its end.
	Touch Add(const float* in, size_t count, size_t stride, float rate) {
		if (rate != m_rate) {
			*this  = {};
			m_rate = rate;
		}
		const float low  = 1.0f - std::exp(-6.2831853f * TOP_HZ / rate);    // a hand feels little above it
		const float high = 1.0f - std::exp(-6.2831853f * BOTTOM_HZ / rate); // and no standing offset
		const float keep = std::exp(-1.0f / (HOLD_S * rate));
		const float mean = std::exp(-1.0f / (MEAN_S * rate));
		const auto  part = std::max<size_t>(static_cast<size_t>(rate * PART_S + 0.5f), 1);
		float       most = 0.0f;
		for (size_t i = 0; i < count; i++) {
			// (one sample that is no number would stay in every sum below; titles go far over full scale, PPSA01317 to 11.7 at a wall: an actuator stops at it)
			const float in_now = std::isfinite(in[i * stride]) ? std::clamp(in[i * stride], -1.0f, 1.0f) : 0.0f;
			m_low1 += low * (in_now - m_low1);
			m_low2 += low * (m_low1 - m_low2);
			m_slow += high * (m_low2 - m_slow);
			const float x    = m_low2 - m_slow;
			const float step = x - m_last;
			m_last           = x;
			// Struck at once, let go within about a period: a shift of gears is a knock, a tone is steady.
			m_level = std::max(std::abs(x), m_level * keep);
			most    = (count - 1 - i) % part == 0 ? std::max(most, m_level) : most;
			// How fast it moves against how far: for a tone exactly its frequency, for a mixture the middle of what is strong.
			m_power = m_power * mean + x * x;
			m_speed = m_speed * mean + step * step;
		}
		if (most < 0.004f || m_power <= 0.0f) {
			return {};
		}
		const float turn = std::sqrt(m_speed / m_power); // 2 sin(pi f / rate)
		return {std::min(most, 1.0f), std::clamp(std::asin(std::min(turn / 2.0f, 1.0f)) * rate / 3.1415927f, BOTTOM_HZ, TOP_HZ)};
	}

private:
	static constexpr float BOTTOM_HZ = 15.0f, TOP_HZ = 500.0f, HOLD_S = 0.012f, MEAN_S = 0.020f, PART_S = 256.0f / 48000.0f;
	float                  m_rate = 0.0f, m_low1 = 0.0f, m_low2 = 0.0f, m_slow = 0.0f, m_last = 0.0f, m_level = 0.0f, m_power = 0.0f, m_speed = 0.0f;
};

} // namespace Libs::Haptics

#endif // EMULATOR_SRC_LIBS_HAPTICSHAPE_H_
