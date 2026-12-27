#define main upstream_probe_main
#include "probe.c"
#undef main
// PROBE_FILL=<offset>:<file>: the file's bytes put into the buffer by the CPU before the job. PROBE_DUMP=<offset>:<bytes>:<file>: the
// buffer's bytes as the CPU sees them after it.
static bool CpuBytes(const char* spec, Bo* bo, bool dump) {
	if (spec == NULL) return true;
	char*        end   = NULL;
	const size_t at    = strtoul(spec, &end, 0);
	size_t       bytes = 0;
	if (dump && *end == ':') bytes = strtoul(end + 1, &end, 0);
	FILE* f = *end == ':' && at < bo->size && bytes <= bo->size - at ? fopen(end + 1, dump ? "wb" : "rb") : NULL;
	if (f == NULL) return false;
	uint8_t* p  = (uint8_t*)bo->cpu + at;
	bool     ok = true;
	if (dump) {
		ok = fwrite(p, 1, bytes, f) == bytes;
	} else {
		bytes = fread(p, 1, bo->size - at, f);
		ok    = bytes != 0;
		FlushCpu(p, bytes);
	}
	return fclose(f) == 0 && ok;
}

static bool RunIntegerLanes(Device* d, Common* c, const uint8_t* code, size_t size, Bo* extra,
                            uint32_t out[64], double timeout_sec, uint32_t vgprs, bool wave32) {
	Bo  dst;
	int r = MemCreate(d, &dst, MEM_GTT, 64 * KiB, NULL);
	if (r == 0) {
		r = BoBind(d, &dst, 0x0200000000ull, 0);
	}
	if (r != 0) {
		printf("  setup failed: %s\n", ErrStr(r));
		BoDestroy(d, &dst);
		return false;
	}
	for (uint32_t i = 0; i < 128; ++i)
		((uint32_t*)dst.cpu)[i] = 0xabc00000u + i;
	memset((uint8_t*)dst.cpu + 1024, 0xee, 64 * 4);
	if (!CpuBytes(getenv("PROBE_FILL"), &dst, false)) {
		printf("  PROBE_FILL not read\n");
		BoDestroy(d, &dst);
		return false;
	}
	LoadCode(c, code, size);
	uint64_t output_va = dst.va + 1024;
	uint32_t ud[4]     = {(uint32_t)dst.va, (uint32_t)(dst.va >> 32), (uint32_t)output_va,
	                      (uint32_t)(output_va >> 32)};
	Dispatch p         = {c->code.va, wave32 ? 32 : 64, vgprs, 4, false, 64, 1, ud};
	Ib       ib        = {.n = 0};
	IbDispatch(&ib, &p);
	IbPad(&ib);
	Bo*      bos[] = {&dst, &c->code, extra};
	uint64_t seq   = 0;
	double   t0    = NowSec();
	r              = Submit(d, &c->ib, &ib, bos, extra != NULL ? 3 : 2, &seq);
	if (r == 0) {
		r = Wait(d, seq, timeout_sec);
	}
	int64_t state = ContextState(d);
	printf("  job: %s after %.1f ms, context state 0x%" PRIx64 "\n",
	       r == 0 ? "signaled" : (r == 1 ? "TIMEOUT" : ErrStr(r)), (NowSec() - t0) * 1e3,
	       (uint64_t)state);
	memcpy(out, (uint8_t*)dst.cpu + 1024, 64 * 4);
	const bool dumped = CpuBytes(getenv("PROBE_DUMP"), &dst, true);
	if (!dumped) printf("  PROBE_DUMP not written\n");
	BoDestroy(d, &dst);
	return r == 0 && state == 0 && dumped;
}

int main(int argc, char** argv) {
	if (argc != 4 && argc != 5 && argc != 6) return 2;
	uint8_t  code[48 * 1024];
	uint32_t expected[64], actual[64];
	FILE*    f = fopen(argv[1], "rb");
	if (!f) return 3;
	size_t size = fread(code, 1, sizeof(code), f);
	fclose(f);
	size_t count = 64;
	bool compare = strcmp(argv[2], "-") != 0;
	if (compare) {
		f = fopen(argv[2], "rb");
		if (!f) return 3;
		count = fread(expected, sizeof(uint32_t), 64, f);
		fclose(f);
	} else if (argc < 5) return 2;
	if (!size || size % 4 || count != 64) return 4;
	Device d;
	if (DeviceOpen(&d, "/dev/dri/renderD128") != 0) return 5;
	Common c = {0};
	if (CommonInit(&d, &c) != 0) return 6;
	// PROBE_ALIGN=1: SH_MEM_CONFIG DWORD alignment on this process's own gfx-hub VMID, as Kyty sets it (AMDGPU_VM_OP_BC250_ALIGN,
	// kernel patch 0041; undone when the fd closes). A job runs first, so the reserved VMID is ours.
	const char* align = getenv("PROBE_ALIGN");
	if (align != NULL && strcmp(align, "1") == 0) {
		const uint32_t       end = 0xbf810000u; // s_endpgm
		uint32_t             ignored[64];
		union drm_amdgpu_vm vm = {.in = {.op = AMDGPU_VM_OP_RESERVE_VMID}};
		int                  r = Ioctl(d.fd, DRM_IOCTL_AMDGPU_VM, &vm);
		if (r == 0 && !RunIntegerLanes(&d, &c, (const uint8_t*)&end, sizeof(end), NULL, ignored, 5.0, 8, false)) r = -EIO;
		if (r == 0) {
			memset(&vm, 0, sizeof(vm));
			vm.in.op    = 0xbc26u;
			vm.in.flags = 1u;
			r           = Ioctl(d.fd, DRM_IOCTL_AMDGPU_VM, &vm);
		}
		if (r != 0) {
			fprintf(stderr, "DWORD alignment not set: %s (kernel without patch 0041?)\n", ErrStr(r));
			return 8;
		}
		printf("  VMID %u: alignment mode DWORD\n", (unsigned)vm.out.flags);
	}
	bool ok = RunIntegerLanes(&d, &c, code, size, NULL, actual, 5.0, argc == 6 ? (uint32_t)atoi(argv[5]) : 20, atoi(argv[3]) == 32);
	if (ok && argc >= 5) {
		f = fopen(argv[4], "wb");
		if (!f) return 3;
		count = fwrite(actual, sizeof(uint32_t), 64, f);
		fclose(f);
		if (count != 64) return 3;
	}
	if (ok && compare)
		for (int i = 0; i < 64; i++)
			if (actual[i] != expected[i]) {
				fprintf(stderr, "lane %d: got %08x expected %08x\n", i, actual[i], expected[i]);
				ok = false;
			}
	BoDestroy(&d, &c.code);
	BoDestroy(&d, &c.ib);
	close(d.fd);
	printf("Native integer shader hardware result wave%s: %s (64 lanes)\n", argv[3],
	       ok ? "PASS" : "FAIL");
	return ok ? 0 : 7;
}
