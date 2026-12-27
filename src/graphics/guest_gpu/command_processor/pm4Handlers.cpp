#include "common/assert.h"
#include "common/logging/log.h"
#include "common/profiler.h"
#include "common/stringUtils.h"
#include "graphics/native_gpu/nativePm4.h"
#include "graphics/native_gpu/nativeShadow.h"
#include "graphics/guest_gpu/command_processor/commandProcessor.h"
#include "graphics/guest_gpu/command_processor/pm4Dispatch.h"
#include "graphics/host_gpu/renderer/renderContext.h"
#include "graphics/presentation/videoOut.h"
#include "libs/agc.h"
#include "libs/agcWords.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cinttypes>
#include <cstring>
#include <string>
#include <vector>

#define KYTY_CP_OP_PARSER_ARGS                                                                     \
	[[maybe_unused]] CommandProcessor &cp, [[maybe_unused]] uint32_t cmd_id,                       \
	    [[maybe_unused]] const uint32_t *buffer, [[maybe_unused]] uint32_t dw,                     \
	    [[maybe_unused]] uint32_t num_dw
#define KYTY_CP_OP_PARSER(f) uint32_t f(KYTY_CP_OP_PARSER_ARGS)

namespace Libs::Graphics {

// A packet with nothing to do here but its length: register state, draws, dispatches, copies and cache work are the
// native path's (native_gpu/), which has run them, or will not, by the time this processor walks the buffer.
KYTY_CP_OP_PARSER(CpOpSkip) {
	return KYTY_PM4_LEN(cmd_id) - 1u;
}

KYTY_CP_OP_PARSER(CpOpGetLodStats) {
	KYTY_PROFILER_FUNCTION();

	EXIT_NOT_IMPLEMENTED(cmd_id != 0xc0038e00);

	const auto buffer_size = buffer[0];
	auto*      dst         = reinterpret_cast<void*>((buffer[1] & 0xffffffc0u) |
	                                                 (static_cast<uint64_t>(buffer[2]) << 32u));

	// The BC-250 native path ran the packet on the GPU, which wrote the real statistics.
	if (NativeGpu::NativeLodStats() && NativeGpu::PrimaryRendering()) {
		return 4;
	}
	// Games stream texture mips by these statistics: a 64-byte header, then one 8-byte record per
	// counter bank (T# word6[7:0], 256 banks). The streamer (ASTRO BOT eboot 0x907021120) coarsens a
	// texture when the record is "no data" with a zero sample count, and keeps full detail when the
	// record is "no data" with a non-zero count, which is what a 0xff fill looks like.
	// KYTY_LOD_STATS_MODE:
	//   usage (default) — banks sampled since the previous report get count 1 / min mip 0; every
	//     other bank gets 0x0F00000000000000 (no data, count 0). The pipeline thread publishes the
	//     bank set while translating the DCBs and ACBs submitted before this packet; this handler
	//     writes the buffer (the completion thread when submissions are pipelined, otherwise the
	//     guest thread, after that translation).
	//   all / fill — the old whole-buffer fill. KYTY_LOD_STATS_FILL=<byte> overrides it (default 0xff).
	//   banks — fill only the sampled banks (the rest zero); even / lo / hi — the other diagnostics.
	// KYTY_LOD_STATS_LOG=N logs every Nth packet (N = 120 is about once per 120 frames);
	// KYTY_LOD_STATS_TRAP=N[@P] makes the buffer's pages fault on the next CPU access after each of N
	// fills (from packet P on), to log who reads it.
	static const int fill = [] {
		const char* v = std::getenv("KYTY_LOD_STATS_FILL");
		return v != nullptr ? static_cast<int>(std::strtol(v, nullptr, 0)) : 0xff;
	}();
	static const NativeGpu::LodStatsMode mode = NativeGpu::ParseLodStatsMode(std::getenv("KYTY_LOD_STATS_MODE"));
	static const unsigned long log_every = [] {
		const char* v = std::getenv("KYTY_LOD_STATS_LOG");
		return v != nullptr ? std::strtoul(v, nullptr, 0) : 0ul;
	}();
	static unsigned long trap_from = 0;
	static unsigned long traps     = [] {
		const char* v   = std::getenv("KYTY_LOD_STATS_TRAP");
		char*       end = nullptr;
		const auto  n   = v != nullptr ? std::strtoul(v, &end, 0) : 0ul;
		if (end != nullptr && *end == '@') {
			trap_from = std::strtoul(end + 1, nullptr, 0);
		}
		return n;
	}();
	static uint64_t packets = 0;
	static uint64_t no_scan = 0;
	constexpr uint32_t kHeader = 64;
	static uint64_t filled = 0; // packets with a buffer
	if (log_every != 0 && (packets < 16 || packets % log_every == 0)) {
		std::fprintf(stderr, "LOD stats %" PRIu64 " (%" PRIu64 " with a buffer): packet %08x %08x %08x %08x\n", packets, filled,
		             buffer[0], buffer[1], buffer[2], buffer[3]);
	}
	const bool log_fill = log_every != 0 && dst != nullptr && buffer_size != 0 && (filled < 16 || filled % log_every == 0);
	if (dst != nullptr && buffer_size != 0) {
		filled++;
		auto* bytes = static_cast<uint8_t*>(dst);
		if (log_fill) {
			const auto* d = static_cast<const uint32_t*>(dst);
			uint32_t    nonzero = 0;
			for (uint32_t i = kHeader / 4; i < buffer_size / 4; i++) {
				nonzero += d[i] != 0 ? 1u : 0u;
			}
			std::fprintf(stderr, "LOD stats %" PRIu64 ": buffer 0x%016" PRIx64 " size 0x%x control 0x%08x; before fill: header %08x %08x %08x %08x "
			       "%08x %08x %08x %08x, %u nonzero record dwords, records 0-1 %08x %08x %08x %08x\n",
			       packets, reinterpret_cast<uint64_t>(dst), buffer_size, buffer[3], d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7],
			       nonzero, buffer_size >= kHeader + 16 ? d[16] : 0u, buffer_size >= kHeader + 16 ? d[17] : 0u,
			       buffer_size >= kHeader + 16 ? d[18] : 0u, buffer_size >= kHeader + 16 ? d[19] : 0u);
		}
		std::bitset<256> banks;
		const bool       want_banks = mode == NativeGpu::LodStatsMode::Usage || mode == NativeGpu::LodStatsMode::Banks;
		bool             have_banks = want_banks && NativeGpu::TakeLodStatsBanks(reinterpret_cast<uint64_t>(dst), banks);
		uint32_t         used_records = 0;
		if (want_banks && !have_banks && no_scan++ < 8) {
			std::fprintf(stderr, "LOD stats %" PRIu64 ": no bank scan for buffer 0x%016" PRIx64 ", filling every record\n", packets,
			       reinterpret_cast<uint64_t>(dst));
		}
		if (mode == NativeGpu::LodStatsMode::Usage && have_banks) {
			used_records = NativeGpu::WriteLodUsageReport(dst, buffer_size, banks);
		} else if (mode == NativeGpu::LodStatsMode::All || mode == NativeGpu::LodStatsMode::Usage ||
		           (mode == NativeGpu::LodStatsMode::Banks && !have_banks)) {
			memset(dst, fill, buffer_size);
		} else {
			memset(dst, fill, std::min(buffer_size, kHeader));
			for (uint32_t bank = 0; kHeader + bank * 8u + 8u <= buffer_size; bank++) {
				uint8_t* rec = bytes + kHeader + bank * 8u;
				switch (mode) {
					case NativeGpu::LodStatsMode::Banks: memset(rec, banks.test(bank % 256u) ? fill : 0, 8); break;
					case NativeGpu::LodStatsMode::Even: memset(rec, bank % 2u == 0 ? fill : 0, 8); break;
					case NativeGpu::LodStatsMode::Lo: memset(rec, fill, 4); memset(rec + 4, 0, 4); break;
					case NativeGpu::LodStatsMode::Hi: memset(rec, 0, 4); memset(rec + 4, fill, 4); break;
					default: break;
				}
			}
		}
		// Header dword 0 non-zero: the streamer treats 0 as "report not present". Usage writes it
		// last, inside WriteLodUsageReport; the other modes set it here, after the fill.
		if (mode != NativeGpu::LodStatsMode::Usage || !have_banks) {
			if (buffer_size >= sizeof(uint32_t)) {
				auto* label = static_cast<uint32_t*>(dst);
				*label      = 1;
			}
		}
		if (mode == NativeGpu::LodStatsMode::Usage && have_banks && log_every != 0 && filled % log_every == 0) {
			char ranges[2048];
			NativeGpu::FormatLodBankRanges(banks, ranges, sizeof(ranges));
			const uint32_t nrecs = buffer_size > kHeader ? std::min(256u, (buffer_size - kHeader) / 8u) : 0u;
			std::fprintf(stderr,
			             "LOD usage %" PRIu64 ": buffer 0x%016" PRIx64 " %zu banks used in the window (%s); "
			             "%u records written as used (count 1, mip 0), %u as no-data\n",
			             filled, reinterpret_cast<uint64_t>(dst), banks.count(), ranges, used_records,
			             nrecs >= used_records ? nrecs - used_records : 0u);
		} else if (log_fill && have_banks) {
			std::fprintf(stderr, "LOD stats %" PRIu64 ": %zu banks filled\n", packets, banks.count());
		}
		if (traps != 0 && packets >= trap_from) {
			traps--;
			NativeGpu::LodStatsTrapArm(reinterpret_cast<uint64_t>(dst), buffer_size);
		}
	}
	packets++;

	return 4;
}

KYTY_CP_OP_PARSER(CpOpRewind) {
	KYTY_PROFILER_FUNCTION();

	EXIT_NOT_IMPLEMENTED(cmd_id != 0xc0005900);
	EXIT_NOT_IMPLEMENTED((buffer[0] & ~0x81000000u) != 0);

	cp.WaitForRewind((buffer[0] & 0x80000000u) != 0);

	return 1;
}

KYTY_CP_OP_PARSER(CpOpSetPredication) {
	KYTY_PROFILER_FUNCTION();

	auto payload_dw = KYTY_PM4_LEN(cmd_id) - 1u;

	EXIT_NOT_IMPLEMENTED(payload_dw < 2);

	uint32_t           flags                  = 0;
	uint64_t           address_value          = 0;
	constexpr uint32_t predication_flags_mask = 0x00071100u;
	if (payload_dw >= 3 && (buffer[0] & ~predication_flags_mask) == 0 && buffer[2] <= 0x0000ffffu) {
		flags         = buffer[0];
		address_value = (static_cast<uint64_t>(buffer[2]) << 32u) | (buffer[1] & 0xfffffff0u);
	} else {
		flags = buffer[1];
		address_value =
		    (buffer[0] & 0xfffffff0u) | (static_cast<uint64_t>(buffer[1] & 0xffu) << 32u);
	}

	auto  condition = (flags >> 8u) & 0x1u;
	auto  wait_op   = (flags >> 12u) & 0x1u;
	auto  op        = (flags >> 16u) & 0x7u;
	auto* address   = reinterpret_cast<const volatile void*>(address_value);

	cp.SetPredication(condition, op, wait_op, address);

	return payload_dw;
}

KYTY_CP_OP_PARSER(CpOpCondExec) {
	KYTY_PROFILER_FUNCTION();

	auto payload_dw = KYTY_PM4_LEN(cmd_id) - 1u;

	EXIT_NOT_IMPLEMENTED(payload_dw < 4);

	auto addr       = (static_cast<uint64_t>(buffer[1]) << 32u) | (buffer[0] & 0xfffffffcu);
	auto control    = buffer[0] & 0x3u;
	auto exec_count = buffer[3] & 0x3fffu;

	EXIT_NOT_IMPLEMENTED(control != 0);
	EXIT_NOT_IMPLEMENTED(buffer[2] != 0);
	EXIT_NOT_IMPLEMENTED(payload_dw + exec_count >= dw);

	// Never filled in by the title (sceAgcDcbCondExec takes null for later): what it guards runs, as in the native path.
	if (addr == 0) {
		static std::atomic_flag logged = ATOMIC_FLAG_INIT;
		if (!logged.test_and_set()) {
			std::fprintf(stderr, "cp: a COND_EXEC whose address is still null at submission: the dwords it guards run\n");
		}
		return payload_dw;
	}

	if (*reinterpret_cast<const volatile uint32_t*>(addr) == 0) {
		return payload_dw + exec_count;
	}

	return payload_dw;
}

KYTY_CP_OP_PARSER(CpOpBranch) {
	KYTY_PROFILER_FUNCTION();

	auto payload_dw = KYTY_PM4_LEN(cmd_id) - 1u;

	auto* compare_addr = reinterpret_cast<const volatile uint64_t*>(
	    (buffer[1] & 0xfffffff8u) | (static_cast<uint64_t>(buffer[2]) << 32u));
	uint64_t mask        = buffer[3] | (static_cast<uint64_t>(buffer[4]) << 32u);
	uint64_t reference   = buffer[5] | (static_cast<uint64_t>(buffer[6]) << 32u);
	uint32_t mode        = buffer[0] & 0x3u;
	uint32_t function    = (buffer[0] >> 8u) & 0x7u;
	auto*    then_buffer = reinterpret_cast<const uint32_t*>(
	    (buffer[7] & 0xfffffffcu) | (static_cast<uint64_t>(buffer[8]) << 32u));
	uint32_t then_num_dw = buffer[9] & 0xfffffu;
	auto*    else_buffer = reinterpret_cast<const uint32_t*>(
	    (buffer[10] & 0xfffffffcu) | (static_cast<uint64_t>(buffer[11]) << 32u));
	uint32_t else_num_dw = buffer[12] & 0xfffffu;

	EXIT_NOT_IMPLEMENTED(compare_addr == nullptr);
	EXIT_NOT_IMPLEMENTED(mode != 1 && mode != 2);
	EXIT_NOT_IMPLEMENTED(function > 6);
	EXIT_NOT_IMPLEMENTED(then_buffer == nullptr || then_num_dw == 0);

	if (TestWaitRegMemValue(*compare_addr, reference, mask, function)) {
		cp.ProcessIndirectBuffer({then_buffer, then_num_dw}, true);
	} else if (mode == 2 && else_num_dw != 0) {
		EXIT_NOT_IMPLEMENTED(else_buffer == nullptr);
		cp.ProcessIndirectBuffer({else_buffer, else_num_dw}, true);
	}

	return payload_dw;
}

KYTY_CP_OP_PARSER(CpOpCopyData) {
	KYTY_PROFILER_FUNCTION();

	EXIT_NOT_IMPLEMENTED(cmd_id != KYTY_PM4(6, Pm4::IT_COPY_DATA, 0u));

	const uint32_t control             = buffer[0];
	const uint32_t src_sel             = ((control & 0xfu) << 1u) | ((control >> 30u) & 0x1u);
	const uint32_t dst_sel             = ((control >> 8u) & 0xfu) << 1u;
	const uint32_t num_bytes           = ((control >> 16u) & 0x1u) != 0 ? 8u : 4u;
	const uint64_t dst                 = buffer[3] | (static_cast<uint64_t>(buffer[4]) << 32u);
	uint32_t       reference_clock_dst = 0;
	switch (src_sel) {
		case 9u: reference_clock_dst = 2u; break;
		case 18u: reference_clock_dst = 4u; break;
		default: break;
	}
	if (reference_clock_dst != 0) {
		if (dst_sel != reference_clock_dst || dst == 0 || (dst & (num_bytes - 1u)) != 0) {
			EXIT("unsupported reference-clock copyData, src_sel=0x%02" PRIx32
			     " dst_sel=0x%02" PRIx32 " dst=0x%016" PRIx64 " size=%u\n",
			     src_sel, dst_sel, dst, num_bytes);
		}
		cp.WriteReferenceClock(dst, num_bytes);
		return 5;
	}
	return 5; // any other copy is the native path's
}

// ATOMIC_MEM as libSceAgc writes it: around a context push or pop, atomic 0x67 (a 64-bit swap, nothing
// returned) of the source data into its flags; the workload packets (SetWorkloadsActive and
// SetWorkloadComplete), 0x67 and 0x75 (a 64-bit AND) on the stream's mask in driver memory. TC_OP is the
// operation in bits 0..4 (0x07 swap, 0x15 AND), bit 5 the 64-bit form and bit 6 "nothing returned": the
// 32-bit forms are 0x47 and 0x55, and 0x27/0x35 (0x07/0x15) are the same operations returning the old
// value, which goes to CP registers nothing here reads. Memory is changed the same way by all of them.
KYTY_CP_OP_PARSER(CpOpAtomicMem) {
	KYTY_PROFILER_FUNCTION();

	EXIT_NOT_IMPLEMENTED(KYTY_PM4_LEN(cmd_id) != 9u);

	const uint32_t op      = buffer[0] & 0x7fu;
	const uint32_t atomic  = op & 0x1fu;
	const bool     wide    = (op & 0x20u) != 0;
	const uint64_t address = buffer[1] | (static_cast<uint64_t>(buffer[2]) << 32u);
	const uint64_t src     = buffer[3] | (static_cast<uint64_t>(buffer[4]) << 32u);
	EXIT_NOT_IMPLEMENTED(address == 0);

	if (atomic == 0x07u || atomic == 0x15u) {
		EXIT_NOT_IMPLEMENTED((address & (wide ? 0x7u : 0x3u)) != 0);
	}

	switch (atomic) {
		case 0x07u: // swap: the old value is only returned, so a store
			if (wide) {
				std::atomic_ref<uint64_t>(*reinterpret_cast<uint64_t*>(address)).store(src);
			} else {
				std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(address)).store(static_cast<uint32_t>(src));
			}
			break;
		case 0x15u: // AND
			if (wide) {
				std::atomic_ref<uint64_t>(*reinterpret_cast<uint64_t*>(address)).fetch_and(src);
			} else {
				std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(address)).fetch_and(static_cast<uint32_t>(src));
			}
			break;
		default: EXIT("unsupported ATOMIC_MEM op 0x%02" PRIx32 "\n", op);
	}

	return 8;
}

KYTY_CP_OP_PARSER(CpOpIndirectBuffer) {
	KYTY_PROFILER_FUNCTION();

	if (KYTY_PM4_LEN(cmd_id) == 14u) {
		return CpOpBranch(cp, cmd_id, buffer, dw, num_dw);
	}

	EXIT_NOT_IMPLEMENTED(KYTY_PM4_LEN(cmd_id) != 4u);

	const uint32_t control = buffer[2];

	auto* indirect_buffer =
	    reinterpret_cast<const uint32_t*>(buffer[0] | (static_cast<uint64_t>(buffer[1]) << 32u));
	const uint32_t indirect_num_dw = control & 0xfffffu;

	if (indirect_num_dw == 0) {
		return 3;
	}
	if (indirect_buffer == nullptr) {
		EXIT("indirect command buffer has null address, num_dw = %" PRIu32
		     ", control = 0x%08" PRIx32 "\n",
		     indirect_num_dw, buffer[2]);
	}

	GraphicsDbgDumpDcb("ci", indirect_num_dw, indirect_buffer);

	cp.ProcessIndirectBuffer({indirect_buffer, indirect_num_dw}, (control & (1u << 20u)) != 0);

	return 3;
}

KYTY_CP_OP_PARSER(CpOpNop) {
	KYTY_PROFILER_FUNCTION();

	auto r = KYTY_PM4_R(cmd_id);

	if (r == Pm4::R_ZERO) {
		const auto body_dw = KYTY_PM4_LEN(cmd_id) - 1u;
		// The padding of libSceAgc's WaitUntilSafeForRendering: the wait for the display buffer, in
		// place of the WAIT_REG_MEM_64 on its label (CpOpWaitRegMem64). SetFlip's padding
		// (Pm4::KYTY_FLIP_PAD_MAGIC) is only padding: its RELEASE_MEM's interrupt flips.
		if (body_dw >= 5u && body_dw < dw && buffer[0] == Pm4::KYTY_WAIT_FLIP_PAD_MAGIC &&
		    static_cast<int32_t>(buffer[2]) >= 0) {
			const uint64_t watermark = buffer[3] | (static_cast<uint64_t>(buffer[4]) << 32u);
			uint64_t       eop_mark  = UINT64_MAX;
			if (body_dw >= 7u) {
				// On the PS5 the wait reads the label at its place in GPU order: only flips whose
				// RELEASE_MEM ran before it have written 1. body[5..6] is that place in VideoOut's order
				// of flip releases (EopFlipOrder()); all ones = not yet taken. The first time this
				// command processor reaches the pad it takes it and stores it into the pad (Sony leaves
				// the padding unwritten), so a re-run after SuspendPm4 checks against the same mark.
				eop_mark = buffer[5] | (static_cast<uint64_t>(buffer[6]) << 32u);
				if (eop_mark == UINT64_MAX) {
					eop_mark   = cp.VideoOutEopFlipOrder();
					auto* body = const_cast<uint32_t*>(buffer);
					body[5]    = static_cast<uint32_t>(eop_mark);
					body[6]    = static_cast<uint32_t>(eop_mark >> 32u);
				}
			}
			// Once the wait has passed the mark goes back to all ones: a later run of the same command buffer
			// takes its own place in GPU order.
			if (cp.WaitFlipDone(buffer[1], buffer[2], watermark, eop_mark) && body_dw >= 7u) {
				auto* body = const_cast<uint32_t*>(buffer);
				body[5]    = 0xffffffffu;
				body[6]    = 0xffffffffu;
			}
		}
		return body_dw;
	}

	auto cp_op = g_cp_op_custom_func[r];

	if (cp_op != nullptr) {
		return cp_op(cp, cmd_id, buffer, dw, num_dw);
	}

	EXIT("unknown custom code at 0x%05" PRIx32 ": 0x%02" PRIx32 "\n", num_dw - dw, r);

	return 0;
}

KYTY_CP_OP_PARSER(CpOpReleaseMem) {
	KYTY_PROFILER_FUNCTION();

	// The header's low bits are the shader type and predicate (libSceAgc's ACB form sets the former).
	EXIT_NOT_IMPLEMENTED((cmd_id & 0xfffffffcu) != 0xc0064900);

	const uint32_t interrupt_selector = (buffer[1] >> 24u) & 0x7u;
	// A context id with bit 27 set is a kernel context, not the title's. libSceAgc's context push/pop
	// checks (no label) do nothing here. The others, such as libSceAgcDriver's SetFlip release (label,
	// then the interrupt with the flip's context), keep all 28 bits: RenderContext::TriggerInterrupt
	// hands them to the kernel side (VideoOut's EOP flips) and never to the title.
	if ((buffer[6] & 0x08000000u) != 0 &&
	    (interrupt_selector == 4 || (interrupt_selector == 1 && !cp.IsAsyncComputeQueue()))) {
		return 7;
	}

	// The event type, cache actions and destination cache only order GPU work, which the native path has done.
	cp.ReleaseMem(
	    (buffer[1] >> 29u) & 0x7u, interrupt_selector,
	    reinterpret_cast<void*>((buffer[2] & ~0x3u) | (static_cast<uint64_t>(buffer[3]) << 32u)),
	    buffer[4] | (static_cast<uint64_t>(buffer[5]) << 32u), buffer[6] & 0x0fffffffu);

	return 7;
}

KYTY_CP_OP_PARSER(CpOpMemSemaphore) {
	KYTY_PROFILER_FUNCTION();

	const auto control = buffer[2];
	EXIT_NOT_IMPLEMENTED(cmd_id != 0xc0023900 || (control & ~0xe0110000u) != 0 ||
	                     (control >> 29u) < 6u);

	auto* counter = reinterpret_cast<uint64_t*>(
	    (buffer[0] & ~0x7u) | (static_cast<uint64_t>(buffer[1] & 0x3ffffu) << 32u));
	// A signal updates the counter before the next packet, so its mailbox stall never waits.
	cp.MemSemaphore(counter, (control >> 29u) == 6u, ((control >> 20u) & 0x1u) != 0);

	return 3;
}

bool CommandProcessor::WaitFlipDone(uint32_t video_out_handle, uint32_t display_buffer_index, uint64_t watermark,
                                    uint64_t eop_mark) {
	// Stall only this command processor, as WaitFlipDone(handle, index) does.
	if (!m_renderer.GetVideoOut().IsSafeForRendering(static_cast<int>(video_out_handle),
	                                                 static_cast<int>(display_buffer_index), watermark, eop_mark)) {
		SuspendPm4();
		return false;
	}
	return true;
}

uint64_t CommandProcessor::VideoOutEopFlipOrder() const {
	return m_renderer.GetVideoOut().EopFlipOrder();
}

bool CommandProcessor::IsVideoOutBufferLabel(uint64_t address) const {
	int handle = 0;
	int index  = 0;
	return m_renderer.GetVideoOut().IsBufferLabel(address, &handle, &index);
}

template <typename T>
static T CpOpWaitRegMemReadValue(const uint32_t* buffer) {
	static_assert(sizeof(T) == sizeof(uint32_t) || sizeof(T) == sizeof(uint64_t));

	if constexpr (sizeof(T) == sizeof(uint32_t)) {
		return buffer[0];
	} else {
		return buffer[0] | (static_cast<uint64_t>(buffer[1]) << 32u);
	}
}

template <typename T>
static uint32_t CpOpWaitRegMemWaitOp(uint32_t control) {
	static_assert(sizeof(T) == sizeof(uint32_t) || sizeof(T) == sizeof(uint64_t));

	if constexpr (sizeof(T) == sizeof(uint32_t)) {
		return ((control >> 8u) & 0x3u) | ((control >> 4u) & 0xcu);
	} else {
		return ((control >> 8u) & 0x1u) | ((control >> 5u) & 0x6u);
	}
}

// libSceAgc's WaitUntilSafeForRendering after its WAIT_REG_MEM_64 (`next` = the first dword after the
// packet, `dw` dwords left there): the 3-dword end marker (SET_UCONFIG 0x342, 0xcb000020 | index, DCB or
// ACB header), then the padding NOP with Kyty's Pm4::KYTY_WAIT_FLIP_PAD_MAGIC. The same rule as the native
// translator's WaitFlipPadFollows.
static bool CpOpWaitFlipPadFollows(const uint32_t* next, uint32_t dw) {
	if (dw < 5u || (next[0] & ~4u) != 0xc0017900u || next[1] != 0x342u || (next[2] & ~0x1fu) != 0xcb000020u) {
		return false;
	}
	const uint32_t nop = next[3];
	return (nop >> 30u) == 3u && ((nop >> 8u) & 0xffu) == Pm4::IT_NOP && KYTY_PM4_R(nop) == Pm4::R_ZERO &&
	       KYTY_PM4_LEN(nop) >= 2u && KYTY_PM4_LEN(nop) <= dw - 3u && next[4] == Pm4::KYTY_WAIT_FLIP_PAD_MAGIC;
}

template <typename T>
static uint32_t CpOpWaitRegMemSized(CommandProcessor& cp, uint32_t cmd_id, const uint32_t* buffer, [[maybe_unused]] uint32_t dw) {
	static_assert(sizeof(T) == sizeof(uint32_t) || sizeof(T) == sizeof(uint64_t));

	constexpr auto value_dw = static_cast<uint32_t>(sizeof(T) / sizeof(uint32_t));
	constexpr auto payload_dw = 4u + value_dw * 2u;
	constexpr auto packet_dw  = payload_dw + 1u;

	EXIT_NOT_IMPLEMENTED(KYTY_PM4_R(cmd_id) != 0u);
	EXIT_NOT_IMPLEMENTED(KYTY_PM4_LEN(cmd_id) != packet_dw);

	constexpr auto address_align_mask = (sizeof(T) == sizeof(uint32_t) ? 0x3u : 0x7u);
	auto  ctrl = buffer[0];
	auto* addr = reinterpret_cast<const T*>((buffer[1] & ~address_align_mask) |
	                                        (static_cast<uint64_t>(buffer[2] & 0x3ffffu) << 32u));
	auto  ref  = CpOpWaitRegMemReadValue<T>(buffer + 3u);
	auto  mask = CpOpWaitRegMemReadValue<T>(buffer + 3u + value_dw);

	EXIT_NOT_IMPLEMENTED((ctrl & 0x10u) == 0);

	// libSceAgc's WaitUntilSafeForRendering waits for a display buffer's label to be 0; Kyty waits in
	// its padding NOP that follows (Pm4::KYTY_WAIT_FLIP_PAD_MAGIC) and does not poll the label. Any other
	// 64-bit wait, on a label too (a title's own sceAgcDcbWaitRegMem), polls as written: the labels are
	// real (the flip release writes 1, VideoOut 0 when the buffer leaves the screen).
	if constexpr (sizeof(T) == sizeof(uint64_t)) {
		EXIT_IF(dw < packet_dw);
		if (CpOpWaitFlipPadFollows(buffer + payload_dw, dw - packet_dw) &&
		    cp.IsVideoOutBufferLabel(reinterpret_cast<uint64_t>(addr))) {
			return payload_dw;
		}
	}

	cp.WaitRegMem(ctrl & 0x7u, addr, ref, mask, CpOpWaitRegMemWaitOp<T>(ctrl));

	return payload_dw;
}

KYTY_CP_OP_PARSER(CpOpWaitRegMem32) {
	KYTY_PROFILER_FUNCTION();

	return CpOpWaitRegMemSized<uint32_t>(cp, cmd_id, buffer, dw);
}

KYTY_CP_OP_PARSER(CpOpWaitRegMem64) {
	KYTY_PROFILER_FUNCTION();

	return CpOpWaitRegMemSized<uint64_t>(cp, cmd_id, buffer, dw);
}

KYTY_CP_OP_PARSER(CpOpWriteData) {
	KYTY_PROFILER_FUNCTION();

	auto dw_num = (cmd_id >> 16u) & 0x3fffu;

	auto  write_control = buffer[0];
	auto* dst = reinterpret_cast<uint32_t*>(buffer[1] | (static_cast<uint64_t>(buffer[2]) << 32u));

	// libSceAgc's debug markers write the rest of their string to SQ_THREAD_TRACE_USERDATA_3 (register
	// 0xc343, DST_SEL 0): thread-trace data, nothing to do here.
	if (((write_control >> 8u) & 0xfu) == 0u && (write_control >> 30u) == 0u && buffer[2] == 0u && buffer[1] >= 0xc340u &&
	    buffer[1] <= 0xc347u) {
		return 1 + dw_num;
	}

	cp.WriteData(dst, buffer + 3, dw_num - 2, write_control);

	return 1 + dw_num;
}

} // namespace Libs::Graphics
