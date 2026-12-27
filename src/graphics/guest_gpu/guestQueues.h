#ifndef EMULATOR_GRAPHICS_GUEST_GPU_GUESTQUEUES_H_
#define EMULATOR_GRAPHICS_GUEST_GPU_GUESTQUEUES_H_

#include <cstdint>

namespace Libs::Graphics {

// The queue numbers a title submits to. 0x20 + n are its compute queues: 7 pipes of 8 queues, and one more, 0x58. A PS5
// (13.40, calls made inside a title, frankea in AnyPS5 PR 7965) ran a buffer on 0x20, 0x30, 0x40, 0x50, 0x57 and 0x58; 0x1F
// faulted in its driver; nothing above 0x58 was tried.
inline constexpr uint32_t kGuestComputeQueueBase  = 0x20u;
inline constexpr uint32_t kGuestComputeQueueCount = 7u * 8u + 1u;
constexpr bool IsGuestComputeQueue(uint32_t queue) {
	return queue >= kGuestComputeQueueBase && queue - kGuestComputeQueueBase < kGuestComputeQueueCount;
}

// Where a queue context's buffer runs (sceAgcDriverSubmitCommandBuffer).
// Unknown: the submit calls that take a queue context run it on the main graphics queue; what was measured is the calls that
// take a compute queue's number.
enum class GuestQueueKind { Graphics, Compute, Unknown };
constexpr GuestQueueKind GuestQueueKindOf(uint32_t queue) {
	return queue == 0u ? GuestQueueKind::Graphics : IsGuestComputeQueue(queue) ? GuestQueueKind::Compute : GuestQueueKind::Unknown;
}

} // namespace Libs::Graphics

#endif
