#ifndef COMMON_CANCELWAIT_H_
#define COMMON_CANCELWAIT_H_

#include "common/common.h"

#if KYTY_PLATFORM != KYTY_PLATFORM_WINDOWS
#include <pthread.h>
#endif

// A guest thread is canceled as its host thread is: the cancel takes effect in the next host call that is a cancellation point,
// and the thread is unwound from there to its start. Kyty is built without exceptions, so no destructor runs on that way: a lock
// the thread holds by a guard stays locked, a count it raised stays raised. A wait therefore says which of the two it is.
// Which wait is which follows FreeBSD 11 (pthread_testcancel(3)). NOT CONFIRMED on a console (G348): assumed is that its library
// kept FreeBSD's cancellation points.
namespace Common {

// For a wait that is no cancellation point for the title: no cancel takes effect while this lives. One that comes meanwhile
// waits for the thread's next cancellation point.
class NoCancel {
public:
#if KYTY_PLATFORM != KYTY_PLATFORM_WINDOWS
	NoCancel() { pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &m_previous); }
	~NoCancel() { pthread_setcancelstate(m_previous, nullptr); }
#else
	NoCancel() = default;
	~NoCancel() {}
#endif

	KYTY_CLASS_NO_COPY(NoCancel);

private:
	int m_previous = 0;
};

// For one that is: `sleep` may be left by a cancel. `canceled(arg)` then runs on the thread, with the locks held that are held
// after any sleep, and gives back what the wait has taken: the thread does not come back to it.
template <typename Sleep>
void SleepOrCancel(Sleep&& sleep, void (*canceled)(void*), void* arg) {
#if KYTY_PLATFORM != KYTY_PLATFORM_WINDOWS
	pthread_cleanup_push(canceled, arg);
	sleep();
	pthread_cleanup_pop(0);
#else
	(void)canceled;
	(void)arg;
	sleep();
#endif
}

} // namespace Common

#endif /* COMMON_CANCELWAIT_H_ */
