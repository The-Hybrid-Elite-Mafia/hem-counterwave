#include "engines/glue/GlueBus.h"

#include "core/budget/CorrectionBudget.h"
#include "core/validation/Validation.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>

namespace cw::glue {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double tick(double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

Biquad highPass(double fs, double f0) {
    Biquad b;
    const double w = 2.0 * kPi * f0 / fs, c = std::cos(w), s = std::sin(w), q = 0.7071067811865476;
    const double alpha = s / (2.0 * q), a0 = 1.0 + alpha;
    b.b0 = (1.0 + c) / 2.0 / a0;
    b.b1 = -(1.0 + c) / a0;
    b.b2 = (1.0 + c) / 2.0 / a0;
    b.a1 = -2.0 * c / a0;
    b.a2 = (1.0 - alpha) / a0;
    return b;
}

double tc(double fs, double seconds) { return std::exp(-1.0 / (fs * std::max(seconds, 1e-6))); }

// One gain-reduction curve (dB per sample) for a group of detector channels. 'sum' = detector is |mean| of the
// group (sum side-chain); otherwise max |x|. Feedback: the detector sees the gain stage's output (before make-up).
std::vector<float> gainCurve(const std::vector<const std::vector<double>*>& det, bool sum, double fs, const GlueSettings& s,
                             double thresholdDbfs) {
    const std::size_t n = det.empty() ? 0 : det.front()->size();
    std::vector<float> gr(n, 0.0f);
    if (n == 0) return gr;
    const double ratio = kRatios[static_cast<std::size_t>(std::clamp(s.ratio, 0, 10))];
    const double att = tc(fs, kAttackMs[static_cast<std::size_t>(std::clamp(s.attack, 0, 10))] * 1e-3);
    const auto [relShort, relLong] = releaseTimes(s.release);
    const bool autoRel = relLong > 0.0;
    const double rF = tc(fs, relShort), rS = tc(fs, autoRel ? relLong : 1.0), chargeS = tc(fs, 1.0);
    std::vector<Biquad> sc;
    if (s.scHpfHz > 0.0)
        for (std::size_t c = 0; c < det.size(); ++c) sc.push_back(highPass(fs, s.scHpfHz));
    // LOW THD: sliding maximum of the detector level over the last kLowThdHoldS (monotonic deque, O(1) amortised)
    const auto hold = std::max<std::size_t>(1, static_cast<std::size_t>(kLowThdHoldS * fs));
    std::vector<std::pair<std::size_t, double>> dq;
    std::size_t head = 0;
    double gFast = 0.0, gSlow = 0.0, gApplied = 0.0;
    const double inv = 1.0 / static_cast<double>(det.size());
    for (std::size_t i = 0; i < n; ++i) {
        const double fbGain = s.feedback ? std::pow(10.0, gApplied / 20.0) : 1.0;
        double level = 0.0, acc = 0.0;
        for (std::size_t c = 0; c < det.size(); ++c) {
            double v = (*det[c])[i] * fbGain;
            if (!sc.empty()) v = sc[c].tick(v);
            if (sum) acc += v;
            else level = std::max(level, std::fabs(v));
        }
        if (sum) level = std::fabs(acc * inv);
        if (s.lowThd) {
            while (dq.size() > head && dq.back().second <= level) dq.pop_back();
            dq.emplace_back(i, level);
            while (dq[head].first + hold <= i) ++head;
            level = dq[head].second;
            if (head > 4096 && head * 2 > dq.size()) { dq.erase(dq.begin(), dq.begin() + static_cast<std::ptrdiff_t>(head)); head = 0; }
        }
        const double target = gainComputerDb(20.0 * std::log10(std::max(level, 1e-12)), thresholdDbfs, ratio);
        gFast = target + (target < gFast ? att : rF) * (gFast - target);
        if (autoRel) {
            gSlow = target + (target < gSlow ? chargeS : rS) * (gSlow - target);
            gApplied = std::min(gFast, gSlow);
        } else {
            gApplied = gFast;
        }
        gr[i] = static_cast<float>(gApplied);
    }
    return gr;
}

// The detector layout of a bus mode: groups of channel indices into 'chans' and whether each group sums.
struct Layout {
    std::vector<std::vector<int>> groups;
    bool sum = false;
};
Layout layoutFor(BusMode m, int channels) {
    Layout l;
    if (m == BusMode::ClassicStereo || m == BusMode::SumSideChain) {
        l.groups.emplace_back();
        for (int c = 0; c < channels; ++c) l.groups.back().push_back(c);
        l.sum = m == BusMode::SumSideChain;
    } else {
        for (int c = 0; c < channels; ++c) l.groups.push_back({c});
    }
    return l;
}

// Per-channel reduction curves (dB) for the whole layout.
std::vector<std::vector<float>> reductionCurves(const std::vector<std::vector<double>>& chans, double fs, const GlueSettings& s,
                                                double thresholdDbfs) {
    const Layout l = layoutFor(s.mode, static_cast<int>(chans.size()));
    std::vector<std::vector<float>> out(chans.size());
    for (const auto& g : l.groups) {
        std::vector<const std::vector<double>*> det;
        for (int c : g) det.push_back(&chans[static_cast<std::size_t>(c)]);
        auto curve = gainCurve(det, l.sum, fs, s, thresholdDbfs);
        for (int c : g) out[static_cast<std::size_t>(c)] = curve;
    }
    return out;
}

std::vector<float> meanCurve(const std::vector<std::vector<float>>& curves) {
    if (curves.empty()) return {};
    std::vector<float> m(curves.front().size(), 0.0f);
    for (const auto& c : curves)
        for (std::size_t i = 0; i < m.size(); ++i) m[i] += c[i];
    for (auto& v : m) v /= static_cast<float>(curves.size());
    return m;
}

// ---- dynamic EQ band (TPT one-pole / state-variable filters: stable while the gain and Q move)
struct OnePole {
    double g = 0.0, st = 0.0;
    void set(double fs, double fc) { const double t = std::tan(kPi * std::min(fc, 0.45 * fs) / fs); g = t / (1.0 + t); }
    double lp(double x) { const double v = (x - st) * g; const double y = v + st; st = y + v; return y; }
};
struct Svf {
    double a1 = 0, a2 = 0, a3 = 0, k = 1, ic1 = 0, ic2 = 0, lp = 0, bp = 0;
    void set(double fs, double fc, double q) {
        const double g = std::tan(kPi * std::min(fc, 0.45 * fs) / fs);
        k = 1.0 / q;
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    void tick(double x) {
        const double v3 = x - ic2;
        const double v1 = a1 * ic1 + a2 * v3;
        const double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        lp = v2;
        bp = v1;
    }
};

// Runs one D-EQ band in place over all channels. Linked detection (max over channels) in the stereo modes,
// per channel otherwise. Returns the mean dynamic gain (dB).
double runBand(std::vector<std::vector<double>>& chans, double fs, const DeqBand& b, bool isLf, bool linked) {
    if (!b.on || chans.empty()) return 0.0;
    const std::size_t n = chans.front().size();
    const int chs = static_cast<int>(chans.size());
    const bool bell = !isLf && b.bell;
    const double fc = isLf ? kLfHz[static_cast<std::size_t>(std::clamp(b.freq, 0, 15))]
                           : (bell ? kBellHz[static_cast<std::size_t>(std::clamp(b.bellFreq, 0, 15))]
                                   : kHfHz[static_cast<std::size_t>(std::clamp(b.freq, 0, 15))]);
    const double range = kRangeDb[static_cast<std::size_t>(std::clamp(b.range, 0, 22))];
    const int amount = std::clamp(b.amount, -15, 15);
    const double thr = -3.0 * std::abs(amount);
    double attS = 0.03, relS = 0.1;
    if (isLf) {
        if (b.speed == BandSpeed::Fast) { attS = 0.01; relS = 0.05; }
        else if (b.speed == BandSpeed::Auto) { attS = 0.01; relS = 0.1; }
    } else {
        attS = 0.003; relS = 0.05;
        if (b.speed == BandSpeed::Fast) { attS = 0.001; relS = 0.05; }
        else if (b.speed == BandSpeed::Auto) { attS = 0.01; relS = 0.1; }
    }
    const bool autoRel = b.speed == BandSpeed::Auto;
    const double aT = tc(fs, attS), rT = tc(fs, relS), rL = tc(fs, 12.0), chargeS = tc(fs, 1.0);
    const bool second = isLf ? b.gSeries : bell;
    std::vector<OnePole> p1(static_cast<std::size_t>(chs));
    std::vector<Svf> p2(static_cast<std::size_t>(chs));
    for (int c = 0; c < chs; ++c) {
        p1[static_cast<std::size_t>(c)].set(fs, fc);
        p2[static_cast<std::size_t>(c)].set(fs, fc, bell ? bellQ(b.gainDb) : 1.0);
    }
    const int groups = linked ? 1 : chs;
    std::vector<double> dynF(static_cast<std::size_t>(groups), 0.0), dynS(static_cast<std::size_t>(groups), 0.0);
    std::vector<double> band(static_cast<std::size_t>(chs));
    double dynSum = 0.0;
    double lastQGain = b.gainDb;
    for (std::size_t i = 0; i < n; ++i) {
        for (int c = 0; c < chs; ++c) {
            const double x = chans[static_cast<std::size_t>(c)][i];
            double v;
            if (!second) {
                const double lp = p1[static_cast<std::size_t>(c)].lp(x);
                v = isLf ? lp : x - lp;
            } else {
                auto& f = p2[static_cast<std::size_t>(c)];
                f.tick(x);
                v = isLf ? f.lp : f.k * f.bp; // k x bp = unity-peak band-pass
            }
            band[static_cast<std::size_t>(c)] = v;
        }
        double gainNow = b.gainDb;
        for (int g = 0; g < groups; ++g) {
            double level = 0.0;
            if (linked)
                for (int c = 0; c < chs; ++c) level = std::max(level, std::fabs(band[static_cast<std::size_t>(c)]));
            else
                level = std::fabs(band[static_cast<std::size_t>(g)]);
            double target = 0.0;
            if (amount != 0) {
                const double over = std::max(0.0, 20.0 * std::log10(std::max(level, 1e-12)) - thr);
                target = std::min(range, 0.5 * over) * (amount > 0 ? 1.0 : -1.0);
            }
            auto& f = dynF[static_cast<std::size_t>(g)];
            auto& sl = dynS[static_cast<std::size_t>(g)];
            const bool toward = std::fabs(target) > std::fabs(f);
            f = target + (toward ? aT : rT) * (f - target);
            double dyn = f;
            if (autoRel) {
                const bool towardS = std::fabs(target) > std::fabs(sl);
                sl = target + (towardS ? chargeS : rL) * (sl - target);
                dyn = std::fabs(sl) > std::fabs(f) ? sl : f;
            }
            const double G = std::pow(10.0, (b.gainDb + dyn) / 20.0) - 1.0;
            if (g == 0) { dynSum += dyn; gainNow = b.gainDb + dyn; }
            const int c0 = linked ? 0 : g, c1 = linked ? chs : g + 1;
            for (int c = c0; c < c1; ++c) chans[static_cast<std::size_t>(c)][i] += G * band[static_cast<std::size_t>(c)];
        }
        // proportional Q follows the band's present gain (re-tuned every 16 samples)
        if (bell && (i & 15u) == 15u && std::fabs(gainNow - lastQGain) > 0.05) {
            lastQGain = gainNow;
            for (auto& f : p2) f.set(fs, fc, bellQ(gainNow));
        }
    }
    return dynSum / static_cast<double>(std::max<std::size_t>(1, n));
}

double loudHalfMedianGr(const AudioBuffer& in, const std::vector<float>& gr) {
    // frames of 100 ms: level and mean reduction; median reduction over frames above the median level
    const std::size_t hop = std::max<std::size_t>(1, static_cast<std::size_t>(0.1 * in.sampleRate()));
    std::vector<std::pair<double, double>> fr;
    for (std::size_t s = 0; s + hop <= in.frames(); s += hop) {
        double e = 0.0, g = 0.0;
        for (std::size_t i = s; i < s + hop; ++i) {
            for (int c = 0; c < in.channels(); ++c) e += in.channel(c)[i] * in.channel(c)[i];
            g += gr[i];
        }
        fr.emplace_back(e, g / static_cast<double>(hop));
    }
    if (fr.empty()) return 0.0;
    std::vector<double> lev;
    for (const auto& f : fr) lev.push_back(f.first);
    std::nth_element(lev.begin(), lev.begin() + static_cast<std::ptrdiff_t>(lev.size() / 2), lev.end());
    const double med = lev[lev.size() / 2];
    std::vector<double> g;
    for (const auto& f : fr)
        if (f.first >= med && f.first > 0.0) g.push_back(f.second);
    if (g.empty()) return 0.0;
    std::nth_element(g.begin(), g.begin() + static_cast<std::ptrdiff_t>(g.size() / 2), g.end());
    return g[g.size() / 2];
}

// Look-ahead peak catcher, linked across channels: every sample ends at or under 'ceilingDb'. Returns the deepest catch (dB).
double catchPeaks(AudioBuffer& b, double ceilingDb) {
    const std::size_t n = b.frames();
    if (n == 0) return 0.0;
    const double ceil = std::pow(10.0, ceilingDb / 20.0);
    const auto L = std::max<std::size_t>(1, static_cast<std::size_t>(0.0015 * b.sampleRate()));
    std::vector<double> req(n, 1.0);
    for (std::size_t i = 0; i < n; ++i) {
        double m = 0.0;
        for (int c = 0; c < b.channels(); ++c) m = std::max(m, std::fabs(b.channel(c)[i]));
        req[i] = m > ceil ? ceil / m : 1.0;
    }
    // forward sliding minimum over [i, i + L] (monotonic deque)
    std::vector<double> gmin(n);
    std::vector<std::size_t> dq;
    std::size_t head = 0;
    std::size_t next = 0;
    for (std::size_t i = 0; i < n; ++i) {
        while (next < n && next <= i + L) {
            while (dq.size() > head && req[dq.back()] >= req[next]) dq.pop_back();
            dq.push_back(next++);
        }
        while (dq[head] < i) ++head;
        gmin[i] = req[dq[head]];
    }
    // release (80 ms), never above gmin
    const double k = 1.0 - std::exp(-1.0 / (0.08 * b.sampleRate()));
    double r = 1.0;
    for (std::size_t i = 0; i < n; ++i) {
        r = std::min(gmin[i], r + (1.0 - r) * k);
        gmin[i] = r;
    }
    // box average over [i - L, i]: every term covers sample i, so the mean stays <= req[i]
    double acc = 0.0, deepest = 1.0;
    std::vector<double> g(n);
    for (std::size_t i = 0; i < n; ++i) {
        acc += gmin[i];
        if (i >= L + 1) acc -= gmin[i - L - 1];
        const double cnt = static_cast<double>(std::min(i + 1, L + 1));
        g[i] = std::min(acc / cnt, req[i]);
        deepest = std::min(deepest, g[i]);
    }
    for (int c = 0; c < b.channels(); ++c) {
        auto& x = b.channel(c);
        for (std::size_t i = 0; i < n; ++i) x[i] = std::clamp(x[i] * g[i], -ceil, ceil);
    }
    return 20.0 * std::log10(deepest);
}

double peakDb(const AudioBuffer& b) {
    double p = 0.0;
    for (int c = 0; c < b.channels(); ++c)
        for (double v : b.channel(c)) p = std::max(p, std::fabs(v));
    return 20.0 * std::log10(std::max(p, 1e-12));
}

} // namespace

double gainComputerDb(double x, double t, double ratio) {
    const double slope = 1.0 / ratio - 1.0;
    const double over = x - t;
    if (over <= -kKneeDb * 0.5) return 0.0;
    if (over >= kKneeDb * 0.5) return slope * over;
    const double k = over + kKneeDb * 0.5;
    return slope * k * k / (2.0 * kKneeDb);
}

std::pair<double, double> releaseTimes(int index) {
    const int r = std::clamp(index, 0, kReleaseAuto2);
    if (r == kReleaseAuto) return {0.1, 12.0};
    if (r == kReleaseAuto2) return {0.05, 6.0};
    return {kReleaseS[static_cast<std::size_t>(r)], 0.0};
}

double bellQ(double gainDb) {
    // straight line through the guide's two points: Q 1.04 at 5 dB, 1.87 at 10 dB
    return std::clamp(0.21 + 0.166 * std::fabs(gainDb), 0.5, 2.2);
}

double sideChainHpfDb(double fc, double f, double fs) {
    const Biquad b = highPass(fs, fc);
    const double w = 2.0 * kPi * f / fs;
    const std::complex<double> z1 = std::polar(1.0, -w), z2 = std::polar(1.0, -2.0 * w);
    const auto h = (b.b0 + b.b1 * z1 + b.b2 * z2) / (1.0 + b.a1 * z1 + b.a2 * z2);
    return 20.0 * std::log10(std::abs(h));
}

AudioBuffer compress(const AudioBuffer& in, const GlueSettings& s, GlueStats* stats, std::vector<float>* grTrace) {
    AudioBuffer out = in;
    GlueStats st;
    const int chs = in.channels();
    const std::size_t n = in.frames();
    if (n == 0 || chs == 0) { if (stats) *stats = st; return out; }
    const double fs = in.sampleRate();
    const bool ms = s.mode == BusMode::MidSide && chs == 2;
    const bool linked = s.mode == BusMode::ClassicStereo || s.mode == BusMode::SumSideChain;

    // working channels (M/S encoded in mid-side mode)
    std::vector<std::vector<double>> w(static_cast<std::size_t>(chs));
    for (int c = 0; c < chs; ++c) w[static_cast<std::size_t>(c)] = in.channel(c);
    if (ms)
        for (std::size_t i = 0; i < n; ++i) {
            const double l = w[0][i], r = w[1][i];
            w[0][i] = 0.5 * (l + r);
            w[1][i] = 0.5 * (l - r);
        }

    if (s.deqFirst) {
        st.lfDeqMeanDb = runBand(w, fs, s.lf, true, linked);
        st.hfDeqMeanDb = runBand(w, fs, s.hf, false, linked);
    }

    // ---- compressor
    double thr = kDialRefDbfs + std::clamp(s.thresholdDb, -20.0, 20.0);
    AudioBuffer detBuf(chs, n, fs); // for the loud-half measure (the compressor's input)
    for (int c = 0; c < chs; ++c) detBuf.channel(c) = w[static_cast<std::size_t>(c)];
    if (s.autoThreshold) {
        // the loud-half reduction falls as the threshold rises: bisect on [-60, +6] dBFS
        double lo = -60.0, hi = 6.0;
        for (int it = 0; it < 16; ++it) {
            const double mid = 0.5 * (lo + hi);
            const double g = -loudHalfMedianGr(detBuf, meanCurve(reductionCurves(w, fs, s, mid)));
            if (g > s.targetGrDb) lo = mid; else hi = mid;
            if (hi - lo < 0.05) break;
        }
        thr = 0.5 * (lo + hi);
    }
    const auto curves = reductionCurves(w, fs, s, thr);
    const auto mean = meanCurve(curves);
    const double m = std::clamp(s.mix, 0.0, 1.0);
    const double k2 = 0.004 * std::clamp(s.colour, 0, 9);
    const double dcK = 1.0 - std::exp(-2.0 * kPi * 5.0 / fs);
    const double makeup = s.gainMatch ? 1.0 : std::pow(10.0, std::clamp(s.makeupDb, -10.0, 20.0) / 20.0);
    for (int c = 0; c < chs; ++c) {
        auto& x = w[static_cast<std::size_t>(c)];
        const auto& gr = curves[static_cast<std::size_t>(c)];
        double dc = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            double v = x[i] * std::pow(10.0, gr[i] / 20.0);
            if (k2 > 0.0) {
                const double e = k2 * v * v + 0.5 * k2 * v * v * v; // 2nd + 3rd harmonics only
                dc += dcK * (k2 * v * v - dc);                       // the even term's DC, removed
                v = v + e - dc;
            }
            v *= makeup;
            if (s.parallelMix) x[i] = m >= 1.0 ? v : x[i] + m * v;
            else x[i] = x[i] + m * (v - x[i]);
        }
    }
    if (grTrace) *grTrace = curves.front();

    if (!s.deqFirst) {
        st.lfDeqMeanDb = runBand(w, fs, s.lf, true, linked);
        st.hfDeqMeanDb = runBand(w, fs, s.hf, false, linked);
    }
    if (ms)
        for (std::size_t i = 0; i < n; ++i) {
            const double mm = w[0][i], ss = w[1][i];
            w[0][i] = mm + ss;
            w[1][i] = mm - ss;
        }
    for (int c = 0; c < chs; ++c) out.channel(c) = std::move(w[static_cast<std::size_t>(c)]);

    double sum = 0.0, mx = 0.0;
    for (float g : mean) { sum += g; mx = std::min(mx, static_cast<double>(g)); }
    st.thresholdDbfs = thr;
    st.thresholdDialDb = thr - kDialRefDbfs;
    st.meanGrDb = sum / static_cast<double>(mean.size());
    st.maxGrDb = mx;
    st.loudGrDb = loudHalfMedianGr(detBuf, mean);
    st.inLufs = budget::integratedLoudness(in);
    st.inPeakDb = peakDb(in);
    if (!s.gainMatch) st.makeupDb = std::clamp(s.makeupDb, -10.0, 20.0);
    if (s.gainMatch) {
        // Loudness back to the input's. A bus compressor lets the fastest peaks through, so the make-up gain alone
        // would push them over the input's own peak on an already-loud master; with peak_catch on, a look-ahead
        // peak catcher (1.5 ms, release 80 ms, linked) holds them at the ceiling. Without it the make-up stops at
        // the ceiling and the song comes out quieter (reported).
        // v1.3.1 (QA harness): the ceiling is a TRUE peak ceiling (4x oversampled, BS.1770): the input's true peak,
        // at most -0.1 dBTP. Catching sample peaks alone let inter-sample peaks rise above the input's. And the
        // loudness target ignores overs: samples beyond the ceiling (a +100 dBFS fault burst in a float file) are
        // counted at the ceiling, so one spike cannot make the whole song louder.
        const double inTp = validation::truePeakDbtp(in);
        const double ceiling = std::min(-0.1, inTp);
        double target = st.inLufs;
        if (st.inPeakDb > ceiling) {
            AudioBuffer capped = in;
            const double lim = std::pow(10.0, ceiling / 20.0);
            for (int c = 0; c < capped.channels(); ++c)
                for (auto& v : capped.channel(c)) v = std::clamp(v, -lim, lim);
            const double t = budget::integratedLoudness(capped);
            if (std::isfinite(t) && st.inLufs - t > 1.0) target = t; // only when the overs move the reading by more than 1 LU
        }
        const AudioBuffer comp = out;
        double corr = 0.0, sampleCeiling = ceiling;
        for (int it = 0; it < 8; ++it) {
            const double g = std::pow(10.0, corr / 20.0);
            out = comp;
            for (int c = 0; c < out.channels(); ++c)
                for (auto& v : out.channel(c)) v *= g;
            if (s.peakCatch) st.caughtDb = catchPeaks(out, sampleCeiling);
            else if (peakDb(out) > sampleCeiling) {
                const double k = std::pow(10.0, (sampleCeiling - peakDb(out)) / 20.0);
                for (int c = 0; c < out.channels(); ++c)
                    for (auto& v : out.channel(c)) v *= k;
            }
            // inter-sample overs: catch the sample peaks lower by the measured excess on the next pass
            const double tp = validation::truePeakDbtp(out);
            const bool overTp = tp > ceiling + 0.005;
            if (overTp) sampleCeiling -= tp - ceiling + 0.01;
            const double outL = budget::integratedLoudness(out);
            if (!std::isfinite(outL) || !std::isfinite(target)) break;
            const double err = target - outL;
            if (std::fabs(err) < 0.02 && !overTp) break;
            corr += err; // the lowered sample ceiling holds the true peak; the gain still tracks the loudness
            if (!s.peakCatch && err > 0.0 && peakDb(out) >= sampleCeiling - 1e-9 && !overTp) break; // cannot get louder without catching
        }
        // never leave an inter-sample over above the ceiling (a last trim, at most the remaining excess)
        const double tpEnd = validation::truePeakDbtp(out);
        if (tpEnd > ceiling) {
            const double k = std::pow(10.0, (ceiling - tpEnd) / 20.0);
            for (int c = 0; c < out.channels(); ++c)
                for (auto& v : out.channel(c)) v *= k;
            corr += ceiling - tpEnd;
        }
        st.makeupDb = corr;
    }
    st.outLufs = budget::integratedLoudness(out);
    st.outPeakDb = peakDb(out);
    if (stats) *stats = st;
    return out;
}

// ---------------------------------------------------------------- engine

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Mix (wet)", Unit::Percent, 0.0, 100.0, 0.0, "Compressor wet share (0 = the whole Glue Bus is off)"},
        {"target_gr_db", "Glue amount", Unit::Decibels, 0.5, 8.0, 2.0,
         "AUTO threshold: gain reduction aimed for on the loud half of the song"},
        {"threshold_db", "Threshold", Unit::Decibels, -20.0, 20.0, 0.0,
         "Dial dB (0 = -18 dBFS); used only when auto_threshold = 0"},
        {"auto_threshold", "Automatic threshold", Unit::Count, 0.0, 1.0, 1.0, "1 = set from the glue amount (default)"},
        {"ratio", "Ratio", Unit::Count, 0.0, 10.0, 2.0,
         "0..10 = 1.3, 1.5, 2 (default), 3, 4, 5, 10, 20, -2.5, -1.5, -0.5 :1"},
        {"attack", "Attack", Unit::Count, 0.0, 10.0, 9.0, "0..10 = 0.1, 0.3, 0.6, 1, 3, 6, 10, 15, 20, 30 (default), 40 ms"},
        {"release", "Release", Unit::Count, 0.0, 10.0, 9.0,
         "0..8 = 0.05, 0.1, 0.15, 0.2, 0.3, 0.4, 0.6, 0.8, 1.2 s; 9 = AUTO (0.1 s / 12 s, default); 10 = AUTO 2 (0.05 s / 6 s)"},
        {"makeup_db", "Make-up", Unit::Decibels, -10.0, 20.0, 0.0, "Used only when gain_match = 0"},
        {"sc_hpf_hz", "Side-chain high-pass", Unit::Hertz, 0.0, 300.0, 90.0, "0 = OUT, else 10-300 Hz, 12 dB/oct"},
        {"low_thd", "Low THD", Unit::Count, 0.0, 1.0, 0.0, "1 = detector ignores single low-frequency cycles (cleaner lows)"},
        {"feedback", "Feedback detector", Unit::Count, 0.0, 1.0, 0.0, "1 = relaxed style (detector after the gain stage)"},
        {"colour", "Colour", Unit::Count, 0.0, 9.0, 0.0, "0 = clean (default); 1-9 = 2nd/3rd harmonic thickness"},
        {"parallel_mix", "Parallel mix", Unit::Count, 0.0, 1.0, 0.0, "1 = dry stays at 100 %, wet added (wet only at 100 %)"},
        {"mode", "Mode", Unit::Count, 0.0, 3.0, 0.0, "0 = classic stereo, 1 = sum side-chain stereo, 2 = dual mono, 3 = mid-side"},
        {"post_deq", "D-EQ first", Unit::Count, 0.0, 1.0, 0.0, "0 = compressor then D-EQ (default), 1 = D-EQ then compressor"},
        {"lf_on", "D-EQ LF on", Unit::Count, 0.0, 1.0, 0.0, "Low band on/off"},
        {"lf_freq", "D-EQ LF frequency", Unit::Count, 0.0, 15.0, 4.0, "0..15 = 20, 30 .. 170 Hz (default 60 Hz)"},
        {"lf_amount", "D-EQ LF comp/exp", Unit::Count, -15.0, 15.0, 0.0, "-15 = most compression, +15 = most expansion"},
        {"lf_range", "D-EQ LF range", Unit::Count, 0.0, 22.0, 11.0, "0..22 = 0.5 .. 8 dB in 0.5 dB, 9 .. 15 dB (default 6 dB)"},
        {"lf_gain_db", "D-EQ LF gain", Unit::Decibels, -10.0, 10.0, 0.0, "Static shelf gain"},
        {"lf_speed", "D-EQ LF speed", Unit::Count, 0.0, 2.0, 0.0, "0 = nominal 30/100 ms, 1 = fast 10/50 ms, 2 = auto"},
        {"lf_g", "D-EQ LF G shape", Unit::Count, 0.0, 1.0, 0.0, "1 = 2nd-order shelf with undershoot"},
        {"hf_on", "D-EQ HF on", Unit::Count, 0.0, 1.0, 0.0, "High band on/off"},
        {"hf_freq", "D-EQ HF shelf frequency", Unit::Count, 0.0, 15.0, 4.0, "0..15 = 2 .. 17 kHz (default 6 kHz)"},
        {"hf_bell", "D-EQ HF bell", Unit::Count, 0.0, 1.0, 0.0, "1 = bell instead of shelf"},
        {"hf_bell_freq", "D-EQ HF bell frequency", Unit::Count, 0.0, 15.0, 7.0,
         "0..15 = 0.7, 1.2, 1.6, 2, 2.5, 3, 3.5, 4 (default), 4.5, 6, 7, 8, 10, 12, 14, 16 kHz"},
        {"hf_amount", "D-EQ HF comp/exp", Unit::Count, -15.0, 15.0, 0.0, "-15 = most compression, +15 = most expansion"},
        {"hf_range", "D-EQ HF range", Unit::Count, 0.0, 22.0, 11.0, "0..22 = 0.5 .. 8 dB in 0.5 dB, 9 .. 15 dB (default 6 dB)"},
        {"hf_gain_db", "D-EQ HF gain", Unit::Decibels, -10.0, 10.0, 0.0, "Static shelf/bell gain"},
        {"hf_speed", "D-EQ HF speed", Unit::Count, 0.0, 2.0, 0.0, "0 = nominal 3/50 ms, 1 = fast 1/50 ms, 2 = auto"},
        {"gain_match", "Match loudness", Unit::Count, 0.0, 1.0, 1.0, "1 = output as loud as the input (default)"},
        {"peak_catch", "Peak catch", Unit::Count, 0.0, 1.0, 1.0,
         "1 = look-ahead peak catcher keeps the matched loudness under the input's peak (default)"},
    };
}
bool isInt(double v) { return v == std::floor(v); }
} // namespace

GlueEngine::GlueEngine() : params_(makeSpecs()) {}

EngineCapabilities GlueEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.glue";
    c.name = "CounterWave Glue Bus";
    c.version = "0.2.0";
    c.algorithm = "Bus compressor + 2-band dynamic EQ laid out from the published BUS+ control set (11 ratios incl. "
                  "negative, 11 attacks, 9 releases + two-stage AUTO / AUTO 2, 2nd-order side-chain HPF, low-THD "
                  "detector hold, feedback detector, harmonic colour, 4 stereo modes), auto threshold, BS.1770 gain "
                  "match, look-ahead peak catch";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = false;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> GlueEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> GlueEngine::setParameter(const std::string& id, double v) {
    for (const char* k : {"auto_threshold", "ratio", "attack", "release", "low_thd", "feedback", "colour", "parallel_mix", "mode",
                          "post_deq", "lf_on", "lf_freq", "lf_amount", "lf_range", "lf_speed", "lf_g", "hf_on", "hf_freq",
                          "hf_bell", "hf_bell_freq", "hf_amount", "hf_range", "hf_speed", "gain_match", "peak_catch"})
        if (id == k && !isInt(v)) return std::unexpected("parameter '" + id + "' takes whole numbers");
    return params_.set(id, v);
}
std::expected<double, std::string> GlueEngine::parameter(const std::string& id) const { return params_.get(id); }
void GlueEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string GlueEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> GlueEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

GlueSettings GlueEngine::settings() const {
    GlueSettings s;
    const auto I = [&](const char* k) { return static_cast<int>(params_.at(k)); };
    const auto B = [&](const char* k) { return params_.at(k) >= 0.5; };
    s.targetGrDb = params_.at("target_gr_db");
    s.thresholdDb = params_.at("threshold_db");
    s.autoThreshold = B("auto_threshold");
    s.ratio = I("ratio");
    s.attack = I("attack");
    s.release = I("release");
    s.makeupDb = params_.at("makeup_db");
    s.scHpfHz = params_.at("sc_hpf_hz");
    s.lowThd = B("low_thd");
    s.feedback = B("feedback");
    s.colour = I("colour");
    s.parallelMix = B("parallel_mix");
    s.mode = static_cast<BusMode>(I("mode"));
    s.deqFirst = B("post_deq");
    s.lf.on = B("lf_on");
    s.lf.freq = I("lf_freq");
    s.lf.amount = I("lf_amount");
    s.lf.range = I("lf_range");
    s.lf.gainDb = params_.at("lf_gain_db");
    s.lf.speed = static_cast<BandSpeed>(I("lf_speed"));
    s.lf.gSeries = B("lf_g");
    s.hf.on = B("hf_on");
    s.hf.freq = I("hf_freq");
    s.hf.bell = B("hf_bell");
    s.hf.bellFreq = I("hf_bell_freq");
    s.hf.amount = I("hf_amount");
    s.hf.range = I("hf_range");
    s.hf.gainDb = params_.at("hf_gain_db");
    s.hf.speed = static_cast<BandSpeed>(I("hf_speed"));
    s.gainMatch = B("gain_match");
    s.peakCatch = B("peak_catch");
    s.mix = params_.at("strength") / 100.0;
    return s;
}

DetectionResult GlueEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.glue";
    if (in.frames() == 0) return r;
    r.diagnostics["loudness_lufs"] = budget::integratedLoudness(in);
    r.diagnostics["loudness_range_lu"] = budget::loudnessRange(in);
    r.diagnostics["peak_dbfs"] = peakDb(in);
    // one "glue-bus" item for the whole song: an enhancement on request, never a defect
    for (int c = 0; c < in.channels(); ++c) {
        DetectedEvent e;
        e.channel = c;
        e.start = 0;
        e.length = in.frames();
        e.kind = "glue-bus";
        e.confidence = 1.0;
        r.events.push_back(e);
    }
    return r;
}

std::expected<ProcessReport, std::string> GlueEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                              AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    bool ok = false;
    for (const auto& e : approved.events) ok |= e.kind == "glue-bus";
    if (!ok) { rep.notes.push_back("not approved: output is bit-identical to input"); return rep; }
    GlueStats st;
    out = compress(in, settings(), &st);
    for (int c = 0; c < in.channels(); ++c)
        for (std::size_t i = 0; i < in.frames(); ++i) rep.samplesModified += out.channel(c)[i] != in.channel(c)[i] ? 1 : 0;
    rep.eventsRepaired = static_cast<std::uint64_t>(in.channels());
    char buf[400];
    std::snprintf(buf, sizeof buf,
                  "threshold %.1f dBFS (dial %+.1f dB), reduction: loud half %.2f dB, mean %.2f dB, deepest %.1f dB; D-EQ LF %+.2f / HF %+.2f dB; "
                  "loudness %.2f -> %.2f LUFS (match %+.2f dB, peak catch %.2f dB); peak %.2f -> %.2f dBFS",
                  st.thresholdDbfs, st.thresholdDialDb, st.loudGrDb, st.meanGrDb, st.maxGrDb, st.lfDeqMeanDb, st.hfDeqMeanDb, st.inLufs, st.outLufs, st.makeupDb, st.caughtDb, st.inPeakDb, st.outPeakDb);
    rep.notes.emplace_back(buf);
    return rep;
}

} // namespace cw::glue
