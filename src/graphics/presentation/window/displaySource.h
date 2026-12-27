// A title's display buffer as the presenter reads it: straight from guest memory, detiled into a linear buffer.
#pragma once
#include "common/common.h"
#include "graphics/host_gpu/renderer/cache/streamBuffer.h"
#include "graphics/host_gpu/renderer/image/tiler.h"

#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace Libs::Graphics {

// KYTY_PRESENT_DIRECT_DETILE (on in native primary mode, =0 turns it off): the presenter takes a display buffer through
// DisplaySource. Off, it goes through a mirror copy and an image of the Vulkan renderer's texture cache first, two more
// full-screen passes on the graphics queue.
bool PresentDirectDetile();

// Linear pixels of a display buffer: tiler scratch, or the source itself when its layout is linear. To be consumed by
// the next command of the command buffer it was made in.
struct DisplayUpload {
	vk::Buffer                       buffer = nullptr;
	uint64_t                         offset = 0;
	uint64_t                         size   = 0;
	std::vector<vk::BufferImageCopy> copies;
};

// The buffer's bytes come from the native path's exported buffers (dma-bufs, imported once each): read in place when
// they are one piece, gathered into a mirror when they are more. Where the import is not possible the CPU uploads them.
// It keeps no image and watches no memory: every flip reads the buffer anew.
// Used with the render mutex held, its work is recorded into the scheduler's current command buffer.
class DisplaySource final {
public:
	DisplaySource(GraphicContext& graphics, CommandScheduler& scheduler);
	~DisplaySource();
	KYTY_CLASS_NO_COPY(DisplaySource);

	// False, with nothing recorded, for a buffer it does not handle: compressed, multisampled, layered or with mipmaps.
	[[nodiscard]] bool Detile(const ImageInfo& info, DisplayUpload* out);
	// A flip that went another way (the presenter's tiled and DCC imports): after kIdleFlips of them in a row the memory
	// for the copies here is given back. The next Detile makes it anew.
	void Idle();
	// Drops the imports of the exported buffers with these inodes (a plain display copy given back: an import keeps its
	// buffer alive) and the mirror, behind the GPU. Returns the bytes dropped.
	uint64_t Forget(const std::vector<uint64_t>& inodes);

private:
	static constexpr uint32_t kIdleFlips = 120;

	struct Imported {
		vk::Buffer       buffer;
		vk::DeviceMemory memory;
		uint64_t         size = 0;
	};

	[[nodiscard]] vk::Buffer                      Import(int fd, uint64_t bo_size);
	[[nodiscard]] std::pair<vk::Buffer, uint64_t> FromNative(uint64_t vaddr, uint64_t size);
	[[nodiscard]] std::pair<vk::Buffer, uint64_t> FromCpu(uint64_t vaddr, uint64_t size);
	template <typename T>
	void DropLater(std::unique_ptr<T>& buffer);

	GraphicContext&               m_graphics;
	CommandScheduler&             m_scheduler;
	StreamBuffer                  m_params; // the tiler's parameters, below 1 KiB a flip
	std::unique_ptr<TileManager>  m_tiler;
	std::map<uint64_t, Imported>  m_imports; // by the dma-buf's inode
	std::unique_ptr<Buffer>       m_mirror;
	std::unique_ptr<StreamBuffer> m_upload; // made at the first upload by the CPU, freed at the first native read
	uint32_t                      m_idle = 0;
};

} // namespace Libs::Graphics
