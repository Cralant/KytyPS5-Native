#include "kernel/barrier.h"

#include "common/common.h"
#include "common/hostException.h"
#include "common/logging/log.h"
#include "kernel/longWait.h"
#include "kernel/waitSlot.h"
#include "libs/errno.h"
#include "libs/libs.h"

#include <chrono>
#include <cinttypes>
#include <mutex>
#include <vector>

namespace Libs::LibKernel {

LIB_NAME("libkernel", "libkernel");

namespace {

constexpr int BARRIER_SERIAL_THREAD = -1;
constexpr int PROCESS_PRIVATE       = 0;
constexpr int PROCESS_SHARED        = 1;

#if KYTY_PLATFORM == KYTY_PLATFORM_LINUX
using SignalBlock = Common::HostException::GuestSignalDispatchBlock;
#else
struct SignalBlock {
	~SignalBlock() {}
};
#endif

} // namespace

struct PthreadBarrierattrPrivate {
	int pshared = PROCESS_PRIVATE;
};

// The waiting threads, each with its slot on its own stack. The thread that completes the count empties the queue and
// releases them, and a released thread does not come back to the barrier: it may destroy it at once, and the next round
// does not mix with this one. Bound: the title's threads.
// Under the lock no guest signal runs, so a thread a handler keeps waiting does not keep the others out.
struct PthreadBarrierPrivate {
	explicit PthreadBarrierPrivate(uint32_t threads): count(threads) {}

	const uint32_t         count;
	std::mutex             mutex;
	std::vector<WaitSlot*> waiting;
};

int KYTY_SYSV_ABI PthreadBarrierInit(PthreadBarrier* barrier, const PthreadBarrierattr* /*attr*/, uint32_t count, const char* name) {
	PRINT_NAME();

	LOGF("\t name  = %s\n"
	     "\t count = %" PRIu32 "\n",
	     name != nullptr ? name : "", count);

	if (barrier == nullptr || count == 0) {
		return KERNEL_ERROR_EINVAL;
	}
	// The attribute only says whether other processes use the barrier, and there are none.
	*barrier = new PthreadBarrierPrivate(count);
	return OK;
}

int KYTY_SYSV_ABI PthreadBarrierDestroy(PthreadBarrier* barrier) {
	PRINT_NAME();

	if (barrier == nullptr || *barrier == nullptr) {
		return KERNEL_ERROR_EINVAL;
	}
	auto* const gone = *barrier;
	{
		SignalBlock     no_signal;
		std::lock_guard lock(gone->mutex);
		if (!gone->waiting.empty()) {
			return KERNEL_ERROR_EBUSY;
		}
		*barrier = nullptr;
	}
	delete gone;
	return OK;
}

int KYTY_SYSV_ABI PthreadBarrierWait(PthreadBarrier* barrier) {
	if (barrier == nullptr || *barrier == nullptr) {
		return KERNEL_ERROR_EINVAL;
	}
	auto* const object = *barrier;
	LongWait    long_wait("barrier_wait", object, __builtin_return_address(0));
	WaitSlot    slot;
	{
		SignalBlock     no_signal;
		WaitWakes       wakes;
		std::lock_guard lock(object->mutex);
		if (object->waiting.size() + 1 >= object->count) {
			for (WaitSlot* waiter: object->waiting) {
				wakes.Release(waiter);
			}
			object->waiting.clear();
			return BARRIER_SERIAL_THREAD;
		}
		object->waiting.push_back(&slot);
	}
	(void)WaitForRelease(&slot, true, 0, std::chrono::steady_clock::now());
	return OK;
}

int KYTY_SYSV_ABI PthreadBarrierattrInit(PthreadBarrierattr* attr) {
	if (attr == nullptr) {
		return KERNEL_ERROR_EINVAL;
	}
	*attr = new PthreadBarrierattrPrivate;
	return OK;
}

int KYTY_SYSV_ABI PthreadBarrierattrDestroy(PthreadBarrierattr* attr) {
	if (attr == nullptr || *attr == nullptr) {
		return KERNEL_ERROR_EINVAL;
	}
	// FreeBSD leaves the freed address in the attribute; cleared, a second destroy is an error and not a second free.
	delete *attr;
	*attr = nullptr;
	return OK;
}

int KYTY_SYSV_ABI PthreadBarrierattrGetpshared(const PthreadBarrierattr* attr, int* pshared) {
	if (attr == nullptr || *attr == nullptr) {
		return KERNEL_ERROR_EINVAL;
	}
	*pshared = (*attr)->pshared;
	return OK;
}

int KYTY_SYSV_ABI PthreadBarrierattrSetpshared(PthreadBarrierattr* attr, int pshared) {
	if (attr == nullptr || *attr == nullptr || (pshared != PROCESS_PRIVATE && pshared != PROCESS_SHARED)) {
		return KERNEL_ERROR_EINVAL;
	}
	(*attr)->pshared = pshared;
	return OK;
}

} // namespace Libs::LibKernel

namespace Libs::Posix {

int KYTY_SYSV_ABI pthread_barrier_init(LibKernel::PthreadBarrier* barrier, const LibKernel::PthreadBarrierattr* attr, uint32_t count) {
	return POSIX_PTHREAD_CALL(LibKernel::PthreadBarrierInit(barrier, attr, count, nullptr));
}

int KYTY_SYSV_ABI pthread_barrier_destroy(LibKernel::PthreadBarrier* barrier) {
	return POSIX_PTHREAD_CALL(LibKernel::PthreadBarrierDestroy(barrier));
}

int KYTY_SYSV_ABI pthread_barrier_wait(LibKernel::PthreadBarrier* barrier) {
	const int result = LibKernel::PthreadBarrierWait(barrier);
	return result == OK || result == LibKernel::BARRIER_SERIAL_THREAD ? result : LibKernel::KernelToPosix(result);
}

int KYTY_SYSV_ABI pthread_barrierattr_init(LibKernel::PthreadBarrierattr* attr) {
	return POSIX_PTHREAD_CALL(LibKernel::PthreadBarrierattrInit(attr));
}

int KYTY_SYSV_ABI pthread_barrierattr_destroy(LibKernel::PthreadBarrierattr* attr) {
	return POSIX_PTHREAD_CALL(LibKernel::PthreadBarrierattrDestroy(attr));
}

int KYTY_SYSV_ABI pthread_barrierattr_getpshared(const LibKernel::PthreadBarrierattr* attr, int* pshared) {
	return POSIX_PTHREAD_CALL(LibKernel::PthreadBarrierattrGetpshared(attr, pshared));
}

int KYTY_SYSV_ABI pthread_barrierattr_setpshared(LibKernel::PthreadBarrierattr* attr, int pshared) {
	return POSIX_PTHREAD_CALL(LibKernel::PthreadBarrierattrSetpshared(attr, pshared));
}

} // namespace Libs::Posix
