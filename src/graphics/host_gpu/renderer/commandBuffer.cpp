#include "graphics/host_gpu/renderer/commandBuffer.h"

#include "graphics/host_gpu/renderer/commandScheduler.h"

namespace Libs::Graphics {

CommandBuffer::CommandBuffer(CommandScheduler& scheduler)
    : m_context(scheduler.Context()), m_graphics(scheduler.Graphics()) {}

vk::CommandBuffer CommandBuffer::Handle() const {
	EXIT_IF(IsInvalid());
	m_used = true;
	return m_buffer;
}

void CommandBuffer::Begin() {
	vk::CommandBufferBeginInfo begin_info {};
	begin_info.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
	EXIT_NOT_IMPLEMENTED(Handle().begin(&begin_info) != vk::Result::eSuccess);
	m_used = false;
}

void CommandBuffer::End() const {
	EXIT_NOT_IMPLEMENTED(Handle().end() != vk::Result::eSuccess);
}

} // namespace Libs::Graphics
