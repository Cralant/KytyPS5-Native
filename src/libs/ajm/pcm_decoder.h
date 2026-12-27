#pragma once

#include "libs/ajm/decoder.h"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

namespace Libs::Audio::Ajm {

// Codec 23: plain PCM, taken for the resampler behind it (resampler.h). Measured in one title, PPSA21480, by Sevthered (AnyPS5 PR 6841): for every block it initializes
// a stereo 16-bit instance with the words 0, 2, 44100, sets the ratio 0.91875 (44100 / 48000) and gives 235 interleaved 16-bit frames for an output of 256. All else
// here is NOT CONFIRMED on a console (G348) and follows Kyty's other codecs: the words' meaning (sample format, channels, rate), the refusals, the result bits, and
// a job without an initialize.
struct AjmDecPcmInitializeParameters {
	uint32_t format; // 0: s16; no other value is known
	uint32_t channel_num;
	uint32_t sample_rate; // reported only: the title sets the resampler's ratio itself
};

static_assert(sizeof(AjmDecPcmInitializeParameters) == 12);

class AjmPcmDecoder final: public AjmDecoder {
public:
	// Frames that a call for a single frame takes at most. Those calls come from the resampler, which keeps what it takes ahead of its output.
	static constexpr size_t BLOCK_FRAMES = 64;

	AjmPcmDecoder(uint32_t max_channels, AjmSampleEncoding encoding)
	    : AjmDecoder(0, 48000, encoding), m_max_channels(max_channels) {}

	AjmDecodeResult Initialize(const void* parameters, size_t parameters_size) override {
		m_total_decoded_samples = 0;
		SetFormat(0, 48000, m_sample_encoding); // (no channels: not initialized)
		auto result = MakeResult();

		AjmDecPcmInitializeParameters params {};
		if (parameters == nullptr || parameters_size < sizeof(params)) {
			result.result = AJM_RESULT_INVALID_PARAMETER | AJM_RESULT_FATAL;
			return result;
		}
		std::memcpy(&params, parameters, sizeof(params));
		if (params.format != 0 || params.channel_num == 0 || params.channel_num > 8 || params.sample_rate == 0) {
			// Not guessed at: samples read in a wrong format are loud noise.
			if (static std::atomic_bool said {false}; !said.exchange(true, std::memory_order_relaxed)) {
				std::printf("AJM: PCM (codec 23) with format %" PRIu32 ", %" PRIu32 " channels, %" PRIu32 " Hz is refused: only format 0 (16 bit) with 1 to 8 channels is known; its voice is silent\n",
				            params.format, params.channel_num, params.sample_rate);
			}
			result.result = AJM_RESULT_INVALID_PARAMETER | AJM_RESULT_FATAL;
			return result;
		}
		if (params.channel_num > m_max_channels) {
			result.result = AJM_RESULT_TOO_MANY_CHANNELS | AJM_RESULT_FATAL;
			return result;
		}
		SetFormat(params.channel_num, params.sample_rate, m_sample_encoding);
		return MakeResult();
	}

	// With `multiple_frames` a whole job: all that there is input and room for. The result says what ran out, as an ATRAC9 job's does, and what follows the last
	// sample of a trimmed stream is taken without giving sound.
	AjmDecodeResult Decode(const void* input, size_t input_size, void* output, size_t output_size, bool multiple_frames,
	                       AjmGaplessState* gapless) override {
		auto result = MakeResult();
		if (m_channels == 0) {
			result.result = AJM_RESULT_NOT_INITIALIZED;
			return result;
		}
		input_size             = input != nullptr ? input_size : 0;
		output_size            = output != nullptr ? output_size : 0;
		const size_t in_bytes  = m_channels * sizeof(int16_t);
		const size_t out_bytes = m_channels * AjmBytesPerSample(m_sample_encoding);
		const size_t given     = input_size / in_bytes;
		const size_t taken     = multiple_frames ? given : std::min(given, BLOCK_FRAMES);
		const size_t skip      = gapless != nullptr ? std::min<size_t>(taken, gapless->current.skip_samples) : 0;
		size_t       write     = std::min(taken - skip, output_size / out_bytes);
		if (gapless != nullptr && gapless->HasSampleLimit()) {
			write = std::min<size_t>(write, gapless->current.total_samples);
		}
		Convert(static_cast<const uint8_t*>(input) + skip * in_bytes, write * m_channels, static_cast<uint8_t*>(output));
		if (gapless != nullptr) {
			gapless->current.skip_samples    = static_cast<uint16_t>(gapless->current.skip_samples - skip);
			gapless->current.skipped_samples = static_cast<uint16_t>(std::min<size_t>(std::numeric_limits<uint16_t>::max(), gapless->current.skipped_samples + skip));
			if (gapless->HasSampleLimit()) {
				gapless->current.total_samples -= static_cast<uint32_t>(write);
			}
		}
		m_total_decoded_samples += write;

		result.input_consumed = (skip + write) * in_bytes;
		result.output_written = write * out_bytes;
		if (multiple_frames) {
			if (gapless != nullptr && gapless->IsEnd()) {
				result.input_consumed = input_size;
			}
			result.result |= input_size - result.input_consumed < in_bytes ? AJM_RESULT_PARTIAL_INPUT : 0;
			result.result |= output_size - result.output_written < out_bytes ? AJM_RESULT_NOT_ENOUGH_ROOM : 0;
		} else if (given == 0) {
			result.result = AJM_RESULT_PARTIAL_INPUT;
		}
		result.frames                = result.input_consumed != 0 ? 1 : 0; // (PCM has no frames to count: a job that took something is one)
		result.total_decoded_samples = m_total_decoded_samples;
		return result;
	}

private:
	// Full scale in every encoding, as Kyty's FFmpeg codecs give it.
	void Convert(const uint8_t* input, size_t samples, uint8_t* output) const {
		if (samples == 0) {
			return;
		}
		const auto each = [&](auto convert) {
			for (size_t i = 0; i < samples; i++) {
				int16_t sample;
				std::memcpy(&sample, input + i * sizeof(sample), sizeof(sample));
				const auto value = convert(sample);
				std::memcpy(output + i * sizeof(value), &value, sizeof(value));
			}
		};
		switch (m_sample_encoding) {
			case AjmSampleEncoding::S16: std::memcpy(output, input, samples * sizeof(int16_t)); break;
			case AjmSampleEncoding::S32: each([](int16_t v) { return int32_t {v} * 65536; }); break;
			case AjmSampleEncoding::Float: each([](int16_t v) { return static_cast<float>(v) / 32768.0f; }); break;
		}
	}

	const uint32_t m_max_channels;
};

} // namespace Libs::Audio::Ajm
