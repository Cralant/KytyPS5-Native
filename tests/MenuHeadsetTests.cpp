// Kyty's menu and the headset's controllers: it has them for exactly as long as it is open, from the moment it opens, whoever opens it. The real gameMenu.cpp;
// what the test does not reach is left without a definition (nativeGpu.cmake).
#include "graphics/presentation/gameMenu.cpp"

#include <sys/wait.h>
#include <unistd.h>

#define CHECK(x)                                                                                                       \
	do {                                                                                                               \
		if (!(x)) {                                                                                                    \
			std::printf("MenuHeadsetTests.cpp:%d: failed: %s\n", __LINE__, #x);                                        \
			std::fflush(stdout);                                                                                       \
			_exit(1);                                                                                                  \
		}                                                                                                              \
	} while (false)

static uint32_t g_held_by = 0;
static int      g_calls   = 0;

namespace Libs::Controller {
void HoldHeadsetPads(uint32_t who, bool on) {
	g_held_by = on ? g_held_by | who : g_held_by & ~who;
	g_calls++;
}
} // namespace Libs::Controller

namespace Libs::Graphics {
static void Menu() {
	// The one dialog that opens by itself (FallbackNoticeTick), with no event before or after it.
	SetState({Page::FallbackAsk});
	CHECK(GameMenuOpen() && g_held_by == 1u && g_calls == 1);
	SetState({Page::Main, ItemResume}); // from page to page: nobody lets go in between
	SetState({Page::Settings});
	CHECK(g_held_by == 1u && g_calls == 1);
	SetState({});
	CHECK(!GameMenuOpen() && g_held_by == 0u && g_calls == 2);
	SetState({Page::Main, ItemResume}); // the player
	CHECK(g_held_by == 1u);
	SetState({});
	SetState({});
	CHECK(g_held_by == 0u && g_calls == 4);
}
} // namespace Libs::Graphics

int main() {
	for (const char* legacy: {"0", "1"}) { // (the choice of the menu is read once)
		const pid_t child = fork();
		if (child == 0) {
			setenv("KYTY_MENU_LEGACY", legacy, 1);
			Libs::Graphics::Menu();
			_exit(0);
		}
		int status = -1;
		CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
	}
	std::puts("menu headset tests passed");
	std::fflush(stdout);
	_exit(0);
}
