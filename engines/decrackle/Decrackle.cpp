#include "engines/decrackle/Decrackle.h"

#include "core/numerics/AutoRegressive.h"
#include "core/numerics/Linalg.h"
#include "engines/declick/ArInterpolators.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace cw::decrackle {

namespace {

constexpr std::size_t kSub = 32; // granularity of the local median scale

// Linear interpolation across masked runs of v[0, n) (used only as a starting point for model fitting).
void fillLinear(std::vector<double>& v, const unsigned char* mask, std::size_t n) {
    std::size_t i = 0;
    while (i < n) {
        if (!mask[i]) { ++i; continue; }
        const std::size_t s = i;
        while (i < n && mask[i]) ++i;
        const double a = s > 0 ? v[s - 1] : (i < n ? v[i] : 0.0);
        const double b = i < n ? v[i] : a;
        const double span = static_cast<double>(i - s + 1);
        for (std::size_t k = s; k < i; ++k) v[k] = a + (b - a) * static_cast<double>(k - s + 1) / span;
    }
}

// AR fit on x[w0,w1) with the masked samples replaced by a smooth estimate. Dense crackle leaves no clean run
// longer than the model order, so excluding samples (as the click detector does) would starve the fit.
std::vector<double> fitArFilled(const std::vector<double>& v, std::size_t p) {
    auto m = ar::burg(std::span<const double>(v.data(), v.size()), p);
    if (!m.ok) return {};
    return m.a;
}

// Local robust scale of |e| on [from, to), per kSub block: 1.4826 x the LARGER of the median |e| just before and
// just after the block (each over span/2 samples, a guard of 'guard' samples away). Medians ignore crackle, and taking
// the louder side means the onset of a pluck or a hit is judged against its own loud side, so it is not flagged.
void localSigma(const std::vector<double>& e, std::size_t from, std::size_t to, std::size_t span, std::size_t guard,
                std::vector<double>& out) {
    out.assign(e.size(), 0.0);
    std::vector<double> tmp;
    auto med = [&](std::size_t lo, std::size_t hi) {
        lo = std::max(lo, from);
        hi = std::min(hi, to);
        if (hi <= lo + 8) return 0.0;
        tmp.clear();
        for (std::size_t i = lo; i < hi; ++i) tmp.push_back(std::fabs(e[i]));
        auto mid = tmp.begin() + static_cast<std::ptrdiff_t>(tmp.size() / 2);
        std::nth_element(tmp.begin(), mid, tmp.end());
        return 1.4826 * *mid;
    };
    const std::size_t half = span / 2;
    for (std::size_t s = from; s < to; s += kSub) {
        const std::size_t sEnd = std::min(to, s + kSub);
        const std::size_t lhi = s > guard ? s - guard : 0, llo = lhi > half ? lhi - half : 0;
        const std::size_t rlo = sEnd + guard, rhi = rlo + half;
        const double centre = med(s > half / 2 ? s - half / 2 : 0, sEnd + half / 2);
        const double sg = std::max({centre, med(llo, lhi), med(rlo, rhi)});
        for (std::size_t i = s; i < sEnd; ++i) out[i] = sg;
    }
}

// Raises scale[i] to 1.2533 x the larger mean |e| just before / just after sample i (guard p/2 + 4, width 2p).
// Samples already marked as crackle are left out of the means, so one crackle does not hide its neighbours,
// while a pluck or hit onset (never marked) keeps protecting itself.
void sideMean(const std::vector<double>& e, const std::vector<unsigned char>& marked, std::size_t p, std::vector<double>& scale) {
    const std::size_t n = e.size(), guard = p / 2 + 4, width = std::max<std::size_t>(2 * p, 64);
    std::vector<double> pre(n + 1, 0.0);
    std::vector<std::size_t> cnt(n + 1, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const bool use = !marked[i];
        pre[i + 1] = pre[i] + (use ? std::fabs(e[i]) : 0.0);
        cnt[i + 1] = cnt[i] + (use ? 1 : 0);
    }
    auto mean = [&](std::size_t lo, std::size_t hi) {
        const std::size_t c = cnt[hi] - cnt[lo];
        return c ? (pre[hi] - pre[lo]) / static_cast<double>(c) : 0.0;
    };
    for (std::size_t i = 0; i < n; ++i) {
        double left = 0.0, right = 0.0;
        if (i > guard) {
            const std::size_t hi = i - guard, lo = hi > width ? hi - width : 0;
            if (hi > lo) left = mean(lo, hi);
        }
        if (i + guard + 1 < n) {
            const std::size_t lo = i + guard + 1, hi = std::min(n, lo + width);
            if (hi > lo) right = mean(lo, hi);
        }
        scale[i] = std::max({scale[i], 1.2533 * std::max(left, right), 1e-7});
    }
}

} // namespace

bool jointLsar(std::vector<double>& x, const std::vector<unsigned char>& mask, std::size_t w0, std::size_t w1,
               const std::vector<double>& a) {
    const std::size_t p = a.size() - 1;
    if (w1 <= w0 + 2 * p) return true;
    std::vector<std::size_t> unk;
    for (std::size_t i = w0 + p; i + p < w1; ++i)
        if (mask[i]) unk.push_back(i);
    if (unk.empty()) return true;
    const auto ra = declick::coefficientAutocorrelation(a); // ra[d], d = 0..p
    const std::size_t m = unk.size();
    la::Matrix R(m);
    std::vector<double> b(m, 0.0);
    for (std::size_t r = 0; r < m; ++r) {
        const std::size_t i = unk[r];
        for (std::size_t c = 0; c < m; ++c) {
            const std::size_t j = unk[c];
            const std::size_t d = i > j ? i - j : j - i;
            R(r, c) = d <= p ? ra[d] : 0.0;
        }
        double acc = 0.0;
        const std::size_t lo = i - p, hi = i + p;
        for (std::size_t j = lo; j <= hi; ++j) {
            if (mask[j] && j >= w0 + p && j + p < w1) continue; // unknown
            const std::size_t d = i > j ? i - j : j - i;
            acc += ra[d] * x[j];
        }
        b[r] = -acc;
    }
    if (!la::solveSpd(std::move(R), b)) return false;
    for (std::size_t r = 0; r < m; ++r) x[unk[r]] = b[r];
    return true;
}

namespace {

// Repairs every masked sample of work[w0, w1): linear fill -> AR fit -> joint LSAR, then refit on the repaired
// window and solve again (the second model no longer sees the crackle or the crude fill).
bool repairWindow(std::vector<double>& work, const std::vector<unsigned char>& mask, std::size_t w0, std::size_t w1, std::size_t p) {
    std::vector<double> v(work.begin() + static_cast<std::ptrdiff_t>(w0), work.begin() + static_cast<std::ptrdiff_t>(w1));
    fillLinear(v, mask.data() + w0, w1 - w0);
    for (int it = 0; it < 2; ++it) {
        auto a = fitArFilled(v, p);
        if (a.empty()) return false;
        std::copy(v.begin(), v.end(), work.begin() + static_cast<std::ptrdiff_t>(w0));
        if (!jointLsar(work, mask, w0, w1, a)) return false;
        std::copy(work.begin() + static_cast<std::ptrdiff_t>(w0), work.begin() + static_cast<std::ptrdiff_t>(w1), v.begin());
    }
    return true;
}

// Marks crackle in the core [b0,b1) of one window. Returns false if the block was abstained.
bool markBlock(const std::vector<double>& x, std::size_t b0, std::size_t b1, const CrackleConfig& cfg,
               std::vector<unsigned char>& mask, std::size_t& runsOut) {
    const std::size_t N = x.size(), p = cfg.arOrder;
    const std::size_t margin = p + cfg.localSamples / 2 + cfg.maxRun;
    const std::size_t w0 = b0 >= margin ? b0 - margin : 0;
    const std::size_t w1 = std::min(N, b1 + margin);
    const std::size_t len = w1 - w0;
    if (len < 4 * p + 1) return true;
    double energy = 0.0;
    for (std::size_t i = w0; i < w1; ++i) energy += x[i] * x[i];
    if (!(energy > 1e-20 * static_cast<double>(len))) return true;

    std::vector<unsigned char> local(mask.begin() + static_cast<std::ptrdiff_t>(w0), mask.begin() + static_cast<std::ptrdiff_t>(w1));
    std::vector<double> ef(len), eb(len), sf, sb, z(len);
    std::span<const double> win(x.data() + w0, len);
    std::size_t runs = 0, rawMarked = 0;
    for (int pass = 0; pass < cfg.passes; ++pass) {
        std::vector<double> filled(win.begin(), win.end());
        fillLinear(filled, local.data(), len);
        auto model = ar::burg(std::span<const double>(filled.data(), len), p);
        if (!model.ok) return true;
        std::fill(ef.begin(), ef.end(), 0.0);
        std::fill(eb.begin(), eb.end(), 0.0);
        ar::forwardError(win, model.a, ef);
        ar::backwardError(win, model.a, eb);
        localSigma(ef, p, len, cfg.localSamples, p / 2 + 4, sf);
        localSigma(eb, 0, len - p, cfg.localSamples, p / 2 + 4, sb);
        // Two-sided MEAN scale as well (as in the click detector): the onset of a pluck or hit is loud on one side
        // only, and medians alone can miss it when the decay right after it is very predictable.
        sideMean(ef, local, p, sf);
        sideMean(eb, local, p, sb);
        for (std::size_t i = 0; i < len; ++i) {
            const bool edge = (i < p && w0 == 0) || (i + p >= len && w1 == N) || i < p || i + p >= len;
            if (edge || !(sf[i] > 0.0) || !(sb[i] > 0.0)) { z[i] = 0.0; continue; }
            z[i] = std::min(std::fabs(ef[i]) / sf[i], std::fabs(eb[i]) / sb[i]);
        }
        // group candidates inside the core
        runs = 0;
        rawMarked = 0;
        const std::size_t c0 = b0 - w0, c1 = b1 - w0;
        std::size_t i = c0;
        while (i < c1) {
            if (z[i] <= cfg.thresholdK) { ++i; continue; }
            std::size_t s = i, last = i;
            ++i;
            while (i < c1 && i <= last + 3) { if (z[i] > cfg.thresholdK) last = i; ++i; }
            // hysteresis: grow while the statistic stays above half the threshold (catches the crackle's tail)
            const double low = 0.5 * cfg.thresholdK;
            while (s > c0 && z[s - 1] > low && last - s < cfg.maxRun + 4) --s;
            while (last + 1 < c1 && z[last + 1] > low && last - s < cfg.maxRun + 4) ++last;
            i = std::max(i, last + 1);
            const std::size_t lenRun = last - s + 1;
            if (lenRun > cfg.maxRun + 4) continue; // a click or music, not crackle
            double pk = 0.0;
            for (std::size_t k = s; k <= last; ++k) pk = std::max(pk, std::fabs(win[k]));
            if (pk < cfg.minEventPeak) continue;
            rawMarked += lenRun;
            const std::size_t ms = s > cfg.padSamples ? s - cfg.padSamples : 0, me = std::min(len - 1, last + cfg.padSamples);
            for (std::size_t k = ms; k <= me; ++k) local[k] = 1;
            ++runs;
        }
    }
    // density gate on the core
    if (static_cast<double>(rawMarked) > cfg.maxDensity * static_cast<double>(b1 - b0)) return false;
    // Neighbouring crackles can merge into one long masked stretch. Interpolating long stretches is no longer
    // reliable on bright material (measured: errors larger than the crackle itself), so they are left alone.
    const std::size_t longest = cfg.maxRun + 2 * cfg.padSamples;
    std::size_t i = 0;
    while (i < len) {
        if (!local[i]) { ++i; continue; }
        const std::size_t s = i;
        while (i < len && local[i]) ++i;
        if (i - s > longest) std::fill(local.begin() + static_cast<std::ptrdiff_t>(s), local.begin() + static_cast<std::ptrdiff_t>(i), static_cast<unsigned char>(0));
    }
    for (std::size_t k = b0; k < b1; ++k) mask[k] = local[k - w0];
    runsOut += runs;
    return true;
}

} // namespace

ChannelCrackle detectCrackle(const std::vector<double>& x, const CrackleConfig& cfg) {
    ChannelCrackle r;
    r.mask.assign(x.size(), 0);
    for (std::size_t b0 = 0; b0 < x.size(); b0 += cfg.blockSamples) {
        const std::size_t b1 = std::min(x.size(), b0 + cfg.blockSamples);
        ++r.blocks;
        if (!markBlock(x, b0, b1, cfg, r.mask, r.runs)) ++r.blocksAbstained;
    }
    for (auto m : r.mask) r.samplesMarked += m;
    return r;
}

ChannelCrackle decrackleChannel(const std::vector<double>& x, const CrackleConfig& cfg, std::vector<double>& out) {
    ChannelCrackle r = detectCrackle(x, cfg);
    out = x;
    if (r.samplesMarked == 0) return r;
    const std::size_t N = x.size(), p = cfg.arOrder;
    const std::size_t margin = 4 * p;
    std::vector<double> work = x;
    for (std::size_t b0 = 0; b0 < N; b0 += cfg.blockSamples) {
        const std::size_t b1 = std::min(N, b0 + cfg.blockSamples);
        bool any = false;
        for (std::size_t i = b0; i < b1 && !any; ++i) any = r.mask[i] != 0;
        if (!any) continue;
        const std::size_t w0 = b0 >= margin ? b0 - margin : 0;
        const std::size_t w1 = std::min(N, b1 + margin);
        if (!repairWindow(work, r.mask, w0, w1, p)) continue;
        for (std::size_t i = b0; i < b1; ++i)
            if (r.mask[i]) out[i] = work[i];
        // restore the window outside the core so the next block starts from the input again
        for (std::size_t i = w0; i < w1; ++i)
            if (i < b0 || i >= b1) work[i] = x[i];
    }
    // samples that could not be estimated (window edges) keep their input value; mask reflects what changed
    for (std::size_t i = 0; i < N; ++i)
        if (r.mask[i] && out[i] == x[i]) { r.mask[i] = 0; --r.samplesMarked; }
    return r;
}

// ------------------------------------------------------------------ engine wrapper

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Correction strength", Unit::Percent, 0.0, 100.0, 0.0,
         "Weight w of the correction y = x + w(s_hat - x) on crackle samples. 0% leaves audio bit-identical."},
        {"sensitivity_k", "Detection threshold", Unit::Ratio, 3.0, 20.0, 5.0,
         "Local robust-sigma multiple the AR prediction error must exceed (higher = fewer detections)."},
        {"ar_order", "AR model order", Unit::Count, 8.0, 128.0, 48.0, "Order p of the autoregressive model."},
        {"max_run_samples", "Longest crackle", Unit::Count, 1.0, 16.0, 6.0,
         "Longer suspect runs are left to the click engine or treated as music."},
        {"max_density_pct", "Abstain above density", Unit::Percent, 0.5, 30.0, 10.0,
         "A block where more than this share of samples looks like crackle is left untouched."},
    };
}
} // namespace

DecrackleEngine::DecrackleEngine() : params_(makeSpecs()) {}

EngineCapabilities DecrackleEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.decrackle";
    c.name = "CounterWave Decrackle";
    c.version = "0.1.0";
    c.algorithm = "Iterative Burg AR(p) forward+backward prediction error with local median scaling (crackle-robust), "
                  "run-length and density gates, joint multi-gap LSAR (Janssen 1986) reconstruction";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = true;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> DecrackleEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> DecrackleEngine::setParameter(const std::string& id, double v) {
    if ((id == "ar_order" || id == "max_run_samples") && v != std::floor(v)) return std::unexpected("parameter '" + id + "' must be a whole number");
    return params_.set(id, v);
}
std::expected<double, std::string> DecrackleEngine::parameter(const std::string& id) const { return params_.get(id); }
void DecrackleEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string DecrackleEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> DecrackleEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

CrackleConfig DecrackleEngine::config() const {
    CrackleConfig c;
    c.thresholdK = params_.at("sensitivity_k");
    c.arOrder = static_cast<std::size_t>(params_.at("ar_order"));
    c.maxRun = static_cast<std::size_t>(params_.at("max_run_samples"));
    c.maxDensity = params_.at("max_density_pct") / 100.0;
    const double scale = sampleRate_ / 44100.0;
    c.blockSamples = std::max<std::size_t>(8 * c.arOrder, static_cast<std::size_t>(2048.0 * scale));
    c.localSamples = std::max<std::size_t>(256, static_cast<std::size_t>(1024.0 * scale));
    return c;
}

DetectionResult DecrackleEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.decrackle";
    const auto cfg = config();
    std::size_t marked = 0, runs = 0, abst = 0, blocks = 0;
    for (int c = 0; c < in.channels(); ++c) {
        auto d = detectCrackle(in.channel(c), cfg);
        marked += d.samplesMarked;
        runs += d.runs;
        abst += d.blocksAbstained;
        blocks += d.blocks;
        // one event per contiguous marked run
        std::size_t i = 0;
        while (i < d.mask.size()) {
            if (!d.mask[i]) { ++i; continue; }
            std::size_t s = i;
            while (i < d.mask.size() && d.mask[i]) ++i;
            DetectedEvent ev;
            ev.channel = c;
            ev.start = s;
            ev.length = i - s;
            ev.kind = "crackle";
            ev.confidence = 0.5;
            r.events.push_back(ev);
        }
    }
    // Burst protection (same rule family as the click engine). A dense burst of crackle events (>= 8, gaps <= 100 ms)
    // that mostly happens in both channels at the same instant (within 0.3 ms) is a musical transient pattern (a
    // hi-hat roll, a strum) and is reported as "protected-transient", never repaired. Found on a real Suno song on
    // 2026-12-12: the producer's clean 7.9-8.4 s roll in "FUCK YOUR INDUSTRY" fired 94 crackle events at its stroke
    // onsets, 81% of them stereo-coincident. Crackle that is independent per channel is rarely coincident (about 12%
    // by chance at 200 crackles per second), so it stays repairable.
    std::size_t protectedEvents = 0;
    if (in.channels() >= 2 && !r.events.empty()) {
        const double fs = in.sampleRate();
        const auto maxGap = static_cast<std::size_t>(0.100 * fs);
        const auto coincide = std::max<std::size_t>(1, static_cast<std::size_t>(0.0003 * fs));
        std::vector<std::size_t> idx(r.events.size());
        for (std::size_t k = 0; k < idx.size(); ++k) idx[k] = k;
        std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return r.events[a].start < r.events[b].start; });
        std::size_t i = 0;
        while (i < idx.size()) {
            std::size_t j = i + 1;
            while (j < idx.size() && r.events[idx[j]].start <= r.events[idx[j - 1]].start + r.events[idx[j - 1]].length + maxGap) ++j;
            const std::size_t n = j - i;
            if (n >= 8) {
                std::size_t paired = 0;
                for (std::size_t a = i; a < j; ++a) {
                    const auto& ea = r.events[idx[a]];
                    bool found = false;
                    for (std::size_t b = (a >= i + 16 ? a - 16 : i); b < std::min(j, a + 17) && !found; ++b) {
                        const auto& eb = r.events[idx[b]];
                        if (eb.channel == ea.channel) continue;
                        const std::size_t d = ea.start > eb.start ? ea.start - eb.start : eb.start - ea.start;
                        found = d <= coincide;
                    }
                    paired += found;
                }
                if (paired * 10 >= n * 6) {
                    for (std::size_t a = i; a < j; ++a) r.events[idx[a]].kind = "protected-transient";
                    protectedEvents += n;
                }
            }
            i = j;
        }
    }
    const double secs = in.sampleRate() > 0 ? in.durationSeconds() : 0.0;
    r.diagnostics["protected_transients"] = static_cast<double>(protectedEvents);
    r.diagnostics["crackle_events"] = static_cast<double>(r.events.size() - protectedEvents);
    r.diagnostics["crackle_per_second"] = secs > 0 ? static_cast<double>(r.events.size() - protectedEvents) / secs / std::max(1, in.channels()) : 0.0;
    r.diagnostics["samples_marked"] = static_cast<double>(marked);
    r.diagnostics["blocks_abstained"] = static_cast<double>(abst);
    r.diagnostics["blocks"] = static_cast<double>(blocks);
    (void)runs;
    return r;
}

std::expected<ProcessReport, std::string> DecrackleEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                                   AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    const auto cfg = config();
    const std::size_t p = cfg.arOrder, margin = 4 * p;
    for (int c = 0; c < in.channels(); ++c) {
        const auto& x = in.channel(c);
        std::vector<unsigned char> mask(x.size(), 0);
        std::size_t evs = 0;
        for (const auto& e : approved.events) {
            if (e.channel != c || e.kind != "crackle") continue;
            for (std::size_t k = e.start; k < std::min(x.size(), e.start + e.length); ++k) mask[k] = 1;
            ++evs;
        }
        if (!evs) continue;
        std::vector<double> work = x;
        auto& y = out.channel(c);
        for (std::size_t b0 = 0; b0 < x.size(); b0 += cfg.blockSamples) {
            const std::size_t b1 = std::min(x.size(), b0 + cfg.blockSamples);
            bool any = false;
            for (std::size_t i = b0; i < b1 && !any; ++i) any = mask[i] != 0;
            if (!any) continue;
            const std::size_t w0 = b0 >= margin ? b0 - margin : 0, w1 = std::min(x.size(), b1 + margin);
            if (!repairWindow(work, mask, w0, w1, p)) { ++rep.eventsSkipped; continue; }
            for (std::size_t i = b0; i < b1; ++i)
                if (mask[i] && work[i] != x[i]) {
                    y[i] = x[i] + w * (work[i] - x[i]);
                    ++rep.samplesModified;
                    ++rep.samplesEstimated;
                }
            for (std::size_t i = w0; i < w1; ++i)
                if (i < b0 || i >= b1) work[i] = x[i];
        }
        rep.eventsRepaired += evs;
    }
    return rep;
}

} // namespace cw::decrackle
