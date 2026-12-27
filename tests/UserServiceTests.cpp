#include "common/abi.h"
#include "common/emulatorConfig.h"
#include "common/logging/log.h"
#include "common/subsystems.h"
#include "common/threads.h"
#include "libs/errno.h"
#include "loader/symbolDatabase.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

namespace Libs {
void InitUserService_1(Loader::SymbolDatabase* symbols);
} // namespace Libs

namespace {

using namespace Libs::UserService;

class UserService: public testing::Test {
protected:
	void SetUp() override { Libs::InitUserService_1(&m_symbols); }

	template <typename F>
	F Find(const char* nid) {
		const auto* symbol = m_symbols.FindByNid(nid, Loader::SymbolType::Func);
		EXPECT_NE(symbol, nullptr);
		return reinterpret_cast<F>(symbol->vaddr);
	}

private:
	Loader::SymbolDatabase m_symbols;
};

TEST_F(UserService, TerminateIgnoresArguments) {
	const auto terminate = Find<int(KYTY_SYSV_ABI*)(int, int32_t*)>("bwFjS+bX9mA");

	EXPECT_EQ(terminate(Config::GetUserId(), nullptr), OK);
}

// A PS5's answers (13.60, a payload process: olegon85, AnyPS5 PR 25405; the second initialise also 12.40, obSCEne's log).
TEST_F(UserService, InitializeOnceWithAValidPriority) {
	const auto initialize  = Find<int(KYTY_SYSV_ABI*)(const int32_t*)>("j3YMu1MVNNo");
	const auto initialize2 = Find<int(KYTY_SYSV_ABI*)(int)>("az-0R6eviZ0");
	const auto terminate   = Find<int(KYTY_SYSV_ABI*)()>("bwFjS+bX9mA");

	EXPECT_EQ(terminate(), OK);
	EXPECT_EQ(initialize(nullptr), OK);
	EXPECT_EQ(initialize(nullptr), USER_SERVICE_ERROR_ALREADY_INITIALIZED);
	for (const int32_t priority: {256, 700, 767}) {
		EXPECT_EQ(initialize(&priority), USER_SERVICE_ERROR_ALREADY_INITIALIZED);
		EXPECT_EQ(initialize2(priority), USER_SERVICE_ERROR_ALREADY_INITIALIZED);
	}
	for (const int32_t priority: {0, 1, -1, 255, 768}) {
		EXPECT_EQ(initialize(&priority), USER_SERVICE_ERROR_INVALID_ARGUMENT);
		EXPECT_EQ(initialize2(priority), USER_SERVICE_ERROR_INVALID_ARGUMENT);
	}
	EXPECT_EQ(terminate(), OK);
	EXPECT_EQ(initialize2(700), OK);
	EXPECT_EQ(terminate(), OK);
}

// obSCEne's log of a PS5 (12.40). It ended the emulator.
TEST_F(UserService, NoEventRecordIsAnError) {
	const auto get_event = Find<int(KYTY_SYSV_ABI*)(void*)>("yH17Q6NWtVg");

	EXPECT_EQ(get_event(nullptr), USER_SERVICE_ERROR_INVALID_ARGUMENT);
}

TEST_F(UserService, NoOutputIsAnErrorNotTheEnd) {
	EXPECT_EQ(Find<int(KYTY_SYSV_ABI*)(int*)>("fPhymKNvK-A")(nullptr), USER_SERVICE_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(Find<int(KYTY_SYSV_ABI*)(int*)>("CdWp0oHWGr0")(nullptr), USER_SERVICE_ERROR_INVALID_ARGUMENT);
}

// obSCEne's log of a PS5 (12.40), asked with room for 17 bytes.
TEST_F(UserService, TheRestOfTheNameIsCleared) {
	const auto get_name = Find<int(KYTY_SYSV_ABI*)(int, char*, size_t)>("1xxcMiGu2fo");
	const auto length   = Config::GetUserName().size();
	ASSERT_LT(length, 17u);

	for (const size_t size: {length + 1, size_t {17}, size_t {32}}) {
		char name[40];
		std::memset(name, 0x5a, sizeof(name));
		ASSERT_EQ(get_name(Config::GetUserId(), name, size), OK);
		EXPECT_EQ(std::string(name), Config::GetUserName());
		for (size_t i = length; i < sizeof(name); i++) {
			EXPECT_EQ(name[i], i <= length || i < std::min<size_t>(size, 17) ? 0 : 0x5a) << size << " " << i;
		}
	}
}

TEST_F(UserService, NoParentalRestriction) {
	const auto get_age   = Find<int(KYTY_SYSV_ABI*)(int, uint32_t*)>("woNpu+45RLk");
	const auto get_focus = Find<int(KYTY_SYSV_ABI*)(int, int32_t*)>("O6IW1-Dwm-w");

	uint32_t age   = 0;
	int32_t  focus = -1;
	EXPECT_EQ(get_age(Config::GetUserId(), nullptr), USER_SERVICE_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(get_age(Config::GetUserId(), &age), OK);
	EXPECT_EQ(age, 0xffffffffu);
	EXPECT_EQ(get_focus(Config::GetUserId(), &focus), OK);
	EXPECT_EQ(focus, 1);
}

// Data collection: what the title's variable held before must not be taken for the user's consent.
TEST_F(UserService, DataCollectionIsNotAllowed) {
	const auto get_privacy = Find<int(KYTY_SYSV_ABI*)(int, int32_t*)>("D-CzAxQL0XI");

	int32_t allowed = 0x5a5a5a5a;
	EXPECT_EQ(get_privacy(Config::GetUserId(), &allowed), OK);
	EXPECT_EQ(allowed, 0);
	EXPECT_EQ(get_privacy(Config::GetUserId(), nullptr), USER_SERVICE_ERROR_INVALID_ARGUMENT);
	allowed = 1;
	EXPECT_EQ(get_privacy(-1, &allowed), USER_SERVICE_ERROR_NOT_LOGGED_IN);
	EXPECT_EQ(allowed, 0);
}

TEST_F(UserService, ForegroundUserIsThePrimaryUser) {
	const auto get_foreground_user = Find<int(KYTY_SYSV_ABI*)(int*)>("eNb53LQJmIM");

	int user_id = -1;
	EXPECT_EQ(get_foreground_user(nullptr), USER_SERVICE_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(get_foreground_user(&user_id), OK);
	EXPECT_EQ(user_id, Config::GetUserId());
}

TEST_F(UserService, UserIdListsHoldLoggedInUsersThenInvalidIds) {
	const auto get_login_users      = Find<int(KYTY_SYSV_ABI*)(int*)>("fPhymKNvK-A");
	const auto get_registered_users = Find<int(KYTY_SYSV_ABI*)(int*)>("5EiQCnL2G1Y");

	int login_users[4];
	int registered_users[20];
	std::memset(login_users, 0x7f, sizeof(login_users));
	std::memset(registered_users, 0x7f, sizeof(registered_users));
	EXPECT_EQ(get_registered_users(nullptr), USER_SERVICE_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(get_login_users(login_users), OK);
	EXPECT_EQ(get_registered_users(registered_users), OK);

	// Without connected controllers only the primary user is logged in.
	EXPECT_EQ(login_users[0], Config::GetUserId());
	EXPECT_EQ(registered_users[0], Config::GetUserId());
	for (int i = 1; i < 4; i++) {
		EXPECT_EQ(login_users[i], -1);
	}
	for (int i = 1; i < 20; i++) {
		EXPECT_EQ(registered_users[i], -1);
	}
}

} // namespace

int main(int argc, char** argv) {
	Common::InitializeThreads();
	Common::Subsystems subsystems;
	subsystems.Initialize<Config::Lifecycle>();
	subsystems.Initialize<Log::Lifecycle>();
	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
