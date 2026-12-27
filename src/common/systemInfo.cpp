#include "common/systemInfo.h"

#include <array>
#include <cpuid.h>
#include <cstring>

namespace Common {

// The name the processor gives itself (CPUID 0x80000002 to 0x80000004), without the spaces around it.
static std::string ReadProcessorName() {
	std::array<unsigned, 12> words {};
	for (unsigned i = 0; i < 3; i++) {
		unsigned* const w = &words[i * 4];
		if (__get_cpuid(0x80000002u + i, &w[0], &w[1], &w[2], &w[3]) == 0) {
			return "unknown";
		}
	}
	std::array<char, sizeof(words) + 1> text {};
	std::memcpy(text.data(), words.data(), sizeof(words));
	const std::string name  = text.data();
	const auto        first = name.find_first_not_of(' ');
	return first == std::string::npos ? "unknown" : name.substr(first, name.find_last_not_of(' ') - first + 1);
}

SystemInfo GetSystemInfo() {
	static const std::string name = ReadProcessorName();
	return {name};
}

} // namespace Common
