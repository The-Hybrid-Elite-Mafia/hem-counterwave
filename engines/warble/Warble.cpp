#include "engines/warble/Warble.h"

#include "core/numerics/Parallel.h"
#include "core/numerics/Stft.h"
#include "core/numerics/StreamingStft.h"
#include "engines/warble/HarmonicLock.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <deque>
#include <numbers>

namespace cw::warble {

namespace {
constexpr double kTwoPi = 2.0 * std::numbers::pi;
constexpr double kProvenShare = 0.67; // a locked note must wobble by a third less when it is measured again

double princarg(double p) { return p - kTwoPi * std::round(p / kTwoPi); }

double median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    const auto m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(m), v.end());
    return v[m];
}

// Local maxima that pass the prominence and floor tests, for bins 2..N/2-2.
void findPeaks(const std::vector<double>& db, const WarbleConfig& cfg, std::vector<std::size_t>& peaks, std::vector<double>& scratch) {
    peaks.clear();
    const std::size_t bins = db.size();
    double top = -400.0;
    for (std::size_t k = 2; k + 2 < bins; ++k) top = std::max(top, db[k]);
    const std::size_t H = cfg.prominenceHalfWidth;
    for (std::size_t k = 2; k + 2 < bins; ++k) {
        if (db[k] <= db[k - 1] || db[k] < db[k + 1]) continue;
        if (db[k] < top + cfg.peakFloorDb) continue;
        scratch.clear();
        const std::size_t lo = k > H ? k - H : 0, hi = std::min(bins - 1, k + H);
        for (std::size_t j = lo; j <= hi; ++j) scratch.push_back(db[j]);
        if (db[k] - median(scratch) < cfg.peakProminenceDb) continue;
        peaks.push_back(k);
    }
}
} // namespace

WarbleConfig configForRate(double sr) {
    WarbleConfig c;
    const std::size_t scale = sr <= 64000.0 ? 1 : (sr <= 128000.0 ? 2 : 4);
    c.fftSize = 2048 * scale;
    c.hop = 128 * scale;
    return c;
}

std::vector<Track> trackPartials(const std::vector<double>& x, double sr, const WarbleConfig& cfg) {
    std::vector<Track> done;
    const std::size_t n = cfg.fftSize, hop = cfg.hop, bins = n / 2 + 1;
    if (x.size() < 2 * n) return done;
    const double binHz = sr / static_cast<double>(n);
    const auto minLen = static_cast<std::size_t>(cfg.minTrackSec * sr / static_cast<double>(hop));
    std::vector<double> prevPhase(bins, 0.0);
    std::vector<Track> active;
    bool havePrev = false;
    auto retire = [&](Track& t) {
        if (t.freqHz.size() >= minLen) done.push_back(std::move(t));
    };
    // levels, phases and peaks of every frame side by side; the tracks are followed from frame to frame, in order
    struct Frame { std::vector<std::complex<double>> X; std::vector<double> db, phase, scratch; std::vector<std::size_t> peaks; };
    const stft::FrameSource source(x, n, hop);
    par::inOrder<Frame>(source.frames(), [&](std::size_t f, Frame& o) {
        source.load(f, o.X);
        o.db.resize(bins);
        o.phase.resize(bins);
        for (std::size_t k = 0; k < bins; ++k) {
            o.db[k] = 10.0 * std::log10(std::norm(o.X[k]) + 1e-30);
            o.phase[k] = std::arg(o.X[k]);
        }
        findPeaks(o.db, cfg, o.peaks, o.scratch);
    }, [&](std::size_t f, const Frame& o) {
        const auto& db = o.db;
        std::vector<Track> next;
        if (havePrev) {
            // instantaneous frequency of each peak from the phase advance
            std::vector<std::pair<double, double>> pk; // (freq, level)
            for (auto k : o.peaks) {
                const double expected = kTwoPi * static_cast<double>(k) * static_cast<double>(hop) / static_cast<double>(n);
                const double dev = princarg(o.phase[k] - prevPhase[k] - expected);
                const double fr = (static_cast<double>(k) + dev * static_cast<double>(n) / (kTwoPi * static_cast<double>(hop))) * binHz;
                pk.emplace_back(fr, db[k]);
            }
            std::sort(pk.begin(), pk.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
            std::vector<unsigned char> taken(active.size(), 0);
            for (const auto& [fr, lv] : pk) {
                std::size_t best = active.size();
                double bestD = cfg.linkBins * binHz;
                for (std::size_t i = 0; i < active.size(); ++i) {
                    if (taken[i]) continue;
                    const double d = std::fabs(active[i].freqHz.back() - fr);
                    if (d < bestD) { bestD = d; best = i; }
                }
                if (best < active.size()) {
                    taken[best] = 1;
                    active[best].freqHz.push_back(fr);
                    active[best].levelDb.push_back(lv);
                    next.push_back(std::move(active[best]));
                } else {
                    Track t;
                    t.startFrame = f;
                    t.freqHz.push_back(fr);
                    t.levelDb.push_back(lv);
                    next.push_back(std::move(t));
                }
            }
            for (std::size_t i = 0; i < active.size(); ++i)
                if (!taken[i]) retire(active[i]);
        }
        active = std::move(next);
        prevPhase = o.phase;
        havePrev = true;
    });
    for (auto& t : active) retire(t);
    std::sort(done.begin(), done.end(), [](const Track& a, const Track& b) { return a.startFrame < b.startFrame; });
    return done;
}

WarbleAnalysis analyzeWarble(const std::vector<double>& x, double sr, const WarbleConfig& cfg) {
    WarbleAnalysis out;
    const auto tracks = trackPartials(x, sr, cfg);
    out.tracks = tracks.size();
    const double frameRate = sr / static_cast<double>(cfg.hop);
    const auto minLen = static_cast<std::size_t>(cfg.minTrackSec * frameRate);
    const auto trendHalf = std::max<std::size_t>(1, static_cast<std::size_t>(0.5 * cfg.trendSec * frameRate));
    const auto segLen = static_cast<std::size_t>(cfg.segmentSec * sr);
    const std::size_t nSeg = x.empty() ? 0 : (x.size() + segLen - 1) / segLen;
    // per segment: the per-pair sum of squares and count inside it
    std::vector<std::vector<double>> segScores(nSeg);
    std::vector<double> all;
    // frame f is centred at f*hop - (N-hop) + N/2 samples
    auto frameCentre = [&](std::size_t f) {
        const double c = static_cast<double>(f * cfg.hop) - static_cast<double>(cfg.fftSize - cfg.hop) + 0.5 * static_cast<double>(cfg.fftSize);
        return static_cast<std::size_t>(std::max(0.0, c));
    };
    for (std::size_t i = 0; i < tracks.size(); ++i)
        for (std::size_t j = 0; j < tracks.size(); ++j) {
            if (i == j) continue;
            const auto& lo = tracks[i];
            const auto& hi = tracks[j];
            const std::size_t a = std::max(lo.startFrame, hi.startFrame);
            const std::size_t b = std::min(lo.startFrame + lo.freqHz.size(), hi.startFrame + hi.freqHz.size());
            if (b <= a || b - a < minLen) continue;
            double r = 0.0;
            for (std::size_t f = a; f < b; ++f) r += hi.freqHz[f - hi.startFrame] / lo.freqHz[f - lo.startFrame];
            r /= static_cast<double>(b - a);
            const double nh = std::round(r);
            if (nh < 2.0 || nh > cfg.maxHarmonic || std::fabs(r - nh) > cfg.ratioTol * nh) continue;
            std::vector<double> d(b - a);
            bool ok = true;
            for (std::size_t f = a; f < b; ++f) {
                const double fl = lo.freqHz[f - lo.startFrame], fh = hi.freqHz[f - hi.startFrame];
                if (!(fl > 0.0 && fh > 0.0)) { ok = false; break; }
                d[f - a] = 1200.0 * std::log2(fh / (nh * fl));
            }
            if (!ok) continue;
            // detrend with a centred moving average (prefix sums)
            std::vector<double> cum(d.size() + 1, 0.0);
            for (std::size_t t = 0; t < d.size(); ++t) cum[t + 1] = cum[t] + d[t];
            std::vector<double> e(d.size());
            for (std::size_t t = 0; t < d.size(); ++t) {
                const std::size_t l = t > trendHalf ? t - trendHalf : 0, u = std::min(d.size(), t + trendHalf + 1);
                e[t] = d[t] - (cum[u] - cum[l]) / static_cast<double>(u - l);
            }
            // remove the part of the difference that follows the note's own pitch motion (slope and its square): window
            // bias of fast vibrato, not independent jitter. Least squares on the two regressors, both detrended alike.
            {
                std::vector<double> m(d.size()), r1(d.size()), r2(d.size());
                for (std::size_t f = a; f < b; ++f) m[f - a] = 1200.0 * std::log2(lo.freqHz[f - lo.startFrame]);
                for (std::size_t t = 0; t < d.size(); ++t) {
                    const std::size_t l = t > 0 ? t - 1 : 0, u = std::min(d.size() - 1, t + 1);
                    r1[t] = (m[u] - m[l]) / static_cast<double>(std::max<std::size_t>(1, u - l));
                    r2[t] = r1[t] * r1[t];
                }
                auto detrend = [&](std::vector<double>& v) {
                    std::vector<double> c(v.size() + 1, 0.0);
                    for (std::size_t t = 0; t < v.size(); ++t) c[t + 1] = c[t] + v[t];
                    std::vector<double> o(v.size());
                    for (std::size_t t = 0; t < v.size(); ++t) {
                        const std::size_t l = t > trendHalf ? t - trendHalf : 0, u = std::min(v.size(), t + trendHalf + 1);
                        o[t] = v[t] - (c[u] - c[l]) / static_cast<double>(u - l);
                    }
                    v = std::move(o);
                };
                detrend(r1);
                detrend(r2);
                double a11 = 0, a12 = 0, a22 = 0, b1 = 0, b2 = 0;
                for (std::size_t t = 0; t < e.size(); ++t) {
                    a11 += r1[t] * r1[t]; a12 += r1[t] * r2[t]; a22 += r2[t] * r2[t]; b1 += r1[t] * e[t]; b2 += r2[t] * e[t];
                }
                const double det = a11 * a22 - a12 * a12;
                if (det > 1e-12 * std::max(1e-30, a11 * a22)) {
                    const double c1 = (b1 * a22 - b2 * a12) / det, c2 = (b2 * a11 - b1 * a12) / det;
                    for (std::size_t t = 0; t < e.size(); ++t) e[t] -= c1 * r1[t] + c2 * r2[t];
                }
            }
            // whole-pair score and per-segment scores
            double ss = 0.0;
            for (double v : e) ss += v * v;
            all.push_back(std::sqrt(ss / static_cast<double>(e.size()) / 2.0));
            ++out.pairs;
            std::vector<double> sSum(nSeg, 0.0);
            std::vector<std::size_t> sCnt(nSeg, 0);
            for (std::size_t t = 0; t < e.size(); ++t) {
                const std::size_t s = std::min(nSeg - 1, frameCentre(a + t) / segLen);
                sSum[s] += e[t] * e[t];
                ++sCnt[s];
            }
            for (std::size_t s = 0; s < nSeg; ++s)
                if (sCnt[s] >= minLen) segScores[s].push_back(std::sqrt(sSum[s] / static_cast<double>(sCnt[s]) / 2.0));
        }
    out.medianCents = median(all);
    for (std::size_t s = 0; s < nSeg; ++s) {
        SegmentScore sc;
        sc.start = s * segLen;
        sc.length = std::min(segLen, x.size() - sc.start);
        sc.pairs = segScores[s].size();
        sc.scoreCents = median(segScores[s]);
        out.segments.push_back(sc);
    }
    return out;
}

std::vector<double> smoothRegion(const std::vector<double>& x, double sr, std::size_t start, std::size_t length, double strength,
                                 const WarbleConfig& cfg) {
    std::vector<double> out = x;
    if (length == 0 || start >= x.size()) return out;
    length = std::min(length, x.size() - start);
    const std::size_t n = cfg.fftSize, hop = cfg.hop, bins = n / 2 + 1;
    const auto pad = static_cast<std::size_t>(2 * n);
    const std::size_t c0 = start > pad ? start - pad : 0, c1 = std::min(x.size(), start + length + pad);
    const std::vector<double> chunk(x.begin() + static_cast<std::ptrdiff_t>(c0), x.begin() + static_cast<std::ptrdiff_t>(c1));
    const std::size_t len = chunk.size();
    const auto w = stft::hannPeriodic(n);
    const stft::FftPlan plan(n);
    const std::size_t R = cfg.smoothFrames;
    const std::size_t frames = stft::frameCount(len, n, hop);

    struct Frame {
        std::vector<double> mag, phase, inst; // inst: phase advance per hop (radians), unwrapped about the bin centre
        double energy = 0.0;
    };
    std::deque<Frame> ring; // frames t-R .. t+R
    std::vector<double> acc(len, 0.0), wsum(len, 0.0), outPhase(bins, 0.0), prevPhase(bins, 0.0), drift(bins, 0.0);
    const double leak = std::exp(-static_cast<double>(hop) / (0.05 * sr)); // 50 ms phase-drift leak per hop
    std::vector<double> magS(bins), instS(bins), dbS(bins), scratch;
    std::vector<std::size_t> peaks;
    std::vector<std::complex<double>> buf(n);
    std::size_t emitted = 0;
    bool firstOut = true;

    auto analyse = [&](std::size_t f) {
        const std::ptrdiff_t s = static_cast<std::ptrdiff_t>(f * hop) - static_cast<std::ptrdiff_t>(n - hop);
        for (std::size_t i = 0; i < n; ++i) {
            const std::ptrdiff_t j = s + static_cast<std::ptrdiff_t>(i);
            buf[i] = (j >= 0 && j < static_cast<std::ptrdiff_t>(len)) ? std::complex<double>(chunk[static_cast<std::size_t>(j)] * w[i], 0.0) : 0.0;
        }
        plan.forward(buf);
        Frame fr;
        fr.mag.resize(bins);
        fr.phase.resize(bins);
        fr.inst.resize(bins);
        for (std::size_t k = 0; k < bins; ++k) {
            fr.mag[k] = std::abs(buf[k]);
            fr.phase[k] = std::arg(buf[k]);
            const double expected = kTwoPi * static_cast<double>(k) * static_cast<double>(hop) / static_cast<double>(n);
            fr.inst[k] = expected + princarg(fr.phase[k] - prevPhase[k] - expected);
            prevPhase[k] = fr.phase[k];
            fr.energy += fr.mag[k] * fr.mag[k];
        }
        return fr;
    };
    auto synth = [&](std::size_t t, const Frame& cur, std::size_t idx) {
        // smoothing over the ring (onsets: a frame 4x (6 dB) louder than the mean of the R frames before it stops the smoothing)
        double before = 0.0;
        std::size_t nb = 0;
        for (std::size_t i = 0; i < idx; ++i) { before += ring[i].energy; ++nb; }
        const bool onset = nb > 0 && cur.energy > 4.0 * before / static_cast<double>(nb);
        const double s = onset ? 0.0 : strength;
        for (std::size_t k = 0; k < bins; ++k) {
            double m = 0.0, wi = 0.0, iw = 0.0;
            for (const auto& fr : ring) {
                m += fr.mag[k];
                wi += fr.mag[k] * fr.inst[k];
                iw += fr.mag[k];
            }
            m /= static_cast<double>(ring.size());
            const double inst = iw > 0.0 ? wi / iw : cur.inst[k];
            magS[k] = cur.mag[k] + s * (m - cur.mag[k]);
            instS[k] = cur.inst[k] + s * (inst - cur.inst[k]);
            dbS[k] = 20.0 * std::log10(magS[k] + 1e-30);
        }
        if (firstOut) {
            for (std::size_t k = 0; k < bins; ++k) outPhase[k] = cur.phase[k];
            std::fill(drift.begin(), drift.end(), 0.0);
            firstOut = false;
        } else {
            // v1.3.1: the output phase is the ORIGINAL phase plus a drift that integrates the frequency correction
            // (instS - inst) and leaks back to zero with a 50 ms time constant. A free-running accumulation (as before)
            // let the phase random-walk away from the input during a long segment: the output slid off the original
            // by whole samples and the change measured as decorrelation, not repair. The leak only re-admits phase
            // motion slower than ~3 Hz, which the warble measure detrends anyway; the fast jitter is still removed.
            // Peaks carry their own drift; other bins keep their phase offset to the nearest peak (identity locking).
            WarbleConfig pc = cfg;
            pc.peakProminenceDb = 0.0;
            pc.peakFloorDb = -400.0;
            findPeaks(dbS, pc, peaks, scratch);
            std::vector<double> nd(bins);
            for (std::size_t k = 0; k < bins; ++k) nd[k] = leak * drift[k] + (instS[k] - cur.inst[k]);
            if (!peaks.empty()) {
                std::size_t p = 0;
                for (std::size_t k = 0; k < bins; ++k) {
                    auto dist = [k](std::size_t q) { return q > k ? q - k : k - q; };
                    while (p + 1 < peaks.size() && dist(peaks[p + 1]) <= dist(peaks[p])) ++p;
                    const std::size_t pk = peaks[p];
                    if (k != pk) nd[k] = leak * drift[pk] + (instS[pk] - cur.inst[pk]);
                }
            }
            drift = std::move(nd);
            for (std::size_t k = 0; k < bins; ++k) outPhase[k] = cur.phase[k] + drift[k];
        }
        for (std::size_t k = 0; k < bins; ++k) buf[k] = std::polar(magS[k], outPhase[k]);
        buf[0] = {buf[0].real(), 0.0};
        buf[n / 2] = {buf[n / 2].real(), 0.0};
        for (std::size_t k = 1; k < n / 2; ++k) buf[n - k] = std::conj(buf[k]);
        plan.inverse(buf);
        const std::ptrdiff_t st = static_cast<std::ptrdiff_t>(t * hop) - static_cast<std::ptrdiff_t>(n - hop);
        for (std::size_t i = 0; i < n; ++i) {
            const std::ptrdiff_t j = st + static_cast<std::ptrdiff_t>(i);
            if (j < 0 || j >= static_cast<std::ptrdiff_t>(len)) continue;
            acc[static_cast<std::size_t>(j)] += buf[i].real() * w[i];
            wsum[static_cast<std::size_t>(j)] += w[i] * w[i];
        }
    };
    // the ring holds frames [t-R, t+R]; at the edges it is shorter
    for (std::size_t f = 0; f < frames + R; ++f) {
        if (f < frames) ring.push_back(analyse(f));
        if (f >= R && emitted < frames) {
            const std::size_t t = emitted;
            const std::size_t first = t > R ? t - R : 0;
            synth(t, ring[t - first], t - first);
            ++emitted;
            if (t >= R) ring.pop_front();
        }
    }
    std::vector<double> y(len);
    for (std::size_t i = 0; i < len; ++i) y[i] = wsum[i] > 0.0 ? acc[i] / wsum[i] : 0.0;
    // crossfade into the region and out of it over 20 ms
    const auto ramp = std::max<std::size_t>(1, static_cast<std::size_t>(0.02 * sr));
    for (std::size_t i = start; i < start + length; ++i) {
        double m = 1.0;
        if (i - start < ramp) m = static_cast<double>(i - start + 1) / static_cast<double>(ramp);
        if (start + length - i <= ramp) m = std::min(m, static_cast<double>(start + length - i) / static_cast<double>(ramp + 1));
        out[i] = x[i] + m * (y[i - c0] - x[i]);
    }
    return out;
}

// ---------------------------------------------------------------- engine

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Strength", Unit::Percent, 0.0, 100.0, 0.0, "How far magnitudes and frequencies are smoothed in warble segments"},
        {"threshold_cents", "Threshold", Unit::Ratio, 0.5, 20.0, 1.5, "Independent harmonic jitter (cents) that marks a segment as warble"},
    };
}
} // namespace

WarbleEngine::WarbleEngine() : params_(makeSpecs()) {}

EngineCapabilities WarbleEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.warble";
    c.name = "CounterWave Harmonic Integrity";
    c.version = "0.1.0";
    c.algorithm = "Held notes: pitch line by harmonic summation, every harmonic turned to 0 Hz along it, its own wobble taken out "
                  "(harmonic lock). Elsewhere: independent jitter between tracked harmonics of one note (vibrato cancels), "
                  "phase-vocoder magnitude/frequency smoothing with identity phase locking";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = false;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> WarbleEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> WarbleEngine::setParameter(const std::string& id, double v) { return params_.set(id, v); }
std::expected<double, std::string> WarbleEngine::parameter(const std::string& id) const { return params_.get(id); }
void WarbleEngine::reset() { params_.resetToNeutral(); bypassed_ = true; }
std::string WarbleEngine::serialize() const { return params_.serialize(); }
std::expected<void, std::string> WarbleEngine::deserialize(const std::string& s) { return params_.deserialize(s); }

WarbleConfig WarbleEngine::config() const {
    auto c = configForRate(sampleRate_);
    c.thresholdCents = params_.at("threshold_cents");
    return c;
}

namespace {
// (L + R) / 2 of a stereo song when it is louder than (L - R) / 2; empty otherwise.
std::vector<double> middleOf(const AudioBuffer& x) {
    if (x.channels() != 2) return {};
    std::vector<double> m(x.frames());
    double em = 0.0, es = 0.0;
    for (std::size_t i = 0; i < m.size(); ++i) {
        const double l = x.channel(0)[i], r = x.channel(1)[i];
        m[i] = 0.5 * (l + r);
        em += m[i] * m[i];
        es += 0.25 * (l - r) * (l - r);
    }
    if (!(em > es)) m.clear();
    return m;
}
bool sameNote(const DetectedEvent& a, const DetectedEvent& b) { return a.start == b.start && a.length == b.length && a.pitchHz == b.pitchHz; }
} // namespace

DetectionResult WarbleEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    DetectionResult r;
    r.engineId = "cw.warble";
    const auto cfg = config();
    LockConfig lock;
    lock.thresholdCents = cfg.thresholdCents;
    // A stereo song whose sides are quieter than its middle: its notes are looked for once, in the middle, and count for
    // both channels (process() then turns them together). Otherwise every channel is looked at on its own.
    const auto mid = middleOf(in);
    const std::size_t C = static_cast<std::size_t>(in.channels());
    std::vector<std::vector<LockedNote>> notes(mid.empty() ? C : 1);
    std::vector<WarbleAnalysis> apart(C);
    par::forEach(notes.size() + C, [&](std::size_t k) { // side by side; put together below, channel by channel
        if (k < C) apart[k] = analyzeWarble(in.channel(static_cast<int>(k)), in.sampleRate(), cfg);
        else notes[k - C] = findNotes(mid.empty() ? in.channel(static_cast<int>(k - C)) : mid, in.sampleRate(), lock);
    });
    for (int c = 0; c < in.channels(); ++c) {
        // Warbled notes first; the segments then cover what lies outside them.
        std::vector<std::pair<std::size_t, std::size_t>> locked;
        double worst = 0.0;
        for (const auto& n : notes[mid.empty() ? static_cast<std::size_t>(c) : 0]) {
            if (!isWarbled(n, lock)) continue;
            DetectedEvent ev;
            ev.channel = c;
            ev.start = n.start;
            ev.length = n.length;
            ev.kind = "warble";
            ev.peakScore = n.wobbleCents;
            ev.confidence = std::clamp(0.5 + (n.wobbleCents - lock.thresholdCents) / (2.0 * lock.thresholdCents), 0.0, 1.0);
            ev.pitchHz = n.f0;
            worst = std::max(worst, n.wobbleCents);
            locked.emplace_back(ev.start, ev.start + ev.length);
            r.events.push_back(std::move(ev));
        }
        r.diagnostics["warbled_notes_ch" + std::to_string(c)] = static_cast<double>(locked.size());
        r.diagnostics["worst_note_wobble_cents_ch" + std::to_string(c)] = worst;
        const auto& a = apart[static_cast<std::size_t>(c)];
        const std::string ch = std::to_string(c);
        r.diagnostics["partial_tracks_ch" + ch] = static_cast<double>(a.tracks);
        r.diagnostics["harmonic_pairs_ch" + ch] = static_cast<double>(a.pairs);
        r.diagnostics["median_independent_jitter_cents_ch" + ch] = a.medianCents;
        std::size_t flagged = 0;
        for (const auto& s : a.segments) {
            if (s.pairs < cfg.minPairs || s.scoreCents < cfg.thresholdCents) continue;
            // what the warbled notes leave of the segment (notes are in time order and never overlap)
            std::size_t at = s.start;
            const std::size_t end = s.start + s.length;
            const auto keep = [&](std::size_t from, std::size_t to) {
                const bool whole = from == s.start && to == end;
                if (to <= from || (!whole && static_cast<double>(to - from) < cfg.minTrackSec * in.sampleRate())) return;
                // merge with the previous event when contiguous
                if (!r.events.empty() && r.events.back().pitchHz.empty() && r.events.back().channel == c && r.events.back().start + r.events.back().length == from) {
                    r.events.back().length += to - from;
                    r.events.back().peakScore = std::max(r.events.back().peakScore, s.scoreCents);
                    return;
                }
                DetectedEvent ev;
                ev.channel = c;
                ev.start = from;
                ev.length = to - from;
                ev.kind = "warble";
                ev.peakScore = s.scoreCents;
                ev.confidence = std::clamp(0.5 + (s.scoreCents - cfg.thresholdCents) / (2.0 * cfg.thresholdCents), 0.0, 1.0);
                r.events.push_back(ev);
            };
            for (const auto& [from, to] : locked) {
                if (to <= at || from >= end) continue;
                keep(at, from);
                at = std::max(at, to);
            }
            keep(at, end);
            ++flagged;
        }
        r.diagnostics["warble_seconds_ch" + ch] = static_cast<double>(flagged) * cfg.segmentSec;
    }
    return r;
}

std::expected<ProcessReport, std::string> WarbleEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                                AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    out = in;
    ProcessReport rep;
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) { rep.notes.push_back("bypassed: output is bit-identical to input"); return rep; }
    const auto cfg = config();
    LockConfig lock;
    lock.thresholdCents = cfg.thresholdCents;
    std::size_t notes = 0, unproven = 0;
    std::vector<unsigned char> done(approved.events.size(), 0);
    for (std::size_t k = 0; k < approved.events.size(); ++k) { // warbled notes: every change is made from the input
        const auto& e = approved.events[k];
        if (done[k] || e.kind != "warble" || e.pitchHz.empty() || e.channel < 0 || e.channel >= in.channels()) continue;
        std::vector<int> channels{e.channel};
        for (std::size_t j = k + 1; j < approved.events.size(); ++j) {
            const auto& o = approved.events[j];
            if (o.kind != "warble" || o.channel < 0 || o.channel >= in.channels() || !sameNote(e, o)) continue;
            if (std::find(channels.begin(), channels.end(), o.channel) != channels.end()) continue;
            channels.push_back(o.channel);
            done[j] = 1;
        }
        LockedNote n;
        n.start = e.start;
        n.length = e.length;
        n.f0 = e.pitchHz;
        n.wobbleCents = e.peakScore;
        if (n.start + n.length > in.frames()) { rep.eventsSkipped += channels.size(); continue; }
        std::vector<const std::vector<double>*> x;
        for (int c : channels) x.push_back(&in.channel(c));
        const auto full = lockChannels(x, in.sampleRate(), n, lock);
        // proof: the note is measured again after the repair, where it was found
        std::vector<double> was(in.frames(), 0.0);
        for (const auto* c : x)
            for (std::size_t i = 0; i < was.size(); ++i) was[i] += (*c)[i] / static_cast<double>(x.size());
        auto now = was;
        for (const auto& c : full)
            for (std::size_t i = 0; i < c.size(); ++i) now[n.start + i] += c[i] / static_cast<double>(x.size());
        const auto a = measured(was, in.sampleRate(), n, lock), b = measured(now, in.sampleRate(), n, lock);
        if (b.harmonicsMeasured < lock.minHarmonics || b.wobbleCents > kProvenShare * a.wobbleCents) {
            unproven += channels.size();
            rep.eventsSkipped += channels.size();
            continue;
        }
        const auto change = w < 1.0 ? lockChannels(x, in.sampleRate(), n, lock, w) : full;
        for (std::size_t c = 0; c < channels.size(); ++c) {
            auto& o = out.channel(channels[c]);
            for (std::size_t i = 0; i < n.length; ++i) {
                const double v = (*x[c])[n.start + i] + change[c][i];
                if (v != o[n.start + i]) { o[n.start + i] = v; ++rep.samplesModified; }
            }
        }
        notes += channels.size();
        rep.eventsRepaired += channels.size();
    }
    for (const auto& e : approved.events) {
        if (!e.pitchHz.empty() && e.kind == "warble" && e.channel >= 0 && e.channel < in.channels()) continue; // done above
        if (e.kind != "warble" || e.channel < 0 || e.channel >= in.channels()) { ++rep.eventsSkipped; continue; }
        auto& o = out.channel(e.channel);
        const auto y = smoothRegion(o, in.sampleRate(), e.start, e.length, w, cfg);
        for (std::size_t i = 0; i < o.size(); ++i)
            if (y[i] != o[i]) { o[i] = y[i]; ++rep.samplesModified; }
        ++rep.eventsRepaired;
    }
    char buf[160];
    std::snprintf(buf, sizeof buf, "%llu warble segments smoothed", static_cast<unsigned long long>(rep.eventsRepaired - notes));
    rep.notes.emplace_back(buf);
    std::snprintf(buf, sizeof buf, "%zu warbled notes: harmonics locked to the note's own pitch; %zu left alone (measured again, they were no better)", notes, unproven);
    rep.notes.emplace_back(buf);
    return rep;
}

} // namespace cw::warble
