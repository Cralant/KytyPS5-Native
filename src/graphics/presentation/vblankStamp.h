#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_VBLANKSTAMP_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_VBLANKSTAMP_H_

#include <algorithm>
#include <array>
#include <cstddef>

// The times that sceVideoOutGetVblankStatus and sceVideoOutGetFlipStatus give. A PS5 (12.40, obSCEne) has them on the display's grid: vblanks 16683.2, 16683.4 and
// 16682.3 us apart over three stretches, flips whole multiples of that within 8 us. Kyty reads the clocks when its thread runs, for a flip after the picture was
// handed over. All in monotonic seconds. Which one a title is given: KYTY_VIDEO_OUT_STAMP_DUE (videoOut.cpp).
namespace Libs::VideoOut::Stamp {

// A vblank that was due at `due` and comes at `now`: its due time. One that is a whole period or more behind is not that vblank any more: then the time it comes.
constexpr double Vblank(double due, double now, double period) {
	return now - due < period ? std::min(due, now) : now;
}
// A flip shown at such a vblank, whose frame was done at `ready`: the vblank's time, or that of the frame when it was done after it. So it is never before the
// title asked for the flip.
constexpr double Flip(double vblank, double ready, double now) {
	return std::min(std::max(vblank, ready), now);
}

// How far the times read are behind those, over a stretch. One thread.
class Lateness {
public:
	static constexpr size_t kMost = 3600; // a minute of 60 vblanks

	struct Summary {
		size_t n    = 0;
		double mean = 0, p99 = 0, max = 0; // seconds; 99 of 100 are at most p99
	};
	void Add(double seconds) {
		if (m_n < kMost) m_values[m_n++] = static_cast<float>(std::max(seconds, 0.0));
	}
	[[nodiscard]] bool Full() const { return m_n == kMost; }
	// ... and starts over.
	Summary Take() {
		Summary s {.n = m_n};
		if (m_n != 0) {
			const auto end = m_values.begin() + static_cast<std::ptrdiff_t>(m_n);
			for (auto v = m_values.begin(); v != end; ++v) s.mean += static_cast<double>(*v) / static_cast<double>(m_n);
			std::sort(m_values.begin(), end);
			s.p99 = static_cast<double>(m_values[(m_n * 99 + 99) / 100 - 1]);
			s.max = static_cast<double>(m_values[m_n - 1]);
		}
		m_n = 0;
		return s;
	}

private:
	std::array<float, kMost> m_values {};
	size_t                   m_n = 0;
};

} // namespace Libs::VideoOut::Stamp

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_VBLANKSTAMP_H_
