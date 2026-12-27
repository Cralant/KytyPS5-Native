#ifndef KERNEL_KEPTOBJECTS_H_
#define KERNEL_KEPTOBJECTS_H_

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace Libs::LibKernel {

// The memory of the lock objects of one kind (mutexes, conditions). A title may destroy one while another thread is still on
// its way out of it: the condition right after a broadcast, whose woken threads take its lock once more; the mutex once it
// has it back, while the thread that unlocked it still looks for waiters to wake. So the memory is not given back but used
// again for the next of its kind, where such a thread does no harm: it finds itself in no queue, or wakes a waiter that looks
// again and sleeps on. That costs the locks, waits and signals nothing. Bound: as many as the title ever had at once, and
// those it destroyed while a thread was still queued in them.
//
// The lists have no lock: a guest signal may stop a thread anywhere, and one stopped with a lock of theirs would stop every
// other thread that makes or destroys a lock. (An object's own lock, which init and destroy take, stops only those who want
// that object.) The free objects are in SHARDS lists, a thread gives to its own and takes from it first.
//
// Object needs, for this class alone: std::atomic<Object*> next_kept and std::atomic<bool> kept.
template <typename Object>
class KeptObjects {
	static constexpr uint32_t SHARDS = 16;

public:
	// The object is as it was given: nobody queued in it, the rest is the caller's to set, under the object's lock.
	Object* Take() {
		const uint32_t own = OwnShard();
		for (uint32_t i = 0; i < SHARDS; i++) {
			if (Object* object = m_lists[(own + i) % SHARDS].Pop(); object != nullptr) {
				object->kept.store(false, std::memory_order_release);
				return object;
			}
		}
		return new Object {};
	}

	// False when it is here already: destroyed through two copies of its handle.
	[[nodiscard]] bool Give(Object* object) {
		if (object->kept.exchange(true, std::memory_order_acq_rel)) {
			return false;
		}
		m_lists[OwnShard()].Push(object);
		return true;
	}

private:
	// The first object and the number of changes, exchanged in one step: a list that came back to the same first object
	// meanwhile is told from one that did not change. What an object that has left the list says is its next is read, and
	// thrown away with the step that fails: its memory stays.
	class alignas(64) List {
	public:
		void Push(Object* object) {
			Head head = Read();
			do {
				object->next_kept.store(head.first, std::memory_order_relaxed);
			} while (!Change(&head, object));
		}
		Object* Pop() {
			Head head = Read();
			while (head.first != nullptr && !Change(&head, head.first->next_kept.load(std::memory_order_relaxed))) {
			}
			return head.first;
		}

	private:
		struct Head {
			Object*  first;
			uint64_t changes;
		};
		struct alignas(16) Word {
			std::atomic<Object*>  first {nullptr};
			std::atomic<uint64_t> changes {0};
		};

		// (the two halves may not belong together: Change finds out)
		Head Read() const { return {m_word.first.load(std::memory_order_acquire), m_word.changes.load(std::memory_order_acquire)}; }

		// `head` -> `first`; when it fails `head` is what is there.
		bool Change(Head* head, Object* first) {
			const Head old  = *head;
			bool       done = false;
			asm volatile("lock cmpxchg16b %[word]"
			             : [word] "+m"(m_word), "+a"(head->first), "+d"(head->changes), "=@ccz"(done)
			             : "b"(first), "c"(old.changes + 1)
			             : "memory");
			return done;
		}

		Word m_word;
	};

	static uint32_t OwnShard() {
		static std::atomic<uint32_t>           next {0};
		static constinit thread_local uint32_t own = 0; // + 1
		if (own == 0) {
			own = next.fetch_add(1, std::memory_order_relaxed) % SHARDS + 1;
		}
		return own - 1;
	}

	List m_lists[SHARDS];
};

} // namespace Libs::LibKernel

#endif // KERNEL_KEPTOBJECTS_H_
