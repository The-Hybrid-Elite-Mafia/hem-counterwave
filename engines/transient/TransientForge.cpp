#include "engines/transient/TransientForge.h"

#include "core/numerics/Stft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <set>
#include <utility>

namespace cw::transient {

namespace {

constexpr double kEps = 1e-30;
constexpr double kPi = 3.14159265358979323846;
constexpr double kPeakWindowMs = 40.0;     // an onset is the loudest point within +-40 ms
constexpr double kBackgroundFromMs = 120.0; // background = median envelope 120..60 ms before the peak
constexpr double kBackgroundToMs = 60.0;
constexpr double kMaxRiseMs = 60.0;         // a rise is never followed back further than this
constexpr double kHitMs = 50.0;             // hit energy = peak to 50 ms after
constexpr double kEnhanceAfterMs = 5.0;     // enhancement lifts the attack up to 5 ms after the peak
constexpr double kMinPercussiveDb = -6.0;   // the percussive part must hold at least a quarter of an onset's peak
constexpr double kSameHitMs = 30.0;
constexpr double kFrontTopRatio = 0.7;      // a hit's front is a jump that ends within 1.5 dB of its peak ...
constexpr double kAttackJumpRatio = 20.0;   // ... or a jump of 13 dB in 1 ms
constexpr double kAttackTopRatio = 0.25;    //     that ends within 6 dB of its peak
constexpr double kAttackGuardMs = 0.5;     // the repair stops this much before the estimated hit start

double toDb(double r) { return 10.0 * std::log10(std::max(r, kEps)); }

// Median filter along one axis of a frames x bins magnitude field.
void medianTime(const std::vector<double>& mag, std::size_t frames, std::size_t bins, std::size_t len, std::vector<double>& out) {
    out.assign(frames * bins, 0.0);
    const std::size_t half = len / 2;
    std::vector<double> buf;
    buf.reserve(len);
    for (std::size_t k = 0; k < bins; ++k)
        for (std::size_t f = 0; f < frames; ++f) {
            buf.clear();
            const std::size_t a = f >= half ? f - half : 0, b = std::min(frames, f + half + 1);
            for (std::size_t q = a; q < b; ++q) buf.push_back(mag[q * bins + k]);
            auto mid = buf.begin() + static_cast<std::ptrdiff_t>(buf.size() / 2);
            std::nth_element(buf.begin(), mid, buf.end());
            out[f * bins + k] = *mid;
        }
}

void medianFreq(const std::vector<double>& mag, std::size_t frames, std::size_t bins, std::size_t len, std::vector<double>& out) {
    out.assign(frames * bins, 0.0);
    const std::size_t half = len / 2;
    std::vector<double> buf;
    buf.reserve(len);
    for (std::size_t f = 0; f < frames; ++f)
        for (std::size_t k = 0; k < bins; ++k) {
            buf.clear();
            const std::size_t a = k >= half ? k - half : 0, b = std::min(bins, k + half + 1);
            for (std::size_t q = a; q < b; ++q) buf.push_back(mag[f * bins + q]);
            auto mid = buf.begin() + static_cast<std::ptrdiff_t>(buf.size() / 2);
            std::nth_element(buf.begin(), mid, buf.end());
            out[f * bins + k] = *mid;
        }
}

std::vector<double> percussiveImpl(const std::vector<double>& x, double fs, const TransientConfig& cfg) {
    auto S = stft::analyze(x, fs, cfg.fftSize, cfg.hop);
    std::vector<double> mag(S.frames * S.bins);
    for (std::size_t i = 0; i < mag.size(); ++i) mag[i] = std::abs(S.X[i]);
    std::vector<double> H, P;
    medianTime(mag, S.frames, S.bins, cfg.hpssTimeFrames, H);
    medianFreq(mag, S.frames, S.bins, cfg.hpssFreqBins, P);
    for (std::size_t i = 0; i < mag.size(); ++i) {
        const double p2 = P[i] * P[i], h2 = H[i] * H[i];
        S.X[i] *= p2 + h2 > kEps ? p2 / (p2 + h2) : 0.0;
    }
    auto p = stft::synthesize(S);
    p.resize(x.size(), 0.0);
    return p;
}

// Zero-phase 2nd-order Butterworth low-pass (RBJ biquad, run forward then backward).
std::vector<double> lowpassZeroPhase(const std::vector<double>& x, double fs, double fc) {
    const double w = 2.0 * kPi * std::min(fc, 0.45 * fs) / fs;
    const double alpha = std::sin(w) / (2.0 * std::sqrt(0.5));
    const double cw = std::cos(w);
    const double a0 = 1.0 + alpha;
    const double b0 = (1.0 - cw) / 2.0 / a0, b1 = (1.0 - cw) / a0, b2 = b0;
    const double a1 = -2.0 * cw / a0, a2 = (1.0 - alpha) / a0;
    std::vector<double> y(x.size());
    auto pass = [&](const std::vector<double>& in, std::vector<double>& out, bool reverse) {
        double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
        const std::size_t n = in.size();
        for (std::size_t t = 0; t < n; ++t) {
            const std::size_t i = reverse ? n - 1 - t : t;
            const double v = b0 * in[i] + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1;
            x1 = in[i];
            y2 = y1;
            y1 = v;
            out[i] = v;
        }
    };
    std::vector<double> tmp(x.size());
    pass(x, tmp, false);
    pass(tmp, y, true);
    return y;
}

std::size_t blockLen(double fs, const TransientConfig& cfg) {
    return std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(cfg.blockMs * fs / 1000.0)));
}
std::size_t msToBlocks(double ms, const TransientConfig& cfg) {
    return static_cast<std::size_t>(std::lround(ms / cfg.blockMs));
}

void smooth3(std::vector<double>& e) {
    std::vector<double> out(e.size());
    for (std::size_t i = 0; i < e.size(); ++i) {
        double sum = e[i];
        int n = 1;
        if (i > 0) { sum += e[i - 1]; ++n; }
        if (i + 1 < e.size()) { sum += e[i + 1]; ++n; }
        out[i] = sum / n;
    }
    e = std::move(out);
}

void accumulate(std::vector<double>& e, const std::vector<double>& v, std::size_t blk) {
    for (std::size_t i = 0; i < v.size(); ++i) e[i / blk] += v[i] * v[i];
}

double median(std::vector<double>& v) {
    if (v.empty()) return 0.0;
    auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

double meanOf(const std::vector<double>& e, std::size_t a, std::size_t b) {
    double s = 0.0;
    for (std::size_t q = a; q < b; ++q) s += e[q];
    return b > a ? s / static_cast<double>(b - a) : 0.0;
}

// Going back from the peak, the rise lasts while the envelope stays above max(background + 3 dB, peak + floorDb) and
// keeps falling (going back): once the slow envelope (+-4 blocks, ~4.5 ms) climbs 3 dB above the lowest point seen so
// far, that is an earlier hit's tail. The slow envelope rides over the deep random dips of a noise-like smear.
std::size_t riseBlocks(const std::vector<double>& env, std::size_t i, double background, std::size_t maxBack, double floorDb) {
    const double thr = std::max(background * std::pow(10.0, 0.3), env[i] * std::pow(10.0, floorDb / 10.0));
    auto slow = [&](std::size_t q) {
        double s = 0.0;
        int n = 0;
        for (std::size_t k = q > 4 ? q - 4 : 0; k <= std::min(env.size() - 1, q + 4) && k <= i; ++k) { s += env[k]; ++n; }
        return s / n;
    };
    std::size_t j = i;
    double low = slow(i);
    while (j > 0 && i - (j - 1) <= maxBack && env[j - 1] > thr) {
        const double v = slow(j - 1);
        if (v > 2.0 * low) break;
        --j;
        low = std::min(low, v);
    }
    return i - j;
}

std::array<double, kBands> referenceRise(double fs, const TransientConfig& cfg) {
    const std::size_t n = static_cast<std::size_t>(fs * 0.5);
    AudioBuffer imp(1, n, fs);
    imp.channel(0)[n / 2] = 1.0;
    const auto env = measureEnvelopes(imp, cfg);
    std::array<double, kBands> r{};
    for (std::size_t b = 0; b < kBands; ++b) {
        const auto& e = env.percussive[b];
        const auto it = std::max_element(e.begin(), e.end());
        const std::size_t i = static_cast<std::size_t>(it - e.begin());
        r[b] = static_cast<double>(riseBlocks(e, i, 0.0, msToBlocks(kMaxRiseMs, cfg), -20.0)) * cfg.blockMs; // reported only
    }
    return r;
}

} // namespace

TransientConfig configForRate(double sampleRate) {
    TransientConfig c;
    std::size_t n = 1024;
    while (static_cast<double>(n) * 48000.0 / sampleRate > 1536.0 && n > 256) n /= 2;
    while (static_cast<double>(n) * 48000.0 / sampleRate < 768.0) n *= 2;
    c.fftSize = n;
    c.hop = n / 4;
    return c;
}

std::vector<double> percussivePart(const std::vector<double>& x, double sampleRate, const TransientConfig& cfg) {
    if (x.empty()) return {};
    return percussiveImpl(x, sampleRate, cfg);
}

std::array<std::vector<double>, kBands> splitBands(const std::vector<double>& x, double sampleRate, const TransientConfig& cfg) {
    std::array<std::vector<double>, kBands> out;
    std::vector<double> rest = x;
    for (std::size_t b = 0; b + 1 < kBands; ++b) {
        out[b] = lowpassZeroPhase(rest, sampleRate, cfg.crossoverHz[b]);
        for (std::size_t i = 0; i < rest.size(); ++i) rest[i] -= out[b][i];
    }
    out[kBands - 1] = std::move(rest);
    return out;
}

TransientEnvelopes measureEnvelopes(const AudioBuffer& in, const TransientConfig& cfg) {
    TransientEnvelopes e;
    e.frames = in.frames();
    e.blockLength = blockLen(in.sampleRate(), cfg);
    const std::size_t nb = (e.frames + e.blockLength - 1) / e.blockLength;
    for (auto& v : e.percussive) v.assign(nb, 0.0);
    for (auto& v : e.full) v.assign(nb, 0.0);
    if (e.frames == 0 || in.channels() < 1) return e;
    double songE = 0.0, percE = 0.0;
    for (int c = 0; c < in.channels(); ++c) {
        const auto& x = in.channel(c);
        const auto p = percussivePart(x, in.sampleRate(), cfg);
        for (std::size_t i = 0; i < x.size(); ++i) {
            songE += x[i] * x[i];
            percE += p[i] * p[i];
        }
        {
            const auto bands = splitBands(p, in.sampleRate(), cfg);
            for (std::size_t b = 0; b < kBands; ++b) accumulate(e.percussive[b], bands[b], e.blockLength);
        }
        const auto bands = splitBands(x, in.sampleRate(), cfg);
        for (std::size_t b = 0; b < kBands; ++b) accumulate(e.full[b], bands[b], e.blockLength);
    }
    const double norm = 1.0 / (static_cast<double>(e.blockLength) * static_cast<double>(in.channels()));
    for (std::size_t b = 0; b < kBands; ++b) {
        for (auto& v : e.percussive[b]) v *= norm;
        for (auto& v : e.full[b]) v *= norm;
        smooth3(e.percussive[b]);
        smooth3(e.full[b]);
    }
    e.percussiveDbReSong = songE > 0.0 ? toDb(percE / songE) : -300.0;
    return e;
}

TransientProfile analyzeTransients(const AudioBuffer& in, const TransientEnvelopes& env, const TransientConfig& cfg) {
    TransientProfile p;
    p.sampleRate = in.sampleRate();
    p.percussiveDbReSong = env.percussiveDbReSong;
    const std::size_t frames = env.frames;
    if (frames == 0) return p;
    p.referenceRiseMs = referenceRise(in.sampleRate(), cfg);
    const std::size_t blk = env.blockLength;
    const std::size_t win = msToBlocks(kPeakWindowMs, cfg), bgFrom = msToBlocks(kBackgroundFromMs, cfg),
                      bgTo = msToBlocks(kBackgroundToMs, cfg), maxBack = msToBlocks(kMaxRiseMs, cfg), hit = msToBlocks(kHitMs, cfg);
    struct Raw { std::size_t i, r; double B, hitE; };
    std::vector<Raw> raw;
    std::vector<double> bg;
    for (std::size_t b = 0; b < kBands; ++b) {
        const auto& e = env.full[b];
        const auto& pe = env.percussive[b];
        const std::size_t nb = e.size();
        if (nb < bgFrom + 2) continue;
        const double bandMax = *std::max_element(e.begin(), e.end());
        if (!(bandMax > 0.0)) continue;
        std::vector<double> rises;
        for (std::size_t i = bgTo + 1; i + 1 < nb; ++i) {
            if (!(e[i] > e[i - 1] && e[i] >= e[i + 1])) continue;
            if (e[i] < bandMax * std::pow(10.0, -cfg.rangeDb / 10.0)) continue;
            bool isMax = true;
            for (std::size_t q = i >= win ? i - win : 0; q < std::min(nb, i + win + 1) && isMax; ++q)
                if (e[q] > e[i] || (e[q] == e[i] && q < i)) isMax = false;
            if (!isMax) continue;
            bg.clear();
            for (std::size_t q = i >= bgFrom ? i - bgFrom : 0; q + bgTo <= i; ++q) bg.push_back(e[q]);
            const double B = median(bg);
            if (e[i] < B * std::pow(10.0, cfg.minPeakDb / 10.0)) continue;
            // a hit, not the start of a held note: the percussive part carries most of the peak
            if (pe[i] < e[i] * std::pow(10.0, kMinPercussiveDb / 10.0)) continue;
            const std::size_t r = riseBlocks(e, i, B, maxBack, cfg.riseFloorDb);
            Onset o;
            o.band = b;
            o.riseStart = (i - r) * blk;
            o.peak = std::min(frames - 1, i * blk + blk / 2);
            o.riseMs = static_cast<double>(r) * cfg.blockMs;
            o.fullBackground = B;
            double hitE = 0.0;
            for (std::size_t q = i; q < std::min(nb, i + hit); ++q) hitE += e[q];
            rises.push_back(o.riseMs);
            ++p.onsets[b];
            p.list.push_back(o);
            raw.push_back({i, r, B, hitE});
        }
        if (!rises.empty()) p.medianRiseMs[b] = median(rises);
    }
    // Where does the hit itself start? A smear swells gently; the hit jumps. Each onset's FRONT is the start of the
    // steepest 1 ms level step between its rise start and its peak that ends within 1.5 dB of the peak. A hit starts
    // at the earliest front of the same hit in any band (fronts within 30 ms: a kick's low band rises after its click).
    // Every band's slow part ends a guard (0.5 ms) before that, so the hit's own first samples are never touched.
    const std::size_t step = std::max<std::size_t>(1, msToBlocks(1.0, cfg));
    std::vector<std::size_t> front(p.list.size());
    for (std::size_t n = 0; n < p.list.size(); ++n) {
        const auto& e = env.full[p.list[n].band];
        const std::size_t i = raw[n].i, a = raw[n].i - raw[n].r;
        std::size_t best = i;
        double bestStep = 0.0;
        for (std::size_t q = std::max(a, step); q <= i; ++q) {
            const double r = std::max(e[q], kEps) / std::max(e[q - step], kEps);
            // The jump must reach close to the peak (a dip in the smear is not it), or be an attack beyond doubt:
            // 13 dB in 1 ms, landing within 6 dB of the peak. A noise-like hit (a snare) can peak a few ms after it
            // starts; over a light smear v1.3.1's rule alone then put the front inside the hit, and the hit's first
            // millisecond was turned down.
            if (e[q] < e[i] * kFrontTopRatio && !(r >= kAttackJumpRatio && e[q] >= e[i] * kAttackTopRatio)) continue;
            if (r > bestStep) { bestStep = r; best = q - step; }
        }
        front[n] = best * blk;
    }
    const std::size_t sameHit = static_cast<std::size_t>(std::lround(kSameHitMs * in.sampleRate() / 1000.0));
    const std::size_t guard = static_cast<std::size_t>(std::lround(kAttackGuardMs * in.sampleRate() / 1000.0));
    for (std::size_t n = 0; n < p.list.size(); ++n) {
        auto& o = p.list[n];
        std::size_t start = front[n];
        for (std::size_t m = 0; m < p.list.size(); ++m)
            if (front[m] <= front[n] && front[m] + sameHit >= front[n]) start = std::min(start, front[m]);
        o.repairEnd = std::max(o.riseStart, start > guard ? start - guard : 0);
        const auto& e = env.full[o.band];
        const std::size_t a = o.riseStart / blk, b = std::min(e.size(), o.repairEnd / blk);
        double preE = 0.0;
        for (std::size_t q = a; q < b; ++q) preE += std::max(0.0, e[q] - raw[n].B);
        o.preDbReHit = preE > 0.0 && raw[n].hitE > 0.0 ? toDb(preE / raw[n].hitE) : -300.0;
        bool growing = false;
        if (b >= a + 3) {
            // the slow part must really swell: each third louder than the one before (a decaying earlier tail is not)
            const std::size_t t = (b - a) / 3;
            const double m1 = meanOf(e, a, a + t), m2 = meanOf(e, a + t, b - t), m3 = meanOf(e, b - t, b);
            o.swellDb = toDb(std::max(m3, kEps) / std::max(m1, kEps));
            growing = m2 > m1 && m3 > m2;
        }
        {
            // How far the hit stands out in time: its first 5 ms against the 3 ms before it and the 5 ms from 30 ms on.
            const std::size_t h = std::min(e.size(), start / blk);
            const std::size_t t5 = std::min(e.size(), h + msToBlocks(5.0, cfg)), b3 = h - std::min(h, msToBlocks(3.0, cfg));
            const std::size_t f0 = std::min(e.size(), h + msToBlocks(30.0, cfg)), f1 = std::min(e.size(), h + msToBlocks(35.0, cfg));
            if (t5 > h) {
                const double top = std::max(meanOf(e, h, t5), kEps);
                if (h > b3) o.standOutDb += toDb(top / std::max(meanOf(e, b3, h), kEps));
                if (f1 > f0) o.standOutDb += toDb(top / std::max(meanOf(e, f0, f1), kEps));
            }
        }
        const double slowMs = static_cast<double>(o.repairEnd - o.riseStart) * 1000.0 / in.sampleRate();
        // A low band rises slower by nature (one cycle at its lower edge): below 200 Hz +10 ms, 200 Hz-2 kHz +5 ms.
        const double bandAllowMs = o.band == 0 ? 10.0 : (o.band == 1 ? 5.0 : 0.0);
        o.smeared = slowMs >= cfg.minSmearMs + bandAllowMs && growing && o.swellDb >= cfg.minSwellDb && o.preDbReHit >= cfg.minPreDb;
    }
    // Smear is a property of the song: in a band at least minSongShare of the onsets must read smeared, and at least
    // minSongCount of them (a handful proves nothing). If only a few do, they are what was played, and nothing in
    // that band counts.
    // And the smear is the same on every hit (the same codec window, the same generator): the energy of the slow
    // part re its hit lies within maxPreSpreadDb for the middle 80% of a band's smeared onsets. Sung consonants that
    // swell in read "smeared" one by one, but they are all different (measured on the QA voices: 10 to 13 dB apart;
    // smeared drums: under 3 dB).
    // And they are hits: a drum hit is a peak in time, it jumps out of the smear in front of it and dies away after it.
    // An S or SH is a plateau: it swells up to its own level and stays there, so there is no jump and no fall. A voice
    // whose consonants happen to swell in alike passes every rule above; this one stops it. Jump (first 5 ms re the
    // 3 ms before) plus fall (re 30-35 ms later), median of the band's smeared onsets, measured on 60 voices and 78
    // drum songs: sung consonants 0.5 to 3.8 dB, drums smeared at -12, -6 and 0 dB re the hit 8.8 dB and up.
    std::array<std::size_t, kBands> smearedOnsets{};
    std::array<std::vector<double>, kBands> pre, standOut;
    for (const auto& o : p.list)
        if (o.smeared) {
            ++smearedOnsets[o.band];
            pre[o.band].push_back(o.preDbReHit);
            standOut[o.band].push_back(o.standOutDb);
        }
    std::array<bool, kBands> sameOnEveryHit{}, areHits{};
    for (std::size_t b = 0; b < kBands; ++b) {
        auto& v = pre[b];
        if (v.empty()) continue;
        std::sort(v.begin(), v.end());
        const double lo = v[v.size() / 10], hi = v[std::min(v.size() - 1, v.size() * 9 / 10)];
        sameOnEveryHit[b] = hi - lo <= cfg.maxPreSpreadDb;
        areHits[b] = median(standOut[b]) >= cfg.minStandOutDb;
    }
    for (auto& o : p.list) {
        const std::size_t have = smearedOnsets[o.band];
        if (o.smeared && (have < cfg.minSongCount || static_cast<double>(have) < cfg.minSongShare * static_cast<double>(p.onsets[o.band]) ||
                          !sameOnEveryHit[o.band] || !areHits[o.band]))
            o.smeared = false;
        p.smeared[o.band] += o.smeared ? 1 : 0;
    }
    return p;
}

AudioBuffer forge(const AudioBuffer& in, const TransientEnvelopes& env, const TransientProfile& p, const TransientConfig& cfg,
                  double strength, double enhanceDb, const std::vector<bool>& repair, TransientStats* stats) {
    AudioBuffer out = in;
    TransientStats st;
    const std::size_t frames = in.frames();
    if (frames == 0 || env.frames != frames || repair.size() != p.list.size()) {
        if (stats) *stats = st;
        return out;
    }
    const std::size_t blk = env.blockLength;
    const std::size_t nb = (frames + blk - 1) / blk;
    const double floorDb = -std::abs(cfg.reductionDb);
    std::array<std::vector<double>, kBands> gain, lift;
    for (auto& g : gain) g.assign(nb, 1.0);
    for (auto& g : lift) g.assign(nb, 1.0);
    bool anyGain = false, anyLift = false;
    // Repair: inside the slow part, the whole band down to its background level.
    for (std::size_t n = 0; n < p.list.size(); ++n) {
        const auto& o = p.list[n];
        if (!repair[n] || !o.smeared || strength <= 0.0) continue;
        const auto& e = env.full[o.band];
        for (std::size_t q = o.riseStart / blk; q < o.repairEnd / blk && q < nb; ++q) {
            if (!(e[q] > 0.0)) continue;
            const double gDb = std::max(floorDb, std::min(0.0, 10.0 * std::log10(std::max(o.fullBackground, kEps) / e[q])));
            const double g = std::pow(10.0, strength * gDb / 20.0);
            if (g < gain[o.band][q]) { gain[o.band][q] = g; anyGain = true; }
        }
        ++st.repaired;
    }
    // Enhancement (subjective): lift every attack from the hit start to 5 ms after the peak.
    if (enhanceDb > 0.0) {
        const double up = std::pow(10.0, std::min(enhanceDb, 6.0) / 20.0);
        const std::size_t after = msToBlocks(kEnhanceAfterMs, cfg);
        for (const auto& o : p.list) {
            const std::size_t a = o.repairEnd / blk, e = std::min(nb, o.peak / blk + after + 1);
            for (std::size_t q = a; q < e; ++q)
                if (gain[o.band][q] >= 1.0) { lift[o.band][q] = up; anyLift = true; }
            st.enhanced += a < e ? 1 : 0;
        }
    }
    if (!anyGain && !anyLift) {
        if (stats) *stats = st;
        return out;
    }
    auto interp = [&](const std::vector<double>& g, std::size_t i) {
        const double pos = (static_cast<double>(i) + 0.5) / static_cast<double>(blk) - 0.5;
        const std::size_t q0 = pos <= 0.0 ? 0 : std::min(nb - 1, static_cast<std::size_t>(pos));
        const std::size_t q1 = std::min(nb - 1, q0 + 1);
        const double t = std::clamp(pos - static_cast<double>(q0), 0.0, 1.0);
        return (1.0 - t) * g[q0] + t * g[q1];
    };
    // Per channel: the repair delta and the lift delta, band by band (the bands of the whole song add back exactly).
    const std::size_t C = static_cast<std::size_t>(in.channels());
    std::vector<std::vector<float>> dRep(C), dLift(C);
    for (std::size_t c = 0; c < C; ++c) {
        dRep[c].assign(frames, 0.0f);
        if (anyLift) dLift[c].assign(frames, 0.0f);
        const auto bands = splitBands(in.channel(static_cast<int>(c)), in.sampleRate(), cfg);
        for (std::size_t b = 0; b < kBands; ++b)
            for (std::size_t i = 0; i < frames; ++i) {
                const std::size_t q = i / blk;
                const std::size_t q1 = std::min(nb - 1, q + 1), q0 = q > 0 ? q - 1 : 0;
                if (anyGain && (gain[b][q0] != 1.0 || gain[b][q] != 1.0 || gain[b][q1] != 1.0))
                    dRep[c][i] += static_cast<float>((interp(gain[b], i) - 1.0) * bands[b][i]);
                if (anyLift && (lift[b][q0] != 1.0 || lift[b][q] != 1.0 || lift[b][q1] != 1.0))
                    dLift[c][i] += static_cast<float>((interp(lift[b], i) - 1.0) * bands[b][i]);
            }
    }
    // Peak guard for the lift: per block, the largest share of the lift that keeps every channel at or under the input
    // peak; then the smallest share within +-5 ms, so the lift is scaled down smoothly instead of clipping.
    double inPeak = 0.0;
    for (int c = 0; c < in.channels(); ++c)
        for (double v : in.channel(c)) inPeak = std::max(inPeak, std::abs(v));
    std::vector<double> share;
    if (anyLift) {
        share.assign(nb, 1.0);
        for (std::size_t c = 0; c < C; ++c)
            for (std::size_t i = 0; i < frames; ++i) {
                const double l = dLift[c][i];
                if (l == 0.0) continue;
                const double base = in.channel(static_cast<int>(c))[i] + dRep[c][i];
                if (std::abs(base + l) <= inPeak) continue;
                const double room = (l > 0.0 ? inPeak - base : -inPeak - base) / l;
                share[i / blk] = std::min(share[i / blk], std::clamp(room, 0.0, 1.0));
            }
        const std::size_t r = msToBlocks(kEnhanceAfterMs, cfg);
        std::vector<double> m(nb, 1.0);
        for (std::size_t q = 0; q < nb; ++q)
            for (std::size_t k = q > r ? q - r : 0; k <= std::min(nb - 1, q + r); ++k) m[q] = std::min(m[q], share[k]);
        share = std::move(m);
    }
    double changed = 0.0, songE = 0.0;
    for (std::size_t c = 0; c < C; ++c) {
        auto& y = out.channel(static_cast<int>(c));
        const auto& x = in.channel(static_cast<int>(c));
        for (std::size_t i = 0; i < frames; ++i) {
            songE += x[i] * x[i];
            double delta = dRep[c][i];
            if (anyLift) delta += share[i / blk] * dLift[c][i];
            if (delta == 0.0) continue;
            y[i] = x[i] + delta;
            changed += delta * delta;
        }
    }
    st.changeDbReSong = songE > 0.0 && changed > 0.0 ? toDb(changed / songE) : -300.0;
    if (stats) *stats = st;
    return out;
}

// ---------------------------------------------------------------- engine

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "How far the smear before a smeared attack is pulled down"},
        {"reduction_db", "Maximum reduction", Unit::Decibels, 3.0, 30.0, 18.0, "Deepest cut on the smear"},
        {"min_smear_ms", "Smear threshold", Unit::Milliseconds, 2.0, 40.0, 5.0,
         "An attack counts as smeared when it rises this much slower than a perfect click (+10 ms below 200 Hz, +5 ms below 2 kHz)"},
        {"enhance_db", "Attack enhancement (subjective)", Unit::Decibels, 0.0, 6.0, 0.0,
         "0 = off (default). Lifts every attack; an enhancement, not a repair, never above the input peak"},
    };
}
} // namespace

TransientEngine::TransientEngine() : params_(makeSpecs()) {}

EngineCapabilities TransientEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.transient";
    c.name = "CounterWave Transient Forge";
    c.version = "0.1.0";
    c.algorithm = "Median-filter harmonic-percussive separation (Fitzgerald 2010) to find attacks, 4-band zero-phase split, "
                  "0.5 ms channel-linked envelopes, onset rise time against a perfect click through the same analysis; "
                  "the swelling pre-attack smear of the whole band pulled down to the band's background; optional "
                  "peak-limited attack lift (enhancement, off by default)";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = false;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> TransientEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> TransientEngine::setParameter(const std::string& id, double v) { return params_.set(id, v); }
std::expected<double, std::string> TransientEngine::parameter(const std::string& id) const { return params_.get(id); }
void TransientEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string TransientEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> TransientEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

TransientConfig TransientEngine::configFor(double sampleRate) const {
    auto c = configForRate(sampleRate);
    c.reductionDb = params_.at("reduction_db");
    c.minSmearMs = params_.at("min_smear_ms");
    return c;
}
TransientConfig TransientEngine::config() const { return configFor(sampleRate_); }

DetectionResult TransientEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.transient";
    if (in.frames() == 0) return r;
    const auto cfg = configFor(in.sampleRate());
    const auto env = measureEnvelopes(in, cfg);
    const auto p = analyzeTransients(in, env, cfg);
    static const char* kBandName[kBands] = {"low", "lowmid", "highmid", "high"};
    std::size_t total = 0, smeared = 0;
    for (std::size_t b = 0; b < kBands; ++b) {
        r.diagnostics[std::string("onsets_") + kBandName[b]] = static_cast<double>(p.onsets[b]);
        r.diagnostics[std::string("smeared_") + kBandName[b]] = static_cast<double>(p.smeared[b]);
        r.diagnostics[std::string("reference_rise_ms_") + kBandName[b]] = p.referenceRiseMs[b];
        r.diagnostics[std::string("median_rise_ms_") + kBandName[b]] = p.medianRiseMs[b];
        total += p.onsets[b];
        smeared += p.smeared[b];
    }
    r.diagnostics["onsets"] = static_cast<double>(total);
    r.diagnostics["smeared_onsets"] = static_cast<double>(smeared);
    r.diagnostics["percussive_db_re_song"] = p.percussiveDbReSong;
    for (const auto& o : p.list) {
        if (!o.smeared) continue;
        for (int c = 0; c < in.channels(); ++c) {
            DetectedEvent e;
            e.channel = c;
            e.start = o.riseStart;
            e.length = o.repairEnd - o.riseStart;
            e.kind = "smeared-attack";
            e.peakScore = o.riseMs;
            e.confidence = std::clamp((o.preDbReHit + 30.0) / 30.0, 0.0, 1.0);
            r.events.push_back(e);
        }
    }
    return r;
}

std::expected<ProcessReport, std::string> TransientEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                                   AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    const double enh = params_.at("enhance_db");
    if (bypassed_ || (w == 0.0 && enh == 0.0)) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    std::set<std::pair<std::size_t, std::size_t>> ok;
    for (const auto& e : approved.events) {
        if (e.kind == "smeared-attack") ok.insert({e.start, e.length});
        else ++rep.eventsSkipped;
    }
    if (ok.empty() && enh == 0.0) { rep.notes.push_back("no approved smeared attacks: output is bit-identical to input"); return rep; }
    const auto cfg = configFor(in.sampleRate());
    const auto env = measureEnvelopes(in, cfg);
    const auto p = analyzeTransients(in, env, cfg);
    std::vector<bool> repair(p.list.size(), false);
    for (std::size_t n = 0; n < p.list.size(); ++n)
        repair[n] = p.list[n].smeared && ok.count({p.list[n].riseStart, p.list[n].repairEnd - p.list[n].riseStart}) > 0;
    TransientStats st;
    out = forge(in, env, p, cfg, w, enh, repair, &st);
    for (int c = 0; c < in.channels(); ++c)
        for (std::size_t i = 0; i < in.frames(); ++i) rep.samplesModified += out.channel(c)[i] != in.channel(c)[i] ? 1 : 0;
    rep.eventsRepaired = st.repaired;
    char buf[220];
    std::snprintf(buf, sizeof buf, "%zu smeared attack(s) repaired, change %.1f dB re song", st.repaired, st.changeDbReSong);
    rep.notes.emplace_back(buf);
    if (st.enhanced > 0) {
        std::snprintf(buf, sizeof buf, "ENHANCEMENT (subjective, not a repair): %zu attack(s) lifted by up to %.1f dB, kept under the input peak",
                      st.enhanced, enh);
        rep.notes.emplace_back(buf);
    }
    return rep;
}

} // namespace cw::transient
