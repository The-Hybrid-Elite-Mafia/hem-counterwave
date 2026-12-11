#pragma once
// WAV (RIFF/WAVE) reader and writer.
//
// Supported sample formats: 16/24/32-bit integer PCM, 32/64-bit IEEE float,
// both as plain WAVE_FORMAT_PCM / WAVE_FORMAT_IEEE_FLOAT and as
// WAVE_FORMAT_EXTENSIBLE with the PCM / IEEE_FLOAT sub-format GUIDs.
//
// Transparency guarantee: decoding a file to double and re-encoding to the same
// sample format reproduces the original sample bytes exactly (verified by tests).
// No resampling, normalisation, bit-depth conversion or dither happens unless the
// caller explicitly asks for a different output format.
#include "core/audio/AudioBuffer.h"

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

namespace cw {

enum class SampleFormat { Pcm16, Pcm24, Pcm32, Float32, Float64 };

const char* toString(SampleFormat f) noexcept;
int bytesPerSample(SampleFormat f) noexcept;
bool isInteger(SampleFormat f) noexcept;
int bitsOf(SampleFormat f) noexcept;

struct WavInfo {
    SampleFormat format = SampleFormat::Pcm16;
    int channels = 0;
    std::uint32_t sampleRate = 0;
    std::uint64_t frames = 0;
    bool extensible = false;
};

struct WavData {
    WavInfo info;
    AudioBuffer audio;
    std::vector<std::uint8_t> rawSampleBytes; // the untouched 'data' chunk payload
    std::uint64_t nonFiniteSamples = 0;       // NaN/Inf found in float sources (kept as-is in rawSampleBytes, zeroed in audio)
};

struct EncodeReport {
    std::uint64_t clippedSamples = 0;   // values outside the integer range that had to be clamped
    std::uint64_t nonFiniteSamples = 0; // NaN/Inf replaced by 0
    bool dithered = false;
};

struct EncodeOptions {
    SampleFormat format = SampleFormat::Pcm16;
    // TPDF dither is applied ONLY if explicitly requested; callers request it only
    // when reducing integer bit depth (see Section 24 of the spec).
    bool tpdfDither = false;
    std::uint64_t ditherSeed = 0x48454D4357ull; // deterministic
};

std::expected<WavData, std::string> parseWav(const std::vector<std::uint8_t>& fileBytes);
std::expected<WavData, std::string> readWav(const std::string& path);

std::vector<std::uint8_t> encodeSamples(const AudioBuffer& audio, const EncodeOptions& opt, EncodeReport& report);
std::vector<std::uint8_t> buildWavFile(const AudioBuffer& audio, const EncodeOptions& opt, EncodeReport& report);
std::expected<EncodeReport, std::string> writeWav(const std::string& path, const AudioBuffer& audio, const EncodeOptions& opt);

std::expected<std::vector<std::uint8_t>, std::string> readFileBytes(const std::string& path);
std::expected<void, std::string> writeFileBytes(const std::string& path, const std::vector<std::uint8_t>& bytes);

} // namespace cw
