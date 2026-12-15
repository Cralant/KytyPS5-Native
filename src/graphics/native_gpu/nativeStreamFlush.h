#ifndef EMULATOR_SRC_GRAPHICS_NATIVE_GPU_NATIVESTREAMFLUSH_H_
#define EMULATOR_SRC_GRAPHICS_NATIVE_GPU_NATIVESTREAMFLUSH_H_

namespace Libs::Graphics::NativeGpu {

enum class StreamContAction {
	Skip,
	EmitClosingChunk,
	BreakInFence,
	BreakVa,
	BreakAge,
	BreakHandles,
	NormalChunk,
};

struct StreamContInputs {
	bool batch_empty     = false;
	bool closing         = false;
	bool aged            = false;
	bool in_fence        = false;
	bool va_stale        = false;
	bool handles_changed = false;
};

// Decide how Shadow::StreamFlushLocked handles a StreamState::Cont flush.
// When batch is empty and the stream is closing or aged, emit an explicit closing
// chunk (AppendStreamDoneLocked + CP shadowing off) instead of a va=0 trampoline close,
// so kStreamDoneOffset advances to kStreamFlagOffset and the watchdog sees stream_parked.
inline StreamContAction DecideStreamContFlush(const StreamContInputs& in) {
	if (in.batch_empty) {
		if (!in.closing && !in.aged) {
			return StreamContAction::Skip;
		}
		return StreamContAction::EmitClosingChunk;
	}
	if (in.in_fence) {
		return StreamContAction::BreakInFence;
	}
	if (in.va_stale) {
		return StreamContAction::BreakVa;
	}
	if (in.aged && !in.closing) {
		return StreamContAction::BreakAge;
	}
	if (in.handles_changed) {
		return StreamContAction::BreakHandles;
	}
	return StreamContAction::NormalChunk;
}

} // namespace Libs::Graphics::NativeGpu

#endif // EMULATOR_SRC_GRAPHICS_NATIVE_GPU_NATIVESTREAMFLUSH_H_
