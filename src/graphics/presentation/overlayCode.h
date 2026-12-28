#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_OVERLAYCODE_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_OVERLAYCODE_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

// Packs a menu's picture for the way to the headset app (headsetLink.h, Overlay) and unpacks it there, without loss. Made for
// large even areas, soft edges and text: pixels that repeat the row above or the pixel before take no time and no room.
// Little endian, as the link. The app builds with this file as well: no graphics or emulator types.
//
// The first byte says how the pixels follow, row after row without gaps:
//   0  as they are
//   1  as steps, each for one pixel or for a run that may go on into the next rows. "Before" is the pixel one to the left, or the end
//      of the row above; above the first row and before the first pixel everything is 0. Numbers are little endian, differences wrap.
//        00iiiiii           the pixel in place i of the table: 64 places, each has the last single pixel whose Place() it is
//        01rrggbb           before, with r, g, b changed by -2..1
//        10gggggg rrrrbbbb  before, with g changed by -32..31, and r and b by that and -8..7
//        110aaaaa           before, with only a changed by -16..15 (shadows)
//        1110nnnn [more]    n + 1 pixels as above them; n = 15: and `more` on top, 7 bits a byte, lowest first, top bit: goes on
//        1111nnnn [more]    n + 1 pixels as the one before; n = 11 the last, with `more`
//        11111100 r g b     a as before
//        11111101 r g b a
//        11111110 d         before, with all four changed by d (white text on nothing)
namespace Libs::Vr::Link {

namespace OverlayCodeDetail {

inline constexpr uint8_t  RAW = 0, STEPS = 1;
inline constexpr uint32_t ABOVE_MORE = 15, BEFORE_MORE = 11;
inline constexpr uint8_t  STEP_RGB = 0xfc, STEP_RGBA = 0xfd, STEP_ALL = 0xfe;
inline constexpr size_t   MOST_BYTES_A_STEP = 6; // a run's, with five bytes of `more`
inline constexpr size_t   MOST_BYTES_A_PIXEL = 5;

inline uint32_t Load(const uint8_t* p) {
	uint32_t v = 0;
	std::memcpy(&v, p, sizeof(v));
	return v;
}

inline void Store(uint8_t* p, uint32_t v) { std::memcpy(p, &v, sizeof(v)); }

inline uint32_t Place(uint32_t pixel) { return (pixel * 0x9e3779b1u) >> 26u; }

// How many of the first `most` pixels are the same in both; they may overlap.
inline uint32_t Same(const uint8_t* a, const uint8_t* b, uint32_t most) {
	uint32_t n = 0;
	for (; n + 8 <= most; n += 8) {
		uint64_t x[4], y[4];
		std::memcpy(x, a + size_t {n} * 4, sizeof(x));
		std::memcpy(y, b + size_t {n} * 4, sizeof(y));
		if (((x[0] ^ y[0]) | (x[1] ^ y[1]) | (x[2] ^ y[2]) | (x[3] ^ y[3])) != 0) {
			break;
		}
	}
	while (n < most && Load(a + size_t {n} * 4) == Load(b + size_t {n} * 4)) {
		n++;
	}
	return n;
}

inline uint8_t* PutRun(uint8_t* o, uint8_t step, uint32_t more_at, uint64_t count) {
	const uint64_t n = count - 1;
	if (n < more_at) {
		*o++ = static_cast<uint8_t>(step | n);
		return o;
	}
	*o++          = static_cast<uint8_t>(step | more_at);
	uint64_t more = n - more_at;
	for (; more >= 0x80; more >>= 7u) {
		*o++ = static_cast<uint8_t>(more | 0x80u);
	}
	*o++ = static_cast<uint8_t>(more);
	return o;
}

} // namespace OverlayCodeDetail

// `out` is replaced; never more than 1 + 4 bytes a pixel. Its room is kept, so that one vector for all pictures allocates once.
// At most 2^31 pixels; no pixels, or a stride shorter than a row, leave it empty.
inline void EncodeOverlay(const uint8_t* rgba, size_t stride, uint32_t width, uint32_t height, std::vector<uint8_t>& out) {
	using namespace OverlayCodeDetail;
	const uint64_t pixels = uint64_t {width} * height;
	if (rgba == nullptr || pixels == 0 || pixels > (uint64_t {1} << 31u) || stride < size_t {width} * 4) {
		out.clear();
		return;
	}
	const size_t row_bytes = size_t {width} * 4;
	const size_t raw_bytes = 1 + row_bytes * height;
	const size_t row_most  = MOST_BYTES_A_STEP * 2 + MOST_BYTES_A_PIXEL * width;
	uint32_t     table[64] = {};
	uint32_t     before    = 0;
	uint64_t     above_run = 0; // seen, not yet written: it may go on in the next row
	size_t       used      = 1;
	for (uint32_t y = 0; y < height && used < raw_bytes; y++) {
		if (out.size() < used + row_most) {
			// Little by little: what resize() adds it clears first, and most pictures need little.
			out.resize(used + row_most + size_t {64} * 1024);
		}
		const uint8_t* row   = rgba + stride * y;
		const uint8_t* above = y != 0 ? row - stride : nullptr;
		uint8_t*       o     = out.data() + used;
		for (uint32_t x = 0; x < width;) {
			const uint8_t* at    = row + size_t {x} * 4;
			const uint32_t pixel = Load(at);
			const uint32_t left  = width - x;
			uint32_t       up    = 0;
			if (pixel == (above != nullptr ? Load(above + size_t {x} * 4) : 0u)) {
				// Of the first row nothing is above; there a run of 0 is one of the pixel before, which starts as 0.
				up = above != nullptr ? Same(at, above + size_t {x} * 4, left) : 1;
				if (up == left || above_run != 0) {
					above_run += up;
					x += up;
					before = Load(row + size_t {x - 1} * 4);
					continue;
				}
			}
			if (above_run != 0) {
				o         = PutRun(o, 0xe0, ABOVE_MORE, above_run);
				above_run = 0;
			}
			if (pixel == before) {
				const uint32_t run = 1 + Same(at + 4, at, left - 1);
				if (run >= up) {
					o = PutRun(o, 0xf0, BEFORE_MORE, run);
					x += run;
					continue;
				}
			}
			if (up != 0) {
				above_run = up;
				x += up;
				before = Load(row + size_t {x - 1} * 4);
				continue;
			}
			x++;
			const uint32_t place = Place(pixel);
			if (table[place] == pixel) {
				*o++   = static_cast<uint8_t>(place);
				before = pixel;
				continue;
			}
			table[place]  = pixel;
			const auto dr = static_cast<int8_t>((pixel & 0xffu) - (before & 0xffu));
			const auto dg = static_cast<int8_t>(((pixel >> 8u) & 0xffu) - ((before >> 8u) & 0xffu));
			const auto db = static_cast<int8_t>(((pixel >> 16u) & 0xffu) - ((before >> 16u) & 0xffu));
			const auto da = static_cast<int8_t>((pixel >> 24u) - (before >> 24u));
			before        = pixel;
			if (da == 0) {
				const auto rg = static_cast<int8_t>(dr - dg);
				const auto bg = static_cast<int8_t>(db - dg);
				if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) {
					*o++ = static_cast<uint8_t>(0x40 | ((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2));
				} else if (dg >= -32 && dg <= 31 && rg >= -8 && rg <= 7 && bg >= -8 && bg <= 7) {
					*o++ = static_cast<uint8_t>(0x80 | (dg + 32));
					*o++ = static_cast<uint8_t>(((rg + 8) << 4) | (bg + 8));
				} else {
					Store(o + 1, pixel);
					*o = STEP_RGB;
					o += 4;
				}
			} else if (dr == 0 && dg == 0 && db == 0 && da >= -16 && da <= 15) {
				*o++ = static_cast<uint8_t>(0xc0 | (da + 16));
			} else if (dr == da && dg == da && db == da) {
				*o++ = STEP_ALL;
				*o++ = static_cast<uint8_t>(da);
			} else {
				*o++ = STEP_RGBA;
				Store(o, pixel);
				o += 4;
			}
		}
		used = static_cast<size_t>(o - out.data());
	}
	if (above_run != 0 && used < raw_bytes) {
		out.resize(std::max(out.size(), used + MOST_BYTES_A_STEP));
		used = static_cast<size_t>(PutRun(out.data() + used, 0xe0, ABOVE_MORE, above_run) - out.data());
	}
	if (used >= raw_bytes) {
		out.resize(raw_bytes);
		out[0] = RAW;
		for (uint32_t y = 0; y < height; y++) {
			std::memcpy(out.data() + 1 + row_bytes * y, rgba + stride * y, row_bytes);
		}
		return;
	}
	out[0] = STEPS;
	out.resize(used);
}

// false: `in` is not a picture of this size. Then part of the rows may be written, but never anything outside them.
inline bool DecodeOverlay(std::span<const uint8_t> in, uint32_t width, uint32_t height, uint8_t* rgba, size_t stride) {
	using namespace OverlayCodeDetail;
	const uint64_t pixels = uint64_t {width} * height;
	if (rgba == nullptr || pixels == 0 || pixels > (uint64_t {1} << 31u) || stride < size_t {width} * 4 || in.empty()) {
		return false;
	}
	const size_t row_bytes = size_t {width} * 4;
	if (in[0] == RAW) {
		if (in.size() != 1 + row_bytes * height) {
			return false;
		}
		for (uint32_t y = 0; y < height; y++) {
			std::memcpy(rgba + stride * y, in.data() + 1 + row_bytes * y, row_bytes);
		}
		return true;
	}
	if (in[0] != STEPS) {
		return false;
	}
	const uint8_t*       p         = in.data() + 1;
	const uint8_t* const end       = in.data() + in.size();
	uint32_t             table[64] = {};
	uint32_t             before    = 0;
	uint32_t             x = 0, y = 0;
	uint8_t*             row       = rgba;
	uint64_t             left      = pixels;
	while (left != 0) {
		if (p == end) {
			return false;
		}
		const uint8_t step = *p++;
		if (step >= 0xe0 && step < STEP_RGB) {
			const bool     up      = step < 0xf0;
			const uint32_t more_at = up ? ABOVE_MORE : BEFORE_MORE;
			uint64_t       run     = (step & 0x0fu) + 1u;
			if (run == more_at + 1) {
				for (uint32_t shift = 0;; shift += 7) {
					if (p == end || shift > 28) {
						return false;
					}
					const uint8_t more = *p++;
					run += uint64_t {more & 0x7fu} << shift;
					if ((more & 0x80u) == 0) {
						break;
					}
				}
			}
			if (run > left) {
				return false;
			}
			left -= run;
			while (run != 0) {
				const auto n  = static_cast<uint32_t>(std::min<uint64_t>(run, width - x));
				uint8_t*   to = row + size_t {x} * 4;
				if (!up) {
					for (uint32_t i = 0; i < n; i++) {
						Store(to + size_t {i} * 4, before);
					}
				} else if (y == 0) {
					std::memset(to, 0, size_t {n} * 4);
				} else {
					std::memcpy(to, to - stride, size_t {n} * 4);
				}
				run -= n;
				x += n;
				if (run == 0 && up) {
					before = Load(row + size_t {x - 1} * 4);
				}
				if (x == width) {
					x = 0;
					y++;
					row += y < height ? stride : 0;
				}
			}
			continue;
		}
		if (step < 0x40) {
			before = table[step];
		} else {
			uint32_t r = before & 0xffu, g = (before >> 8u) & 0xffu, b = (before >> 16u) & 0xffu, a = before >> 24u;
			if (step < 0x80) {
				r += ((step >> 4u) & 3u) - 2u;
				g += ((step >> 2u) & 3u) - 2u;
				b += (step & 3u) - 2u;
			} else if (step < 0xc0) {
				if (p == end) {
					return false;
				}
				const uint32_t dg = (step & 0x3fu) - 32u;
				r += dg + (*p >> 4u) - 8u;
				g += dg;
				b += dg + (*p & 0x0fu) - 8u;
				p++;
			} else if (step < 0xe0) {
				a += (step & 0x1fu) - 16u;
			} else if (step == STEP_ALL) {
				if (p == end) {
					return false;
				}
				r += *p;
				g += *p;
				b += *p;
				a += *p;
				p++;
			} else if (step == STEP_RGB || step == STEP_RGBA) {
				const ptrdiff_t n = step == STEP_RGB ? 3 : 4;
				if (end - p < n) {
					return false;
				}
				r = p[0];
				g = p[1];
				b = p[2];
				a = n == 4 ? p[3] : a;
				p += n;
			} else {
				return false;
			}
			before               = (r & 0xffu) | ((g & 0xffu) << 8u) | ((b & 0xffu) << 16u) | ((a & 0xffu) << 24u);
			table[Place(before)] = before;
		}
		Store(row + size_t {x} * 4, before);
		left--;
		if (++x == width) {
			x = 0;
			y++;
			row += y < height ? stride : 0;
		}
	}
	return p == end;
}

} // namespace Libs::Vr::Link

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_OVERLAYCODE_H_
