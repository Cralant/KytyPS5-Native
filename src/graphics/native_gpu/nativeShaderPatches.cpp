// SPDX-License-Identifier: GPL-2.0-only
#include "graphics/native_gpu/nativeShaderPatches.h"

#include "common/onceTable.h"
#include "common/virtualMemory.h"
#include "graphics/guest_gpu/pm4.h"
#include "graphics/native_gpu/gemBacking.h"
#include "graphics/native_gpu/nativeSampleAdjust.h"
#include "graphics/native_gpu/shaderNativePatcher.h"
#include "graphics/native_gpu/shaderScan.h"
#include "graphics/picture/facts/codeHash.h"
#include "graphics/shader/shader.h"
#include "kernel/memory.h"

#include <fcntl.h>
#include <sys/uio.h>
#include <unistd.h>

#include <bit>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Libs::Graphics::NativeGpu {
#if KYTY_GEM_BACKING_SUPPORTED
namespace {
// Patched shaders go into one arena that the GPU reaches from the title's first shader on: a userptr mapping made
// when a shader is created is not there yet for a KFD queue's dispatch (its pages are bound by the next CS job that
// lists it, and the KFD queue has none: VM fault on the first instruction fetch, VMID 8). The arena is an always-valid
// buffer (GemBacking::BindOwnBuffer), resident without being listed.
// KYTY_NATIVE_GPU_SHADER_ARENA_MIB sizes it (default 32, 0 = a mapping per shader as before).
struct ShaderArena {
	uint64_t base = 0, size = 0, used = 0;
};
ShaderArena& Arena() {
	static ShaderArena arena;
	return arena;
}
void ArenaInit(GemBacking* gem) {
	uint64_t mib = 32;
	if (const char* v = std::getenv("KYTY_NATIVE_GPU_SHADER_ARENA_MIB"); v != nullptr && v[0] != '\0') mib = std::strtoull(v, nullptr, 0);
	if (mib == 0 || mib > 512) return;
	const uint64_t size = mib << 20u;
	uint32_t refused = 0;
	for (uint64_t candidate = 0x000000FD00000000ULL; candidate >= 0x000000FC00000000ULL; candidate -= 0x20000000ULL) {
		if (!Common::VirtualMemory::AllocFixed(candidate, size, Common::VirtualMemory::Mode::ReadWrite)) {
			refused++;
			continue;
		}
		// A buffer of its own, resident at once; a userptr range (bound by the next CS job that lists it) only where
		// blocks are not always-valid buffers.
		const bool own = gem->BindOwnBuffer(candidate, size);
		std::memset(reinterpret_cast<void*>(candidate), 0, size);
		if (!own && !gem->BindExternal(candidate, size, false)) {
			gem->UnbindExternal(candidate, size);
			Common::VirtualMemory::Free(candidate, size);
			refused = 1000;
			break;
		}
		Arena().base = candidate;
		Arena().size = size;
		std::fprintf(stderr, "native shader: patched shaders go to an arena at %p, %llu MiB, %s (KYTY_NATIVE_GPU_SHADER_ARENA_MIB)\n",
		             reinterpret_cast<void*>(candidate), static_cast<unsigned long long>(mib), own ? "a buffer of its own" : "a userptr range");
		return;
	}
	std::fprintf(stderr, "native shader: no arena for patched shaders, each gets its own mapping (%u)\n", refused);
}
std::mutex g_arena_mutex; // ShaderArena::used
void ArenaOnce(GemBacking* gem) {
	static std::once_flag once;
	std::call_once(once, [gem] { ArenaInit(gem); });
}
// Patched copy -> the code hash of the title's shader it was made from (NativePatchedShaderHash). One original per
// copy is enough: copies are shared only by originals with the same code.
std::mutex                             g_original_mutex;
std::unordered_map<uint64_t, uint64_t> g_original_hash;
// The hash of the shader at `code` (picture/facts/codeHash.h): from the copy already made of it where it is that long, else
// read past its end; 0 when unreadable.
uint64_t OriginalHash(uint64_t code, const std::vector<uint32_t>& original) {
	uint32_t w[Picture::Facts::kHashedWords] {};
	if (original.size() >= std::size(w)) {
		std::memcpy(w, original.data(), sizeof(w));
	} else {
		iovec local {w, sizeof(w)}, remote {reinterpret_cast<void*>(code), sizeof(w)};
		if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) != static_cast<ssize_t>(sizeof(w))) return 0;
	}
	return Picture::Facts::HashOfCode(w);
}
void NoteOriginal(uint64_t copy, uint64_t code, const std::vector<uint32_t>& original) {
	std::lock_guard lock(g_original_mutex);
	if (!g_original_hash.contains(copy)) g_original_hash.emplace(copy, OriginalHash(code, original));
}

// KYTY_NATIVE_GPU_POPS_SLEEP=<n> (64 by default, 0 turns it off): the wait loop of a primitive-ordered pixel shader
// sleeps n instead of 0 between two looks at the exiting wave ID.
//   s_setreg_b32 hwreg(POPS_PACKER, 0, 3), ..     b9xx1019
//   s_add_i32 .., exiting_wave_id               (first look)
//   ..
//   s_sleep 0                                    bf8e0000   <- the word changed
//   s_add_i32 .., exiting_wave_id, ..            SOP2 with source 0xef
// A title's loop sleeps 0, so the waiting waves never leave their SIMD's queue; on the BC-250 a frame was seen to stop
// with 185 waves in that loop and the older waves they wait for standing on ordinary instructions (Mesa's own loop
// sleeps 0xffff on this generation "to let overlapped waves run"). A workaround: which PS5 setting lets a sleep of 0 work
// there is not known. The word is changed where the title put the shader (same size, nothing moves), through
// /proc/self/mem so a read-only page is an error and not a fault. Pixel shaders only. Returns the number of loops
// changed.
[[maybe_unused]] uint32_t LengthenPopsSleep(Shader* shader) {
	static const uint32_t sleep = [] {
		const char* v = std::getenv("KYTY_NATIVE_GPU_POPS_SLEEP");
		const unsigned long n = v != nullptr && v[0] != '\0' ? std::strtoul(v, nullptr, 0) : 64;
		return static_cast<uint32_t>(n > 0xffffu ? 0xffffu : n);
	}();
	if (sleep == 0 || shader == nullptr || shader->code == nullptr || (shader->shader_size & 3u) != 0 ||
	    static_cast<Prospero::ShaderBinaryType>(shader->type) != Prospero::ShaderBinaryType::kPs)
		return 0;
	const uint64_t dwords = shader->shader_size / 4;
	if (dwords < 16 || dwords > 1024 * 1024) return 0;
	const auto*       src   = reinterpret_cast<const volatile uint32_t*>(shader->code);
	const auto        uses  = [](uint32_t w) { return (w >> 30u) == 2u && ((w & 0xffu) == 0xefu || ((w >> 8u) & 0xffu) == 0xefu); };
	static const int  memfd = open("/proc/self/mem", O_RDWR | O_CLOEXEC);
	uint32_t          done  = 0;
	for (uint64_t i = 8; i + 1 < dwords; ++i) {
		if (src[i] != 0xbf8e0000u || !uses(src[i + 1])) continue;
		bool packer = false;
		for (uint64_t k = i - 8; k < i; ++k) packer |= (src[k] & 0xff80ffffu) == 0xb9801019u;
		if (!packer) continue;
		const uint32_t word = 0xbf8e0000u | sleep;
		const uint64_t at   = reinterpret_cast<uint64_t>(shader->code) + i * 4;
		const bool     ok   = memfd >= 0 && pwrite(memfd, &word, 4, static_cast<off_t>(at)) == 4 && src[i] == word;
		static std::atomic<uint32_t> logged {0};
		if (logged.fetch_add(1) < 16)
			std::fprintf(stderr, "native shader: POPS wait loop at %p +%llu: s_sleep 0 -> %u%s (KYTY_NATIVE_GPU_POPS_SLEEP)\n",
			             const_cast<const void*>(shader->code), static_cast<unsigned long long>(i), sleep, ok ? "" : " FAILED, left as it is");
		done += ok ? 1u : 0u;
	}
	return done;
}
// KYTY_NATIVE_GPU_EMIT_STOP=1 (PPSA38500 01.002.001; off by default): a compute program of the title places new particles on the surface
// of meshes. It works out every triangle of the mesh and only then asks whether the object has a place left; in a street full of wrecks
// it made 4400 to 6900 points a frame for 58 to 96 places, 4.4 ms of GPU time. This entry in front of it asks first, with the same three
// tables and the same sum (free places = first - last + capacity, against the object's cursor), and ends the wave when none is left:
// what would have been written nowhere is not worked out. The cursor is read past the caches; one that is old only costs work.
//   s_mov_b64 s[30:31], exec                 s[12:15] = capacities (+0x60)   s[16:19] = first/last (+0x80)
//   s[20:23] = cursors (+0x110)              object = s6
constexpr uint32_t kMeshEmitWriteEntry[] = {
    0xbe9e047eu, 0xbe8c03ffu, 0x11111111u, 0xbe8d03ffu, 0x22222222u, 0xf4014386u, 0xfa000008u, 0xbf8cc07fu, 0xbf06800eu,
    0xbf850019u, 0xf4080302u, 0xfa000060u, 0xf4080402u, 0xfa000080u, 0xf4080502u, 0xfa000110u, 0x936a8c06u, 0x7e020206u,
    0xbefe0481u, 0xbf8cc07fu, 0xf4240608u, 0xd4000000u, 0xe0002000u, 0x80030201u, 0xe030e000u, 0x80050301u, 0xbf8c0070u,
    0x7e340502u, 0x7e360503u, 0xbefe041eu, 0x81981918u, 0x81181a18u, 0xbf09181bu, 0xbf840001u, 0xbf810000u};
// The first pass, which counts the points per object, stops too: the only reader of the count takes min(count, capacity - places in
// use), so past the capacity the count changes nothing. The capacities are in a table of the CPU's that only the later program is given.
// The translator writes the slot in front of the count: +0 the address of that table (0: unknown, all is counted), +8 whether the
// writing pass stops (0: it runs as the title wrote it).
constexpr uint32_t kMeshEmitCountEntry[] = {
    0xbe9e047eu, 0xbe8c03ffu, 0x11111111u, 0xbe8d03ffu, 0x22222222u, 0xf4080502u, 0xfa000040u, 0xf4054386u, 0xfa000000u,
    0x8f108206u, 0xbf8cc07fu, 0xbf12800eu, 0xbf85000cu, 0x7e020206u, 0xbefe0481u, 0xf4000447u, 0x20000000u, 0xe030e000u,
    0x80050301u, 0xbf8c0070u, 0x7e360503u, 0xbefe041eu, 0xbf09111bu, 0xbf840001u, 0xbf810000u};
struct MeshEmitKnown {
	uint32_t hashed; // dwords of its code hashed
	uint64_t hash;   // FNV-1a over them
};
constexpr MeshEmitKnown kMeshEmitWrite {1750, 0xa14f5fdc37447c82ull}, kMeshEmitCount {1000, 0xadec9a2c84557304ull},
    kMeshEmitPlaces {300, 0x405c45f2d973c383ull};
bool PrepareMeshEmit(GemBacking* gem, Shader* shader, uint32_t* patched_size) {
	if (static_cast<Prospero::ShaderBinaryType>(shader->type) != Prospero::ShaderBinaryType::kCs || shader->shader_size > 1024 * 1024) {
		return false;
	}
	const uint32_t dwords = shader->shader_size / 4;
	const auto*    src    = reinterpret_cast<const volatile uint32_t*>(shader->code);
	if (dwords < 300 || src[0] != 0xbfa00003u) { // s_inst_prefetch 0x3
		return false;
	}
	const auto is = [&](const MeshEmitKnown& k) {
		if (dwords <= k.hashed) {
			return false;
		}
		uint64_t hash = 14695981039346656037ull;
		for (uint32_t i = 0; i < k.hashed; i++) {
			hash = (hash ^ src[i]) * 1099511628211ull;
		}
		return hash == k.hash;
	};
	const bool write = is(kMeshEmitWrite), count = !write && is(kMeshEmitCount);
	if (!write && !count) {
		if (is(kMeshEmitPlaces)) {
			MeshEmit().places.store(reinterpret_cast<uint64_t>(shader->code));
			std::fprintf(stderr, "native shader: KYTY_NATIVE_GPU_EMIT_STOP: places handed out by %p\n", const_cast<const void*>(shader->code));
		}
		return false;
	}
	ArenaOnce(gem);
	std::vector<uint32_t> code = write ? std::vector<uint32_t>(std::begin(kMeshEmitWriteEntry), std::end(kMeshEmitWriteEntry))
	                                   : std::vector<uint32_t>(std::begin(kMeshEmitCountEntry), std::end(kMeshEmitCountEntry));
	std::vector<uint32_t> original(dwords);
	for (size_t i = 0; i < original.size(); ++i)
		original[i] = src[i];
	const size_t entry = code.size();
	code.insert(code.end(), original.begin(), original.end());
	static std::mutex mutex;
	static uint64_t   copies[2] = {}; // one program, one copy
	std::lock_guard   lock(mutex);
	uint64_t&         copy = copies[write ? 0 : 1];
	if (copy == 0) {
		std::lock_guard arena_lock(g_arena_mutex);
		ShaderArena&    arena = Arena();
		const uint64_t  room  = ((code.size() * 4 + 4095) & ~uint64_t(4095)) + 4096; // the last page: the slot
		if (arena.base == 0 || room > arena.size - arena.used) {
			std::fprintf(stderr, "native shader: KYTY_NATIVE_GPU_EMIT_STOP: no arena, the program stays as it is\n");
			return false;
		}
		copy = arena.base + arena.used;
		arena.used += room;
		if (MeshEmit().slot.load() == 0) {
			MeshEmit().slot.store(copy + room - 4096); // zeros, as the arena is
		}
		const uint64_t slot = MeshEmit().slot.load();
		for (size_t i = 0; i < entry; i++) {
			code[i] = code[i] == 0x11111111u ? static_cast<uint32_t>(slot) : code[i] == 0x22222222u ? static_cast<uint32_t>(slot >> 32u) : code[i];
		}
		std::memcpy(reinterpret_cast<void*>(copy), code.data(), code.size() * 4);
		std::atomic_thread_fence(std::memory_order_seq_cst);
		if (count) {
			MeshEmit().count.store(copy);
		}
	}
	std::fprintf(stderr, "native shader: KYTY_NATIVE_GPU_EMIT_STOP: %s %p -> %p\n", write ? "write" : "count", const_cast<const void*>(shader->code),
	             reinterpret_cast<void*>(copy));
	NoteOriginal(copy, reinterpret_cast<uint64_t>(shader->code), original);
	shader->code = reinterpret_cast<const void*>(copy);
	if (patched_size) *patched_size = static_cast<uint32_t>(code.size() * 4);
	return true;
}
} // namespace
#endif
bool NativePatchedShaderHash(uint64_t address, uint64_t* hash) {
#if KYTY_GEM_BACKING_SUPPORTED
	if (address < 0x000000FC00000000ULL || address >= 0x0000010000000000ULL) return false; // (none outside: cheap per dispatch)
	std::lock_guard lock(g_original_mutex);
	if (auto it = g_original_hash.find(address); it != g_original_hash.end()) {
		*hash = it->second;
		return true;
	}
#else
	(void)address;
	(void)hash;
#endif
	return false;
}
bool PrepareNativeShader(Shader* shader, uint32_t* patched_size) {
	if (patched_size) *patched_size = 0;
#if KYTY_GEM_BACKING_SUPPORTED
	static const bool log_success = [] { const char* v = std::getenv("KYTY_LOG_NATIVE_SHADER_PATCH"); return v && v[0] == '1'; }();
	const char* primary = std::getenv("KYTY_NATIVE_GPU_PRIMARY");
	const char* control = std::getenv("KYTY_NATIVE_GPU_INTEGER_PATCH");
	// KYTY_NATIVE_GPU_ATOMIC_ALIGN=1: buffer atomics with an unaligned offset (they halt their wave on the BC-250) get an
	// aligned one, with or without KYTY_NATIVE_GPU_INTEGER_PATCH. Off by default; SAROS needs it
	// (title-defaults/PPSA07631.json). (The open-world title fell to ~5 fps with it: not the patched code, but the
	// upscaler's TAA match reading each patched copy's code at every dispatch, fixed by NativePatchedShaderHash.)
	// =2: through stubs only, as before the alignment went in front of the atomic (two taken branches per atomic).
	static const bool align_on = [] { const char* v = std::getenv("KYTY_NATIVE_GPU_ATOMIC_ALIGN"); return v != nullptr && (v[0] == '1' || v[0] == '2'); }();
	static const bool align_inline = [] { const char* v = std::getenv("KYTY_NATIVE_GPU_ATOMIC_ALIGN"); return v == nullptr || v[0] != '2'; }();
	const bool integer_on = control && control[0] == '1';
	static const SampleAdjustForms sample_forms = [] {
		const char* v       = std::getenv("KYTY_NATIVE_GPU_SAMPLE_ADJUST");
		bool        unknown = false;
		const auto  forms   = ParseSampleAdjust(v, &unknown);
		if (unknown) std::fprintf(stderr, "native shader: KYTY_NATIVE_GPU_SAMPLE_ADJUST=%s is not 0, 1 or all: 1 is used\n", v);
		if (std::getenv("KYTY_NATIVE_GPU_SAMPLE_ADJUST_EXPERIMENT") != nullptr) {
			std::fprintf(stderr, "native shader: KYTY_NATIVE_GPU_SAMPLE_ADJUST_EXPERIMENT was renamed and is not read: its 1 is now "
			                     "KYTY_NATIVE_GPU_SAMPLE_ADJUST=all\n");
		}
		return forms;
	}();
	if (primary != nullptr && primary[0] == '1') LengthenPopsSleep(shader);
	if (static const char* stop = std::getenv("KYTY_NATIVE_GPU_EMIT_STOP"); stop != nullptr && stop[0] == '1' && primary != nullptr && primary[0] == '1') {
		if (auto* backing = Libs::LibKernel::Memory::GetGemBacking();
		    backing != nullptr && shader != nullptr && shader->code != nullptr && PrepareMeshEmit(backing, shader, patched_size)) {
			return true;
		}
	}
	if (!primary || primary[0] != '1' || (!integer_on && !align_on && sample_forms == SampleAdjustForms::None)) return true;
	auto* gem = Libs::LibKernel::Memory::GetGemBacking();
	if (!gem || !shader || !shader->code || !shader->shader_size || (shader->shader_size & 3))
		return true;
	ArenaOnce(gem);
	// AGC shader_size includes the embedded constants and program trailer.
	// Do not read beyond that declared blob when retaining a relocated copy.
	const uint64_t original_bytes = shader->shader_size;
	if (original_bytes > 4 * 1024 * 1024) return true;
	const auto*           src = reinterpret_cast<const volatile uint32_t*>(shader->code);
	std::vector<uint32_t> original(original_bytes / 4);
	for (size_t i = 0; i < original.size(); ++i)
		original[i] = src[i];
	ShaderScanOptions options;
	options.known_dwords = options.max_dwords = static_cast<uint32_t>(original.size());
	const auto scan                           = ScanShader(original, options);
	bool       needs_patch                    = false;
	for (const auto& finding: scan.findings) {
		if (!integer_on) break;
		needs_patch |= (finding.kind == ScanKind::DotOther || finding.kind == ScanKind::Dot2c) &&
		               (finding.enc == ScanEnc::VOP2 || finding.enc == ScanEnc::VOP3P);
	}
	for (const auto& finding: scan.findings)
		needs_patch |= integer_on && finding.kind == ScanKind::UnknownOpcode && finding.enc == ScanEnc::GLOBAL &&
		               (finding.op == 0x16 || finding.op == 0x17);
	for (const auto& finding: scan.findings)
		needs_patch |= integer_on && finding.kind == ScanKind::UnknownOpcode &&
		               (finding.enc == ScanEnc::MUBUF || finding.enc == ScanEnc::GLOBAL) &&
		               finding.op == 0x34;
	bool needs_scratch = needs_patch;
	for (const auto& finding: scan.findings)
		needs_patch |= integer_on && finding.kind == ScanKind::UnknownOpcode && finding.enc == ScanEnc::VOP3 &&
		               finding.op == 0x182;
	const bool other_patch = needs_patch;
	uint32_t   align_sites = 0;
	for (uint32_t dw = 0; align_on && dw + 1 < original.size(); ++dw)
		align_sites += scan.IsStart(dw) && IsAlignableBufferAtomic(original[dw], original[dw + 1]) ? 1u : 0u;
	needs_scratch |= align_sites != 0;
	const uint32_t kinds      = (other_patch ? kNativePatchLowerings : 0u) |
	                            (align_sites != 0 ? kNativePatchAtomicAlign | (align_inline ? kNativePatchAtomicInline : 0u) : 0u);
	{
		static std::atomic<uint32_t> calls {0}, with_sites {0};
		const uint32_t n = calls.fetch_add(1) + 1, m = with_sites.fetch_add(align_sites != 0 ? 1u : 0u) + (align_sites != 0 ? 1u : 0u);
		if (n <= 4 || (n & (n - 1)) == 0 || (align_sites != 0 && m <= 16))
			std::fprintf(stderr, "native shader: prepare #%u type %u %p +0x%x: scan %s%s, %zu findings, %u alignable atomics (%u shaders so far)\n", n,
			             static_cast<unsigned>(shader->type), const_cast<const void*>(shader->code), static_cast<unsigned>(original_bytes),
			             scan.decode_error ? "decode error" : "ok", scan.truncated ? " truncated" : "", scan.findings.size(), align_sites, m);
	}
	// The sample opcodes with the adjustment flag first, on a copy: the other patches may move code. `original` stays the title's,
	// for the hash the upscaler's passes are matched with.
	std::vector<uint32_t> source       = original;
	const uint32_t        sample_sites = RewriteSampleAdjust(source, sample_forms, [&](uint32_t dw) { return scan.IsStart(dw); });
	if (!needs_patch && sample_sites == 0 && align_sites == 0) return true;

	auto refuse = [&](const char* why) {
		std::fprintf(stderr, "native shader: instruction patch refused for %p: %s\n",
		             const_cast<const void*>(shader->code), why);
		if (sample_sites != 0) {
			// It runs as the title wrote it: named by its hash, each shader once.
			const uint32_t hanging = CountHangingSamples(original, [&](uint32_t dw) { return scan.IsStart(dw); });
			static Common::OnceTable<16> told;
			if (const uint64_t hash = hanging != 0 ? OriginalHash(reinterpret_cast<uint64_t>(shader->code), original) : 0;
			    hanging != 0 && told.Note(hash) == Common::OnceTable<16>::Seen::New) {
				std::fprintf(stderr, "native shader: WARNING: shader %016llx keeps %u sample opcode(s) from 0xa8 up, which can hang the GPU (%s)\n",
				             static_cast<unsigned long long>(hash), hanging, why);
			}
		}
		// KYTY_NATIVE_GPU_DUMP_REFUSED=DIR (diagnostic): the refused shader's code as DIR/<address>-<type>.bin.
		if (static const char* dir = std::getenv("KYTY_NATIVE_GPU_DUMP_REFUSED"); dir != nullptr && dir[0] != '\0') {
			char path[512];
			std::snprintf(path, sizeof(path), "%s/%llx-%u.bin", dir,
			              static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(shader->code)), static_cast<unsigned>(shader->type));
			if (std::FILE* f = std::fopen(path, "wb"); f != nullptr) {
				std::fwrite(original.data(), 4, original.size(), f);
				std::fclose(f);
			}
		}
		return !other_patch;
	};
	if (scan.decode_error || scan.truncated || scan.Count(ScanKind::PcRelOutside) ||
	    scan.Count(ScanKind::IndirectBranch) || scan.Count(ScanKind::BranchOutOfRange) ||
	    scan.Count(ScanKind::OverlapDecode))
		return refuse("incomplete or non-local control flow");

	uint32_t   rsrc_offset = 0, wave = 64;
	const auto type = static_cast<Prospero::ShaderBinaryType>(shader->type);
	switch (type) {
		case Prospero::ShaderBinaryType::kCs:
			if (!shader->specials) return refuse("missing compute dispatch metadata");
			rsrc_offset = Pm4::COMPUTE_PGM_RSRC1;
			wave        = Pm4::ComputeWaveSize(shader->specials->dispatch_modifier);
			break;
		case Prospero::ShaderBinaryType::kPs: {
			rsrc_offset = Pm4::SPI_SHADER_PGM_RSRC1_PS;
			bool found  = false;
			for (uint32_t i = 0; shader->cx_registers && i < shader->num_cx_registers; ++i)
				if (shader->cx_registers[i].offset == Pm4::SPI_PS_IN_CONTROL) {
					wave  = (shader->cx_registers[i].value & 0x8000u) ? 32 : 64;
					found = true;
				}
			if (!found) return refuse("missing pixel wave-size metadata");
			break;
		}
		case Prospero::ShaderBinaryType::kGs:
		case Prospero::ShaderBinaryType::kHs:
			if (!shader->specials) return refuse("missing graphics wave-size metadata");
			rsrc_offset = type == Prospero::ShaderBinaryType::kGs ? Pm4::SPI_SHADER_PGM_RSRC1_GS
			                                                      : Pm4::SPI_SHADER_PGM_RSRC1_HS;
			wave        = (shader->specials->vgt_shader_stages_en.value &
			               (1u << (type == Prospero::ShaderBinaryType::kGs ? 22 : 21)))
			                  ? 32
			                  : 64;
			break;
		default: return refuse("split/fetch shader requires a whole-program patch");
	}
	ShaderRegister* resource = nullptr;
	for (uint32_t i = 0; shader->sh_registers && i < shader->num_sh_registers; ++i)
		if (shader->sh_registers[i].offset == rsrc_offset) resource = &shader->sh_registers[i];
	if (!resource) return refuse("missing VGPR resource register");
	// Appending private scratch VGPRs must not reuse shared VGPR indices.
	const uint32_t shared_offset =
	    type == Prospero::ShaderBinaryType::kCs ? Pm4::COMPUTE_PGM_RSRC3 : rsrc_offset + 1;
	const uint32_t shared_shift = type == Prospero::ShaderBinaryType::kCs ? 0 : 28;
	for (uint32_t i = 0; i < shader->num_sh_registers; ++i)
		if (needs_scratch && shader->sh_registers[i].offset == shared_offset &&
		    ((shader->sh_registers[i].value >> shared_shift) & 15u) != 0)
			return refuse("shared VGPR allocation requires whole-program register planning");
	const auto plan = PlanNativeVgprs(resource->value, wave, 0);
	if (!plan) return refuse("no free VGPRs");

	using Key = std::pair<uint64_t, uint32_t>;
	struct Allocation {
		uint64_t address;
		uint32_t size;
		uint32_t sites;
		uint32_t scratch;
	};
	// Never evict code while a submitted IB can still refer to it. Kernel/OS
	// process teardown owns these mappings; no static destructor unmaps them.
	static std::mutex                mutex;
	static std::multimap<Key, Allocation> cache;
	static uint64_t                  retained = 0;
	constexpr uint64_t               limit    = 128 * 1024 * 1024;
	std::lock_guard                  lock(mutex);
	{
		ShaderPatchResult patched;
		if (kinds != 0) {
			patched = PatchNativeInstructions(source, plan->original_count, kinds);
		} else {
			patched.code = source;
		}
		patched.patched_sites += sample_sites;
		if (log_success && sample_sites != 0)
			std::fprintf(stderr, "native shader: %u sample opcode(s) with the adjustment flag rewritten, %p\n", sample_sites,
			             const_cast<const void*>(shader->code));
		if (patched.unsupported_sites || patched.decode_error)
			return refuse("unsupported operand form, control flow or register allocation");
		if (!patched.patched_sites ||
		    !PlanNativeVgprs(resource->value, wave, patched.scratch_vgprs))
			return refuse("no replacement or insufficient private VGPRs");
		const uint64_t payload = uint64_t(patched.code.size()) * 4;
        uint64_t hash = 14695981039346656037ull;
        for(uint32_t w:patched.code) { hash ^= w; hash *= 1099511628211ull; }
        Key key{hash,patched.scratch_vgprs};
        const auto [first,last]=cache.equal_range(key);
        for(auto it=first;it!=last;++it) {
            const auto& entry=it->second;
            if(entry.size==payload && std::memcmp(reinterpret_cast<const void*>(entry.address),patched.code.data(),payload)==0) {
                NoteOriginal(entry.address, reinterpret_cast<uint64_t>(shader->code), original);
                shader->code=reinterpret_cast<const void*>(entry.address);
                if(patched_size) *patched_size=entry.size;
                resource->value=PlanNativeVgprs(resource->value,wave,entry.scratch)->resource1;
                return true;
            }
        }
        const uint64_t bytes=(payload+4095)&~uint64_t(4095);
		if (bytes > limit - retained)
			return refuse("shader cache budget exhausted");
		// The new VirtualMemory API only maps fixed addresses. Reserve a low, GPU-addressable
		// host VA without replacing another mapping; keep allocations until process teardown.
		// The 64 KiB stepping also prevents a failed attempt from reusing an old shader address.
		static std::atomic<uint64_t> next_shader_va {0x000000FF00000000ULL};
		constexpr uint64_t kVaFloor = 0x000000FC00000000ULL;
		const uint64_t step = (bytes + 65535) & ~uint64_t(65535);
		uint64_t address = 0;
		bool     in_arena = false;
		std::unique_lock arena_lock(g_arena_mutex);
		if (ShaderArena& arena = Arena(); arena.base != 0 && bytes <= arena.size - arena.used) {
			address    = arena.base + arena.used;
			arena.used += bytes;
			in_arena   = true;
			// Usage at each doubling from 1 MiB, so a session's log gives the arena size a title needs.
			if (const uint64_t before = arena.used - bytes; (arena.used >> 20u) != 0 && std::bit_width(arena.used >> 20u) != std::bit_width(before >> 20u)) {
				std::fprintf(stderr, "native shader: arena %llu of %llu MiB used, %zu patched shaders\n", static_cast<unsigned long long>(arena.used >> 20u),
				             static_cast<unsigned long long>(arena.size >> 20u), cache.size() + 1);
			}
			std::memcpy(reinterpret_cast<void*>(address), patched.code.data(), patched.code.size() * 4);
			std::atomic_thread_fence(std::memory_order_seq_cst);
		}
		if (!in_arena && Arena().base != 0) {
			static std::atomic<uint32_t> overflow {0};
			if (const uint32_t n = overflow.fetch_add(1) + 1; (n & (n - 1)) == 0) {
				std::fprintf(stderr, "native shader: ARENA FULL (%llu MiB): %u patched shader(s) get a mapping of their own, which a KFD queue's dispatch may not see yet; raise KYTY_NATIVE_GPU_SHADER_ARENA_MIB\n",
				             static_cast<unsigned long long>(Arena().size >> 20u), n);
			}
		}
		for (int attempt = 0; !in_arena && attempt < 256; ++attempt) {
			const uint64_t top = next_shader_va.fetch_sub(step, std::memory_order_relaxed);
			if (top < step || top - step < kVaFloor) break;
			const uint64_t candidate = top - step;
			if (Common::VirtualMemory::AllocFixed(candidate, bytes, Common::VirtualMemory::Mode::ReadWrite)) {
				address = candidate;
				break;
			}
		}
		if (!address) return refuse("host allocation failed");
		if (!in_arena) std::memcpy(reinterpret_cast<void*>(address), patched.code.data(), patched.code.size() * 4);
		if (!in_arena && (!Common::VirtualMemory::Protect(address, bytes, Common::VirtualMemory::Mode::Read) ||
		    !gem->BindExternal(address, bytes, false))) {
			gem->UnbindExternal(address, bytes);
			Common::VirtualMemory::Free(address, bytes);
			return refuse("GPU shader mapping failed");
		}
		const bool inlined = patched.inlined;
		auto it=cache.emplace(key,Allocation{address,static_cast<uint32_t>(payload),patched.patched_sites,patched.scratch_vgprs});
        retained += bytes;
        if(log_success && cache.size()%1000==0) std::fprintf(stderr,"NATIVE_SHADER_CACHE entries=%zu retained_MiB=%.2f\n",cache.size(),double(retained)/1048576.0);
		if (align_sites != 0) {
			static std::atomic<uint32_t> logged {0};
			if (logged.fetch_add(1) < 64)
				std::fprintf(stderr, "native shader: %u buffer atomic(s) get an aligned offset %s, type %u, wave%u, %p -> %p\n", align_sites,
				             inlined ? "in place" : "through stubs", static_cast<unsigned>(shader->type), wave,
				             const_cast<const void*>(shader->code), reinterpret_cast<void*>(address));
		}
		if (log_success) std::fprintf(stderr,
		             "native shader: lowered %u instruction site(s), wave%u, VGPRs %u -> "
		             "%u, %p -> %p\n",
		             patched.patched_sites, wave, plan->original_count,
		             plan->original_count + patched.scratch_vgprs,
		             const_cast<const void*>(shader->code), reinterpret_cast<void*>(address));
    NoteOriginal(it->second.address, reinterpret_cast<uint64_t>(shader->code), original);
    shader->code=reinterpret_cast<const void*>(it->second.address);
    if(patched_size) *patched_size=it->second.size;
    resource->value=PlanNativeVgprs(resource->value,wave,it->second.scratch)->resource1;
    }
#endif
	return true;
}
} // namespace Libs::Graphics::NativeGpu
