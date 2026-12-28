// The rows of the Home menu's Graphics tab that wait for Apply, and the order in which they are applied together and taken back.
#pragma once
#include "graphics/picture/control/imageOptions.h"
#include "graphics/picture/control/makoVariant.h"

#include <functional>
#include <string>
#include <vector>

namespace Picture::Control {

struct StagedRows {
	bool                     up = false, fg = false, rr = false, mv = false, out = false; // the Upscaler, Frame generation, Render resolution, MAKO FG variant, Upscale to row
	UpscalerKind             upscaler {};
	FrameGenMode             framegen {};
	RenderResolution::Choice render {};
	MakoVariant::Kind        variant {};
	int                      output = 0; // as ImageSettings::output
	[[nodiscard]] int        Count() const { return static_cast<int>(up) + static_cast<int>(fg) + static_cast<int>(rr) + static_cast<int>(mv) + static_cast<int>(out); }
};
struct LeftOut {
	RowKey      row;
	int         option;
	std::string reason; // a code
};
// Takes out the options that are off in `plan`, that of these rows together.
std::vector<LeftOut> LeaveOut(const Plan& plan, StagedRows* staged);

struct RowSetters { // each is called for its row alone
	std::function<void(const RenderResolution::Choice&)> render;
	std::function<void(UpscalerKind)>                    upscaler;
	std::function<void(FrameGenMode)>                    framegen;
	std::function<void(MakoVariant::Kind)>               variant;
	std::function<void(int)>                             output;
};
// The sizes go first: a table of sizes takes a render size only beside the game's own upscaler, and one of Kyty's then starts for both, once.
void Apply(const StagedRows& rows, const RowSetters& set);
// `before`: the same rows, with what they were. The render size goes last, for the same reason, and the output before the upscaler again.
void Revert(const StagedRows& before, const RowSetters& set);

} // namespace Picture::Control
