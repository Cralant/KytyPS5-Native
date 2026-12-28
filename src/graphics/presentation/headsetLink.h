#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLINK_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLINK_H_

#include <cstdint>

// What goes over the wire between the emulator and a headset app elsewhere (tools/headset-app). A byte stream; the
// emulator listens, the app connects. Every message is a Header and then `size` bytes. Both ends are little endian.
// The app says Hello once, then sends a State for each picture the headset shows; the emulator sends a Picture for each
// headset flip of the title, but not before the app has said Received for the one before, so that none wait on the way.
// A title shows either both eyes (3D) or one flat picture (its menus and films); each Picture says which it is.
// No graphics or emulator types: the app builds with this file alone.
namespace Libs::Vr::Link {

inline constexpr uint32_t MAGIC        = 0x4c56594bu; // "KYVL"
inline constexpr uint16_t VERSION      = 8;
inline constexpr uint32_t MAX_MESSAGE  = 32u * 1024u * 1024u;
inline constexpr uint32_t MAX_EYE_SIZE = 4096; // of a texture for one eye, and of its tables
inline constexpr uint32_t MAX_OVERLAY_SIZE = 4096; // of the emulator's menu, either way
inline constexpr uint16_t DEFAULT_PORT = 5290;

enum class Kind : uint16_t { Hello = 1, State = 2, Picture = 3, Received = 4, Vibrate = 5, Sound = 6, Overlay = 7 };

struct Header {
	uint32_t magic   = MAGIC;
	uint16_t version = VERSION;
	Kind     kind    = Kind::Hello;
	uint32_t size    = 0;
};
static_assert(sizeof(Header) == 12);

// A pose in metres, right-handed, +y up, -z forward.
struct Pose {
	uint32_t valid          = 0;
	float    orientation[4] = {0.0f, 0.0f, 0.0f, 1.0f}; // x, y, z, w
	float    position[3]    = {0.0f, 0.0f, 0.0f};
};

// Tangents of one eye's field of view, all positive, "out" towards the temple; the other eye mirrors it.
struct Optics {
	float out = 0.0f, in = 0.0f, top = 0.0f, bottom = 0.0f, eye_offset_m = 0.0f;
};

// What is pressed on a controller, by meaning and whichever hand has it.
enum HandButton : uint32_t {
	HAND_A = 1u << 0u, HAND_B = 1u << 1u, HAND_X = 1u << 2u, HAND_Y = 1u << 3u,
	HAND_UP = 1u << 4u, HAND_DOWN = 1u << 5u, HAND_LEFT = 1u << 6u, HAND_RIGHT = 1u << 7u,
	HAND_BUMPER = 1u << 8u, HAND_MENU = 1u << 9u, HAND_VIEW = 1u << 10u, HAND_STICK = 1u << 11u
};

// One of the headset's controllers. Sticks are -1 to 1 with +y up, trigger and squeeze 0 to 1.
struct Hand {
	uint32_t connected = 0;
	uint32_t buttons   = 0;
	uint32_t has       = 0; // the buttons this controller has at all, pressed or not
	Pose     pose; // from the seat, as the head
	float    trigger = 0.0f, squeeze = 0.0f, stick_x = 0.0f, stick_y = 0.0f;
};
static_assert(sizeof(Hand) == 60);

// Emulator to app, at each change and at least twice a second: how strongly the controllers shake from now on, 0 to 1, and how fast (0: as the
// controller likes), until the next one.
struct Vibrate {
	float left = 0.0f, right = 0.0f;
	float left_hz = 0.0f, right_hz = 0.0f;
};

// Emulator to app, while the headset is worn: what the emulator's machine would play. `frames` stereo samples follow, 16
// bits each, left and right in turn.
struct Sound {
	uint32_t rate   = 0; // samples a second
	uint32_t frames = 0;
};
inline constexpr uint32_t MAX_SOUND_FRAMES = 16384;

// App to emulator, first.
struct Hello {
	uint32_t eye_width      = 0; // the size of an eye's picture the app makes; for the log
	uint32_t eye_height     = 0;
	uint32_t picture_bytes  = 0;    // the most bytes a coded picture may have
	float    bits_per_pixel = 0.0f; // and how many bits for each pixel of what it shows
	char     name[64]      = {};
	uint32_t sound          = 0; // not 0: it plays the title's sound (Sound)
};
static_assert(sizeof(Hello) == 84);

// App to emulator, for each picture the headset shows.
struct State {
	uint64_t sequence = 0; // from 1; a Picture names the State it was drawn for
	Pose     head;         // where the head will be when the picture is shown, from the player's seat: its forward, at head height
	Pose     origin_in_stage; // the seat in the room: the room's middle and forward, or where the player recentred
	uint32_t gaze_valid = 0;
	float    gaze[3]    = {0.0f, 0.0f, -1.0f}; // a direction in head space
	Optics   optics;                          // zero until measured
	uint32_t worn = 0;                        // whether the headset is on the player's head
	Hand     hands[2];                        // left, right
};
static_assert(sizeof(State) == 232);

// App to emulator, as soon as a Picture is there: its number.
struct Received {
	uint64_t number = 0;
};

// Emulator to app; the coded picture follows (PyroWave, 4:2:0, BT.709 full range, the title's display-encoded pixels).
// The title's own pixels, not scaled: from the upper left corner both eyes side by side, or, with a flat size, one picture
// for both eyes, which the app hangs in the room. A title that draws foveated squeezes the edges of its eyes; the picture
// goes out like that, and the app spreads it out at its headset's size, with the tables between this and the coded picture:
// `columns` and `rows` places from 0 to 65535 over the eye, one for each pixel of an evenly spaced picture, first the left
// eye's columns and rows, then the right one's. No bytes: show black.
struct Picture {
	uint64_t number     = 0;
	uint64_t state      = 0; // State::sequence of the head pose
	uint32_t width      = 0; // of the coded picture, which can be larger than what is shown
	uint32_t height     = 0;
	Pose     head;           // what the title drew the picture for
	Optics   optics;
	float    encode_ms   = 0.0f; // from the title's picture being ready to the coded one
	uint32_t flat_width  = 0; // not 0: a flat picture of this size
	uint32_t flat_height = 0;
	uint32_t eye_width   = 0; // not 0: both eyes, each of this size
	uint32_t eye_height  = 0;
	uint32_t columns     = 0; // of an eye's table; 0: evenly spaced already
	uint32_t rows        = 0;
};
static_assert(sizeof(Picture) == 104);

// Emulator to app: the emulator's own menu, messages, a title's dialogs and keyboard: a picture with transparency that the
// app hangs in the room in front of the title's. 8 bits each of red, green, blue and alpha, display-encoded, the colour
// already multiplied by alpha. Only what changed is sent; the app keeps the rest. The coded bytes of that part follow
// (overlayCode.h).
struct Overlay {
	uint64_t number      = 0;
	uint32_t width       = 0; // of the whole; 0: nothing to show, take it away
	uint32_t height      = 0;
	uint32_t x           = 0; // what changed; the first one after nothing or after a new size is the whole
	uint32_t y           = 0;
	uint32_t part_width  = 0;
	uint32_t part_height = 0;
	uint32_t wants_input = 0; // 1: a menu or dialog is open that takes the controllers; 0: only a message
	uint32_t reserved    = 0;
};
static_assert(sizeof(Overlay) == 40);

} // namespace Libs::Vr::Link

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_HEADSETLINK_H_
