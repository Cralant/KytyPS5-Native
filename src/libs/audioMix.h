#ifndef EMULATOR_SRC_LIBS_AUDIOMIX_H_
#define EMULATOR_SRC_LIBS_AUDIOMIX_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Libs::Audio {

// Sums the streams of one output, each of which SDL hands over on its own, into one stereo mix. An output asks each of
// its streams once a period, one right after the other: a stream that comes a second time, or one that comes late in the period, means
// that the period before is complete.
class StreamMixer {
public:
	// `in`: interleaved, in SDL's channel order. `done(stereo, rate)` gets each complete period.
	template <class Done>
	void Add(const void* stream, const float* in, size_t frames, int channels, int rate, uint64_t now_us, Done&& done) {
		if (channels < 1 || rate <= 0) {
			return;
		}
		const uint64_t period_us = m_rate > 0 ? m_mix.size() / 2 * 1000000u / static_cast<uint64_t>(m_rate) : 0;
		const uint64_t age_us    = now_us - m_began_us;
		if (!m_seen.empty() && (std::find(m_seen.begin(), m_seen.end(), stream) != m_seen.end() || m_mix.size() != frames * 2 || m_rate != rate || age_us > period_us / 2)) {
			if (age_us < 10 * period_us + 100000) { // (else left over from a stream that closed long ago)
				for (auto& v: m_mix) {
					v = std::clamp(v, -1.0f, 1.0f);
				}
				done(std::span<const float>(m_mix), m_rate);
			}
			m_seen.clear();
		}
		if (m_seen.empty()) {
			m_mix.assign(frames * 2, 0.0f);
			m_rate     = rate;
			m_began_us = now_us;
		}
		m_seen.push_back(stream);
		// Fold-down as in AudioOut (ITU-R BS.775): the fronts whole, centre and surrounds 3 dB down, the LFE left out.
		// SDL's orders: M | FL FR | FL FR LFE | FL FR BL BR | FL FR LFE BL BR | FL FR FC LFE BL BR | FL FR FC LFE BC SL SR | FL FR FC LFE BL BR SL SR.
		constexpr float k = 0.70710678f, h = 0.5f;
		constexpr float LEFT[8][8]  = {{1}, {1, 0}, {1, 0, 0}, {1, 0, k, 0}, {1, 0, 0, k, 0}, {1, 0, k, 0, k, 0}, {1, 0, k, 0, h, k, 0}, {1, 0, k, 0, k, 0, k, 0}};
		constexpr float RIGHT[8][8] = {{1}, {0, 1}, {0, 1, 0}, {0, 1, 0, k}, {0, 1, 0, 0, k}, {0, 1, k, 0, 0, k}, {0, 1, k, 0, h, 0, k}, {0, 1, k, 0, 0, k, 0, k}};
		const int       used = std::min(channels, 8);
		for (size_t i = 0; i < frames; i++, in += channels) {
			for (int ch = 0; ch < used; ch++) {
				m_mix[i * 2] += LEFT[used - 1][ch] * in[ch];
				m_mix[i * 2 + 1] += RIGHT[used - 1][ch] * in[ch];
			}
		}
	}
	void Clear() { m_seen.clear(); }

private:
	std::vector<const void*> m_seen;
	std::vector<float>       m_mix;
	int                      m_rate     = 0;
	uint64_t                 m_began_us = 0;
};

} // namespace Libs::Audio

#endif // EMULATOR_SRC_LIBS_AUDIOMIX_H_
