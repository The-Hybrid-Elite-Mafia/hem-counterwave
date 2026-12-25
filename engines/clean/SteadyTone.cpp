#include "engines/clean/SteadyTone.h"

#include "core/numerics/Stft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>

namespace cw::clean {
namespace {

constexpr double kLoHz = 1500.0, kHiHz = 12000.0;
constexpr double kPeakDb = 10.0;       // a frame's peak must stand this far above its surroundings to be followed
constexpr double kLinkRel = 0.003;     // a line may move this much from one frame to the next
constexpr std::size_t kMaxGap = 6;     // frames a line may be hidden (a drum hit) before it is closed
constexpr double kMinSeconds = 3.0;    // played and sung notes of this length with no partner partials are rare; shorter lines are too often notes
constexpr double kMinCoverage = 0.70;
constexpr double kPitchRange = 0.006;  // +-0.6% around the middle pitch
constexpr double kMinExcessDb = 14.0;
constexpr double kLevelSpreadDb = 6.0; // 10th to 90th percentile of the line's own level
constexpr double kMinLevelDb = -34.0;  // the line's level against the whole song's (rms): fainter is left alone
constexpr double kLevelStepDb = 9.0;   // a line whose level jumps by more than this has become another line
constexpr double kPartnerDb = 15.0;    // a neighbouring partial is within this of the line's own level
constexpr double kPartnerSpreadDb = 9.0; // and holds its level (10th to 90th percentile), or at least as well as the line itself does
constexpr double kStepBins = 0.35;     // partials of one note stand at exact multiples: within this many bins (or 0.1%)
constexpr double kStepDb = 20.0;       // ... and are within this of the line's own level
constexpr double kTogetherDb = 8.0;    // a partner that starts and stops with the line: this much louder inside its life than just outside
constexpr long kLineHalfBins = 4;      // bins each side of the line that hold it (Hann main lobe + slow vibrato)
constexpr long kAroundBins = 24;       // bins each side used as "the spectrum around it"
constexpr std::size_t kMaxTones = 4;

std::size_t frameSize(double fs) { return fs > 50000.0 ? 16384 : 8192; }

std::vector<double> monoOf(const AudioBuffer& a) {
    std::vector<double> m(a.frames(), 0.0);
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) m[i] += a.channel(c)[i];
    const double s = 1.0 / static_cast<double>(std::max(1, a.channels()));
    for (double& v : m) v *= s;
    return m;
}

double medianOf(std::vector<double>& v) {
    if (v.empty()) return 0.0;
    const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

double percentileOf(std::vector<double> v, double p) {
    if (v.empty()) return 0.0;
    const auto at = v.begin() + static_cast<std::ptrdiff_t>(p * static_cast<double>(v.size() - 1));
    std::nth_element(v.begin(), at, v.end());
    return *at;
}

// dB level of every bin's surroundings: the median over +-1/6 octave, worked out every 8th bin.
void surroundings(const std::vector<double>& db, std::size_t k0, std::size_t k1, std::vector<double>& bg, std::vector<double>& win) {
    constexpr std::size_t step = 8;
    double last = 0.0;
    for (std::size_t k = k0; k <= k1; ++k) {
        if ((k - k0) % step == 0) {
            const auto lo = static_cast<std::size_t>(static_cast<double>(k) / 1.122);
            const auto hi = std::min(db.size() - 1, static_cast<std::size_t>(static_cast<double>(k) * 1.122) + 1);
            win.clear();
            for (std::size_t j = lo; j <= hi; j += 2) win.push_back(db[j]);
            last = medianOf(win);
        }
        bg[k] = last;
    }
}

struct Point {
    std::size_t frame = 0;
    double hz = 0.0, excessDb = 0.0, levelDb = 0.0;
};
struct Track {
    std::vector<Point> pts;
    double sumHz = 0.0, sumDb = 0.0; // of all points: the line's middle pitch and level so far
    void add(const Point& p) { pts.push_back(p); sumHz += p.hz; sumDb += p.levelDb; }
    double middleHz() const { return sumHz / static_cast<double>(pts.size()); }
    double middleDb() const { return sumDb / static_cast<double>(pts.size()); }
};

// A clear peak of the averaged spectrum near bin position c (+-0.6%), within kPartnerDb of 'refDb'.
bool clearPeakNear(const std::vector<double>& db, const std::vector<double>& bg, double c, double refDb) {
    const double tol = std::max(2.0, 0.006 * c);
    if (c - tol < 3.0 || c + tol + 3.0 >= static_cast<double>(db.size())) return false;
    for (auto q = static_cast<std::size_t>(c - tol); q <= static_cast<std::size_t>(c + tol); ++q)
        if (db[q] >= db[q - 1] && db[q] >= db[q + 1] && db[q] > refDb - kPartnerDb && db[q] - bg[q] >= 8.0) return true;
    return false;
}

} // namespace

std::vector<SteadyTone> findSteadyTones(const AudioBuffer& in) {
    std::vector<SteadyTone> out;
    const double fs = in.sampleRate();
    if (in.channels() < 1 || !(fs >= 22050.0)) return out;
    const std::size_t n = frameSize(fs), hop = n / 4;
    if (static_cast<double>(in.frames()) < kMinSeconds * fs + static_cast<double>(n)) return out;
    const auto S = stft::analyze(monoOf(in), fs, n, hop);
    const double binHz = fs / static_cast<double>(n);
    const std::size_t top = S.bins - 1;
    const auto k0 = static_cast<std::size_t>(kLoHz / binHz);
    const auto k1 = std::min(top - 8, static_cast<std::size_t>(std::min(kHiHz, 0.45 * fs) / binHz));
    if (k1 <= k0 + 64) return out;
    double songPower = 0.0;
    {
        const auto m = monoOf(in);
        for (double v : m) songPower += v * v;
        songPower /= static_cast<double>(std::max<std::size_t>(1, m.size()));
    }
    // a sine of the song's rms reads (rms * sqrt(2) * n / 4)^2 at the top of its line (Hann window)
    const double songLineDb = 10.0 * std::log10(songPower * 2.0 * static_cast<double>(n) * static_cast<double>(n) / 16.0 + 1e-30);
    // the note test looks down to 55 Hz and up to three times the line
    std::vector<double> db(S.bins), bg(S.bins, 0.0), win;
    std::vector<Track> tracks;
    std::vector<std::size_t> openIdx;
    struct Peak { double hz, excessDb, levelDb; };
    std::vector<Peak> peaks;
    for (std::size_t f = 0; f < S.frames; ++f) {
        for (std::size_t k = 0; k < S.bins; ++k) db[k] = 10.0 * std::log10(std::norm(S.at(f, k)) + 1e-30);
        surroundings(db, k0, k1, bg, win);
        peaks.clear();
        for (std::size_t k = k0; k <= k1; ++k) {
            if (db[k] - bg[k] < kPeakDb) continue;
            bool isTop = true;
            for (std::size_t j = k - 3; j <= k + 3 && isTop; ++j) isTop = db[j] <= db[k];
            if (!isTop) continue;
            const double a = db[k - 1], b = db[k], c = db[k + 1], den = a - 2.0 * b + c;
            const double off = den < -1e-9 ? std::clamp(0.5 * (a - c) / den, -0.5, 0.5) : 0.0;
            peaks.push_back({(static_cast<double>(k) + off) * binHz, db[k] - bg[k], db[k]});
        }
        std::sort(peaks.begin(), peaks.end(), [](const Peak& a, const Peak& b) { return a.excessDb > b.excessDb; });
        std::vector<unsigned char> used(openIdx.size(), 0);
        for (const auto& p : peaks) {
            const double tol = std::max(1.5 * binHz, kLinkRel * p.hz);
            std::size_t best = openIdx.size();
            double bestD = tol;
            for (std::size_t i = 0; i < openIdx.size(); ++i) {
                if (used[i]) continue;
                const Track& tr = tracks[openIdx[i]];
                const double d = std::fabs(tr.pts.back().hz - p.hz);
                // a steady line stays near its own middle: it cannot be led away step by step onto another line
                if (tr.pts.size() >= 8 && std::fabs(p.hz - tr.middleHz()) > kPitchRange * tr.middleHz()) continue;
                // ... and holds its level: when the level jumps, another sound has taken the place over (a whistle
                // starting on top of a faint partial, or ending on one)
                if (tr.pts.size() >= 4 && std::fabs(p.levelDb - tr.middleDb()) > kLevelStepDb) continue;
                if (d <= bestD) { bestD = d; best = i; }
            }
            if (best < openIdx.size()) {
                used[best] = 1;
                tracks[openIdx[best]].add({f, p.hz, p.excessDb, p.levelDb});
            } else {
                tracks.push_back({});
                tracks.back().add({f, p.hz, p.excessDb, p.levelDb});
                openIdx.push_back(tracks.size() - 1);
                used.push_back(1);
            }
        }
        std::erase_if(openIdx, [&](std::size_t i) { return f - tracks[i].pts.back().frame >= kMaxGap; });
    }

    const double frameSec = static_cast<double>(hop) / fs;
    std::vector<double> tmp, mean(S.bins), meanDb(S.bins), meanBg(S.bins, 0.0);
    for (const auto& t : tracks) {
        const std::size_t first = t.pts.front().frame, last = t.pts.back().frame, span = last - first + 1;
        if (static_cast<double>(span) * frameSec < kMinSeconds) continue;
        if (static_cast<double>(t.pts.size()) < kMinCoverage * static_cast<double>(span)) continue;
        tmp.clear();
        for (const auto& p : t.pts) tmp.push_back(p.hz);
        const double hz = medianOf(tmp);
        const auto [mn, mx] = std::minmax_element(tmp.begin(), tmp.end());
        if (*mn < hz * (1.0 - kPitchRange) || *mx > hz * (1.0 + kPitchRange)) continue;
        const double loHz = *mn, hiHz = *mx;
        tmp.clear();
        for (const auto& p : t.pts) tmp.push_back(p.excessDb);
        const double excess = medianOf(tmp);
        if (excess < kMinExcessDb) continue;
        tmp.clear();
        for (const auto& p : t.pts) tmp.push_back(p.levelDb);
        const double level = percentileOf(tmp, 0.5);
        if (percentileOf(tmp, 0.9) - percentileOf(tmp, 0.1) > kLevelSpreadDb) continue;
        if (level - songLineDb < kMinLevelDb) continue;
        // Not a partial of a note. Looked up in the spectrum averaged over the line's life, where a held note's
        // partials are steady lines too. For every series the line could belong to (as partial 1 to 40 of a
        // fundamental of 55 Hz or more): are its neighbours there, about as loud as the line itself and held like
        // it? The partials next to it (h-1 and h+1), or, for a sound with odd partials only, the next but one
        // (h-2 and h+2).
        std::fill(mean.begin(), mean.end(), 0.0);
        for (std::size_t f = first; f <= last; ++f)
            for (std::size_t k = 0; k < S.bins; ++k) mean[k] += std::norm(S.at(f, k));
        for (std::size_t k = 0; k < S.bins; ++k) meanDb[k] = 10.0 * std::log10(mean[k] / static_cast<double>(span) + 1e-30);
        const auto n0 = std::max<std::size_t>(4, static_cast<std::size_t>(50.0 / binHz));
        const auto n1 = std::min(top - 8, static_cast<std::size_t>(std::min(5.1 * hz, 0.48 * fs) / binHz));
        surroundings(meanDb, n0, n1, meanBg, win);
        const double kc = hz / binHz;
        // how much the loudest bin within +-0.6% of bin position c goes up and down over the line's life
        const auto spreadAt = [&](double c) {
            const double tol = std::max(2.0, 0.006 * c);
            tmp.clear();
            for (std::size_t f = first; f <= last; ++f) {
                double m = 0.0;
                for (auto q = static_cast<std::size_t>(c - tol); q <= static_cast<std::size_t>(c + tol); ++q) m = std::max(m, std::norm(S.at(f, q)));
                tmp.push_back(10.0 * std::log10(m + 1e-30));
            }
            return percentileOf(tmp, 0.9) - percentileOf(tmp, 0.1);
        };
        // In a real song the drums and the other notes shake every line: the 7th partial of a held chord went up and down
        // by 12 dB when measured this way, and its neighbours by 11 and 12. So the neighbours are compared with the line itself.
        const double steady = std::max(kPartnerSpreadDb, spreadAt(kc));
        bool note = false;
        for (int h = 1; h <= 40 && !note; ++h) {
            const double f0 = kc / h;
            if (f0 * binHz < 55.0) break;
            const auto at = [&](int j) {
                if (j < 1 || f0 * j > static_cast<double>(n1) || !clearPeakNear(meanDb, meanBg, f0 * j, level)) return false;
                // ... and held like the line itself: the partials of one note sound together. A line that only
                // comes and goes there (plucked or struck notes on the same pitch) is not this line's partner.
                return spreadAt(f0 * j) <= steady;
            };
            if (h == 1) note = (at(2) && at(3)) || (at(3) && at(5));
            else note = (at(h - 1) && at(h + 1)) || (h > 2 && at(h - 2) && at(h + 2));
        }
        // The top partial of a note has no neighbour above it, and in a real song one neighbour is often covered. So also: do
        // partials of a series stand in exact step with the line? A whistle has no reason to fit any series that well.
        const auto inStep = [&](double c) {
            if (c < 6.0 || c + 6.0 > static_cast<double>(n1)) return false;
            const double tol = std::max(kStepBins, 0.001 * c);
            for (auto q = static_cast<std::size_t>(std::ceil(c - tol - 0.5)); q <= static_cast<std::size_t>(c + tol + 0.5); ++q) {
                const double x = meanDb[q - 1], y = meanDb[q], z = meanDb[q + 1], den = x - 2.0 * y + z;
                if (y < x || y < z || y - meanBg[q] < 8.0 || y < level - kStepDb) continue;
                const double off = den < -1e-9 ? std::clamp(0.5 * (x - z) / den, -0.5, 0.5) : 0.0;
                if (std::fabs(static_cast<double>(q) + off - c) <= tol) return true;
            }
            return false;
        };
        // Does what stands at bin position c start and stop with the line?
        const auto together = [&](double c) {
            const double tol = std::max(1.0, 0.002 * c);
            const auto levelIn = [&](std::ptrdiff_t from, std::ptrdiff_t to) { // frames [from, to); -1: outside the song
                double e = 0.0, count = 0.0;
                for (auto f = std::max<std::ptrdiff_t>(0, from); f < std::min(static_cast<std::ptrdiff_t>(S.frames), to); ++f) {
                    double m = 0.0;
                    for (auto q = static_cast<std::size_t>(c - tol); q <= static_cast<std::size_t>(c + tol + 1.0); ++q) m = std::max(m, std::norm(S.at(static_cast<std::size_t>(f), q)));
                    e += m;
                    count += 1.0;
                }
                return count > 0.0 ? e / count : -1.0;
            };
            const auto a = static_cast<std::ptrdiff_t>(first), b = static_cast<std::ptrdiff_t>(last);
            const double before = levelIn(a - 8, a - 3), start = levelIn(a + 2, a + 10), end = levelIn(b - 9, b - 1), after = levelIn(b + 4, b + 9);
            const double much = std::pow(10.0, kTogetherDb / 10.0);
            return before >= 0.0 && after >= 0.0 && start > much * before && end > much * after;
        };
        for (int h = 1; h <= 16 && !note; ++h) {
            const double f0 = kc / h;
            if (f0 * binHz < 80.0) break;
            const auto there = [&](int j) { return j >= 1 && inStep(f0 * j); };
            // the three below it (or as many as there are), all of them or the odd ones only
            if (h == 2) note = there(1) && there(3);
            if (h >= 3) note = there(h - 1) && there(h - 2) && (h < 4 || there(h - 3));
            if (!note && h >= 5 && h % 2 == 1) note = there(h - 2) && there(h - 4) && (h < 7 || there(h - 6));
            // or five and more of the series, two in three of those that could be there
            int have = 0, could = 0;
            for (int j = 1; j <= h + 3; ++j)
                if (j != h && f0 * j >= 6.0) { ++could; have += there(j); }
            note = note || (have >= 5 && 3 * have >= 2 * could);
            // or a single one that is held like the line and starts and stops with it
            for (int j = 1; j <= h + 3 && !note && h <= 10; ++j) note = j != h && there(j) && spreadAt(f0 * j) <= steady && together(f0 * j);
        }
        if (note) continue;
        SteadyTone s;
        s.hz = hz;
        s.loHz = loHz;
        s.hiHz = hiHz;
        s.excessDb = excess;
        s.firstFrame = first;
        s.startSec = static_cast<double>(first) * frameSec;
        s.endSec = static_cast<double>(last + 1) * frameSec;
        s.frameHz.assign(span, 0.0f);
        for (const auto& p : t.pts) s.frameHz[p.frame - first] = static_cast<float>(p.hz);
        for (std::size_t i = 1; i < span; ++i) // a hidden frame takes the pitch before it
            if (s.frameHz[i] == 0.0f) s.frameHz[i] = s.frameHz[i - 1];
        out.push_back(std::move(s));
    }
    std::sort(out.begin(), out.end(), [](const SteadyTone& a, const SteadyTone& b) { return a.excessDb > b.excessDb; });
    if (out.size() > kMaxTones) out.resize(kMaxTones);
    return out;
}

void removeSteadyTones(AudioBuffer& io, const std::vector<SteadyTone>& tones, double share) {
    share = std::clamp(share, 0.0, 1.0);
    const double fs = io.sampleRate();
    if (tones.empty() || share <= 0.0 || !(fs > 0.0)) return;
    const std::size_t n = frameSize(fs), hop = n / 4;
    const double binHz = fs / static_cast<double>(n);
    std::vector<double> around;
    for (int c = 0; c < io.channels(); ++c) {
        auto S = stft::analyze(io.channel(c), fs, n, hop);
        bool changed = false;
        for (const auto& t : tones) {
            if (t.frameHz.empty()) continue;
            // two frames either side: the frames in which the tone fades in and out hold part of it too
            const std::size_t fa = t.firstFrame >= 2 ? t.firstFrame - 2 : 0;
            const std::size_t fb = std::min(S.frames, t.firstFrame + t.frameHz.size() + 2);
            for (std::size_t f = fa; f < fb; ++f) {
                const std::size_t i = f < t.firstFrame ? 0 : std::min(t.frameHz.size() - 1, f - t.firstFrame);
                const long kc = std::lround(static_cast<double>(t.frameHz[i]) / binHz);
                const long lo = kc - kLineHalfBins, hi = kc + kLineHalfBins;
                if (lo - kAroundBins < 1 || hi + kAroundBins >= static_cast<long>(S.bins)) continue;
                around.clear();
                for (long k = lo - kAroundBins; k < lo; ++k) around.push_back(std::abs(S.at(f, static_cast<std::size_t>(k))));
                for (long k = hi + 1; k <= hi + kAroundBins; ++k) around.push_back(std::abs(S.at(f, static_cast<std::size_t>(k))));
                const double level = medianOf(around);
                for (long k = lo; k <= hi; ++k) {
                    auto& X = S.at(f, static_cast<std::size_t>(k));
                    const double m = std::abs(X);
                    if (m > level && m > 0.0) {
                        X *= std::pow(std::max(level, 1e-12 * m) / m, share);
                        changed = true;
                    }
                }
            }
        }
        if (changed) io.channel(c) = stft::synthesize(S);
    }
}

} // namespace cw::clean
