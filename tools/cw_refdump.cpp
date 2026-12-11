// cw_refdump — writes inputs and C++ outputs to disk so reference_python/verify_reference.py
// can recompute every result independently with NumPy/SciPy and compare.
#include "core/audio/WavFile.h"
#include "core/lab/DegradationLab.h"
#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Fft.h"
#include "engines/declick/ArInterpolators.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace cw;

static void dump(const std::string& path, const std::vector<double>& v) {
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * sizeof(double)));
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: cw_refdump <out-dir>\n"); return 2; }
    const std::string d = argv[1];
    std::filesystem::create_directories(d);

    // Shared deterministic input: 8192 samples of the lab mix (mono).
    auto x = lab::makeClean(lab::Material::Mix, 44100.0, 0.25, 314);
    x.resize(8192);
    dump(d + "/input.f64", x);

    // 1) autocorrelation + Levinson-Durbin (order 24)
    auto r = ar::autocorrelation(x, 24);
    dump(d + "/autocorr.f64", r);
    dump(d + "/levinson_a.f64", ar::levinsonDurbin(r, 24).a);

    // 2) Burg (order 24), single segment and two segments with a hole [3000, 3400)
    dump(d + "/burg_a.f64", ar::burg(x, 24).a);
    std::vector<std::span<const double>> segs{std::span<const double>(x.data(), 3000), std::span<const double>(x.data() + 3400, x.size() - 3400)};
    dump(d + "/burg2_a.f64", ar::burg(segs, 24).a);

    // 3) prediction errors with the Burg model
    auto a = ar::burg(x, 24).a;
    std::vector<double> ef(x.size()), eb(x.size());
    ar::forwardError(x, a, ef);
    ar::backwardError(x, a, eb);
    dump(d + "/fwd_err.f64", ef);
    dump(d + "/bwd_err.f64", eb);

    // 4) LSAR: gaps of 1, 7 and 33 samples (interior) and 5 samples touching the start (edge path)
    struct G { std::size_t start, len; };
    const G gaps[] = {{4000, 1}, {5000, 7}, {6000, 33}, {0, 5}, {8187, 5}};
    std::vector<double> gapInfo, estimates, models;
    for (auto g : gaps) {
        declick::GapRequest req{g.start, g.len, 20, 400};
        auto res = declick::reconstructGap(x, {}, req, declick::Method::Lsar);
        if (!res.ok) { std::fprintf(stderr, "LSAR failed: %s\n", res.failureReason.c_str()); return 1; }
        gapInfo.push_back(static_cast<double>(g.start));
        gapInfo.push_back(static_cast<double>(g.len));
        estimates.insert(estimates.end(), res.estimate.begin(), res.estimate.end());
        // Re-derive the model the solver used (same deterministic context selection) for the Python check.
        const std::size_t ctx = std::max<std::size_t>(400, 4 * 20);
        const std::size_t c0 = g.start >= ctx ? g.start - ctx : 0;
        const std::size_t c1 = std::min(x.size(), g.start + g.len + ctx);
        std::vector<std::span<const double>> s;
        if (g.start > c0) s.emplace_back(x.data() + c0, g.start - c0);
        if (c1 > g.start + g.len) s.emplace_back(x.data() + g.start + g.len, c1 - g.start - g.len);
        auto m = ar::burg(s, 20).a;
        models.insert(models.end(), m.begin(), m.end());
    }
    dump(d + "/lsar_gaps.f64", gapInfo);
    dump(d + "/lsar_est.f64", estimates);
    dump(d + "/lsar_models.f64", models);

    // 5) FFT power spectrum of the first 2048 samples with a periodic Hann window
    std::vector<double> ps;
    auto w = fft::hann(2048);
    fft::powerSpectrum(std::span<const double>(x.data(), 2048), w, ps);
    dump(d + "/power_spectrum.f64", ps);

    // 6) WAV writer: same signal at 16-bit, 24-bit, float32 (read back by SciPy)
    AudioBuffer b(2, 4096, 48000.0);
    for (std::size_t i = 0; i < 4096; ++i) { b.channel(0)[i] = x[i]; b.channel(1)[i] = -0.5 * x[i]; }
    for (auto [fmt, name] : {std::pair{SampleFormat::Pcm16, "pcm16"}, std::pair{SampleFormat::Pcm24, "pcm24"},
                             std::pair{SampleFormat::Float32, "float32"}}) {
        EncodeOptions eo; eo.format = fmt;
        if (!writeWav(d + "/wav_" + name + ".wav", b, eo)) return 1;
    }
    std::printf("reference dump written to %s\n", d.c_str());
    return 0;
}
