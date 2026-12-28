#include "graphics/presentation/menuVr.h"

#include <gtest/gtest.h>

#include <fstream>
#include <unistd.h>

namespace MV = Libs::Graphics::MenuVr;

namespace {
std::filesystem::path TempRoot() {
	auto p = std::filesystem::temp_directory_path() / ("kyty-menuvr-" + std::to_string(::getpid()));
	std::filesystem::remove_all(p);
	std::filesystem::create_directories(p / "menu");
	return p;
}
} // namespace

TEST(MenuVr, FileIsBesideTheMenuFolder) {
	EXPECT_EQ(MV::FileFor("/c/KytyPS5-Native/menu/PPSA00001"), std::filesystem::path("/c/KytyPS5-Native/vr/PPSA00001"));
	EXPECT_TRUE(MV::FileFor(nullptr).empty());
	EXPECT_TRUE(MV::FileFor("").empty());
	EXPECT_TRUE(MV::FileFor("/c/KytyPS5-Native/menu/").empty());
	EXPECT_TRUE(MV::FileFor("/c/KytyPS5-Native/other/PPSA00001").empty());
}

TEST(MenuVr, OffStaysAChoice) {
	const auto root = TempRoot();
	const auto file = MV::FileFor((root / "menu" / "PPSA00001").c_str());
	const auto line = [&file] {
		std::ifstream in(file);
		std::string   l;
		std::getline(in, l);
		return l;
	};
	EXPECT_EQ(MV::Read(file), MV::Choice::None);
	ASSERT_TRUE(MV::Write(file, true));
	EXPECT_EQ(MV::Read(file), MV::Choice::Automatic);
	EXPECT_EQ(line(), "automatic");
	ASSERT_TRUE(MV::Write(file, false));
	EXPECT_EQ(MV::Read(file), MV::Choice::Off);
	EXPECT_EQ(line(), "off");
	EXPECT_FALSE(std::filesystem::exists(file.string() + ".tmp"));
	std::filesystem::remove_all(root);
}

// What the menu marks and Restart game counts. The Decky plugin writes the same file while the game runs, also before the
// menu has looked at it.
TEST(MenuVr, ChangesAreAgainstWhatTheStartWasGiven) {
	const auto root    = TempRoot();
	const auto file    = MV::FileFor((root / "menu" / "PPSA00001").c_str());
	const auto changed = [&file](const char* setting) { return MV::ChangesNextStart(MV::Read(file), MV::StartedAutomatic(setting)); };
	EXPECT_FALSE(changed(nullptr)); // no file: as off
	std::filesystem::create_directories(file.parent_path());
	for (const char* word: {"automatic\n", "on\n"}) { // (as the plugin does, and as it did)
		std::ofstream(file) << word;
		EXPECT_TRUE(changed(nullptr));
		EXPECT_TRUE(changed(""));
		EXPECT_FALSE(changed("automatic"));
	}
	std::ofstream(file) << "off\n";
	EXPECT_FALSE(changed(nullptr));
	EXPECT_TRUE(changed("automatic"));
	std::filesystem::remove_all(root);
}

TEST(MenuVr, AnotherWordIsNoChoice) {
	const auto root = TempRoot();
	const auto file = MV::FileFor((root / "menu" / "PPSA00001").c_str());
	std::filesystem::create_directories(file.parent_path());
	for (const char* word: {"", "1\n", "On\n", "onward\n", "Automatic\n", "automatically\n"}) {
		std::ofstream(file) << word;
		EXPECT_EQ(MV::Read(file), MV::Choice::None) << word;
	}
	for (const char* word: {"on  \r\n", "automatic \r\n", "automatic"}) {
		std::ofstream(file) << word;
		EXPECT_EQ(MV::Read(file), MV::Choice::Automatic) << word;
	}
	std::filesystem::remove_all(root);
}

TEST(MenuVr, AFileThatCannotBeWrittenIsSaid) {
	const auto root = TempRoot();
	std::ofstream(root / "vr") << "a file where the folder belongs";
	EXPECT_FALSE(MV::Write(MV::FileFor((root / "menu" / "PPSA00001").c_str()), true));
	EXPECT_FALSE(MV::Write({}, true));
	std::filesystem::remove_all(root);
}

int main(int argc, char** argv) {
	::testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
