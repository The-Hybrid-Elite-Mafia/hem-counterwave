#include "core/preservation/MusicalDna.h"

#include "core/numerics/Parallel.h"
#include "core/numerics/Stft.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <numbers>
#include <numeric>
#include <sstream>
#include <thread>

namespace cw::dna {

namespace {

using cplx = std::complex<double>;

double toDb(double e) { return 10.0 * std::log10(std::max(e, 1e-30)); }

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    std::size_t k = static_cast<std::size_t>(std::ceil(q * static_cast<double>(v.size())));
    k = std::clamp<std::size_t>(k, 1, v.size()) - 1;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

double mean(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    return std::accumulate(v.begin(), v.end(), 0.0) / static_cast<double>(v.size());
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::size_t frameCount(std::size_t n, std::size_t hop) {
    if (n == 0) return 0;
    return (n - 1 + hop - 1) / hop + 1; // last frame centre >= n - 1
}

int resolveThreads(int t) {
    if (t > 0) return t;
    const unsigned h = std::thread::hardware_concurrency();
    return h == 0 ? 1 : static_cast<int>(std::min(h, 16u));
}

// YIN on a window using a shared FFT plan of size >= n + n/2 (power of two).
std::pair<double, double> yinCore(const double* x, std::size_t n, double fs, double minHz, double maxHz, double threshold,
                                  const stft::FftPlan& plan, std::vector<cplx>& A, std::vector<cplx>& B, std::vector<double>& d,
                                  std::vector<double>& prefix) {
    const std::size_t W = n / 2;
    const std::size_t tauMax = std::min<std::size_t>(static_cast<std::size_t>(std::floor(fs / minHz)), W);
    const std::size_t tauMin = std::max<std::size_t>(2, static_cast<std::size_t>(std::floor(fs / maxHz)));
    if (tauMax <= tauMin + 2) return {0.0, 1.0};
    double e0 = 0.0;
    for (std::size_t j = 0; j < W; ++j) e0 += x[j] * x[j];
    if (e0 < 1e-12) return {0.0, 1.0};
    const std::size_t F = plan.size();
    A.assign(F, cplx(0.0, 0.0));
    B.assign(F, cplx(0.0, 0.0));
    for (std::size_t j = 0; j < W; ++j) A[j] = x[j];
    for (std::size_t j = 0; j < n; ++j) B[j] = x[j];
    plan.forward(A);
    plan.forward(B);
    for (std::size_t k = 0; k < F; ++k) A[k] = std::conj(A[k]) * B[k];
    plan.inverse(A); // A[tau] = sum_j x[j] x[j + tau]
    prefix.assign(n + 1, 0.0);
    for (std::size_t j = 0; j < n; ++j) prefix[j + 1] = prefix[j] + x[j] * x[j];
    d.assign(tauMax + 2, 0.0);
    // d'(tau): cumulative mean normalised difference.
    double running = 0.0;
    d[0] = 1.0;
    for (std::size_t tau = 1; tau <= tauMax + 1 && tau + W <= n; ++tau) {
        const double et = prefix[tau + W] - prefix[tau];
        const double diff = std::max(0.0, e0 + et - 2.0 * A[tau].real());
        running += diff;
        d[tau] = running > 0.0 ? diff * static_cast<double>(tau) / running : 1.0;
    }
    const std::size_t last = std::min(tauMax, n - W);
    std::size_t tau = 0;
    for (std::size_t t = tauMin; t <= last; ++t) {
        if (d[t] < threshold) {
            while (t + 1 <= last && d[t + 1] < d[t]) ++t;
            tau = t;
            break;
        }
    }
    if (tau == 0) {
        tau = tauMin;
        for (std::size_t t = tauMin; t <= last; ++t)
            if (d[t] < d[tau]) tau = t;
    }
    double shift = 0.0;
    if (tau >= 1 && tau + 1 <= last) {
        const double den = d[tau - 1] - 2.0 * d[tau] + d[tau + 1];
        if (std::fabs(den) > 1e-12) {
            const double s = 0.5 * (d[tau - 1] - d[tau + 1]) / den;
            if (std::fabs(s) < 1.0) shift = s;
        }
    }
    return {fs / (static_cast<double>(tau) + shift), std::max(0.0, d[tau])};
}

std::size_t pow2AtLeast(std::size_t n) {
    std::size_t p = 4;
    while (p < n) p <<= 1;
    return p;
}

int bandOfFreq(const std::vector<Band>& bands, double f) {
    for (std::size_t b = 0; b < bands.size(); ++b)
        if (f >= bands[b].loHz && f < bands[b].hiHz) return static_cast<int>(b);
    return -1;
}

std::size_t nearestBand(const std::vector<Band>& bands, double f) {
    if (bands.empty()) return 0;
    if (f < bands.front().loHz) return 0;
    for (std::size_t b = 0; b < bands.size(); ++b)
        if (f < bands[b].hiHz) return b;
    return bands.size() - 1;
}

const char* criterionName(const std::string& id) {
    static const std::map<std::string, const char*> names = {
        {"intelligibility", "Vocal intelligibility (word clarity)"},
        {"pitch", "Pitch of the melody"},
        {"voicing", "Sung and played notes kept"},
        {"vibrato", "Natural vibrato and pitch movement"},
        {"formant", "Voice character (formants)"},
        {"attack_low", "Kick and bass attacks"},
        {"attack_mid", "Pick and instrument attacks"},
        {"attack_high", "Drum transients (top end)"},
        {"bass", "Bass fundamentals"},
        {"timing", "Rhythmic timing"},
        {"tempo", "Tempo"},
        {"harmony", "Harmony and chords"},
        {"dynamics_range", "Dynamic range"},
        {"dynamics_contour", "Musical dynamics (loud and soft shape)"},
        {"stereo_level", "Stereo positions"},
        {"stereo_corr", "Stereo width"},
        {"ambience", "Room and reverb tails"},
        {"distortion_crest", "Intentional distortion (punch and crest)"},
        {"distortion_texture", "Intentional distortion (grit texture)"},
        {"timbre", "Instrument tone (timbre)"},
        {"balance", "Low, mid and high balance"},
        {"user_protected", "Your protected regions"},
    };
    auto it = names.find(id);
    return it == names.end() ? "?" : it->second;
}

const char* criterionUnit(const std::string& id) {
    if (id == "intelligibility" || id == "harmony" || id == "stereo_corr") return "loss (0..1)";
    if (id == "pitch" || id == "vibrato") return "cents";
    if (id == "voicing" || id == "attack_low" || id == "attack_mid" || id == "attack_high" || id == "tempo") return "%";
    if (id == "timing") return "ms";
    return "dB";
}

bool knownCriterion(const std::string& id) {
    for (const char* c : kCriteria)
        if (id == c) return true;
    return false;
}

// Energy of (a - b) (or of a alone when b is null) inside [s0, s1) samples and [loHz, hiHz), via Hann frames, hop n/2.
double regionBandEnergy(const AudioBuffer& a, const AudioBuffer* b, std::size_t s0, std::size_t s1, double loHz, double hiHz,
                        std::size_t n) {
    if (s1 <= s0) return 0.0;
    const double fs = a.sampleRate();
    const stft::FftPlan plan(n);
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));
    const std::size_t hop = n / 2;
    std::vector<cplx> X(n);
    double e = 0.0;
    const bool full = loHz <= 0.0 && hiHz <= 0.0;
    for (int c = 0; c < a.channels(); ++c) {
        const auto& xa = a.channel(c);
        if (full) {
            for (std::size_t i = s0; i < s1 && i < a.frames(); ++i) {
                const double v = b ? xa[i] - b->channel(c)[i] : xa[i];
                e += v * v;
            }
            continue;
        }
        for (std::size_t st = s0; st < s1; st += hop) {
            for (std::size_t i = 0; i < n; ++i) {
                const std::size_t k = st + i;
                double v = 0.0;
                if (k < s1 && k < a.frames()) v = b ? xa[k] - b->channel(c)[k] : xa[k];
                X[i] = cplx(v * w[i], 0.0);
            }
            plan.forward(X);
            for (std::size_t k = 1; k <= n / 2; ++k) {
                const double f = static_cast<double>(k) * fs / static_cast<double>(n);
                if (f >= loHz && (hiHz <= 0.0 || f < hiHz)) e += std::norm(X[k]);
            }
        }
    }
    return e;
}

} // namespace

// ------------------------------------------------------------------ profiles

const char* toString(Profile p) noexcept {
    switch (p) {
    case Profile::FullMix: return "Full mix";
    case Profile::Vocals: return "Vocals";
    case Profile::Drums: return "Drums";
    case Profile::Bass: return "Bass";
    case Profile::Guitars: return "Guitars";
    case Profile::Keys: return "Keys";
    case Profile::Synth: return "Synth";
    case Profile::Orchestral: return "Orchestral";
    }
    return "?";
}

std::expected<Profile, std::string> parseProfile(const std::string& name) {
    const std::string n = lower(name);
    if (n == "mix" || n == "full" || n == "fullmix" || n == "full-mix" || n == "auto") return Profile::FullMix;
    if (n == "vocals" || n == "vocal" || n == "voice") return Profile::Vocals;
    if (n == "drums" || n == "drum" || n == "percussion") return Profile::Drums;
    if (n == "bass" || n == "808") return Profile::Bass;
    if (n == "guitars" || n == "guitar") return Profile::Guitars;
    if (n == "keys" || n == "keyboard" || n == "piano") return Profile::Keys;
    if (n == "synth" || n == "synths") return Profile::Synth;
    if (n == "orchestral" || n == "strings" || n == "orchestra") return Profile::Orchestral;
    return std::unexpected("unknown profile '" + name + "' (use mix, vocals, drums, bass, guitars, keys, synth, orchestral)");
}

Profile profileForLabel(const std::string& label) {
    const std::string l = lower(label);
    auto has = [&](const char* s) { return l.find(s) != std::string::npos; };
    if (has("vocal") || has("voice") || has("vox")) return Profile::Vocals;
    if (has("drum") || has("perc")) return Profile::Drums;
    if (has("808") || has("bass")) return Profile::Bass;
    if (has("guitar")) return Profile::Guitars;
    if (has("key") || has("piano") || has("organ")) return Profile::Keys;
    if (has("synth") || has("fx")) return Profile::Synth;
    if (has("string") || has("brass") || has("wood") || has("orch")) return Profile::Orchestral;
    return Profile::FullMix;
}

ProfileLimits defaultLimits(Profile p) {
    ProfileLimits L;
    auto& m = L.limit;
    // Shared by every profile.
    m["dynamics_range"] = 0.5;
    m["dynamics_contour"] = 1.0;
    m["stereo_level"] = 1.0;
    m["stereo_corr"] = 0.05;
    m["timing"] = 0.5;
    m["balance"] = 0.75;
    m["user_protected"] = -40.0;
    switch (p) {
    case Profile::FullMix:
        m["intelligibility"] = 0.02; m["pitch"] = 10.0; m["voicing"] = 5.0; m["vibrato"] = 5.0; m["formant"] = 1.0;
        m["attack_low"] = 15.0; m["attack_mid"] = 15.0; m["attack_high"] = 25.0; m["bass"] = 0.5; m["tempo"] = 1.0;
        m["harmony"] = 0.02; m["ambience"] = 1.0; m["distortion_crest"] = 0.5; m["distortion_texture"] = 1.0; m["timbre"] = 1.5;
        L.maskTransient = 0.8; L.maskHarmonic = 0.5; L.maskBass = 1.0;
        break;
    case Profile::Vocals:
        m["intelligibility"] = 0.01; m["pitch"] = 5.0; m["voicing"] = 3.0; m["vibrato"] = 3.0; m["formant"] = 0.75;
        m["attack_mid"] = 20.0; m["attack_high"] = 30.0; m["ambience"] = 1.0; m["distortion_crest"] = 0.5;
        m["distortion_texture"] = 1.0; m["timbre"] = 1.0;
        L.maskTransient = 0.6; L.maskHarmonic = 0.9; L.maskBass = 0.0;
        break;
    case Profile::Drums:
        m["attack_low"] = 8.0; m["attack_mid"] = 10.0; m["attack_high"] = 10.0; m["bass"] = 0.5; m["timing"] = 0.2; m["tempo"] = 0.5;
        m["ambience"] = 1.0; m["distortion_crest"] = 0.5; m["distortion_texture"] = 1.0; m["timbre"] = 1.5;
        L.maskTransient = 1.0; L.maskHarmonic = 0.0; L.maskBass = 0.8;
        break;
    case Profile::Bass:
        m["attack_low"] = 10.0; m["attack_mid"] = 15.0; m["bass"] = 0.3; m["distortion_crest"] = 0.5; m["distortion_texture"] = 1.0;
        m["timbre"] = 1.0;
        L.maskTransient = 0.8; L.maskHarmonic = 0.0; L.maskBass = 1.0;
        break;
    case Profile::Guitars:
        m["pitch"] = 10.0; m["voicing"] = 5.0; m["vibrato"] = 5.0; m["attack_low"] = 15.0; m["attack_mid"] = 10.0; m["attack_high"] = 20.0;
        m["harmony"] = 0.02; m["ambience"] = 1.0; m["distortion_crest"] = 0.5; m["distortion_texture"] = 1.0; m["timbre"] = 1.5;
        L.maskTransient = 1.0; L.maskHarmonic = 0.6; L.maskBass = 0.5;
        break;
    case Profile::Keys:
        m["pitch"] = 10.0; m["voicing"] = 5.0; m["attack_low"] = 15.0; m["attack_mid"] = 12.0; m["attack_high"] = 25.0;
        m["harmony"] = 0.01; m["ambience"] = 1.0; m["timbre"] = 1.5;
        L.maskTransient = 0.8; L.maskHarmonic = 0.6; L.maskBass = 0.5;
        break;
    case Profile::Synth:
        m["pitch"] = 10.0; m["voicing"] = 5.0; m["vibrato"] = 5.0; m["attack_low"] = 15.0; m["attack_mid"] = 15.0; m["harmony"] = 0.02;
        m["ambience"] = 1.0; m["distortion_crest"] = 0.5; m["distortion_texture"] = 0.75; m["timbre"] = 1.0;
        L.maskTransient = 0.6; L.maskHarmonic = 0.6; L.maskBass = 0.5;
        break;
    case Profile::Orchestral:
        m["pitch"] = 8.0; m["voicing"] = 5.0; m["vibrato"] = 3.0; m["attack_mid"] = 15.0; m["harmony"] = 0.02; m["ambience"] = 0.5;
        m["dynamics_range"] = 0.3; m["dynamics_contour"] = 0.75; m["timbre"] = 1.0;
        L.maskTransient = 0.6; L.maskHarmonic = 0.8; L.maskBass = 0.5;
        break;
    }
    return L;
}

std::expected<Region, std::string> parseRegion(const std::string& text, bool protect) {
    Region r;
    r.protect = protect;
    std::string t = text, f;
    if (auto at = text.find('@'); at != std::string::npos) {
        t = text.substr(0, at);
        f = text.substr(at + 1);
    }
    auto pair = [](const std::string& s, double& a, double& b) -> bool {
        const auto dash = s.find('-', 1);
        if (dash == std::string::npos) return false;
        try {
            std::size_t u = 0, v = 0;
            a = std::stod(s.substr(0, dash), &u);
            b = std::stod(s.substr(dash + 1), &v);
            return u == dash && v == s.size() - dash - 1;
        } catch (...) { return false; }
    };
    if (!pair(t, r.startSec, r.endSec) || r.startSec < 0.0 || r.endSec <= r.startSec)
        return std::unexpected("bad region '" + text + "' (use start-end in seconds, optionally @loHz-hiHz)");
    if (!f.empty() && (!pair(f, r.loHz, r.hiHz) || r.loHz < 0.0 || r.hiHz <= r.loHz))
        return std::unexpected("bad frequency range in '" + text + "'");
    return r;
}

// ------------------------------------------------------------------ features

std::vector<Band> thirdOctaveBands(double fs) {
    std::vector<Band> b;
    for (int k = 0;; ++k) {
        const double c = 25.0 * std::pow(2.0, k / 3.0);
        const double hi = c * std::pow(2.0, 1.0 / 6.0);
        if (hi > fs / 2.0) break;
        b.push_back({c * std::pow(2.0, -1.0 / 6.0), c, hi});
    }
    return b;
}

std::size_t analysisFftSize(double fs) {
    std::size_t n = 2048;
    while (static_cast<double>(n) / fs < 0.040 && n < 65536) n <<= 1;
    while (static_cast<double>(n) / fs > 0.080 && n > 512) n >>= 1;
    return n;
}

std::pair<double, double> yin(const double* x, std::size_t n, double fs, double minHz, double maxHz, double threshold) {
    const stft::FftPlan plan(pow2AtLeast(n + n / 2));
    std::vector<cplx> A, B;
    std::vector<double> d, prefix;
    return yinCore(x, n, fs, minHz, maxHz, threshold, plan, A, B, d, prefix);
}

Features extractFeatures(const AudioBuffer& a, int threads) {
    Features F;
    F.sampleRate = a.sampleRate();
    F.signalLength = a.frames();
    F.channels = a.channels();
    const double fs = a.sampleRate();
    if (a.frames() == 0 || a.channels() == 0 || fs <= 0.0) return F;
    const std::size_t n = analysisFftSize(fs);
    const std::size_t hop = frameHop(fs);
    F.fftSize = n;
    F.hop = hop;
    F.frames = frameCount(a.frames(), hop);
    const auto bands = thirdOctaveBands(fs);
    F.bands = bands.size();
    const std::size_t T = F.frames, NB = F.bands, half = n / 2;
    F.bandE.assign(T * NB, 0.0f);
    F.stereo.assign(T * 12, 0.0f);
    F.chroma.assign(T * 12, 0.0f);
    F.flux.assign(T * 3, 0.0f);
    F.peak.assign(T, 0.0f);
    F.rms.assign(T, 0.0f);
    F.flatness.assign(T, 0.0f);
    F.f0.assign(T, 0.0f);
    F.aperiodicity.assign(T, 1.0f);

    // Mid signal.
    std::vector<double> mid(a.frames(), 0.0);
    for (int c = 0; c < a.channels(); ++c) {
        const auto& ch = a.channel(c);
        for (std::size_t i = 0; i < a.frames(); ++i) mid[i] += ch[i];
    }
    const double invC = 1.0 / static_cast<double>(a.channels());
    for (auto& v : mid) v *= invC;
    const bool stereo = a.channels() >= 2;

    // Per-bin lookup tables.
    std::vector<int> binBand(half + 1), binGroup(half + 1), binChroma(half + 1), binFluxClass(half + 1);
    std::vector<unsigned char> binFlat(half + 1);
    for (std::size_t k = 0; k <= half; ++k) {
        const double f = static_cast<double>(k) * fs / static_cast<double>(n);
        binBand[k] = k == 0 ? -1 : bandOfFreq(bands, f);
        binGroup[k] = f < 250.0 ? 0 : f < 2000.0 ? 1 : f < 8000.0 ? 2 : 3;
        binChroma[k] = -1;
        if (f >= 55.0 && f <= 5000.0) {
            const long pc = std::lround(12.0 * std::log2(f / 440.0));
            binChroma[k] = static_cast<int>(((pc % 12) + 12) % 12);
        }
        binFluxClass[k] = f < 200.0 ? 0 : f < 4000.0 ? 1 : 2;
        binFlat[k] = (f >= 1000.0 && f <= 8000.0) ? 1 : 0;
    }
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));
    const stft::FftPlan plan(n);
    const stft::FftPlan yplan(pow2AtLeast(n + n / 2));

    const int nt = std::max(1, std::min<int>(resolveThreads(threads), static_cast<int>((T + 63) / 64)));
    auto worker = [&](std::size_t f0, std::size_t f1) {
        std::vector<cplx> XL(n), XR(n), A, B;
        std::vector<double> prevMag(half + 1, 0.0), mag(half + 1), d, prefix, seg(n);
        auto load = [&](std::size_t f, int ch, std::vector<cplx>& X) {
            const long long start = static_cast<long long>(f * hop) - static_cast<long long>(n / 2);
            const auto& src = ch < 0 ? mid : a.channel(ch);
            for (std::size_t i = 0; i < n; ++i) {
                const long long k = start + static_cast<long long>(i);
                const double v = (k >= 0 && k < static_cast<long long>(src.size())) ? src[static_cast<std::size_t>(k)] : 0.0;
                X[i] = cplx(v * w[i], 0.0);
            }
            plan.forward(X);
        };
        auto midSpectrum = [&](std::size_t f) {
            if (stereo && a.channels() == 2) {
                load(f, 0, XL);
                load(f, 1, XR);
            } else {
                load(f, -1, XL);
            }
        };
        auto midBin = [&](std::size_t k) -> cplx { return (stereo && a.channels() == 2) ? 0.5 * (XL[k] + XR[k]) : XL[k]; };
        if (f0 > 0) {
            midSpectrum(f0 - 1);
            for (std::size_t k = 0; k <= half; ++k) prevMag[k] = std::abs(midBin(k));
        }
        std::vector<cplx> SL(n), SR(n);
        for (std::size_t f = f0; f < f1; ++f) {
            midSpectrum(f);
            if (stereo && a.channels() > 2) { load(f, 0, SL); load(f, 1, SR); }
            const auto& L = a.channels() == 2 ? XL : SL;
            const auto& R = a.channels() == 2 ? XR : SR;
            float* be = &F.bandE[f * NB];
            float* st = &F.stereo[f * 12];
            float* chm = &F.chroma[f * 12];
            float* fl = &F.flux[f * 3];
            double bandAcc[64] = {};
            double stAcc[12] = {}, chAcc[12] = {}, flAcc[3] = {};
            double logSum = 0.0, linSum = 0.0;
            std::size_t flatCount = 0;
            for (std::size_t k = 0; k <= half; ++k) {
                const cplx M = midBin(k);
                const double P = std::norm(M);
                mag[k] = std::sqrt(P);
                if (binBand[k] >= 0) bandAcc[binBand[k]] += P;
                if (k > 0 && stereo) {
                    const int g = binGroup[k];
                    stAcc[g * 3 + 0] += std::norm(L[k]);
                    stAcc[g * 3 + 1] += std::norm(R[k]);
                    stAcc[g * 3 + 2] += (L[k] * std::conj(R[k])).real();
                }
                if (binChroma[k] >= 0) chAcc[binChroma[k]] += mag[k];
                if (k > 0) flAcc[binFluxClass[k]] += std::max(0.0, mag[k] - prevMag[k]);
                if (binFlat[k]) {
                    logSum += std::log(P + 1e-30);
                    linSum += P;
                    ++flatCount;
                }
            }
            for (std::size_t b = 0; b < NB && b < 64; ++b) be[b] = static_cast<float>(bandAcc[b]);
            for (int i = 0; i < 12; ++i) { st[i] = static_cast<float>(stAcc[i]); chm[i] = static_cast<float>(chAcc[i]); }
            for (int i = 0; i < 3; ++i) fl[i] = static_cast<float>(flAcc[i]);
            if (flatCount > 0 && linSum > 1e-20) {
                const double geo = std::exp(logSum / static_cast<double>(flatCount));
                F.flatness[f] = static_cast<float>(toDb(geo / (linSum / static_cast<double>(flatCount))));
            }
            std::swap(prevMag, mag);
            // Time-domain window (mid, unweighted) for level, crest and YIN.
            const long long start = static_cast<long long>(f * hop) - static_cast<long long>(n / 2);
            double pk = 0.0, e = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                const long long k = start + static_cast<long long>(i);
                const double v = (k >= 0 && k < static_cast<long long>(mid.size())) ? mid[static_cast<std::size_t>(k)] : 0.0;
                seg[i] = v;
                pk = std::max(pk, std::fabs(v));
                e += v * v;
            }
            F.peak[f] = static_cast<float>(pk);
            F.rms[f] = static_cast<float>(std::sqrt(e / static_cast<double>(n)));
            const auto [fz, ap] = yinCore(seg.data(), n, fs, 60.0, 1000.0, 0.15, yplan, A, B, d, prefix);
            F.f0[f] = static_cast<float>(fz);
            F.aperiodicity[f] = static_cast<float>(ap);
        }
    };
    // Every frame is measured from the song alone (the frame before it is read again at the start of a stretch), so the stretches run side by side.
    if (nt == 1) {
        worker(0, T);
    } else {
        constexpr std::size_t kStretch = 128;
        par::forEach((T + kStretch - 1) / kStretch, [&](std::size_t k) { worker(k * kStretch, std::min(T, (k + 1) * kStretch)); });
    }
    return F;
}

double Mask::coverage() const {
    if (p.empty()) return 0.0;
    double s = 0.0;
    for (float v : p) s += v;
    return s / static_cast<double>(p.size());
}

// ------------------------------------------------------------------ shared measurements

namespace {

std::vector<double> frameLevelDb(const Features& F) {
    std::vector<double> l(F.frames);
    for (std::size_t t = 0; t < F.frames; ++t) l[t] = 20.0 * std::log10(std::max<double>(F.rms[t], 1e-15));
    return l;
}

// Short-term level (dB) over +-0.2 s of frames.
std::vector<double> shortTermDb(const Features& F) {
    const double hopSec = static_cast<double>(F.hop) / F.sampleRate;
    const std::size_t h = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.2 / hopSec)));
    std::vector<double> pre(F.frames + 1, 0.0);
    for (std::size_t t = 0; t < F.frames; ++t) pre[t + 1] = pre[t] + static_cast<double>(F.rms[t]) * F.rms[t];
    std::vector<double> s(F.frames);
    for (std::size_t t = 0; t < F.frames; ++t) {
        const std::size_t a = t >= h ? t - h : 0, b = std::min(F.frames, t + h + 1);
        s[t] = toDb((pre[b] - pre[a]) / static_cast<double>(b - a));
    }
    return s;
}

// Beat period from the onset-strength autocorrelation, 60-200 BPM; near > 0 restricts the search to +-10% of that tempo.
double tempoBpm(const Features& F, double near = 0.0) {
    const std::size_t T = F.frames;
    if (T < 64) return 0.0;
    const double hopSec = static_cast<double>(F.hop) / F.sampleRate;
    std::vector<double> o(T);
    for (std::size_t t = 0; t < T; ++t) o[t] = static_cast<double>(F.flux[t * 3]) + F.flux[t * 3 + 1] + F.flux[t * 3 + 2];
    // Remove the local mean (+-1 s), keep the rises.
    const std::size_t h = static_cast<std::size_t>(std::lround(1.0 / hopSec));
    std::vector<double> pre(T + 1, 0.0);
    for (std::size_t t = 0; t < T; ++t) pre[t + 1] = pre[t] + o[t];
    std::vector<double> u(T);
    for (std::size_t t = 0; t < T; ++t) {
        const std::size_t a = t >= h ? t - h : 0, b = std::min(T, t + h + 1);
        u[t] = std::max(0.0, o[t] - (pre[b] - pre[a]) / static_cast<double>(b - a));
    }
    const double bpmHi = near > 0.0 ? near * 1.1 : 200.0, bpmLo = near > 0.0 ? near / 1.1 : 60.0;
    const std::size_t lmin = static_cast<std::size_t>(std::floor(60.0 / bpmHi / hopSec));
    const std::size_t lmax = static_cast<std::size_t>(std::ceil(60.0 / bpmLo / hopSec));
    if (lmax + 2 >= T || lmin < 2) return 0.0;
    std::vector<double> r(lmax + 2, 0.0);
    for (std::size_t L = lmin - 1; L <= lmax + 1; ++L) {
        double s = 0.0;
        for (std::size_t t = 0; t + L < T; ++t) s += u[t] * u[t + L];
        r[L] = s / static_cast<double>(T - L);
    }
    std::size_t best = lmin;
    for (std::size_t L = lmin; L <= lmax; ++L)
        if (r[L] > r[best]) best = L;
    if (r[best] <= 0.0) return 0.0;
    if (near <= 0.0) {
        // The original's beat must stand out of the onset autocorrelation: peak >= 2.5x its mean over the searched lags.
        // A held note's vibrato / flutter gives a nearly flat autocorrelation whose "best" lag is noise; any repair of
        // that note then moved the "tempo" and was rejected for it. Measured: held voices and pads without a beat 1.2 to
        // 2.1, everything with a beat 3.0 to 19 (docs/REPAIR_RESEARCH.md, item 20). v1.3.1 had 1.5, which random
        // flutter passed now and then.
        double mean = 0.0;
        for (std::size_t L = lmin; L <= lmax; ++L) mean += r[L];
        mean /= static_cast<double>(lmax - lmin + 1);
        if (!(r[best] >= 2.5 * mean)) return 0.0;
    }
    double shift = 0.0;
    const double den = r[best - 1] - 2.0 * r[best] + r[best + 1];
    if (std::fabs(den) > 1e-30) {
        const double s = 0.5 * (r[best - 1] - r[best + 1]) / den;
        if (std::fabs(s) < 1.0) shift = s;
    }
    return 60.0 / ((static_cast<double>(best) + shift) * hopSec);
}

// Largest timing shift between x and y (ms) over up to 24 evenly spaced blocks of 65536 samples.
// Returns -1 when no block qualifies.
// Blocks whose centre frame is not judged (silence, user allow regions) are skipped.
double timingShiftMs(const AudioBuffer& x, const AudioBuffer& y, const std::vector<unsigned char>& judged, std::size_t hop) {
    const std::size_t N = x.frames();
    const std::size_t B = 65536;
    const double fs = x.sampleRate();
    const std::size_t L = static_cast<std::size_t>(std::lround(0.02 * fs));
    if (N < B + 2 * L) return -1.0;
    auto midOf = [](const AudioBuffer& a, std::size_t i) {
        double s = 0.0;
        for (int c = 0; c < a.channels(); ++c) s += a.channel(c)[i];
        return s / static_cast<double>(a.channels());
    };
    const std::size_t count = std::min<std::size_t>(24, (N - 2 * L) / B);
    const std::size_t F = pow2AtLeast(2 * B + 2 * L);
    const stft::FftPlan plan(F);
    // Block energies to skip near-silent blocks.
    std::vector<std::size_t> starts;
    std::vector<double> energies;
    for (std::size_t b = 0; b < count; ++b) {
        const std::size_t s = L + (count == 1 ? 0 : b * (N - 2 * L - B) / (count - 1));
        double e = 0.0;
        for (std::size_t i = s; i < s + B; ++i) { const double v = midOf(x, i); e += v * v; }
        starts.push_back(s);
        energies.push_back(e);
    }
    const double emax = *std::max_element(energies.begin(), energies.end());
    std::vector<double> lagOf(count, -1.0); // ms, per block; -1 = says nothing
    par::forEach(count, [&](std::size_t b) {
        if (energies[b] < emax * 1e-6 || energies[b] < 1e-12) return;
        const std::size_t s = starts[b];
        const std::size_t cf = (s + B / 2) / hop;
        if (cf < judged.size() && !judged[cf]) return;
        std::vector<cplx> X(F, cplx(0.0, 0.0)), Y(F, cplx(0.0, 0.0));
        std::vector<double> pre(B + 2 * L + 1, 0.0);
        for (std::size_t i = 0; i < B; ++i) X[i] = midOf(x, s + i);
        for (std::size_t i = 0; i < B + 2 * L; ++i) {
            const double v = midOf(y, s - L + i);
            Y[i] = v;
            pre[i + 1] = pre[i] + v * v;
        }
        plan.forward(X);
        plan.forward(Y);
        for (std::size_t k = 0; k < F; ++k) Y[k] = std::conj(X[k]) * Y[k];
        plan.inverse(Y); // Y[m] = sum_i x[s+i] y[s-L+i+m]; lag l = m - L
        // Normalised by the energy of the candidate window at each lag, so y = x peaks at lag 0 exactly even when the
        // music gets louder after the block (a periodic note would otherwise peak one period away).
        std::vector<double> r(2 * L + 1);
        for (std::size_t m = 0; m <= 2 * L; ++m) {
            const double eyl = pre[m + B] - pre[m];
            r[m] = eyl > 0.0 ? Y[m].real() / std::sqrt(energies[b] * eyl) : -1.0;
        }
        std::size_t best = 0;
        for (std::size_t m = 0; m <= 2 * L; ++m)
            if (r[m] > r[best]) best = m;
        if (r[best] < 0.5) return;
        // Steady periodic notes correlate almost as well one period away; a shift must beat lag 0 clearly
        // (a real 0.5 ms shift of a 50 Hz bass lowers the lag-0 correlation by about 0.012).
        if (r[best] < r[L] + 0.005) best = L;
        double shift = 0.0;
        if (best > 0 && best < 2 * L) {
            const double den = r[best - 1] - 2.0 * r[best] + r[best + 1];
            if (std::fabs(den) > 1e-30) {
                const double sh = 0.5 * (r[best - 1] - r[best + 1]) / den;
                if (std::fabs(sh) < 1.0) shift = sh;
            }
        }
        lagOf[b] = std::fabs(static_cast<double>(best) + shift - static_cast<double>(L)) / fs * 1000.0;
    });
    double worst = -1.0;
    for (double v : lagOf) worst = std::max(worst, v);
    return worst;
}

double foldCents(double c) {
    c = std::fmod(c, 1200.0);
    if (c > 600.0) c -= 1200.0;
    if (c < -600.0) c += 1200.0;
    return c;
}

// Pitch movement around the local trend (moving average over +-h frames), as the peak of an equivalent sinusoid.
double runExtentCents(const std::vector<double>& cents, std::size_t h) {
    const std::size_t n = cents.size();
    if (n < 5) return 0.0;
    h = std::max<std::size_t>(2, h);
    double s2 = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t a = i >= h ? i - h : 0, b = std::min(n, i + h + 1);
        double m = 0.0;
        for (std::size_t j = a; j < b; ++j) m += cents[j];
        m /= static_cast<double>(b - a);
        const double d = cents[i] - m;
        s2 += d * d;
    }
    return std::sqrt(2.0 * s2 / static_cast<double>(n));
}

} // namespace

// ------------------------------------------------------------------ MusicalDna

std::expected<MusicalDna, std::string> MusicalDna::analyze(const AudioBuffer& original, const Settings& s) {
    if (original.channels() < 1 || original.frames() == 0) return std::unexpected("Musical DNA: empty audio");
    if (original.sampleRate() < 8000.0) return std::unexpected("Musical DNA: sample rate too low");
    MusicalDna d;
    d.x_ = original;
    d.s_ = s;
    d.lim_ = defaultLimits(s.profile);
    for (const auto& id : s.overrides.disabled)
        if (!knownCriterion(id)) return std::unexpected("unknown criterion '" + id + "'");
    for (const auto& [id, v] : s.overrides.limits) {
        if (!knownCriterion(id)) return std::unexpected("unknown criterion '" + id + "'");
        if (!std::isfinite(v)) return std::unexpected("limit for '" + id + "' is not a number");
        d.lim_.limit[id] = v;
    }
    for (const auto& r : s.overrides.regions)
        if (r.endSec <= r.startSec || r.startSec < 0.0) return std::unexpected("bad user region");
    d.fx_ = extractFeatures(original, s.threads);
    const Features& F = d.fx_;
    const std::size_t T = F.frames, NB = F.bands;
    const double hopSec = static_cast<double>(F.hop) / F.sampleRate;
    const auto bands = thirdOctaveBands(F.sampleRate);

    // Activity and judged frames.
    const auto lvl = frameLevelDb(F);
    const double maxL = *std::max_element(lvl.begin(), lvl.end());
    d.active_.assign(T, 0);
    d.judged_.assign(T, 0);
    d.voiced_.assign(T, 0);
    for (std::size_t t = 0; t < T; ++t) {
        d.active_[t] = (lvl[t] >= maxL - 50.0 && lvl[t] > -100.0) ? 1 : 0;
        bool allowed = false;
        const double sec = static_cast<double>(t) * hopSec;
        for (const auto& r : s.overrides.regions)
            if (!r.protect && r.loHz <= 0.0 && r.hiHz <= 0.0 && sec >= r.startSec && sec < r.endSec) allowed = true;
        d.judged_[t] = (d.active_[t] && !allowed) ? 1 : 0;
        d.voiced_[t] = (d.judged_[t] && F.f0[t] > 0.0f && F.aperiodicity[t] < 0.2f) ? 1 : 0;
    }

    // Onsets per class. An attack must also be a sudden energy rise in its band (at least +3 dB over the frame two hops
    // earlier), so the beating of a steady tone (hum) or other stationary sound is never mistaken for an attack.
    const std::size_t win = 50;
    std::vector<double> classE[3];
    for (int c = 0; c < 3; ++c) classE[c].assign(T, 0.0);
    for (std::size_t t = 0; t < T; ++t)
        for (std::size_t b = 0; b < NB; ++b) {
            const int c = bands[b].centreHz < 200.0 ? 0 : bands[b].centreHz <= 4000.0 ? 1 : 2;
            classE[c][t] += F.bandE[t * NB + b];
        }
    for (int c = 0; c < 3; ++c) {
        std::vector<double> v(T);
        double vmax = 0.0;
        for (std::size_t t = 0; t < T; ++t) { v[t] = F.flux[t * 3 + c]; vmax = std::max(vmax, v[t]); }
        std::vector<double> tmp;
        for (std::size_t t = 2; t + 2 < T; ++t) {
            if (!d.judged_[t] || v[t] <= 1e-4 * vmax) continue;
            bool peak = true;
            for (std::size_t j = (t >= 3 ? t - 3 : 0); j <= std::min(T - 1, t + 3); ++j)
                if (j != t && v[j] > v[t]) { peak = false; break; }
            if (!peak) continue;
            const std::size_t a = t >= win ? t - win : 0, b = std::min(T, t + win + 1);
            tmp.assign(v.begin() + static_cast<std::ptrdiff_t>(a), v.begin() + static_cast<std::ptrdiff_t>(b));
            const double med = percentile(tmp, 0.5);
            for (auto& q : tmp) q = std::fabs(q - med);
            const double mad = 1.4826 * percentile(tmp, 0.5);
            const double rise = std::max(classE[c][t], classE[c][t + 1]);
            if (v[t] > med + 4.0 * mad && v[t] > 1.5 * med && rise >= 2.0 * classE[c][t - 2]) d.onsets_[c].push_back(t);
        }
        d.sum_.onsets[c] = d.onsets_[c].size();
    }

    // Vibrato / pitch-movement runs: voiced stretches without note jumps (> 50 cents between frames) of 0.4 s or more,
    // cut into chunks of at most 1 s. Trend = moving average over +-0.125 s (longer than one vibrato cycle at >= 4 Hz).
    const std::size_t minRun = static_cast<std::size_t>(std::lround(0.4 / hopSec));
    const std::size_t maxRun = static_cast<std::size_t>(std::lround(1.0 / hopSec));
    d.trendHalf_ = static_cast<std::size_t>(std::lround(0.125 / hopSec));
    auto centsAt = [&](std::size_t k) { return 1200.0 * std::log2(static_cast<double>(F.f0[k]) / 440.0); };
    for (std::size_t t = 0; t < T;) {
        if (!d.voiced_[t]) { ++t; continue; }
        std::size_t e = t + 1;
        while (e < T && d.voiced_[e] && std::fabs(centsAt(e) - centsAt(e - 1)) <= 50.0) ++e;
        for (std::size_t a = t; a + minRun <= e; a += maxRun) {
            const std::size_t b = std::min(e, a + maxRun);
            if (b - a < minRun) break;
            std::vector<double> c;
            for (std::size_t k = a; k < b; ++k) c.push_back(centsAt(k));
            const double ext = runExtentCents(c, d.trendHalf_);
            if (ext >= 5.0) {
                d.vibratoRuns_.push_back({a, b});
                d.vibratoExtent_.push_back(ext);
            }
        }
        t = e;
    }
    d.sum_.vibratoRuns = d.vibratoRuns_.size();

    // Protected-region mask.
    Mask& M = d.mask_;
    M.frames = T;
    M.bands = NB;
    M.hop = F.hop;
    M.fftSize = F.fftSize;
    M.sampleRate = F.sampleRate;
    M.p.assign(T * NB, 0.0f);
    auto raise = [&](std::size_t t, std::size_t b, double v) {
        float& q = M.p[t * NB + b];
        q = std::max(q, static_cast<float>(v));
    };
    if (d.lim_.maskTransient > 0.0) {
        const double lo[3] = {0.0, 200.0, 4000.0}, hi[3] = {200.0, 4000.0, 1e9};
        for (int c = 0; c < 3; ++c)
            for (std::size_t t0 : d.onsets_[c])
                for (std::size_t t = (t0 >= 1 ? t0 - 1 : 0); t <= std::min(T - 1, t0 + 2); ++t)
                    for (std::size_t b = 0; b < NB; ++b)
                        if (bands[b].hiHz > lo[c] && bands[b].loHz < hi[c]) raise(t, b, d.lim_.maskTransient);
    }
    if (d.lim_.maskHarmonic > 0.0) {
        for (std::size_t t = 0; t < T; ++t) {
            if (!d.voiced_[t]) continue;
            const double f0 = F.f0[t];
            for (int k = 1; k <= 40 && k * f0 < 5000.0; ++k) {
                const int b = bandOfFreq(bands, k * f0);
                if (b >= 0) raise(t, static_cast<std::size_t>(b), d.lim_.maskHarmonic);
            }
        }
    }
    if (d.lim_.maskBass > 0.0) {
        std::vector<double> eb(T, 0.0), ebJudged;
        for (std::size_t t = 0; t < T; ++t) {
            for (std::size_t b = 0; b < NB; ++b)
                if (bands[b].centreHz >= 31.0 && bands[b].centreHz <= 201.0) eb[t] += F.bandE[t * NB + b];
            if (d.judged_[t]) ebJudged.push_back(eb[t]);
        }
        const double ref = percentile(ebJudged, 0.95);
        for (std::size_t t = 0; t < T; ++t)
            if (d.active_[t] && eb[t] >= ref * 1e-3 && eb[t] > 1e-14)
                for (std::size_t b = 0; b < NB; ++b)
                    if (bands[b].centreHz <= 201.0) raise(t, b, d.lim_.maskBass);
    }
    for (int pass = 0; pass < 2; ++pass) { // allow regions first, protect regions win
        for (const auto& r : s.overrides.regions) {
            if (r.protect != (pass == 1)) continue;
            for (std::size_t t = 0; t < T; ++t) {
                const double sec = static_cast<double>(t) * hopSec;
                if (sec < r.startSec || sec >= r.endSec) continue;
                for (std::size_t b = 0; b < NB; ++b) {
                    const bool inBand = (r.loHz <= 0.0 && r.hiHz <= 0.0) || (bands[b].hiHz > r.loHz && bands[b].loHz < (r.hiHz > 0.0 ? r.hiHz : 1e12));
                    if (inBand) M.p[t * NB + b] = r.protect ? 1.0f : 0.0f;
                }
            }
        }
    }

    // Summary.
    std::size_t judged = 0, voiced = 0;
    for (std::size_t t = 0; t < T; ++t) { judged += d.judged_[t]; voiced += d.voiced_[t]; }
    d.sum_.seconds = original.durationSeconds();
    d.sum_.voicedShare = judged ? static_cast<double>(voiced) / static_cast<double>(judged) : 0.0;
    d.sum_.tempoBpm = tempoBpm(F);
    {
        const auto st = shortTermDb(F);
        const double smax = *std::max_element(st.begin(), st.end());
        std::vector<double> g;
        for (std::size_t t = 0; t < T; ++t)
            if (d.judged_[t] && st[t] > smax - 40.0) g.push_back(st[t]);
        d.sum_.loudnessRangeDb = g.size() >= 20 ? percentile(g, 0.95) - percentile(g, 0.10) : 0.0;
    }
    if (original.channels() >= 2) {
        double ll = 0.0, rr = 0.0, lr = 0.0;
        for (std::size_t t = 0; t < T; ++t) {
            if (!d.active_[t]) continue;
            for (int g = 0; g < 4; ++g) {
                ll += F.stereo[t * 12 + g * 3];
                rr += F.stereo[t * 12 + g * 3 + 1];
                lr += F.stereo[t * 12 + g * 3 + 2];
            }
        }
        d.sum_.stereoWidthCorr = (ll > 0.0 && rr > 0.0) ? lr / std::sqrt(ll * rr) : 1.0;
    }
    d.sum_.maskCoverage = M.coverage();
    return d;
}

Verdict MusicalDna::evaluate(const AudioBuffer& candidate, bool everyCheck) const {
    if (!candidate.sameShape(x_) || candidate.sampleRate() != x_.sampleRate()) {
        Verdict v;
        v.pass = false;
        v.worstRatio = std::numeric_limits<double>::infinity();
        v.worstId = "shape";
        v.text = "The candidate does not have the original's length, channels and sample rate: rejected.";
        return v;
    }
    return evaluate(extractFeatures(candidate, s_.threads), candidate, everyCheck);
}

Judged judge(const MusicalDna& song, const AudioBuffer& restored, const AudioBuffer& onPurpose) {
    Judged J;
    const bool credited = onPurpose.channels() > 0 && onPurpose.sameShape(restored), off = !song.settings().overrides.disabled.empty();
    par::together({[&] {
                       if (!credited) { J.counted = song.evaluate(restored); return; }
                       AudioBuffer rest = restored;
                       for (int c = 0; c < rest.channels(); ++c)
                           for (std::size_t n = 0; n < rest.frames(); ++n) rest.channel(c)[n] -= onPurpose.channel(c)[n];
                       J.counted = song.evaluate(rest);
                   },
                   [&] { if (credited || off) J.whole = song.evaluate(restored, true); }});
    if (!credited && !off) { J.whole = J.counted; return J; }
    std::string fails;
    for (const auto& c : J.whole.criteria) {
        if (!c.applicable || c.pass) continue;
        const bool also = std::any_of(J.counted.criteria.begin(), J.counted.criteria.end(), [&](const CriterionResult& k) { return k.id == c.id && k.applicable && !k.pass; });
        if (also) continue; // it already counts
        char t[200];
        std::snprintf(t, sizeof t, "%s%s %.3g %s (limit %.3g)", fails.empty() ? "" : ", ", c.name.c_str(), c.measured, c.unit.c_str(), c.limit);
        fails += t;
    }
    if (!fails.empty())
        J.note = std::string("The checks are for side effects; what a repair does on purpose is not held against it. ") +
                 (credited && off ? "With that and the checks you switched off counted in too" : credited ? "With that counted in too" : "With the checks you switched off counted in too") +
                 ", this is over its limit: " + fails + ".";
    return J;
}

Verdict MusicalDna::evaluate(const Features& Y, const AudioBuffer& y, bool everyCheck) const {
    const Features& X = fx_;
    Verdict V;
    const std::size_t T = X.frames, NB = X.bands;
    const auto bands = thirdOctaveBands(X.sampleRate);
    const double hopSec = static_cast<double>(X.hop) / X.sampleRate;
    auto bE = [&](const Features& F, std::size_t t, std::size_t b) { return static_cast<double>(F.bandE[t * NB + b]); };

    // info: shown when judged; whyNot: shown when there is not enough material to judge.
    auto add = [&](const std::string& id, double measured, bool enough, const std::string& info, const std::string& whyNot) {
        CriterionResult c;
        c.id = id;
        c.name = criterionName(id);
        c.unit = criterionUnit(id);
        c.measured = measured;
        auto it = lim_.limit.find(id);
        const bool inProfile = it != lim_.limit.end();
        const bool disabled = !everyCheck && s_.overrides.disabled.count(id) > 0;
        c.limit = inProfile ? it->second : 0.0;
        c.applicable = inProfile && !disabled && enough;
        char b[400];
        if (!inProfile) {
            std::snprintf(b, sizeof b, "%s: not judged for the %s profile.", c.name.c_str(), toString(s_.profile));
        } else if (disabled) {
            std::snprintf(b, sizeof b, "%s: switched off by you.", c.name.c_str());
        } else if (!enough) {
            std::snprintf(b, sizeof b, "%s: not judged (%s).", c.name.c_str(), whyNot.c_str());
        } else {
            c.pass = measured <= c.limit + 1e-12;
            std::snprintf(b, sizeof b, "%s: %.3g %s (limit %.3g) - %s.%s%s", c.name.c_str(), measured, c.unit.c_str(), c.limit,
                          c.pass ? "kept" : "DAMAGED", info.empty() ? "" : " ", info.c_str());
        }
        c.text = b;
        if (c.applicable) {
            const double ratio = c.limit > 0.0 ? measured / c.limit : (measured <= c.limit ? 0.0 : std::numeric_limits<double>::infinity());
            if (id == "user_protected") {
                // limit is a negative dB: ratio > 1 when above it
                const double r2 = measured <= c.limit ? 0.0 : 1.0 + (measured - c.limit) / 20.0;
                if (r2 > V.worstRatio) { V.worstRatio = r2; V.worstId = id; }
            } else if (ratio > V.worstRatio) {
                V.worstRatio = ratio;
                V.worstId = id;
            }
            if (!c.pass) V.pass = false;
        }
        V.criteria.push_back(std::move(c));
    };

    // Overall level ratio (judged frames). Attack and bass checks are gain-free: an overall level change is not musical
    // damage here (loudness is tracked by the correction budget, spec Section 11).
    double gainE = 1.0;
    {
        double ex = 0.0, ey = 0.0;
        for (std::size_t t = 0; t < T; ++t)
            if (judged_[t]) { ex += static_cast<double>(X.rms[t]) * X.rms[t]; ey += static_cast<double>(Y.rms[t]) * Y.rms[t]; }
        if (ex > 0.0 && ey > 0.0) gainE = ey / ex;
    }
    const double gainA = std::sqrt(gainE);

    // 1. Intelligibility: STOI-style band-envelope correlation, 150-4500 Hz, 384 ms segments.
    {
        std::vector<std::size_t> ib;
        for (std::size_t b = 0; b < NB; ++b)
            if (bands[b].centreHz >= 150.0 && bands[b].centreHz <= 4500.0) ib.push_back(b);
        const std::size_t S = std::max<std::size_t>(4, static_cast<std::size_t>(std::lround(0.384 / hopSec)));
        const std::size_t step = std::max<std::size_t>(1, S / 2);
        std::vector<double> segE;
        std::vector<std::size_t> segStart;
        for (std::size_t a = 0; a + S <= T; a += step) {
            std::size_t j = 0;
            double e = 0.0;
            for (std::size_t t = a; t < a + S; ++t) {
                j += judged_[t];
                for (auto b : ib) e += bE(X, t, b);
            }
            if (2 * j >= S) { segE.push_back(e); segStart.push_back(a); }
        }
        double total = 0.0;
        std::size_t count = 0, segs = 0;
        if (!segE.empty()) {
            const double emax = *std::max_element(segE.begin(), segE.end());
            for (std::size_t i = 0; i < segE.size(); ++i) {
                if (segE[i] < emax * 1e-4) continue;
                ++segs;
                const std::size_t a = segStart[i];
                for (auto b : ib) {
                    double mx = 0.0, my = 0.0;
                    for (std::size_t t = a; t < a + S; ++t) { mx += std::sqrt(bE(X, t, b)); my += std::sqrt(bE(Y, t, b)); }
                    mx /= static_cast<double>(S);
                    my /= static_cast<double>(S);
                    double sxy = 0.0, sxx = 0.0, syy = 0.0;
                    for (std::size_t t = a; t < a + S; ++t) {
                        const double dx = std::sqrt(bE(X, t, b)) - mx, dy = std::sqrt(bE(Y, t, b)) - my;
                        sxy += dx * dy; sxx += dx * dx; syy += dy * dy;
                    }
                    if (sxx <= 1e-12 * (mx * mx * static_cast<double>(S) + 1e-30)) continue;
                    total += syy > 0.0 ? sxy / std::sqrt(sxx * syy) : 0.0;
                    ++count;
                }
            }
        }
        add("intelligibility", count ? 1.0 - total / static_cast<double>(count) : 0.0, segs >= 5 && count > 0, "", "not enough active material");
    }

    // 2-3. Pitch and voicing.
    std::size_t voicedX = 0, lost = 0;
    {
        std::vector<double> cents;
        for (std::size_t t = 0; t < T; ++t) {
            if (!voiced_[t]) continue;
            ++voicedX;
            if (Y.f0[t] <= 0.0f || Y.aperiodicity[t] >= 0.35f) { ++lost; continue; }
            cents.push_back(std::fabs(foldCents(1200.0 * std::log2(static_cast<double>(Y.f0[t]) / X.f0[t]))));
        }
        const bool enough = voicedX >= 20;
        char d1[120];
        std::snprintf(d1, sizeof d1, "%zu pitched frames compared", cents.size());
        add("pitch", percentile(cents, 0.95), enough && cents.size() >= 10, d1, "fewer than 20 clearly pitched frames");
        add("voicing", voicedX ? 100.0 * static_cast<double>(lost) / static_cast<double>(voicedX) : 0.0, enough, "", "fewer than 20 clearly pitched frames");
    }

    // 4. Vibrato / pitch movement.
    {
        std::vector<double> dev;
        for (std::size_t r = 0; r < vibratoRuns_.size(); ++r) {
            const auto [a, b] = vibratoRuns_[r];
            std::vector<double> c;
            std::size_t ok = 0;
            for (std::size_t t = a; t < b; ++t) {
                const double cx = 1200.0 * std::log2(static_cast<double>(X.f0[t]) / 440.0);
                if (Y.f0[t] > 0.0f && Y.aperiodicity[t] < 0.35f) {
                    const double cy = 1200.0 * std::log2(static_cast<double>(Y.f0[t]) / 440.0);
                    c.push_back(cx + foldCents(cy - cx));
                    ++ok;
                } else if (!c.empty()) {
                    c.push_back(c.back());
                }
            }
            const double ey = (ok * 10 >= (b - a) * 8) ? runExtentCents(c, trendHalf_) : 0.0;
            dev.push_back(std::fabs(ey - vibratoExtent_[r]));
        }
        add("vibrato", percentile(dev, 0.95), dev.size() >= 3, "", "fewer than 3 stretches of sustained pitch movement");
    }

    // 5. Formant envelope (voiced frames, 200-5000 Hz, gain-free shape).
    {
        std::vector<std::size_t> fb;
        for (std::size_t b = 0; b < NB; ++b)
            if (bands[b].centreHz >= 200.0 && bands[b].centreHz <= 5000.0) fb.push_back(b);
        std::vector<double> dev;
        std::vector<double> dx, dy;
        for (std::size_t t = 0; t < T; ++t) {
            if (!voiced_[t]) continue;
            double mxE = 0.0;
            for (auto b : fb) mxE = std::max(mxE, bE(X, t, b));
            dx.clear(); dy.clear();
            for (auto b : fb) {
                if (bE(X, t, b) < mxE * 1e-6) continue;
                dx.push_back(toDb(bE(X, t, b)));
                dy.push_back(toDb(bE(Y, t, b)));
            }
            if (dx.size() < 4) continue;
            const double ax = mean(dx), ay = mean(dy);
            double s = 0.0;
            for (std::size_t i = 0; i < dx.size(); ++i) s += std::fabs((dy[i] - ay) - (dx[i] - ax));
            dev.push_back(s / static_cast<double>(dx.size()));
        }
        add("formant", percentile(dev, 0.95), dev.size() >= 20, "", "fewer than 20 clearly pitched frames");
    }

    // 6-8. Attacks per class.
    {
        // Two measures of each attack: spectral flux (magnitude rise) and the band's energy rise over two hops. A steady
        // sound under the attack (hum, a noise floor) adds to the flux but cancels in the energy rise, so removing it
        // does not count as softening the attack. An attack counts as lost only by the smaller of the two losses.
        const char* ids[3] = {"attack_low", "attack_mid", "attack_high"};
        auto classEnergy = [&](const Features& F, int c, std::size_t t) {
            double e = 0.0;
            for (std::size_t b = 0; b < NB; ++b) {
                const int k = bands[b].centreHz < 200.0 ? 0 : bands[b].centreHz <= 4000.0 ? 1 : 2;
                if (k == c) e += bE(F, t, b);
            }
            return e;
        };
        auto riseAt = [&](const Features& F, int c, std::size_t t) {
            if (t < 2 || t + 1 >= T) return 0.0;
            return std::max(classEnergy(F, c, t), classEnergy(F, c, t + 1)) - classEnergy(F, c, t - 2);
        };
        for (int c = 0; c < 3; ++c) {
            std::vector<double> miss;
            for (std::size_t t : onsets_[c]) {
                // The candidate's attack may land one frame early or late (timing is judged separately).
                const double fx = X.flux[t * 3 + c];
                double fy = Y.flux[t * 3 + c];
                if (t > 0) fy = std::max(fy, static_cast<double>(Y.flux[(t - 1) * 3 + c]));
                if (t + 1 < T) fy = std::max(fy, static_cast<double>(Y.flux[(t + 1) * 3 + c]));
                const double lossFlux = fx > 0.0 ? std::max(0.0, 1.0 - fy / (gainA * fx)) : 0.0;
                const double rx = riseAt(X, c, t);
                double ry = riseAt(Y, c, t);
                if (t > 0) ry = std::max(ry, riseAt(Y, c, t - 1));
                ry = std::max(ry, riseAt(Y, c, t + 1));
                const double lossRise = rx > 0.0 ? std::max(0.0, 1.0 - ry / (gainE * rx)) : lossFlux;
                miss.push_back(100.0 * std::min(lossFlux, lossRise));
            }
            char d1[120];
            std::snprintf(d1, sizeof d1, "%zu attacks checked", miss.size());
            add(ids[c], percentile(miss, 0.95), miss.size() >= 5, d1, "fewer than 5 attacks in this range");
        }
    }

    // 9. Bass fundamentals.
    {
        // Bass energy over 3 frames (~32 ms), so a sub-frame shift of a bass note is not counted as a level change.
        std::vector<double> e1x(T, 0.0), e1y(T, 0.0), ex(T, 0.0), ey(T, 0.0), ref;
        for (std::size_t t = 0; t < T; ++t)
            for (std::size_t b = 0; b < NB; ++b)
                if (bands[b].centreHz >= 31.0 && bands[b].centreHz <= 201.0) { e1x[t] += bE(X, t, b); e1y[t] += bE(Y, t, b); }
        for (std::size_t t = 0; t < T; ++t) {
            for (std::size_t j = (t > 0 ? t - 1 : 0); j <= std::min(T - 1, t + 1); ++j) { ex[t] += e1x[j]; ey[t] += e1y[j]; }
            if (judged_[t]) ref.push_back(ex[t]);
        }
        // Judged where the bass plays: within 30 dB of its loud frames and 15 dB above the band's steady floor (10th
        // percentile), so a steady tone or rumble under the bass (the kind of thing hum removal takes out) is not
        // counted as the bass itself.
        const double r95 = percentile(ref, 0.95), r10 = percentile(ref, 0.10);
        std::vector<double> dev;
        for (std::size_t t = 0; t < T; ++t)
            if (judged_[t] && ex[t] >= r95 * 1e-3 && ex[t] >= 31.6 * r10 && ex[t] > 1e-14) dev.push_back(std::fabs(toDb(ey[t]) - toDb(ex[t]) - toDb(gainE)));
        add("bass", percentile(dev, 0.95), dev.size() >= 20, "", "almost no bass in this material");
    }

    // 10. Timing.
    {
        const double ms = timingShiftMs(x_, y, judged_, X.hop);
        add("timing", std::max(0.0, ms), ms >= 0.0, "", "song too short or too quiet for a timing check");
    }

    // 11. Tempo drift: the candidate's beat period searched within +-10% of the original's (a process that does not
    // time-stretch must not move it; changes of which pulse dominates are covered by the attack checks).
    {
        const double bx = sum_.tempoBpm;
        const double by = bx > 0.0 ? tempoBpm(Y, bx) : 0.0;
        char d1[120];
        std::snprintf(d1, sizeof d1, "original %.2f BPM, candidate %.2f BPM", bx, by);
        add("tempo", (bx > 0.0 && by > 0.0) ? 100.0 * std::fabs(by - bx) / bx : 0.0,
            bx > 0.0 && by > 0.0 && onsets_[0].size() + onsets_[1].size() + onsets_[2].size() >= 8, d1, "no steady beat found");
    }

    // 12. Harmony (chroma cosine).
    {
        std::vector<double> ce(T, 0.0);
        double cmax = 0.0;
        for (std::size_t t = 0; t < T; ++t) {
            for (int i = 0; i < 12; ++i) ce[t] += static_cast<double>(X.chroma[t * 12 + i]) * X.chroma[t * 12 + i];
            if (judged_[t]) cmax = std::max(cmax, ce[t]);
        }
        double s = 0.0;
        std::size_t k = 0;
        for (std::size_t t = 0; t < T; ++t) {
            if (!judged_[t] || ce[t] < cmax * 1e-4 || ce[t] <= 0.0) continue;
            double xy = 0.0, yy = 0.0;
            for (int i = 0; i < 12; ++i) { xy += static_cast<double>(X.chroma[t * 12 + i]) * Y.chroma[t * 12 + i]; yy += static_cast<double>(Y.chroma[t * 12 + i]) * Y.chroma[t * 12 + i]; }
            s += yy > 0.0 ? xy / std::sqrt(ce[t] * yy) : 0.0;
            ++k;
        }
        add("harmony", k ? 1.0 - s / static_cast<double>(k) : 0.0, k >= 20, "", "not enough pitched material");
    }

    // 13-14. Dynamics.
    {
        const auto sx = shortTermDb(X), sy = shortTermDb(Y);
        const double smax = *std::max_element(sx.begin(), sx.end());
        std::vector<double> gx, gy, d;
        for (std::size_t t = 0; t < T; ++t)
            if (judged_[t] && sx[t] > smax - 40.0) { gx.push_back(sx[t]); gy.push_back(sy[t]); d.push_back(sy[t] - sx[t]); }
        const bool enough = gx.size() >= 20;
        const double lrx = enough ? percentile(gx, 0.95) - percentile(gx, 0.10) : 0.0;
        const double lry = enough ? percentile(gy, 0.95) - percentile(gy, 0.10) : 0.0;
        char d1[120];
        std::snprintf(d1, sizeof d1, "range %.1f dB -> %.1f dB", lrx, lry);
        add("dynamics_range", std::fabs(lry - lrx), enough, d1, "too little active material");
        const double md = mean(d);
        for (auto& v : d) v = std::fabs(v - md);
        add("dynamics_contour", percentile(d, 0.95), enough, "", "too little active material");
    }

    // 15-16. Stereo positions and width.
    {
        std::vector<double> dild, dcor;
        if (X.channels >= 2) {
            // A band group is judged in a frame only when it holds real music: within 20 dB of the frame's strongest
            // group and of the group's loudest frame (faint bands are where artifacts like haze live).
            std::vector<double> fmax(T, 0.0);
            for (std::size_t t = 0; t < T; ++t)
                for (int g = 0; g < 4; ++g) fmax[t] = std::max(fmax[t], static_cast<double>(X.stereo[t * 12 + g * 3]) + X.stereo[t * 12 + g * 3 + 1]);
            for (int g = 0; g < 4; ++g) {
                double gmax = 0.0;
                for (std::size_t t = 0; t < T; ++t) gmax = std::max(gmax, static_cast<double>(X.stereo[t * 12 + g * 3]) + X.stereo[t * 12 + g * 3 + 1]);
                for (std::size_t t = 0; t < T; ++t) {
                    if (!judged_[t]) continue;
                    if (static_cast<double>(X.stereo[t * 12 + g * 3]) + X.stereo[t * 12 + g * 3 + 1] < fmax[t] * 1e-2) continue;
                    const double lx = X.stereo[t * 12 + g * 3], rx = X.stereo[t * 12 + g * 3 + 1], cx = X.stereo[t * 12 + g * 3 + 2];
                    const double ly = Y.stereo[t * 12 + g * 3], ry = Y.stereo[t * 12 + g * 3 + 1], cy = Y.stereo[t * 12 + g * 3 + 2];
                    if (lx + rx < gmax * 1e-3 || lx <= 1e-20 || rx <= 1e-20) continue;
                    dild.push_back(std::fabs((toDb(ly) - toDb(ry)) - (toDb(lx) - toDb(rx))));
                    const double kx = cx / std::sqrt(lx * rx);
                    const double ky = (ly > 1e-20 && ry > 1e-20) ? cy / std::sqrt(ly * ry) : 0.0;
                    dcor.push_back(std::fabs(ky - kx));
                }
            }
        }
        const char* why = X.channels >= 2 ? "too little stereo material" : "mono recording";
        add("stereo_level", percentile(dild, 0.95), dild.size() >= 20, "", why);
        add("stereo_corr", percentile(dcor, 0.95), dcor.size() >= 20, "", why);
    }

    // 17. Ambience: decay tails (15-45 dB below the loudest frame of the previous 0.5 s, away from attacks).
    {
        const auto lx = frameLevelDb(X);
        const std::size_t back = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(0.5 / hopSec)));
        std::vector<unsigned char> nearOnset(T, 0);
        for (int c = 0; c < 3; ++c)
            for (auto t0 : onsets_[c])
                for (std::size_t t = (t0 >= 2 ? t0 - 2 : 0); t <= std::min(T - 1, t0 + 2); ++t) nearOnset[t] = 1;
        double ex = 0.0, ey = 0.0;
        std::size_t k = 0;
        for (std::size_t t = 1; t < T; ++t) {
            if (!judged_[t] || nearOnset[t]) continue;
            double mp = -400.0;
            for (std::size_t j = (t >= back ? t - back : 0); j < t; ++j) mp = std::max(mp, lx[j]);
            if (lx[t] <= mp - 15.0 && lx[t] >= mp - 45.0) {
                ex += static_cast<double>(X.rms[t]) * X.rms[t];
                ey += static_cast<double>(Y.rms[t]) * Y.rms[t];
                ++k;
            }
        }
        add("ambience", k ? std::fabs(toDb(ey) - toDb(ex)) : 0.0, k >= 20 && ex > 0.0, "", "no decay tails found");
    }

    // 18-19. Intentional distortion: crest factor and 1-8 kHz flatness of loud frames.
    {
        const auto lx = frameLevelDb(X);
        const double mx = *std::max_element(lx.begin(), lx.end());
        std::vector<double> dc, dfl;
        for (std::size_t t = 0; t < T; ++t) {
            if (!judged_[t] || lx[t] < mx - 20.0 || X.rms[t] <= 0.0f || Y.rms[t] <= 0.0f) continue;
            const double cx = 20.0 * std::log10(static_cast<double>(X.peak[t]) / X.rms[t]);
            const double cy = 20.0 * std::log10(std::max<double>(Y.peak[t], 1e-15) / Y.rms[t]);
            dc.push_back(std::fabs(cy - cx));
            // Grit texture is judged only on genuinely dense (noisy / distorted) frames: flatness above -12 dB.
            if (X.flatness[t] > -12.0f) dfl.push_back(std::fabs(static_cast<double>(Y.flatness[t]) - X.flatness[t]));
        }
        add("distortion_crest", mean(dc), dc.size() >= 20, "", "too few loud frames");
        add("distortion_texture", mean(dfl), dfl.size() >= 20, "", "too few loud, dense frames");
    }

    // 20-21. Timbre (gain-free long-term band shape) and low/mid/high balance.
    {
        std::vector<double> lx(NB, 0.0), ly(NB, 0.0);
        std::size_t nj = 0;
        for (std::size_t t = 0; t < T; ++t)
            if (judged_[t]) {
                ++nj;
                for (std::size_t b = 0; b < NB; ++b) { lx[b] += bE(X, t, b); ly[b] += bE(Y, t, b); }
            }
        const double tx = std::accumulate(lx.begin(), lx.end(), 0.0), ty = std::accumulate(ly.begin(), ly.end(), 0.0);
        const double mx = lx.empty() ? 0.0 : *std::max_element(lx.begin(), lx.end());
        const double g = toDb(ty) - toDb(tx);
        double worst = 0.0;
        std::size_t worstB = 0, used = 0;
        const double binHz = X.sampleRate / static_cast<double>(X.fftSize);
        for (std::size_t b = 0; b < NB; ++b) {
            // Musically significant bands only (within 30 dB of the strongest) with at least two FFT bins.
            if (lx[b] < mx * 1e-3 || lx[b] <= 0.0 || bands[b].hiHz - bands[b].loHz < 2.0 * binHz) continue;
            ++used;
            const double dv = std::fabs(toDb(ly[b]) - toDb(lx[b]) - g);
            if (dv > worst) { worst = dv; worstB = b; }
        }
        char d1[120];
        std::snprintf(d1, sizeof d1, "largest change near %.0f Hz", NB ? bands[worstB].centreHz : 0.0);
        add("timbre", worst, used >= 6 && tx > 0.0 && nj >= 20, d1, "too little material");
        double gx[3] = {0, 0, 0}, gy[3] = {0, 0, 0};
        for (std::size_t b = 0; b < NB; ++b) {
            const int k = bands[b].centreHz < 250.0 ? 0 : bands[b].centreHz <= 4000.0 ? 1 : 2;
            gx[k] += lx[b];
            gy[k] += ly[b];
        }
        double wb = 0.0;
        std::size_t ok = 0;
        for (int k = 0; k < 3; ++k) {
            if (tx <= 0.0 || ty <= 0.0 || gx[k] < tx * 1e-5) continue;
            ++ok;
            wb = std::max(wb, std::fabs(toDb(gy[k] / ty) - toDb(gx[k] / tx)));
        }
        add("balance", wb, ok >= 2 && nj >= 20, "", "too little material");
    }

    // 22. User protected regions.
    {
        double worst = -400.0;
        std::size_t k = 0;
        for (const auto& r : s_.overrides.regions) {
            if (!r.protect) continue;
            const std::size_t s0 = std::min(x_.frames(), static_cast<std::size_t>(std::floor(r.startSec * x_.sampleRate())));
            const std::size_t s1 = std::min(x_.frames(), static_cast<std::size_t>(std::ceil(r.endSec * x_.sampleRate())));
            if (s1 <= s0) continue;
            const double ex = regionBandEnergy(x_, nullptr, s0, s1, r.loHz, r.hiHz, X.fftSize);
            const double ed = regionBandEnergy(y, &x_, s0, s1, r.loHz, r.hiHz, X.fftSize);
            worst = std::max(worst, ed <= 0.0 ? -400.0 : toDb(ed / std::max(ex, 1e-30)));
            ++k;
        }
        add("user_protected", worst, k > 0, "", "no protected regions set");
    }

    std::size_t judgedCount = 0, failed = 0;
    for (const auto& c : V.criteria) {
        if (!c.applicable) continue;
        ++judgedCount;
        if (!c.pass) ++failed;
    }
    char b[300];
    if (V.pass)
        std::snprintf(b, sizeof b, "Musical DNA kept: all %zu checks for the %s profile passed (closest to its limit: %s at %.0f%%).",
                      judgedCount, toString(s_.profile), V.worstId.empty() ? "none" : criterionName(V.worstId), 100.0 * V.worstRatio);
    else
        std::snprintf(b, sizeof b, "Musical DNA DAMAGED: %zu of %zu checks failed for the %s profile (worst: %s).", failed, judgedCount,
                      toString(s_.profile), criterionName(V.worstId));
    V.text = b;
    return V;
}

// ------------------------------------------------------------------ protection, guard, choice

std::expected<AudioBuffer, std::string> applyProtection(const AudioBuffer& x, const AudioBuffer& candidate, const Mask& m) {
    if (!x.sameShape(candidate)) return std::unexpected("applyProtection: candidate shape differs from the original");
    if (m.fftSize == 0 || m.hop == 0 || m.frames != frameCount(x.frames(), m.hop) || m.p.size() != m.frames * m.bands)
        return std::unexpected("applyProtection: mask does not match this audio");
    bool any = false;
    for (float v : m.p) if (v > 0.0f) { any = true; break; }
    if (!any) return candidate;
    const std::size_t n = m.fftSize, hop = m.hop, half = n / 2, N = x.frames();
    const auto bands = thirdOctaveBands(m.sampleRate);
    std::vector<std::size_t> binBand(half + 1);
    for (std::size_t k = 0; k <= half; ++k) binBand[k] = nearestBand(bands, static_cast<double>(k) * m.sampleRate / static_cast<double>(n));
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));
    const stft::FftPlan plan(n);
    AudioBuffer y = x;
    auto doChannel = [&](int c) {
        const auto& xc = x.channel(c);
        const auto& cc = candidate.channel(c);
        std::vector<double> acc(N, 0.0), norm(N, 0.0);
        std::vector<cplx> X(n);
        for (std::size_t f = 0; f < m.frames; ++f) {
            const long long start = static_cast<long long>(f * hop) - static_cast<long long>(n / 2);
            bool nonzero = false;
            for (std::size_t i = 0; i < n; ++i) {
                const long long k = start + static_cast<long long>(i);
                double v = 0.0;
                if (k >= 0 && k < static_cast<long long>(N)) v = cc[static_cast<std::size_t>(k)] - xc[static_cast<std::size_t>(k)];
                if (v != 0.0) nonzero = true;
                X[i] = cplx(v * w[i], 0.0);
            }
            if (nonzero) {
                plan.forward(X);
                for (std::size_t k = 0; k <= half; ++k) {
                    const double g = 1.0 - static_cast<double>(m.p[f * m.bands + binBand[k]]);
                    X[k] *= g;
                    if (k > 0 && k < half) X[n - k] *= g;
                }
                plan.inverse(X);
            }
            for (std::size_t i = 0; i < n; ++i) {
                const long long k = start + static_cast<long long>(i);
                if (k < 0 || k >= static_cast<long long>(N)) continue;
                const std::size_t kk = static_cast<std::size_t>(k);
                if (nonzero) acc[kk] += X[i].real() * w[i];
                norm[kk] += w[i] * w[i];
            }
        }
        auto& yc = y.channel(c);
        for (std::size_t i = 0; i < N; ++i) yc[i] = xc[i] + (norm[i] > 1e-12 ? acc[i] / norm[i] : cc[i] - xc[i]);
    };
    par::forEach(static_cast<std::size_t>(x.channels()), [&](std::size_t c) { doChannel(static_cast<int>(c)); });
    return y;
}

namespace {
AudioBuffer blend(const AudioBuffer& x, const AudioBuffer& c, double w) {
    AudioBuffer y = x;
    for (int ch = 0; ch < x.channels(); ++ch) {
        auto& yc = y.channel(ch);
        const auto& cc = c.channel(ch);
        for (std::size_t i = 0; i < yc.size(); ++i) yc[i] += w * (cc[i] - yc[i]);
    }
    return y;
}
double changeEnergy(const AudioBuffer& x, const AudioBuffer& y) {
    double e = 0.0;
    for (int c = 0; c < x.channels(); ++c)
        for (std::size_t i = 0; i < x.frames(); ++i) { const double d = y.channel(c)[i] - x.channel(c)[i]; e += d * d; }
    return e;
}
} // namespace

std::expected<GuardResult, std::string> guard(const MusicalDna& dna, const AudioBuffer& candidate) {
    const AudioBuffer& x = dna.original();
    if (!candidate.sameShape(x) || candidate.sampleRate() != x.sampleRate()) return std::unexpected("guard: candidate shape differs from the original");
    GuardResult G;
    GuardTry t0;
    t0.step = "as is";
    t0.verdict = dna.evaluate(candidate);
    G.tries.push_back(t0);
    if (t0.verdict.pass) {
        G.out = candidate;
        G.chosenTry = 0;
        G.action = "Kept as is: the correction passed every Musical DNA check.";
        return G;
    }
    auto masked = applyProtection(x, candidate, dna.mask());
    if (!masked) return std::unexpected(masked.error());
    const bool hasMask = dna.mask().coverage() > 0.0;
    if (hasMask) {
        GuardTry t1;
        t1.step = "protected regions restored";
        t1.masked = true;
        t1.verdict = dna.evaluate(*masked);
        G.tries.push_back(t1);
        if (t1.verdict.pass) {
            G.out = std::move(*masked);
            G.chosenTry = 1;
            G.changed = true;
            G.action = "Protected regions restored: the correction was kept everywhere except the musical details it was damaging.";
            return G;
        }
    }
    const double weights[] = {0.7, 0.5, 0.35, 0.25, 0.18, 0.125};
    for (double w : weights) {
        GuardTry t;
        char b[80];
        std::snprintf(b, sizeof b, "%.1f%% strength%s", 100.0 * w, hasMask ? ", protected regions restored" : "");
        t.step = b;
        t.weight = w;
        t.masked = hasMask;
        AudioBuffer y = blend(x, *masked, w);
        t.verdict = dna.evaluate(y);
        G.tries.push_back(t);
        if (t.verdict.pass) {
            G.out = std::move(y);
            G.chosenTry = static_cast<int>(G.tries.size()) - 1;
            G.changed = true;
            char a[200];
            std::snprintf(a, sizeof a, "Backed off to %.1f%% of the correction%s: full strength was damaging the music.", 100.0 * w,
                          hasMask ? " (with protected regions restored)" : "");
            G.action = a;
            return G;
        }
    }
    G.out = x;
    G.chosenTry = -1;
    G.changed = true;
    G.action = "Rejected: every version of this correction damaged the music, so the original was kept (doing nothing was the right call).";
    return G;
}

std::expected<Choice, std::string> chooseCandidate(const MusicalDna& dna, const std::vector<AudioBuffer>& candidates,
                                                   const std::vector<std::string>& labels, const std::vector<double>& artifactGain) {
    if (!artifactGain.empty() && artifactGain.size() != candidates.size()) return std::unexpected("chooseCandidate: one artifact gain per candidate");
    Choice C;
    std::vector<double> change(candidates.size(), 0.0);
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        C.verdicts.push_back(dna.evaluate(candidates[i]));
        if (candidates[i].sameShape(dna.original())) change[i] = changeEnergy(dna.original(), candidates[i]);
    }
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (!C.verdicts[i].pass) continue;
        if (C.chosen < 0) { C.chosen = static_cast<int>(i); continue; }
        const std::size_t c = static_cast<std::size_t>(C.chosen);
        if (!artifactGain.empty()) {
            if (artifactGain[i] > artifactGain[c] + 1e-9 || (std::fabs(artifactGain[i] - artifactGain[c]) <= 1e-9 && change[i] < change[c]))
                C.chosen = static_cast<int>(i);
        } else if (change[i] < change[c]) {
            C.chosen = static_cast<int>(i);
        }
    }
    std::ostringstream o;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const std::string name = i < labels.size() ? labels[i] : "candidate " + std::to_string(i + 1);
        o << name << ": " << (C.verdicts[i].pass ? "passes" : "REJECTED") << " (" << C.verdicts[i].text << ")";
        if (!artifactGain.empty()) o << ", artifact improvement " << artifactGain[i];
        o << "\n";
    }
    if (C.chosen >= 0)
        o << "Chosen: " << (static_cast<std::size_t>(C.chosen) < labels.size() ? labels[static_cast<std::size_t>(C.chosen)] : "candidate " + std::to_string(C.chosen + 1)) << "\n";
    else
        o << "Chosen: none. Every candidate damaged the music, so the original is kept.\n";
    C.text = o.str();
    return C;
}

StemBalance stemBalance(const std::vector<const AudioBuffer*>& before, const std::vector<const AudioBuffer*>& after,
                        const std::vector<std::string>& labels, double limitDb) {
    StemBalance S;
    S.labels = labels;
    const std::size_t n = std::min(before.size(), after.size());
    std::vector<double> eb(n, 0.0), ea(n, 0.0);
    auto energy = [](const AudioBuffer* a) {
        double e = 0.0;
        if (!a) return e;
        for (int c = 0; c < a->channels(); ++c)
            for (double v : a->channel(c)) e += v * v;
        return e;
    };
    double tb = 0.0, ta = 0.0;
    for (std::size_t i = 0; i < n; ++i) { eb[i] = energy(before[i]); ea[i] = energy(after[i]); tb += eb[i]; ta += ea[i]; }
    for (std::size_t i = 0; i < n; ++i) {
        double d = 0.0;
        if (tb > 0.0 && ta > 0.0 && eb[i] > tb * 1e-6) d = toDb(ea[i] / ta) - toDb(eb[i] / tb);
        S.changeDb.push_back(d);
        S.worstDb = std::max(S.worstDb, std::fabs(d));
    }
    S.pass = S.worstDb <= limitDb;
    return S;
}

std::string maskToPgm(const Mask& m, std::size_t maxWidth) {
    const std::size_t W = std::max<std::size_t>(1, std::min(m.frames, maxWidth));
    const std::size_t rowsPerBand = 4;
    const std::size_t H = std::max<std::size_t>(1, m.bands * rowsPerBand);
    std::string out = "P5\n" + std::to_string(W) + " " + std::to_string(H) + "\n255\n";
    std::vector<unsigned char> img(W * H, 0);
    for (std::size_t x = 0; x < W && m.frames > 0; ++x) {
        const std::size_t f0 = x * m.frames / W, f1 = std::max(f0 + 1, (x + 1) * m.frames / W);
        for (std::size_t b = 0; b < m.bands; ++b) {
            float v = 0.0f;
            for (std::size_t f = f0; f < f1 && f < m.frames; ++f) v = std::max(v, m.at(f, b));
            const auto px = static_cast<unsigned char>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
            for (std::size_t r = 0; r < rowsPerBand; ++r) img[(H - 1 - (b * rowsPerBand + r)) * W + x] = px;
        }
    }
    out.append(reinterpret_cast<const char*>(img.data()), img.size());
    return out;
}

// ------------------------------------------------------------------ reports

namespace {
std::string jsonEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
        else o += c;
    }
    return o;
}
std::string num(double v) {
    if (!std::isfinite(v)) return "null";
    char b[40];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}
} // namespace

std::string toPlainText(const Verdict& v) {
    std::ostringstream o;
    o << v.text << "\n";
    for (const auto& c : v.criteria) o << "  " << (c.applicable ? (c.pass ? "[ok]   " : "[FAIL] ") : "[--]   ") << c.text << "\n";
    return o.str();
}

std::string toJson(const Verdict& v) {
    std::ostringstream o;
    o << "{\"pass\":" << (v.pass ? "true" : "false") << ",\"worst\":\"" << v.worstId << "\",\"worstRatio\":" << num(v.worstRatio)
      << ",\"text\":\"" << jsonEscape(v.text) << "\",\"criteria\":[";
    for (std::size_t i = 0; i < v.criteria.size(); ++i) {
        const auto& c = v.criteria[i];
        if (i) o << ",";
        o << "{\"id\":\"" << c.id << "\",\"name\":\"" << jsonEscape(c.name) << "\",\"unit\":\"" << c.unit << "\",\"measured\":" << num(c.measured)
          << ",\"limit\":" << num(c.limit) << ",\"judged\":" << (c.applicable ? "true" : "false") << ",\"pass\":" << (c.pass ? "true" : "false")
          << ",\"text\":\"" << jsonEscape(c.text) << "\"}";
    }
    o << "]}";
    return o.str();
}

std::string toPlainText(const DnaSummary& s, Profile p) {
    char b[900];
    std::snprintf(b, sizeof b,
                  "Musical DNA of the original (%s profile), %.1f s:\n"
                  "  clearly pitched (sung/played notes): %.0f%% of active frames\n"
                  "  attacks found: %zu kick/bass, %zu pick/instrument, %zu drum top\n"
                  "  tempo estimate: %.1f BPM\n"
                  "  loudness range: %.1f dB\n"
                  "  stereo correlation: %.2f (1 = mono)\n"
                  "  stretches of vibrato / pitch movement: %zu\n"
                  "  protected-region mask covers %.1f%% of the time-frequency map\n",
                  toString(p), s.seconds, 100.0 * s.voicedShare, s.onsets[0], s.onsets[1], s.onsets[2], s.tempoBpm, s.loudnessRangeDb,
                  s.stereoWidthCorr, s.vibratoRuns, 100.0 * s.maskCoverage);
    return b;
}

std::string toJson(const DnaSummary& s, Profile p) {
    std::ostringstream o;
    o << "{\"profile\":\"" << toString(p) << "\",\"seconds\":" << num(s.seconds) << ",\"voicedShare\":" << num(s.voicedShare)
      << ",\"onsets\":{\"low\":" << s.onsets[0] << ",\"mid\":" << s.onsets[1] << ",\"high\":" << s.onsets[2] << "},\"tempoBpm\":" << num(s.tempoBpm)
      << ",\"loudnessRangeDb\":" << num(s.loudnessRangeDb) << ",\"stereoCorrelation\":" << num(s.stereoWidthCorr)
      << ",\"vibratoRuns\":" << s.vibratoRuns << ",\"maskCoverage\":" << num(s.maskCoverage) << "}";
    return o.str();
}

std::string toPlainText(const GuardResult& g) {
    std::ostringstream o;
    o << "Musical DNA guard: " << g.action << "\n";
    for (std::size_t i = 0; i < g.tries.size(); ++i) {
        const auto& t = g.tries[i];
        o << "  try " << (i + 1) << " (" << t.step << "): " << (t.verdict.pass ? "passes" : "fails") << " - " << t.verdict.text << "\n";
    }
    const auto& last = g.tries[g.chosenTry >= 0 ? static_cast<std::size_t>(g.chosenTry) : 0].verdict;
    o << toPlainText(last);
    return o.str();
}

std::string toJson(const GuardResult& g) {
    std::ostringstream o;
    o << "{\"action\":\"" << jsonEscape(g.action) << "\",\"chosenTry\":" << g.chosenTry << ",\"changed\":" << (g.changed ? "true" : "false") << ",\"tries\":[";
    for (std::size_t i = 0; i < g.tries.size(); ++i) {
        if (i) o << ",";
        o << "{\"step\":\"" << jsonEscape(g.tries[i].step) << "\",\"weight\":" << num(g.tries[i].weight) << ",\"masked\":" << (g.tries[i].masked ? "true" : "false")
          << ",\"verdict\":" << toJson(g.tries[i].verdict) << "}";
    }
    o << "]}";
    return o.str();
}

} // namespace cw::dna
