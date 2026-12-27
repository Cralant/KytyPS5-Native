// What KYTY_WAIT_NO_TIMER saves per sleep, what three ways to read the title's clock cost, and what the wake of a label nobody
// waits on is made of. Not a test: run by hand, on the machine in question.
//   kernel_savings_bench [rounds]
#include "common/emulatorConfig.h"
#include "common/logging/log.h"
#include "common/subsystems.h"
#include "common/threads.h"
#include "kernel/eventFlag.h"
#include "kernel/pthread.h"
#include "kernel/semaphore.h"
#include "kernel/syncOnAddress.h"
#include "libs/errno.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

using namespace Libs::LibKernel;

double Now() {
	return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
double CpuNow() {
	rusage usage {};
	getrusage(RUSAGE_SELF, &usage);
	return 1e9 * static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) +
	       1e3 * static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec);
}
void Ok(int result) {
	if (result != OK) {
		std::fprintf(stderr, "kernel_savings_bench: a call failed: 0x%x\n", static_cast<unsigned>(result));
		std::abort();
	}
}
template <typename Run>
double Middle(Run run) {
	std::vector<double> runs;
	for (int i = 0; i < 7; i++) {
		runs.push_back(run());
	}
	std::sort(runs.begin(), runs.end());
	return runs[3];
}

// Two threads hand each other the turn, so that each wait sleeps: two sleeps and two wakes a round.
void Sleeps(int rounds) {
	rounds = std::max(rounds / 20, 1000);
	const auto pair = [rounds](auto wait, auto release, double* cpu) {
		std::vector<double> cpus;
		const double        wall = Middle([&] {
			const double cpu_start = CpuNow(), start = Now();
			std::thread  other([&] {
				for (int i = 0; i < rounds; i++) {
					wait(0);
					release(1);
				}
			});
			for (int i = 0; i < rounds; i++) {
				release(0);
				wait(1);
			}
			other.join();
			const double ns = (Now() - start) / rounds / 2;
			cpus.push_back((CpuNow() - cpu_start) / rounds / 2);
			return ns;
		});
		std::sort(cpus.begin(), cpus.end());
		*cpu = cpus[3];
		return wall;
	};
	Semaphore::KernelSema      sema[2] {};
	EventFlag::KernelEventFlag flag[2] {};
	uint32_t                   word[2 * 64] {};
	for (int i = 0; i < 2; i++) {
		Ok(Semaphore::KernelCreateSema(&sema[i], "b", 1, 0, 1, nullptr));
		Ok(EventFlag::KernelCreateEventFlag(&flag[i], "b", 0x21, 0, nullptr));
	}
	double       cpu = 0;
	const double s   = pair([&](int i) { Ok(Semaphore::KernelWaitSema(sema[i], 1, nullptr)); }, [&](int i) { Ok(Semaphore::KernelSignalSema(sema[i], 1)); }, &cpu);
	std::printf("  a sleep and its wake: semaphore %.0f ns, CPU time %.0f ns", s, cpu);
	const double f = pair([&](int i) { Ok(EventFlag::KernelWaitEventFlag(flag[i], 1, 0x22, nullptr, nullptr)); }, [&](int i) { Ok(EventFlag::KernelSetEventFlag(flag[i], 1)); }, &cpu);
	std::printf("; event flag %.0f, CPU %.0f", f, cpu);
	const double a = pair(
	    [&](int i) {
		    while (__atomic_exchange_n(&word[i * 64], 0, __ATOMIC_ACQ_REL) == 0) {
			    (void)SyncOnAddress::Wait32(&word[i * 64], 0, nullptr);
		    }
	    },
	    [&](int i) {
		    __atomic_store_n(&word[i * 64], 1, __ATOMIC_RELEASE);
		    (void)SyncOnAddress::Wake(&word[i * 64], 1);
	    },
	    &cpu);
	std::printf("; address %.0f, CPU %.0f\n", a, cpu);
}

// The title's clock, three ways. How KernelReadTsc was written until 2026-12-27:
uint64_t KYTY_SYSV_ABI ReadTscOldWay() {
	if (!Config::GuestTscEnabled()) {
		return __builtin_ia32_rdtsc();
	}
	return static_cast<uint64_t>((static_cast<unsigned __int128>(__builtin_ia32_rdtsc()) * KernelGuestTscMultiplier()) >> 32u);
}
// The least there is, in assembly, for each of the two clocks.
[[gnu::naked]] uint64_t KYTY_SYSV_ABI ReadHostTscAssembly() {
	asm("rdtsc\n\t"
	    "shlq $32, %rdx\n\t"
	    "orq %rdx, %rax\n\t"
	    "retq");
}
[[gnu::used]] uint64_t g_assembly_multiplier = 0;
[[gnu::naked]] uint64_t KYTY_SYSV_ABI ReadGuestTscAssembly() {
	asm("rdtsc\n\t"
	    "shlq $32, %%rdx\n\t"
	    "orq %%rax, %%rdx\n\t"
	    "mulxq %0, %%rax, %%rdx\n\t"
	    "shrdq $32, %%rdx, %%rax\n\t"
	    "retq"
	    :
	    : "m"(g_assembly_multiplier));
}

void Clock(int rounds) {
	using Read           = uint64_t(KYTY_SYSV_ABI*)();
	const bool scaled    = Config::GuestTscEnabled();
	g_assembly_multiplier = scaled ? KernelGuestTscMultiplier() : 0;
	// Called as a title calls it: through an address the compiler does not know.
	const struct {
		const char*   name;
		volatile Read read;
	} ways[] = {{"old way", ReadTscOldWay}, {"KernelReadTsc", KernelReadTsc}, {"assembly", scaled ? ReadGuestTscAssembly : ReadHostTscAssembly}};
	uint64_t             sum = 0;
	std::vector<uint8_t> other(4u << 20u);
	// One call at a time, after other work has used the caches: TSC ticks between two reads around it.
	const auto lone = [&](Read read) {
		return Middle([&] {
			uint64_t  ticks = 0;
			const int calls = std::max(rounds / 1000, 200);
			for (int i = 0; i < calls; i++) {
				for (size_t at = 0; at < other.size(); at += 64) {
					other[at]++;
				}
				__builtin_ia32_lfence();
				const uint64_t start = __builtin_ia32_rdtsc();
				__builtin_ia32_lfence();
				if (read != nullptr) {
					sum += read();
				}
				__builtin_ia32_lfence();
				ticks += __builtin_ia32_rdtsc() - start;
			}
			return static_cast<double>(ticks) / calls;
		});
	};
	const double nothing = lone(nullptr);
	for (int pass = 1; pass <= 2; pass++) { // twice, to see what the order does
		for (const auto& way: ways) {
			const Read   read = way.read;
			const double call = Middle([&] {
				const double start = Now();
				for (int i = 0; i < rounds; i++) {
					sum += read();
				}
				return (Now() - start) / rounds;
			});
			std::printf("  %-14s in a row %.2f ns, one call after other work %.0f TSC ticks\n", way.name, call, lone(read) - nothing);
		}
	}
	std::printf("  the instruction alone in a row %.2f ns%s\n", Middle([&] {
		            const double start = Now();
		            for (int i = 0; i < rounds; i++) {
			            sum += __builtin_ia32_rdtsc();
		            }
		            return (Now() - start) / rounds;
	            }),
	            sum == 0 ? " " : "");
}

// Threads that wait on addresses of their own while something else is measured: one that sleeps all the time, or pairs that
// hand each other the turn without a pause (each hand-over is a wait that begins and ends).
class Waiting {
public:
	explicit Waiting(int pairs): m_words(static_cast<size_t>(std::max(pairs, 1)) * 2 * 64) {
		if (pairs == 0) {
			m_threads.emplace_back([this] {
				while (!m_stop) {
					(void)SyncOnAddress::Wait32(&m_words[0], 0, nullptr);
				}
			});
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		for (int i = 0; i < pairs * 2; i++) {
			m_threads.emplace_back([this, i] {
				uint32_t* const mine  = &m_words[static_cast<size_t>(i) * 64];
				uint32_t* const other = &m_words[static_cast<size_t>(i ^ 1) * 64];
				uint64_t        turns = 0;
				if ((i & 1) == 0) {
					Give(mine);
				}
				while (!m_stop) {
					while (__atomic_exchange_n(mine, 0, __ATOMIC_ACQ_REL) == 0 && !m_stop) {
						(void)SyncOnAddress::Wait32(mine, 0, nullptr);
					}
					Give(other);
					turns++;
				}
				m_turns += turns;
			});
		}
	}
	~Waiting() { (void)Stop(); }
	// The number of hand-overs of all pairs.
	uint64_t Stop() {
		m_stop = true;
		for (size_t i = 0; i < m_words.size(); i += 64) {
			Give(&m_words[i]);
		}
		for (auto& thread: m_threads) {
			thread.join();
		}
		m_threads.clear();
		return m_turns;
	}

private:
	static void Give(uint32_t* word) {
		__atomic_store_n(word, 1, __ATOMIC_RELEASE);
		(void)SyncOnAddress::Wake(word, 1);
	}
	std::vector<uint32_t>    m_words;
	std::atomic<bool>        m_stop {false};
	std::atomic<uint64_t>    m_turns {0};
	std::vector<std::thread> m_threads;
};

// The wake of a label nobody waits on, step by step: the label's store, with the full fence behind it, with the whole wake.
// One label again and again; then groups of labels after other work has used the caches. Those are picked at random out of
// many, so that no prefetch guesses what belongs to the next one; the labels themselves are in the cache.
void LabelWakes(int rounds) {
	enum class Step { Store, Fence, Wake };
	std::vector<uint64_t> labels(65536);
	std::vector<uint32_t> order(labels.size());
	std::vector<uint8_t>  other(16u << 20u);
	uint32_t              random = 1;
	for (uint32_t i = 0; i < order.size(); i++) {
		random = random * 1664525u + 1013904223u;
		order[i] = i;
		std::swap(order[i], order[(random >> 8u) % (i + 1)]);
	}
	const auto store = [&](size_t at, uint64_t value, Step step) {
		__atomic_store_n(&labels[at], value, __ATOMIC_RELEASE);
		if (step == Step::Fence) {
			std::atomic_thread_fence(std::memory_order_seq_cst);
		} else if (step == Step::Wake) {
			SyncOnAddress::WakeStoredWord(&labels[at]);
		}
	};
	const auto same = [&](Step step) {
		return Middle([&] {
			const double start = Now();
			for (int i = 0; i < rounds; i++) {
				store(0, static_cast<uint64_t>(i), step);
			}
			return (Now() - start) / rounds;
		});
	};
	size_t     at   = 0;
	const auto cold = [&](size_t group, Step step) {
		return Middle([&] {
			const int batches = std::max(rounds / 5000, 100);
			double    ns      = 0;
			for (int b = 0; b < batches; b++) {
				for (size_t i = 0; i < other.size(); i += 64) {
					other[i]++;
				}
				for (size_t i = 0; i < group; i++) {
					labels[order[(at + i) % order.size()]]++;
				}
				const double start = Now();
				for (size_t i = 0; i < group; i++) {
					store(order[(at + i) % order.size()], static_cast<uint64_t>(b), step);
				}
				ns += Now() - start;
				at += group;
			}
			return ns / batches / static_cast<double>(group);
		});
	};
	const auto all = [&](const char* when) {
		std::printf("  %s, one label: store %.2f ns, store and fence %.2f, store and wake %.2f\n", when, same(Step::Store), same(Step::Fence), same(Step::Wake));
		for (const size_t group: {64, 8, 1}) { // (the time of a clock read is in it: a lot for a group of 1)
			std::printf("  %s, %zu labels after other work: store %.1f ns, store and fence %.1f, store and wake %.1f\n", when, group,
			            cold(group, Step::Store), cold(group, Step::Fence), cold(group, Step::Wake));
		}
	};
	all("nobody waits");
	{
		const Waiting one(0);
		all("a thread waits elsewhere");
	}
	{
		const Waiting four(4);
		all("four pairs wait and wake");
	}
	for (const int pairs: {1, 2, 4}) {
		std::vector<double> cpus;
		const double        ns = Middle([&] {
			const double cpu = CpuNow(), start = Now();
			Waiting      waiting(pairs);
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
			const double turns = static_cast<double>(std::max<uint64_t>(waiting.Stop(), 1));
			cpus.push_back((CpuNow() - cpu) / turns);
			return (Now() - start) * pairs / turns;
		});
		std::sort(cpus.begin(), cpus.end());
		std::printf("  %d pairs hand each other the turn: %.0f ns a turn, CPU time %.0f\n", pairs, ns, cpus[3]);
	}
}

struct Part {
	const char* title;
	const char* env; // the switch, or null
	bool        guest_tsc;
	void (*run)(int rounds);
};
const Part kParts[] = {
    {"waits without a timeout", "KYTY_WAIT_NO_TIMER", false, Sleeps},
    {"clock reads", nullptr, false, Clock},
    {"clock reads, --guest-tsc", nullptr, true, Clock},
    {"label wakes", nullptr, false, LabelWakes},
};

} // namespace

int main(int argc, char** argv) {
	const int rounds = argc > 1 ? std::atoi(argv[1]) : 2000000;
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	for (const auto& part: kParts) {
		for (const char* value: {"0", "1"}) {
			if (part.env == nullptr && value[0] == '1') {
				continue;
			}
			part.env != nullptr ? std::printf("%s, %s=%s\n", part.title, part.env, value) : std::printf("%s\n", part.title);
			const pid_t child = fork();
			if (child == 0) {
				alarm(90);
				if (part.env != nullptr) {
					setenv(part.env, value, 1);
				}
				Common::InitializeThreads();
				Common::Subsystems subsystems;
				subsystems.Initialize<Config::Lifecycle>();
				Config::ConfigOptions options;
				options.printf_direction  = Config::LogDirection::Silent;
				options.guest_tsc_enabled = part.guest_tsc;
				Config::Load(options);
				subsystems.Initialize<Log::Lifecycle>();
				subsystems.Initialize<PthreadLifecycle>();
				PthreadInitSelfForMainThread();
				part.run(rounds);
				std::fflush(stdout);
				std::_Exit(0);
			}
			int status = 0;
			if (child < 0 || waitpid(child, &status, 0) != child || status != 0) {
				std::fprintf(stderr, "kernel_savings_bench: a run failed\n");
				return 1;
			}
		}
	}
	return 0;
}
