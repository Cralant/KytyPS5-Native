// KYTY_NATIVE_GPU_SAFEFORMS_AUDIT (graphics/native_gpu/nativeSafeFormsAudit.h) on synthetic PM4: what superkeka's direct
// path would run in place, cut or refuse, and the summary line. CPU only.

#include "graphics/native_gpu/nativeSafeFormsAudit.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

namespace SF    = Libs::Graphics::NativeGpu::SafeForms;
namespace Audit = Libs::Graphics::NativeGpu::SafeFormsAudit;

namespace {

int g_checks = 0;

void Check(bool value, const char* message) {
	g_checks++;
	if (!value) {
		std::fprintf(stderr, "NativeGpuSafeFormsAuditTests: failed: %s\n", message);
		std::abort();
	}
}

uint32_t Pkt3(uint32_t op, uint32_t body) {
	return 0xC0000000u | ((body - 1u) << 16u) | (op << 8u);
}
uint32_t Lo(uint64_t a) {
	return static_cast<uint32_t>(a);
}
uint32_t Hi(uint64_t a) {
	return static_cast<uint32_t>(a >> 32u);
}

constexpr uint64_t kTop   = 0x100000000ull;
constexpr uint64_t kIb    = 0x200000000ull;
constexpr uint64_t kLabel = 0x400000000ull;

// Guest memory: buffers at fixed addresses, read only through Read (the audit's reader).
struct Memory {
	std::map<uint64_t, std::vector<uint32_t>> blocks;
	size_t Read(uint64_t va, void* dst, size_t bytes) const {
		for (const auto& [base, w]: blocks) {
			const uint64_t end = base + 4ull * w.size();
			if (va >= base && va < end) {
				const size_t n = std::min<size_t>(bytes, end - va);
				std::memcpy(dst, reinterpret_cast<const uint8_t*>(w.data()) + (va - base), n);
				return n;
			}
		}
		return 0;
	}
};

std::vector<uint32_t> Cat(std::initializer_list<std::vector<uint32_t>> parts) {
	std::vector<uint32_t> out;
	for (const auto& p: parts) {
		out.insert(out.end(), p.begin(), p.end());
	}
	return out;
}
std::vector<uint32_t> Draw() {
	return {Pkt3(0x2D, 2), 3, 2}; // DRAW_INDEX_AUTO
}
std::vector<uint32_t> Dispatch() {
	return {Pkt3(0x15, 4), 1, 1, 1, 1}; // DISPATCH_DIRECT
}
std::vector<uint32_t> Flip() {
	// RELEASE_MEM, INT_SEL 2, context id with bit 27 and category 0: a flip (SafeForms::IsFlip).
	return {Pkt3(0x49, 7), 0x14u | (5u << 8u), (2u << 29u) | (2u << 24u) | (1u << 16u), Lo(kLabel), Hi(kLabel), 1, 5, 0x08000005u};
}
std::vector<uint32_t> Ib(uint64_t addr, uint32_t size) {
	return {Pkt3(0x3F, 3), Lo(addr), Hi(addr), size | (1u << 23u) | (0xFu << 24u)};
}

struct Bench {
	Memory              mem;
	Audit::Audit        audit;
	Audit::Outcome Run(const std::vector<uint32_t>& top, bool acb = false) {
		const Audit::Outcome o = RunQuiet(top, acb);
		std::printf("  %s %zu dw: %s%s op 0x%02x, in place %llu, cut %llu, flips %u\n", acb ? "ACB" : "DCB", top.size(),
		            o.would_run ? "would run" : "refused: ", o.why.c_str(), o.op, static_cast<unsigned long long>(o.segment_dw),
		            static_cast<unsigned long long>(o.cut_dw), o.flips);
		return o;
	}
	Audit::Outcome RunQuiet(const std::vector<uint32_t>& top, bool acb) {
		mem.blocks[kTop]     = top;
		const auto before    = mem.blocks;
		const Audit::Outcome o = audit.Note(kTop, static_cast<uint32_t>(top.size()), acb, 0,
		                                    [this](uint64_t va, void* dst, size_t bytes) { return mem.Read(va, dst, bytes); });
		Check(mem.blocks == before, "the audit writes nothing");
		return o;
	}
};

void TestDirect() {
	Bench b;
	const auto top = Cat({Draw(), Flip(), Draw()});
	const auto o   = b.Run(top);
	Check(o.would_run && o.why.empty() && o.op == 0, "draws around a flip: would run");
	Check(o.flips == 1 && o.items[static_cast<size_t>(SF::Item::Interrupt)] == 1 && o.items[static_cast<size_t>(SF::Item::Segment)] == 2,
	      "two segments and the flip's cut");
	Check(o.segment_dw == 6 && o.cut_dw == 8 && o.dwords == top.size(), "dwords in place and cut");
}

void TestRefusals() {
	{
		Bench b;
		const auto o = b.Run(Cat({Draw(), {Pkt3(0x39, 2), 0, 0}, Draw()}));
		Check(!o.would_run && o.op == 0x39 && o.why.find("MEM_SEMAPHORE") != std::string::npos, "MEM_SEMAPHORE: refused, by its opcode");
	}
	{
		Bench b;
		const auto o = b.Run(Cat({Draw(), Ib(kIb + 0x1000, 3), Draw()}));
		Check(!o.would_run && o.op == 0x3F, "an IB target not in memory: refused at the INDIRECT_BUFFER");
	}
	{
		Bench b;
		b.mem.blocks[kIb] = Cat({Draw(), Draw()});
		const auto o      = b.Run(Cat({Draw(), Ib(kIb, 6), Draw()}));
		Check(o.would_run && o.items[static_cast<size_t>(SF::Item::Call)] == 1 && o.segment_dw == 12,
		      "a call into memory: its target runs in place, the call dropped");
	}
	{
		// A wait on a word nobody on the GPU writes: a gate, laid out from his stage 4 (in the release).
		Bench b;
		const std::vector<uint32_t> wait = {Pkt3(0x3C, 6), 3u | (1u << 4u), Lo(kLabel), Hi(kLabel), 1, 0xffffffffu, 0x19};
		const auto o                     = b.Run(Cat({Draw(), wait, Draw()}));
		Check(o.would_run && o.items[static_cast<size_t>(SF::Item::GateWait)] == 1, "a CPU wait: a gate");
	}
}

void TestAcb() {
	Bench b;
	const auto run = b.Run(Dispatch(), true);
	Check(run.acb && run.would_run && run.segment_dw == 5, "a dispatch on a compute queue: would run");
	const auto draw = b.Run(Draw(), true);
	Check(!draw.would_run && draw.why.find("the scan: ") == 0 && draw.op == 0x2D, "a draw in a compute buffer: refused by the scan");
}

void TestSummary() {
	Bench b;
	b.Run(Cat({Draw(), Flip(), Draw()}));
	b.Run(Cat({Draw(), Flip(), {Pkt3(0x39, 2), 0, 0}}));
	b.Run(Dispatch(), true);
	const std::string line = b.audit.Take(5.0);
	std::printf("%s\n", line.c_str());
	Check(line.find("2 flips") != std::string::npos, "flips counted");
	Check(line.find("DCB: 1.0 buffers/flip, 1 would refuse (50.0%, 7 walked dw/flip), the rest in place 42.9% (3 of 7 planned") != std::string::npos, "DCB refusals per flip");
	Check(line.find("op 0x39") != std::string::npos, "the refusing opcode named");
	Check(line.find("ACB: 0.5 buffers/flip, 0 would refuse") != std::string::npos, "ACB counted apart");
	Check(line.find("int 0.5") != std::string::npos, "interrupt cuts per flip");
	const std::string empty = b.audit.Take(5.0);
	Check(empty.find("DCB") == std::string::npos && empty.find("0 flips") != std::string::npos, "Take resets the counts");
}

void TestOff() {
	// KYTY_NATIVE_GPU_SAFEFORMS_AUDIT unset: the hook notes nothing.
	Check(std::getenv("KYTY_NATIVE_GPU_SAFEFORMS_AUDIT") == nullptr && !Audit::On(), "off by default");
	const auto top = Draw();
	Audit::Note(top, false, nullptr, [](uint64_t, void*, size_t) -> size_t {
		Check(false, "no read while off");
		return 0;
	});
	Check(Audit::Audit::Global().Take(1.0).find("DCB") == std::string::npos, "nothing noted while off");
}

} // namespace

int main() {
	TestDirect();
	TestRefusals();
	TestAcb();
	TestSummary();
	TestOff();
	std::printf("NativeGpuSafeFormsAuditTests: %d checks passed\n", g_checks);
	return 0;
}
