#include "graphics/presentation/progressScreen.h"

#include "graphics/presentation/exitVideo.h"
#include "graphics/presentation/noticeScreen.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>
#include <vulkan/vulkan_core.h>

const char* KytyBuildInfo(); // (gameMenu.cpp, buildTime.cpp)

namespace Libs::Graphics {

namespace {

constexpr int kNoticeStartAgain = 10; // (kytyps5-run.sh, end_notice)

// "0.3.0 83995dc" from the Home menu's build line "v0.3.0 (dot) 83995dc (dot) built ...".
std::string ShortBuild() {
	const std::string dot = " \xc2\xb7 ";
	std::string       all = KytyBuildInfo();
	const size_t      v   = all.rfind('v', all.find(dot + "built "));
	if (v == std::string::npos) return "";
	all                 = all.substr(v + 1);
	const size_t first  = all.find(dot);
	const size_t second = first == std::string::npos ? first : all.find(dot, first + dot.size());
	return first == std::string::npos ? all : all.substr(0, first) + " " + all.substr(first + dot.size(), second == std::string::npos ? second : second - first - dot.size());
}

// The Vulkan driver behind the window ("radv Mesa 26.3.2"), "" with another renderer.
std::string DriverName(SDL_Renderer* renderer) {
	const auto props    = SDL_GetRendererProperties(renderer);
	auto*      instance = static_cast<VkInstance>(SDL_GetPointerProperty(props, SDL_PROP_RENDERER_VULKAN_INSTANCE_POINTER, nullptr));
	auto*      device   = static_cast<VkPhysicalDevice>(SDL_GetPointerProperty(props, SDL_PROP_RENDERER_VULKAN_PHYSICAL_DEVICE_POINTER, nullptr));
	const auto load     = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
	if (instance == nullptr || device == nullptr || load == nullptr) return "";
	const auto get = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(load(instance, "vkGetPhysicalDeviceProperties2"));
	if (get == nullptr) return "";
	VkPhysicalDeviceDriverProperties driver {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
	VkPhysicalDeviceProperties2      all {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &driver};
	get(device, &all);
	return std::string(driver.driverName) + " " + driver.driverInfo;
}

} // namespace

// A full-screen window that shows a one-time setup's progress before a game, so nobody looks at a black screen: the
// launch wrapper writes the status file (NoticeStatus). It closes on done, a few seconds after failed (the game starts either
// way), when the file goes away, or when the wrapper ends.
// state=ended is the reason a title ended for (NativeGpu::WriteEndNotice, or the wrapper's end_reason after a crash): it stays
// for 60 seconds, long enough for a photo of its QR code. Circle (Escape, Backspace) closes it; Cross (Enter) too, with status
// kNoticeStartAgain, on which the wrapper starts the game again.
int ShowProgressScreen(const char* status_path) {
	if (!SDL_Init(SDL_INIT_VIDEO)) {
		std::fprintf(stderr, "progress screen: SDL_Init failed: %s\n", SDL_GetError());
		return 1;
	}
	SDL_Window* window = SDL_CreateWindow("KytyPS5-Native", 1280, 720, SDL_WINDOW_FULLSCREEN);
	MarkGamescopeWindow(window);
	// Vulkan, as the game and the videos: under gamescope with Steam unloaded an OpenGL window stays black.
	SDL_Renderer* renderer = window != nullptr ? SDL_CreateRenderer(window, "vulkan") : nullptr;
	if (renderer == nullptr && window != nullptr) {
		renderer = SDL_CreateRenderer(window, nullptr);
	}
	if (renderer == nullptr) {
		std::fprintf(stderr, "progress screen: no renderer: %s\n", SDL_GetError());
		SDL_DestroyWindow(window);
		SDL_Quit();
		return 1;
	}
	SDL_HideCursor();
	SDL_SetRenderVSync(renderer, 1);
	int result = 0;
	{
		const char*  base = SDL_GetBasePath();
		NoticeScreen screen(renderer, std::string(base != nullptr ? base : "") + "assets", ShortBuild(), DriverName(renderer));
		const pid_t  parent     = getppid();
		uint64_t     missing_ns = 0, failed_ns = 0, ended_ns = 0, shown_ns = 0, last_read = 0;
		bool         quit = false, pads_asked = false;
		NoticeStatus status;
		while (!quit) {
			const uint64_t now = SDL_GetTicksNS();
			for (SDL_Event event; SDL_PollEvent(&event);) {
				if (event.type == SDL_EVENT_QUIT) {
					quit = true;
				} else if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
					SDL_OpenGamepad(event.gdevice.which); // (closed by SDL_Quit)
					shown_ns = shown_ns != 0 && now - ended_ns < 5'000'000'000 ? SDL_GetTicksNS() : shown_ns; // (opening one can take its time)
				} else if (shown_ns != 0 && event.common.timestamp > shown_ns + 1'000'000'000) { // (a press before that was still meant for the game)
					const bool pad = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN, key = event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat;
					const bool yes = (pad && event.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) || (key && (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER));
					const bool no  = (pad && event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) || (key && (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_BACKSPACE));
					quit           = quit || yes || no;
					result         = yes ? kNoticeStartAgain : result;
				}
			}
			if (last_read == 0 || now - last_read > 100'000'000) {
				last_read = now;
				status    = ReadNotice(status_path);
				if (!status.present) {
					missing_ns = missing_ns == 0 ? now : missing_ns;
					if (now - missing_ns > 2'000'000'000) {
						break;
					}
				} else {
					missing_ns = 0;
				}
				if (status.state == "done" || getppid() != parent) {
					break;
				}
				if (status.state == "failed") {
					failed_ns = failed_ns == 0 ? now : failed_ns;
					if (now - failed_ns > 5'000'000'000) {
						break;
					}
				}
				if (status.state == "ended") {
					ended_ns = ended_ns == 0 ? now : ended_ns;
					if (now - ended_ns > 60'000'000'000) {
						break;
					}
				}
			}
			screen.Draw(status, static_cast<double>(now) / 1e9);
			SDL_RenderPresent(renderer);
			if (status.state == "ended" && SDL_WasInit(SDL_INIT_GAMEPAD) == 0 && !pads_asked) {
				pads_asked = true; // (once the screen shows: opening a wireless pad can take seconds)
				SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
				// As for the game's window (window.cpp): a USB device that comes and goes must not stall the events.
				if (std::getenv("SDL_HIDAPI_UDEV") == nullptr) SDL_SetHint(SDL_HINT_HIDAPI_UDEV, "0");
				if (std::getenv("SDL_HIDAPI_LIBUSB") == nullptr) SDL_SetHint(SDL_HINT_HIDAPI_LIBUSB, "0");
				(void)SDL_InitSubSystem(SDL_INIT_GAMEPAD);
				shown_ns = SDL_GetTicksNS();
			}
		}
	}
	SDL_DestroyRenderer(renderer);
	SDL_DestroyWindow(window);
	SDL_Quit();
	return result;
}

} // namespace Libs::Graphics
