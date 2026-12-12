#include "apps/studio/Media.h"

#include "miniaudio.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cw::studio {

std::filesystem::path pathFromUtf8(const std::string& utf8) {
#ifdef _WIN32
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(std::max(n, 0)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), w.data(), n);
    return std::filesystem::path(w);
#else
    return std::filesystem::path(utf8);
#endif
}

std::string pathToUtf8(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

namespace {

std::string lowerExt(const std::string& utf8Path) {
    std::string e = pathToUtf8(pathFromUtf8(utf8Path).extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e;
}

std::expected<std::vector<std::uint8_t>, std::string> readBytes(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::unexpected("cannot open " + pathToUtf8(p));
    in.seekg(0, std::ios::end);
    const auto sz = in.tellg();
    if (sz < 0) return std::unexpected("cannot size " + pathToUtf8(p));
    in.seekg(0);
    std::vector<std::uint8_t> v(static_cast<std::size_t>(sz));
    if (!v.empty()) in.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(v.size()));
    if (!in) return std::unexpected("read error on " + pathToUtf8(p));
    return v;
}

std::expected<void, std::string> writeBytes(const std::filesystem::path& p, const std::vector<std::uint8_t>& bytes) {
    std::filesystem::path tmp = p;
    tmp += ".cwtmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return std::unexpected("cannot create " + pathToUtf8(tmp));
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out) return std::unexpected("write error on " + pathToUtf8(tmp));
    }
    std::error_code ec;
    std::filesystem::rename(tmp, p, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return std::unexpected("cannot move temporary file into place: " + pathToUtf8(p));
    }
    return {};
}

std::expected<DecodedSong, std::string> decodeWithMiniaudio(const std::string& utf8Path, const std::string& label) {
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 0, 0); // native channels and rate
    ma_decoder dec;
#ifdef _WIN32
    const std::wstring w = pathFromUtf8(utf8Path).wstring();
    ma_result r = ma_decoder_init_file_w(w.c_str(), &cfg, &dec);
#else
    ma_result r = ma_decoder_init_file(utf8Path.c_str(), &cfg, &dec);
#endif
    if (r != MA_SUCCESS) return std::unexpected("cannot decode " + utf8Path + " (" + ma_result_description(r) + ")");
    ma_format fmt;
    ma_uint32 ch = 0, rate = 0;
    ma_decoder_get_data_format(&dec, &fmt, &ch, &rate, nullptr, 0);
    if (ch == 0 || rate == 0) { ma_decoder_uninit(&dec); return std::unexpected("decoder reported no channels or sample rate"); }

    std::vector<float> all;
    ma_uint64 expected = 0;
    if (ma_decoder_get_length_in_pcm_frames(&dec, &expected) == MA_SUCCESS && expected > 0)
        all.reserve(static_cast<std::size_t>(expected) * ch);
    std::vector<float> chunk(static_cast<std::size_t>(4096) * ch);
    for (;;) {
        ma_uint64 got = 0;
        r = ma_decoder_read_pcm_frames(&dec, chunk.data(), 4096, &got);
        if (got > 0) all.insert(all.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(got * ch));
        if (r != MA_SUCCESS || got < 4096) break;
    }
    ma_decoder_uninit(&dec);
    const std::size_t frames = all.size() / ch;
    if (frames == 0) return std::unexpected("the file decoded to zero samples: " + utf8Path);

    DecodedSong s;
    s.audio = AudioBuffer(static_cast<int>(ch), frames, static_cast<double>(rate));
    for (std::size_t i = 0; i < frames; ++i)
        for (ma_uint32 c = 0; c < ch; ++c) {
            const float v = all[i * ch + c];
            if (!std::isfinite(v)) { ++s.nonFiniteSamples; continue; }
            s.audio.channel(static_cast<int>(c))[i] = static_cast<double>(v);
        }
    s.formatLabel = label;
    s.lossless = (label == "FLAC");
    return s;
}

} // namespace

std::expected<DecodedSong, std::string> decodeSongFile(const std::string& utf8Path) {
    const std::string ext = lowerExt(utf8Path);
    if (ext == ".wav" || ext == ".wave") {
        auto bytes = readBytes(pathFromUtf8(utf8Path));
        if (!bytes) return std::unexpected(bytes.error());
        auto w = parseWav(*bytes);
        if (!w) return std::unexpected(w.error());
        DecodedSong s;
        s.audio = std::move(w->audio);
        switch (w->info.format) {
        case SampleFormat::Pcm16: s.formatLabel = "WAV 16-bit"; break;
        case SampleFormat::Pcm24: s.formatLabel = "WAV 24-bit"; break;
        case SampleFormat::Pcm32: s.formatLabel = "WAV 32-bit"; break;
        case SampleFormat::Float32: s.formatLabel = "WAV 32-bit float"; break;
        case SampleFormat::Float64: s.formatLabel = "WAV 64-bit float"; break;
        }
        s.lossless = true;
        s.nonFiniteSamples = w->nonFiniteSamples;
        return s;
    }
    if (ext == ".mp3") return decodeWithMiniaudio(utf8Path, "MP3");
    if (ext == ".flac") return decodeWithMiniaudio(utf8Path, "FLAC");
    return std::unexpected("unsupported file type '" + ext + "' (use WAV, FLAC or MP3)");
}

std::expected<EncodeReport, std::string> writeWavUtf8(const std::string& utf8Path, const AudioBuffer& audio, const EncodeOptions& opt) {
    EncodeReport rep;
    auto file = buildWavFile(audio, opt, rep);
    auto ok = writeBytes(pathFromUtf8(utf8Path), file);
    if (!ok) return std::unexpected(ok.error());
    return rep;
}

std::expected<void, std::string> writeTextUtf8(const std::string& utf8Path, const std::string& text) {
    return writeBytes(pathFromUtf8(utf8Path), std::vector<std::uint8_t>(text.begin(), text.end()));
}

// ------------------------------------------------------------------ AudioOutput

struct AudioOutput::Impl {
    ma_context context{};
    ma_device device{};
    bool contextOk = false;
    bool deviceOk = false;
    PlaybackEngine* engine = nullptr;
    std::atomic<std::uint64_t> callbacks{0};
    Backend backend = Backend::SystemDefault;

    static void callback(ma_device* dev, void* out, const void*, ma_uint32 frames) {
        auto* self = static_cast<Impl*>(dev->pUserData);
        self->engine->render(static_cast<float*>(out), frames, static_cast<int>(dev->playback.channels));
        self->callbacks.fetch_add(1, std::memory_order_relaxed);
    }
};

AudioOutput::AudioOutput() : impl_(std::make_unique<Impl>()) {}
AudioOutput::~AudioOutput() { close(); }

std::expected<void, std::string> AudioOutput::open(PlaybackEngine& engine, double sampleRate, Backend backend) {
    close();
    impl_->engine = &engine;
    impl_->backend = backend;
    ma_result r;
    if (backend == Backend::Null) {
        ma_backend b = ma_backend_null;
        r = ma_context_init(&b, 1, nullptr, &impl_->context);
    } else {
        r = ma_context_init(nullptr, 0, nullptr, &impl_->context);
    }
    if (r != MA_SUCCESS) return std::unexpected(std::string("no audio system available (") + ma_result_description(r) + ")");
    impl_->contextOk = true;

    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2;
    cfg.sampleRate = sampleRate > 0 ? static_cast<ma_uint32>(sampleRate + 0.5) : 48000;
    cfg.dataCallback = &Impl::callback;
    cfg.pUserData = impl_.get();
    cfg.noPreSilencedOutputBuffer = MA_TRUE; // render() writes every sample
    cfg.noClip = MA_TRUE;                    // the monitor path is unity gain; never hide overs
    cfg.performanceProfile = ma_performance_profile_low_latency;
    r = ma_device_init(&impl_->context, &cfg, &impl_->device);
    if (r != MA_SUCCESS) { close(); return std::unexpected(std::string("cannot open the audio output (") + ma_result_description(r) + ")"); }
    impl_->deviceOk = true;
    r = ma_device_start(&impl_->device);
    if (r != MA_SUCCESS) { close(); return std::unexpected(std::string("cannot start the audio output (") + ma_result_description(r) + ")"); }
    return {};
}

void AudioOutput::close() {
    if (impl_->deviceOk) { ma_device_uninit(&impl_->device); impl_->deviceOk = false; } // blocks until the callback has returned
    if (impl_->contextOk) { ma_context_uninit(&impl_->context); impl_->contextOk = false; }
}

bool AudioOutput::isOpen() const noexcept { return impl_->deviceOk; }

std::string AudioOutput::deviceName() const {
    if (!impl_->deviceOk) return "none";
    char name[256] = {0};
    size_t len = 0;
    if (ma_device_get_name(&impl_->device, ma_device_type_playback, name, sizeof(name), &len) == MA_SUCCESS && name[0]) return name;
    return "default output";
}

std::string AudioOutput::backendName() const {
    if (!impl_->contextOk) return "none";
    return ma_get_backend_name(impl_->context.backend);
}

double AudioOutput::sampleRate() const noexcept { return impl_->deviceOk ? static_cast<double>(impl_->device.sampleRate) : 0.0; }
std::uint32_t AudioOutput::periodFrames() const noexcept {
    return impl_->deviceOk ? impl_->device.playback.internalPeriodSizeInFrames : 0;
}
std::uint64_t AudioOutput::callbacks() const noexcept { return impl_->callbacks.load(); }

} // namespace cw::studio
