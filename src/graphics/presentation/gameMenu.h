#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_GAMEMENU_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_GAMEMENU_H_

#include "graphics/host_gpu/vulkanCommon.h"

#include <cstdint>

union SDL_Event;
struct ImFont;

namespace Libs::Graphics {

// The in-game menu (KytyPS5-Native): the PS button, Share and Options together, or F10 opens it over
// the game, as the PS5's own menu. Resume, monitoring (the performance overlay) and leaving the game,
// all from a gamepad, with nothing of Steam running.

// Window thread. True when the event was the menu's (the game does not get it). Button releases
// always go on to the game, so nothing stays held there while the menu is open.
bool ProcessGameMenuInput(const SDL_Event& event);

[[nodiscard]] bool     GameMenuOpen() noexcept;
// menu V2, window thread, after ProcessGameMenuInput: 1 the menu has just opened (the game is to see every pad at
// rest), 2 it has just closed (the game is to see the sticks and triggers as they are now), 0 nothing to do. Once each.
[[nodiscard]] int      TakeGameMenuPadSync() noexcept;
[[nodiscard]] uint64_t GameMenuRevision() noexcept;
// menu V2 is on (the default; read once). The overlay then loads the menu's font and hands it over (null: ImGui's own font).
[[nodiscard]] bool     GameMenuV2() noexcept;
void                   SetGameMenuFont(ImFont* font) noexcept;
// Present thread: the overlay is to draw a frame although nothing shows (the menu just closed and its trophy icons
// are still to be released by the backend).
[[nodiscard]] bool     GameMenuWantsFrame() noexcept;

// Present thread, between ImGui::NewFrame() and ImGui::Render().
void DrawGameMenu(vk::Extent2D extent);

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_GAMEMENU_H_
