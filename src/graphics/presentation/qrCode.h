#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_QRCODE_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_QRCODE_H_

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace Libs::Graphics {

// A QR code (ISO/IEC 18004) of plain text: byte mode, error correction level L, versions 1 to 20. For the screen that says
// why a game ended (progressScreen.cpp).
struct QrCode {
	int                  size = 0; // modules a side; 0: the text does not fit
	std::vector<uint8_t> dark;     // size x size, row by row
	[[nodiscard]] bool   At(int x, int y) const { return dark[static_cast<size_t>(y * size + x)] != 0; }
};

constexpr size_t kQrMaxBytes = 858; // version 20 at level L

// The smallest version that holds the text. `mask` 0 to 7 is for the tests; -1: the one the standard's penalties choose.
QrCode MakeQrCode(std::string_view text, int mask = -1);

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_QRCODE_H_
