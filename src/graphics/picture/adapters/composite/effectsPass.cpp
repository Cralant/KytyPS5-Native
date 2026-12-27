#include "graphics/picture/adapters/composite/effectsPass.h"

#if defined(__linux__)
#include <algorithm>
#include <cmath>

#include "graphics/picture/gpu/controlLayout.h"
#include "graphics/picture/gpu/emit.h"
#include "graphics/picture/gpu/guestRead.h"

namespace Picture::Adapters::Composite {

bool EffectsPassShader::Is(uint64_t shader, const Facts::EffectsPass& pass) {
	if (pass.shader == 0 || shader == 0) return false;
	return is_pass_.Of(shader, [&pass](uint64_t, uint64_t hash) { return hash == pass.shader; }).value_or(false);
}

RawScene RawSceneOf(const CapturedFrame& taa, const Planes& upscaler) {
	const auto &raw = taa.res[kColor], &made = taa.res[kOutput];
	if (!raw.present || !made.present || Gpu::SizeOf(raw.t) != Gpu::SizeOf(made.t)) return RawScene::None;
	if (taa.n.output_scale == 1.0f && raw.t.Format() == made.t.Format()) return RawScene::AsItIs;
	const auto& own = upscaler[kColor];
	const bool  fits = Size {own.w, own.h} == Gpu::SizeOf(made.t) && own.format == static_cast<uint32_t>(made.t.Format()) && Gpu::CopyFor(own.format) == Gpu::ProgramId::Copy4;
	return fits && std::isfinite(taa.n.output_scale) && taa.n.output_scale > 0.0f ? RawScene::Exposed : RawScene::None;
}

namespace {
constexpr uint32_t kRootAt = Facts::EffectsPass::kMostTable - Facts::EffectsPass::kMostRoot; // in Kyty's copy

template <size_t N>
bool ReadWords(const uint32_t* address, std::array<uint32_t, N>* to, uint32_t bytes) {
	const uint64_t at = (static_cast<uint64_t>(address[0]) | static_cast<uint64_t>(address[1]) << 32u) & 0xffffffffffffull;
	return at >= 0x10000 && Gpu::TryRead(at, to->data(), bytes) == bytes;
}
} // namespace

std::optional<EffectsTable> ReadEffectsTable(const uint32_t* ud, uint32_t have, const Facts::EffectsPass& pass) {
	if ((have >> pass.user_data & 3u) != 3u) return std::nullopt;
	const uint32_t* address = ud + pass.user_data;
	EffectsTable    table;
	if (pass.root_bytes != 0) {
		if (!ReadWords(address, &table.root, pass.root_bytes)) return std::nullopt;
		address = table.root.data() + pass.pointer / 4u;
	}
	if (!ReadWords(address, &table.words, pass.bytes)) return std::nullopt;
	std::copy_n(table.words.begin() + pass.scene / 4u, 8, table.scene.fields);
	return table;
}

uint64_t WriteEffectsTable(const Gpu::ControlPage& page, uint32_t slot, const EffectsTable& table, const Facts::EffectsPass& pass, const Gpu::Texture& scene) {
	static_assert(Facts::EffectsPass::kMostTable == Gpu::Get(Gpu::SetId::Effects).stride);
	const Gpu::TableRef to {Gpu::SetId::Effects, slot}, root {Gpu::SetId::Effects, slot, kRootAt};
	auto* const         words = page.Table(to);
	std::copy_n(table.words.begin(), pass.bytes / 4u, words);
	std::copy_n(scene.fields, 8, words + pass.scene / 4u);
	if (pass.root_bytes == 0) return page.TableVa(to);
	auto* const pointers = page.Table(root);
	std::copy_n(table.root.begin(), pass.root_bytes / 4u, pointers);
	pointers[pass.pointer / 4u]      = static_cast<uint32_t>(page.TableVa(to));
	pointers[pass.pointer / 4u + 1u] = static_cast<uint32_t>(page.TableVa(to) >> 32u);
	return page.TableVa(root);
}

} // namespace Picture::Adapters::Composite
#endif
