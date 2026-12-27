// The render node of the PS5's APU (renderNode.h): found by its PCI ids wherever it is, renderD128 without one.
#include "graphics/native_gpu/renderNode.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

using namespace Libs::Graphics::NativeGpu;

namespace {

int g_failures = 0;

void Check(const char* name, const std::string& got, const std::string& want) {
	const bool ok = got == want;
	std::printf("%s %s: %s\n", ok ? "ok  " : "FAIL", name, got.c_str());
	g_failures += ok ? 0 : 1;
}

struct FakeDrm {
	std::filesystem::path root = std::filesystem::temp_directory_path() / ("kyty-render-node-" + std::to_string(::getpid()));
	FakeDrm() { std::filesystem::create_directories(root); }
	~FakeDrm() { std::filesystem::remove_all(root); }
	void Add(int minor, const char* vendor, const char* device) const {
		const auto dir = root / ("renderD" + std::to_string(minor)) / "device";
		std::filesystem::create_directories(dir);
		std::ofstream(dir / "vendor") << vendor << "\n";
		std::ofstream(dir / "device") << device << "\n";
	}
};

} // namespace

int main() {
	const FakeDrm drm;
	Check("no node at all", FindRenderNode(drm.root), "/dev/dri/renderD128");
	drm.Add(128, "0x10de", "0x2684");
	Check("another vendor's GPU only", FindRenderNode(drm.root), "/dev/dri/renderD128");
	std::filesystem::create_directories(drm.root / "renderD129"); // a virtual device: no PCI ids
	drm.Add(130, "0x1002", "0x744c");
	Check("another AMD GPU is not the APU", FindRenderNode(drm.root), "/dev/dri/renderD128");
	drm.Add(131, "0x1002", "0x13fe");
	Check("BC-250 behind them", FindRenderNode(drm.root), "/dev/dri/renderD131");
	drm.Add(128, "0x1002", "0x13da");
	Check("PS5 under Linux, first node", FindRenderNode(drm.root), "/dev/dri/renderD128");
	drm.Add(128, "0x1002", "0x13fc");
	Check("the other PS5 id", FindRenderNode(drm.root), "/dev/dri/renderD128");
	drm.Add(128, "0x8086", "0x13fe");
	Check("the device id of another vendor", FindRenderNode(drm.root), "/dev/dri/renderD131");
	return g_failures == 0 ? 0 : 1;
}
