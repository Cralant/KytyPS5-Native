#ifndef KYTY_COMMON_THREADS_H_
#define KYTY_COMMON_THREADS_H_

#include "common/common.h"

#include <condition_variable>
#include <memory>
#include <mutex>

namespace Common {

void InitializeThreads();

using wait_poll_func_t = void (*)();

// How long a guest wait sleeps before it looks for a guest signal again. A guest signal comes as a host signal that runs the handler inside
// the wait, so a wait sleeps until it is signalled or times out (a slice of an hour; a wait that wakes on every
// slice costs a context switch for nothing, ~100 a second per idle guest thread). KYTY_GUEST_WAIT_SLICE_US=<us> sets it.
uint32_t GuestWaitSliceMicros();

// A guest wait without a timeout sleeps without one in the host's kernel too. KYTY_WAIT_NO_TIMER=0, read once: it asks for the
// slice of an hour, for which the kernel arms and cancels a timer around every sleep. False when
// KYTY_GUEST_WAIT_SLICE_US asks for slices.
bool GuestWaitWithoutTimer();

namespace Thread {

void SleepMicro(uint32_t micros);
void SleepNano(uint64_t nanos);
bool IsMainThread();
// Unique per thread; never reused by another thread.
int GetThreadIdUnique();

// The calling thread runs at the CPU's top clock (Linux: a utilization clamp of the whole range,
// uclamp_min 1024, which needs no privilege). A PS5 CPU runs at a fixed clock; under schedutil a
// thread that runs in bursts between waits wakes on cores still at their lowest P-state (the BC-250:
// 1.55 GHz against 3.49) and does the same work up to twice as slowly. Nothing when `off_env` is set
// to 0; false when the kernel refused it.
bool RunAtTopClock(const char* off_env);

} // namespace Thread

// Recursive.
class Mutex {
public:
	void Lock() { m_mutex.lock(); }
	void Unlock() { m_mutex.unlock(); }

private:
	std::recursive_mutex m_mutex;

	friend class CondVar;
};

class CondVar {
public:
	CondVar() = default;

	void Wait(Mutex* mutex);
	bool WaitFor(Mutex* mutex, uint32_t micros);
	void Signal() {
		std::lock_guard lock(m_sleepers->mutex);
		m_sleepers->cv.notify_one();
	}
	void SignalAll() {
		std::lock_guard lock(m_sleepers->mutex);
		m_sleepers->cv.notify_all();
	}

	static void SetWaitPollCallback(wait_poll_func_t callback);

	KYTY_CLASS_NO_COPY(CondVar);

private:
	// What std::condition_variable_any does, for any mutex, but a thread canceled in the wait leaves nothing locked: neither
	// `mutex` of the call, nor the one in here. The last thread to leave a wait may outlive the CondVar.
	struct Sleepers {
		std::mutex              mutex;
		std::condition_variable cv;
	};
	static void Canceled(void* arg);
	bool        Sleep(Mutex* mutex, const uint32_t* micros);

	std::shared_ptr<Sleepers> m_sleepers = std::make_shared<Sleepers>();
};

class LockGuard {
public:
	using mutex_type = Mutex;

	// NOLINTNEXTLINE(google-runtime-references)
	explicit LockGuard(mutex_type& m): m_mutex(m) { m_mutex.Lock(); }

	~LockGuard() { m_mutex.Unlock(); }

	KYTY_CLASS_NO_COPY(LockGuard);

private:
	mutex_type& m_mutex;
};

} // namespace Common

#endif /* KYTY_COMMON_THREADS_H_ */
