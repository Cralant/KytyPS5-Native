#include "graphics/shader/shader.h"

#include "common/alignment.h"
#include "common/assert.h"

#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <xxhash.h>

namespace Libs::Graphics {

struct ShaderMapEntry {
	uint32_t                   code_size_bytes = 0;
	uint64_t                   hash            = 0;
	Prospero::ShaderBinaryType type {};
};

static std::unique_ptr<std::unordered_map<uint64_t, ShaderMapEntry>> g_shader_map;
static std::mutex                                                    g_shader_map_mutex;

void ShaderInit() {
	EXIT_IF(g_shader_map != nullptr);

	g_shader_map = std::make_unique<std::unordered_map<uint64_t, ShaderMapEntry>>();
}

// The program's code and, at align16(code size), its literal buffer, as sized by the 0x30-byte
// footer that ends a binary; the whole binary when the footer is unknown.
static uint32_t ShaderProgramSize(const uint32_t* binary, uint32_t size) {
	constexpr uint32_t FooterSize = 0x30;
	if (size < FooterSize) return size;
	// Magic, then version, code size and literal buffer size at +0x10.
	const auto* footer = binary + (size - FooterSize) / 4;
	const auto  end    = Common::AlignUp(uint64_t {footer[5]}, 16) + footer[6];
	if (std::memcmp(footer, "barefoot", 8) != 0 || footer[4] != 1 || footer[5] == 0 ||
	    end % 4 != 0 || end > size - FooterSize) {
		return size;
	}
	return static_cast<uint32_t>(end);
}

void ShaderMapUserData(uint64_t addr, const ShaderMappedData& data) {
	EXIT_IF(g_shader_map == nullptr);

	if (addr == 0 || data.code_size_bytes == 0 || data.code_size_bytes % sizeof(uint32_t) != 0) {
		EXIT("ShaderMapUserData shader=0x%016" PRIx64 " has invalid shader_size=0x%08" PRIx32 "\n",
		     addr, data.code_size_bytes);
	}
	const auto* binary = reinterpret_cast<const uint32_t*>(addr);
	const auto  size   = ShaderProgramSize(binary, data.code_size_bytes);
	const auto  hash   = XXH3_64bits(binary, size);
	std::scoped_lock lock(g_shader_map_mutex);
	(*g_shader_map)[addr] = {size, hash, data.type};
}

bool ShaderFindMapped(uint64_t addr, uint32_t* code_size_bytes, uint64_t* hash, Prospero::ShaderBinaryType* type) {
	if (g_shader_map == nullptr) {
		return false;
	}
	std::scoped_lock lock(g_shader_map_mutex);
	const auto       iter = g_shader_map->find(addr);
	if (iter == g_shader_map->end()) {
		return false;
	}
	*code_size_bytes = iter->second.code_size_bytes;
	*hash            = iter->second.hash;
	*type            = iter->second.type;
	return true;
}

} // namespace Libs::Graphics
