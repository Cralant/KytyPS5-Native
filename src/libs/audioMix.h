#ifndef EMULATOR_SRC_LIBS_AUDIOMIX_H_
#define EMULATOR_SRC_LIBS_AUDIOMIX_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Libs::Audio {

// Sums the streams of one output, each of which SDL hands over on its own, into one stereo mix. An output asks each of
// its streams once a period, so a stream that comes a second time means that the period before is complete.
class StreamMixer {
public:
	// `in`: interleaved, in SDL's channel order. `done(stereo, rate)` gets each complete period.
	template <class Done>
	void Add(const void* stream, const float* in, size_t frames, int channels, int rate, Done&& done) {
		if (channels < 1 || rate <= 0) {
			return;
		}
		if (!m_seen.empty() && (std::find(m_seen.begin(), m_seen.end(), stream) != m_seen.end() || m_mix.size() != frames * 2 || m_rate != rate)) {
			for (auto& v: m_mix) {
				v = std::clamp(v, -1.0f, 1.0f);
			}
			done(std::span<const float>(m_mix), m_rate);
			m_seen.clear();
		}
		if (m_seen.empty()) {
			m_mix.assign(frames * 2, 0.0f);
			m_rate = rate;
		}
		m_seen.push_back(stream);
		// Fold-down as in AudioOut (ITU-R BS.775): the fronts whole, centre and surrounds 3 dB down, the LFE left out.
		constexpr float k        = 0.70710678f;
		const bool      centre   = channels >= 5 || channels == 3;
		const int       surround = channels == 4 ? 2 : channels == 5 ? 3 : 4;
		for (size_t i = 0; i < frames; i++, in += channels) {
			for (int side = 0; side < 2; side++) {
				float v = in[channels == 1 ? 0 : side] + (centre ? k * in[2] : 0.0f);
				for (int ch = surround + side; ch < channels && channels >= 4; ch += 2) {
					v += k * in[ch];
				}
				m_mix[i * 2 + static_cast<size_t>(side)] += v;
			}
		}
	}
	void Clear() { m_seen.clear(); }

private:
	std::vector<const void*> m_seen;
	std::vector<float>       m_mix;
	int                      m_rate = 0;
};

} // namespace Libs::Audio

#endif // EMULATOR_SRC_LIBS_AUDIOMIX_H_
