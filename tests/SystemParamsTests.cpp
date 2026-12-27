#include "libs/hostZone.h"
#include "libs/systemParams.h"

#include <ctime>
#include <cstdlib>
#include <gtest/gtest.h>

// KYTY_SYSPARAM_HOST: the console's date format, time format, time zone and daylight saving from the host's.

namespace {

namespace Host = Libs::SystemService::HostParams;

} // namespace

TEST(SystemParamsHost, DateFormatFollowsFieldOrder) {
	EXPECT_EQ(Host::DateFormatOf("%d.%m.%y"), Host::DATE_DDMMYYYY);   // uk_UA, de_DE
	EXPECT_EQ(Host::DateFormatOf("%d/%m/%Y"), Host::DATE_DDMMYYYY);   // en_GB
	EXPECT_EQ(Host::DateFormatOf("%m/%d/%Y"), Host::DATE_MMDDYYYY);   // en_US
	EXPECT_EQ(Host::DateFormatOf("%Y年%m月%d日"), Host::DATE_YYYYMMDD); // ja_JP
	EXPECT_EQ(Host::DateFormatOf("%Y-%m-%d"), Host::DATE_YYYYMMDD);   // sv_SE
	EXPECT_EQ(Host::DateFormatOf("%-d %b %Y"), Host::DATE_DDMMYYYY);
	EXPECT_EQ(Host::DateFormatOf("%Ey/%Om/%Od"), Host::DATE_YYYYMMDD);
}

TEST(SystemParamsHost, DateFormatCompositeConversions) {
	EXPECT_EQ(Host::DateFormatOf("%D"), Host::DATE_MMDDYYYY);
	EXPECT_EQ(Host::DateFormatOf("%F"), Host::DATE_YYYYMMDD);
	EXPECT_EQ(Host::DateFormatOf("%a %F"), Host::DATE_YYYYMMDD);
}

TEST(SystemParamsHost, DateFormatUnknownLeavesTheFixedAnswer) {
	EXPECT_FALSE(Host::DateFormatOf(""));
	EXPECT_FALSE(Host::DateFormatOf("%d.%m"));
	EXPECT_FALSE(Host::DateFormatOf("%x"));
	EXPECT_FALSE(Host::DateFormatOf("%"));
	EXPECT_FALSE(Host::DateFormatOf("%%d %%m %%y"));
	EXPECT_FALSE(Host::DateFormatOf("%Y %d %m")); // no console setting for year, day, month
	EXPECT_FALSE(Host::DateFormatOf("%m %Y %d"));
}

TEST(SystemParamsHost, TimeFormat) {
	EXPECT_EQ(Host::TimeFormatOf("%T"), Host::TIME_24HOUR);          // uk_UA, de_DE
	EXPECT_EQ(Host::TimeFormatOf("%H:%M:%S"), Host::TIME_24HOUR);
	EXPECT_EQ(Host::TimeFormatOf("%r"), Host::TIME_12HOUR);          // en_US
	EXPECT_EQ(Host::TimeFormatOf("%I:%M:%S %p"), Host::TIME_12HOUR);
	EXPECT_EQ(Host::TimeFormatOf("%p %I:%M"), Host::TIME_12HOUR);
	EXPECT_EQ(Host::TimeFormatOf("%k:%M"), Host::TIME_24HOUR);
	EXPECT_EQ(Host::TimeFormatOf("%-I.%M"), Host::TIME_12HOUR);
	EXPECT_FALSE(Host::TimeFormatOf(""));
	EXPECT_FALSE(Host::TimeFormatOf("%M:%S"));
	EXPECT_FALSE(Host::TimeFormatOf("%%H"));
}

TEST(SystemParamsHost, ZoneIsStandardTimeInMinutes) {
	const auto zone = [](const char* tz, int64_t utc) {
		setenv("TZ", tz, 1);
		tzset();
		const auto offset = Libs::HostZone::At(utc);
		return Host::ZoneOf(offset.standard, offset.daylight);
	};
	constexpr int64_t WINTER = 1767225600, SUMMER = 1782864000; // 2026-01-01, 2026-07-01
	const auto        is = [](Host::Zone z, int minutes, int summertime) { return z.minutes == minutes && z.summertime == summertime; };
	EXPECT_TRUE(is(zone("EET-2EEST,M3.5.0/3,M10.5.0/4", WINTER), 120, 0));
	EXPECT_TRUE(is(zone("EET-2EEST,M3.5.0/3,M10.5.0/4", SUMMER), 120, 1));
	// UTC+3 without daylight saving: the fixed answer of before.
	EXPECT_TRUE(is(zone("MSK-3", SUMMER), 180, 0));
	EXPECT_TRUE(is(zone("EST5EDT,M3.2.0,M11.1.0", SUMMER), -300, 1));
	EXPECT_TRUE(is(zone("EST5EDT,M3.2.0,M11.1.0", WINTER), -300, 0));
	EXPECT_TRUE(is(zone("IST-5:30", SUMMER), 330, 0));
	EXPECT_TRUE(is(zone("UTC0", SUMMER), 0, 0));
	// Half an hour of daylight saving, in the southern summer (Lord Howe Island).
	EXPECT_TRUE(is(zone("LHST-10:30LHDT-11,M10.1.0,M4.1.0", WINTER), 630, 1));
	EXPECT_TRUE(is(zone("LHST-10:30LHDT-11,M10.1.0,M4.1.0", SUMMER), 630, 0));
	// A winter time that is the exception counts as standard time as a whole (Dublin's rule).
	EXPECT_TRUE(is(zone("IST-1GMT0,M10.5.0,M3.5.0/1", WINTER), 0, 0));
	EXPECT_TRUE(is(zone("IST-1GMT0,M10.5.0,M3.5.0/1", SUMMER), 60, 0));
}

TEST(SystemParamsHost, TimeLocalePrecedence) {
	EXPECT_EQ(Host::TimeLocaleOf("de_DE.UTF-8", "uk_UA.UTF-8", "fr_FR.UTF-8", "en_US.UTF-8", "ja_JP.UTF-8"), "de_DE.UTF-8");
	EXPECT_EQ(Host::TimeLocaleOf("", "uk_UA.UTF-8", "fr_FR.UTF-8", "en_US.UTF-8", ""), "uk_UA.UTF-8");
	// The BC-250's game session: LANG alone in the environment, LC_TIME in /etc/locale.conf.
	EXPECT_EQ(Host::TimeLocaleOf("", "", "uk_UA.UTF-8", "en_US.UTF-8", "en_US.UTF-8"), "uk_UA.UTF-8");
	EXPECT_EQ(Host::TimeLocaleOf("", "", "", "en_US.UTF-8", "ja_JP.UTF-8"), "en_US.UTF-8");
	EXPECT_EQ(Host::TimeLocaleOf("", "", "", "", "ja_JP.UTF-8"), "ja_JP.UTF-8");
	EXPECT_TRUE(Host::TimeLocaleOf("", "", "", "", "").empty());
	EXPECT_TRUE(Host::TimeLocaleOf("", "", "", "C", "").empty());
	EXPECT_TRUE(Host::TimeLocaleOf("", "POSIX", "uk_UA.UTF-8", "en_US.UTF-8", "").empty());
	EXPECT_TRUE(Host::TimeLocaleOf("C.UTF-8", "uk_UA.UTF-8", "", "", "").empty());
}

TEST(SystemParamsHost, LocaleConf) {
	const char* conf = "LANG=en_US.UTF-8\n# LC_TIME=de_DE.UTF-8\nLC_TIME=uk_UA.UTF-8\r\n  LC_NUMERIC = x\nLC_TIMEX=no\n";
	EXPECT_EQ(Host::LocaleConfValue(conf, "LC_TIME"), "uk_UA.UTF-8");
	EXPECT_EQ(Host::LocaleConfValue(conf, "LANG"), "en_US.UTF-8");
	EXPECT_EQ(Host::LocaleConfValue(conf, "LC_ALL"), "");
	EXPECT_EQ(Host::LocaleConfValue("LANG=\"ja_JP.UTF-8\"", "LANG"), "ja_JP.UTF-8");
	EXPECT_EQ(Host::LocaleConfValue("LANG='ja_JP.UTF-8'\nLANG=fr_FR.UTF-8", "LANG"), "fr_FR.UTF-8");
	EXPECT_EQ(Host::LocaleConfValue("", "LANG"), "");
}

TEST(SystemParamsConsole, MeasuredValues) {
	namespace Console = Libs::SystemService::ConsoleParams;
	EXPECT_EQ(Console::ValueOf(100), 0); // captions off
	EXPECT_EQ(Console::ValueOf(208), 0); // screen reader off
	EXPECT_EQ(Console::ValueOf(101), 1);
	EXPECT_EQ(Console::ValueOf(102), 2);
	EXPECT_EQ(Console::ValueOf(103), 100);
	EXPECT_EQ(Console::ValueOf(104), 0x20202);
	EXPECT_EQ(Console::ValueOf(209), 1);
	EXPECT_EQ(Console::ValueOf(210), 71);
	int answered = 0;
	for (int id = 0; id <= 2048; id++) {
		answered += Console::ValueOf(id).has_value() ? 1 : 0;
	}
	EXPECT_EQ(answered, 27); // 100 to 111, 200 to 213, 300
	EXPECT_FALSE(Console::ValueOf(112));
	EXPECT_FALSE(Console::ValueOf(214));
}

int main(int argc, char** argv) {
	::testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
