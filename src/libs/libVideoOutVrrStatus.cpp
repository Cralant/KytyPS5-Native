#include "common/abi.h"
#include "graphics/presentation/videoOut.h"
#include "libs/errno.h"
#include "libs/libs.h"
#include "loader/symbolDatabase.h"

#include <cinttypes>

namespace Libs::LibGen5::VrrStatus {

LIB_VERSION("VideoOutVrrStatus", 1, "VideoOut", 1, 1);

static KYTY_SYSV_ABI int VideoOutVrrStatus_kP2L8t3j_aM() {
	// sceVideoOutAddVrrStatusFlagsPrivilege. The observed guest calls pass no arguments and want success. Whether a console leaves the VRR bits out of the
	// status without it is not known.
	return OK;
}

static KYTY_SYSV_ABI int VideoOutVrrStatus_LibwuIonIBw(LibKernel::EventQueue::KernelEqueue eq,
                                                       int handle, void* udata) {
	PRINT_NAME();

	LOGF("\t eq     = 0x%016" PRIx64 "\n", static_cast<uint64_t>(eq));
	LOGF("\t handle = %d\n", handle);
	LOGF("\t udata  = 0x%016" PRIx64 "\n", reinterpret_cast<uint64_t>(udata));

	return VideoOut::VideoOutAddVrrStatusEvent(eq, handle, udata);
}

static KYTY_SYSV_ABI int VideoOutVrrStatus__q_vbO859Tw(LibKernel::EventQueue::KernelEqueue eq,
                                                       int                                 handle) {
	PRINT_NAME();

	LOGF("\t eq     = 0x%016" PRIx64 "\n", static_cast<uint64_t>(eq));
	LOGF("\t handle = %d\n", handle);

	return VideoOut::VideoOutDeleteVrrStatusEvent(eq, handle);
}

static KYTY_SYSV_ABI int VideoOutVrrStatus_gWT7X8H0bYs(int handle, void* status) {
	PRINT_NAME();

	LOGF("\t handle = %d\n", handle);
	LOGF("\t status = 0x%016" PRIx64 "\n", reinterpret_cast<uint64_t>(status));

	return VideoOut::VideoOutGetOutputStatusWithVrr(handle, status);
}

LIB_DEFINE(InitVideoOutVrrStatus_1) {
	LIB_FUNC("kP2L8t3j-aM", VideoOutVrrStatus_kP2L8t3j_aM);
	LIB_FUNC("LibwuIonIBw", VideoOutVrrStatus_LibwuIonIBw);
	LIB_FUNC("-q-vbO859Tw", VideoOutVrrStatus__q_vbO859Tw);
	LIB_FUNC("gWT7X8H0bYs", VideoOutVrrStatus_gWT7X8H0bYs);
}

} // namespace Libs::LibGen5::VrrStatus
