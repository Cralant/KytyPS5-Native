// Guest waits without a timeout, on every object that has one, with KYTY_WAIT_NO_TIMER off, on, and on with slices asked for:
// - does the host's kernel get a timeout for the sleep (as /proc shows the system call)?
// - does a guest signal run its handler on the sleeping thread, and does the wait go on after it?
// - does the wait end when it is released, once and with OK?
// - does a cancel end the waits it ends without the switch?
// Each case is a child process, as the switches are read once.
//   endless_wait_tests [part of a case's name]
#include "common/emulatorConfig.h"
#include "common/logging/log.h"
#include "common/singleton.h"
#include "common/subsystems.h"
#include "common/threads.h"
#include "kernel/barrier.h"
#include "kernel/eventFlag.h"
#include "kernel/pthread.h"
#include "kernel/semaphore.h"
#include "kernel/syncOnAddress.h"
#include "libs/errno.h"
#include "loader/runtimeLinker.h"
#include "loader/symbolDatabase.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

namespace Libs {
void InitLibKernel_1(Loader::SymbolDatabase* symbols);
}
namespace Libs::LibKernel {
void KernelPollPendingSignalsForCurrentThread();
}

namespace {

using namespace Libs::LibKernel;

void Check(bool value, const std::string& text) {
	if (!value) {
		std::fprintf(stderr, "    failed: %s\n", text.c_str());
		std::fflush(stderr);
		std::_Exit(1);
	}
}

template <typename Predicate>
void Until(Predicate ready, const std::string& text) {
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (!ready()) {
		Check(std::chrono::steady_clock::now() < deadline, text);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

template <typename Function>
Function Export(const char* nid) {
	static Loader::SymbolDatabase* symbols = [] {
		auto* s = new Loader::SymbolDatabase;
		Libs::InitLibKernel_1(s);
		return s;
	}();
	const auto* symbol = symbols->FindByNid(nid, Loader::SymbolType::Func);
	Check(symbol != nullptr, "the export is there");
	return reinterpret_cast<Function>(symbol->vaddr);
}

// The objects, set up so that the wait has to sleep; Wait on the guest thread, Release from the main thread.
struct Objects {
	Semaphore::KernelSema      sema {};
	EventFlag::KernelEventFlag flag {};
	PthreadMutex               mutex  = nullptr;
	PthreadMutex               held   = nullptr;
	PthreadCond                cond   = nullptr;
	PthreadRwlock              rwlock = nullptr;
	PthreadBarrier             barrier = nullptr;
	alignas(16) uint8_t        posix_sem[16] {};
	uint32_t                   word  = 0;
	bool                       ready = false; // under `mutex`
} g_objects;

using SemInit = int(KYTY_SYSV_ABI*)(void*, int, unsigned int);
using SemCall = int(KYTY_SYSV_ABI*)(void*);

struct Kind {
	const char* name;
	int (*wait)();
	void (*release)();
	bool cancel_ends_it;
};

const Kind kKinds[] = {
    {"semaphore", [] { return Semaphore::KernelWaitSema(g_objects.sema, 1, nullptr); },
     [] { Check(Semaphore::KernelSignalSema(g_objects.sema, 1) == OK, "signal"); }, false},
    {"event_flag", [] { return EventFlag::KernelWaitEventFlag(g_objects.flag, 1, 2, nullptr, nullptr); },
     [] { Check(EventFlag::KernelSetEventFlag(g_objects.flag, 1) == OK, "set"); }, false},
    {"address", [] { return SyncOnAddress::Wait32(&g_objects.word, 0, nullptr, KernelPollPendingSignalsForCurrentThread); },
     [] { Check(SyncOnAddress::Wake(&g_objects.word, 1) == 1, "wake"); }, false},
    {"mutex",
     [] {
	     const int result = PthreadMutexLock(&g_objects.held);
	     return result == OK ? PthreadMutexUnlock(&g_objects.held) : result;
     },
     [] { Check(PthreadMutexUnlock(&g_objects.held) == OK, "unlock"); }, false},
    {"condition",
     [] {
	     int result = PthreadMutexLock(&g_objects.mutex);
	     while (result == OK && !g_objects.ready) {
		     result = PthreadCondWait(&g_objects.cond, &g_objects.mutex);
	     }
	     return result == OK ? PthreadMutexUnlock(&g_objects.mutex) : result;
     },
     [] {
	     Check(PthreadMutexLock(&g_objects.mutex) == OK, "lock");
	     g_objects.ready = true;
	     Check(PthreadMutexUnlock(&g_objects.mutex) == OK && PthreadCondSignal(&g_objects.cond) == OK, "signal");
     },
     true},
    {"rwlock",
     [] {
	     const int result = PthreadRwlockRdlock(&g_objects.rwlock);
	     return result == OK ? PthreadRwlockUnlock(&g_objects.rwlock) : result;
     },
     [] { Check(PthreadRwlockUnlock(&g_objects.rwlock) == OK, "unlock"); }, true},
    {"barrier", [] { return PthreadBarrierWait(&g_objects.barrier); },
     [] { Check(PthreadBarrierWait(&g_objects.barrier) != OK, "the last one is told so"); }, false},
    {"posix_semaphore", [] { return Export<SemCall>("YCV5dGGBcCo")(g_objects.posix_sem); },
     [] { Check(Export<SemCall>("IKP8typ0QUk")(g_objects.posix_sem) == 0, "post"); }, true},
};

void SetUp() {
	Check(Semaphore::KernelCreateSema(&g_objects.sema, "s", 1, 0, 4, nullptr) == OK, "semaphore");
	Check(EventFlag::KernelCreateEventFlag(&g_objects.flag, "f", 0x21, 0, nullptr) == OK, "flag");
	Check(PthreadMutexInit(&g_objects.mutex, nullptr, "m") == OK && PthreadCondInit(&g_objects.cond, nullptr, "c") == OK, "condition");
	Check(PthreadMutexInit(&g_objects.held, nullptr, "h") == OK && PthreadMutexLock(&g_objects.held) == OK, "mutex");
	Check(PthreadRwlockInit(&g_objects.rwlock, nullptr, "r") == OK && PthreadRwlockWrlock(&g_objects.rwlock) == OK, "rwlock");
	Check(PthreadBarrierInit(&g_objects.barrier, nullptr, 2, "b") == OK, "barrier");
	Check(Export<SemInit>("pDuPEf3m4fI")(g_objects.posix_sem, 0, 0) == 0, "POSIX semaphore");
}

const Kind*       g_kind = nullptr;
std::atomic<int>  g_result {1}, g_handled {0};
std::atomic<bool> g_started {false}, g_finished {false};
constexpr int     kNotApplicable = 77;

void KYTY_SYSV_ABI Handler(int /*signum*/, void* /*context*/) {
	g_handled++;
}

void* KYTY_SYSV_ABI Wait(void* /*arg*/) {
	g_started = true;
	g_result  = g_kind->wait();
	g_finished = true;
	return nullptr;
}

// The guest thread's futex call while it sleeps: its number and arguments (/proc/<pid>/task/<tid>/syscall). False when it does
// not sleep in one, or the file cannot be read (then `readable` is false).
bool FutexTimeout(uint64_t tid, uint64_t* timeout, bool* readable) {
	std::ifstream file("/proc/self/task/" + std::to_string(tid) + "/syscall");
	std::string   line;
	*readable = static_cast<bool>(std::getline(file, line));
	unsigned long long nr = 0, arg[4] {};
	if (std::sscanf(line.c_str(), "%llu 0x%llx 0x%llx 0x%llx 0x%llx", &nr, &arg[0], &arg[1], &arg[2], &arg[3]) != 5 || nr != 202) {
		return false;
	}
	*timeout = arg[3];
	return true;
}

struct GuestThread {
	Pthread              thread = nullptr;
	std::vector<uint8_t> stack  = std::vector<uint8_t>(1024 * 1024);

	void Start() {
		Common::Singleton<Loader::RuntimeLinker>::Instance();
		PthreadAttr attr = nullptr;
		Check(PthreadAttrInit(&attr) == OK && PthreadAttrSetstack(&attr, stack.data(), stack.size()) == OK &&
		          PthreadCreate(&thread, &attr, Wait, nullptr, "EndlessWait") == OK && PthreadAttrDestroy(&attr) == OK,
		      "create a thread");
		Until([] { return g_started.load(); }, "the thread runs");
	}
	// Until it sleeps in its wait, and whether that has a timeout.
	bool Asleep(bool* has_timeout) {
		uint64_t timeout  = 0;
		bool     readable = false;
		int      seen     = 0;
		Until(
		    [&] {
			    seen = FutexTimeout(PthreadGetHostThreadId(thread), &timeout, &readable) ? seen + 1 : 0;
			    return seen >= 5 || !readable;
		    },
		    std::string(g_kind->name) + ": the thread sleeps");
		*has_timeout = timeout != 0;
		return readable;
	}
};

bool ExpectTimer() {
	const char* v     = std::getenv("KYTY_WAIT_NO_TIMER");
	const char* slice = std::getenv("KYTY_GUEST_WAIT_SLICE_US");
	return v == nullptr || v[0] != '1' || slice != nullptr;
}

void SignalAndRelease() {
	SetUp();
	const auto install = Export<int(KYTY_SYSV_ABI*)(int, void*)>("WkwEd3N7w0Y");
	const auto raise   = Export<int(KYTY_SYSV_ABI*)(Pthread, int)>("il03nluKfMk");
	Check(install(30, reinterpret_cast<void*>(Handler)) == OK, "install the handler");
	GuestThread guest;
	guest.Start();
	bool has_timeout = false;
	if (guest.Asleep(&has_timeout)) {
		Check(has_timeout == ExpectTimer(), std::string(g_kind->name) + (has_timeout ? ": the sleep has a timeout" : ": the sleep has no timeout"));
	} else {
		std::printf("        (the system call cannot be read here: the timeout was not checked)\n");
	}
	for (int i = 1; i <= 20; i++) {
		Check(raise(guest.thread, 30) == OK, "raise");
		Until([&] { return g_handled.load() == i; }, "the handler runs in the wait");
		(void)guest.Asleep(&has_timeout);
		Check(!g_finished, "a signal does not end the wait");
	}
	g_kind->release();
	Until([] { return g_finished.load(); }, "the release ends the wait");
	Check(g_result == OK, "with OK");
	Check(PthreadJoin(guest.thread, nullptr) == OK, "join");
}

// A release that comes while the handler runs is not lost.
std::atomic<bool> g_in_handler {false}, g_leave_handler {false};
void KYTY_SYSV_ABI ParkingHandler(int /*signum*/, void* /*context*/) {
	g_in_handler = true;
	while (!g_leave_handler) {
	}
}

void ReleaseDuringHandler() {
	SetUp();
	const auto install = Export<int(KYTY_SYSV_ABI*)(int, void*)>("WkwEd3N7w0Y");
	const auto raise   = Export<int(KYTY_SYSV_ABI*)(Pthread, int)>("il03nluKfMk");
	Check(install(30, reinterpret_cast<void*>(ParkingHandler)) == OK, "install the handler");
	GuestThread guest;
	guest.Start();
	bool has_timeout = false;
	(void)guest.Asleep(&has_timeout);
	Check(raise(guest.thread, 30) == OK, "raise");
	Until([] { return g_in_handler.load(); }, "the handler runs");
	g_kind->release();
	Check(!g_finished, "the thread is in the handler");
	g_leave_handler = true;
	Until([] { return g_finished.load(); }, "the wait ends after the handler");
	Check(g_result == OK, "with OK");
	Check(PthreadJoin(guest.thread, nullptr) == OK, "join");
}

void Cancel() {
	SetUp();
	GuestThread guest;
	guest.Start();
	bool has_timeout = false;
	(void)guest.Asleep(&has_timeout);
	Check(PthreadCancel(guest.thread) == OK, "cancel");
	if (!g_kind->cancel_ends_it) {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		Check(!g_finished, "this wait is no cancellation point");
		return;
	}
	void* value = nullptr;
	Check(PthreadJoin(guest.thread, &value) == OK, "join");
	Check(value == reinterpret_cast<void*>(-1) && !g_finished, "the thread was canceled in the wait");
}

// The object after a thread was canceled in a wait on it: is it still of use to others, or does the call hang? Told, not asked
// for: what matters here is that the switch does not change it.
void AfterCancel() {
	if (!g_kind->cancel_ends_it) {
		std::_Exit(kNotApplicable);
	}
	Cancel();
	alarm(3);
	g_kind->release();
}

struct Mode {
	const char* name;
	const char* no_timer;
	const char* slice;
};
const Mode kModes[] = {{"off", nullptr, nullptr}, {"on", "1", nullptr}, {"on_with_slices", "1", "20000"}};

struct Test {
	const char* name;
	void (*run)();
};
const Test kTests[] = {{"signal", SignalAndRelease}, {"release_in_handler", ReleaseDuringHandler}, {"cancel", Cancel}};

void RunChild(const Mode& mode, const Kind& kind, const Test& test) {
	alarm(20);
	mode.no_timer != nullptr ? setenv("KYTY_WAIT_NO_TIMER", mode.no_timer, 1) : unsetenv("KYTY_WAIT_NO_TIMER");
	mode.slice != nullptr ? setenv("KYTY_GUEST_WAIT_SLICE_US", mode.slice, 1) : unsetenv("KYTY_GUEST_WAIT_SLICE_US");
	Common::InitializeThreads();
	Common::Subsystems subsystems;
	subsystems.Initialize<Config::Lifecycle>();
	Config::ConfigOptions options;
	options.printf_direction = Config::LogDirection::Silent;
	Config::Load(options);
	subsystems.Initialize<Log::Lifecycle>();
	subsystems.Initialize<PthreadLifecycle>();
	PthreadInitSelfForMainThread();
	g_kind = &kind;
	test.run();
	std::fflush(stdout);
	std::_Exit(0);
}

} // namespace

int main(int argc, char** argv) {
	int ran = 0, failed = 0;
	for (const auto& test: kTests) {
		for (const auto& kind: kKinds) {
			for (const auto& mode: kModes) {
				const std::string name = std::string(test.name) + "_" + kind.name + "_" + mode.name;
				if (argc > 1 && name.find(argv[1]) == std::string::npos) {
					continue;
				}
				ran++;
				std::fflush(stdout);
				const pid_t child = fork();
				if (child == 0) {
					RunChild(mode, kind, test);
				}
				int        status = 0;
				const bool ok     = child > 0 && waitpid(child, &status, 0) == child && status == 0;
				failed += ok ? 0 : 1;
				std::printf("%s %s", ok ? "ok     " : "FAILED ", name.c_str());
				ok ? std::printf("\n") : std::printf(" (status 0x%x)\n", static_cast<unsigned>(status));
				if (failed > 5) {
					std::printf("EndlessWaitTests: stopped after %d failures\n", failed);
					return 1;
				}
			}
		}
	}
	for (const auto& kind: kKinds) {
		int status[2] {};
		for (int mode = 0; mode < 2; mode++) {
			std::fflush(stdout);
			const pid_t child = fork();
			if (child == 0) {
				RunChild(kModes[mode], kind, {"after_cancel", AfterCancel});
			}
			Check(child > 0 && waitpid(child, &status[mode], 0) == child, "run a child");
		}
		if (WIFEXITED(status[0]) && WEXITSTATUS(status[0]) == kNotApplicable) {
			continue;
		}
		const auto told = [](int s) { return s == 0 ? "goes on" : WIFSIGNALED(s) && WTERMSIG(s) == SIGALRM ? "hangs" : "fails"; };
		ran++;
		failed += status[0] == status[1] ? 0 : 1;
		std::printf("%s after_cancel_%s: a release by another thread %s without the switch, %s with it\n", status[0] == status[1] ? "ok     " : "FAILED ",
		            kind.name, told(status[0]), told(status[1]));
	}
	std::printf("EndlessWaitTests: %d of %d ok\n", ran - failed, ran);
	return failed == 0 ? 0 : 1;
}
