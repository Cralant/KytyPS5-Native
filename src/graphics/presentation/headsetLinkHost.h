#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLINKHOST_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLINKHOST_H_

#include "graphics/host_gpu/vulkanCommon.h"
#include "graphics/presentation/headsetLink.h"

#include <atomic>
#include <functional>
#include <memory>
#include <span>
#include <string>

namespace Libs::Graphics {
struct GraphicContext;
struct VulkanImage;
} // namespace Libs::Graphics

// The emulator's end of the link to a headset app on another machine (headsetLink.h): the socket, and the coding of the
// pictures with PyroWave (Hans-Kristian Arntzen, MIT), which is loaded when the link is asked for.
namespace Libs::Vr::Link {

class Host {
public:
	static constexpr int SLOTS = 3;

	// Listens on this machine only (127.0.0.1); an app elsewhere comes through a tunnel, which also decides who may.
	// Null, with the reason in `why`, without a port or the codec.
	static std::unique_ptr<Host> Open(Graphics::GraphicContext& graphics, uint16_t port, std::string& why);
	virtual ~Host() = default;

	// Waits for an app and its greeting while `run` holds.
	virtual bool Accept(Hello& hello, const std::atomic_bool& run) = 0;
	// Makes the images for pictures up to this size, which the codec shares, in `slots`, and the codec's device when there is none. The caller has
	// made sure that the images there are not in use any more.
	virtual bool MakeImages(uint32_t width, uint32_t height, Graphics::VulkanImage* const (&slots)[SLOTS]) = 0;
	// Hands on every State the app sends, until the connection ends: poses are poses then, triggers and sticks within their range. On a thread
	// of its own.
	virtual void Listen(const std::function<void(const State&)>& got) = 0;
	// Waits a while for the app to have picture `number`; true when it has. Without this pictures would queue on the way.
	virtual bool WaitReceived(uint64_t number) = 0;
	// Codes the picture in slot `slot`, whose pixels are complete, in at most `bytes` (0: black, nothing is coded), and sends it. False when the connection is gone.
	virtual bool Send(int slot, Picture& picture, std::span<const uint16_t> tables, uint32_t bytes) = 0;
	// From the thread that sends pictures.
	virtual bool SendVibrate(const Vibrate& v) = 0;
	// Stereo samples. From any thread; may wait for a picture that is on its way out.
	virtual bool SendSound(uint32_t rate, std::span<const int16_t> stereo) = 0;
	// A part of the emulator's menu, coded (overlayCode.h); without bytes: that there is nothing to show.
	virtual bool SendOverlay(const Overlay& overlay, std::span<const uint8_t> code) = 0;
	// Ends the connection; Listen and Send return.
	virtual void Hang() = 0;
	// Frees the images, the coder and its device, all of which only an app needs: when it has gone, and before the emulator's device goes. The
	// next app gets new ones. The caller has made sure that the images are not in use any more.
	virtual void Close(Graphics::VulkanImage* const (&slots)[SLOTS]) = 0;
};

} // namespace Libs::Vr::Link

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLINKHOST_H_
