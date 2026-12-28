#include "libs/padShaping.h"

#include <cmath>
#include <gtest/gtest.h>

using namespace Libs::Controller::PadShaping;

TEST(PadShaping, DefaultsChangeNothing) {
	for (int x = 0; x < 256; x++) {
		EXPECT_EQ(Light(static_cast<uint8_t>(x), kLightBright), x);
		EXPECT_EQ(Trigger(x, 0, 100), x);
		for (int y = 0; y < 256; y++) {
			ASSERT_EQ(Stick({x, y}, 0), (std::array<int, 2> {x, y}));
			ASSERT_EQ(Stick({x, y}, -1), (std::array<int, 2> {x, y})); // (no line in the profile)
		}
	}
}

TEST(PadShaping, Light) {
	EXPECT_EQ(Light(255, kLightMedium), 128);
	EXPECT_EQ(Light(255, kLightDim), 51);
	EXPECT_EQ(Light(0, kLightDim), 0);
	EXPECT_EQ(Light(1, kLightDim), 1); // on stays on
	EXPECT_EQ(DualSenseLightLevel(kLightBright), 0);
	EXPECT_EQ(DualSenseLightLevel(kLightMedium), 1);
	EXPECT_EQ(DualSenseLightLevel(kLightDim), 2);
	EXPECT_EQ(DualSenseLightLevel(76), 0);
	EXPECT_EQ(DualSenseLightLevel(75), 1);
	EXPECT_EQ(DualSenseLightLevel(10), 2);
}

TEST(PadShaping, StickRestsInsideTheZone) {
	const auto rest = std::array<int, 2> {128, 128};
	for (int percent = 5; percent <= 30; percent += 5) {
		for (int x = 0; x < 256; x++) {
			for (int y = 0; y < 256; y++) {
				const auto   out = Stick({x, y}, percent);
				const double way = std::hypot(x - 128, y - 128) / 127.0;
				if (way <= percent / 100.0) {
					ASSERT_EQ(out, rest) << x << " " << y;
				} else if (way >= 1.0) {
					ASSERT_EQ(out, (std::array<int, 2> {x, y})); // the rim and the corners
				} else {
					// The way behind the zone, stretched, in the same direction (a step of rounding on each axis).
					const double want = (way - percent / 100.0) / (1.0 - percent / 100.0) * 127.0;
					ASSERT_NEAR(std::hypot(out[0] - 128, out[1] - 128), want, 0.75) << x << " " << y;
					ASSERT_NEAR((out[0] - 128) * (y - 128), (out[1] - 128) * (x - 128), 0.5 * (std::abs(x - 128) + std::abs(y - 128)) + 0.001);
				}
			}
		}
	}
}

TEST(PadShaping, StickBeginsAtNothingAndReachesTheRim) {
	// 20 percent of 127 is 25.4: 26 off the centre is the first step behind it.
	EXPECT_EQ(Stick({128 + 25, 128}, 20)[0], 128);
	EXPECT_EQ(Stick({128 + 26, 128}, 20)[0], 129);
	EXPECT_EQ(Stick({128 - 26, 128}, 20)[0], 127);
	EXPECT_EQ(Stick({255, 128}, 20)[0], 255);
	EXPECT_EQ(Stick({0, 128}, 20)[0], 0);
	int last = 128;
	for (int x = 128; x < 256; x++) {
		const int out = Stick({x, 128}, 30)[0];
		EXPECT_GE(out, last);
		last = out;
	}
}

TEST(PadShaping, TriggerStartAndEnd) {
	EXPECT_EQ(Trigger(0, 20, 80), 0);
	EXPECT_EQ(Trigger(51, 20, 80), 0);
	EXPECT_EQ(Trigger(52, 20, 80), 2);
	EXPECT_EQ(Trigger(203, 20, 80), 253);
	EXPECT_EQ(Trigger(204, 20, 80), 255);
	EXPECT_EQ(Trigger(255, 20, 80), 255);
	EXPECT_EQ(Trigger(128, 50, 100), 0);
	EXPECT_EQ(Trigger(129, 50, 100), 2);
	EXPECT_EQ(Trigger(254, 5, 100), 254);
	EXPECT_EQ(Trigger(1, 0, 50), 2);
	EXPECT_EQ(Trigger(0, 0, 50), 0);
	// Both at the same place: a button.
	EXPECT_EQ(Trigger(128, 50, 50), 0);
	EXPECT_EQ(Trigger(129, 50, 50), 255);
	for (const int start: {0, 5, 10, 15, 20, 30, 40, 50}) {
		for (const int end: {100, 95, 90, 85, 80, 70, 60, 50}) {
			int last = 0;
			for (int value = 0; value < 256; value++) {
				const int out = Trigger(value, start, end);
				ASSERT_GE(out, last) << start << " " << end << " " << value;
				ASSERT_EQ(out > 0, value > (255 * start + 50) / 100); // pressed right behind the start
				last = out;
			}
			ASSERT_EQ(last, 255);
		}
	}
}

int main(int argc, char** argv) {
	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
