#include "common/threads.h"

#include "common/cancelWait.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono> // IWYU pragma: keep
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <thread>

#include <sys/syscall.h>
#include <unistd.h>

namespace Common {

uint32_t GuestWaitSliceMicros() {
	static const uint32_t slice = [] {
		if (const char* v = std::getenv("KYTY_GUEST_WAIT_SLICE_US"); v != nullptr && v[0] != '\0') {
			const unsigned long us = std::strtoul(v, nullptr, 10);
			return static_cast<uint32_t>(std::clamp<unsigned long>(us, 1000ul, 3600000000ul));
		}
		return 3600000000u;
	}();
	return slice;
}

bool GuestWaitWithoutTimer() {
	static const bool on = [] {
		const char* v     = std::getenv("KYTY_WAIT_NO_TIMER");
		const char* slice = std::getenv("KYTY_GUEST_WAIT_SLICE_US");
		return (v == nullptr || v[0] != '0') && (slice == nullptr || slice[0] == '\0');
	}();
	return on;
}

static wait_poll_func_t g_cond_wait_poll_callback = nullptr;

static std::thread::id g_main_thread;

void InitializeThreads() {
	g_main_thread = std::this_thread::get_id();
}

void Thread::SleepMicro(uint32_t micros) {
	SleepNano(uint64_t {micros} * 1000);
}

void Thread::SleepNano(uint64_t nanos) {
	if (nanos == 0) {
		return;
	}
	constexpr uint64_t NANOS_PER_SEC = 1000000000;
	// An absolute deadline preserves the requested sleep across signal interruptions.
	timespec deadline {};
	clock_gettime(CLOCK_MONOTONIC, &deadline);
	auto target_nsec = static_cast<uint64_t>(deadline.tv_nsec) + nanos;
	deadline.tv_sec += static_cast<time_t>(target_nsec / NANOS_PER_SEC);
	deadline.tv_nsec = static_cast<long>(target_nsec % NANOS_PER_SEC);
	while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, nullptr) == EINTR) {
	}
}

bool Thread::IsMainThread() {
	return g_main_thread == std::this_thread::get_id();
}

bool Thread::RunAtTopClock(const char* off_env) {
	if (const char* v = std::getenv(off_env); v != nullptr && std::strcmp(v, "0") == 0) {
		return true;
	}
	struct {
		uint32_t size, policy;
		uint64_t flags;
		int32_t  nice;
		uint32_t priority;
		uint64_t runtime, deadline, period;
		uint32_t util_min, util_max;
	} attr {};
	attr.size     = sizeof(attr);
	attr.flags    = 0x18u | 0x20u; // SCHED_FLAG_KEEP_ALL | SCHED_FLAG_UTIL_CLAMP_MIN
	attr.util_min = 1024;
	return syscall(SYS_sched_setattr, 0, &attr, 0) == 0;
}

int Thread::GetThreadIdUnique() {
	static std::atomic<int> counter = 0;
	static thread_local int tid     = ++counter;
	return tid;
}

void CondVar::Canceled(void* arg) {
	const auto sleepers = std::move(*static_cast<std::shared_ptr<Sleepers>*>(arg));
	sleepers->cv.notify_one(); // a wake that came together with the cancel is another thread's
	sleepers->mutex.unlock();
}

bool CondVar::Sleep(Mutex* mutex, const uint32_t* micros) {
	auto             sleepers = m_sleepers;
	std::unique_lock lock(sleepers->mutex);
	mutex->Unlock();
	bool notified = true;
	SleepOrCancel(
	    [&] {
		    if (micros == nullptr) {
			    pthread_cond_wait(sleepers->cv.native_handle(), sleepers->mutex.native_handle());
		    } else {
			    notified = sleepers->cv.wait_for(lock, std::chrono::microseconds(*micros)) == std::cv_status::no_timeout;
		    }
	    },
	    Canceled, &sleepers);
	lock.unlock();
	mutex->Lock();
	return notified;
}

void CondVar::Wait(Mutex* mutex) {
	auto* callback = g_cond_wait_poll_callback;
	if (callback == nullptr) {
		(void)Sleep(mutex, nullptr);
	} else if (!WaitFor(mutex, GuestWaitSliceMicros())) {
		mutex->Unlock();
		callback();
		mutex->Lock();
	}
}

void CondVar::SetWaitPollCallback(wait_poll_func_t callback) {
	g_cond_wait_poll_callback = callback;
}

bool CondVar::WaitFor(Mutex* mutex, uint32_t micros) {
	return Sleep(mutex, &micros);
}

} // namespace Common
