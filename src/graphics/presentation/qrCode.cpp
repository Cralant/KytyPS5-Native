#include "graphics/presentation/qrCode.h"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace Libs::Graphics {

namespace {

constexpr int kVersions = 20;
// Level L, by version: error correction bytes of a block, and the number of blocks (ISO/IEC 18004, table 9).
constexpr std::array<int, kVersions + 1> kEccBytes {0, 7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28};
constexpr std::array<int, kVersions + 1> kBlocks {0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8};

// Bits left for data and error correction once the fixed patterns are drawn.
int RawBits(int version) {
	int bits = (16 * version + 128) * version + 64;
	if (version >= 2) {
		const int align = version / 7 + 2;
		bits -= (25 * align - 10) * align - 55;
		if (version >= 7) bits -= 36;
	}
	return bits;
}
int DataBytes(int version) {
	const auto v = static_cast<size_t>(version);
	return RawBits(version) / 8 - kEccBytes[v] * kBlocks[v];
}

uint8_t Multiply(uint8_t a, uint8_t b) { // in GF(2^8) over 0x11D
	int z = 0;
	for (int i = 7; i >= 0; i--) {
		z = (z << 1) ^ ((z >> 7) * 0x11D);
		z ^= ((b >> i) & 1) * a;
	}
	return static_cast<uint8_t>(z);
}
std::vector<uint8_t> Divisor(int degree) {
	std::vector<uint8_t> d(static_cast<size_t>(degree), 0);
	d.back()     = 1;
	uint8_t root = 1;
	for (int i = 0; i < degree; i++) {
		for (size_t j = 0; j < d.size(); j++) {
			d[j] = Multiply(d[j], root);
			if (j + 1 < d.size()) d[j] ^= d[j + 1];
		}
		root = Multiply(root, 2);
	}
	return d;
}
std::vector<uint8_t> Remainder(const std::vector<uint8_t>& data, const std::vector<uint8_t>& divisor) {
	std::vector<uint8_t> r(divisor.size(), 0);
	for (const uint8_t b: data) {
		const uint8_t factor = b ^ r.front();
		r.erase(r.begin());
		r.push_back(0);
		for (size_t i = 0; i < r.size(); i++) r[i] ^= Multiply(divisor[i], factor);
	}
	return r;
}

class Drawing {
public:
	explicit Drawing(int version): m_version(version), m_size(version * 4 + 17) {
		m_dark.assign(static_cast<size_t>(m_size * m_size), 0);
		m_fixed = m_dark;
		for (int i = 0; i < m_size; i++) {
			Fix(6, i, i % 2 == 0);
			Fix(i, 6, i % 2 == 0);
		}
		Finder(3, 3);
		Finder(m_size - 4, 3);
		Finder(3, m_size - 4);
		const auto at = AlignmentPositions();
		for (size_t i = 0; i < at.size(); i++) {
			for (size_t j = 0; j < at.size(); j++) {
				const bool finder = (i == 0 && j == 0) || (i == 0 && j + 1 == at.size()) || (i + 1 == at.size() && j == 0);
				if (!finder) Alignment(at[i], at[j]);
			}
		}
		Format(0);
		if (version >= 7) VersionBits();
	}
	void Place(const std::vector<uint8_t>& bytes) {
		size_t bit = 0;
		for (int right = m_size - 1; right >= 1; right -= 2) {
			if (right == 6) right = 5;
			for (int k = 0; k < m_size; k++) {
				for (int j = 0; j < 2; j++) {
					const int  x  = right - j;
					const bool up = ((right + 1) & 2) == 0;
					const int  y  = up ? m_size - 1 - k : k;
					if (m_fixed[Index(x, y)] == 0 && bit < bytes.size() * 8) {
						m_dark[Index(x, y)] = (bytes[bit / 8] >> (7 - bit % 8)) & 1;
						bit++;
					}
				}
			}
		}
	}
	void Mask(int mask) { // (a second time takes it off again)
		for (int y = 0; y < m_size; y++) {
			for (int x = 0; x < m_size; x++) {
				bool flip = false;
				switch (mask) {
					case 0: flip = (x + y) % 2 == 0; break;
					case 1: flip = y % 2 == 0; break;
					case 2: flip = x % 3 == 0; break;
					case 3: flip = (x + y) % 3 == 0; break;
					case 4: flip = (x / 3 + y / 2) % 2 == 0; break;
					case 5: flip = x * y % 2 + x * y % 3 == 0; break;
					case 6: flip = (x * y % 2 + x * y % 3) % 2 == 0; break;
					default: flip = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
				}
				if (flip && m_fixed[Index(x, y)] == 0) m_dark[Index(x, y)] ^= 1;
			}
		}
	}
	void Format(int mask) {
		const int data = 1 << 3 | mask; // level L is 01
		int       rem  = data;
		for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
		const int  bits = (data << 10 | rem) ^ 0x5412;
		const auto bit  = [bits](int i) { return ((bits >> i) & 1) != 0; };
		for (int i = 0; i <= 5; i++) Fix(8, i, bit(i));
		Fix(8, 7, bit(6));
		Fix(8, 8, bit(7));
		Fix(7, 8, bit(8));
		for (int i = 9; i < 15; i++) Fix(14 - i, 8, bit(i));
		for (int i = 0; i < 8; i++) Fix(m_size - 1 - i, 8, bit(i));
		for (int i = 8; i < 15; i++) Fix(8, m_size - 15 + i, bit(i));
		Fix(8, m_size - 8, true);
	}
	[[nodiscard]] int Penalty() const {
		int        total = 0, dark = 0;
		const auto lines = [&](auto at) {
			for (int a = 0; a < m_size; a++) {
				int run = 0;
				for (int b = 0; b < m_size; b++) {
					run = b > 0 && at(a, b) == at(a, b - 1) ? run + 1 : 1;
					if (run == 5) total += 3;
					if (run > 5) total++;
				}
				static constexpr int kFinder[] = {1, 0, 1, 1, 1, 0, 1};
				for (int b = 0; b + 7 <= m_size; b++) {
					bool like = true;
					for (int i = 0; i < 7 && like; i++) like = at(a, b + i) == (kFinder[i] != 0);
					const auto light = [&](int from) {
						for (int i = from; i < from + 4; i++) {
							if (i >= 0 && i < m_size && at(a, i)) return false;
						}
						return true;
					};
					if (like && (light(b - 4) || light(b + 7))) total += 40;
				}
			}
		};
		lines([this](int y, int x) { return m_dark[Index(x, y)] != 0; });
		lines([this](int x, int y) { return m_dark[Index(x, y)] != 0; });
		for (int y = 0; y < m_size; y++) {
			for (int x = 0; x < m_size; x++) {
				const auto c = m_dark[Index(x, y)];
				dark += c;
				if (x + 1 < m_size && y + 1 < m_size && c == m_dark[Index(x + 1, y)] && c == m_dark[Index(x, y + 1)] && c == m_dark[Index(x + 1, y + 1)]) total += 3;
			}
		}
		return total + std::abs(dark * 20 - m_size * m_size * 10) / (m_size * m_size) * 10;
	}
	[[nodiscard]] QrCode Take() const { return {m_size, m_dark}; }

private:
	[[nodiscard]] size_t Index(int x, int y) const { return static_cast<size_t>(y * m_size + x); }
	void                 Fix(int x, int y, bool dark) {
        m_dark[Index(x, y)]  = dark ? 1 : 0;
        m_fixed[Index(x, y)] = 1;
	}
	void Finder(int cx, int cy) {
		for (int dy = -4; dy <= 4; dy++) {
			for (int dx = -4; dx <= 4; dx++) {
				const int d = std::max(std::abs(dx), std::abs(dy)), x = cx + dx, y = cy + dy;
				if (x >= 0 && x < m_size && y >= 0 && y < m_size) Fix(x, y, d != 2 && d != 4);
			}
		}
	}
	void Alignment(int cx, int cy) {
		for (int dy = -2; dy <= 2; dy++) {
			for (int dx = -2; dx <= 2; dx++) Fix(cx + dx, cy + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
		}
	}
	void VersionBits() {
		int rem = m_version;
		for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
		const int bits = m_version << 12 | rem;
		for (int i = 0; i < 18; i++) {
			const bool on = ((bits >> i) & 1) != 0;
			Fix(m_size - 11 + i % 3, i / 3, on);
			Fix(i / 3, m_size - 11 + i % 3, on);
		}
	}
	[[nodiscard]] std::vector<int> AlignmentPositions() const {
		if (m_version == 1) return {};
		const int        n    = m_version / 7 + 2;
		const int        step = (m_version * 8 + n * 3 + 5) / (n * 4 - 4) * 2;
		std::vector<int> at(static_cast<size_t>(n), 6);
		for (int i = n - 1, pos = m_size - 7; i >= 1; i--, pos -= step) at[static_cast<size_t>(i)] = pos;
		return at;
	}

	int                  m_version, m_size;
	std::vector<uint8_t> m_dark, m_fixed;
};

} // namespace

QrCode MakeQrCode(std::string_view text, int mask) {
	int version = 1;
	while (version <= kVersions && static_cast<int>(text.size()) + (version < 10 ? 2 : 3) > DataBytes(version)) version++;
	if (version > kVersions) return {};
	// Mode (4 bits), length (8 or 16 bits), the bytes, an end of 4 zero bits, then the filling.
	std::vector<uint8_t> data(static_cast<size_t>(DataBytes(version)), 0);
	size_t               bit = 0;
	const auto           put = [&](unsigned value, int bits) {
        for (int i = bits - 1; i >= 0; i--, bit++) data[bit / 8] = static_cast<uint8_t>(data[bit / 8] | ((value >> i) & 1u) << (7 - bit % 8));
	};
	put(4, 4);
	put(static_cast<unsigned>(text.size()), version < 10 ? 8 : 16);
	for (const char c: text) put(static_cast<uint8_t>(c), 8);
	uint8_t fill = 0xEC;
	for (size_t i = bit / 8 + 1; i < data.size(); i++, fill ^= 0xEC ^ 0x11) data[i] = fill;
	// Blocks, each with its error correction, interleaved; the last ones are a byte longer.
	const int  blocks = kBlocks[static_cast<size_t>(version)], ecc = kEccBytes[static_cast<size_t>(version)];
	const int  raw = RawBits(version) / 8, short_blocks = blocks - raw % blocks, short_data = raw / blocks - ecc;
	const auto divisor = Divisor(ecc);
	std::vector<std::vector<uint8_t>> parts, checks;
	size_t                            from = 0;
	for (int i = 0; i < blocks; i++) {
		const auto n = static_cast<size_t>(short_data + (i < short_blocks ? 0 : 1));
		parts.emplace_back(data.begin() + static_cast<std::ptrdiff_t>(from), data.begin() + static_cast<std::ptrdiff_t>(from + n));
		checks.push_back(Remainder(parts.back(), divisor));
		from += n;
	}
	std::vector<uint8_t> all;
	for (size_t i = 0; i <= static_cast<size_t>(short_data); i++) {
		for (const auto& p: parts) {
			if (i < p.size()) all.push_back(p[i]);
		}
	}
	for (size_t i = 0; i < static_cast<size_t>(ecc); i++) {
		for (const auto& c: checks) all.push_back(c[i]);
	}
	Drawing d(version);
	d.Place(all);
	if (mask < 0 || mask > 7) {
		int least = 0;
		for (int m = 0; m < 8; m++) {
			d.Mask(m);
			d.Format(m);
			const int p = d.Penalty();
			if (m == 0 || p < least) least = p, mask = m;
			d.Mask(m);
		}
	}
	d.Mask(mask);
	d.Format(mask);
	return d.Take();
}

} // namespace Libs::Graphics
