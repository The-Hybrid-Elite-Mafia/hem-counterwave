#pragma once
// HEM CounterWave Studio - media layer: song import (WAV/MP3/FLAC) and live audio output.
// Uses miniaudio (public domain / MIT-0, see docs/SBOM.md). Everything is local: no network.
//
// Paths are UTF-8 everywhere; on Windows they are converted to UTF-16 before touching the file system,
// so songs in folders with non-English names open correctly.
#include "apps/studio/PlaybackEngine.h"
#include "core/audio/AudioBuffer.h"
#include "core/audio/WavFile.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace cw::studio {

std::filesystem::path pathFromUtf8(const std::string& utf8);
std::string pathToUtf8(const std::filesystem::path& p);

struct DecodedSong {
    AudioBuffer audio;           // double, original channel count and sample rate (no resampling)
    std::string formatLabel;     // e.g. "WAV 24-bit PCM", "MP3", "FLAC"
    bool lossless = true;        // false for MP3 / other lossy sources
    std::uint64_t nonFiniteSamples = 0;
};

// WAV goes through CounterWave's bit-exact reader; MP3 / FLAC through miniaudio's decoders (32-bit float).
std::expected<DecodedSong, std::string> decodeSongFile(const std::string& utf8Path);

// Writes a WAV through CounterWave's encoder, to a UTF-8 path (atomic: temp file + rename).
std::expected<EncodeReport, std::string> writeWavUtf8(const std::string& utf8Path, const AudioBuffer& audio, const EncodeOptions& opt);
std::expected<void, std::string> writeTextUtf8(const std::string& utf8Path, const std::string& text);

// Live output device. Opens the system default output (WASAPI shared on Windows; ALSA/PulseAudio/
// CoreAudio elsewhere) at the song's sample rate and lets the PlaybackEngine fill every buffer.
class AudioOutput {
public:
    enum class Backend { SystemDefault, Null }; // Null = silent software clock (tests, machines without audio)
    AudioOutput();
    ~AudioOutput();
    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    std::expected<void, std::string> open(PlaybackEngine& engine, double sampleRate, Backend backend = Backend::SystemDefault);
    void close();
    bool isOpen() const noexcept;
    std::string deviceName() const;
    std::string backendName() const;
    double sampleRate() const noexcept;
    std::uint32_t periodFrames() const noexcept;
    std::uint64_t callbacks() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cw::studio
