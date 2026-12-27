#ifndef LIBS_HOSTZONE_H_
#define LIBS_HOSTZONE_H_

#include "common/common.h"

#include <cstdint>
#include <ctime>
#include <initializer_list>

// The host's time zone as the title's: one source for sceKernelGettimezone and the two kernel conversions, libSceRtc and
// the system service's zone and summer time settings, so that they cannot disagree.
namespace Libs::HostZone {

// Seconds east of UTC. A console keeps the zone's standard offset and its daylight saving apart.
struct Offset {
	int32_t standard = 0;
	int32_t daylight = 0; // in force, 0 outside daylight saving

	[[nodiscard]] int32_t Total() const { return standard + daylight; }
};

namespace Detail {

struct Moment {
	int32_t total = 0;
	bool    dst   = false;
};

inline Moment At(int64_t utc) {
	const auto time = static_cast<std::time_t>(utc);
	std::tm    local {};
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
	if (_localtime64_s(&local, &time) != 0) {
		return {};
	}
	const bool dst = local.tm_isdst > 0;
	return {static_cast<int32_t>(_mkgmtime64(&local) - time), dst};
#else
	if (localtime_r(&time, &local) == nullptr) {
		return {};
	}
	return {static_cast<int32_t>(local.tm_gmtoff), local.tm_isdst > 0};
#endif
}

constexpr int64_t DAY = 86400;

} // namespace Detail

// The offset at a moment of UTC. The host says whether daylight saving is in force, not how much it is: that is the
// difference to a moment close by without it. A zone that calls its winter time the exception (a negative amount), or has
// none without within a year, counts as standard time as a whole.
// Cost: one conversion by the C library in standard time, two or three in daylight saving that lasts up to eight months
// (four months back or four months ahead is outside it).
inline Offset At(int64_t utc) {
	const auto now = Detail::At(utc);
	if (now.dst) {
		for (const int64_t days: {120, 30, 60, 90, 150, 180, 210, 240, 270, 300, 330, 360, 390}) {
			for (const int64_t other: {utc - days * Detail::DAY, utc + days * Detail::DAY}) {
				if (const auto then = Detail::At(other); !then.dst) {
					const int32_t amount = now.total - then.total;
					return amount > 0 ? Offset {then.total, amount} : Offset {now.total, 0};
				}
			}
		}
	}
	return {now.total, 0};
}

// The seconds east of UTC alone, daylight saving included: one conversion.
inline int32_t TotalAt(int64_t utc) { return Detail::At(utc).total; }

namespace Detail {

// A moment whose offset holds for a local time. A local time that never was (the clock went forward) counts on with the
// offset from before the change. One that comes twice (the clock went back) goes by isdst, a tm_isdst: 0 is the second, else
// the first.
inline int64_t MomentForLocal(int64_t local, int isdst) {
	const auto before = At(local - DAY).total;
	const auto after  = At(local + DAY).total;
	if (before == after) {
		return local - before;
	}
	const bool is_before = At(local - before).total == before;
	const bool is_after  = At(local - after).total == after;
	if (is_after && (isdst == 0 || !is_before)) {
		return local - after;
	}
	return is_before ? local - before : local - DAY;
}

} // namespace Detail

// The offset for a local time, and its seconds alone.
inline Offset  AtLocal(int64_t local, int isdst = -1) { return At(Detail::MomentForLocal(local, isdst)); }
inline int32_t TotalAtLocal(int64_t local) { return TotalAt(Detail::MomentForLocal(local, -1)); }

// What the zone adds in summer, whatever the season: 0 for a zone without daylight saving in the last year. Read once.
inline int32_t DaylightAmount() {
	static const int32_t amount = [] {
		const auto now = static_cast<int64_t>(std::time(nullptr));
		for (int64_t days = 0; days <= 390; days += 30) {
			if (const auto offset = At(now - days * Detail::DAY); offset.daylight != 0) {
				return offset.daylight;
			}
		}
		return 0;
	}();
	return amount;
}

} // namespace Libs::HostZone

#endif // LIBS_HOSTZONE_H_
