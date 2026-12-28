#include "graphics/presentation/menuEveryGame.h"
#include "graphics/presentation/menuPause.h"

#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>

namespace EG = Libs::Graphics::MenuEveryGame;

static std::string Slurp(const std::filesystem::path& p) {
	std::ifstream     in(p);
	std::stringstream s;
	s << in.rdbuf();
	return s.str();
}

TEST(MenuEveryGame, FileIsEnvDefaultAboveTheMenuFolder) {
	EXPECT_EQ(EG::FileFor("/c/KytyPS5-Native/menu/PPSA00001"), std::filesystem::path("/c/KytyPS5-Native/env-default"));
	EXPECT_TRUE(EG::FileFor(nullptr).empty());
	EXPECT_TRUE(EG::FileFor("").empty());
	EXPECT_TRUE(EG::FileFor("/c/KytyPS5-Native/other/PPSA00001").empty());
}

TEST(MenuEveryGame, LineSets) {
	EXPECT_TRUE(EG::LineSets("KYTY_MENU_PAUSE=1", "KYTY_MENU_PAUSE"));
	EXPECT_TRUE(EG::LineSets("  KYTY_MENU_PAUSE = 0  # note", "KYTY_MENU_PAUSE"));
	EXPECT_FALSE(EG::LineSets("# KYTY_MENU_PAUSE=1", "KYTY_MENU_PAUSE"));
	EXPECT_FALSE(EG::LineSets("KYTY_MENU_PAUSE_X=1", "KYTY_MENU_PAUSE"));
	EXPECT_FALSE(EG::LineSets("KYTY_MENU_PAUSE", "KYTY_MENU_PAUSE"));
	EXPECT_FALSE(EG::LineSets("", "KYTY_MENU_PAUSE"));
}

TEST(MenuEveryGame, SetKeepsOtherLines) {
	const auto root = std::filesystem::temp_directory_path() / ("kyty-everygame-" + std::to_string(::getpid()));
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(root / "menu");
	const auto file = EG::FileFor((root / "menu" / "PPSA00001").c_str());
	ASSERT_TRUE(EG::Set(file, "KYTY_MENU_PAUSE", true, false)); // no file yet
	EXPECT_EQ(Slurp(file), "KYTY_MENU_PAUSE=1\n");
	{
		std::ofstream out(file);
		out << "# a note\nKYTY_OTHER=3\nKYTY_MENU_PAUSE=0\n\nKYTY_AUDIO_HEADPHONES=1\n";
	}
	ASSERT_TRUE(EG::Set(file, "KYTY_MENU_PAUSE", true, false));
	EXPECT_EQ(Slurp(file), "# a note\nKYTY_OTHER=3\n\nKYTY_AUDIO_HEADPHONES=1\nKYTY_MENU_PAUSE=1\n");
	ASSERT_TRUE(EG::Set(file, "KYTY_AUDIO_HEADPHONES", false, false));
	EXPECT_EQ(Slurp(file), "# a note\nKYTY_OTHER=3\n\nKYTY_MENU_PAUSE=1\n");
	ASSERT_TRUE(EG::Set(file, "KYTY_MENU_PAUSE", false, false));
	EXPECT_EQ(Slurp(file), "# a note\nKYTY_OTHER=3\n\n");
	// A row that is on by default: off is written, on takes the line out (also an old NAME=1).
	ASSERT_TRUE(EG::Set(file, "KYTY_MENU_PAUSE", false, true));
	EXPECT_EQ(Slurp(file), "# a note\nKYTY_OTHER=3\n\nKYTY_MENU_PAUSE=0\n");
	ASSERT_TRUE(EG::Set(file, "KYTY_MENU_PAUSE", true, true));
	EXPECT_EQ(Slurp(file), "# a note\nKYTY_OTHER=3\n\n");
	EXPECT_FALSE(EG::Set({}, "KYTY_MENU_PAUSE", true, false));
	std::filesystem::remove_all(root);
}

TEST(MenuPause, OnUnlessZero) {
	namespace MP = Libs::Graphics::MenuPause;
	const auto with = [](const char* v) {
		if (v != nullptr) ::setenv("KYTY_MENU_PAUSE", v, 1);
		else ::unsetenv("KYTY_MENU_PAUSE");
		MP::g_on.store(-1); // (read again)
		return MP::On();
	};
	EXPECT_TRUE(with(nullptr));
	EXPECT_TRUE(with(""));
	EXPECT_TRUE(with("1"));
	EXPECT_FALSE(with("0"));
	MP::Set(true);
	EXPECT_TRUE(MP::On());
	(void)with(nullptr);
}

TEST(MenuEveryGame, Overridden) {
	EXPECT_TRUE(EG::Overridden("KYTY_MENU_PAUSE", "KYTY_MENU_PAUSE"));
	EXPECT_TRUE(EG::Overridden("KYTY_AUDIO_HEADPHONES,KYTY_MENU_PAUSE", "KYTY_MENU_PAUSE"));
	EXPECT_FALSE(EG::Overridden("KYTY_AUDIO_HEADPHONES", "KYTY_MENU_PAUSE"));
	EXPECT_FALSE(EG::Overridden("KYTY_MENU_PAUSE_X", "KYTY_MENU_PAUSE"));
	EXPECT_FALSE(EG::Overridden("", "KYTY_MENU_PAUSE"));
	EXPECT_FALSE(EG::Overridden(nullptr, "KYTY_MENU_PAUSE"));
}

int main(int argc, char** argv) {
	::testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
