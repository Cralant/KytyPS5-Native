#include "common/abi.h"
#include "common/assert.h"
#include "common/common.h"
#include "common/logging/log.h"
#include "common/stringUtils.h"
#include "kernel/consoleRules.h"
#include "kernel/module.h"
#include "libs/libs.h"
#include "loader/symbolDatabase.h"

#include <algorithm>
#include <array>
#include <mutex>
#include <unordered_map>

namespace Libs {

LIB_VERSION("Sysmodule", 1, "Sysmodule", 1, 1);

namespace LibKernel {
struct ModuleInfoForUnwind;
int KYTY_SYSV_ABI KernelGetModuleInfoForUnwind(uint64_t addr, int flags, ModuleInfoForUnwind* info);
} // namespace LibKernel

namespace Sysmodule {

constexpr int SYSMODULE_ERROR_INVALID_ID = static_cast<int>(0x805a1000u);
constexpr int SYSMODULE_ERROR_UNLOADED   = static_cast<int>(0x805a1001u);
constexpr int SYSMODULE_ERROR_FATAL      = static_cast<int>(0x805a10ffu);

// What is known about the module numbers. Both lists are sorted.

// Refused by a PS5 (12.40, obSCEne's logs).
constexpr uint16_t REFUSED_IDS[] = {
	0x0000, 0x0008, 0x000e, 0x000f, 0x0010, 0x0015, 0x0016, 0x001d, 0x0024, 0x0027, 0x0033, 0x003b, 0x004c,
	0x005e, 0x005f, 0x0073, 0x0080, 0x0097, 0x0108, 0x011b, 0x7fff,
};

// Known to a PS5 Pro (11.60, our own probe asked sceSysmoduleIsLoaded for 0 to 0x1ff). Every number the PS5 above loaded and every one
// the titles that were read pass is among them. 0x011b is left out: the Pro knows it, the PS5 refused to load it (G418).
constexpr uint16_t KNOWN_IDS[] = {
	0x0005, 0x0006, 0x0007, 0x000b, 0x0017, 0x0019, 0x001a, 0x001b, 0x001c, 0x001e, 0x0021, 0x002c, 0x0038,
	0x0081, 0x0083, 0x0084, 0x0085, 0x0088, 0x008a, 0x008b, 0x008c, 0x008d, 0x0095, 0x0096, 0x0098, 0x0099,
	0x009a, 0x009b, 0x009c, 0x009d, 0x009f, 0x00a0, 0x00a4, 0x00a5, 0x00a6, 0x00a7, 0x00a8, 0x00a9, 0x00ab,
	0x00ac, 0x00ad, 0x00ae, 0x00b4, 0x00b6, 0x00b7, 0x00b9, 0x00ba, 0x00bc, 0x00bd, 0x00be, 0x00c0, 0x00c1,
	0x00c2, 0x00c4, 0x00c6, 0x00c7, 0x00c8, 0x00c9, 0x00cc, 0x00cd, 0x00ce, 0x00cf, 0x00d0, 0x00d1, 0x00d2,
	0x00d3, 0x00d4, 0x00d5, 0x00d6, 0x00d8, 0x00da, 0x00de, 0x00e1, 0x00e2, 0x00e3, 0x00e4, 0x00e5, 0x00e7,
	0x00e9, 0x00ee, 0x00ef, 0x00f0, 0x00f1, 0x00fa, 0x00fb, 0x00fe, 0x00ff, 0x0103, 0x0104, 0x0105, 0x0106,
	0x0107, 0x010a, 0x010b, 0x010c, 0x010d, 0x010e, 0x010f, 0x0110, 0x0111, 0x0112, 0x0113, 0x0114, 0x0115,
	0x0116, 0x0117, 0x011a, 0x011c, 0x011d, 0x011e, 0x011f, 0x0120, 0x0121, 0x0122, 0x0123, 0x0124, 0x0125,
	0x0126, 0x0127, 0x0128, 0x0129, 0x012a, 0x012b, 0x012c, 0x012d, 0x012e, 0x012f, 0x0130, 0x0132, 0x0133,
	0x0134, 0x0135, 0x0136, 0x0137, 0x0138, 0x0139, 0x013a, 0x013b, 0x013c, 0x013d,
};
static_assert(std::ranges::is_sorted(REFUSED_IDS) && std::ranges::is_sorted(KNOWN_IDS));

// The first few numbers that are in neither list, each once.
static void NoteUnknownId(uint16_t id, bool refused) {
	static std::mutex               mutex;
	static std::array<uint16_t, 16> noted {};
	static size_t                   count = 0;

	std::scoped_lock lock(mutex);
	const auto       end = noted.begin() + static_cast<ptrdiff_t>(count);
	if (count == noted.size() || std::find(noted.begin(), end, id) != end) {
		return;
	}
	noted[count++] = id;
	Log::WriteToConsoleAndLog(fmt::format("sysmodule: 0x{:04x} is {}: a PS5 Pro 11.60 does not know it\n", id, refused ? "refused" : "accepted"));
}

// For the calls a title makes with a number of its own; the internal calls have other numbers.
static bool IsRefusedId(uint16_t id) {
	if (std::ranges::binary_search(REFUSED_IDS, id)) {
		return true;
	}
	if (std::ranges::binary_search(KNOWN_IDS, id)) {
		return false;
	}
	// Refused only with KYTY_KERNEL_CONSOLE_RULES=1: a base PS5 or a newer system may know more numbers than the Pro that was asked.
	NoteUnknownId(id, LibKernel::ConsoleRulesOn());
	return LibKernel::ConsoleRulesOn();
}

static constexpr struct NativeModule {
	uint16_t    id;
	const char* path;
} g_native_modules[] = {{0x0115, "/app0/sce_module/libSceNpCppWebApi.prx"}};

struct Module {
	uint32_t                references = 0;
	LibKernel::KernelModule handle     = -1;
};

static std::mutex                          g_module_mutex;
static std::unordered_map<uint16_t, Module> g_modules;

static int LoadModule(uint16_t id) {
	std::scoped_lock lock(g_module_mutex);
	if (const auto module = g_modules.find(id); module != g_modules.end()) {
		++module->second.references;
		return 0;
	}

	LibKernel::KernelModule handle = -1;
	for (const auto& module: g_native_modules) {
		if (module.id != id) continue;
		handle = LibKernel::KernelLoadStartModule(module.path, 0, nullptr, 0, nullptr, nullptr);
		if (handle < 0) {
			return handle;
		}
		break;
	}
	g_modules.emplace(id, Module {1, handle});
	return 0;
}

static KYTY_SYSV_ABI int SysmoduleGetModuleInfoForUnwind(uint64_t addr, int flags,
                                                         LibKernel::ModuleInfoForUnwind* info) {
	return LibKernel::KernelGetModuleInfoForUnwind(addr, flags, info);
}

static KYTY_SYSV_ABI int SysmoduleLoadModule(uint16_t id) {
	PRINT_NAME();

	LOGF("\t id = %d\n", static_cast<int>(id));

	return IsRefusedId(id) ? SYSMODULE_ERROR_INVALID_ID : LoadModule(id);
}

static KYTY_SYSV_ABI int SysmoduleUnloadModule(uint16_t id) {
	PRINT_NAME();

	LOGF("\t id = %d\n", static_cast<int>(id));

	if (IsRefusedId(id)) {
		return SYSMODULE_ERROR_INVALID_ID;
	}
	std::scoped_lock lock(g_module_mutex);
	const auto       module = g_modules.find(id);
	if (module == g_modules.end()) {
		return SYSMODULE_ERROR_UNLOADED;
	}
	if (module->second.references == 1) {
		if (module->second.handle >= 0 &&
		    LibKernel::KernelStopUnloadModule(module->second.handle, 0, nullptr, 0, nullptr,
		                                     nullptr) < 0) {
			return SYSMODULE_ERROR_FATAL;
		}
		g_modules.erase(id);
	} else {
		--module->second.references;
	}
	return 0;
}

static KYTY_SYSV_ABI int SysmoduleLoadModuleInternalWithArg(uint16_t id, int arg1, int arg2,
                                                            int arg3, int* ret) {
	PRINT_NAME();

	LOGF("\t id = %d\n", static_cast<int>(id));

	EXIT_IF(arg1 != 0);
	EXIT_IF(arg2 != 0);
	EXIT_IF(arg3 != 0);
	EXIT_IF(ret == nullptr);

	*ret = LoadModule(id);
	return *ret;
}

static KYTY_SYSV_ABI int SysmoduleIsLoaded(uint16_t id) {
	PRINT_NAME();

	LOGF("\t id = %d\n", static_cast<int>(id));

	if (IsRefusedId(id)) {
		return SYSMODULE_ERROR_INVALID_ID;
	}
	std::scoped_lock lock(g_module_mutex);
	return g_modules.contains(id) ? 0 : SYSMODULE_ERROR_UNLOADED;
}

} // namespace Sysmodule

LIB_DEFINE(InitSysmodule_1) {
	LIB_FUNC("4fU5yvOkVG4", Sysmodule::SysmoduleGetModuleInfoForUnwind);
	LIB_FUNC("eR2bZFAAU0Q", Sysmodule::SysmoduleUnloadModule);
	LIB_FUNC("hHrGoGoNf+s", Sysmodule::SysmoduleLoadModuleInternalWithArg);
	LIB_FUNC("g8cM39EUZ6o", Sysmodule::SysmoduleLoadModule);
	LIB_FUNC("fMP5NHUOaMk", Sysmodule::SysmoduleIsLoaded);
}

} // namespace Libs
