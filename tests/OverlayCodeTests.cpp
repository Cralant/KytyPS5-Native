// The way of the emulator's menu to the headset app and back (graphics/presentation/overlayCode.h): pictures come out as they went in,
// a damaged one is refused or gives a wrong picture, but nothing outside it is ever read or written.
//   overlay_code_tests [<width> <height> <file.rgba>...]    with files: their sizes and times as well
#include "graphics/presentation/overlayCode.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace Libs::Vr::Link;

namespace {

int g_failed = 0;

void Check(bool ok, const char* what, int line) {
	if (!ok) {
		std::printf("FAILED line %d: %s\n", line, what);
		g_failed++;
	}
}
#define CHECK(x) Check((x), #x, __LINE__)

constexpr uint8_t OUTSIDE = 0xa5;

struct Page {
	uint32_t             width = 0, height = 0;
	std::vector<uint8_t> rgba;

	Page(uint32_t w, uint32_t h): width(w), height(h), rgba(size_t {w} * h * 4) {}
	[[nodiscard]] size_t Stride() const { return size_t {width} * 4; }

	// A colour over what is there, both multiplied by alpha, as ImGui's backend leaves it.
	void Blend(int x, int y, float r, float g, float b, float a) {
		if (x < 0 || y < 0 || x >= static_cast<int>(width) || y >= static_cast<int>(height) || a <= 0.0f) {
			return;
		}
		uint8_t*    p    = rgba.data() + (size_t {width} * static_cast<uint32_t>(y) + static_cast<uint32_t>(x)) * 4;
		const float c[4] = {r * a, g * a, b * a, a};
		for (int i = 0; i < 4; i++) {
			p[i] = static_cast<uint8_t>(std::clamp(c[i] * 255.0f + static_cast<float>(p[i]) * (1.0f - a) + 0.5f, 0.0f, 255.0f));
		}
	}

	// A panel with round corners; `soft` pixels wide edges make it a shadow.
	void Panel(float x0, float y0, float x1, float y1, float round, float soft, float r, float g, float b, float a) {
		for (int y = static_cast<int>(y0 - soft); y <= static_cast<int>(y1 + soft); y++) {
			for (int x = static_cast<int>(x0 - soft); x <= static_cast<int>(x1 + soft); x++) {
				const float dx   = std::max({x0 + round - static_cast<float>(x), static_cast<float>(x) - (x1 - round), 0.0f});
				const float dy   = std::max({y0 + round - static_cast<float>(y), static_cast<float>(y) - (y1 - round), 0.0f});
				const float from = std::sqrt(dx * dx + dy * dy) - round;
				const float in   = std::clamp(0.5f - from / std::max(soft, 1.0f), 0.0f, 1.0f);
				Blend(x, y, r, g, b, a * (soft > 1.0f ? in * in : in));
			}
		}
	}

	void Stroke(float ax, float ay, float bx, float by, float thick, float r, float g, float b) {
		const float vx = bx - ax, vy = by - ay, len = std::max(vx * vx + vy * vy, 0.001f);
		for (int y = static_cast<int>(std::min(ay, by) - thick - 1.0f); y <= static_cast<int>(std::max(ay, by) + thick + 1.0f); y++) {
			for (int x = static_cast<int>(std::min(ax, bx) - thick - 1.0f); x <= static_cast<int>(std::max(ax, bx) + thick + 1.0f); x++) {
				const float px = static_cast<float>(x) - ax, py = static_cast<float>(y) - ay;
				const float t = std::clamp((px * vx + py * vy) / len, 0.0f, 1.0f);
				const float d = std::hypot(px - t * vx, py - t * vy);
				Blend(x, y, r, g, b, std::clamp(thick * 0.5f + 0.5f - d, 0.0f, 1.0f));
			}
		}
	}

	// Letters of no language: three strokes each, with the soft edges and the density of real ones.
	void Text(std::mt19937& random, float x, float y, float size, int letters, float r, float g, float b) {
		for (int i = 0; i < letters; i++, x += size * 0.55f) {
			if (random() % 6 == 0) {
				continue;
			}
			for (int k = 0; k < 3; k++) {
				const auto at = [&] { return static_cast<float>(random() % 5) * 0.25f; };
				const float ax = at(), ay = at(), bx = at(), by = at();
				Stroke(x + ax * size * 0.45f, y + ay * size * 0.7f, x + bx * size * 0.45f, y + by * size * 0.7f, size * 0.09f, r, g, b);
			}
		}
	}
};

// A page of the menu as it looks: the title dimmed around a panel with a shadow, a list on the left, rows with values, a hint line.
Page MenuPage(uint32_t w, uint32_t h, uint32_t seed, bool art) {
	std::mt19937 random(seed);
	Page         p(w, h);
	const float  s = static_cast<float>(h) / 1080.0f;
	p.Panel(0, 0, static_cast<float>(w), static_cast<float>(h), 0, 0, 0, 0, 0, 0.45f);
	p.Panel(150 * s, 90 * s, 1770 * s, 990 * s, 18 * s, 60 * s, 0, 0, 0, 0.6f);
	p.Panel(150 * s, 80 * s, 1770 * s, 980 * s, 18 * s, 1, 0.07f, 0.085f, 0.12f, 0.94f);
	p.Panel(150 * s, 80 * s, 520 * s, 980 * s, 18 * s, 1, 0.1f, 0.12f, 0.17f, 0.9f);
	p.Text(random, 190 * s, 120 * s, 40 * s, 12, 1, 1, 1);
	for (int i = 0; i < 11; i++) {
		const float y = (210 + 66 * static_cast<float>(i)) * s;
		if (i == 3) {
			p.Panel(170 * s, y - 14 * s, 500 * s, y + 38 * s, 10 * s, 1, 0.2f, 0.45f, 0.95f, 1);
		}
		p.Text(random, 200 * s, y, 26 * s, 14, 0.85f, 0.88f, 0.93f);
	}
	for (int i = 0; i < 10; i++) {
		const float y = (190 + 74 * static_cast<float>(i)) * s;
		p.Panel(560 * s, y - 16 * s, 1730 * s, y + 46 * s, 10 * s, 1, 1, 1, 1, i == 2 ? 0.14f : 0.05f);
		p.Text(random, 590 * s, y, 26 * s, 34, 0.92f, 0.94f, 0.97f);
		p.Text(random, 1480 * s, y, 24 * s, 14, 0.45f, 0.75f, 1.0f);
	}
	p.Text(random, 590 * s, 935 * s, 20 * s, 84, 0.6f, 0.65f, 0.72f);
	if (art) { // a picture of a game: nothing repeats in it
		for (int y = 0; y < static_cast<int>(300 * s); y++) {
			for (int x = 0; x < static_cast<int>(530 * s); x++) {
				const float u = static_cast<float>(x) / s, v = static_cast<float>(y) / s;
				const float noise = static_cast<float>(random() % 9) / 255.0f;
				p.Blend(x + static_cast<int>(1190 * s), y + static_cast<int>(180 * s), 0.5f + 0.4f * std::sin(u * 0.021f + v * 0.013f) + noise,
				        0.5f + 0.3f * std::sin(v * 0.03f) + noise, 0.4f + 0.3f * std::cos(u * 0.017f - v * 0.02f) + noise, 1);
			}
		}
	}
	return p;
}

// A message at the screen's edge, white text on nothing beside it.
Page MessagePage(uint32_t w, uint32_t h, uint32_t seed) {
	std::mt19937 random(seed);
	Page         p(w, h);
	const float  s = static_cast<float>(h) / 1080.0f;
	p.Panel(1300 * s, 50 * s, 1860 * s, 170 * s, 16 * s, 40 * s, 0, 0, 0, 0.7f);
	p.Panel(1300 * s, 40 * s, 1860 * s, 160 * s, 16 * s, 1, 0.1f, 0.12f, 0.17f, 0.95f);
	p.Text(random, 1330 * s, 70 * s, 30 * s, 24, 1, 1, 1);
	p.Text(random, 60 * s, 40 * s, 24 * s, 40, 1, 1, 1);
	return p;
}

// Both ends with exactly the room they may use, so that a sanitizer sees one byte too far; and room between rows that stays as it is.
bool Round(const uint8_t* rgba, size_t stride, uint32_t w, uint32_t h, std::vector<uint8_t>& coded, size_t extra) {
	EncodeOverlay(rgba, stride, w, h, coded);
	if (coded.empty() || coded.size() > 1 + size_t {w} * h * 4) {
		return false;
	}
	const auto in = std::make_unique<uint8_t[]>(coded.size());
	std::memcpy(in.get(), coded.data(), coded.size());
	const size_t to_stride = size_t {w} * 4 + extra;
	const size_t to_bytes  = to_stride * (h - 1) + size_t {w} * 4;
	const auto   to        = std::make_unique<uint8_t[]>(to_bytes);
	std::memset(to.get(), OUTSIDE, to_bytes);
	if (!DecodeOverlay({in.get(), coded.size()}, w, h, to.get(), to_stride)) {
		return false;
	}
	for (uint32_t y = 0; y < h; y++) {
		const uint8_t* row = to.get() + to_stride * y;
		if (std::memcmp(row, rgba + stride * y, size_t {w} * 4) != 0) {
			return false;
		}
		for (size_t i = 0; y + 1 < h && i < extra; i++) {
			if (row[size_t {w} * 4 + i] != OUTSIDE) {
				return false;
			}
		}
	}
	return true;
}

bool Round(const Page& p, std::vector<uint8_t>& coded, size_t extra = 0) {
	return Round(p.rgba.data(), p.Stride(), p.width, p.height, coded, extra);
}

void TestPictures() {
	std::vector<uint8_t> coded;
	std::mt19937         random(1);
	// Every kind of step and every length of run, by pictures whose pixels differ by little, by much, or repeat.
	for (int i = 0; i < 6000; i++) {
		const uint32_t w = 1 + random() % (i % 50 == 0 ? 700 : 40), h = 1 + random() % 24;
		Page           p(w, h);
		const uint32_t kind = random() % 8;
		uint8_t        now[4] {};
		for (size_t at = 0; at < p.rgba.size(); at += 4) {
			const uint32_t dice = random();
			if (kind == 0) {
				for (auto& c: now) c = static_cast<uint8_t>(random());
			} else if (kind == 1) {
				for (auto& c: now) c = static_cast<uint8_t>(c + random() % 5 - 2);
			} else if (kind == 2) {
				now[3] = static_cast<uint8_t>(now[3] + random() % 40 - 20);
			} else if (kind == 3) {
				const auto d = static_cast<uint8_t>(random() % 256);
				for (auto& c: now) c = static_cast<uint8_t>(c + d);
			} else if (kind == 4) {
				const auto d = static_cast<uint8_t>(random() % 70 - 35);
				for (int c = 0; c < 3; c++) now[c] = static_cast<uint8_t>(now[c] + d + random() % 20 - 10);
			} else if (kind == 5) {
				if (dice % 9 == 0) now[dice / 16 % 4] = static_cast<uint8_t>(dice >> 24u);
			} else if (kind == 6) {
				if (dice % 40 == 0) std::memset(now, static_cast<int>(dice >> 30u) * 85, 4);
				if (at >= p.Stride() && dice / 64 % 30 != 0) std::memcpy(now, p.rgba.data() + at - p.Stride(), 4);
			}
			std::memcpy(p.rgba.data() + at, now, 4);
		}
		if (!Round(p, coded, i % 3 == 0 ? 0 : random() % 90)) {
			std::printf("FAILED: picture %d, %ux%u of kind %u\n", i, w, h, kind);
			g_failed++;
			return;
		}
	}
	// Runs at the lengths where the way they are written changes, along one row and over many.
	for (const uint32_t n: {1u, 2u, 11u, 12u, 13u, 15u, 16u, 17u, 138u, 139u, 140u, 141u, 143u, 144u, 145u, 4096u, 16394u, 16395u, 16396u, 16400u}) {
		for (const uint32_t w: {1u, 3u, 64u, n + 2}) {
			Page p(w, (n + 2 + w - 1) / w);
			for (uint32_t i = 0; i < n; i++) std::memset(p.rgba.data() + size_t {i + 1} * 4, 200, 4);
			CHECK(Round(p, coded, 4));
		}
	}
	// A part of a larger picture, as the emulator sends what changed.
	const Page page = MenuPage(1920, 1080, 3, true);
	CHECK(Round(page.rgba.data() + page.Stride() * 200 + 333 * 4, page.Stride(), 801, 407, coded, 12));
	CHECK(Round(page, coded, 256));
	CHECK(Round(MessagePage(1920, 1080, 5), coded));
	Page nothing(4096, 4096);
	CHECK(Round(nothing, coded));
	CHECK(coded.size() < 16);
	// Nothing to gain: never more than the pixels and one byte.
	Page noise(640, 480);
	for (auto& c: noise.rgba) c = static_cast<uint8_t>(random());
	CHECK(Round(noise, coded));
	CHECK(coded.size() == 1 + noise.rgba.size());
}

void TestSizes() {
	std::vector<uint8_t> coded {1, 2, 3};
	uint8_t              pixels[64] {};
	EncodeOverlay(pixels, 16, 0, 4, coded);
	CHECK(coded.empty());
	EncodeOverlay(pixels, 15, 4, 4, coded);
	CHECK(coded.empty());
	EncodeOverlay(nullptr, 16, 4, 4, coded);
	CHECK(coded.empty());
	EncodeOverlay(pixels, 16, 4, 4, coded);
	CHECK(DecodeOverlay(coded, 4, 4, pixels, 16));
	CHECK(!DecodeOverlay(coded, 4, 3, pixels, 16));
	CHECK(!DecodeOverlay(coded, 3, 4, pixels, 16));
	CHECK(!DecodeOverlay(coded, 4, 5, pixels, 16));
	CHECK(!DecodeOverlay(coded, 4, 4, pixels, 15));
	CHECK(!DecodeOverlay(coded, 0, 4, pixels, 16));
	CHECK(!DecodeOverlay(coded, 4, 0, pixels, 16));
	CHECK(!DecodeOverlay(coded, 0xffffffffu, 0xffffffffu, pixels, size_t {0xffffffffu} * 4));
	CHECK(!DecodeOverlay({}, 4, 4, pixels, 16));
	CHECK(!DecodeOverlay(coded, 4, 4, nullptr, 16));
	// The table's empty places are 0; a run without an end, one too long, one with too many bytes; steps that mean nothing; bytes too many.
	const auto refused = [&](std::vector<uint8_t> in) { return !DecodeOverlay(in, 4, 4, pixels, 16); };
	CHECK(!refused({1, 0x05, 0xee}));
	CHECK(refused({1, 0xef}));
	CHECK(refused({1, 0xef, 0x80}));
	CHECK(refused({1, 0xef, 0x01}));
	CHECK(!refused({1, 0xef, 0x00}));
	CHECK(refused({1, 0xef, 0x80, 0x80, 0x80, 0x80, 0x80, 0x00}));
	CHECK(refused({1, 0xef, 0xff, 0xff, 0xff, 0xff, 0x7f}));
	CHECK(refused({1, 0xff}));
	CHECK(refused({1, 0xef, 0x00, 0x00}));
	CHECK(refused({2, 0xef, 0x00}));
	CHECK(refused({0, 1, 2, 3}));
	CHECK(refused({1, 0xfd, 1, 2, 3}));
}

void TestDamage() {
	std::mt19937         random(7);
	std::vector<uint8_t> coded;
	const Page           page = MenuPage(480, 270, 9, true);
	EncodeOverlay(page.rgba.data(), page.Stride(), page.width, page.height, coded);
	const size_t stride = page.Stride() + 20;
	const size_t bytes  = stride * (page.height - 1) + page.Stride();
	const auto   to     = std::make_unique<uint8_t[]>(bytes);
	std::memset(to.get(), OUTSIDE, bytes);
	int  refused = 0, tries = 0;
	const auto decode = [&](const std::vector<uint8_t>& in) {
		// In a block of its own size, so that reading past it is seen.
		const auto own = std::make_unique<uint8_t[]>(in.size() + (in.empty() ? 1 : 0));
		std::copy(in.begin(), in.end(), own.get());
		tries++;
		const bool ok = DecodeOverlay({own.get(), in.size()}, page.width, page.height, to.get(), stride);
		refused += ok ? 0 : 1;
		return ok;
	};
	for (int i = 0; i < 1500; i++) { // cut: always refused
		CHECK(!decode({coded.begin(), coded.begin() + static_cast<ptrdiff_t>(random() % coded.size())}));
	}
	for (int i = 0; i < 3000; i++) { // some bytes changed, dropped or put in
		std::vector<uint8_t> in = coded;
		for (uint32_t k = 1 + random() % 6; k != 0; k--) {
			const auto at = static_cast<ptrdiff_t>(random() % in.size());
			switch (random() % 3) {
				case 0: in[static_cast<size_t>(at)] = static_cast<uint8_t>(random()); break;
				case 1: in.erase(in.begin() + at); break;
				default: in.insert(in.begin() + at, static_cast<uint8_t>(random() % 2 != 0 ? 0xef : random())); break;
			}
		}
		decode(in);
	}
	for (int i = 0; i < 3000; i++) { // anything at all, with many runs
		std::vector<uint8_t> in(1 + random() % 3000);
		for (auto& c: in) c = static_cast<uint8_t>(random() % 3 == 0 ? 0xe0 | random() : random());
		in[0] = 1;
		decode(in);
	}
	for (uint32_t y = 0; y + 1 < page.height; y++) {
		const uint8_t* gap = to.get() + stride * y + page.Stride();
		if (!std::all_of(gap, gap + 20, [](uint8_t c) { return c == OUTSIDE; })) {
			std::printf("FAILED: written outside row %u\n", y);
			g_failed++;
			return;
		}
	}
	std::printf("damaged: %d of %d refused, none left its bounds\n", refused, tries);
}

void Measure(const char* name, const Page& p) {
	std::vector<uint8_t> coded, back(p.rgba.size());
	double               code = 1e9, decode = 1e9;
	bool                 ok   = true;
	for (int i = 0; i < 15; i++) {
		const auto a = std::chrono::steady_clock::now();
		EncodeOverlay(p.rgba.data(), p.Stride(), p.width, p.height, coded);
		const auto b = std::chrono::steady_clock::now();
		ok           = DecodeOverlay(coded, p.width, p.height, back.data(), p.Stride()) && ok;
		const auto c = std::chrono::steady_clock::now();
		code         = std::min(code, std::chrono::duration<double, std::milli>(b - a).count());
		decode       = std::min(decode, std::chrono::duration<double, std::milli>(c - b).count());
	}
	CHECK(ok && back == p.rgba);
	std::printf("%-28s %4ux%-4u %8zu bytes, coded in %.2f ms, decoded in %.2f ms\n", name, p.width, p.height, coded.size(), code, decode);
}

} // namespace

int main(int argc, char** argv) {
	TestSizes();
	TestPictures();
	TestDamage();
	const Page menu = MenuPage(1920, 1080, 11, false), art = MenuPage(1920, 1080, 12, true), message = MessagePage(1920, 1080, 13);
	Measure("a menu page", menu);
	Measure("one with a game's picture", art);
	Measure("a message", message);
	std::vector<uint8_t> coded;
	EncodeOverlay(menu.rgba.data(), menu.Stride(), menu.width, menu.height, coded);
	CHECK(coded.size() < 512u * 1024u);
	for (int i = 3; argc > 3 && i < argc; i++) {
		Page  p(static_cast<uint32_t>(std::atoi(argv[1])), static_cast<uint32_t>(std::atoi(argv[2])));
		FILE* f = std::fopen(argv[i], "rb");
		if (f == nullptr || std::fread(p.rgba.data(), 1, p.rgba.size(), f) != p.rgba.size()) {
			std::printf("FAILED: %s is not that large\n", argv[i]);
			g_failed++;
		} else {
			Measure(std::string(argv[i]).substr(std::string(argv[i]).find_last_of('/') + 1).c_str(), p);
		}
		if (f != nullptr) {
			std::fclose(f);
		}
	}
	if (g_failed == 0) {
		std::printf("overlay code tests: all passed\n");
	}
	return g_failed == 0 ? 0 : 1;
}
