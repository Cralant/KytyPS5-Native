// What a title gives the headset to show (libs/hmd2Picture.h), and where a flat picture goes in the eyes' image
// (graphics/presentation/headsetLayout.h). The structures are those PPSA01317 passed (run of 2026-12-27).
#include "libs/audioMix.h"
#include "libs/hapticShape.h"
#include "libs/headsetPad.h"
#include "graphics/presentation/headsetLayout.h"
#include "graphics/presentation/vrInput.h"
#include "libs/hmd2Picture.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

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
// Each picture goes out with the head it was drawn for, also when three are under way.
void Heads() {
	using namespace Libs::Vr;
	HeadReadings heads;
	const auto   at = [](float x, uint64_t state) { return HeadReading {{true, {0.0f, 0.0f, 0.0f, 1.0f}, {x, 0.0f, 0.0f}}, {}, state}; };
	CHECK(!heads.Find(0));
	heads.Keep(7, at(1.0f, 1));
	heads.Keep(8, at(2.0f, 2));
	heads.Keep(9, at(3.0f, 3));
	CHECK(heads.Find(7)->state == 1 && heads.Find(8)->state == 2 && heads.Find(9)->pose.position[0] == 3.0f);
	heads.Keep(8, at(2.5f, 4)); // asked again: drawn for the last answer
	CHECK(heads.Find(8)->state == 4 && heads.Find(7)->state == 1);
	for (int64_t i = 100; i < 132; i++) {
		heads.Keep(i, at(0.0f, static_cast<uint64_t>(i)));
	}
	// The order of PPSA01317: the reading for the next picture comes before the flip of this one.
	HeadReadings title;
	title.Keep(PictureOfReading(0, 6524), at(1.0f, 25541));
	title.Keep(PictureOfReading(0, 6525), at(2.0f, 25543));
	CHECK(title.Find(6524)->state == 25541 && title.Find(6525)->state == 25543);
	CHECK(PictureOfReading(9, 6525) == 9);
	CHECK(!heads.Find(7) && heads.Find(100)->state == 100 && heads.Find(131)->state == 131);
}

// The headset's controllers as an ordinary pad, beside player 1's own.
void HeadsetAsAPad() {
	using namespace Libs::Controller;
	namespace Vr = Libs::Vr;
	Vr::VrControllerInput left, right;
	CHECK(!HeadsetAsPad(left, right).connected);
	left.connected = right.connected = true;
	left.buttons    = Vr::VR_BUTTON_UP | Vr::VR_BUTTON_BUMPER | Vr::VR_BUTTON_VIEW;
	right.buttons   = Vr::VR_BUTTON_A | Vr::VR_BUTTON_MENU;
	right.trigger   = 1.0f;
	left.trigger    = 0.05f; // a finger resting on it
	left.stick_x    = -1.0f;
	left.stick_y    = 1.0f;
	const auto pad  = HeadsetAsPad(left, right);
	CHECK(pad.buttons == (PAD_BUTTON_UP | PAD_BUTTON_L1 | PAD_BUTTON_TOUCH_PAD | PAD_BUTTON_CROSS | PAD_BUTTON_OPTIONS | PAD_BUTTON_R2));
	CHECK(pad.r2 == 255 && pad.l2 == 13 && pad.left_x == 0 && pad.left_y == 0 && pad.right_x == 128 && pad.right_y == 128);
	PadData data {}; // no pad of its own
	AddHeadsetPad(data, pad);
	CHECK(data.connected && data.connected_count == 1 && data.buttons == pad.buttons && data.right_stick_x == 128 && data.analog_buttons_r2 == 255);
	PadData own {};
	own.connected       = true;
	own.connected_count = 3;
	own.buttons         = PAD_BUTTON_CIRCLE;
	own.left_stick_x    = 200;
	own.left_stick_y    = 128;
	own.right_stick_x   = 10;
	own.right_stick_y   = 128;
	AddHeadsetPad(own, pad);
	CHECK(own.buttons == (pad.buttons | PAD_BUTTON_CIRCLE) && own.left_stick_x == 0 && own.right_stick_x == 10 && own.connected_count == 3);
	PadData untouched {};
	AddHeadsetPad(untouched, {});
	CHECK(!untouched.connected && untouched.left_stick_x == 0);
	// The touch pad's button comes with a finger, and the time is that of the reading when the machine's own pad has none.
	Libs::Controller::PadData    touched {};
	Libs::Controller::HeadsetPad view;
	view.connected = true;
	view.buttons   = Libs::Controller::PAD_BUTTON_TOUCH_PAD;
	view.time      = 5000;
	Libs::Controller::AddHeadsetPad(touched, view);
	CHECK(touched.touch_data.touch_num == 1 && touched.touch_data.touch[0].x < 960 && touched.timestamp == 5000);
}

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

// The tables that undo a title's foveation.
void Spread() {
	// Dense in the middle: the texture's middle half holds the picture's middle quarter.
	std::vector<float> columns(2400), rows(2040);
	const auto         fill = [](std::vector<float>& t) {
		for (size_t i = 0; i < t.size(); i++) {
			const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(t.size());
			t[i]          = u < 0.375f ? u * 0.25f / 0.375f : u < 0.625f ? 0.25f + (u - 0.375f) * 2.0f : 1.0f - (1.0f - u) * 0.25f / 0.375f;
		}
	};
	fill(columns);
	fill(rows);
	CHECK(ValidSpreadTable(columns));
	const auto describe = [](const std::vector<float>& t, uint32_t (&w)[8]) {
		const uint64_t at = reinterpret_cast<uint64_t>(t.data());
		const uint32_t n  = static_cast<uint32_t>(t.size()) - 1u;
		w[0] = static_cast<uint32_t>(at >> 8u);
		w[1] = static_cast<uint32_t>((at >> 40u) & 0xffu) | (0x016u << 20u) | ((n & 3u) << 30u);
		w[2] = n >> 2u;
		w[3] = 0x80000004u;
	};
	// (a descriptor holds an address in units of 256 bytes)
	std::vector<float> memory(2 * 2560 + 64);
	auto*              base = reinterpret_cast<float*>((reinterpret_cast<uint64_t>(memory.data()) + 255u) & ~255ull);
	std::copy(columns.begin(), columns.end(), base);
	std::copy(rows.begin(), rows.end(), base + 2560);
	SceHmd2ReprojectionSettingVr3d layer {};
	layer.head.layerType = 0x10;
	layer.foveated       = 1;
	const auto put       = [&](const float* t, size_t n, uint32_t (&w)[8]) {
		std::vector<float> dummy(n);
		describe(dummy, w);
		const uint64_t at = reinterpret_cast<uint64_t>(t);
		w[0]              = static_cast<uint32_t>(at >> 8u);
		w[1]              = (w[1] & ~0xffu) | static_cast<uint32_t>((at >> 40u) & 0xffu);
	};
	for (auto& eye: layer.spread) {
		put(base, columns.size(), eye.textures[0]);
		put(base + 2560, rows.size(), eye.textures[1]);
	}
	const char* why = nullptr;
	// The layer is given before the picture is drawn: the tables still hold an earlier picture's, or nothing.
	std::fill(base, base + columns.size(), 0.0f);
	const auto source = FindSpreadTables(layer, &why);
	CHECK(source && why == nullptr);
	CHECK(source && ReadSpreadTables(*source, &why) == nullptr && why != nullptr);
	why = nullptr;
	std::copy(columns.begin(), columns.end(), base); // drawn: what is there at the flip counts
	const auto t = source ? ReadSpreadTables(*source, &why) : nullptr;
	CHECK(t != nullptr && why == nullptr && t->columns[0] == columns && t->rows[1] == rows);
	base[100] = 0.9f; // a later picture's: what was read stays
	CHECK(t != nullptr && t->columns[0] == columns);
	CHECK(source && ReadSpreadTables(*source, &why) == nullptr && why != nullptr); // now it runs backwards
	base[100]      = columns[100];
	why            = nullptr;
	layer.foveated = 0;
	CHECK(!FindSpreadTables(layer, &why) && why == nullptr);
	layer.foveated                 = 1;
	layer.spread[1].textures[0][1] = 0; // another format
	CHECK(!FindSpreadTables(layer, &why) && why != nullptr);
	// Another size: the same places, within a pixel's worth.
	std::vector<float> out(1728);
	ResampleSpreadTable(columns, out);
	bool near = true;
	for (size_t i = 0; i < out.size(); i++) {
		const float u    = (static_cast<float>(i) + 0.5f) / 1728.0f;
		const float want = u < 0.375f ? u * 0.25f / 0.375f : u < 0.625f ? 0.25f + (u - 0.375f) * 2.0f : 1.0f - (1.0f - u) * 0.25f / 0.375f;
		near             = near && std::abs(out[i] - want) < 0.0006f;
	}
	CHECK(near && ValidSpreadTable(out));
	std::vector<float> same(2400);
	ResampleSpreadTable(columns, same);
	bool exact = true;
	for (size_t i = 0; i < same.size(); i++) {
		exact = exact && std::abs(same[i] - columns[i]) < 1e-5f;
	}
	CHECK(exact);
}

// Haptic sound as strength and frequency: tones keep theirs, a knock is felt at once and ends, silence is silence.
void HapticShape() {
	const auto play = [](Libs::Haptics::Shaper& s, float hz, float volume, float seconds, double& phase) {
		Libs::Haptics::Touch t;
		std::vector<float>   piece(256 * 2);
		for (int k = 0; k < static_cast<int>(seconds * 48000 / 256); k++) {
			for (size_t i = 0; i < 256; i++) {
				phase += 6.283185307 * static_cast<double>(hz) / 48000;
				piece[i * 2] = volume * static_cast<float>(std::sin(phase));
			}
			t = s.Add(piece.data(), 256, 2, 48000);
		}
		return t;
	};
	for (const float hz: {40.0f, 80.0f, 160.0f, 300.0f}) {
		Libs::Haptics::Shaper s;
		double                phase = 0;
		const auto            t     = play(s, hz, 0.5f, 0.3f, phase);
		CHECK(std::abs(t.hz / hz - 1.0f) < 0.15f);
		CHECK(t.strength > 0.2f && t.strength < 0.55f);
	}
	Libs::Haptics::Shaper s;
	double                phase = 0;
	CHECK(play(s, 100, 0.0f, 0.1f, phase).strength == 0.0f);
	phase            = 1.5; // near its top: a knock
	const auto knock = play(s, 60, 0.8f, 0.006f, phase);
	CHECK(knock.strength > 0.3f);
	CHECK(play(s, 60, 0.0f, 0.1f, phase).strength < 0.02f); // over within a tenth of a second
	(void)play(s, 60, 11.0f, 0.05f, phase); // far over full scale: no longer felt after it than any other
	CHECK(play(s, 60, 0.0f, 0.06f, phase).strength < 0.05f);
	std::vector<float> standing(4800 * 2, 0.7f);
	for (int k = 0; k < 10; k++) {
		(void)s.Add(standing.data(), 4800, 2, 48000);
	}
	CHECK(s.Add(standing.data(), 4800, 2, 48000).strength < 0.02f); // an offset is not felt
}

// What was drawn counts, not what the headset has by now: PPSA01317 keeps the field of view of its start.
void DrawnFieldOfView() {
	SceHmd2ReprojectionSettingVr3d layer {};
	const float                    drawn[2][4] = {{1.376f, 0.839f, 1.0f, 1.1f}, {0.839f, 1.376f, 1.0f, 1.1f}};
	std::memcpy(layer.fov, drawn, sizeof(drawn));
	Libs::Vr::VrOptics o;
	o.out = 1.68f, o.in = 1.22f, o.top = 1.72f, o.bottom = 1.18f, o.eye_offset_m = 0.035f;
	const auto headset = o;
	TakeDrawnFieldOfView(layer, o);
	CHECK(o.out == 1.376f && o.in == 0.839f && o.top == 1.0f && o.bottom == 1.1f && o.eye_offset_m == 0.035f);
	o              = headset;
	layer.fov[0][2] = 0.0f; // nothing there
	TakeDrawnFieldOfView(layer, o);
	CHECK(o.out == headset.out && o.top == headset.top);
}

// The sound for the headset: the output's streams in turn, period after period.
void Mix() {
	Libs::Audio::StreamMixer        mixer;
	std::vector<std::vector<float>> out;
	int                             last_rate = 0;
	const auto                      done      = [&](std::span<const float> s, int rate) { out.emplace_back(s.begin(), s.end()); last_rate = rate; };
	const int                       a = 0, b = 0, c = 0;
	uint64_t                        at = 1000000; // us
	const std::vector<float>        stereo {0.25f, -0.25f, 0.5f, -0.5f};
	std::vector<float>              eight(16, 0.0f);
	eight[0] = 0.25f, eight[2] = 0.2f, eight[3] = 1.0f, eight[5] = 0.1f; // front left, centre, LFE, back right of the first sample
	mixer.Add(&a, stereo.data(), 2, 2, 48000, at, done);
	mixer.Add(&b, eight.data(), 2, 8, 48000, at, done);
	CHECK(out.empty()); // the period is not over
	mixer.Add(&a, stereo.data(), 2, 2, 48000, at, done);
	CHECK(out.size() == 1 && out[0].size() == 4 && last_rate == 48000);
	const auto near = [](float x, float y) { return std::abs(x - y) < 1e-4f; };
	CHECK(near(out[0][0], 0.5f + 0.2f * 0.70711f) && near(out[0][1], -0.25f + 0.3f * 0.70711f) && near(out[0][2], 0.5f) && near(out[0][3], -0.5f));
	mixer.Add(&b, stereo.data(), 2, 2, 44100, at, done); // another rate: a new period
	CHECK(out.size() == 2 && near(out[1][0], 0.25f));
	const std::vector<float> loud {0.9f, 0.9f}, mono {0.9f};
	mixer.Clear();
	// A stream that opens beside another is asked first: its first period belongs with the other's next one, not with the last.
	const auto few = out.size();
	std::vector<float> ones(960, 0.25f), twos(960, 0.5f);
	mixer.Add(&a, ones.data(), 480, 2, 48000, at, done);
	at += 10000;
	mixer.Add(&c, twos.data(), 480, 2, 48000, at, done);
	mixer.Add(&a, ones.data(), 480, 2, 48000, at + 50, done);
	CHECK(out.size() == few + 1 && near(out.back()[0], 0.25f));
	at += 10000;
	mixer.Add(&c, twos.data(), 480, 2, 48000, at, done);
	CHECK(out.size() == few + 2 && near(out.back()[0], 0.75f));
	at += 5000000; // what a stream left behind when it closed is not played seconds later
	mixer.Add(&a, ones.data(), 480, 2, 48000, at, done);
	CHECK(out.size() == few + 2);
	mixer.Clear();
	const std::vector<float> lfe {0.0f, 0.0f, 1.0f, 0.2f, 0.4f}; // 4.1: the third is the LFE
	mixer.Add(&a, lfe.data(), 1, 5, 48000, at, done);
	mixer.Add(&a, lfe.data(), 1, 5, 48000, at, done);
	CHECK(near(out.back()[0], 0.2f * 0.70711f) && near(out.back()[1], 0.4f * 0.70711f));
	mixer.Clear();
	out.resize(2);
	mixer.Add(&a, loud.data(), 1, 2, 48000, at, done);
	mixer.Add(&b, mono.data(), 1, 1, 48000, at, done);
	mixer.Add(&a, loud.data(), 1, 2, 48000, at, done);
	CHECK(out.size() == 3 && out[2].size() == 2 && near(out[2][0], 1.0f) && near(out[2][1], 1.0f)); // held at full scale
}

} // namespace

int main() {
	Pictures();
	Flips();
	FlatRect();
	Heads();
	HeadsetAsAPad();
	Optics();
	Spread();
	Mix();
	DrawnFieldOfView();
	HapticShape();
	std::printf(g_failed == 0 ? "headset picture tests passed\n" : "headset picture tests: %d failed\n", g_failed);
	return g_failed == 0 ? 0 : 1;
}
