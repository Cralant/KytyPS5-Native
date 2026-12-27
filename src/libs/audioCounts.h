#ifndef EMULATOR_SRC_LIBS_AUDIOCOUNTS_H_
#define EMULATOR_SRC_LIBS_AUDIOCOUNTS_H_

#include "common/liveFlags.h"

#include <atomic>
#include <cstdint>
#include <cstdio>

// Whether a game's sound runs dry, counted always and said once a minute in live.log while sound is put out: the output queue of a port ran empty under a
// guest that was late (underruns), a device ran ahead or fell behind and the queue started over (restarts), and, of the title's own looks at an AudioOut2
// queue (sceAudioOut2ContextGetQueueLevel), how many found nothing in it. Two runs of the same scene can be compared by these.
// Header only: libAudio2 and audio.cpp use it without a link dependency.
namespace Libs::Audio::Counts {

inline std::atomic<uint64_t> g_underruns {0};
inline std::atomic<uint64_t> g_restarts {0};
inline std::atomic<uint64_t> g_level_asks {0};
inline std::atomic<uint64_t> g_level_empty {0};
inline std::atomic<uint64_t> g_advance_full {0}; // Advances refused at a full queue (KYTY_AUDIO2_PUSH_WAIT_SLOT=1)
inline std::atomic<uint64_t> g_next_report {0};  // process time, us; 0: nothing put out yet

inline void Add(std::atomic<uint64_t>& count) noexcept {
	count.fetch_add(1, std::memory_order_relaxed);
}

constexpr uint64_t kReportEvery = 60'000'000;

// Any thread, at every output. True when it wrote the line.
inline bool Report(uint64_t now_us) {
	uint64_t next = g_next_report.load(std::memory_order_relaxed);
	if (next != 0 && now_us < next) return false;
	if (!g_next_report.compare_exchange_strong(next, now_us + kReportEvery, std::memory_order_relaxed) || next == 0) return false;
	const auto get = [](const std::atomic<uint64_t>& v) { return static_cast<unsigned long long>(v.load(std::memory_order_relaxed)); };
	char       line[240];
	std::snprintf(line, sizeof(line), "[audio] so far: %llu underruns, %llu queue restarts; AudioOut2 queue level asked %llu times, %llu at 0; %llu advances refused at a full queue",
	              get(g_underruns), get(g_restarts), get(g_level_asks), get(g_level_empty), get(g_advance_full));
	Common::Live::Stat(line);
	return true;
}

} // namespace Libs::Audio::Counts

#endif /* EMULATOR_SRC_LIBS_AUDIOCOUNTS_H_ */
