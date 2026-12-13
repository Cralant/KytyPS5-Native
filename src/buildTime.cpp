// The build line the Home menu shows: version, commit and when this binary was built. Only kyty_emulator links this
// file; the test programs get gameMenu.cpp's weak default (an empty line), so a build's new time does not relink them.
#include "kytyBuildTime.h"
#include "kytyGitVersion.h"

const char* KytyBuildInfo() {
	return "v" KYTY_VERSION " \xc2\xb7 " KYTY_GIT_HASH " \xc2\xb7 built " KYTY_BUILD_TIME;
}
