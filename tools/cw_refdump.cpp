// cw_refdump — writes inputs and C++ outputs to disk so reference_python/verify_reference.py
// can recompute every result independently with NumPy/SciPy and compare.
#include "core/audio/WavFile.h"
#include "core/lab/DegradationLab.h"
#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Fft.h"
#include "engines/declick/ArInterpolators.h"
#include "engines/declick/OutlierDetectors.h"
#include "core/lab/SpectralDefects.h"
#include "core/residual/CounterWave.h"
#include "engines/clean/AutoChain.h"
#include "core/preservation/MusicalDna.h"
#include "core/continuum/Continuum.h"
#include "core/budget/CorrectionBudget.h"
#include "core/validation/Validation.h"

#include <cmath>
#include <numbers>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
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
    // 7) Phase N contenders: cubic Hermite, Janssen iterative, sparse DCT (OMP) on two interior gaps
    {
        const G pn[] = {{3000, 6}, {5200, 40}};
        std::vector<double> info, herm, jans, sparse;
        for (auto g : pn) {
            declick::GapRequest req{g.start, g.len, 16, 300};
            auto h = declick::reconstructGap(x, {}, req, declick::Method::CubicHermite);
            auto j = declick::reconstructGap(x, {}, req, declick::Method::JanssenIterative);
            auto sp = declick::reconstructGap(x, {}, req, declick::Method::SparseDct);
            if (!h.ok || !j.ok || !sp.ok) { std::fprintf(stderr, "phase N contender failed\n"); return 1; }
            info.push_back(static_cast<double>(g.start));
            info.push_back(static_cast<double>(g.len));
            herm.insert(herm.end(), h.estimate.begin(), h.estimate.end());
            jans.insert(jans.end(), j.estimate.begin(), j.estimate.end());
            sparse.insert(sparse.end(), sp.estimate.begin(), sp.estimate.end());
        }
        dump(d + "/pn_gaps.f64", info);
        dump(d + "/pn_hermite.f64", herm);
        dump(d + "/pn_janssen.f64", jans);
        dump(d + "/pn_sparse.f64", sparse);
        // Hampel detector on the input with three spikes added.
        auto y = x;
        for (std::size_t at : {1500u, 4100u, 7000u}) { y[at] += 0.4; y[at + 1] -= 0.25; }
        dump(d + "/pn_spiky.f64", y);
        declick::OutlierConfig oc;
        std::vector<double> ev;
        for (const auto& e : declick::detectHampel(y, 0, oc)) { ev.push_back(static_cast<double>(e.start)); ev.push_back(static_cast<double>(e.length)); }
        dump(d + "/pn_hampel_events.f64", ev);
    }
    // 8) Phase O CounterWave Core: Deep Clean on 3 s of mono lab mix with clicks + haze + sibilance, with a ledger.
    {
        AudioBuffer m(1, 0, 44100.0);
        auto mx = lab::makeClean(lab::Material::Mix, 44100.0, 3.0, 99);
        m = AudioBuffer(1, mx.size(), 44100.0);
        m.channel(0) = mx;
        (void)lab::injectClicks(m, lab::ClickSpec{}, 8);
        lab::addInto(m, lab::makeHaze(m, -30.0, 21));
        lab::addInto(m, lab::makeSibilance(m, -18.0, 22, nullptr));
        residual::CorrectionLedger L(m);
        AudioBuffer y;
        if (!clean::runAutoChain(m, clean::presetSettings(clean::Preset::DeepClean), y, &L)) { std::fprintf(stderr, "chain failed\n"); return 1; }
        dump(d + "/cw_x.f64", m.channel(0));
        dump(d + "/cw_y.f64", y.channel(0));
        std::vector<double> rs;
        for (const auto& st : L.stages()) { auto sr = L.stageResidual(st.index); rs.insert(rs.end(), sr.channel(0).begin(), sr.channel(0).end()); }
        dump(d + "/cw_residuals.f64", rs);
        dump(d + "/cw_rollback_B.f64", L.rollback({}, {'B'}).audio.channel(0));
        // conflicts as a dense table: for each pair a<b, [a, b, undo_fraction, repeat_fraction]
        std::vector<double> cf;
        for (const auto& c : L.conflicts()) {
            cf.push_back(c.stageA);
            cf.push_back(c.stageB);
            cf.push_back(c.kind == residual::ConflictKind::Undo ? 0.0 : 1.0);
            cf.push_back(c.sharedTileFraction);
        }
        dump(d + "/cw_conflicts.f64", cf);
    }
    // 9) Phase P Musical DNA: YIN on one window, frame features of a short stereo signal, and the protection gate.
    {
        const double fs = 48000.0;
        std::vector<double> win(2048);
        for (std::size_t i = 0; i < win.size(); ++i) {
            const double t = static_cast<double>(i) / fs;
            win[i] = 0.3 * std::sin(2.0 * std::numbers::pi * 196.5 * t) + 0.15 * std::sin(2.0 * std::numbers::pi * 393.0 * t + 0.4) +
                     0.05 * std::sin(2.0 * std::numbers::pi * 589.5 * t + 1.1);
        }
        dump(d + "/dna_yin_in.f64", win);
        const auto [f0, ap] = dna::yin(win.data(), win.size(), fs);
        dump(d + "/dna_yin_out.f64", {f0, ap});

        AudioBuffer st = lab::makeCleanStereo(lab::Material::Mix, fs, 0.5, 77);
        dump(d + "/dna_l.f64", st.channel(0));
        dump(d + "/dna_r.f64", st.channel(1));
        const auto F = dna::extractFeatures(st, 1);
        auto asD = [](const std::vector<float>& v) { return std::vector<double>(v.begin(), v.end()); };
        dump(d + "/dna_meta.f64", {static_cast<double>(F.fftSize), static_cast<double>(F.hop), static_cast<double>(F.frames), static_cast<double>(F.bands)});
        dump(d + "/dna_bandE.f64", asD(F.bandE));
        dump(d + "/dna_stereo.f64", asD(F.stereo));
        dump(d + "/dna_flux.f64", asD(F.flux));
        dump(d + "/dna_chroma.f64", asD(F.chroma));

        // Protection gate with a deterministic mask; candidate = the signal with haze added.
        AudioBuffer cand = st;
        lab::addInto(cand, lab::makeHaze(st, -25.0, 5));
        auto D = dna::MusicalDna::analyze(st, {});
        if (!D) { std::fprintf(stderr, "dna analyze failed\n"); return 1; }
        dna::Mask m = D->mask();
        for (std::size_t f = 0; f < m.frames; ++f)
            for (std::size_t bb = 0; bb < m.bands; ++bb) m.p[f * m.bands + bb] = static_cast<float>(0.5 + 0.5 * std::sin(0.37 * static_cast<double>(f) + 0.11 * static_cast<double>(bb)));
        auto prot = dna::applyProtection(st, cand, m);
        if (!prot) { std::fprintf(stderr, "applyProtection failed\n"); return 1; }
        dump(d + "/dna_cand_l.f64", cand.channel(0));
        dump(d + "/dna_prot_l.f64", prot->channel(0));
        dump(d + "/dna_mask.f64", asD(m.p));
    }
    // 10) Phase Q Continuum: strength trajectory (raised-cosine ramps, max over overlapping events, strength scale).
    {
        const std::vector<std::pair<std::size_t, std::size_t>> ev = {{3, 9}, {150, 400}, {380, 420}, {700, 701}, {990, 1000}};
        dump(d + "/ct_events.f64", {3, 9, 150, 400, 380, 420, 700, 701, 990, 1000});
        dump(d + "/ct_traj.f64", continuum::trajectory(ev, 1000, 25, 60, 0.8));
    }
    // 11) Phase R correction budget: K-weighting, integrated loudness, loudness range, phase deviation, band levels.
    {
        const double fs = 48000.0;
        AudioBuffer bx = lab::makeCleanStereo(lab::Material::Mix, fs, 12.0, 21);
        for (std::size_t i = 0; i < bx.frames(); ++i) { // a loudness step so the range is not trivial
            const double g = static_cast<double>(i) < 6.0 * fs ? 1.0 : 0.3;
            bx.channel(0)[i] *= g;
            bx.channel(1)[i] *= g;
        }
        AudioBuffer by = bx;
        for (int c = 0; c < 2; ++c) {
            auto& v = by.channel(c);
            for (int s = 0; s < 2; ++s) {
                double x1 = 0.0, y1 = 0.0;
                for (double& q : v) {
                    const double o = -0.5 * q + x1 + 0.5 * y1;
                    x1 = q;
                    y1 = o;
                    q = 1.06 * o;
                }
            }
        }
        dump(d + "/bud_xl.f64", bx.channel(0));
        dump(d + "/bud_xr.f64", bx.channel(1));
        dump(d + "/bud_yl.f64", by.channel(0));
        dump(d + "/bud_yr.f64", by.channel(1));
        std::vector<double> kw;
        for (double f : {44100.0, 48000.0, 96000.0})
            for (const auto& sec : budget::kWeightingCoefficients(f))
                for (double v : sec) kw.push_back(v);
        dump(d + "/bud_kw.f64", kw);
        auto bps = budget::comparePair(bx, by, 4.0);
        if (!bps) { std::fprintf(stderr, "comparePair failed\n"); return 1; }
        dump(d + "/bud_out.f64", {budget::integratedLoudness(bx), budget::integratedLoudness(by), budget::loudnessRange(bx),
                                  budget::loudnessRange(by), bps->phaseDeg});
        dump(d + "/bud_band_hz.f64", bps->bandHz);
        dump(d + "/bud_band_db.f64", bps->bandDb);
    }
    // 12) Phase S validation metrics: SDR, SI-SDR, log-spectral distance, spectral convergence, true peak, loudness,
    //     Wilcoxon signed-rank and sign test.
    {
        const double fs = 48000.0;
        const AudioBuffer vx = lab::makeCleanStereo(lab::Material::Mix, fs, 3.0, 31);
        AudioBuffer vy = vx;
        lab::injectClicks(vy, lab::ClickSpec{}, 32);
        lab::addInto(vy, lab::makeHiss(vx, -35.0, false, 0.0, 33));
        for (int c = 0; c < 2; ++c)
            for (double& v : vy.channel(c)) v *= 1.7; // pushes inter-sample peaks over the sample peak
        dump(d + "/val_xl.f64", vx.channel(0));
        dump(d + "/val_xr.f64", vx.channel(1));
        dump(d + "/val_yl.f64", vy.channel(0));
        dump(d + "/val_yr.f64", vy.channel(1));
        std::vector<double> pa, pb;
        std::mt19937_64 rng(34);
        std::normal_distribution<double> nd(0.0, 1.0);
        for (int i = 0; i < 37; ++i) {
            const double va = nd(rng);
            pa.push_back(va);
            pb.push_back(i % 9 == 0 ? va : va + 0.3 + 0.8 * nd(rng)); // some exact ties at zero
        }
        pb[5] = pa[5] + 0.25;
        pb[6] = pa[6] + 0.25; // a tie in |d|
        dump(d + "/val_pa.f64", pa);
        dump(d + "/val_pb.f64", pb);
        const auto pc = validation::pairedCompare(pa, pb);
        dump(d + "/val_out.f64", {validation::sdrDb(vx, vy), validation::siSdrDb(vx, vy), validation::logSpectralDistanceDb(vx, vy),
                                  validation::spectralConvergence(vx, vy), validation::truePeakDbtp(vy), validation::loudnessLufs(vy), pc.wilcoxonP,
                                  pc.signP, static_cast<double>(pc.positive), static_cast<double>(pc.negative)});
    }
    std::printf("reference dump written to %s\n", d.c_str());
    return 0;
}
