#ifndef KERNEL_HANDLETABLE_H_
#define KERNEL_HANDLETABLE_H_

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <new>

namespace Libs::LibKernel {

// The kernel objects of one kind (semaphores, event flags) by handle.
//
// A title may signal an object that another of its threads deletes: "wait for the worker, then delete" does it whenever
// the worker's signal is still on its way out. So an object's memory is never given back, only used again for an object of
// the same kind, and every object counts its lives: odd while it exists, even while its place is free. A call finds the
// object of its handle, notes the life, and makes the life part of each step that changes the object (one compare-exchange
// over both, or a look under the object's lock). A step that comes too late finds another life and answers ESRCH. That
// needs no lock and no counter shared between the callers, which every signal and wait of a title would pay for.
//
// A handle is a small positive number, as a console's are: the kind, the low bits of the life, the place. Handles of a place
// repeat after 4,096 lives, and a free place is used again only after RESERVE others, so at the earliest after some four
// million deletes. Bound: PLACES objects at once; their memory comes in blocks as it is needed.
//
// The table has no lock for creating and deleting either: a guest signal may stop a thread anywhere for as long as the title
// likes, and one stopped with a lock of the table would stop every other thread that creates or deletes. (Each object has a
// lock of its own, which its creation and its deletion take: a thread stopped with that stops those who want this object.)
//
// Object needs: uint32_t NotedLife() const (acquire): its life, on a cache line that changes only when it is made or deleted,
// so that looking a handle up does not add to a fight over the object's state. It may lag behind: the step that follows
// decides.
template <typename Object, uint32_t KIND>
class HandleTable {
	static constexpr uint32_t PLACE_BITS = 18;
	static constexpr uint32_t LIFE_BITS  = 12;
	static constexpr uint32_t PLACES     = 1u << PLACE_BITS; // place 0 is not used: no handle is 0
	static constexpr uint32_t BLOCK      = 256;
	static constexpr uint32_t RESERVE    = 1024;
	static_assert(KIND < 2 && PLACE_BITS + LIFE_BITS == 30);

public:
	// A free place's object, for its caller alone until Give: nullptr when there is none (said once).
	Object* Take(uint32_t* place) {
		if (m_free.Size() >= RESERVE && m_free.Pop(place)) {
			return At(*place);
		}
		uint32_t used = m_used.load(std::memory_order_relaxed);
		while (used + 1 < PLACES) {
			if (m_used.compare_exchange_weak(used, used + 1, std::memory_order_relaxed)) {
				*place = used + 1;
				return HasBlock(*place) ? At(*place) : Full();
			}
		}
		return m_free.Pop(place) ? At(*place) : Full();
	}

	// The place's object is gone (its life is even): the place waits behind the other free ones.
	void Give(uint32_t place) {
		if (!m_free.Push(place) && !m_told_lost.exchange(true, std::memory_order_relaxed)) {
			std::fprintf(stderr, "kernel: places of deleted objects (%s) are lost: a thread has been stopped in the list of free ones for %u deletes\n",
			             Object::KIND_NAME, PLACES);
		}
	}

	static int64_t HandleOf(uint32_t place, uint32_t life) {
		return static_cast<int64_t>((KIND << 30u) | (LifeBits(life) << PLACE_BITS) | place);
	}

	static uint32_t PlaceOf(int64_t handle) { return static_cast<uint32_t>(handle) & (PLACES - 1u); }

	// The object a handle names and its life now, or nullptr: deleted, never made, or of another kind.
	Object* Find(int64_t handle, uint32_t* life) const {
		const auto bits  = static_cast<uint64_t>(handle);
		const auto place = PlaceOf(handle);
		if ((bits >> 30u) != KIND) {
			return nullptr;
		}
		auto* block = m_blocks[place / BLOCK].load(std::memory_order_acquire);
		if (block == nullptr) {
			return nullptr;
		}
		auto*          object = block + place % BLOCK;
		const uint32_t now    = object->NotedLife();
		if ((now & 1u) == 0 || LifeBits(now) != ((bits >> PLACE_BITS) & ((1u << LIFE_BITS) - 1u))) {
			return nullptr;
		}
		*life = now;
		return object;
	}

private:
	// The free places, first in, first out: a ring with room for all of them. A cell's state counts its laps: even, to be
	// filled in lap state / 2; odd, to be emptied. A thread stopped between its claim on a cell and the use of it makes the
	// ring look empty from there on, and Take uses a fresh place; nobody waits for it.
	class Ring {
	public:
		[[nodiscard]] uint64_t Size() const {
			const uint64_t out = m_out.load(std::memory_order_relaxed);
			const uint64_t in  = m_in.load(std::memory_order_relaxed);
			return in > out ? in - out : 0;
		}

		// False when a thread has been stopped in the cell for a whole lap: until it goes on, no place can be given back.
		bool Push(uint32_t place) {
			uint64_t at = m_in.load(std::memory_order_relaxed);
			for (;;) {
				Cell&      cell  = m_cells[at % PLACES];
				const auto ready = static_cast<uint32_t>(at / PLACES) * 2u;
				const auto ahead = static_cast<int32_t>(cell.state.load(std::memory_order_acquire) - ready);
				if (ahead == 0) {
					if (m_in.compare_exchange_weak(at, at + 1, std::memory_order_relaxed)) {
						cell.place.store(place, std::memory_order_relaxed);
						cell.state.store(ready + 1u, std::memory_order_release);
						return true;
					}
				} else if (ahead < 0) {
					return false;
				} else {
					at = m_in.load(std::memory_order_relaxed);
				}
			}
		}

		bool Pop(uint32_t* place) {
			uint64_t at = m_out.load(std::memory_order_relaxed);
			for (;;) {
				Cell&      cell  = m_cells[at % PLACES];
				const auto ready = static_cast<uint32_t>(at / PLACES) * 2u + 1u;
				const auto ahead = static_cast<int32_t>(cell.state.load(std::memory_order_acquire) - ready);
				if (ahead == 0) {
					if (m_out.compare_exchange_weak(at, at + 1, std::memory_order_relaxed)) {
						*place = cell.place.load(std::memory_order_relaxed);
						cell.state.store(ready + 1u, std::memory_order_release);
						return true;
					}
				} else if (ahead < 0) {
					return false;
				} else {
					at = m_out.load(std::memory_order_relaxed);
				}
			}
		}

	private:
		struct Cell {
			std::atomic<uint32_t> state {0};
			std::atomic<uint32_t> place {0};
		};

		alignas(64) std::atomic<uint64_t> m_in {0};
		alignas(64) std::atomic<uint64_t> m_out {0};
		alignas(64) Cell m_cells[PLACES];
	};

	static uint32_t LifeBits(uint32_t life) { return (life >> 1u) & ((1u << LIFE_BITS) - 1u); }

	Object* At(uint32_t place) const { return m_blocks[place / BLOCK].load(std::memory_order_acquire) + place % BLOCK; }

	bool HasBlock(uint32_t place) {
		auto& block = m_blocks[place / BLOCK];
		if (block.load(std::memory_order_acquire) != nullptr) {
			return true;
		}
		auto* fresh = new (std::nothrow) Object[BLOCK];
		if (fresh == nullptr) {
			return false;
		}
		if (Object* none = nullptr; !block.compare_exchange_strong(none, fresh, std::memory_order_acq_rel)) {
			delete[] fresh; // another thread was quicker
		}
		return true;
	}

	Object* Full() {
		if (!m_told.exchange(true, std::memory_order_relaxed)) {
			std::fprintf(stderr, "kernel: no place for another %s (%u places used)\n", Object::KIND_NAME, m_used.load(std::memory_order_relaxed));
		}
		return nullptr;
	}

	std::atomic<Object*>  m_blocks[PLACES / BLOCK] {};
	std::atomic<uint32_t> m_used {0};
	std::atomic<bool>     m_told {false};
	std::atomic<bool>     m_told_lost {false};
	Ring                  m_free;
};

} // namespace Libs::LibKernel

#endif // KERNEL_HANDLETABLE_H_
