#include "common/emulatorConfig.h"
#include "common/logging/log.h"
#include "common/subsystems.h"
#include "common/threads.h"
#include "graphics/guest_gpu/gpu_defs.h"
#include "graphics/guest_gpu/guestQueues.h"
#include "graphics/guest_gpu/pm4.h"
#include "graphics/shader/shader.h"
#include "kernel/memory.h"
#include "libs/agc.h"
#include "libs/errno.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <tuple>
#include <utility>
#include <vector>

// The words libs/agc.cpp's builders write. Each test says where its expected values come from: a console's own (obSCEne's report of a
// PS5 12.40, github.com/project-oops/obSCEne, report-20261014-004800.log; aKazm1's on a 13.00), the packet's fields in Mesa's
// cp_pm4_table_data_gfx11.json. A test marked NOT CONFIRMED only pins what our builder writes. The arguments are our own.

namespace {

using namespace Libs::Graphics;

int g_failures = 0;

void Check(bool value, const char* text) {
	if (!value) {
		std::fprintf(stderr, "AgcBuildersTests: failed: %s\n", text);
		g_failures++;
	}
}

// Gen5::CommandBuffer's layout (libSceAgc's: 0x38 bytes); the type itself is private to libs/agc.cpp.
struct Cb {
	uint32_t* bottom      = nullptr;
	uint32_t* top         = nullptr;
	uint32_t* cursor_up   = nullptr;
	uint32_t* cursor_down = nullptr;
	void*     callback    = nullptr;
	void*     user_data   = nullptr;
	uint32_t  reserved_dw = 0;
};
static_assert(sizeof(Cb) == 0x38);

struct Buffer {
	std::vector<uint32_t> mem;
	Cb                    cb;
	explicit Buffer(uint32_t dw = 256): mem(dw, 0xdeadbeefu) {
		cb.bottom      = mem.data();
		cb.top         = mem.data() + dw;
		cb.cursor_up   = mem.data();
		cb.cursor_down = mem.data() + dw;
	}
	Gen5::CommandBuffer*   operator()() { return reinterpret_cast<Gen5::CommandBuffer*>(&cb); }
	[[nodiscard]] uint32_t Used() const { return static_cast<uint32_t>(cb.cursor_up - mem.data()); }
};

void Words(const Buffer& b, std::initializer_list<uint32_t> expected, const char* what) {
	uint32_t i = 0;
	bool     ok = b.Used() == expected.size();
	for (const uint32_t w: expected) {
		if (ok && b.mem[i] != w) {
			std::fprintf(stderr, "AgcBuildersTests: %s: word %u is 0x%08x, expected 0x%08x\n", what, i, b.mem[i], w);
			ok = false;
		}
		i++;
	}
	Check(ok, what);
}

const volatile void* At(uint64_t address) {
	return reinterpret_cast<const volatile void*>(address);
}
const volatile uint32_t* DwordAt(uint64_t address) {
	return reinterpret_cast<const volatile uint32_t*>(address);
}

void InitSubsystems() {
	static Common::Subsystems subsystems;
	Common::InitializeThreads();
	subsystems.Initialize<Config::Lifecycle>();
	Config::ConfigOptions options;
	options.printf_direction = Config::LogDirection::Silent;
	Config::Load(options);
	subsystems.Initialize<Log::Lifecycle>();
	subsystems.Initialize<Libs::LibKernel::Memory::Lifecycle>();
}

void TestQueues() {
	for (uint32_t queue = 0; queue < 0x200u; queue++) {
		const auto want = queue == 0u ? GuestQueueKind::Graphics : queue >= 0x20u && queue <= 0x58u ? GuestQueueKind::Compute : GuestQueueKind::Unknown;
		Check(GuestQueueKindOf(queue) == want && IsGuestComputeQueue(queue) == (want == GuestQueueKind::Compute), "the queue numbers");
	}
	// The submit entries with an empty buffer, which runs nothing. The compute calls refuse a number that is no compute queue; the calls
	// with a queue context take every number (an unknown one goes to the main graphics queue).
	uint32_t            word = 0;
	Gen5Driver::Packet  packet {&word, 0u, 0u, {}};
	uint32_t* const     buffers[1] = {&word};
	const uint32_t      sizes[1]   = {0u};
	constexpr int       invalid    = Libs::LibKernel::KERNEL_ERROR_EINVAL;
	for (const auto& [queue, compute]: {std::pair {0u, invalid}, std::pair {0x1fu, invalid}, std::pair {0x20u, 0}, std::pair {0x57u, 0},
	                                    std::pair {0x58u, 0}, std::pair {0x59u, invalid}, std::pair {0x100u, invalid}}) {
		uint32_t queue_context[2] = {0u, queue};
		Check(Gen5Driver::AgcDriverSubmitAcb(queue, &packet) == compute && Gen5Driver::AgcDriverSubmitMultiAcbs(queue, buffers, sizes, 1) == compute,
		      "SubmitAcb and SubmitMultiAcbs take compute queues only");
		Check(Gen5Driver::AgcDriverSubmitCommandBuffer(queue_context, &packet) == 0 &&
		          Gen5Driver::AgcDriverSubmitMultiCommandBuffers(queue_context, buffers, sizes, 1) == 0,
		      "SubmitCommandBuffer and its multi form take every number");
	}
}

} // namespace

int main() {
	unsetenv("KYTY_AGC_WORDS");
	InitSubsystems();
	TestQueues();
	if (g_failures != 0) {
		std::fprintf(stderr, "AgcBuildersTests: %d failed\n", g_failures);
		return 1;
	}
	std::puts("AgcBuildersTests: all passed");
	return 0;
}
