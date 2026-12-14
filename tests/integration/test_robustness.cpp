// Phase X: robustness. Malformed WAV files must be rejected with a message (never a crash or an out-of-bounds read),
// and every processing path must survive edge-case audio (empty, one sample, very short, mono, silence, DC,
// full-scale square, 8 channels) with finite output of the right shape or a clean error.
// Run under AddressSanitizer + UndefinedBehaviorSanitizer in CI.
#include "core/analysis/SongAnalyzer.h"
#include "core/audio/WavFile.h"
#include "core/continuum/Continuum.h"
#include "core/lab/DegradationLab.h"
#include "engines/clean/AutoChain.h"
#include "tests/TestHarness.h"

#include <cmath>
#include <cstring>
#include <random>

using namespace cw;

namespace {
std::vector<std::uint8_t> validWav(SampleFormat f, int channels, std::size_t frames) {
    AudioBuffer a(channels, frames, 48000.0);
    for (int c = 0; c < channels; ++c)
        for (std::size_t n = 0; n < frames; ++n) a.channel(c)[n] = 0.5 * std::sin(0.01 * static_cast<double>(n) * (c + 1));
    EncodeOptions o;
    o.format = f;
    EncodeReport r;
    return buildWavFile(a, o, r);
}

void put32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    if (at + 4 > b.size()) return;
    for (int i = 0; i < 4; ++i) b[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
}

bool allFinite(const AudioBuffer& a) {
    for (int c = 0; c < a.channels(); ++c)
        for (double v : a.channel(c))
            if (!std::isfinite(v)) return false;
    return true;
}

// a parse that succeeds must describe exactly the bytes it found
bool consistent(const WavData& w, std::size_t fileSize) {
    const std::size_t blockAlign = static_cast<std::size_t>(bytesPerSample(w.info.format) * w.info.channels);
    return w.audio.channels() == w.info.channels && w.audio.frames() == w.info.frames &&
           w.rawSampleBytes.size() == w.info.frames * blockAlign && w.rawSampleBytes.size() <= fileSize && allFinite(w.audio);
}
} // namespace

TEST(robustness_malformed_wav_headers_are_rejected) {
    const auto good = validWav(SampleFormat::Pcm16, 2, 64);
    CHECK(parseWav(good).has_value());
    // every truncation of a valid file: rejected or parsed consistently, never past the end
    int truncOk = 0;
    for (std::size_t len = 0; len < good.size(); ++len) {
        std::vector<std::uint8_t> t(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(len));
        auto w = parseWav(t);
        if (w) { CHECK(consistent(*w, t.size())); ++truncOk; }
    }
    CHECK(truncOk > 0); // a file cut inside the data chunk still opens (streamed / interrupted recordings)
    // hostile chunk lengths
    for (std::uint32_t len : {0u, 1u, 15u, 16u, 17u, 0x7FFFFFFFu, 0xFFFFFFF0u, 0xFFFFFFFFu}) {
        auto b = good;
        put32(b, 16, len); // fmt chunk length
        auto w = parseWav(b);
        if (w) CHECK(consistent(*w, b.size()));
        b = good;
        put32(b, 40, len); // data chunk length
        w = parseWav(b);
        if (w) CHECK(consistent(*w, b.size()));
        b = good;
        put32(b, 4, len); // RIFF length (ignored)
        CHECK(parseWav(b).has_value());
    }
    // hostile format fields
    auto bad = good;
    bad[22] = 0; bad[23] = 0; // channels 0
    CHECK(!parseWav(bad).has_value());
    bad = good;
    put32(bad, 24, 0); // sample rate 0
    CHECK(!parseWav(bad).has_value());
    bad = good;
    bad[32] = 0; bad[33] = 0; // block align 0 (would divide by zero)
    CHECK(!parseWav(bad).has_value());
    bad = good;
    bad[34] = 12; // 12-bit
    CHECK(!parseWav(bad).has_value());
    bad = good;
    std::memcpy(bad.data() + 36, "junk", 4); // no data chunk
    CHECK(!parseWav(bad).has_value());
    CHECK(!parseWav({}).has_value());
    CHECK(!parseWav(std::vector<std::uint8_t>(12, 0)).has_value());
}

TEST(robustness_random_wav_mutations_never_crash) {
    std::mt19937_64 rng(0x5EC0'2026);
    const std::vector<std::vector<std::uint8_t>> seeds = {validWav(SampleFormat::Pcm16, 2, 40), validWav(SampleFormat::Pcm24, 1, 33),
                                                          validWav(SampleFormat::Float32, 2, 21), validWav(SampleFormat::Float64, 3, 9),
                                                          validWav(SampleFormat::Pcm32, 2, 17)};
    int parsed = 0, rejected = 0, inconsistent = 0;
    for (int it = 0; it < 30000; ++it) {
        auto b = seeds[static_cast<std::size_t>(it) % seeds.size()];
        const int kind = static_cast<int>(rng() % 4);
        const int edits = 1 + static_cast<int>(rng() % 6);
        for (int e = 0; e < edits && !b.empty(); ++e) {
            const std::size_t at = rng() % b.size();
            if (kind == 0) b[at] ^= static_cast<std::uint8_t>(1u << (rng() % 8));               // bit flip
            else if (kind == 1) b[at] = static_cast<std::uint8_t>(rng());                        // random byte
            else if (kind == 2) put32(b, at & ~std::size_t{3}, static_cast<std::uint32_t>(rng())); // random 32-bit field
            else b.resize(at);                                                                    // truncate
        }
        if (rng() % 8 == 0) { // append a junk chunk with a random length
            const std::uint8_t junk[8] = {'L', 'I', 'S', 'T', static_cast<std::uint8_t>(rng()), static_cast<std::uint8_t>(rng()), 0xFF, 0x7F};
            b.insert(b.end(), junk, junk + 8);
        }
        auto w = parseWav(b);
        if (w) {
            ++parsed;
            if (!consistent(*w, b.size())) ++inconsistent;
        } else {
            ++rejected;
            CHECK(!w.error().empty());
        }
    }
    if (inconsistent) INFO("parsed %d, rejected %d, inconsistent %d", parsed, rejected, inconsistent);
    CHECK(inconsistent == 0);
    CHECK(parsed > 100 && rejected > 100);
}

TEST(robustness_edge_case_audio_through_every_path) {
    struct Case { const char* name; AudioBuffer a; };
    std::vector<Case> cases;
    cases.push_back({"empty stereo", AudioBuffer(2, 0, 48000.0)});
    cases.push_back({"one sample", AudioBuffer(2, 1, 48000.0)});
    {
        const auto src = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 0.3, 1);
        AudioBuffer x(2, 100, 48000.0);
        for (int c = 0; c < 2; ++c)
            for (std::size_t n = 0; n < 100; ++n) x.channel(c)[n] = src.channel(c)[n];
        cases.push_back({"100 samples", std::move(x)});
    }
    cases.push_back({"0.3 s mix", lab::makeCleanStereo(lab::Material::Mix, 48000.0, 0.3, 2)});
    {
        AudioBuffer m(1, 48000, 44100.0);
        const auto src = lab::makeCleanStereo(lab::Material::Mix, 44100.0, 1.0, 3);
        for (std::size_t n = 0; n < m.frames() && n < src.frames(); ++n) m.channel(0)[n] = src.channel(0)[n];
        cases.push_back({"mono 1 s", std::move(m)});
    }
    cases.push_back({"silence 2 s", AudioBuffer(2, 96000, 48000.0)});
    {
        AudioBuffer d(2, 96000, 48000.0);
        for (int c = 0; c < 2; ++c) for (double& v : d.channel(c)) v = 0.999;
        cases.push_back({"full-scale DC 2 s", std::move(d)});
    }
    {
        AudioBuffer q(2, 96000, 48000.0);
        for (int c = 0; c < 2; ++c)
            for (std::size_t n = 0; n < q.frames(); ++n) q.channel(c)[n] = ((n / 55) % 2) ? 1.0 : -1.0;
        cases.push_back({"full-scale square 2 s", std::move(q)});
    }
    {
        AudioBuffer e(8, 24000, 48000.0);
        const auto src = lab::makeCleanStereo(lab::Material::Mix, 48000.0, 0.5, 4);
        for (int c = 0; c < 8; ++c) e.channel(c) = src.channel(c % 2);
        cases.push_back({"8 channels 0.5 s", std::move(e)});
    }
    for (auto& [name, a] : cases) {
        bool ok = true;
        const auto rep = analyzeSong(a, "");
        (void)rep;
        AudioBuffer out;
        auto r = clean::runAutoChain(a, clean::presetSettings(clean::Preset::DeepClean), out);
        if (r) ok = ok && out.sameShape(a) && allFinite(out);
        continuum::Settings s;
        auto plan = continuum::analyze(a, s);
        if (plan) {
            auto ap = continuum::approve(*plan, "all");
            (void)ap;
            auto res = continuum::execute(a, *plan, s);
            if (res) ok = ok && res->restored.sameShape(a) && allFinite(res->restored);
        }
        if (!ok) INFO("edge case '%s' produced wrong-shaped or non-finite output", name);
        CHECK(ok);
    }
}
