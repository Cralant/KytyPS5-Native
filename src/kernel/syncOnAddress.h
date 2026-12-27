#ifndef EMULATOR_INCLUDE_EMULATOR_KERNEL_SYNC_ON_ADDRESS_H_
#define EMULATOR_INCLUDE_EMULATOR_KERNEL_SYNC_ON_ADDRESS_H_

#include "common/abi.h"
#include "common/common.h"

#include <chrono>

namespace Libs::LibKernel::SyncOnAddress {

using signal_poll_func_t = void (*)();

// What a PS5 does (firmware 13.60 and 11.60): OK after a wake, KERNEL_ERROR_EAGAIN when the value already differs,
// KERNEL_ERROR_ETIMEDOUT, KERNEL_ERROR_EFAULT for a null address. Any alignment will do.
// timeout_micros, when given, is what is left of the timeout on return.
int Wait8(volatile uint8_t* address, uint8_t expected, uint32_t* timeout_micros,
          signal_poll_func_t signal_poll = nullptr);
int Wait16(volatile uint16_t* address, uint16_t expected, uint32_t* timeout_micros,
           signal_poll_func_t signal_poll = nullptr);
int Wait32(volatile uint32_t* address, uint32_t expected, uint32_t* timeout_micros,
           signal_poll_func_t signal_poll = nullptr);
int Wait64(volatile uint64_t* address, uint64_t expected, uint32_t* timeout_micros,
           signal_poll_func_t signal_poll = nullptr);
int Wait64(volatile uint64_t* address, uint64_t expected, std::chrono::nanoseconds timeout,
           signal_poll_func_t signal_poll = nullptr);
// Wakes up to `count` waits on this very address (0 or less: one) and tells how many it woke.
int Wake(volatile void* address, int32_t count);
// After a store Kyty made for the GPU (a label), which no title call follows: wakes every wait in the 32-bit word at
// `address`. Costs a fence and a load when nobody waits there: a wait that is not counted yet sees the store.
void WakeStoredWord(volatile void* address);

// True while a thread waits on `address` or on one that shares its queue.
bool HasWaiters(volatile void* address);

// The calling thread ends and may be in a wait: a guest signal's handler that calls scePthreadExit leaves it by neither a
// wake nor a timeout, and its place in the queue is on the stack that goes.
void LeaveWaits();

} // namespace Libs::LibKernel::SyncOnAddress

#endif /* EMULATOR_INCLUDE_EMULATOR_KERNEL_SYNC_ON_ADDRESS_H_ */
