#include "graphics/guest_gpu/command_processor/pm4Dispatch.h"

namespace Libs::Graphics {

namespace {

constexpr auto MakeOpcodeDispatchTable() {
	std::array<cp_op_parser_func_t, 256> table {};

	table[Pm4::IT_NOP]                       = CpOpNop;
	table[Pm4::IT_SET_BASE]                  = CpOpSkip;
	table[Pm4::IT_CLEAR_STATE]               = CpOpSkip;
	table[Pm4::IT_INDEX_BASE]                = CpOpSkip;
	table[Pm4::IT_INDEX_BUFFER_SIZE]         = CpOpSkip;
	table[Pm4::IT_DISPATCH_DIRECT]           = CpOpSkip;
	table[Pm4::IT_DISPATCH_INDIRECT]         = CpOpSkip;
	table[Pm4::IT_DRAW_INDIRECT]             = CpOpSkip;
	table[Pm4::IT_DRAW_INDEX_INDIRECT]       = CpOpSkip;
	table[Pm4::IT_DRAW_INDIRECT_MULTI]       = CpOpSkip;
	table[Pm4::IT_DRAW_INDEX_INDIRECT_MULTI] = CpOpSkip;
	table[Pm4::IT_DRAW_INDEX_2]              = CpOpSkip;
	table[Pm4::IT_DRAW_INDEX_OFFSET_2]       = CpOpSkip;
	table[Pm4::IT_DRAW_INDEX_MULTI_INST]     = CpOpSkip;
	table[Pm4::IT_PFP_SYNC_ME]               = CpOpSkip;
	table[Pm4::IT_INDEX_TYPE]                = CpOpSkip;
	table[Pm4::IT_NUM_INSTANCES]             = CpOpSkip;
	table[Pm4::IT_DRAW_INDEX_AUTO]           = CpOpSkip;
	table[Pm4::IT_COND_EXEC]                 = CpOpCondExec;
	table[Pm4::IT_CONTEXT_CONTROL]           = CpOpSkip;
	table[Pm4::IT_ATOMIC_MEM]                = CpOpAtomicMem;
	table[Pm4::IT_SET_PREDICATION]           = CpOpSetPredication;
	table[Pm4::IT_WRITE_DATA]                = CpOpWriteData;
	table[Pm4::IT_WAIT_REG_MEM]              = CpOpWaitRegMem32;
	table[Pm4::IT_INDIRECT_BUFFER]           = CpOpIndirectBuffer;
	table[Pm4::IT_COPY_DATA]                 = CpOpCopyData;
	table[Pm4::IT_EVENT_WRITE]               = CpOpSkip;
	table[Pm4::IT_DMA_DATA]                  = CpOpSkip;
	table[Pm4::IT_ACQUIRE_MEM]               = CpOpSkip;
	table[Pm4::IT_RELEASE_MEM]               = CpOpReleaseMem;
	table[Pm4::IT_MEM_SEMAPHORE]             = CpOpMemSemaphore;
	table[Pm4::IT_REWIND]                    = CpOpRewind;
	table[Pm4::IT_SET_CONTEXT_REG]           = CpOpSkip;
	table[Pm4::IT_SET_SH_REG]                = CpOpSkip;
	table[Pm4::IT_SET_UCONFIG_REG]           = CpOpSkip;
	table[Pm4::IT_SET_UCONFIG_REG_INDEX]     = CpOpSkip;
	table[Pm4::IT_SET_CONTEXT_REG_INDIRECT]  = CpOpSkip;
	table[Pm4::IT_SET_SH_REG_INDIRECT]       = CpOpSkip;
	table[Pm4::IT_SET_UCONFIG_REG_INDIRECT]  = CpOpSkip;
	table[Pm4::IT_GET_LOD_STATS]             = CpOpGetLodStats;
	table[Pm4::IT_WAIT_REG_MEM_64]           = CpOpWaitRegMem64;

	return table;
}

constexpr auto MakeCustomOpcodeDispatchTable() {
	std::array<cp_op_parser_func_t, Pm4::R_NUM> table {};

	table[Pm4::R_DISPATCH_RESET] = CpOpSkip;
	table[Pm4::R_PUSH_MARKER]    = CpOpSkip;
	table[Pm4::R_POP_MARKER]     = CpOpSkip;
	table[Pm4::R_CONTEXT_STATE]  = CpOpSkip;
	table[Pm4::R_PSSR]           = CpOpSkip;

	return table;
}

} // namespace

constinit const std::array<cp_op_parser_func_t, 256> g_cp_op_func = MakeOpcodeDispatchTable();
constinit const std::array<cp_op_parser_func_t, Pm4::R_NUM> g_cp_op_custom_func =
    MakeCustomOpcodeDispatchTable();

} // namespace Libs::Graphics
