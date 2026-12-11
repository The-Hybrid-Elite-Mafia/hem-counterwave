#include "core/audio/WavFile.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

namespace cw {

namespace {

constexpr std::uint16_t kTagPcm = 0x0001;
constexpr std::uint16_t kTagFloat = 0x0003;
constexpr std::uint16_t kTagExtensible = 0xFFFE;

// KSDATAFORMAT_SUBTYPE_* GUID tail shared by PCM and IEEE_FLOAT: xxxxxxxx-0000-0010-8000-00aa00389b71
constexpr std::uint8_t kGuidTail[14] = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80,
                                        0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

std::uint16_t rd16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
std::uint32_t rd32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}
void wr16(std::vector<std::uint8_t>& v, std::uint16_t x) {
    v.push_back(static_cast<std::uint8_t>(x & 0xFF));
    v.push_back(static_cast<std::uint8_t>(x >> 8));
}
void wr32(std::vector<std::uint8_t>& v, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<std::uint8_t>((x >> (8 * i)) & 0xFF));
}
void wrTag(std::vector<std::uint8_t>& v, const char* t) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<std::uint8_t>(t[i]));
}
bool tagIs(const std::uint8_t* p, const char* t) { return std::memcmp(p, t, 4) == 0; }

double fullScale(SampleFormat f) {
    switch (f) {
    case SampleFormat::Pcm16: return 32768.0;
    case SampleFormat::Pcm24: return 8388608.0;
    case SampleFormat::Pcm32: return 2147483648.0;
    default: return 1.0;
    }
}

// splitmix64 — deterministic PRNG for TPDF dither.
struct SplitMix64 {
    std::uint64_t s;
    std::uint64_t next() {
        std::uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    double uniform() { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); }
};

} // namespace

const char* toString(SampleFormat f) noexcept {
    switch (f) {
    case SampleFormat::Pcm16: return "pcm16";
    case SampleFormat::Pcm24: return "pcm24";
    case SampleFormat::Pcm32: return "pcm32";
    case SampleFormat::Float32: return "float32";
    case SampleFormat::Float64: return "float64";
    }
    return "unknown";
}

int bytesPerSample(SampleFormat f) noexcept {
    switch (f) {
    case SampleFormat::Pcm16: return 2;
    case SampleFormat::Pcm24: return 3;
    case SampleFormat::Pcm32: return 4;
    case SampleFormat::Float32: return 4;
    case SampleFormat::Float64: return 8;
    }
    return 0;
}

bool isInteger(SampleFormat f) noexcept {
    return f == SampleFormat::Pcm16 || f == SampleFormat::Pcm24 || f == SampleFormat::Pcm32;
}

int bitsOf(SampleFormat f) noexcept { return bytesPerSample(f) * 8; }

std::expected<WavData, std::string> parseWav(const std::vector<std::uint8_t>& b) {
    if (b.size() < 12) return std::unexpected("file too small to be a WAV file");
    if (!tagIs(b.data(), "RIFF") || !tagIs(b.data() + 8, "WAVE"))
        return std::unexpected("not a RIFF/WAVE file");

    bool haveFmt = false, haveData = false;
    std::uint16_t tag = 0, channels = 0, bits = 0, blockAlign = 0;
    std::uint32_t rate = 0;
    bool extensible = false;
    std::size_t dataOff = 0, dataLen = 0;

    std::size_t pos = 12;
    while (pos + 8 <= b.size()) {
        const std::uint8_t* ck = b.data() + pos;
        const std::uint32_t len = rd32(ck + 4);
        const std::size_t body = pos + 8;
        const std::size_t avail = b.size() - body;
        if (tagIs(ck, "fmt ")) {
            if (len < 16 || len > avail) return std::unexpected("malformed fmt chunk");
            tag = rd16(b.data() + body);
            channels = rd16(b.data() + body + 2);
            rate = rd32(b.data() + body + 4);
            blockAlign = rd16(b.data() + body + 12);
            bits = rd16(b.data() + body + 14);
            if (tag == kTagExtensible) {
                if (len < 40) return std::unexpected("malformed WAVE_FORMAT_EXTENSIBLE fmt chunk");
                const std::uint8_t* guid = b.data() + body + 24;
                if (std::memcmp(guid + 2, kGuidTail, 14) != 0)
                    return std::unexpected("unsupported WAVE_FORMAT_EXTENSIBLE sub-format");
                tag = rd16(guid);
                extensible = true;
            }
            haveFmt = true;
        } else if (tagIs(ck, "data")) {
            // Some writers leave len = 0 or 0xFFFFFFFF for streamed files: clamp to what exists.
            dataOff = body;
            dataLen = (len == 0 || len > avail) ? avail : len;
            haveData = true;
            if (len == 0 || len > avail) break;
        }
        const std::size_t step = 8ull + len + (len & 1u);
        if (step > b.size() - pos) break;
        pos += step;
    }
    if (!haveFmt) return std::unexpected("missing fmt chunk");
    if (!haveData) return std::unexpected("missing data chunk");
    if (channels == 0 || channels > 64) return std::unexpected("unsupported channel count");
    if (rate < 1000 || rate > 768000) return std::unexpected("unsupported sample rate");

    SampleFormat fmt;
    if (tag == kTagPcm && bits == 16) fmt = SampleFormat::Pcm16;
    else if (tag == kTagPcm && bits == 24) fmt = SampleFormat::Pcm24;
    else if (tag == kTagPcm && bits == 32) fmt = SampleFormat::Pcm32;
    else if (tag == kTagFloat && bits == 32) fmt = SampleFormat::Float32;
    else if (tag == kTagFloat && bits == 64) fmt = SampleFormat::Float64;
    else return std::unexpected("unsupported sample format (tag " + std::to_string(tag) + ", " + std::to_string(bits) + " bits)");

    const int bps = bytesPerSample(fmt);
    if (blockAlign != bps * channels) return std::unexpected("block align does not match format");

    const std::size_t frames = dataLen / blockAlign;
    WavData out;
    out.info = WavInfo{fmt, channels, rate, frames, extensible};
    out.rawSampleBytes.assign(b.begin() + static_cast<std::ptrdiff_t>(dataOff),
                              b.begin() + static_cast<std::ptrdiff_t>(dataOff + frames * blockAlign));
    out.audio = AudioBuffer(channels, frames, static_cast<double>(rate));

    const std::uint8_t* p = out.rawSampleBytes.data();
    const double scale = 1.0 / fullScale(fmt);
    for (std::size_t n = 0; n < frames; ++n) {
        for (int c = 0; c < channels; ++c, p += bps) {
            double v = 0.0;
            switch (fmt) {
            case SampleFormat::Pcm16: v = static_cast<std::int16_t>(rd16(p)) * scale; break;
            case SampleFormat::Pcm24: {
                std::int32_t s = static_cast<std::int32_t>(p[0] | (p[1] << 8) | (p[2] << 16));
                if (s & 0x800000) s -= 0x1000000;
                v = s * scale;
                break;
            }
            case SampleFormat::Pcm32: v = static_cast<std::int32_t>(rd32(p)) * scale; break;
            case SampleFormat::Float32: v = static_cast<double>(std::bit_cast<float>(rd32(p))); break;
            case SampleFormat::Float64: {
                std::uint64_t u = static_cast<std::uint64_t>(rd32(p)) | (static_cast<std::uint64_t>(rd32(p + 4)) << 32);
                v = std::bit_cast<double>(u);
                break;
            }
            }
            if (!std::isfinite(v)) { ++out.nonFiniteSamples; v = 0.0; }
            out.audio.channel(c)[n] = v;
        }
    }
    return out;
}

std::vector<std::uint8_t> encodeSamples(const AudioBuffer& audio, const EncodeOptions& opt, EncodeReport& rep) {
    const SampleFormat fmt = opt.format;
    const int bps = bytesPerSample(fmt);
    const int ch = audio.channels();
    std::vector<std::uint8_t> out;
    out.reserve(audio.frames() * static_cast<std::size_t>(ch * bps));
    const double fs = fullScale(fmt);
    const double lo = -fs, hi = fs - 1.0;
    SplitMix64 rng{opt.ditherSeed};
    const bool dither = opt.tpdfDither && isInteger(fmt);
    rep.dithered = dither;

    for (std::size_t n = 0; n < audio.frames(); ++n) {
        for (int c = 0; c < ch; ++c) {
            double v = audio.channel(c)[n];
            if (!std::isfinite(v)) { ++rep.nonFiniteSamples; v = 0.0; }
            if (isInteger(fmt)) {
                double s = v * fs;
                if (dither) s += rng.uniform() - rng.uniform(); // TPDF, +-1 LSB
                s = std::nearbyint(s);
                if (s < lo) { s = lo; ++rep.clippedSamples; }
                if (s > hi) { s = hi; ++rep.clippedSamples; }
                const std::int64_t iv = static_cast<std::int64_t>(s);
                const std::uint32_t u = static_cast<std::uint32_t>(iv);
                for (int k = 0; k < bps; ++k) out.push_back(static_cast<std::uint8_t>((u >> (8 * k)) & 0xFF));
            } else if (fmt == SampleFormat::Float32) {
                const std::uint32_t u = std::bit_cast<std::uint32_t>(static_cast<float>(v));
                for (int k = 0; k < 4; ++k) out.push_back(static_cast<std::uint8_t>((u >> (8 * k)) & 0xFF));
            } else {
                const std::uint64_t u = std::bit_cast<std::uint64_t>(v);
                for (int k = 0; k < 8; ++k) out.push_back(static_cast<std::uint8_t>((u >> (8 * k)) & 0xFF));
            }
        }
    }
    return out;
}

std::vector<std::uint8_t> buildWavFile(const AudioBuffer& audio, const EncodeOptions& opt, EncodeReport& rep) {
    std::vector<std::uint8_t> samples = encodeSamples(audio, opt, rep);
    const bool isFloat = !isInteger(opt.format);
    const std::uint16_t ch = static_cast<std::uint16_t>(audio.channels());
    const std::uint16_t bps = static_cast<std::uint16_t>(bytesPerSample(opt.format));
    const std::uint32_t rate = static_cast<std::uint32_t>(std::lround(audio.sampleRate()));

    std::vector<std::uint8_t> f;
    f.reserve(samples.size() + 64);
    wrTag(f, "RIFF");
    wr32(f, 0); // patched below
    wrTag(f, "WAVE");
    wrTag(f, "fmt ");
    wr32(f, 16);
    wr16(f, isFloat ? kTagFloat : kTagPcm);
    wr16(f, ch);
    wr32(f, rate);
    wr32(f, rate * ch * bps);
    wr16(f, static_cast<std::uint16_t>(ch * bps));
    wr16(f, static_cast<std::uint16_t>(bps * 8));
    if (isFloat) {
        wrTag(f, "fact");
        wr32(f, 4);
        wr32(f, static_cast<std::uint32_t>(audio.frames()));
    }
    wrTag(f, "data");
    wr32(f, static_cast<std::uint32_t>(samples.size()));
    f.insert(f.end(), samples.begin(), samples.end());
    if (samples.size() & 1u) f.push_back(0);
    const std::uint32_t riffLen = static_cast<std::uint32_t>(f.size() - 8);
    for (int k = 0; k < 4; ++k) f[4 + k] = static_cast<std::uint8_t>((riffLen >> (8 * k)) & 0xFF);
    return f;
}

std::expected<std::vector<std::uint8_t>, std::string> readFileBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::unexpected("cannot open " + path);
    in.seekg(0, std::ios::end);
    const auto sz = in.tellg();
    if (sz < 0) return std::unexpected("cannot size " + path);
    in.seekg(0);
    std::vector<std::uint8_t> v(static_cast<std::size_t>(sz));
    if (!v.empty()) in.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(v.size()));
    if (!in) return std::unexpected("read error on " + path);
    return v;
}

std::expected<void, std::string> writeFileBytes(const std::string& path, const std::vector<std::uint8_t>& bytes) {
    // Crash-safe: write a temporary file, then rename over the destination.
    const std::string tmp = path + ".cwtmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return std::unexpected("cannot create " + tmp);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out) return std::unexpected("write error on " + tmp);
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return std::unexpected("cannot move temporary file into place: " + path);
    }
    return {};
}

std::expected<WavData, std::string> readWav(const std::string& path) {
    auto bytes = readFileBytes(path);
    if (!bytes) return std::unexpected(bytes.error());
    return parseWav(*bytes);
}

std::expected<EncodeReport, std::string> writeWav(const std::string& path, const AudioBuffer& audio, const EncodeOptions& opt) {
    EncodeReport rep;
    auto file = buildWavFile(audio, opt, rep);
    auto ok = writeFileBytes(path, file);
    if (!ok) return std::unexpected(ok.error());
    return rep;
}

} // namespace cw
