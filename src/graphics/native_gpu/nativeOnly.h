#pragma once

#include <string>

namespace Libs::Graphics::NativeGpu {

// Whether the native path alone runs this title's GPU work: it was asked for (KYTY_NATIVE_GPU_PRIMARY, the default on
// the PS5's APU), whether it runs at this moment or not. Kyty's Vulkan renderer then never takes over: its caches have
// the small size of native mode and it knows nothing of the frames before. A native path that cannot start, or that a
// refused submission or a hang stops, ends the title with the reason. False with KYTY_NATIVE_GPU=0 (native mode off),
// with KYTY_NATIVE_GPU_VULKAN_FALLBACK=1 (the change of renderer in mid-title, as before) and with
// KYTY_NATIVE_GPU_ON_HANG=disable, which asks for that change.
// Two things it does not cover: a single buffer the translator does not take is still left out while the title runs on
// (Shadow::NoteWholeLocked), and KYTY_NATIVE_GPU_ACB=0 or =dry gives async compute to the Vulkan renderer by hand.
bool NativeOnly();

// Exit codes beside 70 (a GPU failure, KYTY_NATIVE_GPU_WATCH_EXIT_CODE) and 71 (KYTY_NATIVE_GPU_WHOLE_FALLBACK=0).
constexpr int kExitNativeStart = 72; // the native path could not start
constexpr int kExitExecFailed  = 73; // the title's next program could not be started, and its GPU work has ended

// The reason for the player, in the file KYTY_END_NOTICE names: the launch script shows it full screen once Kyty has
// ended. Nothing without the variable. One line of ASCII each, at most about 100 characters.
void WriteEndNotice(const std::string& title, const std::string& text, const std::string& note);

// The reason to the log and to the player, then the end of the process with `code`. The title's GPU work must have ended
// or never begun.
[[noreturn]] void EndWithReason(int code, const std::string& title, const std::string& text, const std::string& note);

// The native path could not start; `why` completes "Native GPU mode could not start: ".
[[noreturn]] void EndNativeStart(const std::string& why);

} // namespace Libs::Graphics::NativeGpu
