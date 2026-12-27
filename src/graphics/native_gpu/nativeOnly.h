#pragma once

#include <string>

namespace Libs::Graphics::NativeGpu {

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
