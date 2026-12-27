#include "graphics/native_gpu/nativeOnly.h"

#include "common/logging/log.h"
#include "graphics/native_gpu/renderNode.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

namespace Libs::Graphics::NativeGpu {

bool NativeOnly() {
	static const bool only = [] {
		const auto on = [](const char* name) {
			const char* v = std::getenv(name);
			return v != nullptr && v[0] != '\0' && v[0] != '0';
		};
		const char* off  = std::getenv("KYTY_NATIVE_GPU"); // =0 beside a KYTY_NATIVE_GPU_PRIMARY=1 set by a launcher
		const char* hang = std::getenv("KYTY_NATIVE_GPU_ON_HANG");
		return on("KYTY_NATIVE_GPU_PRIMARY") && !(off != nullptr && off[0] == '0') && !on("KYTY_NATIVE_GPU_VULKAN_FALLBACK") &&
		       !(hang != nullptr && std::strcmp(hang, "disable") == 0);
	}();
	return only;
}

void WriteEndNotice(const std::string& title, const std::string& text, const std::string& note) {
	const char* path = std::getenv("KYTY_END_NOTICE");
	if (path == nullptr || path[0] == '\0') {
		return;
	}
	if (std::FILE* f = std::fopen(path, "we"); f != nullptr) {
		std::fprintf(f, "title=%s\nstate=ended\ntext=%s\nnote=%s\n", title.c_str(), text.c_str(), note.c_str());
		std::fclose(f);
	}
}

void EndWithReason(int code, const std::string& title, const std::string& text, const std::string& note) {
	std::fprintf(stderr, "native GPU: %s: %s. %s (exit %d)\n", title.c_str(), text.c_str(), note.c_str(), code);
	WriteEndNotice(title, text, note);
	Log::Flush();
	std::fflush(stderr);
	std::fflush(stdout);
	::_exit(code);
}

void EndNativeStart(const std::string& why) {
	const std::string& node = RenderNode();
	const int          err  = ::access(node.c_str(), R_OK | W_OK) == 0 ? 0 : errno;
	EndWithReason(kExitNativeStart, "Native GPU mode could not start", err != 0 ? "no access to " + node + ": " + std::strerror(err) : why,
	              err == EACCES ? "Add your user to the group that owns it (usually render), then log in again."
	                            : "The log has the details.");
}

} // namespace Libs::Graphics::NativeGpu
