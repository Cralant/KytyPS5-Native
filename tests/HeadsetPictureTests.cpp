// What a title gives the headset to show (libs/hmd2Picture.h), and where a flat picture goes in the eyes' image
// (graphics/presentation/headsetLayout.h). The structures are those PPSA01317 passed (run of 2026-12-27).
#include "graphics/presentation/headsetLayout.h"
#include "graphics/presentation/vrInput.h"
#include "libs/hmd2Picture.h"

#include <cmath>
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

// The layer of a flip that shows the film: one 3840x2160 texture in the same memory.
SceHmd2ReprojectionSettingHead Film() {
	SceHmd2ReprojectionSettingHead s {};
	s.layerType             = 0x12;
	const uint32_t words[8] = {0x1203c000, 0xc3200000, 0x021bc3bf, 0x91b00fac, 0, 0x00700000, 0x207b0000, 0x00120017};
	std::memcpy(s.textures[0], words, sizeof(words));
	s.textures[1][0] = 0x92; // the sampler: not a texture
	s.textures[1][1] = 0x00fff000;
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

	const auto film = Film();
	CHECK(ReadReprojectionPicture(film.layerType, film.textures, p, &why));
	CHECK(p.count == 1 && !p.stereo && p.width == 3840 && p.height == 2160);
	CHECK(p.textures[1][0] == 0); // the sampler was not taken for a texture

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

void Flips() {
	FlipPictures        flips;
	ReprojectionPicture a, b, out;
	a.width = 1;
	b.width = 2;
	// Given ahead, three flips deep, as the title does; each flip gets its own.
	flips.Set(2, 3, a);
	flips.Set(0, 4, b);
	CHECK(flips.Take(0, 4, out) && out.width == 2);
	CHECK(flips.Take(2, 3, out) && out.width == 1);
	CHECK(!flips.Take(2, 3, out)); // once
	CHECK(!flips.Take(2, 4, out)); // another flip's
	// Given again before the flip: the last one holds.
	flips.Set(1, 5, a);
	flips.Set(1, 5, b);
	CHECK(flips.Take(1, 5, out) && out.width == 2 && !flips.Take(1, 5, out));
	flips.Set(1, 6, a);
	flips.Clear(); // the port was closed
	CHECK(!flips.Take(1, 6, out));
	// Never taken: the oldest goes, the last 32 stay.
	for (int i = 0; i < 100; i++) {
		a.width = static_cast<uint32_t>(i);
		flips.Set(i % 3, i, a);
	}
	CHECK(!flips.Take(67 % 3, 67, out));
	CHECK(flips.Take(68 % 3, 68, out) && out.width == 68);
	CHECK(flips.Take(99 % 3, 99, out) && out.width == 99);
}

void FlatRect() {
	using namespace Libs::Vr;
	constexpr EyeTangents fov {1.428f, 0.916f, 1.244f, 1.244f};
	const auto            l = FlatPictureRect(0, 3840, 2160, 2000, 2040, fov, 0.0315f);
	const auto            r = FlatPictureRect(1, 3840, 2160, 2000, 2040, fov, 0.0315f);
	// The eyes mirror each other, each inside its half, with the picture's shape.
	CHECK(l.x0 > 0 && l.x1 <= 2000 && r.x0 >= 2000 && r.x1 < 4000);
	CHECK(std::abs((2000 - l.x1) - (r.x0 - 2000)) <= 1 && std::abs(l.x0 - (4000 - r.x1)) <= 1);
	CHECK(l.y0 == r.y0 && l.y1 == r.y1 && std::abs((l.y0 + l.y1) / 2 - 1020) <= 1);
	const float per_x = 2000.0f / (1.428f + 0.916f);
	const float per_y = 2040.0f / (2 * 1.244f);
	CHECK(std::abs((l.x1 - l.x0) / per_x / ((l.y1 - l.y0) / per_y) - 16.0f / 9.0f) < 0.01f);
	// The eyes meet: seen from its eye, each centre lies half the eye distance inwards at the picture's distance.
	const float left_centre  = (l.x0 + l.x1) / 2.0f / per_x - 1.428f;
	const float right_centre = (r.x0 + r.x1 - 4000) / 2.0f / per_x - 0.916f;
	CHECK(std::abs(left_centre - 0.0315f / FLAT_DISTANCE_M) < 0.002f && std::abs(right_centre + 0.0315f / FLAT_DISTANCE_M) < 0.002f);
}

// What a title learns of the headset.
void Optics() {
	using namespace Libs::Vr;
	VrOptics o;
	CHECK(o.out == FOV_TAN_OUT && o.eye_offset_m == EYE_OFFSET_M);
	// Each eye sees further outwards; the right eye a little less.
	const float left[4] = {1.4f, 0.9f, 1.1f, 1.2f}, right[4] = {0.95f, 1.3f, 1.15f, 1.1f};
	CHECK(CombineEyes(left, right, 0.066f, o));
	CHECK(o.out == 1.4f && o.in == 0.95f && o.top == 1.15f && o.bottom == 1.2f && std::abs(o.eye_offset_m - 0.033f) < 1e-6f);
	// Nonsense changes nothing.
	const float none[4] = {};
	CHECK(!CombineEyes(none, none, 0.063f, o) && !CombineEyes(left, right, 0.0f, o) && o.out == 1.4f);
	// Straight ahead, 30 degrees to the right (about -y) and 30 degrees up (about +x).
	const auto near = [](const VrGaze& g, float x, float y, float z) {
		return g.valid && std::abs(g.direction[0] - x) < 1e-5f && std::abs(g.direction[1] - y) < 1e-5f && std::abs(g.direction[2] - z) < 1e-5f;
	};
	const float s = std::sin(0.2617994f), c = std::cos(0.2617994f);
	CHECK(near(GazeOf({true}), 0.0f, 0.0f, -1.0f));
	CHECK(near(GazeOf({true, {0.0f, -s, 0.0f, c}}), 0.5f, 0.0f, -0.8660254f));
	CHECK(near(GazeOf({true, {s, 0.0f, 0.0f, c}}), 0.0f, 0.5f, -0.8660254f));
	CHECK(!GazeOf({}).valid);
}

} // namespace

int main() {
	Pictures();
	Flips();
	FlatRect();
	Optics();
	std::printf(g_failed == 0 ? "headset picture tests passed\n" : "headset picture tests: %d failed\n", g_failed);
	return g_failed == 0 ? 0 : 1;
}
