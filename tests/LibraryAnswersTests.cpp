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
void InitSystemService_1(Loader::SymbolDatabase* symbols);
namespace LibNetCtl {
void InitNet_1_NetCtl(Loader::SymbolDatabase* symbols);
} // namespace LibNetCtl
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

// A PS5 (11.60, 12.40): a record of another size is refused and left alone. It ended the emulator.
TEST_F(LibraryAnswers, NatInfoOfAnotherSize) {
	Libs::LibNetCtl::InitNet_1_NetCtl(&m_symbols);
	const auto get_nat_info = Find<int(KYTY_SYSV_ABI*)(uint32_t*)>("JO4yuTuMoKI");

	EXPECT_EQ(get_nat_info(nullptr), static_cast<int>(0x80412107u));
	for (const uint32_t size: {0u, 4u, 12u, 20u}) {
		std::array<uint32_t, 8> info;
		info.fill(0xcccccccc);
		info[0]              = size;
		const auto untouched = info;
		EXPECT_EQ(get_nat_info(info.data()), static_cast<int>(0x80412111u));
		EXPECT_EQ(info, untouched);
	}
	std::array<uint32_t, 4> info {16};
	EXPECT_EQ(get_nat_info(info.data()), OK);
}

// A PS5 (11.60, a payload process: xXPBSXx, AnyPS5 PR 16546).
TEST_F(LibraryAnswers, PlayerDialogParameter) {
	Libs::InitSystemService_1(&m_symbols);
	const auto initialize = Find<void(KYTY_SYSV_ABI*)(void*)>("m5CYKX20wfg");

	std::array<uint32_t, 20> param;
	param.fill(0xaaaaaaaa);
	initialize(param.data());
	EXPECT_EQ(param[0], 0x40u);
	EXPECT_EQ(param[3], 0xffffffffu);
	for (size_t i = 1; i < 16; i++) {
		if (i != 3) {
			EXPECT_EQ(param[i], 0u) << i;
		}
	}
	EXPECT_EQ(param[16], 0xaaaaaaaau);
	initialize(nullptr);
}

// A PS5 (13.40 inside a retail title: frankea, AnyPS5 PR 10077; 12.40 agrees on 1000 and 1001: obSCEne's log): an unknown id is an error and writes nothing.
TEST_F(LibraryAnswers, SystemParameters) {
	Libs::InitSystemService_1(&m_symbols);
	const auto get_int = Find<int(KYTY_SYSV_ABI*)(int, int*)>("fZo48un7LK4");

	for (const int id: {1, 2, 3, 4, 5, 100, 208, 300, 400}) {
		int value = 0x5a5a5a5a;
		EXPECT_EQ(get_int(id, &value), OK) << id;
		EXPECT_NE(value, 0x5a5a5a5a) << id;
	}
	int value = 0;
	EXPECT_EQ(get_int(210, &value), OK);
	EXPECT_EQ(value, 71);
	value = 0x5a5a5a5a;
	for (const int id: {0, 6, 7, 8, 112, 199, 214, 401, 999, 1000, 1001, 2048}) {
		EXPECT_EQ(get_int(id, &value), Libs::SystemService::SYSTEM_SERVICE_ERROR_PARAMETER) << id;
	}
	EXPECT_EQ(value, 0x5a5a5a5a);
	EXPECT_EQ(get_int(100, nullptr), Libs::SystemService::SYSTEM_SERVICE_ERROR_PARAMETER);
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
