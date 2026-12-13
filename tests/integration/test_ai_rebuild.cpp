// AI Rebuild (optional, generative) — everything that is CounterWave's own code: the torch-compatible STFT/ISTFT, the
// resampler, the 10 s / 1 s chunking, the recipe chain (including the de-reverb guard), the stem-session hook and the
// AI pack checks. The neural networks themselves are replaced by small fake models here; the real ONNX models were
// checked separately against the original PyTorch code (reports/phase_M_neural_investigation.md).
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "engines/clean/AutoChain.h"
#include "engines/neural/AiRebuild.h"
#include "engines/stems/StemSession.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <numbers>
#include <random>

using namespace cw;

namespace {

std::vector<float> noise(std::size_t n, unsigned seed, float amp = 0.3f) {
    std::mt19937 g(seed);
    std::normal_distribution<float> d(0.0f, amp);
    std::vector<float> v(n);
    for (auto& x : v) x = d(g);
    return v;
}

double relErrDb(const std::vector<double>& ref, const std::vector<double>& x, std::size_t a, std::size_t b) {
    double e = 0.0, s = 0.0;
    for (std::size_t i = a; i < b; ++i) {
        const double d = ref[i] - x[i];
        e += d * d;
        s += ref[i] * ref[i];
    }
    return 10.0 * std::log10((e + 1e-300) / (s + 1e-300));
}

// Multiplies the spectrum by a constant (identity when g = 1). Counts its calls.
class GainModel final : public neural::ISpectralModel {
public:
    explicit GainModel(float g, int* calls = nullptr) : g_(g), calls_(calls) {}
    std::expected<void, std::string> run(const std::vector<float>& spec, std::size_t frames, std::vector<float>& out) override {
        if (spec.size() != static_cast<std::size_t>(neural::kRows) * frames * 2) return std::unexpected("bad size");
        out.resize(spec.size());
        for (std::size_t i = 0; i < spec.size(); ++i) out[i] = spec[i] * g_;
        if (calls_) ++*calls_;
        return {};
    }

private:
    float g_;
    int* calls_;
};

class FailingModel final : public neural::ISpectralModel {
public:
    std::expected<void, std::string> run(const std::vector<float>&, std::size_t, std::vector<float>&) override { return std::unexpected("boom"); }
};

// Fake pack: each model file gets its own gain.
neural::ModelLoader gainLoader(std::map<std::string, float> gains, std::vector<std::string>* loaded = nullptr) {
    return [gains, loaded](const std::string& file) -> std::expected<std::unique_ptr<neural::ISpectralModel>, std::string> {
        if (loaded) loaded->push_back(file);
        auto it = gains.find(file);
        const float g = it == gains.end() ? 1.0f : it->second;
        return std::unique_ptr<neural::ISpectralModel>(new GainModel(g));
    };
}

AudioBuffer tone(double fs, double seconds, double f0, double amp, int channels = 2) {
    AudioBuffer a(channels, static_cast<std::size_t>(seconds * fs), fs);
    for (int c = 0; c < channels; ++c)
        for (std::size_t i = 0; i < a.frames(); ++i)
            a.channel(c)[i] = amp * (c == 0 ? 1.0 : 0.7) * std::sin(2.0 * std::numbers::pi * f0 * static_cast<double>(i) / fs + 0.3 * c);
    return a;
}

} // namespace

TEST(ai_stft_roundtrip_is_exact_for_both_hops) {
    const auto l = noise(100000, 1), r = noise(100000, 2);
    for (int hop : {441, 512}) {
        std::vector<float> spec, yl, yr;
        const std::size_t frames = neural::stftPacked(l, r, hop, spec);
        CHECK(frames == 1 + 100000 / static_cast<std::size_t>(hop)); // torch.stft(center=True) frame count
        CHECK(spec.size() == static_cast<std::size_t>(neural::kRows) * frames * 2);
        neural::istftPacked(spec, frames, hop, l.size(), yl, yr);
        double m = 0.0;
        for (std::size_t i = 0; i < l.size(); ++i) m = std::max({m, std::fabs(static_cast<double>(yl[i]) - l[i]), std::fabs(static_cast<double>(yr[i]) - r[i])});
        INFO("hop %d: round trip max error %.3g", hop, m);
        CHECK(m < 2e-5);
    }
}

TEST(ai_stft_layout_matches_torch_packing) {
    // Exact bin 64 sine: left amplitude 1, right 0.5 (phase 0). Torch scaling: |X| = A * sum(window) / 2 = A * 512.
    const std::size_t n = 20000;
    const double f = 64.0 / neural::kNfft;
    std::vector<float> l(n), r(n);
    for (std::size_t i = 0; i < n; ++i) {
        l[i] = static_cast<float>(std::cos(2.0 * std::numbers::pi * f * static_cast<double>(i)));
        r[i] = 0.5f * l[i];
    }
    std::vector<float> spec;
    const std::size_t T = neural::stftPacked(l, r, 512, spec);
    const std::size_t t = T / 2;
    auto mag = [&](int row) {
        const std::size_t k = (static_cast<std::size_t>(row) * T + t) * 2;
        return std::hypot(static_cast<double>(spec[k]), static_cast<double>(spec[k + 1]));
    };
    CHECK_NEAR(mag(2 * 64), 512.0, 0.5);     // row = bin * 2 + channel: left
    CHECK_NEAR(mag(2 * 64 + 1), 256.0, 0.25); // right
    CHECK(mag(2 * 10) < 1e-3 && mag(2 * 200 + 1) < 1e-3);
    // Frame 0 is centred on sample 0 with reflect padding: its DC is the window-weighted mean of the mirrored edge.
    double dc = 0.0;
    const auto w = [](int k) { return 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * k / neural::kNfft); };
    for (int k = 0; k < neural::kNfft; ++k) {
        const int idx = std::abs(k - neural::kNfft / 2);
        dc += l[static_cast<std::size_t>(idx)] * w(k);
    }
    CHECK_NEAR(spec[0], dc, 1e-2);
}

TEST(ai_resampler_keeps_the_band_and_blocks_aliases) {
    const std::size_t n = 48000 * 3;
    std::vector<double> x(n), hi(n);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / 48000.0);
        hi[i] = 0.5 * std::sin(2.0 * std::numbers::pi * 23000.0 * static_cast<double>(i) / 48000.0); // above 22.05 kHz
    }
    const auto d = neural::resample(x, 48000, 44100);
    CHECK(d.size() == (n * 147 + 159) / 160);
    // amplitude at 1 kHz in the interior
    double e = 0.0;
    for (std::size_t i = 4410; i + 4410 < d.size(); ++i) e += d[i] * d[i];
    const double rmsDb = 10.0 * std::log10(e / static_cast<double>(d.size() - 8820));
    CHECK_NEAR(rmsDb, 20.0 * std::log10(0.5 / std::sqrt(2.0)), 0.01);
    const auto back = neural::resample(d, 44100, 48000);
    CHECK(back.size() >= n);
    const double rt = relErrDb(x, back, 4800, n - 4800);
    INFO("48k -> 44.1k -> 48k round trip error %.1f dB", rt);
    CHECK(rt < -80.0);
    const auto a = neural::resample(hi, 48000, 44100);
    double ea = 0.0;
    for (std::size_t i = 4410; i + 4410 < a.size(); ++i) ea += a[i] * a[i];
    const double aliasDb = 10.0 * std::log10(ea / static_cast<double>(a.size() - 8820) + 1e-300) - 20.0 * std::log10(0.5 / std::sqrt(2.0));
    INFO("23 kHz tone after 48k -> 44.1k: %.1f dB", aliasDb);
    CHECK(aliasDb < -70.0);
    CHECK(neural::resample(x, 48000, 48000) == x);
}

TEST(ai_chunking_reconstructs_every_sample_including_the_start) {
    // 25 s at 44.1 kHz = 3 chunks. Identity model: output == input everywhere (the original code faded the first second in).
    for (int rate : {44100, 48000}) {
        const std::size_t n = static_cast<std::size_t>(rate) * 25 + 1234;
        auto l = noise(n, 3), r = noise(n, 4);
        const auto l0 = l, r0 = r;
        GainModel id(1.0f);
        std::size_t lastDone = 0, total = 0;
        auto res = neural::runChunked(id, 441, rate, l, r, [&](std::size_t d, std::size_t t) { lastDone = d; total = t; });
        CHECK(res.has_value());
        CHECK(total == 3 && lastDone == 3);
        double m = 0.0;
        for (std::size_t i = 0; i < n; ++i) m = std::max({m, std::fabs(static_cast<double>(l[i]) - l0[i]), std::fabs(static_cast<double>(r[i]) - r0[i])});
        INFO("rate %d: identity chunking max error %.3g", rate, m);
        CHECK(m < 3e-5);
        // Half gain: the crossfades add up to exactly one.
        GainModel half(0.5f);
        auto l2 = l0, r2 = r0;
        CHECK(neural::runChunked(half, 512, rate, l2, r2).has_value());
        double m2 = 0.0;
        for (std::size_t i = 0; i < n; ++i) m2 = std::max(m2, std::fabs(static_cast<double>(l2[i]) - 0.5 * l0[i]));
        CHECK(m2 < 3e-5);
    }
    // Shorter than one chunk, and errors are passed on.
    auto l = noise(30000, 5), r = noise(30000, 6);
    GainModel id(1.0f);
    CHECK(neural::runChunked(id, 512, 44100, l, r).has_value());
    FailingModel bad;
    auto e = neural::runChunked(bad, 512, 44100, l, r);
    CHECK(!e.has_value() && e.error() == "boom");
    std::vector<float> shortR(10);
    CHECK(!neural::runChunked(id, 512, 44100, l, shortR).has_value());
}

TEST(ai_vocal_recipe_chain_and_dereverb_guard) {
    const auto* vox = neural::recipeById("vocals");
    CHECK(vox && vox->steps.size() == 3);
    if (!vox) return;
    CHECK(vox->steps[0].file == "denoise.onnx" && vox->steps[0].hop == 441 && vox->steps[0].rate == 44100);
    CHECK(vox->steps[1].file == "vox_mss.onnx" && vox->steps[1].hop == 512);
    CHECK(vox->steps[2].file == "dereverb.onnx" && vox->steps[2].rejectIfQuieter);
    const AudioBuffer in = tone(48000.0, 12.0, 440.0, 0.3);
    // de-reverb takes the level down 40 dB: rejected, result = de-noise x vocal = 0.5
    std::vector<std::string> loaded;
    AudioBuffer out;
    auto rep = neural::rebuildStem(in, *vox, gainLoader({{"vox_mss.onnx", 0.5f}, {"dereverb.onnx", 0.01f}}, &loaded), out);
    CHECK(rep.has_value());
    if (!rep) { INFO("%s", rep.error().c_str()); return; }
    CHECK(loaded == std::vector<std::string>({"denoise.onnx", "vox_mss.onnx", "dereverb.onnx"})); // one model at a time, in order
    CHECK(rep->steps.size() == 3 && rep->steps[2].rejected && !rep->steps[1].rejected);
    CHECK(out.sameShape(in) && out.sampleRate() == in.sampleRate());
    std::vector<double> half(in.frames());
    for (std::size_t i = 0; i < half.size(); ++i) half[i] = 0.5 * in.channel(0)[i];
    const double e1 = relErrDb(half, out.channel(0), 4800, in.frames() - 4800);
    INFO("vocal chain (de-reverb rejected) vs 0.5 x input: %.1f dB", e1);
    CHECK(e1 < -70.0);
    CHECK_NEAR(rep->totalChangeReInputDb, 20.0 * std::log10(0.5), 0.05);
    CHECK(neural::toPlainText(*rep).find("REJECTED") != std::string::npos);
    CHECK(neural::toJson(*rep).find("\"rejected\": true") != std::string::npos);
    // de-reverb at 0.9 is kept
    auto rep2 = neural::rebuildStem(in, *vox, gainLoader({{"vox_mss.onnx", 0.5f}, {"dereverb.onnx", 0.9f}}), out);
    CHECK(rep2.has_value() && !rep2->steps[2].rejected);
    for (std::size_t i = 0; i < half.size(); ++i) half[i] = 0.45 * in.channel(1)[i];
    CHECK(relErrDb(half, out.channel(1), 4800, in.frames() - 4800) < -70.0);
}

TEST(ai_instrument_recipes_mono_input_and_errors) {
    // Synth: de-noise (44.1k) -> rebuild 1 (44.1k) -> rebuild 2 (48k): two rate changes, still exact with gain models.
    const auto* syn = neural::recipeById("synth");
    CHECK(syn && syn->steps.size() == 3 && syn->steps[2].rate == 48000);
    if (!syn) return;
    const AudioBuffer mono = tone(44100.0, 11.0, 300.0, 0.25, 1);
    AudioBuffer out;
    auto rep = neural::rebuildStem(mono, *syn, gainLoader({{"syn_mss.onnx", 0.8f}, {"syn_mss1.onnx", 0.5f}}), out);
    CHECK(rep.has_value());
    if (!rep) return;
    CHECK(out.channels() == 1 && out.frames() == mono.frames());
    std::vector<double> ref(mono.frames());
    for (std::size_t i = 0; i < ref.size(); ++i) ref[i] = 0.4 * mono.channel(0)[i];
    const double e = relErrDb(ref, out.channel(0), 4410, mono.frames() - 4410);
    INFO("synth recipe on mono 44.1k (via 48k) vs 0.4 x input: %.1f dB", e);
    CHECK(e < -70.0);
    CHECK(rep->recipe == "Synth" && rep->steps.size() == 3);
    // A model that wipes the stem out (as the Keys model did with the Fingertips harp-like keyboard): safety catch.
    auto rep0 = neural::rebuildStem(mono, *syn, gainLoader({{"syn_mss.onnx", 0.0f}}), out);
    CHECK(rep0.has_value() && rep0->rejected);
    CHECK(neural::toPlainText(*rep0).find("REJECTED") != std::string::npos);
    CHECK(neural::toJson(*rep0).find("\"rejected\": true") != std::string::npos);
    // 9 dB quieter is still accepted, 11 dB is not.
    CHECK(!neural::rebuildStem(mono, *syn, gainLoader({{"syn_mss.onnx", 0.355f}}), out)->rejected);
    CHECK(neural::rebuildStem(mono, *syn, gainLoader({{"syn_mss.onnx", 0.28f}}), out)->rejected);
    CHECK(!rep->rejected);
    // Errors.
    CHECK(!neural::rebuildStem(AudioBuffer(3, 1000, 48000.0), *syn, gainLoader({}), out).has_value());
    CHECK(!neural::rebuildStem(AudioBuffer(2, 0, 48000.0), *syn, gainLoader({}), out).has_value());
    CHECK(!neural::rebuildStem(AudioBuffer(2, 1000, 44100.5), *syn, gainLoader({}), out).has_value());
    CHECK(!neural::rebuildStem(mono, *syn, neural::ModelLoader{}, out).has_value());
    neural::ModelLoader failing = [](const std::string& f) -> std::expected<std::unique_ptr<neural::ISpectralModel>, std::string> {
        return std::unexpected("cannot open " + f);
    };
    auto ef = neural::rebuildStem(mono, *syn, failing, out);
    CHECK(!ef.has_value() && ef.error().find("denoise.onnx") != std::string::npos);
}

TEST(ai_recipe_names_and_pack_checks) {
    CHECK(neural::recipeForLabel("Vocals")->id == "vocals");
    CHECK(neural::recipeForLabel("Backing Vocals")->id == "vocals");
    CHECK(neural::recipeForLabel("lead_vocal")->id == "vocals");
    CHECK(neural::recipeForLabel("Guitar")->id == "guitar");
    CHECK(neural::recipeForLabel("Bass")->id == "bass");
    CHECK(neural::recipeForLabel("808")->id == "bass");
    CHECK(neural::recipeForLabel("Keyboard")->id == "keys");
    CHECK(neural::recipeForLabel("Synth")->id == "synth");
    CHECK(neural::recipeForLabel("Strings")->id == "orchestral");
    CHECK(neural::recipeForLabel("Woodwinds")->id == "orchestral");
    CHECK(neural::recipeForLabel("Drums")->id == "drums");
    CHECK(neural::recipeForLabel("Percussion")->id == "percussion");
    CHECK(neural::recipeForLabel("FX") == nullptr);
    CHECK(neural::recipeForLabel("Song (2) final") == nullptr);
    CHECK(neural::recipes().size() == 8);
    const auto files = neural::allModelFiles();
    CHECK(files.size() == 14); // denoise, dereverb + 12 instrument models, each once
    CHECK(neural::capabilities().generative && neural::capabilities().modifiesAudio && !neural::capabilities().realtimeCapable);

    const auto dir = std::filesystem::temp_directory_path() / "cw_ai_pack_test";
    std::filesystem::remove_all(dir);
    CHECK(neural::packProblem(dir).find("not found") != std::string::npos);
    std::filesystem::create_directories(dir);
    CHECK(neural::packProblem(dir).find("ONNX Runtime") != std::string::npos);
#ifdef _WIN32
    const char* rt = "onnxruntime.dll";
#else
    const char* rt = "libonnxruntime.so";
#endif
    std::ofstream(dir / rt) << "x";
    CHECK(neural::packProblem(dir).find("denoise.onnx") != std::string::npos);
    for (const char* f : {"denoise.onnx", "gtr_mss.onnx"}) std::ofstream(dir / f) << "x";
    const auto* gtr = neural::recipeById("guitar");
    CHECK(neural::packProblem(dir, gtr).empty());
    CHECK(!neural::packProblem(dir, neural::recipeById("vocals")).empty());
    const auto avail = neural::availableRecipes(dir);
    CHECK(avail.size() == 1 && avail[0] == gtr);
    CHECK(neural::findPackDir(dir) == dir);
    CHECK(neural::findPackDir().filename() == neural::kPackFolderName || !neural::findPackDir().empty());
    std::filesystem::remove_all(dir);
}

TEST(ai_stem_session_hook_replaces_only_the_chosen_stems) {
    constexpr double kFs = 48000.0;
    const lab::Material mats[3] = {lab::Material::HarmonicVoice, lab::Material::PluckedString, lab::Material::HiHats};
    const char* names[3] = {"Vocals", "Guitar", "FX"};
    auto make = [&] {
        std::vector<stems::StemInput> v;
        for (int i = 0; i < 3; ++i) v.push_back({names[i], lab::makeCleanStereo(mats[i], kFs, 4.0, 900 + static_cast<std::uint64_t>(i))});
        return v;
    };
    auto base = make();
    AudioBuffer mix(2, base[0].audio.frames(), kFs);
    for (const auto& s : base) lab::addInto(mix, s.audio, 1.0);
    const auto settings = clean::presetSettings(clean::Preset::GentleClean);
    stems::SessionOptions o;
    o.maxWorkers = 2;
    o.ramBytesOverride = 64ull << 30;

    std::vector<AudioBuffer> outA(3), outB(3);
    AudioBuffer rebuiltA, rebuiltB;
    {
        auto st = make();
        auto r = stems::runStemSession(st, &mix, settings, o, [&](std::size_t i, const AudioBuffer& a, const clean::ChainReport&) { outA[i] = a; }, &rebuiltA);
        CHECK(r.has_value());
    }
    // AI hook: halves the Vocals stem, declines everything else.
    std::vector<std::string> seen;
    o.aiRebuild = [&](std::size_t, const std::string& label, const AudioBuffer& stem) -> std::expected<std::optional<AudioBuffer>, std::string> {
        seen.push_back(label);
        if (label != "Vocals") return std::optional<AudioBuffer>{};
        AudioBuffer h = stem;
        for (int c = 0; c < h.channels(); ++c)
            for (double& v : h.channel(c)) v *= 0.5;
        return std::optional<AudioBuffer>(std::move(h));
    };
    stems::SessionResult res;
    {
        auto st = make();
        auto r = stems::runStemSession(st, &mix, settings, o, [&](std::size_t i, const AudioBuffer& a, const clean::ChainReport&) { outB[i] = a; }, &rebuiltB);
        CHECK(r.has_value());
        if (!r) return;
        res = *r;
    }
    CHECK(seen.size() == 3); // every non-silent stem is offered, once
    CHECK(res.stems[0].aiRebuilt && !res.stems[1].aiRebuilt && !res.stems[2].aiRebuilt);
    CHECK_NEAR(res.stems[0].aiChangedReStemDb, 20.0 * std::log10(0.5), 0.01);
    // Vocals output is exactly the AI result; the other stems are bit-identical to the run without AI (the original
    // vocal still served as their bleed reference).
    double mv = 0.0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t k = 0; k < base[0].audio.frames(); ++k) mv = std::max(mv, std::fabs(outB[0].channel(c)[k] - 0.5 * base[0].audio.channel(c)[k]));
    CHECK(mv < 1e-12);
    CHECK(outA[1].channel(0) == outB[1].channel(0) && outA[2].channel(1) == outB[2].channel(1));
    // Rebuilt mix carries the change: rebuiltB - rebuiltA = g * (AI vocal - DSP-cleaned vocal), g = 1 here.
    const double g = std::pow(10.0, res.recombine.fittedGainDb / 20.0);
    double mr = 0.0;
    for (int c = 0; c < 2; ++c)
        for (std::size_t k = 0; k < mix.frames(); ++k)
            mr = std::max(mr, std::fabs((rebuiltB.channel(c)[k] - rebuiltA.channel(c)[k]) - g * (outB[0].channel(c)[k] - outA[0].channel(c)[k])));
    INFO("rebuilt-mix bookkeeping error %.3g (fitted gain %.4f dB)", mr, res.recombine.fittedGainDb);
    CHECK(mr < 1e-9);
    CHECK(stems::toPlainText(res).find("AI REBUILD") != std::string::npos);
    CHECK(stems::toJson(res).find("\"ai_rebuild\": true") != std::string::npos);
    // A failing hook stops the session with the stem named.
    o.aiRebuild = [](std::size_t, const std::string&, const AudioBuffer&) -> std::expected<std::optional<AudioBuffer>, std::string> {
        return std::unexpected("no models");
    };
    auto st = make();
    auto bad = stems::runStemSession(st, &mix, settings, o, {}, nullptr);
    CHECK(!bad.has_value() && bad.error().find("Vocals") != std::string::npos);
}
