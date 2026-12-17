// PSSR packets on the BC-250 native path (upscaler/pssrBridge.h): which packets the GPU-side spatial upscale may take
// (KYTY_NATIVE_PSSR=linear), the opt-in HLX HDR contract, and the probe's bounded
// log policy. Pure, so it runs everywhere. The reference packet is the one GTA VI 01.002.001's PS5 Pro path would
// send at a 1080p render size (its static stores: output 4K, colour/depth/motion slots filled, no particle mask,
// flags 1) with the image formats libPsml requires (11_11_10 float output, standard 256B).
#include "graphics/native_gpu/upscaler/pssrBridge.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

using namespace NativeUpscaler::PssrBridge;

namespace {

int g_checks = 0;
void Check(bool value, const char* message) {
	++g_checks;
	if (!value) {
		std::fprintf(stderr, "NativeGpuPssrBridgeTests: failed: %s\n", message);
		std::abort();
	}
}

constexpr uint32_t kRgba16f = 71, kR11g11b10f = 36, kR32f = 22, kRg16f = 29, kRgba8 = 10, kR8 = 1;

void SetTexture(uint32_t (&t)[8], uint32_t w, uint32_t h, uint32_t format, uint64_t address, uint32_t tile = 1) {
	std::memset(t, 0, sizeof(t));
	t[0] = static_cast<uint32_t>(address >> 8u);
	t[1] = static_cast<uint32_t>(address >> 40u) | (((w - 1u) & 3u) << 30u) | (format << 20u);
	t[2] = ((w - 1u) >> 2u) | ((h - 1u) << 14u);
	t[3] = (9u << 28u) | (tile << 20u) | 0xfacu; // 2D, X Y Z W in order
}

struct Packet {
	Pssr::Request   r {};
	Pssr::Extension e {};
};
Packet Gta1080() {
	Packet p;
	SetTexture(p.r.output, 3840, 2160, kR11g11b10f, 0x100000000ull);
	SetTexture(p.r.input, 2560, 1440, kRgba16f, 0x200000000ull, 27);
	SetTexture(p.r.depth, 2560, 1440, kR32f, 0x300000000ull, 27);
	SetTexture(p.r.motion, 2560, 1440, kRg16f, 0x400000000ull, 27);
	p.r.width        = 1920;
	p.r.height       = 1080;
	p.r.flags        = Pssr::kReverseDepth;
	p.r.pre_exposure = 1.0f;
	p.r.motion_scale[0] = p.r.motion_scale[1] = 1;
	p.r.context = 42;
	p.e.context_width = 3840;
	p.e.context_height = 2160;
	p.e.title_flags = p.r.flags;
	p.e.magic        = Pssr::ExtensionMagic;
	p.e.dwords       = Pssr::ExtensionDwords;
	p.e.source       = static_cast<uint32_t>(Pssr::Source::Mfsr2);
	p.e.present      = Pssr::kHasColorSpace;
	return p;
}
Verdict AssessGpu(const Packet& p, bool ext = true) { return Assess(true, p.r, ext ? &p.e : nullptr, false, false, true); }

void TestReference() {
	const Packet p = Gta1080();
	const Verdict v = AssessGpu(p);
	Check(v.linear == 0, "the GTA VI reference packet passes the linear checks");
	Check(v.temporal == 0, "and has every input a temporal bridge needs");
	Check(v.LinearReady() && v.TemporalReady(), "ready either way");
	Check(AssessGpu(p, false).temporal == kNoExtension, "a version 1 packet: only the extension is unknown");
	Check(AssessGpu(p, false).LinearReady(), "a version 1 packet still takes the linear path");
	Packet q = p;
	q.r.width  = 2560;
	q.r.height = 1440;
	Check(AssessGpu(q).LinearReady(), "1440p render (the cap) is in scope");
}

void TestLinearRefusals() {
	const auto refused = [](const Packet& p, uint32_t bit, const char* what, bool compute = false, bool cond = false, bool barrier = true) {
		const Verdict v = Assess(true, p.r, &p.e, compute, cond, barrier);
		Check((v.linear & bit) != 0, what);
		Check(!v.LinearReady() && !v.TemporalReady(), what);
	};
	const Packet base = Gta1080();
	refused(base, kComputeRing, "compute ring", true);
	refused(base, kInCondExec, "inside COND_EXEC", false, true);
	refused(base, kNoBarrier, "no fence for the barrier", false, false, false);
	Packet p = base;
	SetTexture(p.r.output, 3840, 2160, kRgba16f, 0x100000000ull);
	refused(p, kOutputFormat, "output not 11_11_10 float");
	p = base;
	SetTexture(p.r.output, 3840, 2160, kR11g11b10f, 0x100000000ull, 27);
	refused(p, kOutputTiling, "output not standard 256B");
	p = base;
	p.r.output[6] |= 1u << 21u;
	refused(p, kOutputCompressed, "DCC on the output");
	p = base;
	p.r.output[3] = (p.r.output[3] & ~0xfffu) | 0xc6eu; // Z Y X W: BGR order
	refused(p, kOutputSwizzle, "output channels not in order");
	p = base;
	p.r.output[3] |= 1u << 16u; // last level 1
	refused(p, kOutputNot2D, "output with two levels");
	p = base;
	std::memset(p.r.output, 0, sizeof(p.r.output));
	refused(p, kOutputNot2D, "null output");
	p = base;
	SetTexture(p.r.input, 2560, 1440, kRgba8, 0x200000000ull, 27);
	refused(p, kColorFormat, "colour not a PSSR colour format");
	p = base;
	p.r.input[3] = (p.r.input[3] & ~(0xfu << 28u)) | (10u << 28u); // 3D
	refused(p, kColorNot2D, "3D colour");
	p = base;
	p.r.input[3] |= (1u << 12u) | (1u << 16u); // base level 1 of two
	refused(p, kColorNot2D, "a selected colour mip (scale4 normalises by level 0)");
	p = base;
	p.r.x = 8;
	refused(p, kRenderRect, "render rectangle not at the origin");
	p = base;
	p.r.width = 2561;
	refused(p, kRenderRect, "render rectangle wider than the colour image");
	p = base;
	p.r.height = 0;
	refused(p, kRenderRect, "empty render rectangle");
	p = base;
	SetTexture(p.r.input, 3840, 2160, kRgba16f, 0x100000000ull, 27);
	refused(p, kAliasing, "colour at the output's address");
	p = base;
	SetTexture(p.r.input, 2944, 1656, kRgba16f, 0x200000000ull, 27);
	p.r.width  = 2944;
	p.r.height = 1656;
	refused(p, kRenderTooLarge, "1656p render: above the GTA VI memory cap");
	p = base;
	SetTexture(p.r.output, 7680, 4320, kR11g11b10f, 0x100000000ull);
	refused(p, kOutputTooLarge, "8K output");
	const Verdict s = Assess(false, base.r, &base.e, false, false, true);
	Check(s.linear == kShortPacket && !s.LinearReady(), "no Request: nothing else is judged");
	// Every bit alone blocks the path (the readiness test is the whole word).
	for (uint32_t bit = 1; bit <= kOutputTooLarge; bit <<= 1u) {
		Verdict v;
		v.linear = bit;
		Check(!v.LinearReady() && !v.TemporalReady(), "any linear bit blocks");
	}
}

void TestTemporalReport() {
	const Packet base = Gta1080();
	const auto only = [](const Packet& p, uint32_t bits, const char* what) {
		const Verdict v = AssessGpu(p);
		Check(v.linear == 0, what); // the spatial path is unaffected
		Check(v.temporal == bits, what);
		Check(v.LinearReady() && !v.TemporalReady(), what);
	};
	Packet p = base;
	p.r.flags |= Pssr::kSpatialOnly;
	only(p, kSpatialOnly, "spatial-only flag");
	p = base;
	std::memset(p.r.depth, 0, sizeof(p.r.depth));
	only(p, kNoDepth, "no depth");
	p = base;
	std::memset(p.r.motion, 0, sizeof(p.r.motion));
	only(p, kNoMotion, "no motion");
	p = base;
	SetTexture(p.r.motion, 2560, 1440, kRgba16f, 0x400000000ull, 27);
	only(p, kMotionFormat, "four-channel motion");
	p = base;
	SetTexture(p.r.depth, 2560, 1440, kR8, 0x300000000ull, 27);
	only(p, kDepthFormat, "8-bit depth");
	p = base;
	SetTexture(p.r.depth, 1280, 720, kR32f, 0x300000000ull, 27);
	only(p, kDepthUnusable, "depth short of the render rectangle");
	p = base;
	p.e.issues = Pssr::kMotionInvalid;
	only(p, kMotionUnusable, "motion flagged by the library");
	p = base;
	p.e.present |= Pssr::kHasParticleMask;
	only(p, kOptionalUnused, "a particle mask nothing may take yet");
	p = base;
	p.e.present |= Pssr::kHasPreviousDepth;
	only(p, kOptionalUnused, "a previous depth nothing may take yet");
	p = base;
	SetTexture(p.r.output, 2560, 1440, kR11g11b10f, 0x100000000ull);
	only(p, kOutputNot4K, "1440p output: not HLX's 4K layout");
}

void TestHlxContract() {
	namespace T = NativeUpscaler::Temporal;
	auto usable = [](const Packet& p) { return HlxContract(p.r, p.e, AssessGpu(p)); };
	Packet p = Gta1080();
	Check(ParseMode("hlx-hdr") == Mode::HlxHdr, "explicit HDR choice");
	Check(usable(p) && HlxFlags(p.r) == 0x49, "HDR, inverted, dynamic, finite, no implicit auto exposure");
	p.r.flags |= Pssr::kReset | Pssr::kAutoExposure;
	p.e.title_flags |= Pssr::kAutoExposure;
	Check(usable(p) && HlxFlags(p.r) == 0x69, "auto exposure requested, reset is per frame");
	p.r.jitter[0] = -0.5f;
	p.r.motion_scale[1] = -1080;
	Check(usable(p), "signed scale and limiting jitter");
	p.r.jitter[0] = NAN;
	Check(!usable(p), "invalid phase");
	p = Gta1080();
	p.r.pre_exposure = 0;
	Check(!usable(p), "not a pre-exposure");
	p = Gta1080();
	p.e.motion_offset[1] = 0.1f;
	Check(!usable(p), "no motion bias mapping");
	p = Gta1080();
	p.e.context_width = 1920;
	Check(!usable(p), "owner size mismatch");
	p = Gta1080();
	p.e.source = 1;
	Check(!usable(p), "wrong library");
	p = Gta1080();
	p.r.motion[0] = p.r.output[0];
	Check(!usable(p), "motion aliases output");
	p = Gta1080();
	p.r.depth[3] ^= 1;
	Check(!usable(p), "depth X swizzle");
	p = Gta1080();
	p.e.present |= Pssr::kHasParticleMask;
	Check(!usable(p), "unknown optional mask semantics");
	p = Gta1080();
	SetTexture(p.r.depth, 1920, 1080, static_cast<uint32_t>(Gpu::BufferFormat::k16UNorm), 0x300000000ull);
	SetTexture(p.r.motion, 1920, 1080, static_cast<uint32_t>(Gpu::BufferFormat::k32_32Float), 0x400000000ull);
	Check(usable(p), "convert through original typed views");
	Check(T::DisplayFlags(0x79, true) == 0x158 && T::DisplayFlags(0x179, false) == 0x58,
	      "SDR drops HDR and auto exposure, perceptual for FSR only");
	p = Gta1080();
	auto views = [&] { return T::GtaViews(Tex(p.r.input), Tex(p.r.depth), Tex(p.r.motion), Tex(p.r.output), 2560, 1440); };
	Check(!views(), "TAA does not write R11");
	SetTexture(p.r.output, 2560, 1440, kRgba16f, 0x100000000ull);
	Check(views(), "native TAA views");
	p.r.motion[3] ^= 8u;
	Check(!views(), "motion swizzle");
	const T::History h {1, 4, 1920, 1080, 2.0}, next {2, 4, 1920, 1080, 2.033};
	Check(T::History{}.Reset(h, false) && !h.Reset(next, false) && h.Reset(next, true), "start, track and explicit reset");
	Check(h.Reset({3,4,1920,1080,2.033}, false) && h.Reset({2,5,1920,1080,2.033}, false), "gap or new owner");
	Check(h.Reset({2,4,2560,1440,2.033}, false) && h.Reset({2,4,1920,1080,2.5}, false), "resize or pause");
	Check(std::fabs(h.FrameMs(next.time) - 33.0) < .001, "elapsed milliseconds");
}

void TestModeAndLogGate() {
	Check(ParseMode(nullptr) == Mode::Off && ParseMode("0") == Mode::Off && ParseMode("hlx") == Mode::Off, "unset/unknown: off");
	Check(ParseMode("probe") == Mode::Probe && ParseMode("linear") == Mode::Linear, "probe, linear");
	Check(std::strcmp(ModeName(Mode::Linear), "linear") == 0, "mode name");

	LogGate g;
	int logged = 0;
	for (int i = 0; i < 900; i++) logged += g.Take(42) ? 1 : 0;
	Check(logged == 8 + 3, "same kind: the first 8, then the 300th, 600th and 900th");
	Check(g.Take(42) == false, "901st: not logged");
	Check(g.Take(43) == true, "a new kind is logged at once");
	Check(g.Take(43) == false, "and not again");
	const Packet p = Gta1080();
	Packet q = p;
	q.r.flags |= Pssr::kReset;
	Check(Kind(p.r, &p.e, AssessGpu(p)) == Kind(q.r, &q.e, AssessGpu(q)), "a reset does not make a new kind");
	q.r.width = 1280;
	Check(Kind(p.r, &p.e, AssessGpu(p)) != Kind(q.r, &q.e, AssessGpu(q)), "a new render size does");
}

} // namespace

int main() {
	TestReference();
	TestLinearRefusals();
	TestTemporalReport();
	TestHlxContract();
	TestModeAndLogGate();
	std::printf("NativeGpuPssrBridgeTests: %d checks passed\n", g_checks);
	return 0;
}
