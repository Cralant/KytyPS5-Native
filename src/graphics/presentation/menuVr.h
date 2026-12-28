#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_MENUVR_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_MENUVR_H_

#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

// The Home menu's "VR headset" row (Console tab): whether this game starts with the headset, kept in the same file the
// run script reads and the Decky plugin writes, ~/.config/KytyPS5-Native/vr/<title id> (one line, on or off). The file
// is found from the menu file's path (KYTY_MENU_SETTINGS = .../menu/<title id>). Header only, no emulator state: tested
// alone.
namespace Libs::Graphics::MenuVr {

enum class Choice { None, Off, On }; // None: no file, or a word that is neither. The game starts as with Off.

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
	std::string word(line, n);
	if (const auto end = word.find_first_of(" \t\r\n"); end != std::string::npos) word.resize(end);
	return word == "on" ? Choice::On : word == "off" ? Choice::Off : Choice::None;
}

// Whether this start got the headset from the setting: KYTY_VR_SETTING, which the run script sets with "on" only. Not
// whether --vr is on: the arguments of a start from the launcher may have it too, and the setting does not change those.
[[nodiscard]] inline bool StartedOn(const char* vr_setting) {
	return vr_setting != nullptr && std::string_view(vr_setting) == "on";
}

// Whether the next start differs from this one by the setting. Against what the start was given, not against the first
// look at the file: the Decky plugin may have changed it since.
[[nodiscard]] inline bool ChangesNextStart(Choice chosen, bool started_on) {
	return (chosen == Choice::On) != started_on;
}

// "off" is written too, not only the file removed: it tells the Decky plugin that the game has the setting. False on
// failure.
inline bool Write(const std::filesystem::path& file, bool on) {
	if (file.empty()) return false;
	std::error_code ec;
	std::filesystem::create_directories(file.parent_path(), ec);
	const std::filesystem::path tmp = file.string() + ".tmp";
	std::FILE*                  f   = std::fopen(tmp.c_str(), "w");
	if (f == nullptr) return false;
	const bool ok = std::fputs(on ? "on\n" : "off\n", f) >= 0;
	if (std::fclose(f) != 0 || !ok) {
		std::filesystem::remove(tmp, ec);
		return false;
	}
	std::filesystem::rename(tmp, file, ec);
	return !ec;
}

} // namespace Libs::Graphics::MenuVr

#endif /* EMULATOR_SRC_GRAPHICS_PRESENTATION_MENUVR_H_ */
