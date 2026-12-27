#ifndef LIBS_AUDIOHEIGHTS_H_
#define LIBS_AUDIOHEIGHTS_H_

#include <cstdint>
#include <memory>

// A 12-channel (7.1.4) playback stream. SDL takes 8 channels at most, so a port with ceiling channels
// goes to the sound server (PipeWire or PulseAudio, through libpulse, loaded when needed) itself.
// Works like an SDL audio stream: what is put is queued, the device takes it as it plays, and an
// empty queue is silence.
namespace Libs::Audio {

class HeightsStream {
public:
	static constexpr uint32_t CHANNELS = 12; // FL FR C LFE BL BR SL SR TFL TFR TBL TBR, float

	virtual ~HeightsStream() = default;

	virtual bool                 Put(const void* data, uint32_t bytes) = 0;
	[[nodiscard]] virtual int    Queued()                              = 0; // bytes
	virtual void                 Clear()                               = 0;
	[[nodiscard]] virtual double PeriodSeconds() const                 = 0; // what the device takes at once
};

// True if the default output has four ceiling channels. Asked once, until refresh.
// KYTY_AUDIO_HEIGHTS=0: always false.
bool HeightsHost(bool refresh = false);

// nullptr if the default output has no ceiling channels or does not open.
std::unique_ptr<HeightsStream> OpenHeightsStream(uint32_t freq);

} // namespace Libs::Audio

#endif
