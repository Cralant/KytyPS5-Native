#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_MENUVR_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_MENUVR_H_

#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

// The Home menu's "VR headset" row (Console tab): whether this game finds a headset, kept in the same file the run
// script reads and the Decky plugin writes, ~/.config/KytyPS5-Native/vr/<title id> (one line, automatic or off; "on" is
// what automatic was called before). The file is found from the menu file's path (KYTY_MENU_SETTINGS =
// .../menu/<title id>). In a game that was started with VR the row plugs the headset in and out as well. Header only, no
// emulator state: tested alone.
namespace Libs::Graphics::MenuVr {

enum class Choice { None, Off, Automatic }; // None: no file, or a word that is neither.

// Without a choice a title that supports VR (loader/vrSupport.h) is on Automatic, any other on Off.
[[nodiscard]] inline bool IsAutomatic(Choice choice, bool supports_vr) {
	return choice == Choice::Automatic || (choice == Choice::None && supports_vr);
}

[[nodiscard]] inline Choice FromWord(std::string_view word) {
	return word == "automatic" || word == "on" ? Choice::Automatic : word == "off" ? Choice::Off : Choice::None;
}

// The game's file for a menu file path; empty when the path is not .../menu/<title id>.
[[nodiscard]] inline std::filesystem::path FileFor(const char* menu_settings) {
	if (menu_settings == nullptr || menu_settings[0] == '\0') return {};
	const std::filesystem::path menu(menu_settings);
	if (!menu.has_filename() || menu.parent_path().filename() != "menu") return {};
	return menu.parent_path().parent_path() / "vr" / menu.filename();
}

[[nodiscard]] inline Choice Read(const std::filesystem::path& file) {
	if (file.empty()) return Choice::None;
	std::FILE* f = std::fopen(file.c_str(), "r");
	if (f == nullptr) return Choice::None;
	char   line[16] {};
	size_t n = std::fread(line, 1, sizeof(line) - 1, f);
	std::fclose(f);
	const std::string_view word(line, n);
	return FromWord(word.substr(0, word.find_first_of(" \t\r\n")));
}

// What this start was given: KYTY_VR_SETTING, the run script's. Not whether there is VR in it: with KytyLink off there is
// none, and the arguments of a start from the launcher may have --vr whatever the setting says.
[[nodiscard]] inline Choice Started(const char* vr_setting) {
	return FromWord(vr_setting != nullptr ? vr_setting : "");
}

struct State {
	bool automatic; // the row's value: in a start with VR whether the headset is plugged in, else the choice
	bool waits;     // the next start will be another one
};

// `chosen` is read anew each time: the Decky plugin may have changed it since the start. plugged_in: OpenXrSwitchedOn.
[[nodiscard]] inline State Look(Choice chosen, Choice started, bool supports_vr, bool vr_start, bool plugged_in) {
	const bool next = IsAutomatic(chosen, supports_vr);
	const bool was  = IsAutomatic(started, supports_vr);
	if (!vr_start) return {next, next != was};
	return {plugged_in, was && next != plugged_in}; // (else the launcher's --vr brought it, and does again)
}

// False on failure.
inline bool Write(const std::filesystem::path& file, bool automatic) {
	if (file.empty()) return false;
	std::error_code ec;
	std::filesystem::create_directories(file.parent_path(), ec);
	const std::filesystem::path tmp = file.string() + ".tmp";
	std::FILE*                  f   = std::fopen(tmp.c_str(), "w");
	if (f == nullptr) return false;
	const bool ok = std::fputs(automatic ? "automatic\n" : "off\n", f) >= 0;
	if (std::fclose(f) != 0 || !ok) {
		std::filesystem::remove(tmp, ec);
		return false;
	}
	std::filesystem::rename(tmp, file, ec);
	return !ec;
}

} // namespace Libs::Graphics::MenuVr

#endif /* EMULATOR_SRC_GRAPHICS_PRESENTATION_MENUVR_H_ */
