#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_DECKYBUNDLE_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_DECKYBUNDLE_H_

#include <cstdint>
#include <string>

// The Decky plugin Kyty ships (decky/KytyPS5-Native next to kyty_emulator, made by kytyps5-decky-bundle.sh) and the
// one installed in Decky Loader: the Home menu's Settings > System tab shows both and installs the shipped one through
// kytyps5-decky.py (which hands it to Decky's own installer; Decky runs as root and owns the plugin folders).
namespace Libs::Graphics::DeckyBundle {

enum class State : uint8_t {
	NoDecky,      // Decky Loader is not installed (~/homebrew/services/PluginLoader)
	NotInstalled, // Decky is, the plugin is not
	Same,         // the installed plugin has the shipped one's files
	Older,        // installed from an older build (kyty-bundle.json "time")
	Newer,        // installed from a newer build
	Differs,      // other files and no time to compare: another build, or changed by hand
};

enum class Job : uint8_t {
	None,
	Running, // the helper runs (started now from the menu, or after the last game)
	Done,    // the last result (one day at most): ok
	Failed,  // the last result: an error
	Stopped, // the helper ended without a result
};

struct Status {
	State       state = State::NoDecky;
	std::string decky_version; // ~/homebrew/services/.loader.version ("" unknown)
	std::string shipped;       // the shipped plugin's release
	std::string installed;     // the installed plugin's release ("unknown" without RELEASE / kyty-bundle.json)
	bool        has_backup = false;
	std::string backup;        // the newest backup's release
	std::string pending;       // "install" / "restore": "After the game" asked for it; "" nothing
	Job         job = Job::None;
	std::string job_what;      // Running: "install" / "restore"
	std::string job_text;      // Done / Failed: the result's text
	std::string job_time;      // Done / Failed: when, "HH:MM"
};

// Whether the tab shows: Kyty ships the plugin and kytyps5-decky.py, and KYTY_MENU_DECKY_ROW is not 0. Read once.
[[nodiscard]] bool Available();

// The state, read again at most every 2 s or after a change (file reads and a byte compare of the plugin's files).
[[nodiscard]] Status Get();

// "install" (the shipped plugin) or "restore" (the newest backup). Now: starts the helper in a unit of its own (it
// outlives the game) and drops an "After the game" request. After the game: kytyps5-run.sh does it when the game has
// ended (a request file). Cancel: drops that request.
bool StartNow(const char* what);
bool RequestAfterGame(const char* what);
void CancelRequest();

// Bumped when the state changes while a helper runs (the menu is drawn again on it).
[[nodiscard]] uint64_t Revision() noexcept;

} // namespace Libs::Graphics::DeckyBundle

#endif /* EMULATOR_SRC_GRAPHICS_PRESENTATION_DECKYBUNDLE_H_ */
