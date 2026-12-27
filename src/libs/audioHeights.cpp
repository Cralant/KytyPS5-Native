#include "libs/audioHeights.h"

#include "common/logging/log.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <string>
#include <vector>

#if __has_include(<pulse/pulseaudio.h>)
#include <pulse/pulseaudio.h>
#define KYTY_HEIGHTS_PULSE 1
#endif

namespace Libs::Audio {

#ifdef KYTY_HEIGHTS_PULSE
namespace {

constexpr uint32_t PERIOD_FRAMES = 1024;

#define KYTY_PULSE_FUNCTIONS(X)                                                                    \
	X(pa_threaded_mainloop_new)                                                                    \
	X(pa_threaded_mainloop_free)                                                                   \
	X(pa_threaded_mainloop_start)                                                                  \
	X(pa_threaded_mainloop_stop)                                                                   \
	X(pa_threaded_mainloop_lock)                                                                   \
	X(pa_threaded_mainloop_unlock)                                                                 \
	X(pa_threaded_mainloop_wait)                                                                   \
	X(pa_threaded_mainloop_signal)                                                                 \
	X(pa_threaded_mainloop_get_api)                                                                \
	X(pa_context_new)                                                                              \
	X(pa_context_unref)                                                                            \
	X(pa_context_connect)                                                                          \
	X(pa_context_disconnect)                                                                       \
	X(pa_context_get_state)                                                                        \
	X(pa_context_set_state_callback)                                                               \
	X(pa_context_get_sink_info_by_name)                                                            \
	X(pa_operation_get_state)                                                                      \
	X(pa_operation_unref)                                                                          \
	X(pa_stream_new)                                                                               \
	X(pa_stream_unref)                                                                             \
	X(pa_stream_connect_playback)                                                                  \
	X(pa_stream_disconnect)                                                                        \
	X(pa_stream_get_state)                                                                         \
	X(pa_stream_set_state_callback)                                                                \
	X(pa_stream_set_write_callback)                                                                \
	X(pa_stream_begin_write)                                                                       \
	X(pa_stream_write)

struct Pulse {
#define X(name) decltype(&::name) name = nullptr;
	KYTY_PULSE_FUNCTIONS(X)
#undef X
	bool ok = false;
};

const Pulse& Lib() {
	static const Pulse lib = [] {
		Pulse p;
		void* so = dlopen("libpulse.so.0", RTLD_NOW | RTLD_LOCAL);
		if (so == nullptr) {
			return p;
		}
		p.ok = true;
#define X(name)                                                                                    \
	p.name = reinterpret_cast<decltype(p.name)>(dlsym(so, #name));                                 \
	p.ok   = p.ok && p.name != nullptr;
		KYTY_PULSE_FUNCTIONS(X)
#undef X
		return p;
	}();
	return lib;
}

// A connection to the sound server with a thread of its own.
class Connection {
public:
	Connection() {
		const auto& pa = Lib();
		if (!pa.ok || (loop = pa.pa_threaded_mainloop_new()) == nullptr) {
			return;
		}
		context = pa.pa_context_new(pa.pa_threaded_mainloop_get_api(loop), "Kyty");
		if (context == nullptr) {
			return;
		}
		pa.pa_context_set_state_callback(
		    context,
		    [](pa_context*, void* l) {
			    Lib().pa_threaded_mainloop_signal(static_cast<pa_threaded_mainloop*>(l), 0);
		    },
		    loop);
		if (pa.pa_context_connect(context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0 ||
		    pa.pa_threaded_mainloop_start(loop) < 0) {
			return;
		}
		started = true;
		pa.pa_threaded_mainloop_lock(loop);
		for (;;) {
			const auto state = pa.pa_context_get_state(context);
			ready            = state == PA_CONTEXT_READY;
			if (ready || !PA_CONTEXT_IS_GOOD(state)) {
				break;
			}
			pa.pa_threaded_mainloop_wait(loop);
		}
		pa.pa_threaded_mainloop_unlock(loop);
	}
	~Connection() {
		const auto& pa = Lib();
		if (started) {
			pa.pa_threaded_mainloop_lock(loop);
			pa.pa_context_disconnect(context);
			pa.pa_threaded_mainloop_unlock(loop);
			pa.pa_threaded_mainloop_stop(loop);
		}
		if (context != nullptr) {
			pa.pa_context_unref(context);
		}
		if (loop != nullptr) {
			pa.pa_threaded_mainloop_free(loop);
		}
	}
	Connection(const Connection&)            = delete;
	Connection& operator=(const Connection&) = delete;

	pa_threaded_mainloop* loop    = nullptr;
	pa_context*           context = nullptr;
	bool                  started = false;
	bool                  ready   = false;
};

// The name of the default output if it has the four ceiling channels, else empty.
std::string AskHeightsSink() {
	const auto& pa = Lib();
	Connection  c;
	if (!c.ready) {
		return {};
	}
	struct Answer {
		pa_threaded_mainloop* loop;
		std::string           name;
	} answer {c.loop, {}};
	pa.pa_threaded_mainloop_lock(c.loop);
	pa_operation* op = pa.pa_context_get_sink_info_by_name(
	    c.context, "@DEFAULT_SINK@",
	    [](pa_context*, const pa_sink_info* info, int end, void* data) {
		    auto* a = static_cast<Answer*>(data);
		    if (end == 0 && info != nullptr) {
			    const auto& map = info->channel_map;
			    const auto  has = [&map](pa_channel_position_t p) {
				    return std::find(map.map, map.map + map.channels, p) != map.map + map.channels;
			    };
			    if (has(PA_CHANNEL_POSITION_TOP_FRONT_LEFT) &&
			        has(PA_CHANNEL_POSITION_TOP_FRONT_RIGHT) &&
			        has(PA_CHANNEL_POSITION_TOP_REAR_LEFT) &&
			        has(PA_CHANNEL_POSITION_TOP_REAR_RIGHT)) {
				    a->name = info->name;
			    }
		    }
		    Lib().pa_threaded_mainloop_signal(a->loop, 0);
	    },
	    &answer);
	while (op != nullptr && pa.pa_operation_get_state(op) == PA_OPERATION_RUNNING &&
	       PA_CONTEXT_IS_GOOD(pa.pa_context_get_state(c.context))) {
		pa.pa_threaded_mainloop_wait(c.loop);
	}
	if (op != nullptr) {
		pa.pa_operation_unref(op);
	}
	pa.pa_threaded_mainloop_unlock(c.loop);
	return answer.name;
}

class PulseHeightsStream final: public HeightsStream {
public:
	PulseHeightsStream(uint32_t freq): m_freq(freq) {
		if (!m_connection.ready) {
			return;
		}
		const auto&          pa = Lib();
		const pa_sample_spec spec {PA_SAMPLE_FLOAT32NE, freq, CHANNELS};
		const pa_channel_map map {
		    CHANNELS,
		    {PA_CHANNEL_POSITION_FRONT_LEFT, PA_CHANNEL_POSITION_FRONT_RIGHT,
		     PA_CHANNEL_POSITION_FRONT_CENTER, PA_CHANNEL_POSITION_LFE,
		     PA_CHANNEL_POSITION_REAR_LEFT, PA_CHANNEL_POSITION_REAR_RIGHT,
		     PA_CHANNEL_POSITION_SIDE_LEFT, PA_CHANNEL_POSITION_SIDE_RIGHT,
		     PA_CHANNEL_POSITION_TOP_FRONT_LEFT, PA_CHANNEL_POSITION_TOP_FRONT_RIGHT,
		     PA_CHANNEL_POSITION_TOP_REAR_LEFT, PA_CHANNEL_POSITION_TOP_REAR_RIGHT}};
		pa.pa_threaded_mainloop_lock(m_connection.loop);
		m_stream = pa.pa_stream_new(m_connection.context, "Game (7.1.4)", &spec, &map);
		if (m_stream != nullptr) {
			pa.pa_stream_set_state_callback(
			    m_stream,
			    [](pa_stream*, void* l) {
				    Lib().pa_threaded_mainloop_signal(static_cast<pa_threaded_mainloop*>(l), 0);
			    },
			    m_connection.loop);
			pa.pa_stream_set_write_callback(
			    m_stream,
			    [](pa_stream* s, size_t bytes, void* self) {
				    static_cast<PulseHeightsStream*>(self)->Feed(s, bytes);
			    },
			    this);
			pa_buffer_attr attr;
			attr.maxlength = UINT32_MAX;
			attr.tlength   = PERIOD_FRAMES * CHANNELS * sizeof(float);
			attr.prebuf    = UINT32_MAX;
			attr.minreq    = UINT32_MAX;
			attr.fragsize  = UINT32_MAX;
			if (pa.pa_stream_connect_playback(m_stream, nullptr, &attr, PA_STREAM_ADJUST_LATENCY,
			                                  nullptr, nullptr) == 0) {
				for (;;) {
					const auto state = pa.pa_stream_get_state(m_stream);
					m_ready          = state == PA_STREAM_READY;
					if (m_ready || !PA_STREAM_IS_GOOD(state)) {
						break;
					}
					pa.pa_threaded_mainloop_wait(m_connection.loop);
				}
			}
		}
		pa.pa_threaded_mainloop_unlock(m_connection.loop);
	}
	~PulseHeightsStream() override {
		if (m_stream != nullptr) {
			const auto& pa = Lib();
			pa.pa_threaded_mainloop_lock(m_connection.loop);
			pa.pa_stream_set_write_callback(m_stream, nullptr, nullptr);
			pa.pa_stream_set_state_callback(m_stream, nullptr, nullptr);
			pa.pa_stream_disconnect(m_stream);
			pa.pa_stream_unref(m_stream);
			pa.pa_threaded_mainloop_unlock(m_connection.loop);
		}
	}

	[[nodiscard]] bool Ready() const { return m_ready; }

	bool Put(const void* data, uint32_t bytes) override {
		if (!PA_STREAM_IS_GOOD(Lib().pa_stream_get_state(m_stream))) {
			return false; // the sound server is gone
		}
		std::lock_guard lock(m_mutex);
		// Played bytes go before the vector grows; it settles at a few blocks.
		if (m_read != 0) {
			m_queue.erase(m_queue.begin(), m_queue.begin() + static_cast<ptrdiff_t>(m_read));
			m_read = 0;
		}
		const auto* p = static_cast<const uint8_t*>(data);
		m_queue.insert(m_queue.end(), p, p + bytes);
		return true;
	}
	int Queued() override {
		std::lock_guard lock(m_mutex);
		return static_cast<int>(m_queue.size() - m_read);
	}
	void Clear() override {
		std::lock_guard lock(m_mutex);
		m_queue.clear();
		m_read = 0;
	}
	[[nodiscard]] double PeriodSeconds() const override {
		return static_cast<double>(PERIOD_FRAMES) / m_freq;
	}

private:
	// On the sound server's thread: hands over what is queued, silence for the rest.
	void Feed(pa_stream* stream, size_t bytes) {
		const auto& pa = Lib();
		while (bytes > 0) {
			void*  out  = nullptr;
			size_t size = bytes;
			if (pa.pa_stream_begin_write(stream, &out, &size) < 0 || out == nullptr || size == 0) {
				return;
			}
			size = std::min(size, bytes);
			size_t have;
			{
				std::lock_guard lock(m_mutex);
				have = std::min(size, m_queue.size() - m_read);
				std::memcpy(out, m_queue.data() + m_read, have);
				m_read += have;
			}
			std::memset(static_cast<uint8_t*>(out) + have, 0, size - have);
			if (pa.pa_stream_write(stream, out, size, nullptr, 0, PA_SEEK_RELATIVE) < 0) {
				return;
			}
			bytes -= size;
		}
	}

	uint32_t             m_freq;
	std::mutex           m_mutex; // the queue
	std::vector<uint8_t> m_queue;
	size_t               m_read = 0;
	Connection           m_connection;
	pa_stream*           m_stream = nullptr;
	bool                 m_ready  = false;
};

} // namespace
#endif

bool HeightsHost(bool refresh) {
#ifdef KYTY_HEIGHTS_PULSE
	static std::mutex g_mutex;
	static int        g_known = -1;
	static const bool off     = [] {
		// A forced channel count means those channels, no others.
		const char* heights  = std::getenv("KYTY_AUDIO_HEIGHTS");
		const char* channels = std::getenv("KYTY_AUDIO_CHANNELS");
		const int   n        = channels != nullptr ? std::atoi(channels) : 0;
		return (heights != nullptr && std::strcmp(heights, "0") == 0) || n == 2 || n == 6 || n == 8;
	}();
	if (off) {
		return false;
	}
	std::lock_guard lock(g_mutex);
	if (g_known < 0 || refresh) {
		const auto name = AskHeightsSink();
		g_known         = name.empty() ? 0 : 1;
		if (g_known != 0) {
			LOGF("AudioOut: the default output '%s' has ceiling channels (7.1.4)\n", name.c_str());
		}
	}
	return g_known != 0;
#else
	(void)refresh;
	return false;
#endif
}

std::unique_ptr<HeightsStream> OpenHeightsStream(uint32_t freq) {
#ifdef KYTY_HEIGHTS_PULSE
	if (freq != 0 && HeightsHost()) {
		auto stream = std::make_unique<PulseHeightsStream>(freq);
		if (stream->Ready()) {
			return stream;
		}
		LOGF("AudioOut: the 7.1.4 stream did not open, 8 channels are used\n");
	}
#else
	(void)freq;
#endif
	return nullptr;
}

} // namespace Libs::Audio
