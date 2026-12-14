#ifndef KYTY_LIBS_TROPHYLIST_H_
#define KYTY_LIBS_TROPHYLIST_H_

// The running game's trophies for the Home menu's Trophies page: a copy of what libTrophy holds (the trophy package the
// game registered and the player's unlock record), taken under its lock. Icons are fetched one at a time, still
// encoded, so the menu decodes only the rows it shows.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Libs::LibNpTrophy2 {

struct TrophyListEntry {
	int                     id          = 0;
	int                     grade       = 0; // 1 platinum, 2 gold, 3 silver, 4 bronze
	bool                    hidden      = false;
	bool                    unlocked    = false;
	bool                    has_icon    = false;
	uint64_t                unlocked_at = 0; // microseconds since the Unix epoch (0: unknown)
	std::optional<uint64_t> progress, target; // progressive trophies only
	std::string             name, description;
};

struct TrophyList {
	std::string                  title;
	uint32_t                     earned = 0, total = 0, percent = 0;
	std::array<uint32_t, 5>      earned_grade {}, total_grade {}; // indexed by grade
	std::vector<TrophyListEntry> entries;                        // the package's order (trophy id)
};

// Empty until the game has registered its trophies (first player only; guests have none).
[[nodiscard]] std::optional<TrophyList> GetTrophyList();
// The trophy's icon as stored in the package (PNG); false when there is none.
bool GetTrophyIconPng(int trophy_id, std::vector<std::byte>* png);

} // namespace Libs::LibNpTrophy2

#endif // KYTY_LIBS_TROPHYLIST_H_
