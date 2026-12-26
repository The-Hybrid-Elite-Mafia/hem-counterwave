#include "engines/clean/CleanStages.h"

#include "core/numerics/Parallel.h"
#include "engines/clean/HazeFloor.h"
#include "engines/declick/ArInterpolators.h"

#include <algorithm>
#include <limits>
#include <cmath>
#include <numbers>

namespace cw::clean {

namespace {
constexpr double kEps = 1e-12;

double dbToLin(double db) { return std::pow(10.0, db / 20.0); }
double linToDb(double g) { return 20.0 * std::log10(std::max(g, 1e-12)); }

double median(std::vector<double>& v) {
    if (v.empty()) return 0.0;
    auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

double percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0.0;
    const std::size_t i = std::min(v.size() - 1, static_cast<std::size_t>(p * static_cast<double>(v.size() - 1)));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(i), v.end());
    return v[i];
}

std::size_t hzToBin(double hz, double fs, std::size_t n, std::size_t bins) {
    return std::min(bins - 1, static_cast<std::size_t>(std::lround(hz * static_cast<double>(n) / fs)));
}

// Raised-cosine ramp: 0 at <= a, 1 at >= b.
double ramp(double f, double a, double b) {
    if (f <= a) return 0.0;
    if (f >= b) return 1.0;
    return 0.5 - 0.5 * std::cos(std::numbers::pi * (f - a) / (b - a));
}

// 3x3 box smoothing of a gain field (in dB), keeps gains <= 1 and never below the raw gain.
void smoothGains(Field& g) {
    Field out(g.frames, g.bins, 1.0);
    for (std::size_t f = 0; f < g.frames; ++f)
        for (std::size_t k = 0; k < g.bins; ++k) {
            double s = 0.0;
            int n = 0;
            for (int df = -1; df <= 1; ++df)
                for (int dk = -1; dk <= 1; ++dk) {
                    const long ff = static_cast<long>(f) + df, kk = static_cast<long>(k) + dk;
                    if (ff < 0 || kk < 0 || ff >= static_cast<long>(g.frames) || kk >= static_cast<long>(g.bins)) continue;
                    s += linToDb(g.at(static_cast<std::size_t>(ff), static_cast<std::size_t>(kk)));
                    ++n;
                }
            // Never cut more than the raw decision for this bin: smoothing may only soften cuts, so bins a stage
            // deliberately protected (attacks, percussive bins) stay untouched.
            out.at(f, k) = std::min(1.0, std::max(g.at(f, k), dbToLin(s / std::max(1, n))));
        }
    g = std::move(out);
}

// Broadband attack onsets (a struck string, a drum hit): the 150 Hz-4 kHz level jumps by more than 3 dB within two
// frames, or the 1-3.5 kHz band alone (the crack of a clap or rim) by more than 6 dB. A sibilant or a metallic sparkle
// lives above ~4.5 kHz and triggers neither.
std::vector<unsigned char> attackOnsets(const Field& mag, double fs, std::size_t n) {
    std::vector<double> wide(mag.frames), crack(mag.frames);
    const std::size_t w0 = hzToBin(150.0, fs, n, mag.bins), w1 = hzToBin(4000.0, fs, n, mag.bins);
    const std::size_t c0 = hzToBin(1000.0, fs, n, mag.bins), c1 = hzToBin(3500.0, fs, n, mag.bins);
    for (std::size_t f = 0; f < mag.frames; ++f) {
        double ew = 0.0, ec = 0.0;
        for (std::size_t k = w0; k < w1; ++k) {
            const double m2 = mag.at(f, k) * mag.at(f, k);
            ew += m2;
            if (k >= c0 && k < c1) ec += m2;
        }
        wide[f] = 10.0 * std::log10(ew + kEps);
        crack[f] = 10.0 * std::log10(ec + kEps);
    }
    std::vector<unsigned char> on(mag.frames, 0);
    for (std::size_t f = 2; f < mag.frames; ++f)
        on[f] = (wide[f] - wide[f - 2] > 3.0 || crack[f] - crack[f - 2] > 6.0) ? 1 : 0;
    return on;
}

void fillStats(const Field& g, std::size_t k0, std::size_t k1, StageStats* st) {
    if (!st) return;
    double sum = 0.0, mx = 0.0;
    std::size_t n = 0, active = 0;
    for (std::size_t f = 0; f < g.frames; ++f) {
        bool any = false;
        for (std::size_t k = k0; k < k1; ++k) {
            const double c = -linToDb(g.at(f, k));
            sum += c;
            mx = std::max(mx, c);
            ++n;
            if (c > 1.0) any = true;
        }
        active += any;
    }
    st->meanCutDb = n ? sum / static_cast<double>(n) : 0.0;
    st->maxCutDb = mx;
    st->activeFraction = g.frames ? static_cast<double>(active) / static_cast<double>(g.frames) : 0.0;
}
} // namespace

StageStats gainStats(const Field& g, double fs, std::size_t n, double loHz, double hiHz) {
    StageStats st;
    fillStats(g, hzToBin(loHz, fs, n, g.bins), hzToBin(hiHz, fs, n, g.bins), &st);
    return st;
}

Hpss computeHpss(const Field& mag, std::size_t timeLen, std::size_t freqLen) {
    Hpss r{Field(mag.frames, mag.bins, 0.0), Field(mag.frames, mag.bins, 0.0)};
    const long ht = static_cast<long>(timeLen / 2), hf = static_cast<long>(freqLen / 2);
    par::forEach(mag.frames, [&](std::size_t f) { // every value comes from the spectrum alone
        std::vector<double> buf;
        buf.reserve(std::max(timeLen, freqLen) + 1);
        for (std::size_t k = 0; k < mag.bins; ++k) {
            buf.clear();
            for (long d = -ht; d <= ht; ++d) {
                const long ff = static_cast<long>(f) + d;
                if (ff >= 0 && ff < static_cast<long>(mag.frames)) buf.push_back(mag.at(static_cast<std::size_t>(ff), k));
            }
            r.H.at(f, k) = median(buf);
            buf.clear();
            for (long d = -hf; d <= hf; ++d) {
                const long kk = static_cast<long>(k) + d;
                if (kk >= 0 && kk < static_cast<long>(mag.bins)) buf.push_back(mag.at(f, static_cast<std::size_t>(kk)));
            }
            r.P.at(f, k) = median(buf);
        }
    });
    return r;
}

namespace {
// Running minimum over +-half frames (van Herk / Gil-Werman), O(N).
std::vector<double> runningMin(const std::vector<double>& x, std::size_t half) {
    const std::size_t n = x.size(), w = 2 * half + 1;
    std::vector<double> out(n, 0.0);
    if (n == 0) return out;
    const double inf = std::numeric_limits<double>::infinity();
    const std::size_t padded = n + 2 * half;
    const std::size_t blocks = (padded + w - 1) / w;
    std::vector<double> p(blocks * w, inf), pre(blocks * w), suf(blocks * w);
    for (std::size_t i = 0; i < n; ++i) p[i + half] = x[i];
    for (std::size_t b = 0; b < blocks; ++b) {
        const std::size_t a = b * w;
        pre[a] = p[a];
        for (std::size_t i = 1; i < w; ++i) pre[a + i] = std::min(pre[a + i - 1], p[a + i]);
        suf[a + w - 1] = p[a + w - 1];
        for (std::size_t i = w - 1; i-- > 0;) suf[a + i] = std::min(suf[a + i + 1], p[a + i]);
    }
    for (std::size_t i = 0; i < n; ++i) out[i] = std::min(suf[i], pre[i + w - 1]); // window p[i .. i+w-1]
    return out;
}

// Is this cell part of a partial that moves? A sparkle is gone within ~65 ms wherever one looks; a harmonic of a sung
// note with vibrato, or of a slide, is gone from its bin just as fast, but only because it went to the next one. So the
// peak is followed from frame to frame, forwards and backwards, the way sinusoidal models join peaks into tracks
// (McAulay & Quatieri 1986): the next point is the strongest bin within 'reach' of this one, and the track ends when
// that falls under half of the cell. kPartialFrames frames together (~85 ms) make it a partial.
bool onMovingPartial(const Field& mag, std::size_t f, std::size_t k, std::size_t reach) {
    constexpr std::size_t kPartialFrames = 8;
    const double least = 0.5 * mag.at(f, k);
    std::size_t life = 0;
    for (int dir : {1, -1}) {
        std::size_t at = k;
        for (std::size_t i = 1; i <= kPartialFrames; ++i) {
            if (dir > 0 ? f + i >= mag.frames : f < i) break;
            const std::size_t g = dir > 0 ? f + i : f - i;
            std::size_t best = at;
            for (std::size_t j = at >= reach ? at - reach : 0; j <= std::min(mag.bins - 1, at + reach); ++j)
                if (mag.at(g, j) > mag.at(g, best)) best = j;
            if (mag.at(g, best) < least) break;
            at = best;
            if (++life >= kPartialFrames) return true;
        }
    }
    return false;
}
} // namespace

Field shimmerHazeGains(const Field& mag, const Hpss& hp, double fs, std::size_t n, double strength, StageStats* st, const HazeFloor* floor,
                       double floorMaxCutDb) {
    Field g(mag.frames, mag.bins, 1.0);
    // A haze floor found in the gaps of the song: its own gain rule, used below in the cells it covers.
    const bool useFloor = floor && floor->found && floorMaxCutDb > 0.0 && floor->frames == mag.frames && floor->bins == mag.bins;
    const Field hazeGain = useFloor ? hazeFloorGains(mag, *floor, floorMaxCutDb) : Field();
    const std::size_t k0 = hzToBin(2000.0, fs, n, mag.bins);
    const double hopSec = static_cast<double>(n) / 4.0 / fs; // the chain uses 75 % overlap
    const std::size_t half = std::max<std::size_t>(8, static_cast<std::size_t>(std::lround(1.0 / hopSec)));
    const std::size_t boxHalf = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.075 / hopSec)));
    const double floorGain = dbToLin(-12.0 * std::clamp(strength, 0.0, 1.0));
    const double overSub = 1.0 + strength;
    // Within +-2 frames of a broadband attack (see attackOnsets) the bright first milliseconds of a struck note or a
    // drum are never treated as shimmer.
    std::vector<unsigned char> attack(mag.frames, 0);
    {
        const auto on = attackOnsets(mag, fs, n);
        for (std::size_t f = 0; f < mag.frames; ++f)
            if (on[f])
                for (std::size_t i = f >= 2 ? f - 2 : 0; i <= std::min(mag.frames - 1, f + 2); ++i) attack[i] = 1;
    }
    // Tonality: how far a bin stands above the median of its +-4 neighbours in the same frame. Haze is noise and has
    // no stable peaks; a partial of a note does, so it keeps its level even when it sits close to the haze floor.
    Field tonal(mag.frames, mag.bins, 0.0);
    {
        par::forEach(mag.frames, [&](std::size_t f) {
            std::vector<double> nb;
            for (std::size_t k = k0; k < mag.bins; ++k) {
                nb.clear();
                for (std::size_t j = k >= 4 ? k - 4 : 0; j <= std::min(mag.bins - 1, k + 4); ++j) nb.push_back(mag.at(f, j));
                const double r = mag.at(f, k) / (median(nb) + kEps);
                tonal.at(f, k) = std::clamp((r - 1.5) / 1.5, 0.0, 1.0);
            }
        });
    }
    par::forEach(mag.bins > k0 ? mag.bins - k0 : 0, [&](std::size_t bin) { // every bin is followed through the song on its own
        const std::size_t k = k0 + bin;
        std::vector<double> pw(mag.frames), sm(mag.frames), light(mag.frames);
        const double hz = static_cast<double>(k) * fs / static_cast<double>(n);
        const double w = ramp(hz, 2000.0, 5000.0);
        // How far a sung partial can move in one frame: vibrato of a semitone either way, 7 times a second.
        const std::size_t reach = std::max<std::size_t>(2, static_cast<std::size_t>(std::ceil(2.0 * std::numbers::pi * 7.0 * 0.0595 * hopSec * static_cast<double>(k))));
        // Haze floor: minimum statistics (Martin 2001). Power is smoothed over ~150 ms, its minimum taken over a ~2 s
        // window and multiplied by 2.5, the measured mean-to-minimum ratio of stationary noise for these settings
        // (so N is about the mean haze power). Anything that lasts or recurs within 2 s at a higher level is music.
        for (std::size_t f = 0; f < mag.frames; ++f) pw[f] = mag.at(f, k) * mag.at(f, k);
        {
            double acc = 0.0;
            std::size_t lo = 0, hi = 0; // running box sum over [f - boxHalf, f + boxHalf]
            for (std::size_t f = 0; f < mag.frames; ++f) {
                const std::size_t wantHi = std::min(mag.frames, f + boxHalf + 1), wantLo = f >= boxHalf ? f - boxHalf : 0;
                while (hi < wantHi) acc += pw[hi++];
                while (lo < wantLo) acc -= pw[lo++];
                sm[f] = std::max(0.0, acc) / static_cast<double>(hi - lo);
            }
        }
        const auto mn = runningMin(sm, half);
        for (std::size_t f = 0; f < mag.frames; ++f) {
            const double a = pw[f > 0 ? f - 1 : f], c = pw[f + 1 < mag.frames ? f + 1 : f];
            light[f] = (a + 2.0 * pw[f] + c) * 0.25;
        }
        // Steadiness: haze is a steady hiss. Over ~2 s windows (every 0.5 s) the spread between the 90th and 10th
        // percentile of this bin's level is ~9-10 dB for steady noise and 14 dB or more for hi-hat patterns, notes and
        // other music. Spread <= 10 dB counts fully as haze, >= 12 dB not at all; interpolated in between.
        std::vector<double> steady(mag.frames, 0.0);
        {
            std::vector<double> ldbv(mag.frames), win;
            for (std::size_t f = 0; f < mag.frames; ++f) {
                const double a = pw[f > 0 ? f - 1 : f], c = pw[f + 1 < mag.frames ? f + 1 : f];
                ldbv[f] = 10.0 * std::log10((a + 2.0 * pw[f] + c) * 0.25 + kEps);
            }
            const std::size_t step = std::max<std::size_t>(1, half / 2);
            std::vector<std::pair<std::size_t, double>> pts;
            for (std::size_t c = 0; c < mag.frames + step; c += step) {
                const std::size_t cc = std::min(c, mag.frames - 1);
                const std::size_t lo = cc >= half ? cc - half : 0, hi = std::min(mag.frames, cc + half + 1);
                win.assign(ldbv.begin() + static_cast<std::ptrdiff_t>(lo), ldbv.begin() + static_cast<std::ptrdiff_t>(hi));
                const double spread = percentile(win, 0.9) - percentile(win, 0.1);
                pts.emplace_back(cc, std::clamp((12.0 - spread) / 2.0, 0.0, 1.0));
                if (cc == mag.frames - 1) break;
            }
            for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
                const auto [f0, v0] = pts[i];
                const auto [f1, v1] = pts[i + 1];
                for (std::size_t f = f0; f <= f1 && f < mag.frames; ++f)
                    steady[f] = f1 > f0 ? v0 + (v1 - v0) * static_cast<double>(f - f0) / static_cast<double>(f1 - f0) : v0;
            }
            if (pts.size() == 1) std::fill(steady.begin(), steady.end(), pts[0].second);
        }
        // Decay protection: if this bin rose well above its haze floor within the last ~150 ms (a hi-hat, a pluck,
        // a cymbal), the current frame is that sound's tail and is kept: 8 dB above the floor starts protecting,
        // 15 dB protects fully. Haze in the gaps between sounds is still removed.
        std::vector<double> recent(mag.frames);
        const std::size_t tail = std::max<std::size_t>(2, static_cast<std::size_t>(std::lround(0.15 / hopSec)));
        for (std::size_t f = 0; f < mag.frames; ++f) {
            double r = 0.0;
            for (std::size_t i = f >= tail ? f - tail : 0; i <= f; ++i) r = std::max(r, light[i]);
            recent[f] = r;
        }
        for (std::size_t f = 0; f < mag.frames; ++f) {
            const double P = pw[f] + kEps, N = 2.5 * mn[f];
            const double H = hp.H.at(f, k) + kEps, Pp = hp.P.at(f, k) + kEps;
            const double d = std::log2(H / Pp);
            const double hw = std::clamp(d, 0.0, 1.0); // clearly harmonic bins (held partials) are protected
            const double sub = std::max(floorGain * floorGain, 1.0 - overSub * N / P);
            const double riseDb = 10.0 * std::log10((recent[f] + kEps) / (N + kEps));
            const double decay = std::clamp((riseDb - 8.0) / 7.0, 0.0, 1.0);
            const double protect = std::max({hw, std::clamp(-d, 0.0, 1.0), tonal.at(f, k), decay});
            double gain = 1.0 - w * steady[f] * (1.0 - protect) * (1.0 - std::sqrt(sub));
            if (useFloor && floor->known(f, k)) gain = hazeGain.at(f, k);
            // Metallic shimmer: an isolated sparkle well above both the harmonic and percussive estimates that dies
            // away within ~65-85 ms (the start of a held note would still be at least half as strong by then).
            const double M = mag.at(f, k) + kEps, ref = std::max(H, Pp);
            double later = 0.0;
            for (std::size_t g2 = f + 6; g2 <= f + 8 && g2 < mag.frames; ++g2) later = std::max(later, mag.at(g2, k));
            const double pwt = std::clamp(-d, 0.0, 1.0);
            if (M > 2.0 * ref && pwt < 0.5 && later < 0.5 * M && !attack[f] && !onMovingPartial(mag, f, k, reach)) {
                const double gs = 2.0 * ref / M;
                gain *= 1.0 - strength * w * (1.0 - std::max(gs, dbToLin(-12.0)));
            }
            g.at(f, k) = std::clamp(gain, dbToLin(-18.0), 1.0);
        }
    });
    smoothGains(g);
    fillStats(g, k0, mag.bins, st);
    return g;
}

namespace {

// Line rule: where the middle of a sibilant's energy must lie at the earliest, as a share of its length.
constexpr double kSibilantMiddle = 0.38;

// v1.1.1 budget self-limit for the sibilance stage. The cut field g (only bins in [a, b) differ from 1) is scaled in dB
// (g -> g^s, 0 <= s <= 1) so that, measured on the channel-linked magnitude:
//   - in every 4 s phrase window, no 1/3-octave band between 4 and 16.5 kHz loses more than phraseLimitDb, and
//   - over the whole song, no such band loses more than songLimitDb and the top end (all of 4-16.5 kHz) loses no
//     more than songLimitDb.
// Burst credit: the part of each cut bin that stands more than thresholdDb above that bin's usual level (mean dB over
// +-64 frames) is the sibilant burst itself. Up to burstCreditDb of extra loss is allowed when that much of the band's
// energy is burst, so a song that really is full of harsh "s" sounds can still be taken down (Deep Clean, 2 dB),
// while Gentle Clean (0 dB) never turns any top-end band down by more than the limits, whatever it finds.
// Each phrase gets its own scale first (a sibilant-heavy line is tamed less, the rest of the song is not touched),
// then one whole-song scale is applied on top. The limits sit under the Correction Budget's normal limits
// (band 1 dB, band per phrase 3 dB, top end 1 dB, balance 0.75 dB), so the stage stays inside them on its own.
// A limit of 0 or less switches that check off.
void limitSibilanceToBudget(Field& g, const Field& mag, double fs, std::size_t n, std::size_t a, std::size_t b, double thresholdDb,
                            double songLimitDb, double phraseLimitDb, double burstCreditDb) {
    if (mag.frames == 0 || b <= a) return;
    const std::size_t K = mag.bins;
    // 1/3-octave bands (same centres as the Correction Budget: 25 Hz x 2^(k/3)) from 4 kHz up to 16.5 kHz.
    std::vector<int> band(K, -1);
    int nb = 0;
    for (int k = 0;; ++k) {
        const double c = 25.0 * std::pow(2.0, k / 3.0);
        if (c > 16500.0 || c * std::pow(2.0, 1.0 / 6.0) > 0.5 * fs) break;
        if (c < 4000.0) continue;
        const double lo = c * std::pow(2.0, -1.0 / 6.0), hi = c * std::pow(2.0, 1.0 / 6.0);
        for (std::size_t i = 0; i < K; ++i) {
            const double hz = static_cast<double>(i) * fs / static_cast<double>(n);
            if (hz >= lo && hz < hi) band[i] = nb;
        }
        ++nb;
    }
    if (nb == 0) return;
    const std::size_t B = static_cast<std::size_t>(nb);
    const double hopSec = static_cast<double>(n / 4) / fs;
    const std::size_t framesPerPhrase = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(4.0 / hopSec)));
    std::vector<double> scale(mag.frames, 1.0);
    // Power of each cut bin that stands more than thresholdDb above its usual level (the burst itself).
    std::vector<float> burst(mag.frames * (b - a), 0.0f);
    {
        std::vector<double> pre(mag.frames + 1);
        const double thr = std::pow(10.0, std::max(0.0, thresholdDb) / 10.0);
        for (std::size_t k = a; k < b; ++k) {
            pre[0] = 0.0;
            for (std::size_t f = 0; f < mag.frames; ++f) pre[f + 1] = pre[f] + 20.0 * std::log10(mag.at(f, k) + kEps);
            for (std::size_t f = 0; f < mag.frames; ++f) {
                if (!(g.at(f, k) < 1.0)) continue;
                const std::size_t lo = f >= 64 ? f - 64 : 0, hi = std::min(mag.frames, f + 65);
                const double usualPow = std::pow(10.0, (pre[hi] - pre[lo]) / static_cast<double>(hi - lo) / 10.0);
                const double m2 = mag.at(f, k) * mag.at(f, k);
                burst[f * (b - a) + (k - a)] = static_cast<float>(std::max(0.0, m2 - usualPow * thr));
            }
        }
    }

    // Band energies (before, after at scale s) over frames [f0, f1), with each frame's own scale times s.
    std::vector<double> ex(B + 1), ey(B + 1), eb(B + 1);
    auto energies = [&](std::size_t f0, std::size_t f1, double s) {
        std::fill(ex.begin(), ex.end(), 0.0);
        std::fill(ey.begin(), ey.end(), 0.0);
        std::fill(eb.begin(), eb.end(), 0.0);
        for (std::size_t f = f0; f < f1; ++f)
            for (std::size_t k = 0; k < K; ++k) {
                if (band[k] < 0) continue;
                const double m2 = mag.at(f, k) * mag.at(f, k);
                const double gv = g.at(f, k);
                const double gs = gv < 1.0 ? std::pow(gv, scale[f] * s) : 1.0;
                const double bp = k >= a && k < b ? static_cast<double>(burst[f * (b - a) + (k - a)]) : 0.0;
                ex[static_cast<std::size_t>(band[k])] += m2;
                ey[static_cast<std::size_t>(band[k])] += m2 * gs * gs;
                eb[static_cast<std::size_t>(band[k])] += bp;
                ex[B] += m2;
                ey[B] += m2 * gs * gs;
                eb[B] += bp;
            }
    };
    // Worst loss (dB) below the band level without its bursts, over bands whose energy is at least 1e-5 of the strongest
    // band, plus the whole 4-16.5 kHz top end.
    auto lossOf = [&](std::size_t i) {
        const double full = 10.0 * std::log10(ex[i] / std::max(ey[i], 1e-300));
        const double base = ex[i] - eb[i];
        const double credit = base > 0.0 ? 10.0 * std::log10(ex[i] / base) : 1e9;
        return full - std::min(credit, burstCreditDb);
    };
    auto worstLoss = [&](bool withTop) {
        double mx = 0.0, w = 0.0;
        for (std::size_t i = 0; i < B; ++i) mx = std::max(mx, ex[i]);
        for (std::size_t i = 0; i < B; ++i)
            if (ex[i] > 1e-5 * mx && ex[i] > 0.0) w = std::max(w, lossOf(i));
        if (withTop && ex[B] > 0.0) w = std::max(w, lossOf(B));
        return w;
    };
    // Largest s in [0, 1] with worstLoss <= limit (loss grows with s).
    auto solve = [&](std::size_t f0, std::size_t f1, double limit, bool withTop) {
        energies(f0, f1, 1.0);
        if (worstLoss(withTop) <= limit) return 1.0;
        double lo = 0.0, hi = 1.0;
        for (int it = 0; it < 18; ++it) {
            const double mid = 0.5 * (lo + hi);
            energies(f0, f1, mid);
            (worstLoss(withTop) <= limit ? lo : hi) = mid;
        }
        return lo;
    };
    // Only frames that were cut matter; skip phrases with no cut.
    std::vector<unsigned char> cutFrame(mag.frames, 0);
    for (std::size_t f = 0; f < mag.frames; ++f)
        for (std::size_t k = a; k < b; ++k)
            if (g.at(f, k) < 1.0) { cutFrame[f] = 1; break; }
    if (phraseLimitDb > 0.0)
        for (std::size_t f0 = 0; f0 < mag.frames; f0 += framesPerPhrase) {
            const std::size_t f1 = std::min(mag.frames, f0 + framesPerPhrase);
            bool any = false;
            for (std::size_t f = f0; f < f1 && !any; ++f) any = cutFrame[f] != 0;
            if (!any) continue;
            const double s = solve(f0, f1, phraseLimitDb, false);
            for (std::size_t f = f0; f < f1; ++f) scale[f] = s;
        }
    double sAll = 1.0;
    if (songLimitDb > 0.0) sAll = solve(0, mag.frames, songLimitDb, true);
    for (std::size_t f = 0; f < mag.frames; ++f) {
        if (!cutFrame[f]) continue;
        const double s = scale[f] * sAll;
        if (s >= 1.0) continue;
        for (std::size_t k = a; k < b; ++k) {
            const double gv = g.at(f, k);
            if (gv < 1.0) g.at(f, k) = s > 0.0 ? std::pow(gv, s) : 1.0;
        }
    }
}

} // namespace

Field sibilanceGains(const Field& mag, const Hpss& hp, double fs, std::size_t n, double strength, double thresholdDb, StageStats* st,
                     double ratio, double maxCutDb, bool shaped, double songLimitDb, double phraseLimitDb, double burstCreditDb,
                     double lineDb, std::vector<SibilantEvent>* events, const std::function<bool(const SibilantEvent&)>& drumHit) {
    if (events) events->clear();
    const bool lineRule = lineDb > 0.0;
    Field g(mag.frames, mag.bins, 1.0);
    if (st) *st={};
    if (!mag.frames || !mag.bins || n<4 || !(fs>0)) return g;
    const std::size_t a = hzToBin(4000.0, fs, n, mag.bins), b = hzToBin(13000.0, fs, n, mag.bins);
    const std::size_t v0 = hzToBin(150.0, fs, n, mag.bins), v1 = hzToBin(1000.0, fs, n, mag.bins);
    if (b <= a + 4) return g;
    std::vector<double> edb(mag.frames), harm(mag.frames), voiced(mag.frames), vlev(mag.frames);
    for (std::size_t f = 0; f < mag.frames; ++f) {
        double e = 0.0, eh = 0.0;
        for (std::size_t k = hzToBin(4500.0, fs, n, mag.bins); k < hzToBin(12000.0, fs, n, mag.bins); ++k) {
            const double m2 = mag.at(f, k) * mag.at(f, k) + kEps;
            e += m2;
            const double d = std::log2((hp.H.at(f, k) + kEps) / (hp.P.at(f, k) + kEps));
            eh += m2 * std::clamp(d, 0.0, 1.0);
        }
        edb[f] = 10.0 * std::log10(e + kEps);
        harm[f] = eh / (e + kEps); // share of the band that is clearly harmonic (a held partial, a ringing string)
        // Voicing: share of 150-1000 Hz energy that is clearly harmonic (stable across time).
        double ev = 0.0, et = 0.0;
        for (std::size_t k = v0; k < v1; ++k) {
            const double m2 = mag.at(f, k) * mag.at(f, k);
            const double d = std::log2((hp.H.at(f, k) + kEps) / (hp.P.at(f, k) + kEps));
            ev += m2 * std::clamp(d, 0.0, 1.0);
            et += m2;
        }
        voiced[f] = et > 0.0 ? ev / et : 0.0;
        vlev[f] = 10.0 * std::log10(et + kEps);
    }
    // Line rule: the level of everything from 100 Hz to 4 kHz while the song is playing, and the line under it.
    double lineLevelDb = 0.0;
    std::vector<double> body, core, upper; // per frame: power below 4 kHz; power per bin in 5-10 kHz and in 13-16 kHz
    double fileAll = 0.0, upperAll = 0.0;
    bool topKnown = false;
    std::size_t undecided = 0, drums = 0;
    if (lineRule && mag.frames > 0) {
        const std::size_t c0 = hzToBin(100.0, fs, n, mag.bins), c1 = hzToBin(4000.0, fs, n, mag.bins);
        const std::size_t m0 = hzToBin(5000.0, fs, n, mag.bins), m1 = hzToBin(10000.0, fs, n, mag.bins);
        const std::size_t t0 = hzToBin(13000.0, fs, n, mag.bins), t1 = hzToBin(16000.0, fs, n, mag.bins);
        body.assign(mag.frames, 0.0);
        core.assign(mag.frames, 0.0);
        upper.assign(mag.frames, 0.0);
        for (std::size_t f = 0; f < mag.frames; ++f) {
            for (std::size_t k = c0; k < c1; ++k) body[f] += mag.at(f, k) * mag.at(f, k);
            for (std::size_t k = m0; k < m1; ++k) core[f] += mag.at(f, k) * mag.at(f, k) / static_cast<double>(std::max<std::size_t>(1, m1 - m0));
            // a file sampled too low to hold 13-16 kHz: no test (upper stays 0)
            if (16000.0 < 0.5 * fs)
                for (std::size_t k = t0; k < t1; ++k) upper[f] += mag.at(f, k) * mag.at(f, k) / static_cast<double>(std::max<std::size_t>(1, t1 - t0));
            upperAll += upper[f] * static_cast<double>(t1 - t0);
            for (std::size_t k = 0; k < mag.bins; ++k) fileAll += mag.at(f, k) * mag.at(f, k);
        }
        // The file has a top end: over the whole file, 13-16 kHz holds more than a hundred-millionth of the power
        // (-80 dB re the file). A file low-passed under 13 kHz holds nothing there.
        topKnown = upperAll > 1e-8 * fileAll;
        std::vector<double> sorted = body;
        std::sort(sorted.begin(), sorted.end());
        const double loud = sorted[static_cast<std::size_t>(0.95 * static_cast<double>(mag.frames - 1))];
        double sum = 0.0;
        std::size_t playing = 0;
        for (double v : body)
            if (v > 0.01 * loud) { sum += v; ++playing; }
        lineLevelDb = 10.0 * std::log10(sum / static_cast<double>(std::max<std::size_t>(1, playing)) + kEps) - lineDb;
    }
    auto onsets = attackOnsets(mag, fs, n);
    // Line rule: a hit is a jump of something real below 4 kHz. attackOnsets measures the jump only, so the faint low
    // skirt of a sibilant that starts out of silence reads as one. Here the level below 4 kHz at the jump must be
    // within 30 dB of the body level and within 10 dB of the level in the sibilant band at that moment (a drum hit
    // has at least as much below 4 kHz as above; a sibilant has next to nothing there).
    if (lineRule) {
        const double audible = std::pow(10.0, (lineLevelDb + lineDb - 30.0) / 10.0);
        for (std::size_t f = 0; f < mag.frames; ++f)
            if (onsets[f] && (body[f] < audible || body[f] < 0.1 * std::pow(10.0, edb[f] / 10.0))) onsets[f] = 0;
    }
    // A voice must actually be there: the low-mid level has to be within 40 dB of its loudest point in the file, so
    // the faint low end of a hi-hat track cannot pass for a singer.
    const double vMax = mag.frames ? *std::max_element(vlev.begin(), vlev.end()) : 0.0;
    // Running median of band level (about +-64 frames) and strongest voicing nearby (+-8 frames).
    std::vector<double> cut(mag.frames, 0.0), win;
    for (std::size_t f = 0; f < mag.frames; ++f) {
        win.clear();
        const std::size_t lo = f >= 64 ? f - 64 : 0, hi = std::min(mag.frames, f + 65);
        for (std::size_t i = lo; i < hi; ++i) win.push_back(edb[i]);
        const double med = median(win);
        double vNear = 0.0;
        for (std::size_t i = f >= 8 ? f - 8 : 0; i < std::min(mag.frames, f + 9); ++i) vNear = std::max(vNear, voiced[i]);
        for (std::size_t i = f >= 8 ? f - 8 : 0; i < std::min(mag.frames, f + 9); ++i)
            if (vlev[i] < vMax - 40.0) vNear = std::min(vNear, 0.0);
        const bool isVoicedNearby = vNear > 0.7;
        const double excess = edb[f] - med - thresholdDb;
        // Line rule: the voice is looked for around the whole sibilant below (a sibilant often stands in the breath
        // before a phrase, with silence on one side).
        if (lineRule) {
            if (excess > 0.0 && harm[f] < 0.4) cut[f] = 1.0;
        } else if (excess > 0.0 && harm[f] < 0.4 && isVoicedNearby) {
            cut[f] = strength * std::min(maxCutDb, ratio * excess);
        }
    }
    const double hopSec = static_cast<double>(n / 4) / fs;
    // A sibilant is held for at least ~50 ms (5 frames). Shorter bursts are the noisy attack of a pluck, a pick or a
    // hi-hat and are left alone. So is a burst that starts within +-3 frames of a broadband attack (attackOnsets: a
    // struck string, a drum, a clap), whereas a sibilant only lights up the top.
    for (std::size_t f = 0; f < mag.frames;) {
        if (cut[f] <= 0.0) { ++f; continue; }
        std::size_t e = f;
        while (e < mag.frames && cut[e] > 0.0) ++e;
        bool attack = false;
        for (std::size_t i = f >= 3 ? f - 3 : 0; i <= std::min(mag.frames - 1, f + 3); ++i)
            if (onsets[i]) attack = true;
        // A sibilant holds its level (a plateau); a hi-hat or cymbal tick peaks and decays at once. At least 4
        // frames (~40 ms) must sit within 6 dB of the event's peak band level.
        double peakDb = -400.0;
        for (std::size_t i = f; i < e; ++i) peakDb = std::max(peakDb, edb[i]);
        std::size_t plateau = 0;
        for (std::size_t i = f; i < e; ++i) plateau += edb[i] >= peakDb - 6.0;
        if (e - f < 5 || attack || plateau < 4) {
            for (std::size_t i = f; i < e; ++i) cut[i] = 0.0;
        } else if (lineRule) {
            // The whole sibilant against the line: its plateau (frames within 3 dB of its peak). Under the line, or
            // too long to be a sibilant (a noise sweep, a wash): left alone.
            double sum = 0.0;
            std::size_t top = 0;
            for (std::size_t i = f; i < e; ++i)
                if (edb[i] >= peakDb - 3.0) { sum += std::pow(10.0, edb[i] / 10.0); ++top; }
            const double over = 10.0 * std::log10(sum / static_cast<double>(std::max<std::size_t>(1, top)) + kEps) - lineLevelDb;
            // a voice within a quarter of a second of it (sung frames: 150-1000 Hz mostly harmonic and not faint)
            const auto reach = static_cast<std::size_t>(0.25 / hopSec);
            bool voice = false;
            for (std::size_t i = f >= reach ? f - reach : 0; i < std::min(mag.frames, e + reach) && !voice; ++i)
                voice = voiced[i] > 0.7 && vlev[i] >= vMax - 40.0;
            // It swells and holds: a struck sound (a hi-hat, a pick, a pluck) is loudest at its very start and dies
            // away, so the middle of its energy lies early in the event; a sibilant's lies near the middle.
            double e0 = 0.0, e1 = 0.0;
            for (std::size_t i = f; i < e; ++i) {
                const double p = std::pow(10.0, edb[i] / 10.0);
                e0 += p;
                e1 += p * (static_cast<double>(i - f) + 0.5);
            }
            const bool swells = e0 > 0.0 && e1 / e0 >= kSibilantMiddle * static_cast<double>(e - f);
            const std::size_t lead = std::min<std::size_t>(4, f);
            // Its hiss falls away above 12 kHz: per Hz, what the burst adds in 13-16 kHz is at least 10 dB under
            // what it adds in 5-10 kHz. A sibilant is noise shaped by the mouth; a hi-hat or a cymbal is as strong up
            // there as it is lower down.
            double coreBefore = 0.0, coreIn = 0.0, topBefore = 0.0, topIn = 0.0;
            for (std::size_t i = f - lead; i < f; ++i) {
                coreBefore += core[i] / static_cast<double>(std::max<std::size_t>(1, lead));
                topBefore += upper[i] / static_cast<double>(std::max<std::size_t>(1, lead));
            }
            for (std::size_t i = f; i < e; ++i) {
                coreIn += core[i] / static_cast<double>(e - f);
                topIn += upper[i] / static_cast<double>(e - f);
            }
            const bool fallsAway = topIn - topBefore < 0.1 * std::max(0.0, coreIn - coreBefore);
            const bool sibilant = over > 0.0 && voice && swells && fallsAway && static_cast<double>(e - f) * hopSec <= 0.4;
            // A file with nothing above 13 kHz cannot show that test either way: there an S is left alone and counted.
            if (sibilant && !topKnown) ++undecided;
            double c = sibilant && topKnown ? std::clamp(strength * ratio, 0.0, 1.0) * std::min(maxCutDb, over) : 0.0;
            if (c > 0.0 && drumHit) {
                // a hit inside it keeps its attack anyway (below): the shape asked for is that of what would be turned down
                std::size_t first = e, end = f;
                for (std::size_t i = f; i < e; ++i) {
                    bool hit = false;
                    for (std::size_t j = i >= 4 ? i - 4 : 0; j <= std::min(mag.frames - 1, i + 2) && !hit; ++j) hit = onsets[j];
                    if (!hit) { first = std::min(first, i); end = i + 1; }
                }
                if (first < end && drumHit({first, end, over, c})) { c = 0.0; ++drums; }
            }
            for (std::size_t i = f; i < e; ++i) cut[i] = c;
            if (c > 0.0 && events) events->push_back({f, e, over, c});
        }
        f = e;
    }
    // A drum hit that lands inside a sibilant keeps its attack: no cut from 2 frames before to 4 frames after any
    // broadband onset (~20 ms before, ~45 ms after).
    for (std::size_t f = 0; f < mag.frames; ++f)
        if (onsets[f])
            for (std::size_t i = f >= 2 ? f - 2 : 0; i <= std::min(mag.frames - 1, f + 4); ++i) cut[i] = 0.0;
    // Fast attack (one frame look-ahead), ~50 ms release.
    std::vector<double> sm(mag.frames, 0.0);
    double prev = 0.0;
    for (std::size_t f = 0; f < mag.frames; ++f) {
        const double target = std::max(cut[f], f + 1 < mag.frames ? cut[f + 1] : 0.0);
        prev = std::max(target, prev * 0.8);
        sm[f] = prev;
    }
    // In line mode, smoothing must not write a cut into the protected span.
    if (lineRule) {
        for (std::size_t f=0; f<mag.frames; ++f) if (onsets[f])
            for (auto i=f>=2?f-2:0; i<std::min(mag.frames,f+5); ++i) sm[i]=0.0;
    }
    // Shaped cut: each bin's usual level = mean dB over +-64 frames (prefix sums per bin, O(frames x bins)).
    std::vector<double> usual;
    if (shaped) {
        const std::size_t nb = b - a;
        usual.assign(mag.frames * nb, 0.0);
        std::vector<double> pre(mag.frames + 1);
        for (std::size_t k = a; k < b; ++k) {
            pre[0] = 0.0;
            for (std::size_t f = 0; f < mag.frames; ++f) pre[f + 1] = pre[f] + 20.0 * std::log10(mag.at(f, k) + kEps);
            for (std::size_t f = 0; f < mag.frames; ++f) {
                const std::size_t lo = f >= 64 ? f - 64 : 0, hi = std::min(mag.frames, f + 65);
                usual[f * nb + (k - a)] = (pre[hi] - pre[lo]) / static_cast<double>(hi - lo);
            }
        }
    }
    for (std::size_t f = 0; f < mag.frames; ++f) {
        if (sm[f] <= 0.0) continue;
        for (std::size_t k = a; k < b; ++k) {
            const double hz = static_cast<double>(k) * fs / static_cast<double>(n);
            const double taper = ramp(hz, 4000.0, 4500.0) * (1.0 - ramp(hz, 12000.0, 13000.0));
            double c = sm[f];
            if (shaped) {
                const double above = 20.0 * std::log10(mag.at(f, k) + kEps) - usual[f * (b - a) + (k - a)];
                c = std::min(c, std::max(0.0, above));
            }
            g.at(f, k) = dbToLin(-c * taper);
        }
    }
    if (!lineRule) limitSibilanceToBudget(g, mag, fs, n, a, b, thresholdDb, songLimitDb, phraseLimitDb, std::max(0.0, burstCreditDb));
    if (lineRule && events) {
        std::vector<SibilantEvent> kept;
        for (const auto& event:*events) {
            auto first=event.endFrame, end=event.firstFrame;
            double peakCut=0.0;
            for (auto t=event.firstFrame; t<event.endFrame; ++t) {
                if (!(cut[t]>0.0)) continue;
                for (auto k=a; k<b; ++k) if (g.at(t,k)<1.0) {
                    first=std::min(first,t); end=std::max(end,t+1);
                    peakCut=std::max(peakCut,-linToDb(g.at(t,k)));
                }
            }
            if (first<end) kept.push_back({first,end,event.overLineDb,peakCut});
        }
        *events=std::move(kept);
    }
    fillStats(g, a, b, st);
    if (st) { st->undecidedSibilants = undecided; st->drumHits = drums; }
    return g;
}

namespace {
// v1.2.0: true when spectral peak k is a partial of a harmonic series - a sung or played note, not a ringing
// resonance. For every way of reading k as harmonic h (1..8) of a fundamental at or above bin h0, at least 3 OTHER
// harmonics (1..12), including both neighbouring harmonics h-1 and h+1, must show a clear peak within +-0.6% (at least
// +-1 bin): a local maximum no more than 24 dB below peak k that stands at least 8 dB above the spectrum 4 bins either side. A resonance (room mode, codec ring, filter
// whistle) is a lone line with no such family; in a dense mix, chance ripples are not clear peaks.
bool harmonicMember(const std::vector<double>& sdb, std::size_t k, std::size_t h0, std::size_t top) {
    const std::size_t B = std::min(sdb.size() - 2, top);
    auto clearPeakNear = [&](double c) {
        const std::size_t tol = std::max<std::size_t>(1, static_cast<std::size_t>(0.006 * c));
        if (c + static_cast<double>(tol) + 4.0 >= static_cast<double>(B) || c - static_cast<double>(tol) < 4.0) return false;
        const std::size_t a = static_cast<std::size_t>(c) - tol, b = static_cast<std::size_t>(c) + tol;
        for (std::size_t q = a; q <= b; ++q)
            if (sdb[q] >= sdb[q - 1] && sdb[q] >= sdb[q + 1] && sdb[q] > sdb[k] - 24.0 && sdb[q] - std::max(sdb[q - 4], sdb[q + 4]) >= 8.0)
                return true;
        return false;
    };
    for (int h = 1; h <= 8; ++h) {
        const double f0 = static_cast<double>(k) / h;
        if (f0 < static_cast<double>(h0)) break;
        // The neighbouring partials (h-1 where h > 1, and h+1) must both be there; chance alignments with other notes
        // in a dense mix rarely hit both.
        if (h > 1 && !clearPeakNear(f0 * (h - 1))) continue;
        if (!clearPeakNear(f0 * (h + 1))) continue;
        int found = h > 1 ? 2 : 1;
        for (int j = 1; j <= 12 && found < 3; ++j)
            if (j != h && j != h - 1 && j != h + 1 && clearPeakNear(f0 * j)) ++found;
        if (found >= 3) return true;
    }
    return false;
}
} // namespace

Field resonanceGains(const Field& mag, double fs, std::size_t n, double strength, double thresholdDb, StageStats* st) {
    Field g(mag.frames, mag.bins, 1.0);
    const std::size_t k0 = std::max<std::size_t>(3, hzToBin(2000.0, fs, n, mag.bins));
    const std::size_t k1 = std::min(mag.bins - 3, hzToBin(12000.0, fs, n, mag.bins));
    if (k1 <= k0) return g;
    const double span = std::pow(2.0, 1.0 / 3.0); // +-1/3 octave each side, so a low note's widely spaced partials still see each other
    // Peaks are collected over a wider range than the one that may be cut, so a peak at the 2 kHz edge is still
    // compared with its neighbours below 2 kHz.
    const std::size_t p0 = std::max<std::size_t>(3, static_cast<std::size_t>(static_cast<double>(k0) / span) - 1);
    const std::size_t p1 = std::min(mag.bins - 3, static_cast<std::size_t>(static_cast<double>(k1) * span) + 1);
    // Pass 1: per frame, flag isolated peaks and remember how far they stand out.
    std::vector<unsigned char> flag(mag.frames * mag.bins, 0);
    std::vector<float> excess(mag.frames * mag.bins, 0.0f);
    std::vector<unsigned char> isPeak(mag.frames * mag.bins, 0);
    std::vector<unsigned char> harm(mag.frames * mag.bins, 0); // flagged peak that also reads as a note partial
    std::vector<double> sdb(mag.bins), win;
    std::vector<std::size_t> peaks;
    const std::size_t h0 = std::max<std::size_t>(2, hzToBin(80.0, fs, n, mag.bins)); // lowest fundamental considered
    for (std::size_t f = 0; f < mag.frames; ++f) {
        for (std::size_t k = 0; k < mag.bins; ++k) sdb[k] = 20.0 * std::log10(mag.at(f, k) + kEps);
        peaks.clear();
        for (std::size_t k = p0; k < p1; ++k)
            if (sdb[k] >= sdb[k - 1] && sdb[k] >= sdb[k + 1] && sdb[k] >= sdb[k - 2] && sdb[k] >= sdb[k + 2]) peaks.push_back(k);
        for (std::size_t k : peaks) {
            if (k < k0 || k >= k1) continue;
            isPeak[f * mag.bins + k] = 1;
            const std::size_t lo = std::max<std::size_t>(1, static_cast<std::size_t>(static_cast<double>(k) / span));
            const std::size_t hi = std::min(mag.bins - 1, static_cast<std::size_t>(static_cast<double>(k) * span) + 1);
            double other = -400.0;
            for (std::size_t j : peaks)
                if (j >= lo && j <= hi && (j > k ? j - k : k - j) > 3) other = std::max(other, sdb[j]);
            win.clear();
            for (std::size_t j = lo; j <= hi; ++j) win.push_back(sdb[j]);
            const double med = median(win);
            if (sdb[k] - other > thresholdDb && sdb[k] - med > 15.0) {
                flag[f * mag.bins + k] = 1;
                harm[f * mag.bins + k] = harmonicMember(sdb, k, h0, p1) ? 1 : 0;
                excess[f * mag.bins + k] = static_cast<float>(sdb[k] - std::max(other, med));
            }
        }
    }
    // Pass 2: a resonance rings. A bin (+-1 bin, to follow slight drift) must be flagged in at least half of the
    // surrounding 25 frames (~270 ms). Brief masking by a drum hit does not interrupt it; a passing note does not
    // qualify. Cut = mean excess over the flagged frames - 3 dB, max 12 dB, scaled by strength.
    constexpr long kHalf = 12;
    std::vector<double> cut(mag.frames * mag.bins, 0.0);
    std::vector<int> cnt(mag.frames + 1);
    std::vector<double> exs(mag.frames + 1);
    std::vector<int> hcnt(mag.frames + 1);
    for (std::size_t k = k0; k < k1; ++k) {
        cnt[0] = 0;
        exs[0] = 0.0;
        hcnt[0] = 0;
        for (std::size_t f = 0; f < mag.frames; ++f) {
            int any = 0, hm = 0;
            double ex = 0.0;
            for (std::size_t j = k - 1; j <= k + 1; ++j)
                if (flag[f * mag.bins + j]) {
                    any = 1;
                    hm |= harm[f * mag.bins + j];
                    ex = std::max(ex, static_cast<double>(excess[f * mag.bins + j]));
                }
            cnt[f + 1] = cnt[f] + any;
            hcnt[f + 1] = hcnt[f] + hm;
            exs[f + 1] = exs[f] + ex;
        }
        for (std::size_t f = 0; f < mag.frames; ++f) {
            if (!isPeak[f * mag.bins + k]) continue;
            const std::size_t a = f >= static_cast<std::size_t>(kHalf) ? f - static_cast<std::size_t>(kHalf) : 0;
            const std::size_t b = std::min(mag.frames, f + static_cast<std::size_t>(kHalf) + 1);
            const int c = cnt[b] - cnt[a];
            if (c * 2 < static_cast<int>(2 * kHalf + 1)) continue;
            // v1.2.0: a held sung or played note is a steady peak too. When the peak reads as a partial of a harmonic
            // series in most of its flagged frames, it is a note and is left alone (Fingertips 3:36, 2016 Hz).
            if ((hcnt[b] - hcnt[a]) * 2 > c) continue;
            const double meanEx = (exs[b] - exs[a]) / c;
            const double cdb = strength * std::clamp(meanEx - 3.0, 0.0, 12.0);
            cut[f * mag.bins + k] = std::max(cut[f * mag.bins + k], cdb);
            cut[f * mag.bins + k - 1] = std::max(cut[f * mag.bins + k - 1], 0.5 * cdb);
            cut[f * mag.bins + k + 1] = std::max(cut[f * mag.bins + k + 1], 0.5 * cdb);
        }
    }
    // ~60 ms release per bin.
    for (std::size_t k = 0; k < mag.bins; ++k) {
        double prev = 0.0;
        for (std::size_t f = 0; f < mag.frames; ++f) {
            prev = std::max(cut[f * mag.bins + k], prev * 0.85);
            if (prev > 0.01) g.at(f, k) = dbToLin(-prev);
        }
    }
    fillStats(g, k0, k1, st);
    return g;
}

namespace {
std::vector<std::size_t> bleedBandEdges(double fs, std::size_t n, std::size_t B) {
    std::vector<std::size_t> edges{0};
    for (double hz = 40.0; hz < fs / 2.0; hz *= std::pow(2.0, 1.0 / 3.0)) {
        const std::size_t k = hzToBin(hz, fs, n, B);
        if (k > edges.back()) edges.push_back(k);
    }
    edges.push_back(B);
    return edges;
}

// Gain field for stem i (shared by the double and the float magnitude stores). `use[j]` = false leaves stem j out
// as a bleed source. estRow (size S) receives the worst-band bleed estimate per source stem, in dB.
template <class M>
Field bleedGainFor(std::size_t i, const std::vector<M>& mags, const std::vector<bool>& use, const std::vector<std::size_t>& edges,
                   double strength, double* estRow) {
    const std::size_t S = mags.size();
    const std::size_t F = mags[i].frames, B = mags[i].bins;
    Field gain(F, B, 1.0);
    Field leak(F, B, 0.0); // estimated leakage power into stem i
    for (std::size_t j = 0; j < S; ++j) {
        if (j == i || !use[j]) continue;
        double worst = -400.0;
        // Per band: ratios |own|/|other| in bins where the other stem is strong (frames where it is loud). Where
        // this stem's own source is absent, the ratio is the pure leakage, so a low percentile estimates it.
        std::vector<double> bandC(edges.size(), -1.0), all;
        for (std::size_t e = 0; e + 1 < edges.size(); ++e) {
            const std::size_t a = edges[e], b = edges[e + 1];
            std::vector<double> ej(F), ratio;
            for (std::size_t f = 0; f < F; ++f) {
                double s = 0.0;
                for (std::size_t k = a; k < b; ++k) s += static_cast<double>(mags[j].at(f, k)) * static_cast<double>(mags[j].at(f, k));
                ej[f] = s;
            }
            const double loud = percentile(ej, 0.7);
            if (!(loud > 0.0)) continue;
            for (std::size_t f = 0; f < F; ++f) {
                if (ej[f] < loud) continue;
                for (std::size_t k = a; k < b; ++k) {
                    const double mj = mags[j].at(f, k);
                    if (mj * mj * static_cast<double>(b - a) < 0.1 * ej[f]) continue; // only bins where the other stem is strong
                    ratio.push_back(static_cast<double>(mags[i].at(f, k)) / (mj + kEps));
                }
            }
            if (ratio.empty()) continue;
            bandC[e] = percentile(ratio, 0.05);
            all.insert(all.end(), ratio.begin(), ratio.end());
        }
        if (all.empty()) continue;
        // In a band where this stem's own source never stops (a sustained part), the percentile sees the source,
        // not the leakage. Bleed is limited to twice the broadband estimate and never above -6 dB.
        const double broad = percentile(all, 0.05);
        for (std::size_t e = 0; e + 1 < edges.size(); ++e) {
            if (bandC[e] < 0.0) continue;
            const double c = std::min({bandC[e], 2.0 * broad, 0.5});
            worst = std::max(worst, linToDb(c));
            for (std::size_t f = 0; f < F; ++f)
                for (std::size_t k = edges[e]; k < edges[e + 1]; ++k) {
                    const double l = c * mags[j].at(f, k);
                    leak.at(f, k) += l * l;
                }
        }
        if (estRow) estRow[j] = worst;
    }
    for (std::size_t f = 0; f < F; ++f)
        for (std::size_t k = 0; k < B; ++k) {
            const double m = mags[i].at(f, k);
            const double own = m * m + kEps;
            const double g = std::sqrt(std::max(0.0, 1.0 - strength * leak.at(f, k) / own));
            gain.at(f, k) = std::clamp(g, dbToLin(-18.0), 1.0);
        }
    smoothGains(gain);
    return gain;
}
} // namespace

std::vector<Field> stemBleedGains(const std::vector<Field>& mags, double fs, std::size_t n, double strength,
                                  std::vector<double>* bleedEstimateDb) {
    const std::size_t S = mags.size();
    std::vector<Field> gains;
    if (S < 2) {
        for (std::size_t i = 0; i < S; ++i) gains.emplace_back(mags[i].frames, mags[i].bins, 1.0);
        return gains;
    }
    const auto edges = bleedBandEdges(fs, n, mags[0].bins);
    if (bleedEstimateDb) bleedEstimateDb->assign(S * S, -400.0);
    const std::vector<bool> use(S, true);
    for (std::size_t i = 0; i < S; ++i)
        gains.push_back(bleedGainFor(i, mags, use, edges, strength, bleedEstimateDb ? bleedEstimateDb->data() + i * S : nullptr));
    return gains;
}

Field stemBleedGainFor(std::size_t i, const std::vector<FieldF>& mags, const std::vector<bool>& use, double fs, std::size_t n,
                       double strength, std::vector<double>* bleedEstimateRowDb) {
    const std::size_t S = mags.size();
    if (bleedEstimateRowDb) bleedEstimateRowDb->assign(S, -400.0);
    std::size_t others = 0;
    for (std::size_t j = 0; j < S; ++j) others += (j != i && use[j]) ? 1 : 0;
    if (others == 0) return Field(mags[i].frames, mags[i].bins, 1.0);
    const auto edges = bleedBandEdges(fs, n, mags[i].bins);
    return bleedGainFor(i, mags, use, edges, strength, bleedEstimateRowDb ? bleedEstimateRowDb->data() : nullptr);
}

DeclipReport declipRuns(std::vector<double>& x, std::size_t maxRun, double strength) {
    DeclipReport rep;
    double peak = 0.0;
    for (double v : x) peak = std::max(peak, std::fabs(v));
    if (peak < 0.98 || strength <= 0.0) return rep;
    const double level = 0.999 * peak;
    rep.clipLevel = level;
    std::vector<std::pair<std::size_t, std::size_t>> runs;
    for (std::size_t i = 0; i < x.size();) {
        if (std::fabs(x[i]) < level) { ++i; continue; }
        std::size_t j = i;
        while (j < x.size() && std::fabs(x[j]) >= level && (x[j] > 0) == (x[i] > 0)) ++j;
        if (j - i >= 3) runs.push_back({i, j - i});
        i = j;
    }
    rep.runsFound = runs.size();
    std::vector<unsigned char> mask(x.size(), 0);
    for (auto [s, l] : runs)
        for (std::size_t k = s; k < s + l; ++k) mask[k] = 1;
    const std::vector<double> orig = x;
    for (auto [s, l] : runs) {
        if (l > maxRun) continue;
        declick::GapRequest req{s, l, 32, 512};
        auto gr = declick::reconstructGap(orig, mask, req, declick::Method::Lsar);
        if (!gr.ok) continue;
        const double sign = orig[s] > 0 ? 1.0 : -1.0;
        bool changed = false;
        for (std::size_t k = 0; k < l; ++k) {
            double est = gr.estimate[k];
            if (sign * est < level) est = sign * level;         // consistency: true value was at least the clip level
            est = sign * std::min(std::fabs(est), 4.0 * level);   // bound overshoot of unstable estimates
            const double y = orig[s + k] + strength * (est - orig[s + k]);
            if (y != x[s + k]) { x[s + k] = y; ++rep.samplesChanged; changed = true; }
        }
        rep.runsRepaired += changed;
    }
    return rep;
}

} // namespace cw::clean
