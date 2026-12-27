// The render size when the upscaler works at the game's last pass: it is made for one size, and the game may change to another.
#pragma once
#include <atomic>
#include <cstdint>
#include <optional>

#include "graphics/picture/base/base.h"

namespace Picture::Adapters::Composite {

// Sizes are levels of the grid that the render presets use (titles/renderSize.h, which also follows the sizes a start has written); a size that
// is none is below 0. The upscaler has to start again for another size, so it follows only what lasts. The frames' lock is held, except where
// it says any thread.
class RenderSizeFollower {
public:
	// The player has changed the render size in the game. Followed after kFramesToFollow frames of it in a row, if the TAA works at it
	// throughout (`whole`). Also above the output he has chosen: the upscaler then writes 4K (upscale/imageLayout.cpp, KeptForRender).
	static constexpr unsigned kFramesToFollow = 30;
	std::optional<int>        Live(int seen, int current, bool whole);

	// A frame of a size the upscaler was not made for goes without it. After kFramesToSay of them in a row the player is told. The row ends
	// with a frame of the right size, taken or not, and while the game's passes are not checked yet.
	static constexpr unsigned kFramesToSay = 120;
	void                      Refused(Size render);
	void                      EndRefusals() { row_.store(0); } // any thread: also when the player has chosen another upscaler, a new row then
	Size                      RefusedSize() const;             // any thread; 0 x 0: nothing to tell

private:
	int                   candidate_ = -1;
	unsigned              seen_      = 0; // frames of it in a row
	std::atomic<uint64_t> row_ {0};       // of refused frames: how many << 32, the last one's width << 16 | height
};

} // namespace Picture::Adapters::Composite
