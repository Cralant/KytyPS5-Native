#ifndef EMULATOR_SRC_GRAPHICS_NATIVE_GPU_NATIVESAFEFORMSAUDIT_H_
#define EMULATOR_SRC_GRAPHICS_NATIVE_GPU_NATIVESAFEFORMSAUDIT_H_

// KYTY_NATIVE_GPU_SAFEFORMS_AUDIT=1 (default 0, read once): superkeka's SafeForms scan (nativeSafeForms.h, the planner of his
// "command buffers run as written" path) run beside our translator on every guest DCB and ACB, as a pure analysis: it
// reads the submitted buffer and what it calls (through the backing, never writes), and changes nothing the GPU or the
// translator does. Off, the hook is one load of a static bool.
//
// Per buffer it notes what his direct path would make of it: the dwords his plan would run in place (segments) and the
// ones it would cut, the cuts by kind, and whether his path would refuse the buffer (his exit 71), with the reason and the
// opcode of the refusing packet. Every ~5 s a summary line goes to the log, per flip (a flip: a DCB interrupt the plan
// names a flip, SafeForms::IsFlip).
//
// Not modelled (his session state the translator does not have): Refuse::GpuWrote (needs the GPU's progress per buffer),
// DCB parts (Options::part), PassthroughLayout::Lay's own refusals, the direct session's state checks, and his refusal
// of every AGR-queue buffer (counted as DCBs here). So "would refuse" is a lower bound and "in place" an upper bound.

#include "graphics/native_gpu/nativeSafeForms.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <unordered_set>

namespace Libs::Graphics::NativeGpu::SafeFormsAudit {

// KYTY_NATIVE_GPU_SAFEFORMS_AUDIT=1.
bool On();

using Reader = std::function<size_t(uint64_t va, void* dst, size_t bytes)>;

// What the scan made of one buffer.
struct Outcome {
	bool        acb        = false;
	bool        would_run  = false; // his direct path would run it (no refusal)
	bool        rewind     = false; // ACB: the plan stops at a REWIND not valid yet (his path waits for it, then plans again)
	std::string why;                // the refusal, as his log names it (empty when it would run)
	uint8_t     op         = 0;     // the refusing packet's opcode (0: none or not a packet)
	uint64_t    dwords     = 0;     // walked
	uint64_t    segment_dw = 0;     // run in place
	uint64_t    cut_dw     = 0;     // replaced by the forwarder
	uint32_t    flips      = 0;
	uint64_t    scan_ns    = 0;
	std::array<uint32_t, static_cast<size_t>(SafeForms::Item::Count)> items {};
};

// The statistics of a run of buffers (thread-safe). The emulator keeps one (Global); tests make their own.
class Audit {
public:
	// One submitted buffer: `dwords` dwords from `va`, read through `read` (IB targets and tables too). `stop`: the REWIND
	// the job was cut at (0: none). Accumulated; the outcome is returned.
	Outcome Note(uint64_t va, uint32_t dwords, bool acb, uint64_t stop, const Reader& read);

	// The summary of what was noted since the last Take (or the start), over `secs` seconds; resets the counts.
	std::string Take(double secs);

	// Note() and, every ~5 s of steady time, the summary to stderr (the log).
	void NoteAndReport(uint64_t va, uint32_t dwords, bool acb, uint64_t stop, const Reader& read);

	static Audit& Global();

private:
	struct Ring {
		uint64_t buffers = 0, refused = 0, rewinds = 0;
		uint64_t dwords = 0, refused_dw = 0;   // walked: all, of the refused buffers
		uint64_t segment_dw = 0, cut_dw = 0;   // planned, of the buffers his path would run
		std::array<uint64_t, static_cast<size_t>(SafeForms::Item::Count)> items {}; // likewise
		std::map<std::string, uint64_t> why; // refusal (with the opcode) -> buffers
	};
	void Add(Ring& r, const Outcome& o);

	std::mutex                   m_mutex;
	std::array<Ring, 2>          m_rings {}; // 0 DCB, 1 ACB
	uint64_t                     m_flips   = 0;
	uint64_t                     m_scan_ns = 0;
	bool                         m_slot_pushed = false; // the DCB push/pop slot after the last DCB (Plan::slot_pushed)
	std::unordered_set<uint64_t> m_gpu_words;           // words ACBs' GPU work writes (Options::gpu_elsewhere of ACB scans)
	double                       m_last_report = 0.0;
};

// Our hook: Global().NoteAndReport when On(), else nothing.
inline void Note(std::span<const uint32_t> buffer, bool acb, const uint32_t* stop, const Reader& read) {
	if (On() && !buffer.empty()) {
		Audit::Global().NoteAndReport(reinterpret_cast<uint64_t>(buffer.data()), static_cast<uint32_t>(buffer.size()), acb,
		                              reinterpret_cast<uint64_t>(stop), read);
	}
}

} // namespace Libs::Graphics::NativeGpu::SafeFormsAudit

#endif // EMULATOR_SRC_GRAPHICS_NATIVE_GPU_NATIVESAFEFORMSAUDIT_H_
