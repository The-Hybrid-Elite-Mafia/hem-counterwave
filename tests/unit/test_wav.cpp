#include "core/audio/WavFile.h"
#include "core/lab/DegradationLab.h"
#include "core/validation/Metrics.h"
#include "tests/TestHarness.h"

#include <bit>
#include <cstring>

using namespace cw;

namespace {
// Build a WAV file whose sample bytes are arbitrary (random) valid values for the format.
std::vector<std::uint8_t> randomSampleBytes(SampleFormat f, std::size_t frames, int ch, std::uint64_t seed) {
    lab::Rng rng(seed);
    std::vector<std::uint8_t> b;
    const int bps = bytesPerSample(f);
    for (std::size_t i = 0; i < frames * static_cast<std::size_t>(ch); ++i) {
        if (f == SampleFormat::Float32) {
            const float v = static_cast<float>(rng.uniform(-1.0, 1.0));
            const auto u = std::bit_cast<std::uint32_t>(v);
            for (int k = 0; k < 4; ++k) b.push_back(static_cast<std::uint8_t>(u >> (8 * k)));
        } else if (f == SampleFormat::Float64) {
            const auto u = std::bit_cast<std::uint64_t>(rng.uniform(-1.0, 1.0));
            for (int k = 0; k < 8; ++k) b.push_back(static_cast<std::uint8_t>(u >> (8 * k)));
        } else {
            const std::uint64_t r = rng.next();
            for (int k = 0; k < bps; ++k) b.push_back(static_cast<std::uint8_t>(r >> (8 * k)));
        }
    }
    // Make sure the extreme integer codes are exercised.
    if (isInteger(f) && b.size() >= static_cast<std::size_t>(2 * bps)) {
        for (int k = 0; k < bps; ++k) b[static_cast<std::size_t>(k)] = (k == bps - 1) ? 0x80 : 0x00;      // most negative
        for (int k = 0; k < bps; ++k) b[static_cast<std::size_t>(bps + k)] = (k == bps - 1) ? 0x7F : 0xFF; // most positive
    }
    return b;
}

std::vector<std::uint8_t> wrapWav(SampleFormat f, int ch, std::uint32_t rate, const std::vector<std::uint8_t>& data,
                                  bool extensible, bool junkChunk) {
    std::vector<std::uint8_t> v;
    auto tag = [&](const char* t) { v.insert(v.end(), t, t + 4); };
    auto u16 = [&](std::uint32_t x) { v.push_back(static_cast<std::uint8_t>(x)); v.push_back(static_cast<std::uint8_t>(x >> 8)); };
    auto u32 = [&](std::uint32_t x) { for (int k = 0; k < 4; ++k) v.push_back(static_cast<std::uint8_t>(x >> (8 * k))); };
    const std::uint16_t bps = static_cast<std::uint16_t>(bytesPerSample(f));
    const std::uint16_t fmtTag = isInteger(f) ? 1 : 3;
    tag("RIFF"); u32(0); tag("WAVE");
    if (junkChunk) { tag("LIST"); u32(5); v.insert(v.end(), {'h', 'e', 'l', 'l', 'o', 0}); } // odd size + pad byte
    tag("fmt ");
    u32(extensible ? 40 : 16);
    u16(extensible ? 0xFFFE : fmtTag); u16(static_cast<std::uint16_t>(ch)); u32(rate); u32(rate * ch * bps);
    u16(static_cast<std::uint16_t>(ch * bps)); u16(static_cast<std::uint16_t>(bps * 8));
    if (extensible) {
        u16(22); u16(static_cast<std::uint16_t>(bps * 8)); u32(ch == 2 ? 3 : 4);
        const std::uint8_t guid[16] = {static_cast<std::uint8_t>(fmtTag), 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
        v.insert(v.end(), guid, guid + 16);
    }
    tag("data"); u32(static_cast<std::uint32_t>(data.size()));
    v.insert(v.end(), data.begin(), data.end());
    if (data.size() & 1u) v.push_back(0);
    const std::uint32_t riff = static_cast<std::uint32_t>(v.size() - 8);
    for (int k = 0; k < 4; ++k) v[4 + k] = static_cast<std::uint8_t>(riff >> (8 * k));
    return v;
}
} // namespace

TEST(wav_bit_identical_round_trip_all_formats_rates_layouts) {
    const SampleFormat fmts[] = {SampleFormat::Pcm16, SampleFormat::Pcm24, SampleFormat::Pcm32, SampleFormat::Float32, SampleFormat::Float64};
    const std::uint32_t rates[] = {44100, 48000, 88200, 96000, 176400, 192000};
    int cases = 0;
    for (auto f : fmts)
        for (auto r : rates)
            for (int ch : {1, 2})
                for (bool ext : {false, true}) {
                    auto data = randomSampleBytes(f, 1537, ch, r * 7u + static_cast<unsigned>(ch));
                    auto file = wrapWav(f, ch, r, data, ext, ext);
                    auto w = parseWav(file);
                    CHECK(w.has_value());
                    if (!w) continue;
                    CHECK(w->info.format == f);
                    CHECK(w->info.sampleRate == r);
                    CHECK(w->info.channels == ch);
                    CHECK(w->info.frames == 1537);
                    CHECK(w->rawSampleBytes == data);
                    EncodeOptions eo; eo.format = f;
                    EncodeReport er;
                    auto re = encodeSamples(w->audio, eo, er);
                    CHECK(re == data); // bit-identical bypass
                    CHECK(er.clippedSamples == 0);
                    // A file we write ourselves must also reparse identically.
                    EncodeReport er2;
                    auto ours = buildWavFile(w->audio, eo, er2);
                    auto w2 = parseWav(ours);
                    CHECK(w2.has_value() && w2->rawSampleBytes == data);
                    ++cases;
                }
    INFO("%d format/rate/layout combinations round-tripped", cases);
}

TEST(wav_integer_scaling_is_exact) {
    // -32768 -> -1.0 exactly, 16384 -> 0.5 exactly.
    std::vector<std::uint8_t> d = {0x00, 0x80, 0x00, 0x40};
    auto w = parseWav(wrapWav(SampleFormat::Pcm16, 1, 44100, d, false, false));
    CHECK(w.has_value());
    CHECK(w->audio.channel(0)[0] == -1.0);
    CHECK(w->audio.channel(0)[1] == 0.5);
}

TEST(wav_export_reports_clipping_and_never_dithers_unless_asked) {
    AudioBuffer b(1, 4, 48000);
    b.channel(0) = {0.25, 1.5, -2.0, 0.0};
    EncodeOptions eo; eo.format = SampleFormat::Pcm16;
    EncodeReport er;
    auto bytes = encodeSamples(b, eo, er);
    CHECK(er.clippedSamples == 2);
    CHECK(!er.dithered);
    AudioBuffer q(1, 1000, 48000);
    for (std::size_t i = 0; i < 1000; ++i) q.channel(0)[i] = static_cast<double>(i % 50) / 32768.0; // already on the 16-bit grid
    EncodeReport e1, e2;
    auto plain = encodeSamples(q, eo, e1);
    EncodeOptions ed = eo; ed.tpdfDither = true;
    auto dith = encodeSamples(q, ed, e2);
    CHECK(e2.dithered);
    CHECK(plain != dith); // dither actually does something when requested
    auto back = parseWav(wrapWav(SampleFormat::Pcm16, 1, 48000, plain, false, false));
    CHECK(back.has_value() && metrics::bitIdentical(back->audio, q)); // without dither: exact
}

TEST(wav_malformed_inputs_are_rejected_without_crashing) {
    CHECK(!parseWav({}).has_value());
    CHECK(!parseWav(std::vector<std::uint8_t>(11, 0)).has_value());
    std::vector<std::uint8_t> notWav = {'R', 'I', 'F', 'X', 0, 0, 0, 0, 'W', 'A', 'V', 'E'};
    CHECK(!parseWav(notWav).has_value());
    auto good = wrapWav(SampleFormat::Pcm16, 2, 44100, randomSampleBytes(SampleFormat::Pcm16, 100, 2, 1), false, false);
    // Truncate at every length: must never crash; must fail or return fewer frames.
    std::size_t rejected = 0;
    for (std::size_t n = 0; n < good.size(); ++n) {
        std::vector<std::uint8_t> t(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n));
        auto r = parseWav(t);
        if (!r) ++rejected;
        else CHECK(r->info.frames < 100);
    }
    CHECK(rejected > 0);
    // Corrupt block align.
    auto bad = good;
    bad[32] = 3;
    CHECK(!parseWav(bad).has_value());
    // Random byte fuzz (deterministic): mutate header bytes, must never crash.
    lab::Rng rng(99);
    std::size_t parsed = 0;
    for (int it = 0; it < 20000; ++it) {
        auto m = good;
        const int muts = 1 + static_cast<int>(rng.next() % 6);
        for (int k = 0; k < muts; ++k) m[rng.next() % 64] = static_cast<std::uint8_t>(rng.next());
        auto r = parseWav(m);
        if (r) { ++parsed; CHECK(r->audio.frames() * static_cast<std::size_t>(r->info.channels) * bytesPerSample(r->info.format) <= m.size()); }
    }
    INFO("fuzz: 20000 mutated headers, %zu still parsed as valid, 0 crashes", parsed);
}
