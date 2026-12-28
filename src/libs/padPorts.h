#ifndef EMULATOR_SRC_LIBS_PADPORTS_H_
#define EMULATOR_SRC_LIBS_PADPORTS_H_

#include <atomic>

namespace Libs::Controller {

// Whether player 1's active host pad can take the DualSense's pad speaker and vibration ports. The controller
// layer sets them whenever the player's device changes; the audio layer reads them to answer
// AudioOut2PortGetState.
//
// The pad speaker port is advertised for a DualSense, and for a Steam Controller (2026) whose grips take the
// haptics. The vibration port is advertised for every pad whose rumble motors can play it (a DualSense, a
// Steam Controller, an Xbox/XInput pad, ...), because the audio backend turns its PCM into motor requests for
// a pad without haptic audio. A DualShock 4 keeps the main-output answer for both: a title that was told it
// had them fed a pad speaker the pad cannot take, its Bluetooth output path backed up, and its input stopped
// (PPSA38500, DualShock 4 over Bluetooth).
//
// Inline variables rather than a call into the controller module, so the audio unit tests, which compile
// libAudio2.cpp without the controller, still link; they see the default (no pad ports), which is the
// conservative answer a pad-less host gives.
inline std::atomic<bool> g_pad_speaker_port {false};
inline std::atomic<bool> g_pad_vibration_port {false};
inline std::atomic<bool> g_headset_vibration_port {false}; // the headset's controllers stand for the pad (openxrHeadset.cpp)

inline bool ActiveControllerHasPadSpeakerPort() {
	return g_pad_speaker_port.load(std::memory_order_relaxed);
}

inline bool ActiveControllerHasVibrationPort() {
	return g_pad_vibration_port.load(std::memory_order_relaxed) || g_headset_vibration_port.load(std::memory_order_relaxed);
}

inline void SetActiveControllerPadPorts(bool speaker, bool vibration) {
	g_pad_speaker_port.store(speaker, std::memory_order_relaxed);
	g_pad_vibration_port.store(vibration, std::memory_order_relaxed);
}

} // namespace Libs::Controller

#endif // EMULATOR_SRC_LIBS_PADPORTS_H_
