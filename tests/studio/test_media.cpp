// Phase F: song import (WAV / FLAC / MP3), UTF-8 paths and the live output device (null backend in CI).
#include "apps/studio/Media.h"
#include "apps/studio/PlaybackEngine.h"
#include "apps/studio/StudioSession.h"
#include "tests/TestHarness.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>

using namespace cw;
using namespace cw::studio;

namespace {
std::string dataFile(const char* name) { return std::string(CW_TEST_DATA_DIR) + "/studio/" + name; }
double rms(const AudioBuffer& b, int c) {
    double s = 0.0;
    for (double v : b.channel(c)) s += v * v;
    return std::sqrt(s / static_cast<double>(std::max<std::size_t>(1, b.frames())));
}
} // namespace

TEST(media_wav_import_is_bit_exact) {
    auto direct = readWav(dataFile("tone_440_660.wav"));
    auto viaStudio = decodeSongFile(dataFile("tone_440_660.wav"));
    CHECK(direct.has_value() && viaStudio.has_value());
    if (!direct || !viaStudio) return;
    CHECK(viaStudio->lossless);
    CHECK(viaStudio->formatLabel == "WAV 16-bit");
    CHECK(viaStudio->audio.sameShape(direct->audio));
    std::size_t diff = 0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < direct->audio.frames(); ++i) diff += viaStudio->audio.channel(c)[i] != direct->audio.channel(c)[i];
    CHECK(diff == 0);
}

TEST(media_flac_import_matches_wav_bit_exact) {
    auto wav = decodeSongFile(dataFile("tone_440_660.wav"));
    auto flac = decodeSongFile(dataFile("tone_440_660.flac"));
    CHECK(wav.has_value() && flac.has_value());
    if (!wav || !flac) { if (!flac) INFO("%s", flac.error().c_str()); return; }
    CHECK(flac->formatLabel == "FLAC" && flac->lossless);
    CHECK(flac->audio.sameShape(wav->audio));
    CHECK(flac->audio.sampleRate() == 48000.0);
    std::size_t diff = 0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < wav->audio.frames(); ++i) diff += flac->audio.channel(c)[i] != wav->audio.channel(c)[i];
    INFO("FLAC vs WAV differing samples: %zu of %zu", diff, 2 * wav->audio.frames());
    CHECK(diff == 0);
}

TEST(media_mp3_import_decodes_level_and_length) {
    auto wav = decodeSongFile(dataFile("tone_440_660.wav"));
    auto mp3 = decodeSongFile(dataFile("tone_440_660.mp3"));
    CHECK(wav.has_value() && mp3.has_value());
    if (!wav || !mp3) { if (!mp3) INFO("%s", mp3.error().c_str()); return; }
    CHECK(mp3->formatLabel == "MP3" && !mp3->lossless);
    CHECK(mp3->audio.channels() == 2 && mp3->audio.sampleRate() == 48000.0);
    const double lenErr = std::fabs(mp3->audio.durationSeconds() - wav->audio.durationSeconds());
    const double lvlErr = 20.0 * std::log10(rms(mp3->audio, 0) / rms(wav->audio, 0));
    INFO("MP3 length error %.4f s, level error %.3f dB", lenErr, lvlErr);
    CHECK(lenErr < 0.06);
    CHECK(std::fabs(lvlErr) < 0.5);
}

TEST(media_rejects_unknown_types_and_missing_files) {
    CHECK(!decodeSongFile("song.ogg").has_value());
    CHECK(!decodeSongFile(dataFile("does_not_exist.wav")).has_value());
    CHECK(!decodeSongFile(dataFile("does_not_exist.mp3")).has_value());
}

TEST(media_utf8_paths_round_trip) {
    const auto dir = std::filesystem::temp_directory_path() / "cw_studio_utf8";
    std::filesystem::create_directories(dir);
    const std::string path = pathToUtf8(dir) + "/Se\xC3\xB1or \xE8\xA9\xA6\xE9\xA8\x93 song.wav"; // "Señor 試験 song.wav"
    AudioBuffer b(2, 4800, 44100.0);
    for (std::size_t i = 0; i < 4800; ++i) { b.channel(0)[i] = 0.25 * std::sin(0.01 * double(i)); b.channel(1)[i] = -b.channel(0)[i]; }
    EncodeOptions eo;
    eo.format = SampleFormat::Float32;
    auto w = writeWavUtf8(path, b, eo);
    CHECK(w.has_value());
    auto r = decodeSongFile(path);
    CHECK(r.has_value());
    if (r) {
        CHECK(r->audio.sameShape(b) && r->audio.sampleRate() == 44100.0);
        double err = 0.0;
        for (std::size_t i = 0; i < 4800; ++i) err = std::max(err, std::fabs(r->audio.channel(0)[i] - double(float(b.channel(0)[i]))));
        CHECK(err == 0.0);
    }
    std::filesystem::remove_all(dir);
}

TEST(media_null_output_device_drives_engine) {
    PlaybackEngine e;
    StudioSession s(e);
    auto ok = s.openFile(dataFile("tone_440_660.wav"));
    CHECK(ok.has_value());
    AudioOutput out;
    auto opened = out.open(e, s.song().sampleRate, AudioOutput::Backend::Null);
    if (!opened) INFO("%s", opened.error().c_str());
    CHECK(opened.has_value());
    CHECK(out.isOpen());
    INFO("backend '%s', device '%s', %.0f Hz, period %u frames", out.backendName().c_str(), out.deviceName().c_str(),
         out.sampleRate(), out.periodFrames());
    e.play();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK(out.callbacks() > 0);
    CHECK(e.positionSeconds() > 0.0);
    out.close();
    CHECK(!out.isOpen());
}
