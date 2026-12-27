#include "libs/ajm.cpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <opus.h>
#include <opus_multistream.h>

using namespace Libs::Audio::Ajm;

namespace {

void Check(bool condition, const char* message) {
	if (!condition) {
		std::fprintf(stderr, "AjmResampleTests: %s\n", message);
		std::abort();
	}
}

struct DecodeResult {
	AjmSidebandResult result;
	AjmSidebandStream stream;
	AjmSidebandMFrame frames;
};

struct Fixture {
	uint32_t                  instance = 0;
	uint32_t                  channels;
	uint32_t                  mapping_family = 0;
	uint32_t                  codec          = 24;
	std::array<uint8_t, 4096> batch_data {};
	AjmBatchInfo              batch {};

	explicit Fixture(uint32_t channels = 1, AjmSampleEncoding encoding = AjmSampleEncoding::S16,
	                 uint64_t flags = 0x1000, uint32_t mapping_family = 0, uint32_t codec = 24)
	    : channels(channels), mapping_family(mapping_family), codec(codec) {
		Check(AjmInstanceCreate(1, codec, flags | channels | (uint64_t(encoding) << 7), &instance) ==
		          OK,
		      "create an instance");
		Initialize();
	}
	~Fixture() { AjmInstanceDestroy(1, instance); }

	AjmBatchInfo* Batch() {
		batch = {batch_data.data(), 0, batch_data.size(), nullptr, nullptr};
		return &batch;
	}

	// Jobs run once their batch starts.
	void Run() {
		uint32_t id = 0;
		Check(AjmBatchStart(1, &batch, 60, nullptr, &id) == OK, "start batch");
		Check(AjmBatchWait(1, id, 0xffffffffu, nullptr) == OK, "wait for batch");
	}

	void Initialize(int32_t expected = OK) {
		AjmDecOpusInitializeParameters params {channels, 48000, mapping_family};
		if (codec == 23) params = {0, channels, 44100}; // (three words as well: format, channels, rate)
		AjmSidebandResult              result {};
		AjmBatchJobInitialize(Batch(), instance, &params, sizeof(params), &result);
		Run();
		Check(result.result == expected, "initialize an instance");
	}

	void Parameters(float ratio, uint32_t flags, float change = 0, bool extended = false) {
		AjmSidebandResult result {};
		if (extended) {
			AjmBatchJobSetResampleParametersEx(Batch(), instance, ratio, change, flags, &result);
		} else {
			AjmBatchJobSetResampleParameters(Batch(), instance, ratio, flags, &result);
		}
		Run();
		Check(result.result == OK, "set resampling parameters");
	}

	AjmSidebandResampleInfo Info() {
		struct {
			AjmSidebandResult       result;
			AjmSidebandResampleInfo info;
		} result {};
		AjmBatchJobGetResampleInfo(Batch(), instance, &result);
		Run();
		Check(result.result.result == OK, "get resampling info");
		return result.info;
	}

	void Gapless(uint32_t samples, uint16_t skip) {
		AjmSidebandGaplessDecode params {samples, skip, 0};
		AjmSidebandResult        result {};
		AjmBatchJobSetGaplessDecode(Batch(), instance, &params, 1, &result);
		Run();
		Check(result.result == OK, "set gapless parameters");
	}

	DecodeResult Decode(const void* input, size_t size, void* output, size_t capacity) {
		DecodeResult result {};
		AjmBatchJobDecode(Batch(), instance, input, size, output, capacity, &result);
		Run();
		Check((result.result.result & ~(AJM_RESULT_NOT_ENOUGH_ROOM | AJM_RESULT_PARTIAL_INPUT)) ==
		          0,
		      "decode returned unexpected error");
		return result;
	}
};

std::vector<uint8_t> Encode(uint32_t channels, int packets) {
	int   error   = 0;
	auto* encoder = opus_encoder_create(48000, channels, OPUS_APPLICATION_AUDIO, &error);
	Check(encoder != nullptr && error == OPUS_OK, "create test encoder");
	std::vector<uint8_t>      stream;
	std::vector<int16_t>      pcm(960 * channels);
	std::array<uint8_t, 4096> packet;
	for (int p = 0; p < packets; ++p) {
		for (size_t i = 0; i < pcm.size(); ++i) {
			pcm[i] = static_cast<int16_t>(
			    12000 * std::sin((i / channels + p * 960) * 0.041 + (i % channels)));
		}
		const int size = opus_encode(encoder, pcm.data(), 960, packet.data(), packet.size());
		Check(size > 0, "encode test packet");
		stream.push_back(static_cast<uint8_t>(size));
		stream.push_back(static_cast<uint8_t>(size >> 8));
		stream.insert(stream.end(), packet.begin(), packet.begin() + size);
	}
	opus_encoder_destroy(encoder);
	return stream;
}

void SmallOutputs(const std::vector<uint8_t>& packet, uint16_t skip = 0) {
	Fixture f;
	f.Gapless(960 - skip, skip);
	f.Parameters(1, 3);
	std::array<uint8_t, 1030> output;
	output.fill(0x5a);
	auto first = f.Decode(packet.data(), packet.size(), output.data(), 1024);
	Check(first.stream.size_consumed == static_cast<int>(packet.size()),
	      "small output must consume packet");
	Check(first.stream.size_produced == 1024, "small output must produce 1024 bytes");
	Check(first.frames.num_frames == 1 && first.stream.total_decoded_samples == 960 - skip,
	      "decoded frame counted once before resampling");
	Check(f.Info().num_samples == 448 - skip, "report retained source samples");
	Check(std::all_of(output.begin() + 1024, output.end(), [](auto v) { return v == 0x5a; }),
	      "do not write past output capacity");
	const auto last = f.Decode(nullptr, 0, output.data(), 1024);
	Check(last.result.result == OK && last.stream.size_consumed == 0 &&
	          last.stream.size_produced == 896 - skip * 2 && last.frames.num_frames == 0 &&
	          last.stream.total_decoded_samples == first.stream.total_decoded_samples,
	      "END drains retained PCM without decoding or reporting partial input");
	Check(f.Decode(nullptr, 0, output.data(), 1024).stream.size_produced == 0,
	      "END drains only once");
}

void UnityMatchesWholeDecode(uint32_t channels, AjmSampleEncoding encoding) {
	const auto stream       = Encode(channels, 6);
	const auto sample_bytes = channels * AjmBytesPerSample(encoding);
	Fixture    reference(channels, encoding, 0);
	reference.Gapless(5328, 312);
	std::vector<uint8_t> expected(5760 * sample_bytes);
	const auto           full =
	    reference.Decode(stream.data(), stream.size(), expected.data(), expected.size());
	expected.resize(full.stream.size_produced);
	Check(expected.size() == 5328 * sample_bytes, "reference gapless length");

	Fixture f(channels, encoding);
	f.Gapless(5328, 312);
	f.Parameters(1, 3);
	std::vector<uint8_t>      actual;
	std::array<uint8_t, 1025> output;
	size_t                    offset = 0;
	uint32_t                  frames = 0;
	for (int i = 0; i < 100; ++i) {
		const auto decoded = f.Decode(offset < stream.size() ? stream.data() + offset : nullptr,
		                              stream.size() - offset, output.data(), output.size());
		offset += decoded.stream.size_consumed;
		frames += decoded.frames.num_frames;
		actual.insert(actual.end(), output.begin(), output.begin() + decoded.stream.size_produced);
		if (decoded.stream.size_produced == 0) {
			break;
		}
	}
	Check(actual == expected && frames == 6 && offset == stream.size(),
	      "chunked PCM must exactly match whole decode, without loss or duplication");
}

void ChunkedRates(const std::vector<uint8_t>& stream, uint32_t samples, uint16_t skip) {
	for (float ratio: {0.125f, 0.749153f, 1.334840f}) {
		Fixture reference;
		reference.Gapless(samples, skip);
		reference.Parameters(ratio, 3);
		std::vector<uint8_t> expected(
		    (static_cast<size_t>(std::ceil(samples / double(ratio))) + 1) * 2);
		const auto full =
		    reference.Decode(stream.data(), stream.size(), expected.data(), expected.size());
		expected.resize(full.stream.size_produced);
		Check(expected.size() == static_cast<size_t>(std::ceil(samples / double(ratio))) * 2,
		      "fractional resampling rounds up final output sample count");

		Fixture f;
		f.Gapless(samples, skip);
		f.Parameters(ratio, 1);
		std::vector<uint8_t>      actual;
		std::array<uint8_t, 1024> output;
		size_t                    offset = 0;
		for (int i = 0; i < 1000; ++i) {
			if (offset == stream.size()) {
				// The caller can signal END only after submitting the last packet.
				f.Parameters(0, 2 | 8);
			}
			const auto decoded = f.Decode(offset < stream.size() ? stream.data() + offset : nullptr,
			                              stream.size() - offset, output.data(), output.size());
			offset += decoded.stream.size_consumed;
			actual.insert(actual.end(), output.begin(),
			              output.begin() + decoded.stream.size_produced);
			if (decoded.stream.size_produced == 0) {
				break;
			}
		}
		Check(actual == expected && offset == stream.size(),
		      "non-unity PCM is independent of output chunk boundaries and deferred END");
	}
}

void LoopBoundaries() {
	const auto loop   = Encode(1, 2);
	auto       stream = loop;
	stream.insert(stream.end(), loop.begin(), loop.end());
	for (uint64_t flags: {0x1400u, 0x3400u}) {
		Fixture f(1, AjmSampleEncoding::S16, flags);
		f.Gapless(1500, 100);
		f.Parameters(1, 1);
		std::array<uint8_t, 8192> pcm;
		const auto                first = f.Decode(stream.data(), stream.size(), pcm.data(), 1024);
		Check(first.stream.size_produced == 1024, "loop first partial output");
		const auto second =
		    f.Decode(stream.data() + first.stream.size_consumed,
			         stream.size() - first.stream.size_consumed, pcm.data(), pcm.size());
		const bool seamless = flags == 0x3400;
		Check(second.stream.size_produced == (seamless ? 6000 - 1024 : 3000 - 1024),
		      "non-seamless loop stops job at stream boundary");
		const auto consumed = first.stream.size_consumed + second.stream.size_consumed;
		Check(consumed == static_cast<int>(seamless ? stream.size() : loop.size()),
		      "loop boundary input consumption");
		if (!seamless) {
			Check(
			    f.Decode(stream.data() + consumed, stream.size() - consumed, pcm.data(), pcm.size())
			            .stream.size_produced == 3000,
			    "next job resumes gapless loop");
		}
	}
}

void RatesAndControls(const std::vector<uint8_t>& packet) {
	for (float ratio: {0.125f, 0.5f, 1.0f, 1.25f, 2.0f, 4.0f}) {
		Fixture f;
		f.Parameters(ratio, 3);
		std::vector<int16_t> pcm(8000);
		const auto result = f.Decode(packet.data(), packet.size(), pcm.data(), pcm.size() * 2);
		Check(result.stream.size_produced == static_cast<int>(std::ceil(960.0 / ratio)) * 2,
		      "resampling ratio controls output duration");
		Check(result.stream.total_decoded_samples == 960,
		      "ratio does not change decoded sample count");
	}
	Fixture f;
	f.Parameters(1, 1);
	std::array<int16_t, 512> pcm;
	f.Decode(packet.data(), packet.size(), pcm.data(), sizeof(pcm));
	f.Initialize();
	Check(f.Info().num_samples == 448, "codec initialize must preserve resampler PCM");
	f.Parameters(0, 0);
	const auto frozen = f.Decode(nullptr, 0, pcm.data(), sizeof(pcm));
	Check(
	    frozen.stream.size_produced == sizeof(pcm) && f.Info().num_samples == 448 &&
	        std::all_of(pcm.begin(), pcm.end(), [&](auto sample) { return sample == pcm.front(); }),
	    "zero ratio repeats one sample without advancing input");
	f.Parameters(1, 0, 0.25f, true);
	f.Parameters(std::numeric_limits<float>::quiet_NaN(), 8);
	f.Decode(nullptr, 0, pcm.data(), 4 * sizeof(int16_t));
	Check(f.Info().ratio == 2.0f, "ignore preserves ratio ramp");
	f.Parameters(1, 1);
	Check(f.Info().num_samples == 0, "resample RESET discards retained PCM");
	Check(f.Decode(nullptr, 0, pcm.data(), sizeof(pcm)).stream.size_produced == 0,
	      "RESET leaves no stale audio");
}

void UnbufferedAndSplit(const std::vector<uint8_t>& packet) {
	Fixture                   raw(1, AjmSampleEncoding::S16, 0);
	std::array<uint8_t, 1024> pcm;
	const auto too_small = raw.Decode(packet.data(), packet.size(), pcm.data(), pcm.size());
	Check(too_small.result.result == AJM_RESULT_NOT_ENOUGH_ROOM &&
	          too_small.stream.size_consumed == 0 && too_small.stream.size_produced == 0,
	      "ordinary decoding still requires room for a whole packet");
	Fixture f;
	f.Parameters(1, 3);
	AjmBuffer    input[] {{const_cast<uint8_t*>(packet.data()), 1},
	                      {const_cast<uint8_t*>(packet.data()) + 1, packet.size() - 1}};
	AjmBuffer    output[] {{pcm.data(), 257}, {pcm.data() + 257, 767}};
	DecodeResult result {};
	AjmBatchJobDecodeSplit(f.Batch(), f.instance, input, 2, output, 2, &result);
	f.Run();
	Check(result.stream.size_produced == 1024 &&
	          result.stream.size_consumed == static_cast<int>(packet.size()),
	      "split buffers retain PCM across jobs");
}

void FormatChangeRequiresReset() {
	Fixture f(2);
	f.Parameters(1, 1);
	const auto                stereo = Encode(2, 1);
	std::array<uint8_t, 4096> pcm;
	f.Decode(stereo.data(), stereo.size(), pcm.data(), 1024);
	f.channels = 1;
	f.Initialize();
	DecodeResult result {};
	AjmBatchJobDecode(f.Batch(), f.instance, nullptr, 0, pcm.data(), pcm.size(), &result);
	f.Run();
	Check(result.result.result == AJM_RESULT_INVALID_PARAMETER && result.stream.size_produced == 0,
	      "format change cannot reinterpret retained PCM with a different channel stride");
	f.Parameters(1, 3);
	const auto mono = Encode(1, 1);
	Check(f.Decode(mono.data(), mono.size(), pcm.data(), pcm.size()).stream.size_produced == 1920,
	      "resampler RESET permits a new stream format");
}

void EndPersistsUntilReset(const std::vector<uint8_t>& packet) {
	Fixture f;
	f.Parameters(0.5f, 1);
	std::array<int16_t, 64> pcm;
	auto   decoded  = f.Decode(packet.data(), packet.size(), pcm.data(), sizeof(pcm));
	size_t produced = decoded.stream.size_produced;
	f.Parameters(0.5f, 2);
	for (int i = 0; i < 40; ++i) {
		f.Parameters(0.5f, 0);
		decoded = f.Decode(nullptr, 0, pcm.data(), sizeof(pcm));
		produced += decoded.stream.size_produced;
		Check((decoded.result.result & AJM_RESULT_PARTIAL_INPUT) == 0,
		      "END remains active across subsequent ratio controls");
		if (f.Info().num_samples < 0) {
			break;
		}
	}
	Check(produced == 3840 && f.Info().num_samples < 0,
	      "fully drained END reports a negative retained sample count");
	f.Parameters(1, 1);
	Check(f.Info().num_samples == 0, "RESET clears end-of-stream state");
}

void MappingFamilies() {
	// Family 1 codes stereo as family 0 does.
	const auto           stereo = Encode(2, 1);
	std::vector<uint8_t> expected(3840), actual(3840);
	Fixture              f(2, AjmSampleEncoding::S16, 0);
	f.Decode(stereo.data(), stereo.size(), expected.data(), expected.size());
	f.mapping_family = 1;
	f.Initialize();
	f.Decode(stereo.data(), stereo.size(), actual.data(), actual.size());
	Check(actual == expected, "family 1 decodes stereo as family 0");

	// Family 255: two uncoupled mono streams, a loud tone in the first, a quiet one in the second.
	int                 error = 0;
	const unsigned char mapping[] {0, 1};
	auto* encoder = opus_multistream_encoder_create(48000, 2, 2, 0, mapping, OPUS_APPLICATION_AUDIO,
	                                                &error);
	Check(encoder != nullptr && error == OPUS_OK, "create multistream test encoder");
	std::vector<int16_t> pcm(960 * 2);
	for (size_t i = 0; i < 960; ++i) {
		pcm[i * 2]     = static_cast<int16_t>(12000 * std::sin(i * 0.041));
		pcm[i * 2 + 1] = static_cast<int16_t>(3000 * std::sin(i * 0.11));
	}
	std::vector<uint8_t> packet(4096);
	const int size = opus_multistream_encode(encoder, pcm.data(), 960, packet.data() + 2, 4094);
	opus_multistream_encoder_destroy(encoder);
	Check(size > 0, "encode multistream test packet");
	packet.resize(size + 2);
	packet[0] = static_cast<uint8_t>(size);
	packet[1] = static_cast<uint8_t>(size >> 8);

	f.mapping_family = 255;
	f.Initialize();
	std::vector<int16_t> out(960 * 2);
	const auto decoded = f.Decode(packet.data(), packet.size(), out.data(), out.size() * 2);
	Check(decoded.stream.size_consumed == static_cast<int>(packet.size()) &&
	          decoded.stream.size_produced == 960 * 2 * 2,
	      "family 255 decodes the whole multistream packet");
	double left = 0, right = 0;
	for (size_t i = 0; i < 960; ++i) {
		left += std::abs(out[i * 2]);
		right += std::abs(out[i * 2 + 1]);
	}
	Check(2 * right < left && left < 8 * right, "family 255 keeps each stream in its own channel");

	f.mapping_family = 2;
	f.Initialize(AJM_RESULT_INVALID_PARAMETER | AJM_RESULT_FATAL);
	f.channels       = 3;
	f.mapping_family = 0;
	f.Initialize(AJM_RESULT_INVALID_PARAMETER | AJM_RESULT_FATAL);
	f.channels       = 9;
	f.mapping_family = 1;
	f.Initialize(AJM_RESULT_INVALID_PARAMETER | AJM_RESULT_FATAL);
	f.channels = 6;
	f.Initialize(AJM_RESULT_TOO_MANY_CHANNELS | AJM_RESULT_FATAL);
}

// Family 1 surround streams decode in element order: each output channel matches the reference
// decoder's channel with the same index.
void SurroundFamily(uint32_t channels) {
	int           error = 0, streams = 0, coupled = 0;
	unsigned char mapping[8];
	auto*         encoder =
	    opus_multistream_surround_encoder_create(48000, static_cast<int>(channels), 1, &streams,
		                                         &coupled, mapping, OPUS_APPLICATION_AUDIO, &error);
	Check(encoder != nullptr && error == OPUS_OK, "create surround test encoder");
	auto* reference = opus_multistream_decoder_create(48000, static_cast<int>(channels), streams,
	                                                  coupled, mapping, &error);
	Check(reference != nullptr && error == OPUS_OK, "create surround reference decoder");
	Fixture              f(channels, AjmSampleEncoding::S16, 0, 1);
	std::vector<int16_t> pcm(960 * channels), expected(960 * channels), actual(960 * channels);
	std::vector<double>  distance(channels * channels);
	std::vector<uint8_t> packet(4096);
	for (int p = 0; p < 4; ++p) {
		for (size_t i = 0; i < pcm.size(); ++i) {
			const auto c = i % channels;
			pcm[i] = static_cast<int16_t>((4000 + 1000 * c) *
			                              std::sin((i / channels + p * 960) * (0.03 + 0.017 * c)));
		}
		const int size = opus_multistream_encode(encoder, pcm.data(), 960, packet.data() + 2, 4094);
		Check(size > 0, "encode surround test packet");
		packet[0] = static_cast<uint8_t>(size);
		packet[1] = static_cast<uint8_t>(size >> 8);
		Check(opus_multistream_decode(reference, packet.data() + 2, size, expected.data(), 960,
		                              0) == 960,
		      "reference surround decode");
		const auto decoded = f.Decode(packet.data(), size + 2, actual.data(), actual.size() * 2);
		Check(decoded.stream.size_consumed == size + 2 &&
		          decoded.stream.size_produced == static_cast<int>(actual.size() * 2),
		      "family 1 decodes the whole surround packet");
		for (size_t i = 0; i < actual.size(); ++i) {
			for (uint32_t r = 0; r < channels; ++r) {
				distance[(i % channels) * channels + r] +=
				    std::abs(actual[i] - expected[i - i % channels + r]);
			}
		}
	}
	opus_multistream_encoder_destroy(encoder);
	opus_multistream_decoder_destroy(reference);
	for (uint32_t c = 0; c < channels; ++c) {
		const auto* row = distance.data() + c * channels;
		Check(std::min_element(row, row + channels) - row == c,
		      "family 1 keeps each channel in element order");
	}
}

// Codec 23. A sample of the input, and what the output has to have at frame `at` of it, both in 16-bit units.
int16_t PcmIn(size_t frame, uint32_t channel) {
	return static_cast<int16_t>(9000 * std::sin(static_cast<double>(frame) * 0.031 * (1 + channel * 0.2) + channel));
}

void CheckPcm(const uint8_t* out, size_t frame, uint32_t channels, AjmSampleEncoding encoding, double at, size_t frames) {
	for (uint32_t c = 0; c < channels; ++c) {
		const auto* src = out + (frame * channels + c) * AjmBytesPerSample(encoding);
		double      got = 0;
		if (encoding == AjmSampleEncoding::S16) {
			int16_t v;
			std::memcpy(&v, src, sizeof(v));
			got = v;
		} else if (encoding == AjmSampleEncoding::S32) {
			int32_t v;
			std::memcpy(&v, src, sizeof(v));
			got = v / 65536.0;
		} else {
			float v;
			std::memcpy(&v, src, sizeof(v));
			got = v * 32768.0;
		}
		const auto   first = static_cast<size_t>(at);
		const double a     = PcmIn(first, c), b = PcmIn(std::min(first + 1, frames - 1), c);
		Check(std::abs(got - (a + (b - a) * (at - static_cast<double>(first)))) <= 1.01, "a PCM sample is not where the ratio puts it");
	}
}

// Rates up and down, whole and in pieces that end inside a frame, with an output of less than what they give: the same sound, once. A job gives all that lies
// inside its input, so past the last frame of a piece it repeats that frame.
void PcmRates(uint32_t channels, AjmSampleEncoding encoding) {
	constexpr size_t     frames       = 6500; // (more than the resampler takes of a decoder at once)
	const size_t         sample_bytes = channels * AjmBytesPerSample(encoding);
	std::vector<int16_t> in(frames * channels);
	for (size_t i = 0; i < in.size(); ++i) in[i] = PcmIn(i / channels, static_cast<uint32_t>(i % channels));
	const auto*  bytes = reinterpret_cast<const uint8_t*>(in.data());
	const size_t size  = in.size() * 2;
	for (const float ratio: {0.91875f, 1.0f, 1.0884354f, 0.5f, 2.0f}) {
		const auto           expected = static_cast<size_t>(std::ceil(frames / static_cast<double>(ratio)));
		std::vector<uint8_t> out((expected + 10) * sample_bytes);
		Fixture              whole(channels, encoding, 0x1000, 0, 23);
		whole.Parameters(ratio, 3);
		const auto all = whole.Decode(bytes, size, out.data(), out.size());
		Check(all.result.result == OK && all.stream.size_consumed == static_cast<int>(size) && all.stream.size_produced == static_cast<int>(expected * sample_bytes) &&
		          all.stream.total_decoded_samples == frames && all.frames.num_frames == 1,
		      "a whole PCM stream");
		for (size_t i = 0; i < expected; ++i) CheckPcm(out.data(), i, channels, encoding, static_cast<double>(i) * static_cast<double>(ratio), frames);

		Fixture f(channels, encoding, 0x1000, 0, 23);
		f.Parameters(ratio, 1);
		std::vector<uint8_t> piece(100 * sample_bytes + 1);
		size_t               offset = 0, given = 0;
		for (bool ended = false;;) {
			if (offset == size && !ended) {
				f.Parameters(0, 2 | 8);
				ended = true;
			}
			const auto r = f.Decode(offset < size ? bytes + offset : nullptr, std::min<size_t>(size - offset, 333), piece.data(), piece.size());
			Check(r.stream.size_consumed % static_cast<int>(channels * 2) == 0, "part of a PCM frame was taken");
			Check(f.Info().num_samples <= static_cast<int>(AjmPcmDecoder::BLOCK_FRAMES) + 1, "the resampler holds more than a block");
			offset += static_cast<size_t>(r.stream.size_consumed);
			for (size_t i = 0; i < static_cast<size_t>(r.stream.size_produced) / sample_bytes; ++i, ++given) {
				CheckPcm(piece.data(), i, channels, encoding, static_cast<double>(given) * static_cast<double>(ratio), offset / (channels * 2));
			}
			if (ended && r.stream.size_produced == 0) break;
			Check(r.stream.size_consumed != 0 || r.stream.size_produced != 0, "a PCM job did nothing");
		}
		Check(given == expected && offset == size, "PCM in pieces is as long as whole");
	}
	// The input runs out inside a frame, with room left.
	Fixture              f(channels, encoding, 0x1000, 0, 23);
	std::vector<uint8_t> out(64 * sample_bytes);
	f.Parameters(1, 1);
	const auto r = f.Decode(bytes, 10 * channels * 2 + 1, out.data(), out.size());
	Check(r.result.result == AJM_RESULT_PARTIAL_INPUT && r.stream.size_consumed == static_cast<int>(10 * channels * 2) && r.stream.size_produced == static_cast<int>(10 * sample_bytes),
	      "resampled PCM that ends inside a frame");
}

// As PPSA21480 has its sound resampled: one batch with an initialize, the ratio and 235 frames for `room` frames of output.
constexpr float PCM_BLOCK_RATIO = 0.91875f;

DecodeResult PcmBlock(Fixture& f, const std::array<int16_t, 235 * 2>& in, void* out, size_t room, uint32_t flags) {
	const uint32_t    words[3] {0, 2, 44100};
	AjmSidebandResult started {}, set {};
	DecodeResult      result {};
	auto*             batch = f.Batch();
	AjmBatchJobInitialize(batch, f.instance, words, sizeof(words), &started);
	AjmBatchJobSetResampleParameters(batch, f.instance, PCM_BLOCK_RATIO, flags, &set);
	AjmBatchJobDecode(batch, f.instance, in.data(), sizeof(in), out, room * 4, &result);
	f.Run();
	Check(started.result == OK && set.result == OK, "a block's initialize and ratio");
	return result;
}

std::array<int16_t, 235 * 2> PcmBlockIn(size_t from) {
	std::array<int16_t, 235 * 2> in;
	for (size_t i = 0; i < in.size(); ++i) in[i] = PcmIn(from + i / 2, static_cast<uint32_t>(i % 2));
	return in;
}

void CheckPcmBlock(const std::array<int16_t, 256 * 2>& out, size_t from, size_t count) {
	for (size_t i = 0; i < count; ++i) {
		CheckPcm(reinterpret_cast<const uint8_t*>(out.data()), i, 2, AjmSampleEncoding::S16, static_cast<double>(from) + static_cast<double>(i) * static_cast<double>(PCM_BLOCK_RATIO), from + 235);
	}
}

// Block after block of one sound: each fills its 256 frames, with both values of the flags that the title's code can give.
void PcmBlocks() {
	for (const uint32_t flags: {0u, 2u}) {
		Fixture                      f(2, AjmSampleEncoding::S16, 0x1000, 0, 23);
		std::array<int16_t, 256 * 2> out;
		for (size_t block = 0; block < 200; ++block) {
			const auto r = PcmBlock(f, PcmBlockIn(block * 235), out.data(), 256, flags);
			Check(r.stream.size_produced == 256 * 4, "a block of 235 frames does not fill 256");
			Check(r.result.result == OK && r.stream.size_consumed == 235 * 4 && r.stream.total_decoded_samples == 235, "a block's result");
			CheckPcmBlock(out, block * 235, 256);
		}
		// Another channel count does not read samples held as its own.
		(void)PcmBlock(f, PcmBlockIn(0), out.data(), 100, flags);
		f.channels = 1;
		f.Initialize();
		const std::array<int16_t, 4> mono {5, 6, 7, 8};
		f.Parameters(1, flags);
		Check(f.Decode(mono.data(), sizeof(mono), out.data(), sizeof(out)).stream.size_produced == sizeof(mono) && std::equal(mono.begin(), mono.end(), out.begin()), "PCM with another channel count");
	}
}

// After a block that came short the title asks for the bytes that are missing in a second batch: an initialize again, and the same input (AnyPS5 PR 6841). That is no
// new sound: it begins with the input's first frame, and the block after it is whole.
void PcmRetry() {
	for (const uint32_t flags: {0u, 2u}) {
		Fixture                      f(2, AjmSampleEncoding::S16, 0x1000, 0, 23);
		std::array<int16_t, 256 * 2> out;
		for (size_t block = 0; block < 50; ++block) {
			const auto in = PcmBlockIn(block * 235);
			auto       r  = PcmBlock(f, in, out.data(), 254, flags);
			Check(r.result.result == AJM_RESULT_NOT_ENOUGH_ROOM && r.stream.size_produced == 254 * 4, "a block with room for 254 frames");
			CheckPcmBlock(out, block * 235, 254);
			r = PcmBlock(f, in, out.data(), 2, flags);
			Check(r.stream.size_produced == 2 * 4, "the retry gives what it has room for");
			CheckPcmBlock(out, block * 235, 2);
		}
		const auto r = PcmBlock(f, PcmBlockIn(777), out.data(), 256, flags);
		Check(r.stream.size_consumed == 235 * 4 && r.stream.size_produced == 256 * 4, "the block after a retry is not whole");
		CheckPcmBlock(out, 777, 256);
	}
}

// Behind the last sample of a trimmed stream the input is taken without sound: a title that gives it until none is left comes to an end.
void PcmTrimmed() {
	std::vector<int16_t> in(300 * 2);
	for (size_t i = 0; i < in.size(); ++i) in[i] = PcmIn(i / 2, static_cast<uint32_t>(i % 2));
	const auto*  bytes = reinterpret_cast<const uint8_t*>(in.data());
	const size_t size  = in.size() * 2;
	for (const float ratio: {1.0f, 0.5f, 2.0f}) {
		for (const size_t room: {7u, 1000u}) {
			Fixture f(2, AjmSampleEncoding::S16, 0x1000, 0, 23);
			f.Gapless(100, 10);
			f.Parameters(ratio, 1);
			std::vector<int16_t> out(room * 2);
			size_t               offset = 0, given = 0;
			for (int job = 0; job < 1000 && (offset < size || job < 60); ++job) {
				const auto r = f.Decode(offset < size ? bytes + offset : nullptr, size - offset, out.data(), out.size() * 2);
				for (size_t i = 0; i < static_cast<size_t>(r.stream.size_produced) / 4; ++i, ++given) {
					CheckPcm(reinterpret_cast<const uint8_t*>(out.data()), i, 2, AjmSampleEncoding::S16, 10 + static_cast<double>(given) * static_cast<double>(ratio), 110);
				}
				Check(offset == size || r.stream.size_consumed != 0 || r.stream.size_produced != 0, "a job of a trimmed stream took nothing and gave nothing");
				offset += static_cast<size_t>(r.stream.size_consumed);
			}
			Check(offset == size && given == static_cast<size_t>(100 / ratio), "a trimmed stream is not taken whole or has another length");
			const auto after = f.Decode(bytes, size, out.data(), out.size() * 2);
			Check(after.stream.size_consumed == static_cast<int>(size) && after.stream.size_produced == 0, "input behind the end of a trimmed stream is not taken");
		}
	}
}

// A reset job forgets what the resampler held and that the end was said.
void PcmReset() {
	Fixture                      f(2, AjmSampleEncoding::S16, 0x1000, 0, 23);
	std::array<int16_t, 256 * 2> out;
	f.Parameters(1, 2);
	(void)f.Decode(PcmBlockIn(0).data(), 235 * 4, out.data(), 10 * 4);
	Check(f.Info().num_samples > 0, "nothing is held");
	AjmSidebandResult result {};
	AjmBatchJobClearContext(f.Batch(), f.instance, &result);
	f.Run();
	Check(result.result == OK && f.Info().num_samples == 0, "a reset leaves samples or the end");
	const auto r = f.Decode(PcmBlockIn(1000).data(), 235 * 4, out.data(), sizeof(out));
	Check(r.result.result == AJM_RESULT_PARTIAL_INPUT && r.stream.size_consumed == 235 * 4 && r.stream.size_produced == 235 * 4 && r.stream.total_decoded_samples == 235, "PCM after a reset");
	for (size_t i = 0; i < 235; ++i) CheckPcm(reinterpret_cast<const uint8_t*>(out.data()), i, 2, AjmSampleEncoding::S16, static_cast<double>(1000 + i), 1235);
}

// A frame that lies in two input buffers, with the resampler and without.
void PcmSplit() {
	for (const uint64_t flags: {0x1000u, 0u}) {
		Fixture                      f(2, AjmSampleEncoding::S16, flags, 0, 23);
		auto                         in = PcmBlockIn(0);
		std::array<int16_t, 256 * 2> out;
		auto*                        bytes = reinterpret_cast<uint8_t*>(in.data());
		AjmBuffer                    input[] {{bytes, 10}, {bytes + 10, sizeof(in) - 10}};
		AjmBuffer                    output[] {{out.data(), sizeof(out)}};
		DecodeResult                 result {};
		AjmBatchJobDecodeSplit(f.Batch(), f.instance, input, 2, output, 1, &result);
		f.Run();
		Check(result.stream.size_consumed == sizeof(in) && result.stream.size_produced == sizeof(in) && std::equal(in.begin(), in.end(), out.begin()), "a PCM frame in two buffers");
	}
}

void Mp3ParseFrame() {
	// MPEG-1 Layer III, 128 kbps, 44.1 kHz, joint stereo, no CRC.
	std::array<uint8_t, 4>  frame = {0xff, 0xfb, 0x90, 0x64};
	AjmDecMp3ParseFrameInfo info;
	std::memset(&info, 0xff, sizeof(info));
	Check(AjmDecMp3ParseFrame(frame.data(), frame.size(), 1, &info) == OK, "parse MP3 frame");
	Check(info.frame_size == 417 && info.num_channels == 2 && info.samples_per_channel == 1152 &&
	          info.bitrate == 128000 && info.sample_rate == 44100 && info.encoder_delay == 0 &&
	          info.num_frames == 0 && info.total_samples == 0 && info.ofl_type == 0,
	      "MP3 frame info");
	Check(AjmDecMp3ParseFrame(frame.data(), frame.size(), 0, nullptr) ==
	          AJM_ERROR_INVALID_PARAMETER,
	      "MP3 parse without output");
	frame[1] = 0xfd;
	Check(AjmDecMp3ParseFrame(frame.data(), frame.size(), 0, &info) == AJM_ERROR_INVALID_PARAMETER,
	      "MP3 parse of a Layer II frame");
}

} // namespace

int main(int argc, char** argv) {
	uint32_t context = 0;
	Check(AjmInitialize(0, &context) == OK && context == 1 && AjmModuleRegister(context, 24, 0) == OK && AjmModuleRegister(context, 23, 0) == OK, "register the codecs");
	Mp3ParseFrame();
	const auto packet = Encode(1, 1);
	SmallOutputs(packet);
	SmallOutputs(packet, 312);
	for (uint32_t channels: {1u, 2u}) {
		for (auto encoding:
		     {AjmSampleEncoding::S16, AjmSampleEncoding::S32, AjmSampleEncoding::Float}) {
			UnityMatchesWholeDecode(channels, encoding);
		}
	}
	for (uint32_t channels: {1u, 2u, 8u}) {
		for (auto encoding:
		     {AjmSampleEncoding::S16, AjmSampleEncoding::S32, AjmSampleEncoding::Float}) {
			PcmRates(channels, encoding);
		}
	}
	PcmBlocks();
	PcmRetry();
	PcmTrimmed();
	PcmReset();
	PcmSplit();
	RatesAndControls(packet);
	UnbufferedAndSplit(packet);
	ChunkedRates(Encode(1, 6), 5328, 312);
	LoopBoundaries();
	FormatChangeRequiresReset();
	EndPersistsUntilReset(packet);
	MappingFamilies();
	for (uint32_t channels = 3; channels <= 8; ++channels) {
		SurroundFamily(channels);
	}
	if (argc >= 2) {
		std::ifstream        file(argv[1], std::ios::binary);
		std::vector<uint8_t> real_packet((std::istreambuf_iterator<char>(file)), {});
		Check(real_packet.size() == 209, "expected real 209-byte packet fixture");
		SmallOutputs(real_packet, 312);
	}
	if (argc >= 3) {
		std::ifstream        file(argv[2], std::ios::binary);
		std::vector<uint8_t> real_stream((std::istreambuf_iterator<char>(file)), {});
		Check(real_stream.size() == 4048, "expected complete real stream fixture");
		ChunkedRates(real_stream, 25920, 312);
	}
	std::puts("AjmResampleTests: passed");
}
