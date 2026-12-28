#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETOVERLAY_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETOVERLAY_H_

#include "common/common.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/presentation/overlayChange.h"

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace Libs::Graphics {
class MasterSemaphore;
} // namespace Libs::Graphics

namespace Libs::Vr {

namespace Link {
class Host;
} // namespace Link

// Kyty's menu, messages, a title's dialogs and keyboard on their way to a headset app (Link::Overlay). The present thread
// draws the overlay a second time into an image here (SystemOverlay::RecordForHeadset); a thread of its own waits for the
// GPU, compares it with what the app has and sends what changed. There is one image: the next picture is drawn once the
// one before is out, so nothing old waits, and the present thread never waits. The memory (25 MB at 1920x1080) is there
// only while something is shown. One of these for each connection.
class HeadsetOverlay {
public:
	struct Target {
		vk::Image     image;
		vk::ImageView view;
		vk::Buffer    buffer; // the picture goes in here, without gaps between the rows
		OverlaySize   size;
	};

	HeadsetOverlay(Graphics::GraphicContext& graphics, Link::Host& link);
	~HeadsetOverlay() = default; // (after Stop)
	KYTY_CLASS_NO_COPY(HeadsetOverlay);
	// Ends the thread and frees the memory. The present thread may still hold the object.
	void Stop();

	// Present thread. Begin: the target, when a picture may be drawn now. Then Fresh: whether what is to be drawn (`key`)
	// differs from what was drawn last; when not, that was all. Else Submitted, with the tick of the commands.
	[[nodiscard]] std::optional<Target> Begin(OverlaySize size);
	[[nodiscard]] bool                  Fresh(uint64_t key, bool wants_input);
	void                                Submitted(Graphics::MasterSemaphore& semaphore, uint64_t tick);
	// The overlay's frame has nothing in it.
	void Nothing();

private:
	enum class State { Free, Drawing, Drawn, Busy };

	void Main();
	bool Make(OverlaySize size);
	void Free();
	bool WaitForGpu(Graphics::MasterSemaphore& semaphore, uint64_t tick, int64_t ms) const; // false: not within that time
	bool Send(bool wants_input);
	void SendGone();

	Graphics::GraphicContext& m_graphics;
	Link::Host&               m_link;

	std::mutex                 m_mutex; // all until the blank line
	std::condition_variable    m_wake;
	State                      m_state   = State::Free;
	bool                       m_run     = true;
	bool                       m_nothing = false;
	OverlaySize                m_want;       // no image of this size yet
	OverlaySize                m_size;       // of the image; 0: none
	int64_t                    m_retry = 0;  // us; no memory: not before
	std::optional<uint64_t>    m_key;
	bool                       m_wants_input = false;
	Graphics::MasterSemaphore* m_semaphore   = nullptr;
	uint64_t                   m_tick        = 0;
	OverlayPace                m_pace;

	// The present thread uses the image, its view and the buffer while Drawing, this object's thread otherwise.
	Graphics::VulkanImage m_image;
	vk::ImageView         m_view;
	vk::Buffer            m_buffer;
	VmaAllocation         m_memory = nullptr;
	const uint8_t*        m_pixels = nullptr;
	std::vector<uint8_t>  m_sent; // what the app has
	std::vector<uint8_t>  m_code;
	OverlayOrder          m_order;
	uint64_t              m_messages = 0, m_bytes = 0, m_pictures = 0;
	float                 m_most_ms = 0.0f;
	std::thread           m_thread; // last: it uses what stands above
};

} // namespace Libs::Vr

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETOVERLAY_H_
