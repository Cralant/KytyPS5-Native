#ifndef KERNEL_CONSOLERULES_H_
#define KERNEL_CONSOLERULES_H_

#include "common/liveFlags.h"

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>

namespace Libs::LibKernel {

// KYTY_KERNEL_CONSOLE_RULES=1, read once: libkernel answers as a PS5 in the cases below, where Kyty has answered
// differently so far and a running title may have come to live with it. Unset or 0: as before, and the first time a title
// comes to a case is said in live.log, so that the runs tell which titles the switch would touch. With the switch on the first
// use of a rule is said there too: a clean run tells something about the rules it came to, and nothing about the others.
enum class ConsoleRule {
	DestroyedMutex,
	DestroyedCond,
	DestroyedRwlock,
	HeldRwlockDestroy,
	AdaptiveTrylock,
	RwlockTryHeld,
	RwlockTimedHeld,
	SemaphoreQueueHead,
	UserEventOrder,
	BatchRetypeFlexible,
	UnusedMutexDestroy,
	Count,
};

inline bool ConsoleRulesOn() {
	static const bool on = [] {
		const char* v = std::getenv("KYTY_KERNEL_CONSOLE_RULES");
		return v != nullptr && v[0] == '1';
	}();
	return on;
}

// Asked where a case has come up: whether the console's answer is to be given. Says once which of the two it was.
inline bool ConsoleRuleApplies(ConsoleRule rule) {
	struct Text {
		const char* key;
		const char* line;
	};
	static constexpr Text TEXTS[] = {
	    {"rule-destroyed-mutex", "[kernel] a destroyed mutex is used again: a console would refuse it (EINVAL), here it is made anew"},
	    {"rule-destroyed-cond", "[kernel] a destroyed condition is used again: a console would refuse it (EINVAL), here it is made anew"},
	    {"rule-destroyed-rwlock", "[kernel] a destroyed rwlock is used or destroyed again: a console would refuse it (EINVAL), here it is made anew"},
	    {"rule-held-rwlock", "[kernel] a held rwlock is destroyed: a console would do it, here it is refused (EBUSY)"},
	    {"rule-adaptive-trylock", "[kernel] the holder of an adaptive mutex tries it again: a console would answer EINVAL, here it is EBUSY"},
	    {"rule-rwlock-try", "[kernel] the holder of a rwlock tries it again: a console would answer EBUSY, here a writer reads (0) and a try to write is EDEADLK"},
	    {"rule-rwlock-timed", "[kernel] the holder of a rwlock waits for it with a timeout: a console would time out, here a writer reads (0) and a write is EDEADLK at once"},
	    {"rule-sema-head", "[kernel] a semaphore serves a waiter behind one that needs more: a console would keep both asleep"},
	    {"rule-user-order", "[kernel] several user events are set at once: a console would report them in the order they were triggered, here it is the order they were added"},
	    {"rule-batch-retype", "[kernel] a batch map gives flexible memory a type: a console would refuse it (EOPNOTSUPP), here its protection is taken"},
	    {"rule-unused-mutex", "[kernel] a static mutex nobody used is destroyed: a console would do it (0), here it is refused (EINVAL)"},
	};
	static_assert(sizeof(TEXTS) / sizeof(TEXTS[0]) == static_cast<size_t>(ConsoleRule::Count));
	static std::atomic<bool> told[static_cast<size_t>(ConsoleRule::Count)] {};
	const auto               index = static_cast<size_t>(rule);
	if (!told[index].load(std::memory_order_relaxed) && !told[index].exchange(true, std::memory_order_relaxed)) {
		if (ConsoleRulesOn()) {
			char line[128];
			std::snprintf(line, sizeof(line), "[kernel] KYTY_KERNEL_CONSOLE_RULES: %s, answered as a console", TEXTS[index].key);
			Common::Live::StatOnce(TEXTS[index].key, line);
		} else {
			Common::Live::StatOnce(TEXTS[index].key, TEXTS[index].line);
		}
	}
	return ConsoleRulesOn();
}

} // namespace Libs::LibKernel

#endif // KERNEL_CONSOLERULES_H_
