#ifndef KERNEL_BARRIER_H_
#define KERNEL_BARRIER_H_

#include "common/abi.h"

#include <cstdint>

// Thread barriers. What they answer is FreeBSD 11's libthr (lib/libthr/thread/thr_barrier.c and thr_barrierattr.c), which the
// console's library is made from. Measured on a PS5: a barrier of one lets its thread through, again and again (12.40,
// obSCEne's log); the thread that completes the count gets -1 from the sce call as well, and a missing name is no error
// (11.60, a program of its own, AnyPS5's notes on libkernel_sys).

namespace Libs::LibKernel {

struct PthreadBarrierPrivate;
struct PthreadBarrierattrPrivate;

using PthreadBarrier     = PthreadBarrierPrivate*;
using PthreadBarrierattr = PthreadBarrierattrPrivate*;

int KYTY_SYSV_ABI PthreadBarrierInit(PthreadBarrier* barrier, const PthreadBarrierattr* attr, uint32_t count, const char* name);
int KYTY_SYSV_ABI PthreadBarrierDestroy(PthreadBarrier* barrier);
int KYTY_SYSV_ABI PthreadBarrierWait(PthreadBarrier* barrier);
int KYTY_SYSV_ABI PthreadBarrierattrInit(PthreadBarrierattr* attr);
int KYTY_SYSV_ABI PthreadBarrierattrDestroy(PthreadBarrierattr* attr);
int KYTY_SYSV_ABI PthreadBarrierattrGetpshared(const PthreadBarrierattr* attr, int* pshared);
int KYTY_SYSV_ABI PthreadBarrierattrSetpshared(PthreadBarrierattr* attr, int pshared);

} // namespace Libs::LibKernel

namespace Libs::Posix {

int KYTY_SYSV_ABI pthread_barrier_init(LibKernel::PthreadBarrier* barrier, const LibKernel::PthreadBarrierattr* attr, uint32_t count);
int KYTY_SYSV_ABI pthread_barrier_destroy(LibKernel::PthreadBarrier* barrier);
int KYTY_SYSV_ABI pthread_barrier_wait(LibKernel::PthreadBarrier* barrier);
int KYTY_SYSV_ABI pthread_barrierattr_init(LibKernel::PthreadBarrierattr* attr);
int KYTY_SYSV_ABI pthread_barrierattr_destroy(LibKernel::PthreadBarrierattr* attr);
int KYTY_SYSV_ABI pthread_barrierattr_getpshared(const LibKernel::PthreadBarrierattr* attr, int* pshared);
int KYTY_SYSV_ABI pthread_barrierattr_setpshared(LibKernel::PthreadBarrierattr* attr, int pshared);

} // namespace Libs::Posix

#endif /* KERNEL_BARRIER_H_ */
