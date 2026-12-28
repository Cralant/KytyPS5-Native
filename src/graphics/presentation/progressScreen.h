#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_PROGRESSSCREEN_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_PROGRESSSCREEN_H_

namespace Libs::Graphics {

// `kyty_emulator --progress-screen <status file>`: a full-screen window, for a one-time setup's progress before a game
// (kytyps5-run.sh: HLX DLSS's first build) and for the reason a game ended for. The file holds KEY=VALUE lines (NoticeStatus,
// noticeScreen.h). Under gamescope it marks its window like the videos (KYTY_GAMESCOPE_APPID).
int ShowProgressScreen(const char* status_path);

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_PROGRESSSCREEN_H_
