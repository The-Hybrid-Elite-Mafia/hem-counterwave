#include "tests/qa_harness/QaGates.h"

#include "tests/qa_harness/AllocCounter.h"
#include "tests/qa_harness/SignalGenerators.h"
#include "tests/qa_harness/SignalMetrics.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <thread>

namespace qa {

// ------------------------------------------------------------------ adapter defaults

Signal IEngineTestAdapter::cleanInput(double sampleRate, double seconds) const { return gen::musicBed(sampleRate, seconds, 7).mix; }

namespace {
double defaultDefect(const Signal& clean, const Signal& y) {
    const double e = energy(clean);
    return e > 0.0 ? 10.0 * std::log10(std::max(diffEnergy(clean, y), 1e-300) / e) : -400.0;
}
} // namespace

Reduction IEngineTestAdapter::verifyArtifactReduction(const ArtifactCase& c, const Signal& out) const {
    Reduction r;
    auto defect = [&](const Signal& y) { return c.defectDb ? c.defectDb(y) : defaultDefect(c.clean, y); };
    const double gIn = loudnessMatchGainDb(c.clean, c.dirty);
    r.matchGainDb = loudnessMatchGainDb(c.clean, out);
    r.beforeDb = defect(withGainDb(c.dirty, gIn));
    r.afterDb = defect(withGainDb(out, r.matchGainDb));
    return r;
}

// ------------------------------------------------------------------ running adapters

std::expected<void, std::string> runAdapter(IEngineTestAdapter& a, const Signal& in, Signal& out, const std::vector<int>& blocks) {
    if (a.info().model == ProcessingModel::Offline) return a.process(in, out);
    if (auto l = a.load(in); !l) return l;
    out = in;
    std::vector<float*> ptr(static_cast<std::size_t>(out.channels()));
    std::size_t pos = 0, bi = 0;
    while (pos < out.frames()) {
        const auto n = std::min<std::size_t>(out.frames() - pos, static_cast<std::size_t>(std::max(1, blocks[bi++ % blocks.size()])));
        for (int c = 0; c < out.channels(); ++c) ptr[static_cast<std::size_t>(c)] = out[c].data() + pos;
        a.processBlock(ptr.data(), out.channels(), static_cast<int>(n));
        pos += n;
    }
    return {};
}

namespace {
using Clock = std::chrono::steady_clock;
double secondsSince(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

void check(Report& r, const char* gate, const std::string& subj, const std::string& name, bool pass, double value = NAN, double limit = NAN,
           const std::string& unit = {}, const std::string& note = {}) {
    r.add(Check{gate, subj, name, pass, false, value, limit, unit, note});
}
void info(Report& r, const char* gate, const std::string& subj, const std::string& name, double value, const std::string& unit = {}, const std::string& note = {}) {
    r.add(Check{gate, subj, name, true, true, value, NAN, unit, note});
}

Signal slice(const Signal& x, std::size_t from, std::size_t n) {
    Signal y(x.channels(), std::min(n, x.frames() - std::min(from, x.frames())), x.sampleRate);
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < y.frames(); ++i) y[c][i] = x[c][from + i];
    return y;
}

const char* modelName(ProcessingModel m) { return m == ProcessingModel::Offline ? "offline" : "realtime"; }

// prepare + reset + strength / bypass, then run
std::expected<Signal, std::string> runAt(IEngineTestAdapter& a, const Signal& in, float strength, bool bypass, const std::vector<int>& blocks = {512}) {
    if (auto p = a.prepare(in.sampleRate, in.channels(), 4096); !p) return std::unexpected(p.error());
    a.reset();
    a.setBypass(bypass);
    a.setStrength(strength);
    Signal out;
    if (auto r = runAdapter(a, in, out, blocks); !r) return std::unexpected(r.error());
    return out;
}
} // namespace

// ------------------------------------------------------------------ G0

void gate0MeterSelfCheck(Report& r) {
    const char* G = "G0";
    const std::string S = "meters";
    for (double fs : {44100.0, 48000.0, 96000.0}) {
        const std::string at = " @ " + fmtNum(fs / 1000.0, 1) + " kHz";
        // EBU Tech 3341 test 1 / 2: stereo 1 kHz sine at -23 / -33 dBFS reads -23 / -33 LUFS (+-0.1 LU)
        for (double lvl : {-23.0, -33.0}) {
            const double l = integratedLufs(gen::sine(fs, 20.0, 1000.0, lvl));
            check(r, G, S, "LUFS of a stereo 1 kHz sine at " + fmtNum(lvl, 0) + " dBFS" + at, std::fabs(l - lvl) <= 0.1, l, lvl, "LUFS", "EBU Tech 3341 tests 1-2, +-0.1 LU");
        }
        // EBU Tech 3341 test 3 (gating): -36 dBFS 10 s, -23 dBFS 60 s, -36 dBFS 10 s -> -23 LUFS
        {
            Signal a = gen::sine(fs, 10.0, 1000.0, -36.0), b = gen::sine(fs, 60.0, 1000.0, -23.0);
            Signal g(2, 0, fs);
            for (int c = 0; c < 2; ++c) {
                g[c] = a[c];
                g[c].insert(g[c].end(), b[c].begin(), b[c].end());
                g[c].insert(g[c].end(), a[c].begin(), a[c].end());
            }
            const double l = integratedLufs(g);
            check(r, G, S, "LUFS relative gate (EBU 3341 test 3)" + at, std::fabs(l + 23.0) <= 0.1, l, -23.0, "LUFS");
        }
        // true peak: a sine at fs/4 with 45 degree phase has every sample at 0.7071 of its peak
        {
            const Signal s = gen::sine(fs, 1.0, fs / 4.0, -6.0, 2, kPi / 4.0, 20.0);
            const double tp = truePeakDbtp(s), sp = peakDbfs(s);
            check(r, G, S, "true peak of an fs/4 sine (samples 3 dB under its peak)" + at, std::fabs(tp + 6.0) <= 0.1, tp, -6.0, "dBTP",
                  "sample peak " + fmtNum(sp) + " dBFS");
            const double tp2 = truePeakDbtp(gen::sine(fs, 1.0, 997.0, 0.0, 2, 0.0, 20.0));
            check(r, G, S, "true peak of a 997 Hz 0 dBFS sine" + at, std::fabs(tp2) <= 0.1, tp2, 0.0, "dBTP");
        }
    }
    {
        const Signal mono = gen::sine(48000.0, 2.0, 440.0, -12.0);
        Signal inv = mono;
        for (float& v : inv[1]) v = -v;
        Signal unc(2, 96000, 48000.0);
        Rng rng(5);
        for (auto& c : unc.ch)
            for (float& v : c) v = static_cast<float>(0.1 * rng.gauss());
        check(r, G, S, "correlation of a mono signal", std::fabs(correlation(mono) - 1.0) < 1e-6, correlation(mono), 1.0);
        check(r, G, S, "correlation of an inverted channel", std::fabs(correlation(inv) + 1.0) < 1e-6, correlation(inv), -1.0);
        check(r, G, S, "correlation of independent noise", std::fabs(correlation(unc)) < 0.02, correlation(unc), 0.0);
        // the lock-in pitch meter: silent on a steady note, doubles with the damage, and sees a flattened vibrato
        const double l0 = lockInCents(gen::harmonicTone(48000.0, 6.0, 196.0, 0.0, 3), 196.0, 12.0);
        const double l5 = lockInCents(gen::harmonicTone(48000.0, 6.0, 196.0, 5.0, 3), 196.0, 12.0);
        const double l10 = lockInCents(gen::harmonicTone(48000.0, 6.0, 196.0, 10.0, 3), 196.0, 12.0);
        const double lf = lockInCents(gen::harmonicTone(48000.0, 6.0, 196.0, 0.0, 3, 0.0), 196.0, 12.0);
        check(r, G, S, "lock-in pitch error of an undamaged note", l0 < 0.2, l0, 0.2, "cents");
        check(r, G, S, "lock-in pitch error doubles when the wobble doubles", l10 / l5 > 1.8 && l10 / l5 < 2.2, l10 / l5, 2.0, "x", "5 cents reads " + fmtNum(l5) + ", 10 cents reads " + fmtNum(l10));
        check(r, G, S, "lock-in pitch error sees a flattened 12-cent vibrato (8.5 cents rms)", lf > 7.0 && lf < 10.0, lf, 8.5, "cents");
        const double clean = thdnDb(gen::sine(48000.0, 2.0, 997.0, -6.0), 997.0);
        check(r, G, S, "THD+N of a pure float sine", clean < -110.0, clean, -110.0, "dB");
        Signal h = gen::sine(48000.0, 2.0, 997.0, -6.0);
        const Signal h3 = gen::sine(48000.0, 2.0, 3 * 997.0, -46.0);
        for (int c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < h.frames(); ++i) h[c][i] += h3[c][i];
        const double t = thdnDb(h, 997.0);
        check(r, G, S, "THD+N of a sine with a -40 dB third harmonic", std::fabs(t + 40.0) < 0.1, t, -40.0, "dB");
        const BarkError same = barkErrorDb(mono, mono), up = barkErrorDb(mono, withGainDb(mono, 1.0));
        check(r, G, S, "Bark error, identical signals", same.maxDb < 1e-9, same.maxDb, 0.0, "dB");
        check(r, G, S, "Bark error, +1 dB", std::fabs(up.maxDb - 1.0) < 0.01, up.maxDb, 1.0, "dB");
        Signal scaled = withGainDb(mono, 20.0 * std::log10(0.9));
        const double sdr = sdrDb(mono, scaled);
        check(r, G, S, "SDR of x against 0.9 x", std::fabs(sdr - 20.0) < 0.01, sdr, 20.0, "dB");
        auto& d = crossCheck();
        if (d.enabled()) {
            d.add("ref_sine_1k_m23", gen::sine(48000.0, 20.0, 1000.0, -23.0));
            d.add("ref_tp_fs4", gen::sine(48000.0, 1.0, 12000.0, -6.0, 2, kPi / 4.0, 20.0));
            d.add("ref_sine_997_h3", h, {}, 997.0);
            d.add("ref_inverted", inv);
            d.add("ref_noise", unc);
            const auto bed = gen::musicBed(44100.0, 6.0, 3);
            d.add("ref_bed_44k", bed.mix);
            Signal comb = bed.mix;
            gen::combFilter(comb, 2.3, 0.3);
            d.add("ref_bed_44k_comb", comb, "ref_bed_44k");
        }
    }
}

// ------------------------------------------------------------------ G2

void gate2RealWork(const AdapterFactory& make, Report& r, const GateOptions& o) {
    const char* G = "G2";
    const auto t0 = Clock::now();
    auto a = make();
    const AdapterInfo inf = a->info();
    const std::string S = inf.id;
    {
        auto& row = r.row(S);
        row.description = inf.description;
        row.model = modelName(inf.model);
        row.pipelineNote = inf.pipelineNote;
    }
    constexpr double fs = 48000.0;
    const ArtifactCase c = a->generateArtifactInput(fs, 1);
    const Signal& x = c.dirty;
    // 1. off = untouched
    auto byp = runAt(*a, x, 1.0f, true);
    auto zero = runAt(*a, x, 0.0f, false);
    const bool bypOk = byp && bitIdentical(*byp, x), zeroOk = zero && bitIdentical(*zero, x);
    check(r, G, S, "bypassed at 100 %: output bit-identical to the input", bypOk, NAN, NAN, {}, byp ? "" : byp.error());
    check(r, G, S, "enabled at 0 %: output bit-identical to the input", zeroOk, NAN, NAN, {}, zero ? "" : zero.error());
    r.row(S).bypassExact = bypOk && zeroOk;
    // 2. strength sweep
    const std::vector<float> steps = inf.strengthOnOff ? std::vector<float>{0.0f, 1.0f} : std::vector<float>{0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
    std::vector<Signal> ys;
    std::vector<double> change;
    bool finite = true, shape = true, ran = true;
    for (float s : steps) {
        auto y = runAt(*a, x, s, false);
        if (!y) {
            ran = false;
            check(r, G, S, "runs at " + fmtNum(100.0 * s, 0) + " %", false, NAN, NAN, {}, y.error());
            break;
        }
        finite = finite && !hasNanOrInf(*y);
        shape = shape && y->sameShape(x);
        // a finish (compressor + loudness match + peak ceiling) moves the overall level by design; its amount of change
        // is the change in shape, so it is measured on the output matched back to the input's loudness
        change.push_back(inf.changesCleanByDesign && s > 0.0f ? diffEnergy(x, withGainDb(*y, loudnessMatchGainDb(x, *y))) : diffEnergy(x, *y));
        ys.push_back(std::move(*y));
    }
    if (!ran) return;
    check(r, G, S, "output finite and the same shape at every strength", finite && shape);
    bool mono = true;
    for (std::size_t i = 1; i < change.size(); ++i) mono = mono && change[i] >= change[i - 1] * (1.0 - 1e-9);
    const double ex = energy(x);
    check(r, G, S, std::string("amount of change never shrinks as strength rises") + (inf.changesCleanByDesign ? " (loudness-matched)" : ""), mono, NAN, NAN, {}, [&] {
        std::string s;
        for (double v : change) s += (s.empty() ? "" : " / ") + fmtNum(v > 0 ? 10.0 * std::log10(v / ex) : -400.0, 1);
        return s + " dB re input";
    }());
    r.row(S).monotonic = mono;
    const Signal& full = ys.back();
    if (const std::string n = a->lastRunNote(); !n.empty()) info(r, G, S, "what the engine found and did at 100 %", NAN, "", n);
    if (inf.repairs) check(r, G, S, "does real work at 100 % (output differs from the input)", change.back() > 0.0, change.back() > 0 ? 10.0 * std::log10(change.back() / ex) : -400.0, NAN, "dB re input");
    if (!inf.strengthOnOff && ys.size() == 5) {
        // dry/wet phase cancellation: at 50 % no Bark band may fall more than 1 dB under both the dry and the 100 % output
        const auto pd = barkBandPower(x), p50 = barkBandPower(ys[2]), p100 = barkBandPower(full);
        double tot = 0.0, worst = 0.0;
        for (double v : pd) tot += v;
        for (std::size_t b = 0; b < pd.size(); ++b) {
            if (pd[b] < tot * 1e-6 && p100[b] < tot * 1e-6) continue;
            const double lo = std::min(pd[b], p100[b]);
            worst = std::max(worst, 10.0 * std::log10(std::max(lo, 1e-300) / std::max(p50[b], 1e-300)));
        }
        check(r, G, S, "no dry/wet phase cancellation at 50 % (largest Bark-band dip under both dry and 100 %)", worst <= 1.0, worst, 1.0, "dB");
        double dot = 0, n50 = 0, n100 = 0;
        for (int ch = 0; ch < x.channels(); ++ch)
            for (std::size_t i = 0; i < x.frames(); ++i) {
                const double d50 = ys[2][ch][i] - x[ch][i], d100 = full[ch][i] - x[ch][i];
                dot += d50 * d100;
                n50 += d50 * d50;
                n100 += d100 * d100;
            }
        const double coh = (n50 > 0 && n100 > 0) ? dot / std::sqrt(n50 * n100) : 1.0;
        check(r, G, S, "the 50 % correction points the same way as the 100 % one (coherence)", coh >= 0.5, coh, 0.5);
        if (inf.linearMix) {
            double dev = 0.0, mx = 0.0;
            for (int ch = 0; ch < x.channels(); ++ch)
                for (std::size_t i = 0; i < x.frames(); ++i) {
                    const double d = static_cast<double>(full[ch][i]) - x[ch][i];
                    mx = std::max(mx, std::fabs(d));
                    dev = std::max(dev, std::fabs(ys[2][ch][i] - (x[ch][i] + 0.5 * d)));
                }
            check(r, G, S, "exact dry/wet blend at 50 % (largest deviation, float LSBs allowed)", dev <= 2.0 * 1.2e-7 * std::max(1.0, mx) + 1e-12, dev, NAN, "");
        }
    }
    // 3. the defect, loudness-matched
    const Reduction red = a->verifyArtifactReduction(c, full);
    r.row(S).defectUnit = c.defectUnit;
    if (inf.repairs) {
        r.row(S).artifactDeltaDb = red.deltaDb();
        check(r, G, S, "loudness-matched defect reduction at 100 % (" + c.name + ")", red.deltaDb() >= inf.minReductionDb, red.deltaDb(), inf.minReductionDb, "dB",
              "before " + fmtNum(red.beforeDb) + ", after " + fmtNum(red.afterDb) + " " + c.defectUnit + "; output matched by " + fmtNum(red.matchGainDb) + " dB");
        // no credit for dulling the top end: above 4 kHz the output must be no further from the clean original than the input was
        // (finishes change the balance on purpose: their clean-bed tonal-balance check below applies instead)
        if (!inf.changesCleanByDesign) {
        const Signal mo = withGainDb(full, red.matchGainDb), mi = withGainDb(x, loudnessMatchGainDb(c.clean, x));
        const BarkError hfOut = barkErrorDb(c.clean, mo, 4000.0), hfIn = barkErrorDb(c.clean, mi, 4000.0);
        check(r, G, S, "top end (Bark bands above 4 kHz) no further from the clean original than the input was", hfOut.meanDb <= std::max(hfIn.meanDb, 0.5) + 1.0, hfOut.meanDb,
              std::max(hfIn.meanDb, 0.5) + 1.0, "dB mean", "input " + fmtNum(hfIn.meanDb) + " dB");
        }
        const long lag = bestLag(x, full, 4096);
        check(r, G, S, "output time-aligned with the input (cross-correlation lag)", lag == 0, static_cast<double>(lag), 0.0, "samples");
    }
    const double tpIn = truePeakDbtp(x), tpClean = truePeakDbtp(c.clean), tpOut = truePeakDbtp(full);
    r.row(S).inputTruePeakDbtp = tpIn;
    r.row(S).maxTruePeakDbtp = tpOut;
    check(r, G, S, "true peak not raised above the input / clean original (+0.5 dB)", tpOut <= std::max(tpIn, tpClean) + 0.5, tpOut, std::max(tpIn, tpClean) + 0.5, "dBTP");
    auto& d = crossCheck();
    if (d.enabled()) {
        const std::size_t from = static_cast<std::size_t>(fs * 0.5), n = static_cast<std::size_t>(fs * 4.0);
        d.add(S + "_clean", slice(c.clean, from, n));
        d.add(S + "_dirty", slice(x, from, n), S + "_clean");
        d.add(S + "_out", slice(full, from, n), S + "_clean");
    }
    // 4. the clean bed
    {
        const Signal bed = a->cleanInput(fs, o.cleanSeconds);
        auto y = runAt(*a, bed, 1.0f, false);
        if (!y) {
            check(r, G, S, "runs on the clean bed", false, NAN, NAN, {}, y.error());
        } else if (inf.changesCleanByDesign) {
            const double lin = integratedLufs(bed), lout = integratedLufs(*y);
            check(r, G, S, "clean bed: loudness matched (a finish)", std::fabs(lout - lin) <= 0.5, lout - lin, 0.5, "LU");
            const BarkError be = barkErrorDb(bed, withGainDb(*y, lin - lout));
            check(r, G, S, "clean bed: tonal balance kept (mean Bark-band change, loudness-matched)", be.meanDb <= 1.5, be.meanDb, 1.5, "dB");
            check(r, G, S, "clean bed: true peak not raised", truePeakDbtp(*y) <= truePeakDbtp(bed) + 0.1, truePeakDbtp(*y), truePeakDbtp(bed) + 0.1, "dBTP");
            r.row(S).cleanNullDb = nullResidualDb(bed, *y);
            r.row(S).cleanBarkDb = be.maxDb;
        } else {
            const double nul = nullResidualDb(bed, *y);
            const BarkError be = barkErrorDb(bed, *y);
            check(r, G, S, "clean bed: change (null residual) at 100 %", nul <= inf.cleanNullMaxDb, nul, inf.cleanNullMaxDb, "dB re bed");
            check(r, G, S, "clean bed: largest Bark-band level change", be.maxDb <= inf.cleanBarkMaxDb, be.maxDb, inf.cleanBarkMaxDb, "dB",
                  be.maxDb > 0 ? "worst band ~" + fmtNum(be.worstBandHz, 0) + " Hz" : "");
            r.row(S).cleanNullDb = nul;
            r.row(S).cleanBarkDb = be.maxDb;
        }
    }
    // 5. measurement signals (reported)
    {
        const Signal sw = gen::farinaSweep(fs, 4.0, 20.0, 0.95 * fs / 2.0, -6.0);
        if (auto y = runAt(*a, sw, 1.0f, false)) {
            const auto tr = transferFromSweep(sw, *y, 20.0, 0.95 * fs / 2.0, 30.0, 18000.0);
            r.row(S).sweepMagDevDb = tr.magDevDb;
            r.row(S).sweepLatency = tr.latencySamples;
            info(r, G, S, "Farina sweep: magnitude deviation 30 Hz-18 kHz", tr.magDevDb, "dB", "latency " + fmtNum(tr.latencySamples, 0) + " samples");
        }
        const Signal sn = gen::sine(fs, 3.0, 997.0, -6.0);
        if (auto y = runAt(*a, sn, 1.0f, false)) {
            const double tOut = thdnDb(*y, 997.0), dt = tOut - thdnDb(sn, 997.0);
            r.row(S).thdnDeltaDb = dt;
            r.row(S).thdnOutDb = tOut;
            info(r, G, S, "997 Hz sine: THD+N change", dt, "dB",
                 hasNanOrInf(*y) ? "non-finite output" : "output THD+N " + fmtNum(tOut) + " dB");
        }
        const Signal tt = gen::twinTone(fs, 3.0);
        if (auto y = runAt(*a, tt, 1.0f, false)) {
            const double iOut = twinToneImdDb(*y, 19000.0, 20000.0), di = iOut - twinToneImdDb(tt, 19000.0, 20000.0);
            r.row(S).imdDeltaDb = di;
            r.row(S).imdOutDb = iOut;
            info(r, G, S, "19+20 kHz twin tone: IMD change", di, "dB", "output IMD " + fmtNum(iOut) + " dB");
        }
        const Signal im = gen::dirac(fs, 1.0);
        if (auto y = runAt(*a, im, 1.0f, false)) check(r, G, S, "Dirac impulse: finite output, same shape", !hasNanOrInf(*y) && y->sameShape(im));
    }
    r.row(S).seconds += secondsSince(t0);
}

// ------------------------------------------------------------------ G3

void gate3Invariance(const AdapterFactory& make, Report& r, const GateOptions&) {
    const char* G = "G3";
    const auto t0 = Clock::now();
    auto a = make();
    const AdapterInfo inf = a->info();
    const std::string S = inf.id;
    bool rateOk = true, blockOk = true, detOk = true;
    for (double fs : inf.sampleRates) {
        const std::string at = " @ " + fmtNum(fs / 1000.0, 1) + " kHz";
        const ArtifactCase c = a->generateArtifactInput(fs, 2);
        auto y1 = runAt(*a, c.dirty, 1.0f, false);
        if (!y1) {
            check(r, G, S, "runs" + at, false, NAN, NAN, {}, y1.error());
            rateOk = false;
            continue;
        }
        const bool fin = !hasNanOrInf(*y1) && y1->sameShape(c.dirty);
        check(r, G, S, "finite, same shape" + at, fin);
        rateOk = rateOk && fin;
        if (inf.repairs) {
            const Reduction red = a->verifyArtifactReduction(c, *y1);
            const bool ok = red.deltaDb() > inf.rateMinReductionDb;
            check(r, G, S, "defect still reduced" + at, ok, red.deltaDb(), inf.rateMinReductionDb, "dB", c.defectUnit);
            rateOk = rateOk && ok;
        }
        a->reset();
        Signal y2;
        auto rr = runAdapter(*a, c.dirty, y2);
        const bool same = rr && bitIdentical(*y1, y2);
        check(r, G, S, "reset() then the same input: bit-identical output" + at, same);
        detOk = detOk && same;
    }
    // odd / prime / tiny lengths (offline) or block sizes (realtime)
    const ArtifactCase c = a->generateArtifactInput(48000.0, 3);
    const std::vector<int> sizes{1, 13, 127, 512, 4096};
    if (inf.model == ProcessingModel::Offline) {
        for (int n : sizes) {
            const Signal part = slice(c.dirty, c.dirty.frames() / 2, static_cast<std::size_t>(n));
            auto y = runAt(*a, part, 1.0f, false);
            const bool ok = y && !hasNanOrInf(*y) && y->sameShape(part);
            check(r, G, S, "a " + std::to_string(n) + "-frame signal: runs, finite, same shape", ok, NAN, NAN, {}, y ? "" : y.error());
            blockOk = blockOk && ok;
        }
        // no hidden state between calls: a 4096-frame excerpt gives the same output fresh and after other material
        const Signal part = slice(c.dirty, c.dirty.frames() / 3, 4096);
        auto fresh = runAt(*a, part, 1.0f, false);
        Signal tmp, again;
        (void)a->process(c.dirty, tmp);
        (void)a->process(slice(c.dirty, 0, 1000), tmp);
        auto rr = a->process(part, again);
        const bool same = fresh && rr && bitIdentical(*fresh, again);
        check(r, G, S, "no hidden state between calls (same excerpt fresh vs after other audio)", same);
        detOk = detOk && same;
    } else {
        auto ref = runAt(*a, c.dirty, 1.0f, false, {512});
        for (int n : sizes) {
            auto y = runAt(*a, c.dirty, 1.0f, false, {n});
            const bool ok = ref && y && bitIdentical(*ref, *y);
            check(r, G, S, "block size " + std::to_string(n) + ": bit-identical to 512-frame blocks", ok);
            blockOk = blockOk && ok;
        }
        auto v = runAt(*a, c.dirty, 1.0f, false, {1, 7, 64, 333, 2, 1024, 13, 4096, 5});
        const bool ok = ref && v && bitIdentical(*ref, *v);
        check(r, G, S, "variable block sizes (1..4096): bit-identical to 512-frame blocks", ok);
        blockOk = blockOk && ok;
    }
    // re-prepare in the middle of a stream: 48 kHz, then 96 kHz, then 48 kHz again = the first answer
    {
        const Signal p48 = slice(c.dirty, 0, 48000);
        const ArtifactCase c96 = a->generateArtifactInput(96000.0, 3);
        auto first = runAt(*a, p48, 1.0f, false);
        bool ok = static_cast<bool>(first);
        if (ok) {
            Signal tmp, again;
            ok = a->prepare(96000.0, c96.dirty.channels(), 4096).has_value() && runAdapter(*a, slice(c96.dirty, 0, 96000), tmp).has_value();
            ok = ok && a->prepare(48000.0, p48.channels(), 4096).has_value();
            a->reset();
            ok = ok && runAdapter(*a, p48, again).has_value() && bitIdentical(*first, again);
        }
        check(r, G, S, "re-prepare mid-stream (48 -> 96 -> 48 kHz): same output as the first 48 kHz run", ok);
        detOk = detOk && ok;
    }
    auto& row = r.row(S);
    row.rateInvariant = rateOk;
    row.blockInvariant = blockOk;
    row.deterministic = detOk;
    row.seconds += secondsSince(t0);
}

// ------------------------------------------------------------------ G4

void gate4RealtimeSafety(const AdapterFactory& make, Report& r, const GateOptions& o) {
    const char* G = "G4";
    const auto t0 = Clock::now();
    auto a = make();
    const AdapterInfo inf = a->info();
    const std::string S = inf.id;
    const ArtifactCase c = a->generateArtifactInput(48000.0, 4);
    // heap allocations
    if (inf.model == ProcessingModel::Realtime) {
        (void)a->prepare(48000.0, c.dirty.channels(), 4096);
        a->reset();
        a->setBypass(false);
        a->setStrength(1.0f);
        (void)a->load(c.dirty);
        Signal io = c.dirty;
        std::vector<float*> ptr(static_cast<std::size_t>(io.channels()));
        std::size_t total = 0, blocks = 0, pos = 0;
        const int pattern[] = {512, 1, 13, 127, 4096, 333};
        while (pos < io.frames()) {
            const auto n = std::min<std::size_t>(io.frames() - pos, static_cast<std::size_t>(pattern[blocks % 6]));
            for (int ch = 0; ch < io.channels(); ++ch) ptr[static_cast<std::size_t>(ch)] = io[ch].data() + pos;
            alloc::arm();
            a->processBlock(ptr.data(), io.channels(), static_cast<int>(n));
            total += alloc::disarm();
            pos += n;
            ++blocks;
        }
        // the probe itself works
        alloc::arm();
        auto* probe = new std::vector<int>(10);
        const std::size_t seen = alloc::disarm();
        delete probe;
        check(r, G, S, "allocation probe sees a test allocation", seen >= 1, static_cast<double>(seen), 1.0);
        check(r, G, S, "heap allocations inside processBlock (" + std::to_string(blocks) + " blocks)", total == 0, static_cast<double>(total), 0.0);
        r.row(S).allocations = static_cast<double>(total);
    } else {
        (void)a->prepare(48000.0, c.dirty.channels(), 4096);
        a->reset();
        a->setBypass(false);
        a->setStrength(1.0f);
        Signal out;
        alloc::arm();
        (void)a->process(c.dirty, out);
        const std::size_t n = alloc::disarm();
        info(r, G, S, "heap allocations per offline run (not a real-time path)", static_cast<double>(n), "", "offline whole-song engine: allocation is allowed");
        r.row(S).allocations = static_cast<double>(n);
    }
    // denormals: a subnormal tail must not cost more than 1.5x a normal quiet tail
    {
        const Signal base = slice(c.dirty, 0, static_cast<std::size_t>(48000.0 * 4.0));
        const Signal sub = gen::withFault(base, gen::Fault::Subnormal), quiet = gen::withQuietTail(base);
        auto timeOf = [&](const Signal& in) {
            double best = 1e300;
            for (int k = 0; k < 3; ++k) {
                (void)a->prepare(48000.0, in.channels(), 4096);
                a->reset();
                a->setBypass(false);
                a->setStrength(1.0f);
                Signal out;
                const auto t = Clock::now();
                (void)runAdapter(*a, in, out);
                best = std::min(best, secondsSince(t));
            }
            return best;
        };
        const double tq = timeOf(quiet), ts = timeOf(sub);
        const double ratio = tq > 0.0 ? ts / tq : 1.0;
        r.row(S).denormalRatio = ratio;
        if (o.timingGates)
            check(r, G, S, "subnormal / 1e-30 tail costs under 1.5x a normal quiet tail", ratio < 1.5 || ts < 0.02, ratio, 1.5, "x",
                  fmtNum(ts * 1000.0, 1) + " ms vs " + fmtNum(tq * 1000.0, 1) + " ms");
        else
            info(r, G, S, "subnormal / 1e-30 tail time ratio (sanitizer build: not gated)", ratio, "x");
        auto y = runAt(*a, sub, 1.0f, false);
        check(r, G, S, "subnormal input: finite output", y && !hasNanOrInf(*y));
    }
    // fault injection + recovery
    bool clean = true;
    auto fresh = runAt(*a, c.dirty, 1.0f, false);
    for (auto f : {gen::Fault::NaN, gen::Fault::Inf, gen::Fault::Loud100dB}) {
        const Signal bad = gen::withFault(c.dirty, f);
        auto y = runAt(*a, bad, 1.0f, false);
        const bool ok = y && !hasNanOrInf(*y) && y->sameShape(bad);
        check(r, G, S, std::string(gen::faultName(f)) + " in: output finite (enabled, 100 %)", ok, NAN, NAN, {}, y ? "" : y.error());
        clean = clean && ok;
        if (ok && f == gen::Fault::Loud100dB && fresh) {
            // the burst must stay a local event: away from it (more than 1 s either side) the song keeps the level it has
            // without the burst (a loudness match or a gain computer hijacked by one spike would move all of it)
            const std::size_t b0 = bad.frames() / 2, guard = static_cast<std::size_t>(bad.sampleRate);
            double eF = 0.0, eY = 0.0;
            for (int ch = 0; ch < bad.channels(); ++ch)
                for (std::size_t i = 0; i < bad.frames(); ++i) {
                    if (i + guard > b0 && i < b0 + static_cast<std::size_t>(0.05 * bad.sampleRate) + guard) continue;
                    eF += static_cast<double>((*fresh)[ch][i]) * (*fresh)[ch][i];
                    eY += static_cast<double>((*y)[ch][i]) * (*y)[ch][i];
                }
            const double d = eF > 0.0 && eY > 0.0 ? 10.0 * std::log10(eY / eF) : 0.0;
            const bool local = std::fabs(d) <= 3.0;
            check(r, G, S, "+100 dBFS burst stays local (level of the rest of the song vs a run without it)", local, d, 3.0, "dB");
            clean = clean && local;
        }
        // recovery: the next run of normal audio (no reset in between) gives the normal answer
        Signal after;
        a->setStrength(1.0f);
        const bool rec = fresh && runAdapter(*a, c.dirty, after).has_value() && bitIdentical(*fresh, after);
        check(r, G, S, std::string("recovers after ") + gen::faultName(f) + " (next normal run bit-identical to a fresh one)", rec);
        clean = clean && rec;
        auto yb = runAt(*a, bad, 1.0f, true);
        info(r, G, S, std::string(gen::faultName(f)) + " in, bypassed: non-finite samples passed through", yb ? (hasNanOrInf(*yb) ? 1.0 : 0.0) : NAN, "",
             "bypass is a bit-exact wire; the file loaders replace non-finite samples before any engine");
    }
    r.row(S).faultsClean = clean;
    r.row(S).seconds += secondsSince(t0);
}

// ------------------------------------------------------------------ G6

void gate6Threads(const AdapterFactory& make, Report& r, const GateOptions&) {
    const char* G = "G6";
    const auto t0 = Clock::now();
    auto ref = make();
    const AdapterInfo inf = ref->info();
    const std::string S = inf.id;
    const ArtifactCase c = ref->generateArtifactInput(48000.0, 6);
    auto single = runAt(*ref, c.dirty, 1.0f, false);
    if (!single) {
        check(r, G, S, "runs", false, NAN, NAN, {}, single.error());
        return;
    }
    // separate instances on separate threads at the same time
    {
        constexpr int kThreads = 3;
        std::vector<std::unique_ptr<IEngineTestAdapter>> inst;
        for (int i = 0; i < kThreads; ++i) inst.push_back(make());
        std::vector<Signal> outs(kThreads);
        std::vector<int> ok(kThreads, 0);
        std::vector<std::thread> th;
        for (int i = 0; i < kThreads; ++i)
            th.emplace_back([&, i] {
                auto y = runAt(*inst[static_cast<std::size_t>(i)], c.dirty, 1.0f, false);
                if (y) {
                    outs[static_cast<std::size_t>(i)] = std::move(*y);
                    ok[static_cast<std::size_t>(i)] = 1;
                }
            });
        for (auto& t : th) t.join();
        bool same = true;
        for (int i = 0; i < kThreads; ++i) same = same && ok[static_cast<std::size_t>(i)] && bitIdentical(outs[static_cast<std::size_t>(i)], *single);
        check(r, G, S, "3 instances on 3 threads at once: each bit-identical to the single-thread run", same);
    }
    // parameter / power changes from another thread while processing runs
    {
        auto a = make();
        (void)a->prepare(48000.0, c.dirty.channels(), 4096);
        a->reset();
        a->setBypass(false);
        a->setStrength(1.0f);
        if (!a->mutateFromOtherThread(0)) {
            info(r, G, S, "parameter changes while processing: not part of this engine's contract", NAN, "",
                 inf.model == ProcessingModel::Offline ? "offline engine: settings are fixed for a run (the app copies them before a job starts)" : "");
        } else {
            std::atomic<bool> done{false};
            std::atomic<int> mutations{0};
            Signal out;
            bool ran = true;
            std::thread mut([&] {
                int i = 1;
                while (!done.load(std::memory_order_acquire)) {
                    (void)a->mutateFromOtherThread(i++);
                    mutations.fetch_add(1, std::memory_order_relaxed);
                    std::this_thread::yield();
                }
            });
            if (inf.model == ProcessingModel::Realtime) {
                ran = runAdapter(*a, c.dirty, out, {128}).has_value();
            } else {
                for (int k = 0; k < 2 && ran; ++k) ran = a->process(c.dirty, out).has_value();
            }
            done.store(true, std::memory_order_release);
            mut.join();
            check(r, G, S, "processing while another thread changes parameters: finishes, output finite", ran && !hasNanOrInf(out), static_cast<double>(mutations.load()),
                  NAN, "changes made");
        }
    }
    r.row(S).seconds += secondsSince(t0);
}

// ------------------------------------------------------------------ cross-check dump

namespace {
std::unique_ptr<CrossCheckDump> g_dump;
}
CrossCheckDump& crossCheck() {
    if (!g_dump) g_dump = std::make_unique<CrossCheckDump>(std::filesystem::path{});
    return *g_dump;
}
void setCrossCheckDir(const std::filesystem::path& dir) { g_dump = std::make_unique<CrossCheckDump>(dir); }

CrossCheckDump::CrossCheckDump(std::filesystem::path dir) : dir_(std::move(dir)) {
    if (!dir_.empty()) std::filesystem::create_directories(dir_);
}

void CrossCheckDump::add(const std::string& name, const Signal& s, const std::string& ref, double thdnHz) {
    if (dir_.empty()) return;
    {
        std::ofstream f(dir_ / (name + ".f32"), std::ios::binary);
        for (const auto& c : s.ch) f.write(reinterpret_cast<const char*>(c.data()), static_cast<std::streamsize>(c.size() * sizeof(float)));
    }
    auto num = [](double v) {
        if (!std::isfinite(v)) return std::string("null");
        char b[64];
        std::snprintf(b, sizeof b, "%.10g", v);
        return std::string(b);
    };
    std::ostringstream o;
    o << "{\"name\": \"" << jsonEscape(name) << "\", \"file\": \"" << jsonEscape(name) << ".f32\", \"sample_rate\": " << num(s.sampleRate) << ", \"channels\": " << s.channels()
      << ", \"frames\": " << s.frames() << ", \"cpp\": {\"rms_db\": " << num(rmsDb(s)) << ", \"peak_dbfs\": " << num(peakDbfs(s)) << ", \"true_peak_dbtp\": " << num(truePeakDbtp(s))
      << ", \"lufs\": " << num(integratedLufs(s)) << ", \"dc\": " << num(dcOffset(s)) << ", \"correlation\": " << num(correlation(s))
      << ", \"has_nan_or_inf\": " << (hasNanOrInf(s) ? "true" : "false");
    if (thdnHz > 0.0) o << ", \"thdn_db\": " << num(thdnDb(s, thdnHz)) << ", \"thdn_hz\": " << num(thdnHz);
    const auto it = kept_.find(ref);
    if (!ref.empty() && it != kept_.end()) {
        const BarkError be = barkErrorDb(it->second, s);
        o << ", \"ref\": \"" << jsonEscape(ref) << "\", \"sdr_db\": " << num(sdrDb(it->second, s)) << ", \"null_db\": " << num(nullResidualDb(it->second, s))
          << ", \"bark_max_db\": " << num(be.maxDb) << ", \"bark_mean_db\": " << num(be.meanDb);
    }
    o << "}}";
    entries_.push_back(o.str());
    kept_[name] = s;
}

bool CrossCheckDump::finish() const {
    if (dir_.empty()) return true;
    std::ofstream f(dir_ / "manifest.json", std::ios::binary);
    f << "{\"signals\": [\n";
    for (std::size_t i = 0; i < entries_.size(); ++i) f << "  " << entries_[i] << (i + 1 < entries_.size() ? ",\n" : "\n");
    f << "]}\n";
    return static_cast<bool>(f);
}

} // namespace qa
