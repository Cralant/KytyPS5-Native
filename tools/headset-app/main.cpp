// headset-app: shows the emulator's headset pictures in a headset of this machine, through OpenXR (SteamVR on a PC; the
// same source is meant for the headset itself). It receives coded pictures (headsetLink.h), decodes them with PyroWave
// on the GPU and hands them to the runtime at the head pose they were drawn for; back go head, gaze and optics.
//   headset-app [--connect host:port] [--record file] [--moves] [--eye <largest width>] [--bits <per pixel>] [--no-headset] [--dump file.bmp] [--seconds n]
// The title's sound plays on this machine's usual output; [--speaker <part of a name>] picks another, [--no-sound] leaves it to the emulator's
// machine. [--sound file.wav] keeps what came. With --no-headset nothing is heard: a stand-in output takes the sound at its pace.
// --no-headset: no OpenXR; a made-up head turns slowly. For tests. With --moves it moves in one way at a time, 5 s each: turns
// (yaw, pitch, roll: 12 degrees), then shifts (right, up, back: 10 cm), 2.5 s a swing; then the head is still while the gaze
// jumps every 0.4 s, then while it circles once a second.
// --drive: with --no-headset, made-up controllers that drive: throttle on the right trigger as soon as there is a 3D picture.
// --off <from>,<to>: with --no-headset, seconds after the first 3D picture between which the headset is off the head.
// --feel <folder>: no emulator: four short questions on a screen in the headset about what the controllers in the hands can make felt: whether the
// frequency matters, the weakest hum and the weakest knock that is felt, and which of two ways to play an engine is the better one. The answers go
// to the log. The folder holds the pages as page1.rgba to page5.rgba, 1600 x 900.
// --lens <out>,<in>,<up>,<down>,<half the eye distance in mm>, several times: with --no-headset, the made-up headset's lenses, each for 8 s after
// the first 3D picture, the head still and the wheel straight; with --dump a picture of each goes to <file>-1.bmp and so on, to measure what a title does with them.
// The emulator's own menu, messages and dialogs come beside the title's picture and hang in front of it, or alone. With --no-headset and --dump each
// one goes to <file>.overlay-<number>-<width>x<height>.rgba as it came, and to ...-shown-<width>x<height>.rgba as a headset would get it (first 64).
// While there is nothing of the emulator to show the app says why itself: it waits for a game, or the last one has ended (<file>.message-<which>-...).
// --record: up to 2400 3D pictures at a quarter of their size, grey, each behind its Picture header, to compare what a
// title drew with the head pose it goes with.
#include "headsetLink.h"
#include "overlayCode.h"
#include "handDrive.h"
#include "../../src/libs/hapticShape.h"

#include "volk.h"
#include "pyrowave.h"
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <timeapi.h>
#else
#include <netdb.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using SOCKET = int;
constexpr SOCKET INVALID_SOCKET = -1;
#define closesocket close
#endif

namespace Link = Libs::Vr::Link;
using Clock    = std::chrono::steady_clock;

namespace {

#include "spread.inc"
#include "messages.inc"

std::atomic_bool g_run {true};

double Now() { return std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count(); }

[[noreturn]] void Die(const std::string& why) {
	std::fprintf(stderr, "headset-app: %s\n", why.c_str());
	std::exit(1);
}
void Vk(VkResult r, const char* what) {
	if (r != VK_SUCCESS) { Die(std::string(what) + " failed: VkResult " + std::to_string(r)); }
}

// ---- Poses

XrPosef ToXr(const Link::Pose& p) {
	return {{p.orientation[0], p.orientation[1], p.orientation[2], p.orientation[3]}, {p.position[0], p.position[1], p.position[2]}};
}
Link::Pose FromXr(const XrPosef& p) {
	return {1, {p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, {p.position.x, p.position.y, p.position.z}};
}
XrVector3f Turn(const XrQuaternionf& q, const XrVector3f& v) {
	const XrVector3f t {2 * (q.y * v.z - q.z * v.y), 2 * (q.z * v.x - q.x * v.z), 2 * (q.x * v.y - q.y * v.x)};
	return {v.x + q.w * t.x + q.y * t.z - q.z * t.y, v.y + q.w * t.y + q.z * t.x - q.x * t.z, v.z + q.w * t.z + q.x * t.y - q.y * t.x};
}
// b, given relative to a, in the space a is given in.
XrPosef Compose(const XrPosef& a, const XrPosef& b) {
	const auto &q = a.orientation, &r = b.orientation;
	const auto  p = Turn(q, b.position);
	return {{q.w * r.x + q.x * r.w + q.y * r.z - q.z * r.y, q.w * r.y - q.x * r.z + q.y * r.w + q.z * r.x,
	         q.w * r.z + q.x * r.y - q.y * r.x + q.z * r.w, q.w * r.w - q.x * r.x - q.y * r.y - q.z * r.z},
	        {a.position.x + p.x, a.position.y + p.y, a.position.z + p.z}};
}

// ---- Sound

// Plays what comes with a short store against the network's uneven steps. The two machines' clocks differ a little: the
// store's level says so, and the playing speed follows it by at most half a percent.
struct Speaker {
	static constexpr float TARGET_MS = 40;
	SDL_AudioStream*     stream = nullptr;
	uint32_t             rate   = 0;
	float                level  = TARGET_MS; // ms waiting, smoothed
	std::string          want;               // --speaker
	std::string          file;               // --sound
	std::vector<int16_t> kept;
	bool                 silent = false; // --no-headset
	bool                 off    = false; // --no-sound
	bool                 failed = false; // no output could be opened: said to the emulator at the next greeting, which then plays the sound itself
	SDL_AudioDeviceID    opened = 0;     // what Pick gave
	double               looked = 0;     // when the outputs were looked through last
	std::vector<float>   recent;         // ms waiting at the last pieces
	int                  drop   = 0;     // pieces to leave out
	std::mutex           mutex;          // the figures below
	float                low = 1e9f, high = 0, loud = 0;
	uint32_t             pieces = 0, gaps = 0, thrown = 0;

	void Start() {
		if (off) { return; }
		if (silent) { SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"); }
		if (!SDL_Init(SDL_INIT_AUDIO)) { std::printf("no sound: %s\n", SDL_GetError()); off = true; }
	}
	// Whether this machine can play now. Before each greeting.
	bool Ready() { return !off && ((stream != nullptr && !failed) || Open(rate != 0 ? rate : 48000)); }
	// The output --speaker names, or the usual one.
	SDL_AudioDeviceID Pick(bool say) {
		int                n      = 0;
		SDL_AudioDeviceID  device = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
		SDL_AudioDeviceID* all    = want.empty() ? nullptr : SDL_GetAudioPlaybackDevices(&n);
		for (int i = 0; i < n; i++) {
			const char* name = SDL_GetAudioDeviceName(all[i]);
			if (name != nullptr && std::strstr(name, want.c_str()) != nullptr) { device = all[i]; }
		}
		if (say && !want.empty() && device == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
			std::printf("no output is called '%s': the usual one is used. There are:\n", want.c_str());
			for (int i = 0; i < n; i++) { std::printf("  %s\n", SDL_GetAudioDeviceName(all[i])); }
		}
		SDL_free(all);
		looked = Now();
		return device;
	}
	bool Open(uint32_t r) {
		if (stream != nullptr) { SDL_DestroyAudioStream(stream); }
		opened = Pick(true);
		const SDL_AudioSpec spec {SDL_AUDIO_S16LE, 2, static_cast<int>(r)};
		stream = SDL_OpenAudioDeviceStream(opened, &spec, nullptr, nullptr);
		failed = stream == nullptr || !SDL_ResumeAudioStreamDevice(stream);
		if (failed) { std::printf("no sound here, it stays on the emulator's machine: %s\n", SDL_GetError()); return false; }
		const char* name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(stream));
		std::printf("sound: %u Hz on '%s'\n", r, name != nullptr ? name : "?");
		rate = r;
		Fill();
		return true;
	}
	void Fill() { // the store, with silence
		const std::vector<int16_t> silence(size_t(TARGET_MS * static_cast<float>(rate) / 1000) * 2);
		SDL_PutAudioStreamData(stream, silence.data(), static_cast<int>(silence.size() * 2));
		level = TARGET_MS;
		drop  = 0;
		recent.clear();
	}
	// False: it cannot be played here (any more).
	bool Play(uint32_t r, const std::vector<int16_t>& stereo) {
		if (off || r < 8000 || r > 192000) { return true; }
		if (!want.empty() && Now() - looked > 2000 && Pick(false) != opened) { stream = (SDL_DestroyAudioStream(stream), nullptr); } // it has gone, or come back
		if ((r != rate || stream == nullptr || failed) && !Open(r)) { return false; }
		if (!file.empty() && kept.size() < size_t(rate) * 2 * 600) { kept.insert(kept.end(), stereo.begin(), stereo.end()); }
		const float waiting = static_cast<float>(SDL_GetAudioStreamQueued(stream)) * 1000.0f / (4.0f * static_cast<float>(rate));
		std::lock_guard lock(mutex);
		pieces++;
		low = std::min(low, waiting), high = std::max(high, waiting);
		for (const int16_t v: stereo) { loud = std::max(loud, std::abs(static_cast<float>(v)) / 32768.0f); }
		if (waiting < 1) { gaps++; SDL_ClearAudioStream(stream); Fill(); } // (a resampler keeps a few samples back)
		else if (waiting > TARGET_MS + 150) { thrown++; SDL_ClearAudioStream(stream); Fill(); }
		else if (drop > 0) { drop--; return true; }
		else {
			// What is always left waiting is only delay: after a hold-up on the way it is cut at once, not over half a minute.
			const float piece = static_cast<float>(stereo.size() / 2) * 1000.0f / static_cast<float>(rate);
			recent.push_back(waiting);
			if (static_cast<float>(recent.size()) * piece >= 400) {
				const float least = *std::min_element(recent.begin(), recent.end());
				recent.clear();
				if (least > TARGET_MS + 30) { drop = static_cast<int>((least - TARGET_MS) / piece); thrown++; level = TARGET_MS; }
			}
			level += (waiting - level) * 0.01f;
			SDL_SetAudioStreamFrequencyRatio(stream, 1.0f + 0.005f * std::clamp((level - TARGET_MS) / TARGET_MS, -1.0f, 1.0f));
		}
		SDL_PutAudioStreamData(stream, stereo.data(), static_cast<int>(stereo.size() * 2));
		return true;
	}
	void Say() {
		std::lock_guard lock(mutex);
		if (pieces == 0) { return; }
		std::printf("      sound: %u pieces, %.0f to %.0f ms waiting (%.0f on average), %u gaps, %u times thrown away, loudest %.2f\n", pieces, low, high, level, gaps, thrown, loud);
		low = 1e9f, high = loud = 0, pieces = gaps = thrown = 0;
	}
	void Keep() const {
		if (file.empty() || kept.empty()) { return; }
		if (FILE* f = std::fopen(file.c_str(), "wb")) {
			const auto     bytes = static_cast<uint32_t>(kept.size() * 2);
			const uint32_t head[11] {0x46464952u, 36 + bytes, 0x45564157u, 0x20746d66u, 16, 1u | 2u << 16u, rate, rate * 4, 4u | 16u << 16u, 0x61746164u, bytes};
			std::fwrite(head, 1, sizeof(head), f);
			std::fwrite(kept.data(), 2, kept.size(), f);
			std::fclose(f);
			std::printf("wrote %.1f s of sound to %s\n", static_cast<double>(kept.size()) / 2 / rate, file.c_str());
		}
	}
};

// ---- The emulator's menu and messages

// A flat picture hangs upright straight ahead of the seat, this far away and this wide.
constexpr float PLANE_DISTANCE_M = 2.5f;
constexpr float PLANE_WIDTH_M    = 3.2f;
// The menu covers the same part of the view (65 degrees), so that it lies on a flat picture as on a screen, and a 1920 wide one has about a pixel of the
// headset for each of its own. Before a flat picture it hangs just in front of it. In a 3D title it is nearer: the title's own things, a dashboard at
// 0.7 m, are nearer still and the menu is drawn over them, which the eyes mind less the smaller the step is. Its size in the
// view stays, and with it how large the text is.
constexpr float OVERLAY_DISTANCE_M    = 2.4f;
constexpr float OVERLAY_DISTANCE_3D_M = 1.5f;

// The whole picture as far as it has come. The wire's thread puts the parts in, the headset's loop takes what changed.
struct Overlay {
	std::mutex            mutex; // all below; the loop never waits for it
	Link::Overlay         info;  // the last; width 0: nothing to show
	std::vector<uint8_t>  whole; // as it came
	std::vector<uint8_t>  made;  // what a headset gets: `step` pixels of the whole to one
	uint32_t              step = 0, width = 0, height = 0; // of `made`
	uint32_t              left = 0, top = 0, right = 0, bottom = 0; // of `made`, changed since the loop looked; right 0: nothing
	bool                  fresh = false;
	std::atomic<float>    density {0}; // the headset's pixels to a tangent of 1; 0: not known
	uint8_t               cover[256];

	Overlay() {
		// The emulator blends as on a screen, with display-encoded colours; a headset's runtime blends light. For black that is another alpha, or shadows
		// and the menu's panels would let through several times what they do on a screen. Over black the colours come out exact either way.
		for (int i = 0; i < 256; i++) {
			const double through = 1.0 - i / 255.0;
			cover[i] = static_cast<uint8_t>(std::lround(255.0 * (1.0 - (through <= 0.04045 ? through / 12.92 : std::pow((through + 0.055) / 1.055, 2.4)))));
		}
	}
	// False: not one that belongs to what was there before, or damaged.
	bool Put(const Link::Overlay& o, std::span<const uint8_t> coded) {
		std::lock_guard lock(mutex);
		if (o.width == 0 || o.height == 0) { Drop(o.number); return true; }
		if (o.width > Link::MAX_OVERLAY_SIZE || o.height > Link::MAX_OVERLAY_SIZE || o.part_width == 0 || o.part_height == 0 || o.x >= o.width || o.y >= o.height ||
		    o.part_width > o.width - o.x || o.part_height > o.height - o.y) { return false; }
		const size_t stride = size_t {o.width} * 4;
		if (info.width != o.width || info.height != o.height) {
			if (o.part_width != o.width || o.part_height != o.height) { return false; }
			whole.resize(stride * o.height);
			step = 0;
		}
		if (!Link::DecodeOverlay(coded, o.part_width, o.part_height, whole.data() + stride * o.y + size_t {o.x} * 4, stride)) { Drop(o.number); return false; }
		info = o;
		if (!Fit()) { Make(o.x / step, o.y / step, (o.x + o.part_width + step - 1) / step, (o.y + o.part_height + step - 1) / step); }
		return true;
	}
	void Clear() {
		std::lock_guard lock(mutex);
		Drop(0);
	}
	// At most two of its pixels, each way, to one of the headset's: a runtime mixes the two nearest and would skip the others, so that small text would sparkle at
	// each move of the head. What the headset shows is known only once it is worn. True: all of it was made anew. With the mutex.
	bool Fit() {
		if (info.width == 0) { return false; }
		const float fine = static_cast<float>(info.width) * PLANE_DISTANCE_M / PLANE_WIDTH_M, seen = density;
		uint32_t    n    = 1;
		while (seen > 0 && fine > 2.0f * seen * static_cast<float>(n) && n < 8) { n *= 2; }
		if (n == step) { return false; }
		step  = n;
		width = (info.width + n - 1) / n, height = (info.height + n - 1) / n;
		made.resize(size_t {width} * height * 4);
		right = 0;
		Make(0, 0, width, height);
		return true;
	}

private:
	void Drop(uint64_t number) {
		fresh       = fresh || info.width != 0;
		info        = {};
		info.number = number;
		right       = 0;
	}
	void Make(uint32_t from_x, uint32_t from_y, uint32_t to_x, uint32_t to_y) {
		for (uint32_t y = from_y; y < to_y; y++) {
			uint8_t* to = made.data() + (size_t {y} * width + from_x) * 4;
			if (step == 1) {
				const size_t bytes = size_t {to_x - from_x} * 4;
				std::memcpy(to, whole.data() + (to - made.data()), bytes);
				for (size_t i = 3; i < bytes; i += 4) { to[i] = cover[to[i]]; }
				continue;
			}
			const uint32_t end_y = std::min((y + 1) * step, info.height);
			for (uint32_t x = from_x; x < to_x; x++, to += 4) {
				const uint32_t end_x = std::min((x + 1) * step, info.width);
				uint32_t       sum[4] {}, n = 0;
				for (uint32_t v = y * step; v < end_y; v++) {
					const uint8_t* p = whole.data() + (size_t {v} * info.width + x * step) * 4;
					for (uint32_t u = x * step; u < end_x; u++, p += 4, n++) { sum[0] += p[0], sum[1] += p[1], sum[2] += p[2], sum[3] += p[3]; }
				}
				for (auto& c: sum) { c = (c + n / 2) / n; }
				to[0] = static_cast<uint8_t>(sum[0]), to[1] = static_cast<uint8_t>(sum[1]), to[2] = static_cast<uint8_t>(sum[2]), to[3] = cover[sum[3]];
			}
		}
		if (right == 0) { left = from_x, top = from_y, bottom = 0; }
		left = std::min(left, from_x), top = std::min(top, from_y), right = std::max(right, to_x), bottom = std::max(bottom, to_y);
		fresh = true;
	}
};

// ---- The wire

struct Received {
	Link::Picture        info;
	std::vector<uint8_t> bits;
	std::vector<uint16_t> tables;
	double               first = 0, last = 0; // when its first and last bytes came
};

struct Wire {
	std::string      host = "127.0.0.1", port = std::to_string(Link::DEFAULT_PORT);
	Link::Hello      hello;
	SOCKET           socket = INVALID_SOCKET;
	std::mutex       mutex; // the socket's sending side, `latest`, `fresh`, `missed`
	Received         latest;
	bool             fresh  = false;
	uint32_t         missed = 0;
	std::atomic_bool up {false};
	struct Shake {
		float strength = 0, hz = 0;
	};
	std::mutex shake_mutex; // the three below
	Shake      shake_now[2], shake_most[2]; // how the controllers shake; the strongest since the last look: a knock may be over before a picture is due
	double     shake_since = 0; // the emulator says it at least twice a second
	std::atomic<uint32_t> shakes {0};
	std::atomic_bool speaks {false}; // the emulator has said something in this connection
	std::atomic_bool ended {false};  // the last connection in which it did has ended, and there was none since
	std::thread      thread;
	Speaker          speaker; // the wire's thread, but for its figures
	Overlay          overlay;

	void TakeShake(const Link::Vibrate& v) {
		// (one value that is no number would stay in the figures of HandDrive for good)
		const auto      sane = [](float f, float most) { return std::isfinite(f) ? std::clamp(f, 0.0f, most) : 0.0f; };
		const Shake     hands[2] {{sane(v.left, 1), sane(v.left_hz, 1000)}, {sane(v.right, 1), sane(v.right_hz, 1000)}};
		std::lock_guard lock(shake_mutex);
		for (int i = 0; i < 2; i++) {
			shakes += hands[i].strength != shake_now[i].strength || hands[i].hz != shake_now[i].hz ? 1 : 0;
			shake_now[i] = hands[i];
			if (hands[i].strength >= shake_most[i].strength) { shake_most[i] = hands[i]; }
		}
		shake_since = Now();
	}
	void LookAtShake(Shake (&out)[2]) {
		std::lock_guard lock(shake_mutex);
		const bool      alive = Now() - shake_since < 2000;
		for (int i = 0; i < 2; i++) {
			out[i]        = alive ? shake_most[i] : Shake {};
			shake_most[i] = shake_now[i];
		}
	}
	bool Send(Link::Kind kind, const void* data, uint32_t size) {
		std::lock_guard lock(mutex);
		return SendTo(socket, kind, data, size);
	}
	static bool SendTo(SOCKET to, Link::Kind kind, const void* data, uint32_t size) {
		uint8_t      message[sizeof(Link::Header) + 256];
		static_assert(sizeof(Link::State) <= 256);
		Link::Header header;
		header.kind = kind;
		header.size = size;
		std::memcpy(message, &header, sizeof(header));
		std::memcpy(message + sizeof(header), data, size);
		const int all = static_cast<int>(sizeof(header) + size);
		return to != INVALID_SOCKET && ::send(to, reinterpret_cast<const char*>(message), all, 0) == all;
	}
	// The emulator's menu, after its Header. False: the rest of the stream cannot be made sense of; a new connection starts with a whole one.
	bool ReadOverlay(SOCKET s, uint32_t size, std::vector<uint8_t>& coded) {
		Link::Overlay o;
		if (size < sizeof(o) || size > Link::MAX_MESSAGE || !Read(s, &o, sizeof(o))) { return false; }
		const size_t rest = size - sizeof(o);
		bool         ok   = o.part_width <= Link::MAX_OVERLAY_SIZE && o.part_height <= Link::MAX_OVERLAY_SIZE && rest <= 1 + size_t {o.part_width} * o.part_height * 4;
		if (ok) {
			coded.resize(rest);
			if (!Read(s, coded.data(), rest)) { return false; }
			ok = overlay.Put(o, coded);
		}
		static int told = 0;
		if (!ok && told++ < 8) {
			std::printf("a menu picture was refused: number %llu, %ux%u, part %ux%u at %u,%u in %zu bytes\n", static_cast<unsigned long long>(o.number), o.width, o.height, o.part_width, o.part_height, o.x, o.y, rest);
			std::fflush(stdout);
		}
		return ok;
	}
	static bool Read(SOCKET s, void* to, size_t size) {
		for (auto* p = static_cast<char*>(to); size != 0;) {
			const auto n = ::recv(s, p, static_cast<int>(std::min<size_t>(size, 1u << 20)), 0);
			if (n <= 0) { return false; }
			p += n;
			size -= static_cast<size_t>(n);
		}
		return true;
	}
	SOCKET Connect() const {
		addrinfo hints {}, *found = nullptr;
		hints.ai_family   = AF_INET;
		hints.ai_socktype = SOCK_STREAM;
		if (getaddrinfo(host.c_str(), port.c_str(), &hints, &found) != 0) { return INVALID_SOCKET; }
		SOCKET s = ::socket(found->ai_family, found->ai_socktype, found->ai_protocol);
		int    big = 8 << 20, on = 1;
		setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&big), sizeof(big));
		if (::connect(s, found->ai_addr, static_cast<int>(found->ai_addrlen)) != 0) {
			closesocket(s);
			s = INVALID_SOCKET;
		} else {
			setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
			// The emulator sends something twice a second: silence means that it hangs or the way is cut.
#ifdef _WIN32
			const DWORD in = 6000, out = 1000;
#else
			const timeval in {6, 0}, out {1, 0};
#endif
			setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&in), sizeof(in));
			setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&out), sizeof(out));
		}
		freeaddrinfo(found);
		return s;
	}
	void Main() {
		bool told = false;
		while (g_run) {
			const SOCKET s = Connect();
			if (s == INVALID_SOCKET) {
				if (!told) { std::printf("waiting for the emulator at %s:%s\n", host.c_str(), port.c_str()); told = true; }
				std::this_thread::sleep_for(std::chrono::milliseconds(500));
				continue;
			}
			hello.sound        = speaker.Ready() ? 1 : 0;
			const bool greeted = SendTo(s, Link::Kind::Hello, &hello, sizeof(hello)); // before anyone else can send on it
			{ std::lock_guard lock(mutex); socket = s; }
			bool heard = false;
			Received   in;
			std::vector<uint8_t> coded;
			while (greeted && g_run) {
				Link::Header header;
				if (!Read(s, &header, sizeof(header))) { break; }
				in.first = Now();
				heard    = true;
				if (header.magic == Link::MAGIC && header.version == Link::VERSION) { speaks = true, ended = false; }
				if (header.magic == Link::MAGIC && header.version == Link::VERSION && header.kind == Link::Kind::Vibrate && header.size == sizeof(Link::Vibrate)) {
					Link::Vibrate v;
					if (!Read(s, &v, sizeof(v))) { break; }
					TakeShake(v);
					continue;
				}
				if (header.magic == Link::MAGIC && header.version == Link::VERSION && header.kind == Link::Kind::Sound) {
					Link::Sound sound;
					if (header.size < sizeof(sound) || !Read(s, &sound, sizeof(sound)) || sound.frames > Link::MAX_SOUND_FRAMES || header.size != sizeof(sound) + size_t {sound.frames} * 4) { break; }
					std::vector<int16_t> stereo(size_t {sound.frames} * 2);
					if (!Read(s, stereo.data(), stereo.size() * 2)) { break; }
					if (!speaker.Play(sound.rate, stereo)) { break; } // (the next greeting says so)
					continue;
				}
				if (header.magic == Link::MAGIC && header.version == Link::VERSION && header.kind == Link::Kind::Overlay) {
					if (!ReadOverlay(s, header.size, coded)) { break; }
					continue;
				}
				if (header.magic != Link::MAGIC || header.version != Link::VERSION || header.kind != Link::Kind::Picture ||
				    header.size < sizeof(Link::Picture) || header.size > Link::MAX_MESSAGE) {
					if (!told) { std::printf("the emulator speaks another version of the link (%u, this is %u)\n", unsigned {header.version}, unsigned {Link::VERSION}); std::fflush(stdout); told = true; }
					break;
				}
				if (!Read(s, &in.info, sizeof(in.info))) { break; }
				const size_t rest = header.size - sizeof(Link::Picture);
				if (in.info.columns > Link::MAX_EYE_SIZE || in.info.rows > Link::MAX_EYE_SIZE || (in.info.columns == 0) != (in.info.rows == 0)) { std::printf("tables of no known size\n"); break; }
				in.tables.resize(2 * size_t(in.info.columns + in.info.rows));
				if (in.tables.size() * 2 > rest) { std::printf("a picture shorter than its tables\n"); break; }
				in.bits.resize(rest - in.tables.size() * 2);
				if (!Read(s, in.tables.data(), in.tables.size() * 2) || !Read(s, in.bits.data(), in.bits.size())) { break; }
				in.last = Now();
				const Link::Received received {in.info.number};
				Send(Link::Kind::Received, &received, sizeof(received));
				if (!up.exchange(true)) { std::printf("connected: %ux%u\n", in.info.width, in.info.height); }
				std::lock_guard lock(mutex);
				missed += fresh ? 1 : 0;
				std::swap(latest, in);
				fresh = true;
			}
			{
				std::lock_guard lock(mutex);
				closesocket(s);
				socket = INVALID_SOCKET;
				latest.bits.clear(); // black
				latest.tables.clear();
				latest.info = {};
				fresh = true;
			}
			TakeShake({});
			overlay.Clear();
			if (speaks.exchange(false)) { ended = true; }
			if (up.exchange(false)) { std::printf("connection lost\n"); told = false; }
			if (!heard && !told) { std::printf("waiting for the emulator at %s:%s\n", host.c_str(), port.c_str()); std::fflush(stdout); told = true; } // (a tunnel takes the call without one)
			if (g_run) { std::this_thread::sleep_for(std::chrono::milliseconds(300)); }
		}
	}
	// The newest picture, if there is one that was not taken yet.
	bool Take(Received& out) {
		std::lock_guard lock(mutex);
		if (!fresh) { return false; }
		fresh = false;
		std::swap(out, latest);
		return true;
	}
	void Stop() {
		{ std::lock_guard lock(mutex); if (socket != INVALID_SOCKET) { ::shutdown(socket, 2); } }
		if (thread.joinable()) { thread.join(); }
	}
};

// ---- The GPU

struct Gpu {
	VkInstance       instance = VK_NULL_HANDLE;
	VkPhysicalDevice physical = VK_NULL_HANDLE;
	VkDevice         device   = VK_NULL_HANDLE;
	uint32_t         family   = 0;
	VkQueue          queue    = VK_NULL_HANDLE;
	VkCommandPool    pool     = VK_NULL_HANDLE;
	VkCommandBuffer  cmd      = VK_NULL_HANDLE;
	VkFence          fence    = VK_NULL_HANDLE;
	// What the device was made with: PyroWave reads it for as long as its device lives.
	std::vector<std::string>   names[2];
	std::vector<const char*>   extensions[2];
	VkApplicationInfo          app {VK_STRUCTURE_TYPE_APPLICATION_INFO};
	VkInstanceCreateInfo       instance_info {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	VkPhysicalDeviceVulkan13Features f13 {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
	VkPhysicalDeviceVulkan12Features f12 {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &f13};
	VkPhysicalDeviceVulkan11Features f11 {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12};
	VkPhysicalDeviceFeatures2        f2 {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11};
	float                      priority = 1.0f;
	VkDeviceQueueCreateInfo    queue_info {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	VkDeviceCreateInfo         device_info {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	pyrowave_device            pyro = nullptr;

	void Point(int i) { extensions[i].clear(); for (const auto& n: names[i]) { extensions[i].push_back(n.c_str()); } }

	void MakeInstance() {
		Vk(volkInitialize(), "loading Vulkan");
		app.pApplicationName = "headset-app";
		app.apiVersion       = VK_API_VERSION_1_3;
		Point(0);
		instance_info.pApplicationInfo        = &app;
		instance_info.enabledExtensionCount   = static_cast<uint32_t>(extensions[0].size());
		instance_info.ppEnabledExtensionNames = extensions[0].data();
		Vk(vkCreateInstance(&instance_info, nullptr, &instance), "vkCreateInstance");
		volkLoadInstance(instance);
	}
	void PickGpu() { // without a runtime that names one
		uint32_t n = 0;
		vkEnumeratePhysicalDevices(instance, &n, nullptr);
		std::vector<VkPhysicalDevice> all(n);
		vkEnumeratePhysicalDevices(instance, &n, all.data());
		bool discrete = false;
		for (auto p: all) {
			VkPhysicalDeviceProperties props;
			vkGetPhysicalDeviceProperties(p, &props);
			if (props.apiVersion < VK_API_VERSION_1_3) { continue; } // (among them Windows' Direct3D 12 stand-in for the same GPU)
			if (physical == VK_NULL_HANDLE || (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU && !discrete)) {
				physical = p;
				discrete = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
			}
		}
		if (physical == VK_NULL_HANDLE) { Die("no GPU"); }
	}
	void MakeDevice() {
		VkPhysicalDeviceProperties props;
		vkGetPhysicalDeviceProperties(physical, &props);
		std::printf("GPU: %s\n", props.deviceName);
		if (props.apiVersion < VK_API_VERSION_1_3) { Die("the GPU's driver has no Vulkan 1.3"); }
		uint32_t n = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, nullptr);
		std::vector<VkQueueFamilyProperties> families(n);
		vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, families.data());
		constexpr VkQueueFlags need = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
		for (family = 0; family < n && (families[family].queueFlags & need) != need; family++) {}
		if (family == n) { Die("no graphics queue"); }
		vkGetPhysicalDeviceFeatures2(physical, &f2); // all it has, PyroWave picks from them
		f2.features.robustBufferAccess = VK_FALSE;
		queue_info.queueFamilyIndex    = family;
		queue_info.queueCount          = 1;
		queue_info.pQueuePriorities    = &priority;
		Point(1);
		device_info.pNext                   = &f2;
		device_info.queueCreateInfoCount    = 1;
		device_info.pQueueCreateInfos       = &queue_info;
		device_info.enabledExtensionCount   = static_cast<uint32_t>(extensions[1].size());
		device_info.ppEnabledExtensionNames = extensions[1].data();
		Vk(vkCreateDevice(physical, &device_info, nullptr, &device), "vkCreateDevice");
		volkLoadDevice(device);
		vkGetDeviceQueue(device, family, 0, &queue);
		VkCommandPoolCreateInfo pi {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, family};
		Vk(vkCreateCommandPool(device, &pi, nullptr, &pool), "vkCreateCommandPool");
		VkCommandBufferAllocateInfo ai {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
		Vk(vkAllocateCommandBuffers(device, &ai, &cmd), "vkAllocateCommandBuffers");
		VkFenceCreateInfo fi {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		Vk(vkCreateFence(device, &fi, nullptr, &fence), "vkCreateFence");
		pyrowave_device_create_queue_info q {queue, family, 0};
		pyrowave_device_create_info       ci {};
		ci.GetInstanceProcAddr  = vkGetInstanceProcAddr;
		ci.instance             = instance;
		ci.physical_device      = physical;
		ci.device               = device;
		ci.instance_create_info = &instance_info;
		ci.device_create_info   = &device_info;
		ci.queue_info           = &q;
		ci.queue_info_count     = 1;
		if (const auto r = pyrowave_create_device(&ci, &pyro); r != PYROWAVE_SUCCESS) { Die("PyroWave cannot use this GPU: " + std::to_string(r)); }
	}
	uint32_t Memory(uint32_t bits, VkMemoryPropertyFlags want) const {
		VkPhysicalDeviceMemoryProperties m;
		vkGetPhysicalDeviceMemoryProperties(physical, &m);
		for (uint32_t i = 0; i < m.memoryTypeCount; i++) {
			if ((bits >> i & 1u) != 0 && (m.memoryTypes[i].propertyFlags & want) == want) { return i; }
		}
		Die("no fitting memory type");
	}
	void Begin() const {
		VkCommandBufferBeginInfo b {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
		Vk(vkBeginCommandBuffer(cmd, &b), "vkBeginCommandBuffer");
	}
	void Run() const { // and wait
		Vk(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
		VkSubmitInfo s {VK_STRUCTURE_TYPE_SUBMIT_INFO};
		s.commandBufferCount = 1;
		s.pCommandBuffers    = &cmd;
		Vk(vkResetFences(device, 1, &fence), "vkResetFences");
		Vk(vkQueueSubmit(queue, 1, &s, fence), "vkQueueSubmit");
		Vk(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");
	}
	void Barrier(VkImage image, VkImageLayout from, VkImageLayout to, uint32_t layers = 1) const {
		VkImageMemoryBarrier2 b {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
		b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
		b.srcAccessMask                 = VK_ACCESS_2_MEMORY_WRITE_BIT;
		b.dstAccessMask                 = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
		b.oldLayout                     = from;
		b.newLayout                     = to;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image                         = image;
		b.subresourceRange              = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
		VkDependencyInfo d {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
		d.imageMemoryBarrierCount = 1;
		d.pImageMemoryBarriers    = &b;
		vkCmdPipelineBarrier2(cmd, &d);
	}
};

struct Image {
	VkImage        image  = VK_NULL_HANDLE;
	VkDeviceMemory memory = VK_NULL_HANDLE;
	VkImageView    view   = VK_NULL_HANDLE;
	uint32_t       width = 0, height = 0;
	VkFormat       format = VK_FORMAT_UNDEFINED;

	void Make(const Gpu& gpu, uint32_t w, uint32_t h, VkFormat f) {
		width = w, height = h, format = f;
		VkImageCreateInfo i {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		i.imageType   = VK_IMAGE_TYPE_2D;
		i.format      = f;
		i.extent      = {w, h, 1};
		i.mipLevels = i.arrayLayers = 1;
		i.samples     = VK_SAMPLE_COUNT_1_BIT;
		i.usage       = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		Vk(vkCreateImage(gpu.device, &i, nullptr, &image), "vkCreateImage");
		VkMemoryRequirements r;
		vkGetImageMemoryRequirements(gpu.device, image, &r);
		VkMemoryAllocateInfo a {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size, gpu.Memory(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
		Vk(vkAllocateMemory(gpu.device, &a, nullptr, &memory), "vkAllocateMemory");
		Vk(vkBindImageMemory(gpu.device, image, memory, 0), "vkBindImageMemory");
		VkImageViewCreateInfo v {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		v.image            = image;
		v.viewType         = VK_IMAGE_VIEW_TYPE_2D;
		v.format           = f;
		v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		Vk(vkCreateImageView(gpu.device, &v, nullptr, &view), "vkCreateImageView");
	}
	// Its pixels, four bytes each, for `use`. In the general layout.
	template <class F> void Pixels(const Gpu& gpu, F use) const {
		const VkDeviceSize size = VkDeviceSize(width) * height * 4;
		VkBufferCreateInfo bi {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		bi.size  = size;
		bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		VkBuffer buffer;
		Vk(vkCreateBuffer(gpu.device, &bi, nullptr, &buffer), "vkCreateBuffer");
		VkMemoryRequirements r;
		vkGetBufferMemoryRequirements(gpu.device, buffer, &r);
		VkMemoryAllocateInfo a {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size,
		                        gpu.Memory(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT)};
		VkDeviceMemory memory;
		Vk(vkAllocateMemory(gpu.device, &a, nullptr, &memory), "vkAllocateMemory");
		Vk(vkBindBufferMemory(gpu.device, buffer, memory, 0), "vkBindBufferMemory");
		gpu.Begin();
		VkBufferImageCopy c {};
		c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		c.imageExtent      = {width, height, 1};
		vkCmdCopyImageToBuffer(gpu.cmd, image, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &c);
		gpu.Run();
		uint8_t* p = nullptr;
		Vk(vkMapMemory(gpu.device, memory, 0, size, 0, reinterpret_cast<void**>(&p)), "vkMapMemory");
		use(p, size);
		vkDestroyBuffer(gpu.device, buffer, nullptr);
		vkFreeMemory(gpu.device, memory, nullptr);
	}
	void Free(const Gpu& gpu) {
		vkDestroyImageView(gpu.device, view, nullptr);
		vkDestroyImage(gpu.device, image, nullptr);
		vkFreeMemory(gpu.device, memory, nullptr);
		*this = {};
	}
};

// Coded picture to RGB pixels.
struct Decoder {
	Gpu&             gpu;
	pyrowave_decoder pyro = nullptr;
	Image            plane[3], rgb;
	VkSampler             sampler  = VK_NULL_HANDLE;
	VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
	VkPipelineLayout      layout   = VK_NULL_HANDLE;
	VkPipeline            pipeline = VK_NULL_HANDLE;
	VkDescriptorPool      pool     = VK_NULL_HANDLE;
	VkDescriptorSet       set      = VK_NULL_HANDLE;

	explicit Decoder(Gpu& g): gpu(g) {
		VkSamplerCreateInfo s {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
		s.magFilter = s.minFilter = VK_FILTER_LINEAR;
		s.addressModeU = s.addressModeV = s.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		Vk(vkCreateSampler(gpu.device, &s, nullptr, &sampler), "vkCreateSampler");
		VkDescriptorSetLayoutBinding b[5] {};
		b[4] = {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
		for (uint32_t i = 0; i < 4; i++) {
			b[i] = {i, i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
		}
		VkDescriptorSetLayoutCreateInfo l {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 5, b};
		Vk(vkCreateDescriptorSetLayout(gpu.device, &l, nullptr, &set_layout), "descriptor layout");
		const VkPushConstantRange  pushed {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
		VkPipelineLayoutCreateInfo p {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &set_layout, 1, &pushed};
		Vk(vkCreatePipelineLayout(gpu.device, &p, nullptr, &layout), "pipeline layout");
		VkShaderModuleCreateInfo m {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, sizeof(SPREAD_SPV), SPREAD_SPV};
		VkShaderModule           shader = VK_NULL_HANDLE;
		Vk(vkCreateShaderModule(gpu.device, &m, nullptr, &shader), "shader");
		VkComputePipelineCreateInfo c {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
		c.stage  = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader, "main"};
		c.layout = layout;
		Vk(vkCreateComputePipelines(gpu.device, VK_NULL_HANDLE, 1, &c, nullptr, &pipeline), "pipeline");
		vkDestroyShaderModule(gpu.device, shader, nullptr);
		const VkDescriptorPoolSize sizes[3] {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
		VkDescriptorPoolCreateInfo dp {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 3, sizes};
		Vk(vkCreateDescriptorPool(gpu.device, &dp, nullptr, &pool), "descriptor pool");
		VkDescriptorSetAllocateInfo da {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool, 1, &set_layout};
		Vk(vkAllocateDescriptorSets(gpu.device, &da, &set), "descriptor set");
	}
	struct Push {
		float   coded[2], part[2];
		int32_t made[2], entries[2], parts;
	} push {};
	VkBuffer       tables        = VK_NULL_HANDLE;
	VkDeviceMemory tables_memory = VK_NULL_HANDLE;
	float*         places        = nullptr;

	void MakeTables() {
		VkBufferCreateInfo bi {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		bi.size  = sizeof(float) * 4 * Link::MAX_EYE_SIZE;
		bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
		Vk(vkCreateBuffer(gpu.device, &bi, nullptr, &tables), "vkCreateBuffer");
		VkMemoryRequirements r;
		vkGetBufferMemoryRequirements(gpu.device, tables, &r);
		VkMemoryAllocateInfo a {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size,
		                        gpu.Memory(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
		Vk(vkAllocateMemory(gpu.device, &a, nullptr, &tables_memory), "vkAllocateMemory");
		Vk(vkBindBufferMemory(gpu.device, tables, tables_memory, 0), "vkBindBufferMemory");
		Vk(vkMapMemory(gpu.device, tables_memory, 0, bi.size, 0, reinterpret_cast<void**>(&places)), "vkMapMemory");
	}
	// For a coded picture of w x h, made into an image of made_w x made_h.
	void Size(uint32_t w, uint32_t h, uint32_t made_w, uint32_t made_h) {
		const bool same_coded = plane[0].width == w && plane[0].height == h, same_made = rgb.width == made_w && rgb.height == made_h;
		if (same_coded && same_made) { return; }
		if (places == nullptr) { MakeTables(); }
		vkQueueWaitIdle(gpu.queue);
		if (!same_made) {
			if (rgb.width != 0) { rgb.Free(gpu); }
			rgb.Make(gpu, made_w, made_h, VK_FORMAT_R8G8B8A8_UNORM);
		}
		if (!same_coded) { Planes(w, h); }
		Bind();
	}
	void Planes(uint32_t w, uint32_t h) {
		if (pyro != nullptr) {
			pyrowave_decoder_destroy(pyro);
			pyro = nullptr;
			for (auto& p: plane) { p.Free(gpu); }
		}
		pyrowave_decoder_create_info d {gpu.pyro, static_cast<int>(w), static_cast<int>(h), PYROWAVE_CHROMA_SUBSAMPLING_420, false};
		if (pyrowave_decoder_create(&d, &pyro) != PYROWAVE_SUCCESS) { Die("PyroWave has no decoder for this size"); }
		plane[0].Make(gpu, w, h, VK_FORMAT_R8_UNORM);
		plane[1].Make(gpu, w / 2, h / 2, VK_FORMAT_R8_UNORM);
		plane[2].Make(gpu, w / 2, h / 2, VK_FORMAT_R8_UNORM);
	}
	void Bind() {
		VkDescriptorImageInfo info[4];
		VkWriteDescriptorSet  write[5];
		const VkDescriptorBufferInfo buffer {tables, 0, VK_WHOLE_SIZE};
		write[4] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 4, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &buffer, nullptr};
		for (uint32_t i = 0; i < 4; i++) {
			info[i]  = {i < 3 ? sampler : VK_NULL_HANDLE, i < 3 ? plane[i].view : rgb.view, VK_IMAGE_LAYOUT_GENERAL};
			write[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1,
			            i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &info[i], nullptr, nullptr};
		}
		vkUpdateDescriptorSets(gpu.device, 5, write, 0, nullptr);
	}
	static bool Refused(const char* what, int code) { // said at most 8 times
		static int told = 0;
		if (told++ < 8) { std::printf("a picture was refused: %s (%d)\n", what, code); }
		return false;
	}
	// Records into gpu.cmd; `rgb` ends in the general layout. False for bytes that are no whole picture.
	bool Record(const Received& in) {
		pyrowave_decoder_clear(pyro);
		if (const auto r = pyrowave_decoder_push_packet(pyro, in.bits.data(), in.bits.size()); r != PYROWAVE_SUCCESS) { return Refused("its bytes", r); }
		if (!pyrowave_decoder_decode_is_ready(pyro, false)) { return Refused("a part is missing", 0); }
		pyrowave_gpu_buffers to {};
		for (int i = 0; i < 3; i++) {
			gpu.Barrier(plane[i].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
			to.planes[i] = {plane[i].image, plane[i].width, plane[i].height, plane[i].format, plane[i].format, 0, 0, VK_IMAGE_ASPECT_COLOR_BIT,
			                VK_COMPONENT_SWIZZLE_IDENTITY, VK_IMAGE_LAYOUT_GENERAL};
		}
		gpu.Barrier(rgb.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
		pyrowave_device_set_command_buffer(gpu.pyro, gpu.cmd);
		const auto r = pyrowave_decoder_decode_gpu_buffer(pyro, nullptr, nullptr, &to);
		pyrowave_device_set_command_buffer(gpu.pyro, VK_NULL_HANDLE);
		if (r != PYROWAVE_SUCCESS) { return Refused("decoding", r); }
		for (auto& p: plane) { gpu.Barrier(p.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL); }
		vkCmdBindPipeline(gpu.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
		vkCmdBindDescriptorSets(gpu.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
		const auto& i    = in.info;
		const bool  flat = i.flat_width != 0;
		push = {{float(i.width), float(i.height)}, {float(flat ? i.flat_width : i.eye_width), float(flat ? i.flat_height : i.eye_height)},
		        {int32_t(flat ? rgb.width : rgb.width / 2), int32_t(rgb.height)}, {int32_t(i.columns), int32_t(i.rows)}, flat ? 1 : 2};
		for (size_t k = 0; k < in.tables.size(); k++) { places[k] = float(in.tables[k]) / 65535.0f; } // (the GPU is idle: every picture is waited for)
		vkCmdPushConstants(gpu.cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
		vkCmdDispatch(gpu.cmd, (rgb.width + 7) / 8, (rgb.height + 7) / 8, 1);
		gpu.Barrier(rgb.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
		return true;
	}
	void Record(const Link::Picture& info, std::vector<uint8_t>& to) const {
		rgb.Pixels(gpu, [&](const uint8_t* p, VkDeviceSize) {
			const auto* head = reinterpret_cast<const uint8_t*>(&info);
			to.insert(to.end(), head, head + sizeof(info));
			const uint32_t n = std::max(rgb.height / 432u, 1u); // 432 rows
			for (uint32_t y = 0; y < 432; y++) {
				for (uint32_t x = 0; x < 432 * rgb.width / rgb.height; x++) {
					uint32_t sum = 0;
					for (uint32_t k = 0; k < n * n; k++) { sum += p[((size_t(y) * n + k / n) * rgb.width + size_t(x) * n + k % n) * 4 + 1]; }
					to.push_back(static_cast<uint8_t>(sum / (n * n)));
				}
			}
		});
	}
	void Dump(const char* path) const {
		rgb.Pixels(gpu, [&](uint8_t* p, VkDeviceSize size) {
		if (FILE* f = std::fopen(path, "wb")) {
			uint8_t h[54] = {'B', 'M'};
			const auto put = [&](int at, uint32_t v) { std::memcpy(h + at, &v, 4); };
			put(2, static_cast<uint32_t>(54 + size)), put(10, 54), put(14, 40), put(18, rgb.width), put(22, static_cast<uint32_t>(-static_cast<int32_t>(rgb.height))), put(26, 1u | 32u << 16u), put(34, static_cast<uint32_t>(size));
			for (VkDeviceSize i = 0; i < size; i += 4) { std::swap(p[i], p[i + 2]); }
			std::fwrite(h, 1, sizeof(h), f);
			std::fwrite(p, 1, size, f);
			std::fclose(f);
			std::printf("wrote %s\n", path);
		}
		});
	}
};

// The emulator's menu, or a message of the app, on the GPU.
struct OverlayImage {
	const Gpu&     gpu;
	bool           says = true; // in the log what it shows
	Image          image; // general layout
	Link::Overlay  info;  // what it shows; width 0: nothing
	VkBuffer       buffer = VK_NULL_HANDLE;
	VkDeviceMemory memory = VK_NULL_HANDLE;
	uint8_t*       pixels = nullptr;
	VkDeviceSize   room   = 0;

	void Room(VkDeviceSize size) {
		if (size <= room) { return; }
		vkDestroyBuffer(gpu.device, buffer, nullptr); // (the GPU is idle: every picture is waited for)
		vkFreeMemory(gpu.device, memory, nullptr);
		VkBufferCreateInfo bi {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		bi.size  = size;
		bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		Vk(vkCreateBuffer(gpu.device, &bi, nullptr, &buffer), "vkCreateBuffer");
		VkMemoryRequirements r;
		vkGetBufferMemoryRequirements(gpu.device, buffer, &r);
		VkMemoryAllocateInfo a {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size, gpu.Memory(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
		Vk(vkAllocateMemory(gpu.device, &a, nullptr, &memory), "vkAllocateMemory");
		Vk(vkBindBufferMemory(gpu.device, buffer, memory, 0), "vkBindBufferMemory");
		Vk(vkMapMemory(gpu.device, memory, 0, size, 0, reinterpret_cast<void**>(&pixels)), "vkMapMemory");
		room = size;
	}
	// Brings in what changed; `show` then records what else to do with the image, and runs it. `whole`, if given, gets the picture as it came.
	template <class F> void Update(Overlay& from, F show, std::vector<uint8_t>* whole) {
		std::unique_lock lock(from.mutex, std::try_to_lock); // a part is being unpacked: the next picture will do
		if (!lock.owns_lock()) { return; }
		from.Fit();
		if (!from.fresh) { return; }
		from.fresh     = false;
		const auto was = info;
		info           = from.info;
		if (info.width == 0) {
			if (says && was.width != 0) { std::printf("menu: gone (%llu)\n", static_cast<unsigned long long>(info.number)); std::fflush(stdout); }
			return;
		}
		const uint32_t w = from.width, h = from.height, left = from.left, top = from.top, wide = from.right - from.left, high = from.bottom - from.top;
		const bool     made = image.width != w || image.height != h;
		Room(VkDeviceSize {wide} * high * 4);
		for (uint32_t y = 0; y < high; y++) { std::memcpy(pixels + size_t {y} * wide * 4, from.made.data() + (size_t {top + y} * w + left) * 4, size_t {wide} * 4); }
		if (whole != nullptr) { *whole = from.whole; }
		from.right = 0;
		lock.unlock();
		if (made) { // the first of a size is always the whole
			if (image.width != 0) { image.Free(gpu); }
			image.Make(gpu, w, h, VK_FORMAT_R8G8B8A8_UNORM);
		}
		if (says && (was.width != info.width || was.height != info.height || was.wants_input != info.wants_input)) {
			std::printf("menu: %ux%u, shown with %ux%u, %s\n", info.width, info.height, w, h, info.wants_input != 0 ? "takes the controllers" : "a message");
			std::fflush(stdout);
		}
		gpu.Begin();
		gpu.Barrier(image.image, made ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
		VkBufferImageCopy c {};
		c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		c.imageOffset      = {static_cast<int32_t>(left), static_cast<int32_t>(top), 0};
		c.imageExtent      = {wide, high, 1};
		vkCmdCopyBufferToImage(gpu.cmd, buffer, image.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
		gpu.Barrier(image.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
		show();
	}
};

// What the app says itself (messages.inc) while there is nothing of the emulator to show.
struct Message {
	enum What { NOTHING, WAITING, ENDED };
	Overlay      picture;
	OverlayImage image;
	What         what = NOTHING, wanted = NOTHING;
	double       since = 0;

	// Once for each picture of the headset. A black picture is one, too: the title wants it. Only after a second: a connection that is made anew at once
	// (after a damaged message, or with another output for the sound) is no end.
	void Look(const Wire& wire, bool menu) {
		const What now = wire.up || menu ? NOTHING : wire.ended ? ENDED : WAITING;
		if (now != wanted) { wanted = now, since = Now(); }
		if (wanted == what || (wanted != NOTHING && Now() - since < 1000)) { return; }
		what = wanted;
		std::printf("message: %s\n", Name());
		std::fflush(stdout);
		if (what == NOTHING) { picture.Clear(); return; }
		Link::Overlay o;
		o.number = 1;
		o.width = o.part_width = MESSAGE_WIDTH, o.height = o.part_height = MESSAGE_HEIGHT;
		(void)picture.Put(o, what == ENDED ? std::span<const uint8_t>(MESSAGE_ENDED) : std::span<const uint8_t>(MESSAGE_WAITING));
	}
	const char* Name() const { return what == ENDED ? "ended" : what == WAITING ? "waiting" : "nothing"; }
};

// ---- Figures, once a second

struct Figures {
	std::vector<float> decode, wire, encode, loop, age;
	uint32_t           shown = 0, pictures = 0, broken = 0, states = 0, seen = 0;
	float              gaze[4] = {9, -9, 9, -9}; // degrees: left, right, down, up, where the eyes looked
	std::vector<float> across, along; // Sharp
	struct Looked { uint64_t sequence; float x, y; };
	std::vector<Looked> looked;
	double             since = Now();
	std::vector<std::pair<uint64_t, double>> sent; // when each State went out

	static float Mid(std::vector<float>& v) {
		if (v.empty()) { return 0; }
		std::nth_element(v.begin(), v.begin() + static_cast<long>(v.size() / 2), v.end());
		return v[v.size() / 2];
	}
	void Sent(uint64_t sequence) {
		sent.emplace_back(sequence, Now());
		if (sent.size() > 512) { sent.erase(sent.begin(), sent.begin() + 256); }
	}
	void Look(const Link::State& s) {
		states++;
		if (s.gaze_valid == 0) { return; }
		const float x = std::atan2(s.gaze[0], -s.gaze[2]) * 57.2958f, y = std::atan2(s.gaze[1], -s.gaze[2]) * 57.2958f;
		looked.push_back({s.sequence, x, y});
		if (looked.size() > 512) { looked.erase(looked.begin(), looked.begin() + 256); }
		if (seen++ == 0) { gaze[0] = gaze[1] = x, gaze[2] = gaze[3] = y; }
		gaze[0] = std::min(gaze[0], x), gaze[1] = std::max(gaze[1], x), gaze[2] = std::min(gaze[2], y), gaze[3] = std::max(gaze[3], y);
	}
	// How fine the title drew at a place (0 to 1) of an evenly spaced eye: its pixels for one of the picture, against the most it has.
	static float Fineness(const uint16_t* t, uint32_t n, float at) {
		constexpr uint32_t W = 32;
		int      most = 1;
		for (uint32_t i = W; i < n; i++) { most = std::max(most, t[i] - t[i - W]); }
		const auto i = std::clamp(static_cast<int>(at * static_cast<float>(n)) + int(W / 2), int(W), int(n) - 1);
		return static_cast<float>(t[i] - t[i - W]) / static_cast<float>(most);
	}
	// Where the player looked when the title asked: how much of its finest detail did it draw there, sideways and up.
	void Sharp(const Received& in) {
		const auto& i = in.info;
		if (i.columns < 64 || i.rows < 64) { return; }
		for (const auto& l: looked) {
			if (l.sequence != i.state) { continue; }
			const float x = std::tan(l.x / 57.2958f), y = std::tan(l.y / 57.2958f), wide = i.optics.out + i.optics.in, high = i.optics.top + i.optics.bottom;
			const auto* right = in.tables.data() + i.columns + i.rows;
			const float v     = (i.optics.top - y) / high;
			across.push_back(std::min(Fineness(in.tables.data(), i.columns, (x + i.optics.out) / wide), Fineness(right, i.columns, (x + i.optics.in) / wide)));
			along.push_back(std::min(Fineness(in.tables.data() + i.columns, i.rows, v), Fineness(right + i.columns, i.rows, v)));
		}
	}
	void Got(const Received& in, float decode_ms) {
		Sharp(in);
		pictures++;
		decode.push_back(decode_ms);
		wire.push_back(static_cast<float>(in.last - in.first));
		encode.push_back(in.info.encode_ms);
		age.push_back(static_cast<float>(Now() - in.last));
		for (const auto& [sequence, at]: sent) {
			if (sequence == in.info.state) { loop.push_back(static_cast<float>(Now() - at)); }
		}
	}
	void Say(Wire& wire_) {
		const double now = Now();
		if (now - since < 1000) { return; }
		uint32_t missed = 0;
		{ std::lock_guard lock(wire_.mutex); std::swap(missed, wire_.missed); }
		if (pictures != 0 || shown != 0) {
			std::printf("%5.1f pictures/s (%u skipped, %u broken), headset %5.1f/s | ms: encode %.1f, wire %.1f, waiting %.1f, decode %.1f, head to picture %.1f\n",
			            pictures * 1000 / (now - since), missed, broken, shown * 1000 / (now - since), Mid(encode), Mid(wire), Mid(age), Mid(decode), Mid(loop));
			if (const auto n = wire_.shakes.exchange(0); n != 0) {
				std::lock_guard lock(wire_.shake_mutex);
				std::printf("      controllers shake: %u changes, now %.2f at %.0f Hz left, %.2f at %.0f Hz right\n", n, wire_.shake_now[0].strength, wire_.shake_now[0].hz, wire_.shake_now[1].strength, wire_.shake_now[1].hz);
			}
			if (seen != 0) { std::printf("      eyes seen %3u %%, looking %+.0f to %+.0f degrees sideways, %+.0f to %+.0f up\n", seen * 100 / states, gaze[0], gaze[1], gaze[2], gaze[3]); }
			else { std::printf("      eyes not seen: the title's sharp part stays in the middle\n"); }
			if (!across.empty()) { std::printf("      detail where you look: %.0f %% of the title's finest sideways, %.0f %% up and down\n", Mid(across) * 100, Mid(along) * 100); }
			wire_.speaker.Say();
			std::fflush(stdout);
		}
		auto keep = std::move(sent);
		auto eyes = std::move(looked);
		*this     = {};
		sent      = std::move(keep);
		looked    = std::move(eyes);
	}
};

// ---- OpenXR

struct Headset {
	XrInstance  instance = XR_NULL_HANDLE;
	XrSystemId  system   = XR_NULL_SYSTEM_ID;
	XrSession   session  = XR_NULL_HANDLE;
	XrSpace     view = XR_NULL_HANDLE, local = XR_NULL_HANDLE, stage = XR_NULL_HANDLE, gaze_space = XR_NULL_HANDLE;
	// Where the player sits: everything is placed from here. The room's middle and forward at head height, or, once the
	// player recentres in the headset, the place and direction chosen there.
	XrSpace     seat          = XR_NULL_HANDLE;
	bool        recentred     = false, has_presence = false, present = true;
	XrTime      recentred_at  = 0; // the runtime's time from which the new place holds
	double      seated_at     = 0, last_worn = 0;
	float       told_mm       = 0;
	XrActionSet actions = XR_NULL_HANDLE;
	XrAction    gaze    = XR_NULL_HANDLE;
	struct Chain {
		XrSwapchain                            handle = XR_NULL_HANDLE;
		std::vector<XrSwapchainImageVulkanKHR> images;
		uint32_t                               width = 0, height = 0, layers = 0;
	};
	Chain       eyes_chain, flat_chain, overlay_chain, message_chain; // two layers, one for each eye; one layer, for both; the same
	XrPosef     plane {{0, 0, 0, 1}, {0, 0, -PLANE_DISTANCE_M}}; // where a flat picture hangs, from the seat: straight ahead
	bool        has_gaze = false, running = false, focused = false, over = false;
	std::string name;
	uint32_t    wanted_width = 0, wanted_height = 0;

	void Check(XrResult r, const char* what) const {
		if (XR_FAILED(r)) {
			char text[XR_MAX_RESULT_STRING_SIZE] = "?";
			if (instance != XR_NULL_HANDLE) { xrResultToString(instance, r, text); } else { std::snprintf(text, sizeof(text), "%d", r); }
			Die(std::string(what) + " failed: " + text);
		}
	}
	template <class F> F Function(const char* n) const {
		PFN_xrVoidFunction f = nullptr;
		Check(xrGetInstanceProcAddr(instance, n, &f), n);
		return reinterpret_cast<F>(f);
	}
	static std::vector<std::string> Words(const std::string& s) {
		std::vector<std::string> out(1);
		for (char c: s) { if (c == ' ') { out.emplace_back(); } else if (c != '\0') { out.back() += c; } }
		std::erase(out, "");
		return out;
	}
	void Start(Gpu& gpu) {
		uint32_t n = 0;
		Check(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr), "looking for an OpenXR runtime");
		std::vector<XrExtensionProperties> offered(n, {XR_TYPE_EXTENSION_PROPERTIES});
		xrEnumerateInstanceExtensionProperties(nullptr, n, &n, offered.data());
		has_gaze = std::any_of(offered.begin(), offered.end(), [](const auto& e) { return std::strcmp(e.extensionName, XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME) == 0; });
		has_presence = std::any_of(offered.begin(), offered.end(), [](const auto& e) { return std::strcmp(e.extensionName, XR_EXT_USER_PRESENCE_EXTENSION_NAME) == 0; });
		std::vector<const char*> use {XR_KHR_VULKAN_ENABLE_EXTENSION_NAME};
		if (has_gaze) { use.push_back(XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME); }
		if (has_presence) { use.push_back(XR_EXT_USER_PRESENCE_EXTENSION_NAME); }
		frame_profile = std::any_of(offered.begin(), offered.end(), [](const auto& e) { return std::strcmp(e.extensionName, "XR_VALVE_frame_controller_interaction") == 0; });
		if (frame_profile) { use.push_back("XR_VALVE_frame_controller_interaction"); }
		XrInstanceCreateInfo ii {XR_TYPE_INSTANCE_CREATE_INFO};
		std::strcpy(ii.applicationInfo.applicationName, "Kyty headset");
		ii.applicationInfo.apiVersion = XR_API_VERSION_1_0;
		ii.enabledExtensionCount      = static_cast<uint32_t>(use.size());
		ii.enabledExtensionNames      = use.data();
		Check(xrCreateInstance(&ii, &instance), "xrCreateInstance");
		XrSystemGetInfo si {XR_TYPE_SYSTEM_GET_INFO};
		si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
		for (bool told = false;; told = true) {
			const auto r = xrGetSystem(instance, &si, &system);
			if (r != XR_ERROR_FORM_FACTOR_UNAVAILABLE) { Check(r, "looking for a headset"); break; }
			if (!told) { std::printf("waiting for a headset\n"); }
			if (!g_run) { std::exit(0); }
			std::this_thread::sleep_for(std::chrono::seconds(1));
		}
		XrSystemEyeGazeInteractionPropertiesEXT gp {XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT};
		XrSystemProperties                      sp {XR_TYPE_SYSTEM_PROPERTIES, has_gaze ? &gp : nullptr};
		Check(xrGetSystemProperties(instance, system, &sp), "xrGetSystemProperties");
		has_gaze = has_gaze && gp.supportsEyeGazeInteraction == XR_TRUE;
		name     = sp.systemName;
		XrViewConfigurationView vc[2] {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
		Check(xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, vc), "view sizes");
		wanted_width = vc[0].recommendedImageRectWidth, wanted_height = vc[0].recommendedImageRectHeight;
		std::printf("headset: %s, asks for %ux%u an eye, eye tracking: %s\n", name.c_str(), wanted_width, wanted_height, has_gaze ? "yes" : "no");

		XrGraphicsRequirementsVulkanKHR req {XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
		Check(Function<PFN_xrGetVulkanGraphicsRequirementsKHR>("xrGetVulkanGraphicsRequirementsKHR")(instance, system, &req), "graphics requirements");
		const auto names = [&](auto f) {
			uint32_t size = 0;
			Check(f(instance, system, 0, &size, nullptr), "Vulkan extensions");
			std::string s(size, '\0');
			Check(f(instance, system, size, &size, s.data()), "Vulkan extensions");
			return Words(s);
		};
		gpu.names[0] = names(Function<PFN_xrGetVulkanInstanceExtensionsKHR>("xrGetVulkanInstanceExtensionsKHR"));
		gpu.names[1] = names(Function<PFN_xrGetVulkanDeviceExtensionsKHR>("xrGetVulkanDeviceExtensionsKHR"));
		gpu.MakeInstance();
		Check(Function<PFN_xrGetVulkanGraphicsDeviceKHR>("xrGetVulkanGraphicsDeviceKHR")(instance, system, gpu.instance, &gpu.physical), "the headset's GPU");
		gpu.MakeDevice();
		XrGraphicsBindingVulkanKHR gb {XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR, nullptr, gpu.instance, gpu.physical, gpu.device, gpu.family, 0};
		XrSessionCreateInfo        sc {XR_TYPE_SESSION_CREATE_INFO, &gb, 0, system};
		Check(xrCreateSession(instance, &sc, &session), "xrCreateSession");
		XrReferenceSpaceCreateInfo rs {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
		rs.poseInReferenceSpace.orientation.w = 1;
		rs.referenceSpaceType                 = XR_REFERENCE_SPACE_TYPE_VIEW;
		Check(xrCreateReferenceSpace(session, &rs, &view), "view space");
		rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
		Check(xrCreateReferenceSpace(session, &rs, &local), "local space");
		rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
		if (XR_FAILED(xrCreateReferenceSpace(session, &rs, &stage))) { stage = XR_NULL_HANDLE; }
		std::printf("the room: %s, whether it is worn: %s\n", stage != XR_NULL_HANDLE ? "known" : "not known, the place where the headset started counts", has_presence ? "the runtime says" : "by whether it shows pictures");
		MakeInput();
	}
	// The controllers' actions, each with its place on the Steam Frame's controllers and on Touch ones, which other headsets
	// are taken for. A place that starts with "l" or "r" is on that hand.
	enum Pad { TRIGGER, SQUEEZE, STICK, STICK_CLICK, BUMPER, A, B, X, Y, UP, DOWN, LEFT, RIGHT, MENU, VIEW, GRIP, SHAKE, PAD_COUNT };
	struct Place { const char* name; XrActionType type; uint32_t button; const char *frame[2], *touch[2]; };
	static constexpr Place PADS[PAD_COUNT] = {
	    {"trigger", XR_ACTION_TYPE_FLOAT_INPUT, 0, {"input/trigger/value", "input/trigger/value"}, {"input/trigger/value", "input/trigger/value"}},
	    {"squeeze", XR_ACTION_TYPE_FLOAT_INPUT, 0, {"input/squeeze/value", "input/squeeze/value"}, {nullptr, nullptr}},
	    {"stick", XR_ACTION_TYPE_VECTOR2F_INPUT, 0, {"input/thumbstick", "input/thumbstick"}, {"input/thumbstick", "input/thumbstick"}},
	    {"stick_click", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_STICK, {"input/thumbstick/click", "input/thumbstick/click"}, {"input/thumbstick/click", "input/thumbstick/click"}},
	    {"bumper", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_BUMPER, {"input/bumper/click", "input/bumper/click"}, {"input/squeeze/value", "input/squeeze/value"}},
	    {"a", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_A, {nullptr, "input/a/click"}, {nullptr, "input/a/click"}},
	    {"b", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_B, {nullptr, "input/b/click"}, {nullptr, "input/b/click"}},
	    {"x", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_X, {nullptr, "input/x/click"}, {"input/x/click", nullptr}},
	    {"y", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_Y, {nullptr, "input/y/click"}, {"input/y/click", nullptr}},
	    {"up", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_UP, {"input/dpad_up/click", nullptr}, {nullptr, nullptr}},
	    {"down", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_DOWN, {"input/dpad_down/click", nullptr}, {nullptr, nullptr}},
	    {"left", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_LEFT, {"input/dpad_left/click", nullptr}, {nullptr, nullptr}},
	    {"right", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_RIGHT, {"input/dpad_right/click", nullptr}, {nullptr, nullptr}},
	    {"menu", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_MENU, {nullptr, "input/menu/click"}, {"input/menu/click", nullptr}},
	    {"view", XR_ACTION_TYPE_BOOLEAN_INPUT, Link::HAND_VIEW, {"input/view/click", nullptr}, {nullptr, nullptr}},
	    {"hand", XR_ACTION_TYPE_POSE_INPUT, 0, {"input/grip/pose", "input/grip/pose"}, {"input/grip/pose", "input/grip/pose"}},
	    {"shake", XR_ACTION_TYPE_VIBRATION_OUTPUT, 0, {"output/haptic", "output/haptic"}, {"output/haptic", "output/haptic"}},
	};
	XrAction pads[PAD_COUNT] {};
	XrPath   hand_path[2] {};
	XrSpace  hand_space[2] {};
	bool     frame_profile = false;
	uint32_t hands_seen    = 0;

	XrAction MakeAction(const char* n, XrActionType type, bool hands) {
		XrActionCreateInfo ac {XR_TYPE_ACTION_CREATE_INFO};
		ac.actionType = type;
		std::strcpy(ac.actionName, n);
		std::strcpy(ac.localizedActionName, n);
		if (hands) { ac.countSubactionPaths = 2, ac.subactionPaths = hand_path; }
		XrAction made = XR_NULL_HANDLE;
		Check(xrCreateAction(actions, &ac, &made), n);
		return made;
	}
	bool Suggest(const char* profile, const std::vector<XrActionSuggestedBinding>& b) {
		XrInteractionProfileSuggestedBinding sb {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
		if (XR_FAILED(xrStringToPath(instance, profile, &sb.interactionProfile))) { return false; }
		sb.countSuggestedBindings = static_cast<uint32_t>(b.size());
		sb.suggestedBindings      = b.data();
		const auto r = xrSuggestInteractionProfileBindings(instance, &sb);
		std::printf("controls of %s: %s\n", profile, XR_SUCCEEDED(r) ? "taken" : "not known to the runtime");
		return XR_SUCCEEDED(r);
	}
	void MakeInput() {
		XrActionSetCreateInfo as {XR_TYPE_ACTION_SET_CREATE_INFO};
		std::strcpy(as.actionSetName, "player");
		std::strcpy(as.localizedActionSetName, "Player");
		Check(xrCreateActionSet(instance, &as, &actions), "xrCreateActionSet");
		const char* HANDS[2] = {"/user/hand/left", "/user/hand/right"};
		for (int i = 0; i < 2; i++) { xrStringToPath(instance, HANDS[i], &hand_path[i]); }
		std::vector<XrActionSuggestedBinding> frame, touch;
		for (int i = 0; i < PAD_COUNT; i++) {
			pads[i] = MakeAction(PADS[i].name, PADS[i].type, true);
			for (int hand = 0; hand < 2; hand++) {
				const auto add = [&](const char* place, auto& to) {
					XrPath path = XR_NULL_PATH;
					if (place != nullptr && XR_SUCCEEDED(xrStringToPath(instance, (std::string(HANDS[hand]) + "/" + place).c_str(), &path))) { to.push_back({pads[i], path}); }
				};
				add(PADS[i].frame[hand], frame);
				add(PADS[i].touch[hand], touch);
			}
		}
		if (frame_profile) { Suggest("/interaction_profiles/valve/frame_controller_valve", frame); }
		Suggest("/interaction_profiles/oculus/touch_controller", touch);
		XrActionSpaceCreateInfo sp {XR_TYPE_ACTION_SPACE_CREATE_INFO};
		sp.poseInActionSpace.orientation.w = 1;
		if (has_gaze) {
			gaze = MakeAction("gaze", XR_ACTION_TYPE_POSE_INPUT, false);
			XrPath path = XR_NULL_PATH;
			xrStringToPath(instance, "/user/eyes_ext/input/gaze_ext/pose", &path);
			if (Suggest("/interaction_profiles/ext/eye_gaze_interaction", {{gaze, path}})) {
				sp.action = gaze;
				Check(xrCreateActionSpace(session, &sp, &gaze_space), "gaze space");
			}
		}
		for (int i = 0; i < 2; i++) {
			sp.action        = pads[GRIP];
			sp.subactionPath = hand_path[i];
			Check(xrCreateActionSpace(session, &sp, &hand_space[i]), "hand space");
		}
		XrSessionActionSetsAttachInfo at {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO, nullptr, 1, &actions};
		Check(xrAttachSessionActionSets(session, &at), "attaching actions");
	}
	// After xrSyncActions.
	void ReadHands(XrTime time, Link::State& s) {
		for (int i = 0; i < 2; i++) {
			auto&      h    = s.hands[i];
			const auto info = [&](Pad p) { XrActionStateGetInfo g {XR_TYPE_ACTION_STATE_GET_INFO}; g.action = pads[p]; g.subactionPath = hand_path[i]; return g; };
			const auto number = [&](Pad p) { const auto g = info(p); XrActionStateFloat v {XR_TYPE_ACTION_STATE_FLOAT}; xrGetActionStateFloat(session, &g, &v); return v.isActive == XR_TRUE ? v.currentState : 0.0f; };
			const auto g = info(GRIP);
			XrActionStatePose there {XR_TYPE_ACTION_STATE_POSE};
			xrGetActionStatePose(session, &g, &there);
			h.connected = there.isActive == XR_TRUE ? 1 : 0;
			if (h.connected == 0) { continue; }
			h.trigger = number(TRIGGER), h.squeeze = number(SQUEEZE);
			const auto sg = info(STICK);
			XrActionStateVector2f stick {XR_TYPE_ACTION_STATE_VECTOR2F};
			xrGetActionStateVector2f(session, &sg, &stick);
			if (stick.isActive == XR_TRUE) { h.stick_x = stick.currentState.x, h.stick_y = stick.currentState.y; }
			for (int p = 0; p < PAD_COUNT; p++) {
				if (PADS[p].button == 0) { continue; }
				const auto bg = info(static_cast<Pad>(p));
				XrActionStateBoolean v {XR_TYPE_ACTION_STATE_BOOLEAN};
				xrGetActionStateBoolean(session, &bg, &v);
				if (v.isActive != XR_TRUE) { continue; } // (not on this controller)
				h.has |= PADS[p].button;
				if (v.currentState == XR_TRUE) { h.buttons |= PADS[p].button; }
			}
			XrPosef p;
			if (Locate(hand_space[i], seat, time, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT, p)) { h.pose = FromXr(p); }
		}
		const uint32_t seen = s.hands[0].connected | s.hands[1].connected << 1u;
		if (seen != hands_seen) {
			hands_seen = seen;
			XrInteractionProfileState now {XR_TYPE_INTERACTION_PROFILE_STATE};
			char     profile[XR_MAX_PATH_LENGTH] = "?";
			uint32_t n = 0;
			if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(session, hand_path[(seen & 2u) != 0 ? 1 : 0], &now)) && now.interactionProfile != XR_NULL_PATH) { xrPathToString(instance, now.interactionProfile, sizeof(profile), &n, profile); }
			std::printf("controllers: left %s, right %s (%s)\n", (seen & 1u) != 0 ? "on" : "off", (seen & 2u) != 0 ? "on" : "off", profile);
		}
	}
	// Each frame while they shake; a little longer than a frame, so that it does not stutter.
	HandDrive drives[2];
	float     driven[2] {};    // how strong each motor runs, as last sent
	double    driven_at[2] {}; // and when: a vibration lasts 40 ms and is sent again before it ends
	// What the title makes felt, in the way these controllers can give it.
	void DriveHands(const Wire::Shake (&hands)[2]) {
		const double now = Now();
		for (int i = 0; i < 2; i++) { const float drive = drives[i].Next(hands[i].strength, now); ShakeHand(i, drive, now, 0, drives[i].run_ms); }
	}
	// As it is told, for the feel test.
	void ShakeHands(const Wire::Shake (&hands)[2]) {
		for (int i = 0; i < 2; i++) { ShakeHand(i, hands[i].strength, Now(), hands[i].hz); }
	}
	void ShakeHand(int i, float strength, double now, float hz = 0, double ms = 40) {
		if (!focused) { return; }
		XrHapticActionInfo to {XR_TYPE_HAPTIC_ACTION_INFO, nullptr, pads[SHAKE], hand_path[i]};
		if (strength <= 0) {
			if (driven[i] > 0) { xrStopHapticFeedback(session, &to); }
			driven[i] = 0;
			return;
		}
		if (std::abs(strength - driven[i]) < 0.04f && now - driven_at[i] < 24) { return; }
		driven[i] = strength, driven_at[i] = now;
		XrHapticVibration v {XR_TYPE_HAPTIC_VIBRATION, nullptr, static_cast<XrDuration>(ms * 1e6), hz > 0 ? hz : XR_FREQUENCY_UNSPECIFIED, std::min(strength, 1.0f)};
		xrApplyHapticFeedback(session, &to, reinterpret_cast<const XrHapticBaseHeader*>(&v));
	}
	void MakeSwapchain(Chain& chain, uint32_t w, uint32_t h, uint32_t layers) const {
		if (chain.width == w && chain.height == h) { return; }
		if (chain.handle != XR_NULL_HANDLE) { xrDestroySwapchain(chain.handle); }
		uint32_t n = 0;
		xrEnumerateSwapchainFormats(session, 0, &n, nullptr);
		std::vector<int64_t> formats(n);
		xrEnumerateSwapchainFormats(session, n, &n, formats.data());
		// The pixels are display-encoded already: they are copied as they are into an sRGB image.
		if (std::find(formats.begin(), formats.end(), int64_t(VK_FORMAT_R8G8B8A8_SRGB)) == formats.end()) { Die("the runtime has no R8G8B8A8_SRGB images"); }
		XrSwapchainCreateInfo ci {XR_TYPE_SWAPCHAIN_CREATE_INFO};
		ci.usageFlags  = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
		ci.format      = VK_FORMAT_R8G8B8A8_SRGB;
		ci.sampleCount = ci.faceCount = ci.mipCount = 1;
		ci.width = chain.width = w;
		ci.height = chain.height = h;
		ci.arraySize = chain.layers = layers;
		Check(xrCreateSwapchain(session, &ci, &chain.handle), "xrCreateSwapchain");
		xrEnumerateSwapchainImages(chain.handle, 0, &n, nullptr);
		chain.images.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
		Check(xrEnumerateSwapchainImages(chain.handle, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(chain.images.data())), "swapchain images");
	}
	void Events() {
		for (XrEventDataBuffer e {XR_TYPE_EVENT_DATA_BUFFER}; xrPollEvent(instance, &e) == XR_SUCCESS; e = {XR_TYPE_EVENT_DATA_BUFFER}) {
			if (e.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) { over = true; }
			if (e.type == XR_TYPE_EVENT_DATA_USER_PRESENCE_CHANGED_EXT) { present = reinterpret_cast<const XrEventDataUserPresenceChangedEXT&>(e).isUserPresent == XR_TRUE; }
			if (e.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING && seat != XR_NULL_HANDLE && Now() - seated_at > 2000 &&
			    reinterpret_cast<const XrEventDataReferenceSpaceChangePending&>(e).referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) {
				recentred    = true;
				recentred_at = reinterpret_cast<const XrEventDataReferenceSpaceChangePending&>(e).changeTime;
			}
			if (e.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) { continue; }
			const auto state = reinterpret_cast<const XrEventDataSessionStateChanged&>(e).state;
			focused          = state == XR_SESSION_STATE_FOCUSED;
			if (state == XR_SESSION_STATE_READY) {
				XrSessionBeginInfo b {XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
				Check(xrBeginSession(session, &b), "xrBeginSession");
				running = true;
			} else if (state == XR_SESSION_STATE_STOPPING) {
				xrEndSession(session);
				running   = false;
				last_worn = 0;
			} else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING) {
				over = true;
			}
		}
	}
	static bool Locate(XrSpace what, XrSpace base, XrTime time, XrSpaceLocationFlags need, XrPosef& out) {
		XrSpaceLocation l {XR_TYPE_SPACE_LOCATION};
		if (what == XR_NULL_HANDLE || base == XR_NULL_HANDLE || XR_FAILED(xrLocateSpace(what, base, time, &l)) || (l.locationFlags & need) != need) { return false; }
		out = l.pose;
		return true;
	}
	bool Eyes(XrTime time, XrView (&eyes)[2]) const {
		XrViewLocateInfo li {XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, time, view};
		XrViewState      vs {XR_TYPE_VIEW_STATE};
		uint32_t         n = 0;
		eyes[0] = eyes[1] = {XR_TYPE_VIEW};
		return XR_SUCCEEDED(xrLocateViews(session, &li, &vs, 2, &n, eyes)) && (vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) != 0;
	}
	void Read(XrTime time, Link::State& s) {
		XrPosef p;
		if (Locate(view, seat, time, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT, p)) { s.head = FromXr(p); }
		if (Locate(seat, stage, time, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT, p)) { s.origin_in_stage = FromXr(p); }
		if (focused) {
			XrActiveActionSet active {actions, XR_NULL_PATH};
			XrActionsSyncInfo sync {XR_TYPE_ACTIONS_SYNC_INFO, nullptr, 1, &active};
			xrSyncActions(session, &sync);
			ReadHands(time, s);
			if (gaze_space != XR_NULL_HANDLE && Locate(gaze_space, view, time, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT, p)) {
				const auto d = Turn(p.orientation, {0, 0, -1});
				s.gaze_valid = 1;
				s.gaze[0] = d.x, s.gaze[1] = d.y, s.gaze[2] = d.z;
			}
		}
		XrView eyes[2];
		if (Eyes(time, eyes)) { // one field of view for both eyes: the larger on every side
			const auto &l = eyes[0].fov, &r = eyes[1].fov;
			const auto &a = eyes[0].pose.position, &b = eyes[1].pose.position;
			s.optics = {std::max(std::tan(-l.angleLeft), std::tan(r.angleRight)), std::max(std::tan(l.angleRight), std::tan(-r.angleLeft)),
			            std::max(std::tan(l.angleUp), std::tan(r.angleUp)), std::max(std::tan(-l.angleDown), std::tan(-r.angleDown)),
			            std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)) / 2};
			const float mm = s.optics.eye_offset_m * 2000;
			if (std::abs(mm - told_mm) > 0.3f) {
				told_mm = mm;
				std::printf("lenses: %.1f mm apart, out %.3f in %.3f up %.3f down %.3f\n", mm, s.optics.out, s.optics.in, s.optics.top, s.optics.bottom);
			}
		}
	}
	// A picture, in the general layout, into the next image of the swapchain. Records into gpu.cmd and runs it.
	void Show(const Gpu& gpu, VkImage from, const Chain& chain) const {
		uint32_t i = 0;
		XrSwapchainImageAcquireInfo ai {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
		XrSwapchainImageWaitInfo    wi {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, XR_INFINITE_DURATION};
		XrSwapchainImageReleaseInfo ri {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
		Check(xrAcquireSwapchainImage(chain.handle, &ai, &i), "acquiring an image");
		Check(xrWaitSwapchainImage(chain.handle, &wi), "waiting for an image");
		VkImageCopy c[2] {};
		const auto [width, height, layers] = std::tuple(chain.width, chain.height, chain.layers);
		const VkImage to = chain.images[i].image;
		for (uint32_t eye = 0; eye < layers; eye++) {
			c[eye] = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {static_cast<int32_t>(eye * width), 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, eye, 1}, {0, 0, 0}, {width, height, 1}};
		}
		gpu.Barrier(to, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, layers);
		vkCmdCopyImage(gpu.cmd, from, VK_IMAGE_LAYOUT_GENERAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, layers, c);
		gpu.Barrier(to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, layers);
		gpu.Run();
		Check(xrReleaseSwapchainImage(chain.handle, &ri), "releasing an image");
	}
	// The emulator's menu, or a message of the app: before the title's picture, from the seat as that one, so that both go along when the player recentres.
	void Hang(XrCompositionLayerQuad& quad, const Chain& chain, bool in_3d) const {
		const float away   = in_3d ? OVERLAY_DISTANCE_3D_M : OVERLAY_DISTANCE_M, wide = PLANE_WIDTH_M * away / PLANE_DISTANCE_M;
		quad.layerFlags    = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT; // its colours are multiplied by it already
		quad.space         = seat != XR_NULL_HANDLE ? seat : local;
		quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
		quad.subImage      = {chain.handle, {{0, 0}, {static_cast<int32_t>(chain.width), static_cast<int32_t>(chain.height)}}, 0};
		quad.pose          = {{0, 0, 0, 1}, {0, 0, -away}};
		quad.size          = {wide, wide * static_cast<float>(chain.height) / static_cast<float>(chain.width)};
	}
	// The views of a picture, at the pose and with the field of view it was drawn for.
	XrSpace Place(XrTime time, const Link::Picture& p, XrCompositionLayerProjectionView (&views)[2]) const {
		XrView     eyes[2];
		const bool known = Eyes(time, eyes);
		const auto& o    = p.optics;
		for (int eye = 0; eye < 2; eye++) {
			auto& v = views[eye];
			v       = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
			v.pose  = known ? eyes[eye].pose : XrPosef {{0, 0, 0, 1}, {eye == 0 ? -o.eye_offset_m : o.eye_offset_m, 0, 0}};
			if (p.head.valid != 0) { v.pose = Compose(ToXr(p.head), v.pose); }
			v.fov      = {std::atan(eye == 0 ? -o.out : -o.in), std::atan(eye == 0 ? o.in : o.out), std::atan(o.top), std::atan(-o.bottom)};
			v.subImage = {eyes_chain.handle, {{0, 0}, {static_cast<int32_t>(eyes_chain.width), static_cast<int32_t>(eyes_chain.height)}}, static_cast<uint32_t>(eye)};
		}
		return p.head.valid != 0 && seat != XR_NULL_HANDLE ? seat : view;
	}
	// Takes the seat when the headset is first worn, and again when the player recentres. Only the direction and the place
	// count, never a tilt.
	void Sit(XrTime time, bool worn) {
		if ((seat != XR_NULL_HANDLE && (!recentred || time < recentred_at)) || !worn) { return; }
		const XrSpace room = stage != XR_NULL_HANDLE ? stage : local;
		XrPosef       head, chosen {{0, 0, 0, 1}, {0, 0, 0}};
		if (!Locate(view, room, time, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT, head)) { return; }
		if (recentred && !Locate(local, room, time, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT, chosen)) { return; }
		const auto  ahead = Turn(chosen.orientation, {0, 0, -1});
		const float turn  = std::hypot(ahead.x, ahead.z) > 0.2f ? std::atan2(-ahead.x, -ahead.z) : 0.0f;
		XrReferenceSpaceCreateInfo rs {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
		rs.referenceSpaceType   = stage != XR_NULL_HANDLE ? XR_REFERENCE_SPACE_TYPE_STAGE : XR_REFERENCE_SPACE_TYPE_LOCAL;
		rs.poseInReferenceSpace = {{0, std::sin(turn / 2), 0, std::cos(turn / 2)}, {chosen.position.x, head.position.y, chosen.position.z}};
		XrSpace made = XR_NULL_HANDLE;
		if (XR_FAILED(xrCreateReferenceSpace(session, &rs, &made))) { return; }
		if (seat != XR_NULL_HANDLE) { xrDestroySpace(seat); }
		std::printf("%s: %.2f m right and %.2f m back of the room's middle, turned %.0f degrees, head %.2f m up\n", recentred ? "recentred" : "seat",
		            chosen.position.x, chosen.position.z, turn * 57.2958f, head.position.y);
		seat      = made;
		recentred = false;
		seated_at = Now();
	}
	// A short moment without pictures is not taking it off.
	bool Worn(bool shows) {
		if (has_presence ? present : shows) { last_worn = Now(); }
		return Now() - last_worn < 1000;
	}
};

// ---- The feel test (--feel)

struct FeelTest {
	static constexpr uint32_t W = 1600, H = 900;
	const Gpu&  gpu;
	Headset&    headset;
	std::string folder;
	Link::State state, before; // the controllers now and a picture ago
	double      phase = 0;
	VkBuffer       buffer = VK_NULL_HANDLE;
	VkDeviceMemory memory = VK_NULL_HANDLE;
	uint8_t*       pixels = nullptr;

	void MakeBuffer() {
		VkBufferCreateInfo bi {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		bi.size  = VkDeviceSize(W) * H * 4;
		bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		Vk(vkCreateBuffer(gpu.device, &bi, nullptr, &buffer), "vkCreateBuffer");
		VkMemoryRequirements r;
		vkGetBufferMemoryRequirements(gpu.device, buffer, &r);
		VkMemoryAllocateInfo a {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size, gpu.Memory(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
		Vk(vkAllocateMemory(gpu.device, &a, nullptr, &memory), "vkAllocateMemory");
		Vk(vkBindBufferMemory(gpu.device, buffer, memory, 0), "vkBindBufferMemory");
		Vk(vkMapMemory(gpu.device, memory, 0, bi.size, 0, reinterpret_cast<void**>(&pixels)), "vkMapMemory");
	}
	void Page(int n) {
		if (buffer == VK_NULL_HANDLE) { MakeBuffer(); }
		const std::string name = folder + "/page" + std::to_string(n) + ".rgba";
		FILE*             f    = std::fopen(name.c_str(), "rb");
		if (f == nullptr || std::fread(pixels, 1, size_t(W) * H * 4, f) != size_t(W) * H * 4) { Die("no page " + name); }
		std::fclose(f);
		auto& chain = headset.flat_chain;
		headset.MakeSwapchain(chain, W, H, 1);
		uint32_t i = 0;
		XrSwapchainImageAcquireInfo ai {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
		XrSwapchainImageWaitInfo    wi {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, XR_INFINITE_DURATION};
		XrSwapchainImageReleaseInfo ri {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
		headset.Check(xrAcquireSwapchainImage(chain.handle, &ai, &i), "acquiring an image");
		headset.Check(xrWaitSwapchainImage(chain.handle, &wi), "waiting for an image");
		const VkImage to = chain.images[i].image;
		gpu.Begin();
		gpu.Barrier(to, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		VkBufferImageCopy c {};
		c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		c.imageExtent      = {W, H, 1};
		vkCmdCopyBufferToImage(gpu.cmd, buffer, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
		gpu.Barrier(to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
		gpu.Run();
		headset.Check(xrReleaseSwapchainImage(chain.handle, &ri), "releasing an image");
	}
	// One picture of the headset's loop, with what the hands feel. False when it is over.
	bool Frame(const Wire::Shake& shake) {
		headset.Events();
		if (headset.over || !g_run) { return false; }
		if (!headset.running) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); return true; }
		XrFrameState     frame {XR_TYPE_FRAME_STATE};
		XrFrameWaitInfo  fw {XR_TYPE_FRAME_WAIT_INFO};
		XrFrameBeginInfo fb {XR_TYPE_FRAME_BEGIN_INFO};
		headset.Check(xrWaitFrame(headset.session, &fw, &frame), "xrWaitFrame");
		headset.Sit(frame.predictedDisplayTime, headset.Worn(frame.shouldRender == XR_TRUE));
		before = state;
		state  = {};
		headset.Read(frame.predictedDisplayTime, state);
		headset.ShakeHands({shake, shake});
		headset.Check(xrBeginFrame(headset.session, &fb), "xrBeginFrame");
		const auto&            chain = headset.flat_chain;
		XrCompositionLayerQuad quad {XR_TYPE_COMPOSITION_LAYER_QUAD};
		quad.space         = headset.seat != XR_NULL_HANDLE ? headset.seat : headset.local;
		quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
		quad.subImage      = {chain.handle, {{0, 0}, {static_cast<int32_t>(W), static_cast<int32_t>(H)}}, 0};
		quad.pose          = headset.plane;
		quad.size          = {2.2f, 2.2f * H / W};
		const auto*    layer = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
		XrFrameEndInfo fe {XR_TYPE_FRAME_END_INFO, nullptr, frame.predictedDisplayTime, XR_ENVIRONMENT_BLEND_MODE_OPAQUE, frame.shouldRender == XR_TRUE && chain.handle != XR_NULL_HANDLE ? 1u : 0u, &layer};
		headset.Check(xrEndFrame(headset.session, &fe), "xrEndFrame");
		return true;
	}
	// Either hand.
	static bool  Down(const Link::State& s, uint32_t buttons) { return ((s.hands[0].buttons | s.hands[1].buttons) & buttons) != 0; }
	static float Trigger(const Link::State& s) { return std::max(s.hands[0].trigger, s.hands[1].trigger); }
	static float Grip(const Link::State& s) { return std::max(s.hands[0].squeeze, s.hands[1].squeeze); }
	bool         Pulled() const { return Trigger(state) > 0.7f && Trigger(before) <= 0.7f; }
	bool         Gripped() const { return Grip(state) > 0.7f && Grip(before) <= 0.7f; }
	float        Stick() const { const float a = state.hands[0].stick_y, b = state.hands[1].stick_y; return std::abs(a) > std::abs(b) ? a : b; }
	bool         First() const { return Down(state, Link::HAND_A | Link::HAND_X | Link::HAND_DOWN | Link::HAND_LEFT); }
	bool         Second() const { return Down(state, Link::HAND_B | Link::HAND_Y | Link::HAND_UP | Link::HAND_RIGHT); }

	// The weakest strength that is felt: a hum, or knocks of `length_ms` twice a second.
	bool Weakest(const char* what, double length_ms) {
		float  how  = 0.6f;
		double last = Now();
		while (true) {
			const double now = Now();
			how              = std::clamp(how + (std::abs(Stick()) > 0.2f ? Stick() : 0.0f) * 0.35f * static_cast<float>((now - last) / 1000), 0.0f, 1.0f);
			last             = now;
			if (!Frame({length_ms == 0 || std::fmod(now, 500) < length_ms ? how : 0.0f, 0})) { return false; }
			if (Pulled()) { std::printf("feel: weakest %s felt: %.2f\n", what, how); return true; }
		}
	}
	void Run() {
		std::printf("feel test: waits for the headset\n");
		std::fflush(stdout);
		while (!headset.focused || headset.seat == XR_NULL_HANDLE) { if (!Frame({})) { return; } }
		Page(1);
		while (true) { // does the frequency matter
			if (!Frame({First() || Second() ? 0.6f : 0.0f, First() ? 60.0f : 240.0f})) { return; }
			if (Pulled() || Gripped()) { std::printf("feel: 60 and 240 Hz: %s\n", Pulled() ? "different" : "the same"); break; }
		}
		std::fflush(stdout);
		Page(2);
		if (!Weakest("hum", 0)) { return; }
		Page(3);
		if (!Weakest("knock of 25 ms", 25)) { return; }
		std::fflush(stdout);
		Page(4);
		const bool            swapped = (static_cast<int64_t>(Now()) & 1) != 0; // not told
		Libs::Haptics::Shaper shaper;
		double                made = Now() / 1000;
		std::vector<float>    piece;
		while (true) {
			const double t = Now() / 1000;
			piece.clear();
			for (made = std::max(made, t - 0.05); made < t; made += 1.0 / 48000) {
				const double in = std::fmod(made, 4.0), up = in < 2 ? in / 2 : 2 - in / 2;
				phase += 6.283185307 * (35 + 150 * up) / 48000;
				piece.push_back(0.45f * static_cast<float>(std::sin(phase)) + 0.15f * static_cast<float>(std::sin(2 * phase)));
			}
			Wire::Shake shake;
			const bool  a = First(), shaped = a != swapped;
			double      sum = 0;
			for (const float v: piece) { sum += static_cast<double>(v) * v; }
			const auto touch = shaper.Add(piece.data(), piece.size(), 1, 48000);
			if (a || Second()) { shake = shaped ? Wire::Shake {touch.strength, touch.hz} : Wire::Shake {piece.empty() ? 0.0f : std::min(1.0f, static_cast<float>(std::sqrt(2 * sum / static_cast<double>(piece.size())))), 0}; }
			if (!Frame(shake)) { return; }
			if (Pulled() && (a || Second())) { std::printf("feel: engine: %s\n", shaped ? "with the frequency" : "strength alone"); break; }
			if (Gripped()) { std::printf("feel: engine: no difference\n"); break; }
		}
		std::fflush(stdout);
		Page(5);
		const double until = Now() + 5000;
		while (Now() < until) { if (!Frame({})) { return; } }
		std::printf("feel test: ends\n");
	}
};

} // namespace

int main(int argc, char** argv) {
	Wire        wire;
	bool        no_headset = false;
	uint32_t    eye_max    = Link::MAX_EYE_SIZE;
	double      bits = 1.0, seconds = 0;
	std::string dump, record;
	bool        moves = false;
	std::vector<uint8_t> recorded;
	uint32_t    records = 0;
	uint64_t    taken   = 0;
	uint32_t    worn    = 0;
	bool        drive   = false;
	std::string feel; // --feel
	double      off_from = -1, off_to = -1, in_3d = 0; // --off
	std::vector<Link::Optics> lenses; // --lens
	size_t      lens_dumped = 0;
	for (int i = 1; i < argc; i++) {
		const std::string a = argv[i];
		const char*       v = i + 1 < argc ? argv[i + 1] : "";
		if (a == "--no-headset") { no_headset = true; continue; }
		if (a == "--moves") { moves = true; continue; }
		if (a == "--drive") { drive = true; continue; }
		if (a == "--no-sound") { wire.speaker.off = true; continue; }
		i++;
		if (a == "--connect" && std::strchr(v, ':') != nullptr) { wire.host.assign(v, std::strchr(v, ':')); wire.port = std::strchr(v, ':') + 1; }
		else if (a == "--eye") { eye_max = static_cast<uint32_t>(std::atoi(v)); }
		else if (a == "--bits") { bits = std::atof(v); }
		else if (a == "--dump") { dump = v; }
		else if (a == "--off" && std::sscanf(v, "%lf,%lf", &off_from, &off_to) == 2) {}
		else if (a == "--lens") {
			Link::Optics o;
			if (std::sscanf(v, "%f,%f,%f,%f,%f", &o.out, &o.in, &o.top, &o.bottom, &o.eye_offset_m) != 5) { Die("--lens takes five numbers"); }
			o.eye_offset_m /= 1000;
			lenses.push_back(o);
		}
		else if (a == "--record") { record = v; }
		else if (a == "--feel") { feel = v; }
		else if (a == "--speaker") { wire.speaker.want = v; }
		else if (a == "--sound") { wire.speaker.file = v; }
		else if (a == "--seconds") { seconds = std::atof(v); }
		else { Die("unknown option " + a + " (see the head of main.cpp)"); }
	}
	if (eye_max < 256 || eye_max > Link::MAX_EYE_SIZE || bits < 0.1 || bits > 8) { Die("--eye takes 256 to 4096, --bits 0.1 to 8"); }
	std::signal(SIGINT, [](int) { g_run = false; });
#ifdef _WIN32
	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);
	timeBeginPeriod(1);
	SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
#else
	std::signal(SIGPIPE, SIG_IGN);
#endif
	Gpu     gpu;
	Headset headset;
	uint32_t w = eye_max == Link::MAX_EYE_SIZE ? 1728u : eye_max, h = w; // of an eye of the headset's picture
	if (no_headset) {
		gpu.MakeInstance();
		gpu.PickGpu();
		gpu.MakeDevice();
	} else {
		headset.Start(gpu);
		const double scale = std::min(1.0, double(eye_max) / std::max(headset.wanted_width, headset.wanted_height));
		w = static_cast<uint32_t>(headset.wanted_width * scale), h = static_cast<uint32_t>(headset.wanted_height * scale);
	}
	w &= ~15u, h &= ~15u;
	wire.hello.eye_width = w, wire.hello.eye_height = h;
	wire.hello.bits_per_pixel = static_cast<float>(bits);
	wire.hello.picture_bytes  = 1600000; // 768 Mbit/s at 60
	wire.speaker.silent = no_headset;
	wire.speaker.Start();
	if (!feel.empty() && !no_headset) {
		FeelTest {gpu, headset, feel, {}, {}}.Run();
		std::fflush(stdout);
		if (headset.instance != XR_NULL_HANDLE) { xrDestroyInstance(headset.instance); }
		std::_Exit(0);
	}
	std::snprintf(wire.hello.name, sizeof(wire.hello.name), "%s", no_headset ? "test" : headset.name.c_str());
	std::printf("making %ux%u an eye, %.2f bits for each pixel of the title\n", w, h, bits);
	Decoder      decoder(gpu);
	OverlayImage overlay {gpu};
	Message      message {{}, {gpu, false}};
	uint32_t     overlays_dumped = 0;
	wire.thread = std::thread([&] { wire.Main(); });

	Figures       figures;
	Received      in;
	Link::Picture shown;
	bool          have     = false;
	uint64_t      sequence = 0;
	const double  start    = Now();
	auto          next     = Clock::now();
	// Decodes the newest picture, if there is one; `have` tells whether there is one to show.
	const auto take = [&](auto show) {
		if (!wire.Take(in)) { return; }
		if (in.bits.empty()) { have = false; return; }
		const auto& p = in.info;
		if (p.width == 0 || p.width > 2 * Link::MAX_EYE_SIZE || p.height == 0 || p.height > Link::MAX_EYE_SIZE || p.width % 4 != 0 || p.height % 2 != 0 ||
		    p.flat_width > p.width || p.flat_height > p.height || (p.flat_width == 0) != (p.flat_height == 0) ||
		    p.eye_width > p.width / 2 || p.eye_height > p.height || (p.eye_width == 0) != (p.eye_height == 0) || (p.eye_width == 0) == (p.flat_width == 0)) { figures.broken++; return; }
		const double t = Now();
		if (p.flat_width != 0) { decoder.Size(p.width, p.height, p.flat_width, p.flat_height); } else { decoder.Size(p.width, p.height, 2 * w, h); }
		gpu.Begin();
		if (!decoder.Record(in)) { Vk(vkEndCommandBuffer(gpu.cmd), "vkEndCommandBuffer"); figures.broken++; return; }
		show();
		figures.Got(in, static_cast<float>(Now() - t));
		if (!have || (p.flat_width != 0) != (shown.flat_width != 0)) {
			std::printf("%s\n", p.flat_width != 0 ? ("flat picture, " + std::to_string(p.flat_width) + "x" + std::to_string(p.flat_height) + ": on a plane in the room").c_str() : "both eyes: 3D");
		}
		shown = p;
		have  = true;
	};
	// What came of the emulator's menu, or a message of the app, as files.
	const auto dump_overlay = [&](const std::string& kind, const OverlayImage& it, const std::vector<uint8_t>& whole) {
		const auto put = [&](const char* what, uint32_t wide, uint32_t high, const uint8_t* p) {
			const std::string name = dump + "." + kind + what + std::to_string(wide) + "x" + std::to_string(high) + ".rgba";
			if (FILE* f = std::fopen(name.c_str(), "wb")) {
				std::fwrite(p, 4, size_t {wide} * high, f);
				std::fclose(f);
			}
		};
		put("-", it.info.width, it.info.height, whole.data());
		it.image.Pixels(gpu, [&](const uint8_t* p, VkDeviceSize) { put("-shown-", it.image.width, it.image.height, p); });
	};
	while (g_run && !headset.over && (seconds == 0 || Now() - start < seconds * 1000)) {
		Link::State state;
		state.sequence = ++sequence;
		if (no_headset) {
			next += std::chrono::microseconds(8333);
			std::this_thread::sleep_until(next);
			const float half = 0.25f * static_cast<float>(std::sin((Now() - start) / 1000.0)); // turns 29 degrees to each side
			state.head       = {1, {0, std::sin(half), 0, std::cos(half)}, {0, 0, 0}};
			if (moves) {
				const double t     = (Now() - start) / 1000.0;
				const int    way   = static_cast<int>(t / 5.0) % 8;
				const float  swing = static_cast<float>(std::sin(t * 6.283185307 / 2.5));
				const float  turn  = swing * 0.10472f; // half of 12 degrees
				state.head         = {1, {0, 0, 0, way < 3 ? std::cos(turn) : 1.0f}, {0, 0, 0}};
				if (way < 3) { state.head.orientation[way == 0 ? 1 : way == 1 ? 0 : 2] = std::sin(turn); } else if (way < 6) { state.head.position[way - 3] = swing * 0.1f; }
				if (way >= 6) {
					constexpr float SPOTS[6][2] = {{0.5f, 0.0f}, {-0.6f, 0.2f}, {0.0f, -0.5f}, {-0.3f, 0.5f}, {0.4f, -0.4f}, {-0.6f, -0.3f}};
					const auto&     spot        = SPOTS[static_cast<int>(t / 0.4) % 6];
					const float     x           = way == 6 ? spot[0] : 0.5f * static_cast<float>(std::cos(t * 6.283185307));
					const float     y           = way == 6 ? spot[1] : 0.5f * static_cast<float>(std::sin(t * 6.283185307));
					const float     length      = std::sqrt(x * x + y * y + 1.0f);
					state.gaze_valid = 1;
					state.gaze[0] = x / length, state.gaze[1] = y / length, state.gaze[2] = -1.0f / length;
				}
			}
			state.optics     = {1.376f, 0.839f, 1.0f, 1.0f, 0.032f};
			const size_t lens = in_3d != 0 ? static_cast<size_t>((Now() - in_3d) / 8000) : 0;
			if (!lenses.empty()) {
				state.head   = {1, {0, 0, 0, 1}, {0, 0, 0}};
				state.optics = lenses[std::min(lens, lenses.size() - 1)];
			}
			state.gaze_valid = 1;
			figures.Look(state);
			if (have && shown.flat_width == 0 && in_3d == 0) { in_3d = Now(); }
			if (drive) { // made-up controllers: in 3D full throttle on the right trigger, steering a little to the left and right
				for (auto& h: state.hands) { h.connected = 1; h.pose.valid = 1; }
				if (in_3d != 0) {
					state.hands[1].trigger = 1.0f;
					state.hands[0].stick_x = !lenses.empty() ? 0.0f : 0.35f * static_cast<float>(std::sin((Now() - in_3d) / 1000.0));
				}
			}
			const double since = in_3d != 0 ? (Now() - in_3d) / 1000 : -1;
			state.worn         = since >= off_from && since < off_to && off_to > 0 ? 0 : 1;
			if (state.worn != worn) { worn = state.worn; std::printf("the headset is %s (made up)\n", worn != 0 ? "worn" : "not worn"); }
			if (wire.Send(Link::Kind::State, &state, sizeof(state))) { figures.Sent(sequence); }
			wire.overlay.density = message.picture.density = static_cast<float>(w) / (state.optics.out + state.optics.in);
			take([&] { gpu.Run(); });
			std::vector<uint8_t> whole;
			const bool           keep = !dump.empty() && overlays_dumped < 64;
			overlay.Update(wire.overlay, [&] { gpu.Run(); }, keep ? &whole : nullptr);
			if (!whole.empty()) { overlays_dumped++; dump_overlay("overlay-" + std::to_string(overlay.info.number), overlay, whole); }
			message.Look(wire, overlay.info.width != 0);
			std::vector<uint8_t> said;
			message.image.Update(message.picture, [&] { gpu.Run(); }, dump.empty() ? nullptr : &said);
			if (!said.empty()) { dump_overlay(std::string("message-") + message.Name(), message.image, said); }
			if (!lenses.empty() && !dump.empty() && have && in.info.flat_width == 0 && lens_dumped < lenses.size() && in_3d != 0 && Now() - in_3d > 8000.0 * static_cast<double>(lens_dumped) + 6500) {
				const auto& o = in.info.optics;
				std::printf("lens %zu: the picture says out %.4f in %.4f up %.4f down %.4f, eyes %.1f mm apart\n", lens_dumped + 1, o.out, o.in, o.top, o.bottom, o.eye_offset_m * 2000);
				decoder.Size(in.info.width, in.info.height, 2 * 3504, 3504);
				gpu.Begin();
				const bool ok = decoder.Record(in);
				gpu.Run();
				if (ok) { decoder.Dump((dump + "-" + std::to_string(lens_dumped + 1) + ".bmp").c_str()); }
				lens_dumped++;
				std::fflush(stdout);
			}
			if (have && !record.empty() && in.info.number != taken && in.info.flat_width == 0 && records < 2400) {
				taken = in.info.number;
				decoder.Record(in.info, recorded);
				if (records == 600 && !dump.empty()) { // one at the size a Steam Frame asks for
					decoder.Size(in.info.width, in.info.height, 2 * 3504, 3504);
					gpu.Begin();
					if (decoder.Record(in)) { gpu.Run(); decoder.Dump(dump.c_str()); } else { gpu.Run(); }
					dump.clear();
				}
				if (++records == 2400) { std::printf("recorded 2400 pictures\n"); std::fflush(stdout); }
			}
			figures.shown++;
			figures.Say(wire);
			continue;
		}
		headset.Events();
		if (!headset.running) { // stopped by the runtime, as when nobody wears it: the title is told that it is off
			if (worn != 0) { worn = 0; std::printf("the headset has stopped\n"); std::fflush(stdout); }
			(void)wire.Send(Link::Kind::State, &state, sizeof(state)); // (not worn, no controllers)
			figures.Say(wire);
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
			continue;
		}
		XrFrameState     frame {XR_TYPE_FRAME_STATE};
		XrFrameWaitInfo  fw {XR_TYPE_FRAME_WAIT_INFO};
		XrFrameBeginInfo fb {XR_TYPE_FRAME_BEGIN_INFO};
		headset.Check(xrWaitFrame(headset.session, &fw, &frame), "xrWaitFrame");
		state.worn = headset.Worn(frame.shouldRender == XR_TRUE) ? 1 : 0;
		if (state.worn != worn) { worn = state.worn; std::printf("the headset is %s\n", worn != 0 ? "worn" : "not worn"); }
		headset.Sit(frame.predictedDisplayTime, worn != 0);
		headset.Read(frame.predictedDisplayTime, state);
		Wire::Shake shake[2];
		wire.LookAtShake(shake);
		headset.DriveHands(shake);
		figures.Look(state);
		if (wire.Send(Link::Kind::State, &state, sizeof(state))) { figures.Sent(sequence); }
		headset.Check(xrBeginFrame(headset.session, &fb), "xrBeginFrame");
		take([&] {
			const auto& p    = in.info;
			const bool  flat = p.flat_width != 0;
			auto&       to   = flat ? headset.flat_chain : headset.eyes_chain;
			headset.MakeSwapchain(to, flat ? p.flat_width : w, flat ? p.flat_height : h, flat ? 1 : 2);
			headset.Show(gpu, decoder.rgb.image, to);
		});
		if (state.optics.out + state.optics.in > 0.1f) { wire.overlay.density = message.picture.density = static_cast<float>(headset.wanted_width) / (state.optics.out + state.optics.in); }
		overlay.Update(wire.overlay, [&] {
			headset.MakeSwapchain(headset.overlay_chain, overlay.image.width, overlay.image.height, 1);
			headset.Show(gpu, overlay.image.image, headset.overlay_chain);
		}, nullptr);
		message.Look(wire, overlay.info.width != 0);
		message.image.Update(message.picture, [&] {
			headset.MakeSwapchain(headset.message_chain, message.image.image.width, message.image.image.height, 1);
			headset.Show(gpu, message.image.image.image, headset.message_chain);
		}, nullptr);
		XrCompositionLayerProjection       layer {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
		XrCompositionLayerProjectionView   views[2];
		XrCompositionLayerQuad             quad {XR_TYPE_COMPOSITION_LAYER_QUAD}, menu {XR_TYPE_COMPOSITION_LAYER_QUAD};
		const XrCompositionLayerBaseHeader* layers[2]; // (the title's picture, and the menu or a message)
		XrFrameEndInfo                     fe {XR_TYPE_FRAME_END_INFO, nullptr, frame.predictedDisplayTime, XR_ENVIRONMENT_BLEND_MODE_OPAQUE};
		if (have && frame.shouldRender == XR_TRUE) {
			if (shown.flat_width != 0) {
				const auto& chain  = headset.flat_chain;
				quad.space         = headset.seat != XR_NULL_HANDLE ? headset.seat : headset.local;
				quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
				quad.subImage      = {chain.handle, {{0, 0}, {static_cast<int32_t>(chain.width), static_cast<int32_t>(chain.height)}}, 0};
				quad.pose          = headset.plane;
				quad.size          = {PLANE_WIDTH_M, PLANE_WIDTH_M * static_cast<float>(chain.height) / static_cast<float>(chain.width)};
				layers[0]          = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
			} else {
				layer.space     = headset.Place(frame.predictedDisplayTime, shown, views);
				layer.viewCount = 2;
				layer.views     = views;
				layers[0]       = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer);
			}
			fe.layerCount   = 1;
			figures.shown++;
		}
		if (overlay.info.width != 0 && frame.shouldRender == XR_TRUE) { // also without a picture of the title
			headset.Hang(menu, headset.overlay_chain, have && shown.flat_width == 0);
			layers[fe.layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&menu);
		} else if (message.image.info.width != 0 && frame.shouldRender == XR_TRUE) {
			headset.Hang(menu, headset.message_chain, have && shown.flat_width == 0);
			layers[fe.layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&menu);
		}
		fe.layers = layers;
		headset.Check(xrEndFrame(headset.session, &fe), "xrEndFrame");
		figures.Say(wire);
	}
	if (records != 0) {
		if (FILE* f = std::fopen(record.c_str(), "wb")) {
			std::fwrite(recorded.data(), 1, recorded.size(), f);
			std::fclose(f);
			std::printf("wrote %u pictures to %s\n", records, record.c_str());
		}
	}
	if (!dump.empty() && lenses.empty() && have) { decoder.Dump(dump.c_str()); }
	g_run = false;
	wire.Stop();
	wire.speaker.Keep();
	vkDeviceWaitIdle(gpu.device);
	if (headset.instance != XR_NULL_HANDLE) { xrDestroyInstance(headset.instance); }
	std::fflush(stdout);
	std::_Exit(0); // the driver frees the rest
}
