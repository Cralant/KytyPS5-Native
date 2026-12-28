#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLENSES_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLENSES_H_

#include "graphics/presentation/vrInput.h"

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

namespace Libs::Vr {

// The lenses of the headset that was there last, in a file of one line: the tangents out, in, up and down and the eyes'
// distance in metres. A title may ask for them once, at its start, before an app has connected; what it draws for the wrong
// ones is shown right, but covers less of the headset's view, or draws what nobody sees.
class LensFile {
public:
	explicit LensFile(std::string path): m_path(std::move(path)) {}

	// Nothing without the file, or for what no headset has.
	[[nodiscard]] std::optional<VrOptics> Load() const {
		float o[5] = {};
		FILE* f    = std::fopen(m_path.c_str(), "r");
		if (f == nullptr) {
			return std::nullopt;
		}
		const bool all = std::fscanf(f, "%f %f %f %f %f", &o[0], &o[1], &o[2], &o[3], &o[4]) == 5;
		std::fclose(f);
		const float left[4] = {o[0], o[1], o[2], o[3]}, right[4] = {o[1], o[0], o[2], o[3]};
		VrOptics    lenses;
		return all && CombineEyes(left, right, o[4], lenses) ? std::optional(lenses) : std::nullopt;
	}

	// Writes them down when they changed. A write that fails is said once and tried again, every 5 s at most (`now`: ms).
	void Keep(const VrOptics& now_there, uint64_t now) {
		const auto& a = now_there;
		const auto& b = m_kept;
		if (std::abs(a.out - b.out) + std::abs(a.in - b.in) + std::abs(a.top - b.top) + std::abs(a.bottom - b.bottom) + std::abs(a.eye_offset_m - b.eye_offset_m) < 0.0003f ||
		    now < m_again) {
			return;
		}
		if (Write(a)) {
			m_kept = a;
			m_told = false;
			return;
		}
		m_again = now + 5000;
		if (!std::exchange(m_told, true)) {
			std::fprintf(stderr, "headset link: the headset's lenses could not be written to %s (%s): a title that asks for them at its start gets the ones before\n", m_path.c_str(),
			             std::strerror(errno));
		}
	}

private:
	[[nodiscard]] bool Write(const VrOptics& o) const {
		FILE* f = std::fopen(m_path.c_str(), "w");
		if (f == nullptr) {
			return false;
		}
		const bool written = std::fprintf(f, "%.5f %.5f %.5f %.5f %.5f\n", o.out, o.in, o.top, o.bottom, o.eye_offset_m * 2.0f) > 0;
		return std::fclose(f) == 0 && written; // (a full disk shows itself only here)
	}

	std::string m_path;
	VrOptics    m_kept;
	uint64_t    m_again = 0;
	bool        m_told  = false;
};

} // namespace Libs::Vr

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLENSES_H_
