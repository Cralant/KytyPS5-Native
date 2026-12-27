// What a title gives the headset to show (libs/hmd2Picture.h). The structure is the one PPSA01317 registered (run of
// 2026-12-27).
#include "libs/hmd2Picture.h"

#include <cstdio>
#include <cstdlib>

using namespace Libs::Hmd2;

namespace {

int g_failed = 0;

void Check(bool ok, const char* what, int line) {
	if (!ok) {
		std::printf("FAILED line %d: %s\n", line, what);
		g_failed++;
	}
}
#define CHECK(x) Check((x), #x, __LINE__)

// The registered layer: two layers of one 2400x2040 array, both with DCC.
SceHmd2ReprojectionSource Registered() {
	SceHmd2ReprojectionSource s {};
	s.layerType               = 0x10;
	const uint32_t words[16] = {0x1203c000, 0xc3200000, 0x01fdc257, 0xd1b00fac, 0,          0x00700000, 0x207b0000, 0x00120017,
	                            0x1203c000, 0xc3200000, 0x01fdc257, 0xd1b00fac, 0x00010001, 0x00700000, 0x207b0000, 0x00120017};
	std::memcpy(s.data, words, sizeof(words));
	return s;
}

void Pictures() {
	const char*         why = nullptr;
	ReprojectionPicture p;
	const auto          reg = Registered();
	CHECK(ReadReprojectionPicture(reg.layerType, reg.data, p, &why));
	CHECK(p.count == 2 && p.stereo && p.width == 2400 && p.height == 2040);
	// The right eye keeps its layer and its DCC.
	CHECK(p.textures[1][4] == 0x00010001 && p.textures[1][6] == 0x207b0000 && p.textures[1][7] == 0x00120017);
	CHECK(p.pixel_format != 0);

	// Two separate textures.
	auto two = Registered();
	two.data[8] += 0x26000;
	two.data[12] = 0;
	CHECK(ReadReprojectionPicture(two.layerType, two.data, p, &why) && p.count == 2 && p.textures[1][0] == two.data[8]);
	// One texture for both eyes: they are side by side in it.
	auto one = Registered();
	std::memcpy(&one.data[8], &one.data[0], 32);
	CHECK(ReadReprojectionPicture(one.layerType, one.data, p, &why) && p.count == 1 && p.stereo);

	// Refused, with a reason and no picture.
	auto bad = Registered();
	bad.data[10] = 0x021bc3bf;
	why          = nullptr;
	CHECK(!ReadReprojectionPicture(bad.layerType, bad.data, p, &why) && why != nullptr && p.count == 0);
	bad         = Registered();
	bad.data[0] = 0;
	bad.data[1] &= ~0xffu;
	why = nullptr;
	CHECK(!ReadReprojectionPicture(bad.layerType, bad.data, p, &why) && why != nullptr);
	why = nullptr;
	CHECK(!ReadReprojectionPicture(0x11, reg.data, p, &why) && why != nullptr);
}

} // namespace

int main() {
	Pictures();
	std::printf(g_failed == 0 ? "headset picture tests passed\n" : "headset picture tests: %d failed\n", g_failed);
	return g_failed == 0 ? 0 : 1;
}
