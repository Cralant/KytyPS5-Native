#ifndef EMULATOR_SRC_LOADER_SELFSTOP_H_
#define EMULATOR_SRC_LOADER_SELFSTOP_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

// A title that wants to end itself (a failed check, a watchdog whose time ran out) does it by an instruction that cannot succeed. One way is
// `int 0x41`. Another is an immediate store to the absolute address 0, `mov dword ptr [0], <number>`: no compiler makes that of ordinary code,
// and the number tells which of the title's checks it was. As a page fault at address 0 it looks like an emulator bug, so the crash report
// has to know it.
namespace Loader::SelfStop {

// Bytes that are always enough for the store and an `int 0x41` behind it.
constexpr size_t CODE_BYTES = 16;

struct Store {
	uint64_t value;       // as the instruction holds it
	bool     then_int_41; // `int 0x41` follows directly
};

// The code at a fault's address, as far as it could be read: the store, or nothing when it is another instruction.
constexpr std::optional<Store> DecodeStore(std::span<const uint8_t> code) {
	size_t at    = 0;
	bool   short_operand = false;
	if (at < code.size() && code[at] == 0x66) {
		short_operand = true;
		at++;
	}
	if (at < code.size() && (code[at] & 0xf0u) == 0x40u) { // REX; with W the four bytes are sign-extended to eight
		short_operand = short_operand && (code[at] & 0x08u) == 0;
		at++;
	}
	// c6 /0 ib or c7 /0 iz, ModRM and SIB for a bare disp32, disp32 = 0
	if (code.size() < at + 7 || (code[at] != 0xc6 && code[at] != 0xc7) || code[at + 1] != 0x04 || code[at + 2] != 0x25 ||
	    (code[at + 3] | code[at + 4] | code[at + 5] | code[at + 6]) != 0) {
		return std::nullopt;
	}
	const size_t size = code[at] == 0xc6 ? 1 : short_operand ? 2 : 4;
	at += 7;
	if (code.size() < at + size) {
		return std::nullopt;
	}
	Store store {};
	for (size_t i = 0; i < size; i++) {
		store.value |= static_cast<uint64_t>(code[at + i]) << (8 * i);
	}
	at += size;
	store.then_int_41 = code.size() >= at + 2 && code[at] == 0xcd && code[at + 1] == 0x41;
	return store;
}

} // namespace Loader::SelfStop

#endif // EMULATOR_SRC_LOADER_SELFSTOP_H_
