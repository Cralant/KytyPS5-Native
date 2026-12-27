#ifndef EMULATOR_COMMON_ONCETABLE_H_
#define EMULATOR_COMMON_ONCETABLE_H_

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace Common {

// Which of up to N different keys has been seen before, for a log line per distinct value from a hot path: no lock and no
// allocation. Two threads that bring one new key at the same moment may both be told it is new.
template <size_t N>
class OnceTable {
public:
	enum class Seen { New, Before, Full };

	// Full: a new key with no room left; told once, Before from then on.
	Seen Note(uint64_t key) {
		key           = key != 0 ? key : 1u; // 0 marks a free entry
		const size_t n = m_count.load(std::memory_order_acquire);
		for (size_t i = 0; i < n && i < N; i++) {
			if (m_keys[i].load(std::memory_order_relaxed) == key) {
				return Seen::Before;
			}
		}
		if (n >= N) {
			return m_full.exchange(true, std::memory_order_relaxed) ? Seen::Before : Seen::Full;
		}
		const size_t at = m_count.fetch_add(1, std::memory_order_acq_rel);
		if (at >= N) {
			return m_full.exchange(true, std::memory_order_relaxed) ? Seen::Before : Seen::Full;
		}
		m_keys[at].store(key, std::memory_order_relaxed);
		return Seen::New;
	}

private:
	std::array<std::atomic<uint64_t>, N> m_keys {};
	std::atomic<size_t>                  m_count {0};
	std::atomic<bool>                    m_full {false};
};

} // namespace Common

#endif
