#pragma once
// HEM CounterWave — AI Rebuild (optional, generative, OFF by default).
//
// Steven heard the Phase M sandbox test (xlance-msr, the top system of the ICASSP 2026 Music Source Restoration
// challenge) on a vocal stem and chose to keep it as a switchable option, then asked for the same on instrument stems.
// CounterWave's own default chain stays pure DSP; this engine only runs when the user turns it on.
//
// It works on separated STEMS, never on a full mix: each restoration model keeps only its own instrument.
// A recipe is a chain of networks, all run the same way:
//   - the signal is resampled to the step's model rate (44.1 or 48 kHz) when it differs from the current rate
//   - STFT (n_fft 2048, the step's hop), the network's spectral core (ONNX), inverse STFT
//   - 10 s chunks with a 1 s linear crossfade (counted at the model rate; the first chunk does not fade in from
//     silence; both were bugs in the original Python code and are fixed here)
//   - a step marked "reject when quieter" is dropped when its result is more than 10 dB quieter than its input (the
//     original project's guard against the de-reverb model swallowing a voice)
// and finally resampled back to the input rate, same length as the input.
//
// Recipes (the original project's ans.py): every stem is de-noised first (Mel-band RoFormer, hop 441, 44.1 kHz), then
// its instrument's BS-RoFormer restoration model(s) (hop 512); vocals end with de-reverb.
//
// Only the networks' spectral cores are ONNX files. The STFT/ISTFT, resampling, chunking and the chain are this file's
// C++. The STFT reproduces torch.stft(n_fft=2048, win=2048, periodic Hann, center=True, reflect padding, not
// normalised) and torch.istft (window-square normalised overlap-add), in the models' packed layout:
// tensor (1, 2050, T, 2) = [frequency bin * 2 + channel][frame][real, imag].
//
// Licence note: the xlance-msr code and weights are MIT licensed, but the models were trained on MoisesDB, whose
// licence is non-commercial. Check before commercial release.

#include "core/audio/AudioBuffer.h"
#include "core/engine/Engine.h"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cw::neural {

inline constexpr int kNfft = 2048;
inline constexpr int kBins = kNfft / 2 + 1;   // 1025
inline constexpr int kRows = kBins * 2;       // 2050: bin-major, channel-minor
inline constexpr double kRejectQuieterDb = 10.0;

// One network's spectral core: spectrum in, modulated spectrum out, both (1, kRows, frames, 2) float, row-major.
class ISpectralModel {
public:
    virtual ~ISpectralModel() = default;
    virtual std::expected<void, std::string> run(const std::vector<float>& spec, std::size_t frames, std::vector<float>& out) = 0;
};

struct ChainStep {
    std::string label;         // "de-noise", "guitar rebuild", ...
    std::string file;          // model file in the pack, e.g. "gtr_mss.onnx"
    int hop = 512;
    int rate = 44100;          // the model's sample rate
    bool rejectIfQuieter = false; // drop this step's result when it is > kRejectQuieterDb quieter than its input
};

struct Recipe {
    std::string id;            // "vocals", "guitar", ...
    std::string name;          // "Vocals", "Guitar", ...
    std::vector<ChainStep> steps;
};

// The built-in recipes, in this order: vocals, guitar, bass, keys, synth, orchestral, drums, percussion.
const std::vector<Recipe>& recipes();
const Recipe* recipeById(const std::string& id);
// Recipe for a stem label (Suno's labels and common names, any case): "Vocals" / "Lead Vocal(s)" / "Backing Vocals"
// -> vocals, "Guitar" -> guitar, "Bass" / "808" -> bass, "Keyboard" / "Keys" / "Piano" -> keys, "Synth" -> synth,
// "Strings" / "Brass" / "Woodwinds" / "Orchestra" -> orchestral, "Drums" -> drums, "Percussion" -> percussion.
// nullptr for anything else ("FX", unknown names): those stems keep the normal cleaning.
const Recipe* recipeForLabel(const std::string& label);
// Every model file the recipes use (each once).
std::vector<std::string> allModelFiles();

// Supplies a model by its file name; models are loaded one step at a time so only one network is in memory at once.
using ModelLoader = std::function<std::expected<std::unique_ptr<ISpectralModel>, std::string>(const std::string& file)>;

// ---------------------------------------------------------------- building blocks (exposed for tests)
// torch.stft of a stereo pair (equal lengths >= kNfft/2 + 1), packed. Returns the frame count (1 + len / hop).
std::size_t stftPacked(const std::vector<float>& left, const std::vector<float>& right, int hop, std::vector<float>& spec);
// torch.istft(length = len) of a packed spectrum back to a stereo pair.
void istftPacked(const std::vector<float>& spec, std::size_t frames, int hop, std::size_t len, std::vector<float>& left, std::vector<float>& right);

// Windowed-sinc (Kaiser) polyphase resampler between integer rates. Zero phase; output length ceil(n * to / from).
std::vector<double> resample(const std::vector<double>& x, int fromRate, int toRate);

// Runs one model over a stereo signal at `rate` in 10 s chunks with a 1 s crossfade, in place.
using ChunkProgress = std::function<void(std::size_t done, std::size_t total)>;
std::expected<void, std::string> runChunked(ISpectralModel& model, int hop, int rate, std::vector<float>& left, std::vector<float>& right,
                                            const ChunkProgress& progress = {});

// ---------------------------------------------------------------- the chain
struct StepReport {
    std::string label;
    double changeDb = -400.0; // energy the step changed, relative to its input
    bool rejected = false;    // "reject when quieter" step dropped
};

struct RebuildReport {
    std::string recipe;           // recipe name
    double inputRmsDbfs = -400.0;
    double outputRmsDbfs = -400.0;
    std::vector<StepReport> steps;
    double totalChangeReInputDb = -400.0; // output - input, relative to the input (what the AI changed)
    // Safety catch: the output is more than kRejectQuieterDb quieter than the input (the model did not recognise its
    // instrument and removed it). Callers must then NOT use `out` (the stem session falls back to the DSP chain).
    bool rejected = false;
    double seconds = 0.0;
    std::vector<std::string> notes;
};

// progress(fraction 0..1, text)
using RebuildProgress = std::function<void(double fraction, const std::string& text)>;

// `in`: mono or stereo stem, any integer sample rate. `out`: same channels, rate and length. Check report.rejected.
std::expected<RebuildReport, std::string> rebuildStem(const AudioBuffer& in, const Recipe& recipe, const ModelLoader& loader, AudioBuffer& out,
                                                      const RebuildProgress& progress = {});

std::string toPlainText(const RebuildReport& r);
std::string toJson(const RebuildReport& r);

// Honest capability declaration (spec Section 26): generative, offline only.
EngineCapabilities capabilities();

// ---------------------------------------------------------------- the AI pack on disk
// A folder holding the model files and the ONNX Runtime library (onnxruntime.dll on Windows, libonnxruntime.so on
// Linux). Searched in this order: `explicitDir` when given, the CW_AI_PACK environment variable,
// <program folder>/AI_PACK.
inline constexpr const char* kPackFolderName = "AI_PACK";
std::filesystem::path executableDir();
std::filesystem::path findPackDir(const std::filesystem::path& explicitDir = {});
// Empty string when the runtime library and every model file of `recipe` (all recipes when null) are in `dir`;
// otherwise a plain-English reason.
std::string packProblem(const std::filesystem::path& dir, const Recipe* recipe = nullptr);
// The recipes whose model files are all present in `dir`.
std::vector<const Recipe*> availableRecipes(const std::filesystem::path& dir);

// ONNX Runtime-backed loader for a pack folder (see OrtModel.cpp). Fails with a plain-English reason when the runtime
// cannot be loaded. `threads` 0 = ONNX Runtime's default (all physical cores).
std::expected<ModelLoader, std::string> openPack(const std::filesystem::path& dir, int threads = 0);

} // namespace cw::neural
