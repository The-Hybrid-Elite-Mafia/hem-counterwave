#include "engines/neural/VocalRebuild.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <numeric>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace cw::neural {

namespace {

using cpx = std::complex<double>;

// Radix-2 FFT of size kNfft with precomputed twiddles and bit reversal (the STFT runs it ~4 000 times per 10 s chunk).
class Fft2048 {
public:
    Fft2048() {
        for (int k = 0; k < kNfft / 2; ++k) {
            const double a = -2.0 * std::numbers::pi * k / kNfft;
            tw_[static_cast<std::size_t>(k)] = cpx(std::cos(a), std::sin(a));
        }
        int bits = 0;
        while ((1 << bits) < kNfft) ++bits;
        for (int i = 0; i < kNfft; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            rev_[static_cast<std::size_t>(i)] = r;
        }
    }
    // inverse: conjugate twiddles and scale by 1/N.
    void run(std::array<cpx, kNfft>& x, bool inverse) const {
        for (int i = 0; i < kNfft; ++i) {
            const int j = rev_[static_cast<std::size_t>(i)];
            if (i < j) std::swap(x[static_cast<std::size_t>(i)], x[static_cast<std::size_t>(j)]);
        }
        for (int len = 2; len <= kNfft; len <<= 1) {
            const int half = len / 2;
            const int step = kNfft / len;
            for (int i = 0; i < kNfft; i += len) {
                for (int k = 0; k < half; ++k) {
                    cpx w = tw_[static_cast<std::size_t>(k * step)];
                    if (inverse) w = std::conj(w);
                    const cpx u = x[static_cast<std::size_t>(i + k)];
                    const cpx v = x[static_cast<std::size_t>(i + k + half)] * w;
                    x[static_cast<std::size_t>(i + k)] = u + v;
                    x[static_cast<std::size_t>(i + k + half)] = u - v;
                }
            }
        }
        if (inverse)
            for (auto& c : x) c /= static_cast<double>(kNfft);
    }

private:
    std::array<cpx, kNfft / 2> tw_{};
    std::array<int, kNfft> rev_{};
};

const Fft2048& fft() {
    static const Fft2048 f;
    return f;
}

const std::array<double, kNfft>& hannWindow() {
    static const std::array<double, kNfft> w = [] {
        std::array<double, kNfft> a{};
        for (int i = 0; i < kNfft; ++i) a[static_cast<std::size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / kNfft);
        return a;
    }();
    return w;
}

inline std::size_t reflectIndex(std::ptrdiff_t i, std::size_t len) {
    // numpy/torch "reflect": mirror without repeating the edge sample.
    const auto n = static_cast<std::ptrdiff_t>(len);
    if (n == 1) return 0;
    while (i < 0 || i >= n) {
        if (i < 0) i = -i;
        if (i >= n) i = 2 * (n - 1) - i;
    }
    return static_cast<std::size_t>(i);
}

double toDb(double ratio) { return ratio > 0.0 ? 10.0 * std::log10(ratio) : -400.0; }

double energyOf(const std::vector<float>& a, const std::vector<float>& b) {
    double e = 0.0;
    for (float v : a) e += static_cast<double>(v) * v;
    for (float v : b) e += static_cast<double>(v) * v;
    return e;
}

double diffEnergy(const std::vector<float>& a0, const std::vector<float>& b0, const std::vector<float>& a1, const std::vector<float>& b1) {
    double e = 0.0;
    for (std::size_t i = 0; i < a0.size(); ++i) {
        const double d = static_cast<double>(a0[i]) - a1[i];
        e += d * d;
    }
    for (std::size_t i = 0; i < b0.size(); ++i) {
        const double d = static_cast<double>(b0[i]) - b1[i];
        e += d * d;
    }
    return e;
}

double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    const double q = x * x / 4.0;
    for (int k = 1; k < 200; ++k) {
        term *= q / (static_cast<double>(k) * k);
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}

std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
        else o += c;
    }
    return o;
}

} // namespace

const char* stageName(Stage s) {
    switch (s) {
    case Stage::Denoise: return "de-noise";
    case Stage::Vocal: return "vocal rebuild";
    case Stage::Dereverb: return "de-reverb";
    }
    return "?";
}
int stageHop(Stage s) { return s == Stage::Vocal ? 512 : 441; }
const char* stageFile(Stage s) {
    switch (s) {
    case Stage::Denoise: return "denoise.onnx";
    case Stage::Vocal: return "vox_mss.onnx";
    case Stage::Dereverb: return "dereverb.onnx";
    }
    return "";
}

// ---------------------------------------------------------------- STFT / ISTFT
std::size_t stftPacked(const std::vector<float>& left, const std::vector<float>& right, int hop, std::vector<float>& spec) {
    const std::size_t len = left.size();
    const std::size_t frames = 1 + len / static_cast<std::size_t>(hop);
    spec.assign(static_cast<std::size_t>(kRows) * frames * 2, 0.0f);
    const auto& w = hannWindow();
    std::array<cpx, kNfft> z{};
    for (std::size_t t = 0; t < frames; ++t) {
        const auto start = static_cast<std::ptrdiff_t>(t * static_cast<std::size_t>(hop)) - kNfft / 2;
        for (int n = 0; n < kNfft; ++n) {
            const std::size_t idx = reflectIndex(start + n, len);
            const double wn = w[static_cast<std::size_t>(n)];
            z[static_cast<std::size_t>(n)] = cpx(left[idx] * wn, right[idx] * wn);
        }
        fft().run(z, false);
        for (int k = 0; k < kBins; ++k) {
            const cpx a = z[static_cast<std::size_t>(k)];
            const cpx b = std::conj(z[static_cast<std::size_t>((kNfft - k) % kNfft)]);
            const cpx xl = 0.5 * (a + b);
            const cpx xr = cpx(0.0, -0.5) * (a - b);
            const std::size_t rl = (static_cast<std::size_t>(k) * 2 * frames + t) * 2;
            const std::size_t rr = ((static_cast<std::size_t>(k) * 2 + 1) * frames + t) * 2;
            spec[rl] = static_cast<float>(xl.real());
            spec[rl + 1] = static_cast<float>(xl.imag());
            spec[rr] = static_cast<float>(xr.real());
            spec[rr + 1] = static_cast<float>(xr.imag());
        }
    }
    return frames;
}

void istftPacked(const std::vector<float>& spec, std::size_t frames, int hop, std::size_t len, std::vector<float>& left, std::vector<float>& right) {
    const std::size_t total = static_cast<std::size_t>(kNfft) + static_cast<std::size_t>(hop) * (frames - 1);
    std::vector<double> ol(total, 0.0), orr(total, 0.0), ws(total, 0.0);
    const auto& w = hannWindow();
    std::array<cpx, kNfft> z{};
    for (std::size_t t = 0; t < frames; ++t) {
        for (int k = 0; k < kBins; ++k) {
            const std::size_t rl = (static_cast<std::size_t>(k) * 2 * frames + t) * 2;
            const std::size_t rr = ((static_cast<std::size_t>(k) * 2 + 1) * frames + t) * 2;
            cpx xl(spec[rl], spec[rl + 1]);
            cpx xr(spec[rr], spec[rr + 1]);
            if (k == 0 || k == kBins - 1) { // irfft ignores the imaginary part of DC and Nyquist
                xl.imag(0.0);
                xr.imag(0.0);
            }
            z[static_cast<std::size_t>(k)] = xl + cpx(0.0, 1.0) * xr;
            if (k > 0 && k < kBins - 1) z[static_cast<std::size_t>(kNfft - k)] = std::conj(xl) + cpx(0.0, 1.0) * std::conj(xr);
        }
        fft().run(z, true);
        const std::size_t o = t * static_cast<std::size_t>(hop);
        for (int n = 0; n < kNfft; ++n) {
            const double wn = w[static_cast<std::size_t>(n)];
            ol[o + static_cast<std::size_t>(n)] += z[static_cast<std::size_t>(n)].real() * wn;
            orr[o + static_cast<std::size_t>(n)] += z[static_cast<std::size_t>(n)].imag() * wn;
            ws[o + static_cast<std::size_t>(n)] += wn * wn;
        }
    }
    left.assign(len, 0.0f);
    right.assign(len, 0.0f);
    for (std::size_t i = 0; i < len; ++i) {
        const std::size_t j = i + kNfft / 2;
        if (j >= total) break;
        const double d = ws[j] > 1e-11 ? ws[j] : 1.0;
        left[i] = static_cast<float>(ol[j] / d);
        right[i] = static_cast<float>(orr[j] / d);
    }
}

// ---------------------------------------------------------------- resampler
std::vector<double> resample(const std::vector<double>& x, int fromRate, int toRate) {
    if (fromRate <= 0 || toRate <= 0) return {};
    const int g = std::gcd(fromRate, toRate);
    const int up = toRate / g;
    const int down = fromRate / g;
    if (up == down || x.empty()) return x;
    constexpr double kZeroCrossings = 32.0;
    constexpr double kBeta = 10.0;
    constexpr double kPassband = 0.95; // cutoff as a share of the lower Nyquist frequency
    const double fc = std::min(1.0, static_cast<double>(up) / down) * kPassband;
    const double width = kZeroCrossings / fc; // kernel half-width in input samples
    const int K = static_cast<int>(std::ceil(width));
    const int taps = 2 * K;
    std::vector<double> table(static_cast<std::size_t>(up) * taps);
    const double i0b = besselI0(kBeta);
    for (int p = 0; p < up; ++p) {
        const double frac = static_cast<double>(p) / up;
        double sum = 0.0;
        for (int j = 0; j < taps; ++j) {
            const double tau = static_cast<double>(j - K + 1) - frac;
            const double r = tau / width;
            double h = 0.0;
            if (std::abs(r) <= 1.0) {
                const double arg = std::numbers::pi * fc * tau;
                const double sinc = std::abs(arg) < 1e-12 ? 1.0 : std::sin(arg) / arg;
                h = fc * sinc * besselI0(kBeta * std::sqrt(1.0 - r * r)) / i0b;
            }
            table[static_cast<std::size_t>(p) * taps + static_cast<std::size_t>(j)] = h;
            sum += h;
        }
        if (sum != 0.0)
            for (int j = 0; j < taps; ++j) table[static_cast<std::size_t>(p) * taps + static_cast<std::size_t>(j)] /= sum;
    }
    const auto n = static_cast<std::uint64_t>(x.size());
    const std::uint64_t outLen = (n * static_cast<std::uint64_t>(up) + static_cast<std::uint64_t>(down) - 1) / static_cast<std::uint64_t>(down);
    std::vector<double> y(static_cast<std::size_t>(outLen), 0.0);
    const auto len = static_cast<std::ptrdiff_t>(x.size());
    for (std::uint64_t m = 0; m < outLen; ++m) {
        const std::uint64_t pos = m * static_cast<std::uint64_t>(down);
        const auto base = static_cast<std::ptrdiff_t>(pos / static_cast<std::uint64_t>(up));
        const auto p = static_cast<std::size_t>(pos % static_cast<std::uint64_t>(up));
        const double* h = &table[p * static_cast<std::size_t>(taps)];
        double acc = 0.0;
        const std::ptrdiff_t first = base - K + 1;
        const std::ptrdiff_t lo = std::max<std::ptrdiff_t>(0, -first);
        const std::ptrdiff_t hi = std::min<std::ptrdiff_t>(taps, len - first);
        for (std::ptrdiff_t j = lo; j < hi; ++j) acc += x[static_cast<std::size_t>(first + j)] * h[j];
        y[static_cast<std::size_t>(m)] = acc;
    }
    return y;
}

// ---------------------------------------------------------------- chunked model run
std::expected<void, std::string> runChunked(ISpectralModel& model, int hop, std::vector<float>& left, std::vector<float>& right,
                                            const ChunkProgress& progress) {
    const std::size_t L = left.size();
    if (right.size() != L) return std::unexpected("left and right channels differ in length");
    if (L == 0) return {};
    const std::size_t step = kChunk - kOverlap;
    std::size_t n = 1;
    if (L > kOverlap) n = std::max<std::size_t>(1, (L - kOverlap + step - 1) / step);
    const std::size_t padded = n * step + kOverlap;
    std::vector<double> outL(padded, 0.0), outR(padded, 0.0);
    std::vector<float> inL(kChunk), inR(kChunk), spec, modSpec, yl, yr;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t s = i * step;
        for (std::size_t k = 0; k < kChunk; ++k) {
            const std::size_t j = s + k;
            inL[k] = j < L ? left[j] : 0.0f;
            inR[k] = j < L ? right[j] : 0.0f;
        }
        const std::size_t frames = stftPacked(inL, inR, hop, spec);
        auto r = model.run(spec, frames, modSpec);
        if (!r) return std::unexpected(r.error());
        if (modSpec.size() != spec.size()) return std::unexpected("the model returned a spectrum of the wrong size");
        istftPacked(modSpec, frames, hop, kChunk, yl, yr);
        for (std::size_t k = 0; k < kChunk; ++k) {
            double wgt = 1.0;
            if (i > 0 && k < kOverlap) wgt = static_cast<double>(k) / static_cast<double>(kOverlap - 1);
            if (i + 1 < n && k >= kChunk - kOverlap) wgt = 1.0 - static_cast<double>(k - (kChunk - kOverlap)) / static_cast<double>(kOverlap - 1);
            outL[s + k] += yl[k] * wgt;
            outR[s + k] += yr[k] * wgt;
        }
        if (progress) progress(i + 1, n);
    }
    for (std::size_t k = 0; k < L; ++k) {
        left[k] = static_cast<float>(outL[k]);
        right[k] = static_cast<float>(outR[k]);
    }
    return {};
}

// ---------------------------------------------------------------- the chain
std::expected<RebuildReport, std::string> rebuildVocal(const AudioBuffer& in, const ModelLoader& loader, AudioBuffer& out,
                                                       const RebuildProgress& progress) {
    const auto t0 = std::chrono::steady_clock::now();
    const int ch = in.channels();
    if (ch < 1 || ch > 2) return std::unexpected("AI Vocal Rebuild takes a mono or stereo vocal");
    if (in.frames() == 0) return std::unexpected("the vocal is empty");
    const double srD = in.sampleRate();
    const int sr = static_cast<int>(std::lround(srD));
    if (sr <= 0 || std::abs(srD - sr) > 1e-6) return std::unexpected("AI Vocal Rebuild needs a whole-number sample rate");
    if (!loader) return std::unexpected("no AI models loaded");

    RebuildReport rep;
    auto say = [&](double f, const std::string& t) {
        if (progress) progress(std::clamp(f, 0.0, 1.0), t);
    };
    say(0.0, "AI Vocal Rebuild: resampling to 44.1 kHz");
    std::vector<float> L, R;
    {
        auto l = resample(in.channel(0), sr, kModelRate);
        auto r = ch == 2 ? resample(in.channel(1), sr, kModelRate) : l;
        L.assign(l.begin(), l.end());
        R.assign(r.begin(), r.end());
    }
    const double eIn = energyOf(L, R);
    const double n2 = 2.0 * static_cast<double>(L.size());
    rep.inputRmsDbfs = eIn > 0.0 ? toDb(eIn / n2) : -400.0;

    // Share of the total time each step takes (measured on CPU: the two Mel-band models are about twice the BS model).
    const double weight[3] = {0.4, 0.2, 0.4};
    double base = 0.0;
    std::vector<float> preL, preR;
    for (int si = 0; si < 3; ++si) {
        const auto stage = static_cast<Stage>(si);
        const std::string name = stageName(stage);
        say(base, "AI Vocal Rebuild: loading the " + name + " model");
        auto model = loader(stage);
        if (!model) return std::unexpected(model.error());
        if (!*model) return std::unexpected("the " + name + " model could not be loaded");
        preL = L;
        preR = R;
        const double eBefore = energyOf(L, R);
        auto r = runChunked(**model, stageHop(stage), L, R, [&](std::size_t done, std::size_t total) {
            say(base + weight[si] * static_cast<double>(done) / static_cast<double>(total),
                "AI Vocal Rebuild: " + name + " " + std::to_string(done) + "/" + std::to_string(total));
        });
        model->reset();
        if (!r) return std::unexpected("AI " + name + " failed: " + r.error());
        const double change = eBefore > 0.0 ? toDb(diffEnergy(preL, preR, L, R) / eBefore) : -400.0;
        if (stage == Stage::Denoise) rep.denoiseChangeDb = change;
        if (stage == Stage::Vocal) rep.vocalChangeDb = change;
        if (stage == Stage::Dereverb) {
            rep.dereverbChangeDb = change;
            const double eAfter = energyOf(L, R);
            const double drop = (eBefore > 0.0 && eAfter > 0.0) ? 10.0 * std::log10(eBefore / eAfter) : (eBefore > 0.0 ? 400.0 : 0.0);
            if (drop > kDereverbRejectDb) {
                rep.dereverbRejected = true;
                L.swap(preL);
                R.swap(preR);
                char b[160];
                std::snprintf(b, sizeof b, "De-reverb came out %.1f dB quieter than its input (limit %.0f dB): its result was not used.", drop,
                              kDereverbRejectDb);
                rep.notes.push_back(b);
            }
        }
        base += weight[si];
    }
    preL.clear();
    preR.clear();

    say(0.99, "AI Vocal Rebuild: resampling back");
    std::vector<double> l(L.begin(), L.end()), r(R.begin(), R.end());
    L.clear();
    R.clear();
    auto lo = resample(l, kModelRate, sr);
    auto ro = resample(r, kModelRate, sr);
    lo.resize(in.frames(), 0.0);
    ro.resize(in.frames(), 0.0);
    out = AudioBuffer(ch, in.frames(), srD);
    if (ch == 2) {
        out.channel(0) = std::move(lo);
        out.channel(1) = std::move(ro);
    } else {
        auto& m = out.channel(0);
        for (std::size_t k = 0; k < m.size(); ++k) m[k] = 0.5 * (lo[k] + ro[k]);
        rep.notes.push_back("Mono vocal: processed as identical left/right and averaged back to mono.");
    }
    double eOut = 0.0, eDiff = 0.0, eSrc = 0.0;
    for (int c = 0; c < ch; ++c) {
        const auto& a = in.channel(c);
        const auto& b = out.channel(c);
        for (std::size_t k = 0; k < a.size(); ++k) {
            eSrc += a[k] * a[k];
            eOut += b[k] * b[k];
            const double d = a[k] - b[k];
            eDiff += d * d;
        }
    }
    const double nOut = static_cast<double>(ch) * static_cast<double>(in.frames());
    rep.outputRmsDbfs = eOut > 0.0 ? toDb(eOut / nOut) : -400.0;
    rep.totalChangeReInputDb = eSrc > 0.0 ? toDb(eDiff / eSrc) : -400.0;
    if (eSrc > 0.0 && eOut <= eSrc * 1e-6) rep.notes.push_back("WARNING: the AI output is more than 60 dB quieter than the input (the models did not hear a voice).");
    rep.notes.push_back("Generative: the AI re-renders the voice. The DIFFERENCE file shows everything it changed.");
    rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    say(1.0, "AI Vocal Rebuild: done");
    return rep;
}

std::string toPlainText(const RebuildReport& r) {
    std::ostringstream o;
    char b[256];
    o << "HEM AI VOCAL REBUILD (generative, optional)\n";
    std::snprintf(b, sizeof b, "  Input rms %.1f dBFS, output rms %.1f dBFS\n", r.inputRmsDbfs, r.outputRmsDbfs);
    o << b;
    std::snprintf(b, sizeof b, "  Step changes (re each step's input): de-noise %.1f dB, vocal rebuild %.1f dB, de-reverb %.1f dB%s\n", r.denoiseChangeDb,
                  r.vocalChangeDb, r.dereverbChangeDb, r.dereverbRejected ? " (REJECTED, not used)" : "");
    o << b;
    std::snprintf(b, sizeof b, "  Total change: %.1f dB re the input vocal\n", r.totalChangeReInputDb);
    o << b;
    std::snprintf(b, sizeof b, "  Time: %.1f s\n", r.seconds);
    o << b;
    for (const auto& n : r.notes) o << "  " << n << "\n";
    return o.str();
}

std::string toJson(const RebuildReport& r) {
    std::ostringstream o;
    o.precision(8);
    o << "{\n  \"engine\": \"cw.ai_vocal_rebuild\",\n  \"generative\": true,\n  \"input_rms_dbfs\": " << r.inputRmsDbfs << ",\n  \"output_rms_dbfs\": "
      << r.outputRmsDbfs << ",\n  \"denoise_change_db\": " << r.denoiseChangeDb << ",\n  \"vocal_change_db\": " << r.vocalChangeDb
      << ",\n  \"dereverb_change_db\": " << r.dereverbChangeDb << ",\n  \"dereverb_rejected\": " << (r.dereverbRejected ? "true" : "false")
      << ",\n  \"total_change_re_input_db\": " << r.totalChangeReInputDb << ",\n  \"seconds\": " << r.seconds << ",\n  \"notes\": [";
    for (std::size_t i = 0; i < r.notes.size(); ++i) o << (i ? ", " : "") << "\"" << esc(r.notes[i]) << "\"";
    o << "]\n}\n";
    return o.str();
}

EngineCapabilities capabilities() {
    EngineCapabilities c;
    c.id = "cw.ai_vocal_rebuild";
    c.name = "AI Vocal Rebuild";
    c.version = "1.0.0";
    c.algorithm =
        "xlance-msr vocal chain run through ONNX Runtime: Mel-band RoFormer de-noise -> BS-RoFormer vocal restoration -> Mel-band RoFormer "
        "de-reverb (rejected when >10 dB quieter), 10 s chunks with 1 s crossfade, torch-compatible STFT in C++. Optional, off by default.";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = true;
    c.estimatesMissingData = true;
    return c;
}

// ---------------------------------------------------------------- pack discovery
std::filesystem::path executableDir() {
#ifdef _WIN32
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n > 0 && n < buf.size()) {
        buf.resize(n);
        return std::filesystem::path(buf).parent_path();
    }
#else
    std::error_code ec;
    auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec) return p.parent_path();
#endif
    std::error_code ec2;
    return std::filesystem::current_path(ec2);
}

namespace {
const char* runtimeFileName() {
#ifdef _WIN32
    return "onnxruntime.dll";
#else
    return "libonnxruntime.so";
#endif
}
} // namespace

std::string packProblem(const std::filesystem::path& dir) {
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return "AI Vocal Pack folder not found (" + dir.string() + ")";
    for (Stage s : {Stage::Denoise, Stage::Vocal, Stage::Dereverb})
        if (!std::filesystem::is_regular_file(dir / stageFile(s), ec))
            return std::string("AI Vocal Pack is missing ") + stageFile(s) + " (" + dir.string() + ")";
    if (!std::filesystem::is_regular_file(dir / runtimeFileName(), ec))
        return std::string("AI Vocal Pack is missing the ONNX Runtime library ") + runtimeFileName() + " (" + dir.string() + ")";
    return {};
}

std::filesystem::path findPackDir(const std::filesystem::path& explicitDir) {
    if (!explicitDir.empty()) return explicitDir;
#ifdef _WIN32
    std::wstring env(32768, L'\0');
    const DWORD n = GetEnvironmentVariableW(L"CW_AI_VOCAL_PACK", env.data(), static_cast<DWORD>(env.size()));
    if (n > 0 && n < env.size()) {
        env.resize(n);
        return std::filesystem::path(env);
    }
#else
    if (const char* e = std::getenv("CW_AI_VOCAL_PACK"); e && *e) return std::filesystem::path(e);
#endif
    return executableDir() / kPackFolderName;
}

bool isLeadVocalLabel(const std::string& label) {
    std::string s;
    for (char c : label)
        if (!std::isspace(static_cast<unsigned char>(c)) && c != '_' && c != '-') s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s == "vocals" || s == "vocal" || s == "leadvocals" || s == "leadvocal";
}

} // namespace cw::neural
