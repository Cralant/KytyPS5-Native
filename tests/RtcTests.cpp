#include "common/abi.h"
#include "loader/symbolDatabase.h"

#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <gtest/gtest.h>
#include <string>

namespace Libs::LibRtc {
void InitRtc_1(Loader::SymbolDatabase* symbols);
} // namespace Libs::LibRtc

namespace {

struct RtcDateTime {
	uint16_t year;
	uint16_t month;
	uint16_t day;
	uint16_t hour;
	uint16_t minute;
	uint16_t second;
	uint32_t microsecond;
};

constexpr int RTC_ERROR_INVALID_DAY = -2135621622;

class Rtc: public testing::Test {
protected:
	void SetUp() override { Libs::LibRtc::InitRtc_1(&m_symbols); }

	template <typename F>
	F Find(const char* nid) {
		const auto* symbol = m_symbols.FindByNid(nid, Loader::SymbolType::Func);
		EXPECT_NE(symbol, nullptr);
		return reinterpret_cast<F>(symbol->vaddr);
	}

private:
	Loader::SymbolDatabase m_symbols;
};

TEST_F(Rtc, CalendarQueriesFollowTheGregorianCalendar) {
	const auto check_valid  = Find<int(KYTY_SYSV_ABI*)(const RtcDateTime*)>("lPEBYdVX0XQ");
	const auto day_of_week  = Find<int(KYTY_SYSV_ABI*)(int, int, int)>("CyIK-i4XdgQ");
	const auto is_leap_year = Find<int(KYTY_SYSV_ABI*)(int)>("Ug8pCwQvh0c");
	const auto days_in      = Find<int(KYTY_SYSV_ABI*)(int, int)>("3O7Ln8AqJ1o");

	EXPECT_EQ(is_leap_year(2024), 1);
	EXPECT_EQ(is_leap_year(1900), 0);
	EXPECT_EQ(is_leap_year(2000), 1);
	// NOT CONFIRMED on a console (G348): this pins what Kyty does after the year 9999.
	EXPECT_EQ(is_leap_year(12000), 1);
	EXPECT_EQ(is_leap_year(12100), 0);
	EXPECT_EQ(days_in(2024, 2), 29);
	EXPECT_EQ(days_in(2023, 2), 28);
	EXPECT_EQ(days_in(2023, 4), 30);
	EXPECT_EQ(days_in(2023, 12), 31);
	// Sunday is 0.
	EXPECT_EQ(day_of_week(2024, 3, 10), 0);
	EXPECT_EQ(day_of_week(1, 1, 1), 1);

	RtcDateTime time {2024, 2, 29, 23, 59, 59, 999999};
	EXPECT_EQ(check_valid(&time), 0);
	time.year = 2023;
	EXPECT_EQ(check_valid(&time), RTC_ERROR_INVALID_DAY);
	time = {2023, 4, 31, 0, 0, 0, 0};
	EXPECT_EQ(check_valid(&time), RTC_ERROR_INVALID_DAY);
	time.day = 0;
	EXPECT_EQ(check_valid(&time), RTC_ERROR_INVALID_DAY);
	time.day = 257;
	EXPECT_EQ(check_valid(&time), RTC_ERROR_INVALID_DAY);
}

// obSCEne's log of a PS5 (12.40), but for the zone of a day behind: NOT CONFIRMED on a console (G348).
TEST_F(Rtc, RefusalsAtTheEdges) {
	const auto day_of_week = Find<int(KYTY_SYSV_ABI*)(int, int, int)>("CyIK-i4XdgQ");
	const auto get_time_t  = Find<int(KYTY_SYSV_ABI*)(const RtcDateTime*, int64_t*)>("BtqmpTRXHgk");
	const auto get_win32   = Find<int(KYTY_SYSV_ABI*)(const RtcDateTime*, uint64_t*)>("jfRO0uTjtzA");
	const auto format      = Find<int(KYTY_SYSV_ABI*)(char*, const uint64_t*, int)>("WJ3rqFwymew");
	constexpr int INVALID_VALUE = static_cast<int>(0x80b50003u);
	constexpr int INVALID_YEAR  = static_cast<int>(0x80b50008u);
	constexpr int INVALID_MONTH = static_cast<int>(0x80b50009u);

	EXPECT_EQ(day_of_week(0, 13, 1), INVALID_MONTH);
	EXPECT_EQ(day_of_week(0, 1, 1), INVALID_YEAR);

	RtcDateTime time {1969, 12, 31, 23, 59, 59, 0};
	int64_t     seconds = 7;
	EXPECT_EQ(get_time_t(&time, &seconds), INVALID_YEAR);
	EXPECT_EQ(seconds, 0);
	time = {1970, 1, 1, 0, 0, 1, 0};
	EXPECT_EQ(get_time_t(&time, &seconds), 0);
	EXPECT_EQ(seconds, 1);

	time           = {1600, 1, 1, 0, 0, 0, 0};
	uint64_t win32 = 7;
	EXPECT_EQ(get_win32(&time, &win32), INVALID_YEAR);
	EXPECT_EQ(win32, 0u);
	time = {1601, 1, 1, 0, 0, 1, 0};
	EXPECT_EQ(get_win32(&time, &win32), 0);
	EXPECT_EQ(win32, 10000000u);

	const uint64_t tick     = 0xe31da2ec20a614;
	char           text[64] = "untouched";
	EXPECT_EQ(format(text, &tick, 1440), INVALID_VALUE);
	EXPECT_EQ(format(text, &tick, -1440), INVALID_VALUE);
	EXPECT_STREQ(text, "untouched");
	EXPECT_EQ(format(text, &tick, 540), 0);
	EXPECT_STREQ(text, "2026-10-12T21:34:56.78+09:00");
}

constexpr uint64_t UNTOUCHED = 0xcccccccccccccccc;

// The values here are a PS5's (12.40, obSCEne's log, MIT) where nothing else is said.
TEST_F(Rtc, TicksCompareAsUnsignedNumbers) {
	const auto compare = Find<int(KYTY_SYSV_ABI*)(const uint64_t*, const uint64_t*)>("fNaZ4DbzHAE");
	ASSERT_NE(compare, nullptr);
	const uint64_t small = 1000, big = 2000, last = UINT64_MAX;
	EXPECT_EQ(compare(&small, &small), 0);
	EXPECT_EQ(compare(&small, &big), -1);
	EXPECT_EQ(compare(&big, &small), 1);
	EXPECT_EQ(compare(&last, &small), 1); // ours: a tick has no sign, and a missing one is refused as by every call here
	EXPECT_EQ(compare(nullptr, &small), static_cast<int>(0x80b50002u));
	EXPECT_EQ(compare(&small, nullptr), static_cast<int>(0x80b50002u));
}

TEST_F(Rtc, MonthsAndYearsEndOnTheLastDay) {
	using Add = int(KYTY_SYSV_ABI*)(uint64_t*, const uint64_t*, int);
	const auto months = Find<Add>("CL6y9q-XbuQ");
	const auto years  = Find<Add>("-5y2uJ62qS8");
	ASSERT_NE(months, nullptr);
	ASSERT_NE(years, nullptr);

	uint64_t       out    = 0;
	const uint64_t jan_31 = 0xe309acd374f000ull; // 2026-01-31 12:00
	EXPECT_EQ(months(&out, &jan_31, 1), 0);
	EXPECT_EQ(out, 0xe30be017037000ull); // 2026-02-28 12:00
	const uint64_t feb_29 = 0xe2d282fedbb000ull; // 2024-02-29 12:00
	EXPECT_EQ(years(&out, &feb_29, 1), 0);
	EXPECT_EQ(out, 0xe2ef318aef9000ull); // 2025-02-28 12:00

	// By the calendar: backwards over a year, into a leap year, and out of the years there are.
	EXPECT_EQ(months(&out, &jan_31, -13), 0);
	EXPECT_EQ(out, jan_31 - 396ull * 86400000000ull); // 2024-12-31
	EXPECT_EQ(months(&out, &jan_31, 25), 0);
	EXPECT_EQ(out, jan_31 + (730ull + 29ull) * 86400000000ull); // 2028-02-29
	out = UNTOUCHED;
	EXPECT_NE(years(&out, &jan_31, 8000), 0);
	EXPECT_NE(years(&out, &jan_31, -2026), 0);
	EXPECT_EQ(months(nullptr, &jan_31, 1), static_cast<int>(0x80b50002u));
	EXPECT_EQ(months(&out, nullptr, 1), static_cast<int>(0x80b50002u));
	EXPECT_EQ(out, UNTOUCHED);
}

TEST_F(Rtc, Rfc3339TextNeedsAZone) {
	const auto parse = Find<int(KYTY_SYSV_ABI*)(uint64_t*, const char*)>("99bMGglFW3I");
	uint64_t   tick  = 0;
	EXPECT_EQ(parse(&tick, "2026-10-12T12:34:56.789Z"), 0);
	EXPECT_EQ(tick, 0xe31da2ec20a608ull);
	EXPECT_EQ(parse(&tick, "2026-10-12T12:34:56+09:00"), 0);
	EXPECT_EQ(tick, 0xe31d9b60e3d800ull);
	tick = UNTOUCHED;
	EXPECT_EQ(parse(&tick, "2026-10-12T12:34:56"), static_cast<int>(0x80b50007u));
	EXPECT_EQ(parse(&tick, "2026-10-12 12:34:56Z"), static_cast<int>(0x80b50007u));
	// ours: a zone cut short is no zone, and a month 13 is what sceRtcGetTick calls it
	EXPECT_EQ(parse(&tick, "2026-10-12T12:34:56+0"), static_cast<int>(0x80b50007u));
	EXPECT_EQ(parse(&tick, "2026-13-12T12:34:56Z"), static_cast<int>(0x80b50009u));
	EXPECT_EQ(tick, UNTOUCHED);
}

std::tm LocalTime(std::time_t seconds) {
	std::tm local {};
#ifdef _WIN32
	_localtime64_s(&local, &seconds);
#else
	localtime_r(&seconds, &local);
#endif
	return local;
}

bool SameMinute(const RtcDateTime& time, const std::tm& local) {
	return time.year == local.tm_year + 1900 && time.month == local.tm_mon + 1 &&
	       time.day == local.tm_mday && time.hour == local.tm_hour && time.minute == local.tm_min;
}

TEST_F(Rtc, CurrentLocalClockMatchesTheHostLocalTime) {
	const auto local_clock = Find<int(KYTY_SYSV_ABI*)(RtcDateTime*)>("ZPD1YOKI+Kw");

	RtcDateTime time {};
	const auto  before = std::time(nullptr);
	ASSERT_EQ(local_clock(&time), 0);
	const auto after = std::time(nullptr);
	EXPECT_TRUE(SameMinute(time, LocalTime(before)) || SameMinute(time, LocalTime(after)));
}

#ifndef _WIN32
TEST_F(Rtc, UtcAndLocalTimeFollowTheHostZoneOfThatMoment) {
	struct Tick {
		uint64_t tick;
	};
	const auto to_local = Find<int(KYTY_SYSV_ABI*)(const Tick*, Tick*)>("M1TvFst-jrM");
	const auto to_utc   = Find<int(KYTY_SYSV_ABI*)(const Tick*, Tick*)>("8Yr143yEnRo");

	constexpr uint64_t EPOCH = 0xdcbffeff2bc000ull;
	constexpr uint64_t HOUR  = 3600000000ull;
	const auto         at    = [](std::time_t utc) { return Tick {EPOCH + static_cast<uint64_t>(utc) * 1000000u + 123456u}; };
	const auto         check = [&](std::time_t utc, int64_t hours) {
		const auto in = at(utc);
		Tick       local {}, back {};
		EXPECT_EQ(to_local(&in, &local), 0);
		EXPECT_EQ(static_cast<int64_t>(local.tick - in.tick), hours * static_cast<int64_t>(HOUR));
		EXPECT_EQ(to_utc(&local, &back), 0);
		EXPECT_EQ(back.tick, in.tick);
	};

	const char*       old  = std::getenv("TZ");
	const std::string keep = old != nullptr ? old : "";
	// Two hours ahead, three in summer: forward 2026-03-29 01:00 UTC, back 2026-10-25 01:00 UTC.
	setenv("TZ", "EET-2EEST,M3.5.0/3,M10.5.0/4", 1);
	tzset();
	check(1767225600, 2);     // 2026-01-01 00:00 UTC, whatever the season of the run
	check(1782864000, 3);     // 2026-07-01 00:00 UTC
	check(1774745999, 2);     // the last second before summer time
	check(1774746000, 3);     // its first
	check(1792889999, 3);     // the last second of summer time
	check(-86400 * 365, 2);   // 1969: before the epoch
	// 03:30 comes twice on 2026-10-25: the first one is meant, 00:30 UTC.
	Tick local = at(1792888200 + 3 * 3600), utc {};
	EXPECT_EQ(to_utc(&local, &utc), 0);
	EXPECT_EQ(utc.tick, at(1792888200).tick);
	// 03:30 never was on 2026-03-29: half an hour after the change, 01:30 UTC.
	local = at(1774747800 + 2 * 3600);
	EXPECT_EQ(to_utc(&local, &utc), 0);
	EXPECT_EQ(utc.tick, at(1774747800).tick);
	// West of Greenwich, and a tick too small to move back.
	setenv("TZ", "EST5", 1);
	tzset();
	check(1767225600, -5);
	const Tick first {HOUR};
	EXPECT_EQ(to_local(&first, &local), -2135621629);
	EXPECT_NE(to_local(nullptr, &local), 0);
	EXPECT_NE(to_utc(&local, nullptr), 0);

	if (old != nullptr) {
		setenv("TZ", keep.c_str(), 1);
	} else {
		unsetenv("TZ");
	}
	tzset();
}

#endif

} // namespace

int main(int argc, char** argv) {
	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
