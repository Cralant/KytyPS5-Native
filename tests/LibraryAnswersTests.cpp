#include "common/abi.h"
#include "common/emulatorConfig.h"
#include "common/logging/log.h"
#include "common/subsystems.h"
#include "common/threads.h"
#include "libs/controller.h"
#include "libs/errno.h"
#include "loader/symbolDatabase.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>

// Answers of the system libraries that are known from a console or from titles' own code, asked for through the exports.

namespace Libs {
void InitPad_1(Loader::SymbolDatabase* symbols);
} // namespace Libs

namespace {

class LibraryAnswers: public testing::Test {
protected:
	template <typename F>
	F Find(const char* nid) {
		const auto* symbol = m_symbols.FindByNid(nid, Loader::SymbolType::Func);
		EXPECT_NE(symbol, nullptr) << nid;
		return symbol != nullptr ? reinterpret_cast<F>(symbol->vaddr) : nullptr;
	}

	Loader::SymbolDatabase m_symbols;
};

// A PS5 (13.59) refuses this for a DualSense opened the normal way.
TEST_F(LibraryAnswers, ExtControllerInformationIsNotForANormalController) {
	Libs::InitPad_1(&m_symbols);
	const auto init = Find<int(KYTY_SYSV_ABI*)()>("hv1luiJrqQM");
	const auto open = Find<int(KYTY_SYSV_ABI*)(int, int, int, const void*)>("xk0AcarP3V4");
	const auto ext  = Find<int(KYTY_SYSV_ABI*)(int, void*)>("hGbf2QTBmqc");

	std::array<uint8_t, 64> info;
	info.fill(0xcc);
	const auto untouched = info;
	ASSERT_EQ(init(), OK);
	const int handle = open(Config::GetUserId(), 0, 0, nullptr);
	ASSERT_GT(handle, 0);
	EXPECT_EQ(ext(handle, info.data()), static_cast<int>(0x80920101u));
	EXPECT_EQ(info, untouched);
	EXPECT_EQ(ext(0x7fffffff, info.data()), Libs::Controller::PAD_ERROR_INVALID_HANDLE);
}

} // namespace

int main(int argc, char** argv) {
	Common::InitializeThreads();
	Common::Subsystems subsystems;
	subsystems.Initialize<Config::Lifecycle>();
	Config::ConfigOptions options;
	options.printf_direction = Config::LogDirection::Silent;
	Config::Load(options);
	subsystems.Initialize<Log::Lifecycle>();
	subsystems.Initialize<Libs::Controller::Lifecycle>();
	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
