#include "core/residual/CounterWave.h"

#include "core/numerics/Stft.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <numbers>
#include <sstream>

namespace cw::residual {

char toLetter(Provenance p) noexcept { return static_cast<char>(p); }

const char* describe(Provenance p) noexcept {
    switch (p) {
    case Provenance::Deterministic: return "deterministic correction";
    case Provenance::Statistical: return "statistical estimation";
    case Provenance::ModelBased: return "model-based reconstruction";
    case Provenance::Generative: return "generatively synthesised";
    case Provenance::Uncertain: return "uncertain, needs review";
    case Provenance::Unrecoverable: return "not recoverable with current methods";
    }
    return "?";
}

std::expected<Provenance, std::string> parseProvenance(char c) {
    switch (c) {
    case 'A': case 'a': return Provenance::Deterministic;
    case 'B': case 'b': return Provenance::Statistical;
    case 'C': case 'c': return Provenance::ModelBased;
    case 'D': case 'd': return Provenance::Generative;
    case 'E': case 'e': return Provenance::Uncertain;
    case 'F': case 'f': return Provenance::Unrecoverable;
    default: return std::unexpected(std::string("unknown provenance class '") + c + "' (use A-F)");
    }
}

namespace {

double toDb(double num, double den) {
    if (num <= 0.0) return -400.0;
    if (den <= 0.0) return 400.0;
    return std::clamp(10.0 * std::log10(num / den), -400.0, 400.0);
}

double energy(const AudioBuffer& a) {
    double e = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (double v : a.channel(c)) e += v * v;
    return e;
}

double maxAbs(const AudioBuffer& a) {
    double m = 0.0;
    for (int c = 0; c < a.channels(); ++c)
        for (double v : a.channel(c)) m = std::max(m, std::fabs(v));
    return m;
}

void densify(const SparseChannel& s, std::vector<double>& out) {
    for (const auto& r : s.runs)
        for (std::size_t i = 0; i < r.v.size(); ++i) out[r.start + i] = r.v[i];
}

// Adds the sparse residual into 'acc'.
void accumulate(const SparseChannel& s, std::vector<double>& acc) {
    for (const auto& r : s.runs)
        for (std::size_t i = 0; i < r.v.size(); ++i) acc[r.start + i] += r.v[i];
}

// Octave band edges used for band reports: 0-63, 63-125, ... 8k-16k, 16k-Nyquist.
std::vector<double> octaveEdges(double fs) {
    std::vector<double> e{0.0};
    for (double f = 62.5; f < fs / 2.0; f *= 2.0) e.push_back(f);
    e.push_back(fs / 2.0);
    return e;
}

// Frame-by-frame spectra of several equally long signals (Hann window, 50% overlap), so per-tile
// statistics can be gathered for whole songs with memory proportional to one frame per signal.
class FrameSpectra {
public:
    FrameSpectra(std::size_t n, std::size_t signals) : n_(n), plan_(n), win_(n), spec_(signals, std::vector<std::complex<double>>(n)) {
        for (std::size_t i = 0; i < n; ++i) win_[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));
    }
    std::size_t size() const { return n_; }
    std::size_t hop() const { return n_ / 2; }
    // Frames lie fully inside the signal (a frame cut off by the end acts like a rectangular window and its
    // leakage would look like broadband changes); the last frame is aligned to the end of the signal.
    std::size_t frames(std::size_t length) const { return length <= n_ ? 1 : 1 + (length - n_ + hop() - 1) / hop(); }
    std::size_t start(std::size_t f, std::size_t length) const {
        if (length <= n_) return 0;
        return std::min(f * hop(), length - n_);
    }
    // fills spectrum s from samples [start, start+n) of x (zero beyond the end)
    void load(std::size_t s, const std::vector<double>& x, std::size_t start) {
        auto& b = spec_[s];
        for (std::size_t i = 0; i < n_; ++i) {
            const std::size_t k = start + i;
            b[i] = std::complex<double>(k < x.size() ? x[k] * win_[i] : 0.0, 0.0);
        }
        plan_.forward(b);
    }
    void clear(std::size_t s) { std::fill(spec_[s].begin(), spec_[s].end(), std::complex<double>(0.0, 0.0)); }
    const std::vector<std::complex<double>>& operator[](std::size_t s) const { return spec_[s]; }
private:
    std::size_t n_;
    stft::FftPlan plan_;
    std::vector<double> win_;
    std::vector<std::vector<std::complex<double>>> spec_;
};

std::size_t analysisSize(double fs) { return fs > 64000.0 ? 4096 : 2048; }

} // namespace

// ================================================================ ledger
CorrectionLedger::CorrectionLedger(const AudioBuffer& original) : original_(original), current_(original), inputEnergy_(energy(original)) {}

std::expected<void, std::string> CorrectionLedger::addStage(std::string id, std::string name, std::string engineId,
                                                            std::string engineVersion, Provenance provenance,
                                                            std::vector<std::pair<std::string, double>> parameters,
                                                            const AudioBuffer& before, const AudioBuffer& after) {
    if (!before.sameShape(current_) || !after.sameShape(current_))
        return std::unexpected("stage '" + id + "': audio shape differs from the ledger's");
    for (int c = 0; c < before.channels(); ++c)
        if (before.channel(c) != current_.channel(c))
            return std::unexpected("stage '" + id + "': its input is not the previous stage's output (bookkeeping would break)");
    StageRecord s;
    s.index = static_cast<int>(stages_.size()) + 1;
    s.id = std::move(id);
    s.name = std::move(name);
    s.engineId = std::move(engineId);
    s.engineVersion = std::move(engineVersion);
    s.provenance = provenance;
    s.parameters = std::move(parameters);
    const double fs = original_.sampleRate();
    const std::size_t regionGap = std::max<std::size_t>(1, static_cast<std::size_t>(0.010 * fs));
    for (int c = 0; c < after.channels(); ++c) {
        SparseChannel sc;
        const auto& a = after.channel(c);
        const auto& b = before.channel(c);
        const std::size_t N = a.size();
        std::size_t i = 0;
        while (i < N) {
            if (a[i] == b[i]) { ++i; continue; }
            // A run: extend while nonzero differences keep coming within 16 samples.
            SparseChannel::Run run;
            run.start = i;
            std::size_t last = i;
            std::size_t j = i;
            while (j < N && j <= last + 16) {
                if (a[j] != b[j]) last = j;
                ++j;
            }
            for (std::size_t k = i; k <= last; ++k) {
                const double d = a[k] - b[k];
                run.v.push_back(d);
                if (d != 0.0) {
                    ++sc.nonZero;
                    s.residualEnergy += d * d;
                    s.peak = std::max(s.peak, std::fabs(d));
                }
            }
            sc.runs.push_back(std::move(run));
            i = last + 1;
        }
        // Regions: runs merged across gaps shorter than 10 ms.
        for (const auto& r : sc.runs) {
            double pk = 0.0;
            for (double v : r.v) pk = std::max(pk, std::fabs(v));
            if (!s.regions.empty() && s.regions.back().channel == c &&
                s.regions.back().start + s.regions.back().length + regionGap >= r.start) {
                auto& g = s.regions.back();
                g.length = r.start + r.v.size() - g.start;
                g.peak = std::max(g.peak, pk);
            } else {
                s.regions.push_back({c, r.start, r.v.size(), pk});
            }
        }
        s.samplesChanged += sc.nonZero;
        s.residual.push_back(std::move(sc));
    }
    s.residualDbReInput = toDb(s.residualEnergy, inputEnergy_);
    stages_.push_back(std::move(s));
    current_ = after;
    return {};
}

AudioBuffer CorrectionLedger::stageResidual(int index) const {
    AudioBuffer r(original_.channels(), original_.frames(), original_.sampleRate());
    if (index < 1 || index > static_cast<int>(stages_.size())) return r;
    const auto& s = stages_[static_cast<std::size_t>(index - 1)];
    for (int c = 0; c < r.channels(); ++c) densify(s.residual[static_cast<std::size_t>(c)], r.channel(c));
    return r;
}

AudioBuffer CorrectionLedger::addedCorrection() const {
    AudioBuffer r(original_.channels(), original_.frames(), original_.sampleRate());
    for (int c = 0; c < r.channels(); ++c)
        for (std::size_t i = 0; i < r.frames(); ++i) r.channel(c)[i] = current_.channel(c)[i] - original_.channel(c)[i];
    return r;
}

AudioBuffer CorrectionLedger::removedDifference() const {
    AudioBuffer r(original_.channels(), original_.frames(), original_.sampleRate());
    for (int c = 0; c < r.channels(); ++c)
        for (std::size_t i = 0; i < r.frames(); ++i) r.channel(c)[i] = original_.channel(c)[i] - current_.channel(c)[i];
    return r;
}

Verification CorrectionLedger::verify() const {
    Verification v;
    // Tolerance: each stored residual r = a - b carries at most one rounding (<= eps/2 * |r|, and |r| <= |a| + |b|),
    // and rebuilding x + r1 + ... + rK adds one rounding per addition (<= eps/2 * |partial sum|). Every partial sum
    // and every stage output is bounded by M = max(|x|, |y_k|, |r_k|), so |error| <= 2 (K + 1) eps M.
    double M = maxAbs(original_);
    for (const auto& s : stages_) M = std::max(M, s.peak);
    M = std::max(M, maxAbs(current_));
    const double eps = std::numeric_limits<double>::epsilon();
    v.tolerance = 2.0 * static_cast<double>(stages_.size() + 1) * eps * std::max(M, 1e-300) * 2.0;
    for (int c = 0; c < original_.channels(); ++c) {
        std::vector<double> acc = original_.channel(c);
        for (const auto& s : stages_) accumulate(s.residual[static_cast<std::size_t>(c)], acc);
        const auto& y = current_.channel(c);
        for (std::size_t i = 0; i < acc.size(); ++i) v.maxAbsError = std::max(v.maxAbsError, std::fabs(acc[i] - y[i]));
        v.samplesChecked += acc.size();
    }
    v.pass = v.maxAbsError <= v.tolerance;
    char b[256];
    std::snprintf(b, sizeof b, "sum of %zu stage residuals vs (output - original): max error %.3g, tolerance %.3g -> %s", stages_.size(),
                  v.maxAbsError, v.tolerance, v.pass ? "PASS" : "FAIL");
    v.text = b;
    return v;
}

std::vector<Conflict> CorrectionLedger::conflicts(double tileThresholdDb) const {
    std::vector<Conflict> out;
    const std::size_t S = stages_.size();
    if (S < 2) return out;
    const std::size_t N = original_.frames();
    FrameSpectra fsx(analysisSize(original_.sampleRate()), S + 1);
    const std::size_t bins = fsx.size() / 2 + 1;
    const double thr = std::pow(10.0, tileThresholdDb / 10.0);
    // pair (a,b) a<b: tiles where b acted, tiles where both acted with opposite / same direction, and b's energy there.
    struct Acc { double actedB = 0, undo = 0, repeat = 0, eUndo = 0, eRepeat = 0; };
    std::vector<Acc> acc(S * S);
    double inE = 0.0;
    std::vector<double> dense(N);
    std::vector<std::vector<double>> res(S);
    for (int c = 0; c < original_.channels(); ++c) {
        for (std::size_t k = 0; k < S; ++k) {
            res[k].assign(N, 0.0);
            densify(stages_[k].residual[static_cast<std::size_t>(c)], res[k]);
        }
        const auto& x = original_.channel(c);
        const std::size_t F = fsx.frames(N);
        for (std::size_t f = 0; f < F; ++f) {
            const std::size_t st = fsx.start(f, N);
            fsx.load(0, x, st);
            bool any = false;
            for (std::size_t k = 0; k < S; ++k) {
                // skip silent residual frames cheaply
                bool nz = false;
                for (std::size_t i = st; i < std::min(N, st + fsx.size()) && !nz; ++i) nz = res[k][i] != 0.0;
                if (nz) { fsx.load(k + 1, res[k], st); any = true; }
                else fsx.clear(k + 1);
            }
            double frameE = 0.0;
            for (std::size_t q = 0; q < bins; ++q) frameE += std::norm(fsx[0][q]);
            inE += frameE;
            if (!any) continue;
            // A tile counts as "acted on" when the change is above the threshold relative to that tile of the input,
            // and not negligible for the frame as a whole (-80 dB re the frame's mean tile): otherwise window leakage
            // in nearly empty tiles between two corrections would look like overlap.
            const double tileFloor = 1e-8 * frameE / static_cast<double>(bins) + 1e-30;
            for (std::size_t q = 0; q < bins; ++q) {
                const double xe = std::max(std::norm(fsx[0][q]), tileFloor);
                for (std::size_t b2 = 1; b2 < S; ++b2) {
                    const auto& Rb = fsx[b2 + 1][q];
                    const double eb = std::norm(Rb);
                    if (eb <= thr * xe) continue;
                    for (std::size_t a2 = 0; a2 < b2; ++a2) {
                        auto& A = acc[a2 * S + b2];
                        A.actedB += 1.0;
                        const auto& Ra = fsx[a2 + 1][q];
                        const double ea = std::norm(Ra);
                        if (ea <= thr * xe) continue;
                        const double cosv = (Ra.real() * Rb.real() + Ra.imag() * Rb.imag()) / std::sqrt(ea * eb);
                        if (cosv < -0.5) { A.undo += 1.0; A.eUndo += eb; }
                        else if (cosv > 0.5) { A.repeat += 1.0; A.eRepeat += eb; }
                    }
                }
            }
        }
    }
    for (std::size_t a2 = 0; a2 < S; ++a2)
        for (std::size_t b2 = a2 + 1; b2 < S; ++b2) {
            const auto& A = acc[a2 * S + b2];
            if (A.actedB <= 0.0) continue;
            for (int kind = 0; kind < 2; ++kind) {
                const double n = kind == 0 ? A.undo : A.repeat;
                const double e = kind == 0 ? A.eUndo : A.eRepeat;
                const double frac = n / A.actedB;
                const double edb = toDb(e, inE);
                if (frac < 0.01 || edb < -70.0) continue;
                Conflict cf;
                cf.stageA = static_cast<int>(a2) + 1;
                cf.stageB = static_cast<int>(b2) + 1;
                cf.kind = kind == 0 ? ConflictKind::Undo : ConflictKind::Repeat;
                cf.sharedTileFraction = frac;
                cf.energyDbReInput = edb;
                char b[400];
                std::snprintf(b, sizeof b, "%s %s %s in %.1f%% of the places it acted (its change there: %.1f dB re song)",
                              stages_[b2].name.c_str(), kind == 0 ? "partly UNDID what" : "corrected again what",
                              (stages_[a2].name + " had changed").c_str(), 100.0 * frac, edb);
                cf.text = b;
                out.push_back(cf);
            }
        }
    return out;
}

std::vector<BandChange> CorrectionLedger::bandChanges() const {
    const double fs = original_.sampleRate();
    const auto edges = octaveEdges(fs);
    const std::size_t S = stages_.size(), B = edges.size() - 1, N = original_.frames();
    FrameSpectra fsx(analysisSize(fs), S + 2);
    const std::size_t bins = fsx.size() / 2 + 1;
    std::vector<std::size_t> band(bins);
    for (std::size_t q = 0; q < bins; ++q) {
        const double hz = static_cast<double>(q) * fs / static_cast<double>(fsx.size());
        std::size_t b = 0;
        while (b + 1 < B && hz >= edges[b + 1]) ++b;
        band[q] = b;
    }
    std::vector<double> inE(B, 0.0), totE(B, 0.0);
    std::vector<std::vector<double>> stE(S, std::vector<double>(B, 0.0));
    std::vector<double> total(N);
    std::vector<std::vector<double>> res(S);
    for (int c = 0; c < original_.channels(); ++c) {
        const auto& x = original_.channel(c);
        for (std::size_t i = 0; i < N; ++i) total[i] = current_.channel(c)[i] - x[i];
        for (std::size_t k = 0; k < S; ++k) {
            res[k].assign(N, 0.0);
            densify(stages_[k].residual[static_cast<std::size_t>(c)], res[k]);
        }
        for (std::size_t f = 0; f < fsx.frames(N); ++f) {
            const std::size_t st = fsx.start(f, N);
            fsx.load(0, x, st);
            fsx.load(1, total, st);
            for (std::size_t k = 0; k < S; ++k) fsx.load(k + 2, res[k], st);
            for (std::size_t q = 0; q < bins; ++q) {
                inE[band[q]] += std::norm(fsx[0][q]);
                totE[band[q]] += std::norm(fsx[1][q]);
                for (std::size_t k = 0; k < S; ++k) stE[k][band[q]] += std::norm(fsx[k + 2][q]);
            }
        }
    }
    std::vector<BandChange> out;
    for (std::size_t b = 0; b < B; ++b) {
        BandChange bc;
        bc.loHz = edges[b];
        bc.hiHz = edges[b + 1];
        double sum = 0.0;
        for (std::size_t k = 0; k < S; ++k) {
            bc.stageDb.push_back(toDb(stE[k][b], inE[b]));
            sum += stE[k][b];
        }
        bc.totalDb = toDb(totE[b], inE[b]);
        bc.sumOfStagesDb = toDb(sum, inE[b]);
        out.push_back(bc);
    }
    return out;
}

RollbackResult CorrectionLedger::rollback(const std::set<int>& rejectStages, const std::set<char>& rejectProvenance) const {
    RollbackResult r;
    r.audio = original_;
    std::set<char> rejP;
    for (char p : rejectProvenance) rejP.insert(static_cast<char>(std::toupper(static_cast<unsigned char>(p))));
    for (const auto& s : stages_) {
        const bool rej = rejectStages.count(s.index) || rejP.count(toLetter(s.provenance));
        (rej ? r.rejected : r.kept).push_back(s.index);
        if (rej) continue;
        for (int c = 0; c < r.audio.channels(); ++c) accumulate(s.residual[static_cast<std::size_t>(c)], r.audio.channel(c));
    }
    for (int rj : r.rejected)
        for (int k : r.kept)
            if (rj < k) r.approximate = true;
    std::ostringstream o;
    if (r.rejected.empty()) {
        o << "Nothing rejected: output rebuilt from all stage residuals.";
    } else {
        o << "Rejected stage(s):";
        for (int k : r.rejected) o << ' ' << k << " (" << stages_[static_cast<std::size_t>(k - 1)].name << ')';
        o << ". ";
        if (r.approximate)
            o << "Later stages were computed on audio that still contained the rejected changes, so this is an approximation "
                 "of running the chain without them.";
        else
            o << "No kept stage came after a rejected one, so this equals running the chain without them.";
    }
    r.text = o.str();
    return r;
}

// ================================================================ bounded correction
std::expected<AudioBuffer, std::string> applyBounded(const AudioBuffer& x, const AudioBuffer& cand,
                                                     const std::vector<std::vector<double>>& weights) {
    if (!x.sameShape(cand)) return std::unexpected("candidate and original differ in shape");
    if (!weights.empty() && weights.size() != 1 && weights.size() != static_cast<std::size_t>(x.channels()))
        return std::unexpected("weights: give one vector, or one per channel");
    for (const auto& w : weights)
        if (w.size() != x.frames()) return std::unexpected("weights: length differs from the audio");
    AudioBuffer y = x;
    for (int c = 0; c < x.channels(); ++c) {
        const std::vector<double>* w = weights.empty() ? nullptr : &weights[weights.size() == 1 ? 0 : static_cast<std::size_t>(c)];
        auto& yc = y.channel(c);
        const auto& xc = x.channel(c);
        const auto& sc = cand.channel(c);
        for (std::size_t i = 0; i < xc.size(); ++i) {
            const double wi = w ? std::clamp((*w)[i], 0.0, 1.0) : 1.0;
            if (wi == 0.0) continue; // exact pass-through
            yc[i] = wi == 1.0 ? sc[i] : xc[i] + wi * (sc[i] - xc[i]);
        }
    }
    return y;
}

std::vector<std::vector<double>> linkWeights(const std::vector<std::vector<double>>& per) {
    if (per.empty()) return {};
    std::vector<double> m(per[0].size(), 0.0);
    for (const auto& w : per)
        for (std::size_t i = 0; i < m.size() && i < w.size(); ++i) m[i] += std::clamp(w[i], 0.0, 1.0) / static_cast<double>(per.size());
    return std::vector<std::vector<double>>(per.size(), m);
}

std::expected<AudioBuffer, std::string> applyFrequencyMasked(const AudioBuffer& x, const AudioBuffer& cand,
                                                             const std::vector<std::pair<double, double>>& pts) {
    if (!x.sameShape(cand)) return std::unexpected("candidate and original differ in shape");
    if (pts.empty()) return std::unexpected("mask needs at least one (Hz, gain) point");
    for (std::size_t i = 1; i < pts.size(); ++i)
        if (!(pts[i].first > pts[i - 1].first)) return std::unexpected("mask points must have rising frequencies");
    auto maskAt = [&](double hz) {
        if (hz <= pts.front().first) return std::clamp(pts.front().second, 0.0, 1.0);
        if (hz >= pts.back().first) return std::clamp(pts.back().second, 0.0, 1.0);
        for (std::size_t i = 1; i < pts.size(); ++i)
            if (hz <= pts[i].first) {
                const double t = (hz - pts[i - 1].first) / (pts[i].first - pts[i - 1].first);
                return std::clamp(pts[i - 1].second + t * (pts[i].second - pts[i - 1].second), 0.0, 1.0);
            }
        return 1.0;
    };
    AudioBuffer y = x;
    const std::size_t n = analysisSize(x.sampleRate());
    for (int c = 0; c < x.channels(); ++c) {
        std::vector<double> corr(x.frames());
        bool any = false;
        for (std::size_t i = 0; i < corr.size(); ++i) { corr[i] = cand.channel(c)[i] - x.channel(c)[i]; any = any || corr[i] != 0.0; }
        if (!any) continue;
        auto s = stft::analyze(corr, x.sampleRate(), n, n / 4);
        std::vector<double> g(s.bins);
        for (std::size_t k = 0; k < s.bins; ++k) g[k] = maskAt(s.binHz(k));
        for (std::size_t f = 0; f < s.frames; ++f)
            for (std::size_t k = 0; k < s.bins; ++k) s.at(f, k) *= g[k];
        const auto cm = stft::synthesize(s);
        for (std::size_t i = 0; i < corr.size(); ++i) y.channel(c)[i] = x.channel(c)[i] + cm[i];
    }
    return y;
}

// ================================================================ candidate comparison
std::expected<CandidateComparison, std::string> compareCandidates(const AudioBuffer& x, const std::vector<AudioBuffer>& cands,
                                                                  const std::vector<std::string>& labels) {
    if (cands.empty()) return std::unexpected("no candidates");
    if (labels.size() != cands.size()) return std::unexpected("one label per candidate");
    for (const auto& c : cands)
        if (!c.sameShape(x)) return std::unexpected("a candidate differs in shape from the original");
    CandidateComparison out;
    const double fs = x.sampleRate();
    out.bandEdgesHz = octaveEdges(fs);
    const std::size_t B = out.bandEdgesHz.size() - 1, K = cands.size(), N = x.frames();
    FrameSpectra fsx(analysisSize(fs), K + 1);
    const std::size_t bins = fsx.size() / 2 + 1;
    std::vector<double> inE(B, 0.0);
    std::vector<std::vector<double>> bandE(K, std::vector<double>(B, 0.0));
    std::vector<double> norms(K, 0.0);
    std::vector<std::vector<double>> dots(K, std::vector<double>(K, 0.0));
    std::vector<std::vector<double>> corr(K, std::vector<double>(N));
    const double inEnergy = energy(x);
    for (std::size_t k = 0; k < K; ++k) {
        CandidateStats cs;
        cs.label = labels[k];
        out.candidates.push_back(cs);
    }
    for (int c = 0; c < x.channels(); ++c) {
        for (std::size_t k = 0; k < K; ++k)
            for (std::size_t i = 0; i < N; ++i) {
                corr[k][i] = cands[k].channel(c)[i] - x.channel(c)[i];
                out.candidates[k].peakChange = std::max(out.candidates[k].peakChange, std::fabs(corr[k][i]));
            }
        for (std::size_t a = 0; a < K; ++a)
            for (std::size_t b = a; b < K; ++b) {
                double d = 0.0;
                for (std::size_t i = 0; i < N; ++i) d += corr[a][i] * corr[b][i];
                dots[a][b] += d;
            }
        for (std::size_t f = 0; f < fsx.frames(N); ++f) {
            const std::size_t st = fsx.start(f, N);
            fsx.load(0, x.channel(c), st);
            for (std::size_t k = 0; k < K; ++k) fsx.load(k + 1, corr[k], st);
            for (std::size_t q = 0; q < bins; ++q) {
                const double hz = static_cast<double>(q) * fs / static_cast<double>(fsx.size());
                std::size_t b = 0;
                while (b + 1 < B && hz >= out.bandEdgesHz[b + 1]) ++b;
                inE[b] += std::norm(fsx[0][q]);
                for (std::size_t k = 0; k < K; ++k) bandE[k][b] += std::norm(fsx[k + 1][q]);
            }
        }
    }
    for (std::size_t k = 0; k < K; ++k) {
        norms[k] = dots[k][k];
        out.candidates[k].changeDbReInput = toDb(norms[k], inEnergy);
        for (std::size_t b = 0; b < B; ++b) out.candidates[k].octaveChangeDb.push_back(toDb(bandE[k][b], inE[b]));
    }
    out.residualCorrelation.assign(K, std::vector<double>(K, 0.0));
    for (std::size_t a = 0; a < K; ++a)
        for (std::size_t b = 0; b < K; ++b) {
            const double d = a <= b ? dots[a][b] : dots[b][a];
            const double den = std::sqrt(norms[a] * norms[b]);
            out.residualCorrelation[a][b] = den > 0.0 ? d / den : 0.0;
        }
    return out;
}

// ================================================================ reports
namespace {
std::string jesc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
        else o += c;
    }
    return o;
}
std::string num(double v, int p = 3) {
    if (!std::isfinite(v)) return "null";
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", p, v);
    return b;
}
} // namespace

std::string toJson(const CorrectionLedger& l) {
    const auto v = l.verify();
    const auto conf = l.conflicts();
    const auto bands = l.bandChanges();
    const double fs = l.original().sampleRate();
    std::ostringstream o;
    o << "{\n  \"engine\": \"cw.counterwave_core\",\n  \"sample_rate_hz\": " << num(fs, 0) << ",\n  \"channels\": " << l.original().channels()
      << ",\n  \"frames\": " << l.original().frames() << ",\n  \"verification\": {\"pass\": " << (v.pass ? "true" : "false")
      << ", \"max_abs_error\": " << v.maxAbsError << ", \"tolerance\": " << v.tolerance << ", \"text\": \"" << jesc(v.text) << "\"},\n";
    o << "  \"stages\": [";
    for (std::size_t i = 0; i < l.stages().size(); ++i) {
        const auto& s = l.stages()[i];
        o << (i ? ",\n    " : "\n    ") << "{\"index\": " << s.index << ", \"id\": \"" << jesc(s.id) << "\", \"name\": \"" << jesc(s.name)
          << "\", \"engine\": \"" << jesc(s.engineId) << "\", \"engine_version\": \"" << jesc(s.engineVersion) << "\", \"provenance\": \""
          << toLetter(s.provenance) << "\", \"provenance_text\": \"" << describe(s.provenance) << "\", \"residual_db_re_input\": "
          << num(s.residualDbReInput, 2) << ", \"peak\": " << num(s.peak, 6) << ", \"samples_changed\": " << s.samplesChanged
          << ", \"regions\": " << s.regions.size() << ", \"parameters\": {";
        for (std::size_t k = 0; k < s.parameters.size(); ++k)
            o << (k ? ", " : "") << "\"" << jesc(s.parameters[k].first) << "\": " << num(s.parameters[k].second, 6);
        o << "}, \"first_regions\": [";
        for (std::size_t k = 0; k < s.regions.size() && k < 50; ++k) {
            const auto& r = s.regions[k];
            o << (k ? ", " : "") << "{\"channel\": " << r.channel << ", \"start_s\": " << num(static_cast<double>(r.start) / fs, 4)
              << ", \"length_ms\": " << num(1000.0 * static_cast<double>(r.length) / fs, 2) << ", \"peak\": " << num(r.peak, 6) << "}";
        }
        o << "]}";
    }
    o << "\n  ],\n  \"conflicts\": [";
    for (std::size_t i = 0; i < conf.size(); ++i)
        o << (i ? ",\n    " : "\n    ") << "{\"stage_a\": " << conf[i].stageA << ", \"stage_b\": " << conf[i].stageB << ", \"kind\": \""
          << (conf[i].kind == ConflictKind::Undo ? "undo" : "repeat") << "\", \"shared_tile_fraction\": " << num(conf[i].sharedTileFraction, 4)
          << ", \"energy_db_re_input\": " << num(conf[i].energyDbReInput, 2) << ", \"text\": \"" << jesc(conf[i].text) << "\"}";
    o << "\n  ],\n  \"octave_bands\": [";
    for (std::size_t i = 0; i < bands.size(); ++i) {
        const auto& b = bands[i];
        o << (i ? ",\n    " : "\n    ") << "{\"lo_hz\": " << num(b.loHz, 1) << ", \"hi_hz\": " << num(b.hiHz, 1) << ", \"total_db\": " << num(b.totalDb, 2)
          << ", \"sum_of_stages_db\": " << num(b.sumOfStagesDb, 2) << ", \"stage_db\": [";
        for (std::size_t k = 0; k < b.stageDb.size(); ++k) o << (k ? ", " : "") << num(b.stageDb[k], 2);
        o << "]}";
    }
    o << "\n  ]\n}\n";
    return o.str();
}

std::string toPlainText(const CorrectionLedger& l) {
    std::ostringstream o;
    const auto v = l.verify();
    o << "CounterWave Core: what every stage changed\n";
    for (const auto& s : l.stages()) {
        char b[300];
        std::snprintf(b, sizeof b, "  %d. %-48s class %c (%s): %s\n", s.index, s.name.c_str(), toLetter(s.provenance), describe(s.provenance),
                      s.samplesChanged == 0 ? "changed nothing"
                                            : (num(s.residualDbReInput, 1) + " dB re song, " + std::to_string(s.regions.size()) + " regions").c_str());
        o << b;
    }
    o << "  Check: " << v.text << "\n";
    const auto conf = l.conflicts();
    if (conf.empty()) o << "  No stage undid or repeated another stage's correction.\n";
    for (const auto& c : conf) o << "  Overlap: " << c.text << "\n";
    return o.str();
}

} // namespace cw::residual
