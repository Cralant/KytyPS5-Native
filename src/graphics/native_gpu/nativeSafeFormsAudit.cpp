#include "graphics/native_gpu/nativeSafeFormsAudit.h"

#include <algorithm>
#include <bitset>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

namespace Libs::Graphics::NativeGpu::SafeFormsAudit {

namespace SF = SafeForms;

namespace {

double NowSec() {
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

constexpr double kReportSec   = 5.0;
constexpr size_t kGpuWordsMax = 1u << 18u; // as his AcbPassthroughLocked's
constexpr size_t kWhyMax      = 64;        // distinct refusal keys kept per ring (then "other")

// His log's refusal text up to " at 0x..." (PassthroughRefuseLocked's key), with the opcode.
std::string Key(const std::string& why, uint8_t op) {
	char opname[16] = "";
	if (op != 0) {
		std::snprintf(opname, sizeof(opname), " op 0x%02x", op);
	}
	return why + opname;
}

const char* ShortItem(SF::Item k) {
	switch (k) {
		case SF::Item::Interrupt: return "int";
		case SF::Item::WaitUntilSafe: return "wait-safe";
		case SF::Item::Context: return "ctx";
		case SF::Item::GateWait: return "gate-wait";
		case SF::Item::GateLod: return "gate-lod";
		case SF::Item::Table: return "table";
		case SF::Item::Packet: return "packet";
		case SF::Item::CondBegin: return "cond";
		case SF::Item::CondEnd: return "cond-end";
		case SF::Item::Call: return "call";
		case SF::Item::Chain: return "chain";
		case SF::Item::Rewind: return "rewind";
		case SF::Item::GateRewind: return "gate-rewind";
		case SF::Item::AfterWait: return "after-wait";
		default: return SF::ItemName(k);
	}
}

// One scan's storage per thread (DCBs and ACBs come from different threads): reused, as his m_scan is.
SF::BufferResult& ThreadResult() {
	thread_local SF::BufferResult r;
	return r;
}

} // namespace

bool On() {
	static const bool on = [] {
		const char* v  = std::getenv("KYTY_NATIVE_GPU_SAFEFORMS_AUDIT");
		const bool  is = v != nullptr && v[0] == '1';
		if (is) {
			std::fprintf(stderr, "native safeforms audit: on (KYTY_NATIVE_GPU_SAFEFORMS_AUDIT=1): superkeka's SafeForms scan beside the "
			                     "translator, read only, a summary every %.0f s; GpuWrote, parts and the layout's own refusals not "
			                     "modelled\n",
			             kReportSec);
		}
		return is;
	}();
	return on;
}

Audit& Audit::Global() {
	static Audit* a = new Audit; // never destroyed: the worker threads may note a buffer during exit
	return *a;
}

Outcome Audit::Note(uint64_t va, uint32_t dwords, bool acb, uint64_t stop, const Reader& read) {
	static const std::bitset<1024> keep_none;
	static const std::bitset<1024> keep_all = std::bitset<1024>().set();

	Outcome o;
	o.acb = acb;
	SF::Options opt;
	opt.ring = acb ? SF::Ring::Acb : SF::Ring::Dcb;
	opt.plan = true;
	opt.read = read;
	if (acb) {
		// As his AcbPassthroughLocked: the SH writes kept, words earlier ACBs' GPU work writes are "GPU elsewhere".
		opt.acb_plan      = true;
		opt.keep_ctx      = &keep_none;
		opt.keep_sh       = &keep_all;
		opt.gpu_elsewhere = [this](uint64_t addr) {
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_gpu_words.count(addr & ~3ull) != 0;
		};
	} else {
		// The plan's items do not depend on what the copy keeps (Options::one_by_one gives the same plan); both set lets
		// the scan batch packets, as his PassthroughLocked's does.
		opt.keep_ctx = &keep_none;
		opt.keep_sh  = &keep_none;
		opt.stop_va  = stop;
		std::lock_guard<std::mutex> lock(m_mutex);
		opt.slot_pushed = m_slot_pushed;
	}

	const auto        t0   = std::chrono::steady_clock::now();
	SF::BufferResult& scan = ThreadResult();
	SF::ScanBuffer(va, dwords, opt, &scan);
	o.scan_ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());

	const SF::Plan& plan = scan.plan;
	o.dwords             = scan.dwords;
	o.segment_dw         = plan.segment_dw;
	o.cut_dw             = plan.cut_dw;
	o.items              = plan.counts;
	for (const SF::PlanItem& i: plan.items) {
		o.flips += SF::IsFlip(i) ? 1u : 0u;
	}

	char why[200];
	if (acb) {
		o.rewind = plan.refuse == SF::Refuse::None && plan.partial && !plan.items.empty() && plan.items.back().kind == SF::Item::GateRewind;
		if (!SF::AcbDirect(scan, 2)) {
			// His refusal names the first strict form outside the ones a compute queue runs or the plan cuts.
			const char* form = "a form";
			for (const SF::Finding& f: scan.findings) {
				switch (f.form) {
					case SF::kWaitGpuSame:
					case SF::kWaitGpuOther:
					case SF::kSdkBarrier:
					case SF::kWaitCpu:
					case SF::kWaitGpuUnproven:
					case SF::kRewind:
					case SF::kIndirectAcb:
					case SF::kIntRelease:
					case SF::kMemSemaphore:
					case SF::kUconfigMarkerAcb:
					case SF::kDispatchTunnelAcb:
					case SF::kDmaPreopAcb: continue;
					default: break;
				}
				if (SF::Info(f.form).strict) {
					form = SF::Info(f.form).name;
					o.op = f.op;
					break;
				}
			}
			o.why = std::string("the scan: ") + form;
		} else if (plan.refuse != SF::Refuse::None) {
			std::snprintf(why, sizeof(why), "the plan: %s%s%s", SF::RefuseName(plan.refuse), plan.refuse == SF::Refuse::Form ? " " : "",
			              plan.refuse == SF::Refuse::Form ? SF::RefusedForm(plan).c_str() : "");
			o.why = why;
			o.op  = plan.refuse_op;
		}
	} else if (!plan.Direct(4)) {
		if (plan.refuse != SF::Refuse::None) {
			std::snprintf(why, sizeof(why), "the scan refused the buffer: %s%s%s", SF::RefuseName(plan.refuse),
			              plan.refuse == SF::Refuse::Form ? " " : "", plan.refuse == SF::Refuse::Form ? SF::RefusedForm(plan).c_str() : "");
			o.op = plan.refuse_op;
		} else {
			std::snprintf(why, sizeof(why), "a cut the passthrough does not lay out yet: %s", SF::ItemName(plan.FirstLater(4)));
		}
		o.why = why;
	}
	o.would_run = o.why.empty();

	std::lock_guard<std::mutex> lock(m_mutex);
	if (acb) {
		for (const SF::GpuWrite& gw: scan.gpu_writes) {
			if (gw.hi - gw.lo <= 8u && m_gpu_words.size() < kGpuWordsMax) {
				for (uint64_t a = gw.lo & ~3ull; a < gw.hi; a += 4) {
					m_gpu_words.insert(a);
				}
			}
		}
	} else {
		m_slot_pushed = plan.slot_pushed;
	}
	Add(m_rings[acb ? 1 : 0], o);
	m_flips += o.flips;
	m_scan_ns += o.scan_ns;
	return o;
}

void Audit::Add(Ring& r, const Outcome& o) {
	r.buffers++;
	r.rewinds += o.rewind ? 1u : 0u;
	r.dwords += o.dwords;
	if (o.would_run) {
		// The plan of a refused buffer stops at the refusal: only the buffers his path would run count here.
		r.segment_dw += o.segment_dw;
		r.cut_dw += o.cut_dw;
		for (size_t k = 0; k < r.items.size(); k++) {
			r.items[k] += o.items[k];
		}
	} else {
		r.refused++;
		r.refused_dw += o.dwords;
		std::string key = Key(o.why, o.op);
		if (r.why.size() >= kWhyMax && r.why.count(key) == 0) {
			key = "other";
		}
		r.why[key]++;
	}
}

std::string Audit::Take(double secs) {
	std::array<Ring, 2> rings;
	uint64_t            flips   = 0;
	uint64_t            scan_ns = 0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		rings = std::exchange(m_rings, {});
		flips = std::exchange(m_flips, 0);
		scan_ns = std::exchange(m_scan_ns, 0);
	}
	// Per flip when the window had flips, else per buffer window.
	const double per = static_cast<double>(std::max<uint64_t>(flips, 1));
	std::string  line;
	char         part[256];
	std::snprintf(part, sizeof(part), "native safeforms audit: %.1f s, %llu flips, scan %.2f ms/flip", secs,
	              static_cast<unsigned long long>(flips), static_cast<double>(scan_ns) / 1e6 / per);
	line += part;
	for (int k = 0; k < 2; k++) {
		const Ring& r = rings[k];
		if (r.buffers == 0) {
			continue;
		}
		const double run = r.segment_dw + r.cut_dw != 0 ? 100.0 * static_cast<double>(r.segment_dw) / static_cast<double>(r.segment_dw + r.cut_dw) : 0.0;
		std::snprintf(part, sizeof(part), "; %s: %.1f buffers/flip, %llu would refuse (%.1f%%, %.0f walked dw/flip), the rest in place %.1f%% "
		              "(%.0f of %.0f planned dw/flip), %.1f segments/flip",
		              k == 0 ? "DCB" : "ACB", static_cast<double>(r.buffers) / per, static_cast<unsigned long long>(r.refused),
		              100.0 * static_cast<double>(r.refused) / static_cast<double>(r.buffers), static_cast<double>(r.refused_dw) / per, run,
		              static_cast<double>(r.segment_dw) / per, static_cast<double>(r.segment_dw + r.cut_dw) / per,
		              static_cast<double>(r.items[static_cast<size_t>(SF::Item::Segment)]) / per);
		line += part;
		if (r.rewinds != 0) {
			std::snprintf(part, sizeof(part), ", %llu stop at a REWIND not valid yet", static_cast<unsigned long long>(r.rewinds));
			line += part;
		}
		line += ", cuts/flip:";
		bool any = false;
		for (size_t i = 0; i < r.items.size(); i++) {
			if (static_cast<SF::Item>(i) == SF::Item::Segment || r.items[i] == 0) {
				continue;
			}
			std::snprintf(part, sizeof(part), " %s %.1f", ShortItem(static_cast<SF::Item>(i)), static_cast<double>(r.items[i]) / per);
			line += part;
			any = true;
		}
		if (!any) {
			line += " none";
		}
		if (!r.why.empty()) {
			std::vector<std::pair<uint64_t, const std::string*>> top;
			for (const auto& [why, n]: r.why) {
				top.emplace_back(n, &why);
			}
			std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
			line += ", refusals:";
			for (size_t i = 0; i < top.size() && i < 4; i++) {
				std::snprintf(part, sizeof(part), "%s %llu x %s", i == 0 ? "" : ";", static_cast<unsigned long long>(top[i].first),
				              top[i].second->c_str());
				line += part;
			}
			if (top.size() > 4) {
				std::snprintf(part, sizeof(part), "; %zu more kinds", top.size() - 4);
				line += part;
			}
		}
	}
	return line;
}

void Audit::NoteAndReport(uint64_t va, uint32_t dwords, bool acb, uint64_t stop, const Reader& read) {
	(void)Note(va, dwords, acb, stop, read);
	const double now = NowSec();
	double       secs = 0.0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_last_report == 0.0) {
			m_last_report = now;
			return;
		}
		if (now - m_last_report < kReportSec) {
			return;
		}
		secs          = now - m_last_report;
		m_last_report = now;
	}
	const std::string line = Take(secs);
	std::fprintf(stderr, "%s\n", line.c_str());
}

} // namespace Libs::Graphics::NativeGpu::SafeFormsAudit
