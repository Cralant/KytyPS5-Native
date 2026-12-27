#ifndef GRAPHICS_GUEST_GPU_COMMAND_PROCESSOR_COMMAND_PROCESSOR_H
#define GRAPHICS_GUEST_GPU_COMMAND_PROCESSOR_COMMAND_PROCESSOR_H

#include "common/assert.h"
#include "graphics/host_gpu/renderer/commandScheduler.h"
#include "graphics/host_gpu/renderer/renderContext.h"

#include <cstdint>
#include <span>
#include <vector>

namespace Libs::Graphics {

bool TestWaitRegMemValue(uint64_t value, uint64_t ref, uint64_t mask, uint32_t func);

enum class Pm4ProcessResult { Complete, Blocked };

class Pm4Execution {
public:
	[[nodiscard]] bool MadeProgress() const noexcept { return m_made_progress; }
	// The packet the processor stopped at (nullptr when done) and the dwords left from it.
	[[nodiscard]] std::span<const uint32_t> Cursor() const noexcept {
		if (m_buffer_stack.empty()) {
			return {};
		}
		const auto& c = m_buffer_stack.back();
		return c.offset_dw < c.commands.size() ? c.commands.subspan(c.offset_dw) : std::span<const uint32_t> {};
	}

private:
	friend class CommandProcessor;

	struct BufferCursor {
		std::span<const uint32_t> commands;
		uint32_t                  offset_dw = 0;
	};

	std::vector<BufferCursor> m_buffer_stack;
	std::span<const uint32_t> m_next_buffer;
	bool                      m_chain         = false;
	bool                      m_suspended     = false;
	bool                      m_made_progress = false;
};

class CommandProcessor {
public:
	CommandProcessor(RenderContext& renderer, int interrupt_event_id)
	    : m_renderer(renderer), m_interrupt_event_id(interrupt_event_id) {}
	~CommandProcessor() = default;

	KYTY_CLASS_NO_COPY(CommandProcessor);

	void Reset();
	void BufferInit();
	void BufferFlush();
	void BufferWait();

	void ReleaseMem(uint32_t data_sel, uint32_t interrupt_selector, void* address, uint64_t data,
	                uint32_t interrupt_context_id);
	void Flip(int handle, int index, int flip_mode, int64_t flip_arg);
	void PrepareCpuFlip(uint64_t request_id);
	// GuestGpu::SubmitEopFlip on the GPU thread: the flip request and its recording, as Flip() does.
	void EopFlip(int handle, int index, int flip_mode, int64_t flip_arg);
	// GuestGpu::SubmitEopFlipRequest on the GPU thread: the recording of a flip reserved earlier.
	void EopFlipRequest(uint64_t request_id);
	// The presenter's passes of the reserved EOP flip `ctx`, ahead of its interrupt (GuestGpu::SubmitEopFlipAhead).
	void EopFlipAhead(uint32_t ctx);
	// libSceAgc's WaitUntilSafeForRendering (Pm4::KYTY_WAIT_FLIP_PAD_MAGIC): only flip requests older
	// than `watermark` (NextFlipRequestId() when the wait was recorded) hold the buffer, and of the GPU
	// (SetFlip) flips only those whose release ran before the wait: VideoOut's EopFlipOrder() <= `eop_mark`
	// (UINT64_MAX: every released one). See VideoOutDriver::IsSafeForRendering.
	bool WaitFlipDone(uint32_t video_out_handle, uint32_t display_buffer_index, uint64_t watermark, uint64_t eop_mark);
	// VideoOutDriver::EopFlipOrder(): how many flip releases have run, the mark of a WaitUntilSafe pad.
	[[nodiscard]] uint64_t VideoOutEopFlipOrder() const;
	// Whether `address` is a VideoOut display buffer label (its WAIT_REG_MEM_64 is WaitFlipDone's).
	[[nodiscard]] bool IsVideoOutBufferLabel(uint64_t address) const;

	void WaitForRewind(bool valid);

	template <typename T>
	void WaitRegMem(uint32_t func, const T* addr, T ref, T mask, uint32_t wait_op);
	void MemSemaphore(uint64_t* counter, bool signal, bool write);
	void WriteData(uint32_t* dst, const uint32_t* src, uint32_t dw_num, uint32_t write_control);
	void WriteReferenceClock(uint64_t dst_address, uint32_t num_bytes);
	void SetPredication(uint32_t condition, uint32_t op, uint32_t wait_op,
	                    const volatile void* address);
	[[nodiscard]] bool ShouldSkipPredicatedPackets() const { return m_predicate_skip; }

	Pm4ProcessResult Process(Pm4Execution& execution, std::span<const uint32_t> commands);
	void             ProcessIndirectBuffer(std::span<const uint32_t> commands, bool chain);

	// Flip requests from this id on are newer than the command buffer being processed (WaitFlipDone).
	void SetFlipWatermark(uint64_t watermark) { m_flip_watermark = watermark; }

	[[nodiscard]] bool IsAsyncComputeQueue() const { return m_interrupt_event_id >= 0x20; }

private:
	void ProcessPm4(Pm4Execution& execution);
	void SuspendPm4();
	CommandScheduler&   GetScheduler() const { return m_renderer.GetCommandScheduler(); }
	CommandBuffer&      CurrentBuffer() { return GetScheduler().Current(); }

	RenderContext& m_renderer;
	const int      m_interrupt_event_id;
	uint64_t       m_flip_watermark              = UINT64_MAX;
	bool           m_predicate_skip              = false;
};

} // namespace Libs::Graphics

#endif // GRAPHICS_GUEST_GPU_COMMAND_PROCESSOR_COMMAND_PROCESSOR_H
