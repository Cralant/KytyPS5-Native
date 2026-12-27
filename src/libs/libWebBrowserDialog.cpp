#include "common/abi.h"
#include "common/liveFlags.h"
#include "libs/libs.h"
#include "loader/symbolDatabase.h"

namespace Libs {

LIB_VERSION("WebBrowserDialog", 1, "WebBrowserDialog", 1, 1);

namespace WebBrowserDialog {

constexpr int WEB_BROWSER_DIALOG_STATUS_NONE = 0;

static int KYTY_SYSV_ABI WebBrowserDialogGetStatus() {
	PRINT_NAME();

	return WEB_BROWSER_DIALOG_STATUS_NONE;
}

// There is no browser to show. An error, which three titles' code takes for "it did not open"; a success made them wait for the status and then
// read a result nobody had written. The number is ours: what a console answers when it cannot open one is not known, and no title read looks
// at more than the sign.
constexpr int WEB_BROWSER_DIALOG_ERROR_NOT_SUPPORTED = static_cast<int>(0x80b8000fu);

static int KYTY_SYSV_ABI WebBrowserDialogOpen(const void* /*param*/) {
	PRINT_NAME();
	Common::Live::StatOnce("webbrowser", "[dialog] the title wants to show a web page: Kyty has no browser, error returned");

	return WEB_BROWSER_DIALOG_ERROR_NOT_SUPPORTED;
}

static int KYTY_SYSV_ABI WebBrowserDialogOpenForPredeterminedContent(const void* param, const void* /*domains*/) {
	return WebBrowserDialogOpen(param);
}

} // namespace WebBrowserDialog

LIB_DEFINE(InitWebBrowserDialog_1) {
	LIB_FUNC("CFTG6a8TjOU", WebBrowserDialog::WebBrowserDialogGetStatus);
	LIB_FUNC("h1dR-t5ISgg", WebBrowserDialog::WebBrowserDialogGetStatus);
	LIB_FUNC("FraP7debcdg", WebBrowserDialog::WebBrowserDialogOpen);
	LIB_FUNC("O7dIZQrwVFY", WebBrowserDialog::WebBrowserDialogOpenForPredeterminedContent);
}

} // namespace Libs
