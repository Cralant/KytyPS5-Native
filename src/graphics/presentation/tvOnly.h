#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_TVONLY_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_TVONLY_H_

#include "imgui.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace Libs::Graphics {

// Marks what is drawn into the background's list while it lives as meant for the TV alone: it is taken out of the headset's picture
// (systemOverlay.cpp). Present thread.
class TvOnly {
public:
	explicit TvOnly(ImDrawList* background): m_list(background), m_first(background->VtxBuffer.Size) {}
	~TvOnly() { s_marked.emplace_back(m_first, m_list->VtxBuffer.Size); }
	TvOnly(const TvOnly&)            = delete;
	TvOnly& operator=(const TvOnly&) = delete;

	static void NewFrame() { s_marked.clear(); }
	static void TakeOut(ImDrawList& background) {
		for (const auto& [first, end]: s_marked) {
			for (int i = first; i < std::min(end, background.VtxBuffer.Size); i++) {
				background.VtxBuffer[i].col = 0;
			}
		}
	}

private:
	ImDrawList* m_list;
	int         m_first;
	static inline std::vector<std::pair<int, int>> s_marked; // vertices of this frame: the first, and the one after the last
};

// The sheet behind a card or a dialog, which darkens the game. In the room it would be a black sheet in front of the title's picture, and the cards are
// solid without it.
inline void DimBehind(ImDrawList* background, ImVec2 display, int alpha) {
	const TvOnly mark(background);
	background->AddRectFilled({0.0f, 0.0f}, display, IM_COL32(0, 0, 0, alpha));
}

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_TVONLY_H_
