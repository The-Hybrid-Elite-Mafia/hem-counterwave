#pragma once
// HEM CounterWave — AI Vocal Rebuild (optional, generative, OFF by default).
//
// Steven heard the Phase M sandbox test (xlance-msr, the MSR Challenge vocal chain) and chose to keep it as a
// switchable option. CounterWave's own default chain stays pure DSP; this engine only runs when the user turns it on.
//
// What it does, on a vocal stem (never on a full mix: its middle model keeps only the voice):
//   1. resample to 44.1 kHz (the models' rate)
//   2. de-noise   (Mel-band RoFormer, STFT hop 441)
//   3. vocal re-render / restoration (BS-RoFormer, hop 512)
//   4. de-reverb  (Mel-band RoFormer, hop 441); its result is rejected, keeping step 3, when it is more than 10 dB
//      quieter than its input (the original project's safety rule against the model swallowing the voice)
//   5. resample back to the input rate, same length as the input
// Each model runs on 10 s chunks with a 1 s linear crossfade. Chunk sizes are counted at 44.1 kHz and the first
// chunk does not fade in from silence (both are bugs in the original Python code that are fixed here).
//
// Only the networks' spectral cores are ONNX files; the STFT/ISTFT, resampling, chunking and the chain are this
// file's C++. The STFT reproduces torch.stft(n_fft=2048, win=2048, periodic Hann, center=True, reflect padding,
// not normalised) and torch.istft (window-square normalised overlap-add), in the models' packed layout:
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
inline constexpr int kModelRate = 44100;
inline constexpr std::size_t kChunk = 441000;  // 10 s at 44.1 kHz
inline constexpr std::size_t kOverlap = 44100; // 1 s at 44.1 kHz
inline constexpr double kDereverbRejectDb = 10.0;

// One network's spectral core: spectrum in, modulated spectrum out, both (1, kRows, frames, 2) float, row-major.
class ISpectralModel {
public:
    virtual ~ISpectralModel() = default;
    virtual std::expected<void, std::string> run(const std::vector<float>& spec, std::size_t frames, std::vector<float>& out) = 0;
};

enum class Stage { Denoise = 0, Vocal = 1, Dereverb = 2 };
const char* stageName(Stage s);
int stageHop(Stage s); // 441, 512, 441
const char* stageFile(Stage s); // "denoise.onnx", "vox_mss.onnx", "dereverb.onnx"

// Supplies the models one at a time (so only one ~1 GB network is in memory at once).
using ModelLoader = std::function<std::expected<std::unique_ptr<ISpectralModel>, std::string>(Stage)>;

// ---------------------------------------------------------------- building blocks (exposed for tests)
// torch.stft of a stereo pair (equal lengths >= kNfft/2 + 1), packed. Returns the frame count (1 + len / hop).
std::size_t stftPacked(const std::vector<float>& left, const std::vector<float>& right, int hop, std::vector<float>& spec);
// torch.istft(length = len) of a packed spectrum back to a stereo pair.
void istftPacked(const std::vector<float>& spec, std::size_t frames, int hop, std::size_t len, std::vector<float>& left, std::vector<float>& right);

// Windowed-sinc (Kaiser) polyphase resampler between integer rates. Zero phase; output length ceil(n * to / from).
std::vector<double> resample(const std::vector<double>& x, int fromRate, int toRate);

// Runs one model over a stereo signal at 44.1 kHz in 10 s chunks with a 1 s crossfade, in place.
using ChunkProgress = std::function<void(std::size_t done, std::size_t total)>;
std::expected<void, std::string> runChunked(ISpectralModel& model, int hop, std::vector<float>& left, std::vector<float>& right,
                                            const ChunkProgress& progress = {});

// ---------------------------------------------------------------- the chain
struct RebuildReport {
    double inputRmsDbfs = -400.0;
    double outputRmsDbfs = -400.0;
    double denoiseChangeDb = -400.0;  // energy each step changed, relative to that step's input
    double vocalChangeDb = -400.0;
    double dereverbChangeDb = -400.0;
    bool dereverbRejected = false;    // de-reverb came out > 10 dB quieter than its input: step 3 kept instead
    double totalChangeReInputDb = -400.0; // output - input, relative to the input (what the AI changed)
    double seconds = 0.0;
    std::vector<std::string> notes;
};

// progress(fraction 0..1, text)
using RebuildProgress = std::function<void(double fraction, const std::string& text)>;

// `in`: mono or stereo vocal, any integer sample rate. `out`: same channels, rate and length.
std::expected<RebuildReport, std::string> rebuildVocal(const AudioBuffer& in, const ModelLoader& loader, AudioBuffer& out,
                                                       const RebuildProgress& progress = {});

std::string toPlainText(const RebuildReport& r);
std::string toJson(const RebuildReport& r);

// Honest capability declaration (spec Section 26): generative, offline only.
EngineCapabilities capabilities();

// ---------------------------------------------------------------- the AI pack on disk
// A folder holding denoise.onnx, vox_mss.onnx, dereverb.onnx and the ONNX Runtime library
// (onnxruntime.dll on Windows, libonnxruntime.so on Linux). Searched in this order: `explicitDir` when given,
// the CW_AI_VOCAL_PACK environment variable, <program folder>/AI_VOCAL_PACK.
inline constexpr const char* kPackFolderName = "AI_VOCAL_PACK";
std::filesystem::path executableDir();
std::filesystem::path findPackDir(const std::filesystem::path& explicitDir = {});
// Empty string when the pack at `dir` is complete; otherwise a plain-English reason.
std::string packProblem(const std::filesystem::path& dir);

// ONNX Runtime-backed loader for a pack folder (see OrtModel.cpp). Fails with a plain-English reason when the
// folder is incomplete or the runtime cannot be loaded. `threads` 0 = ONNX Runtime's default (all physical cores).
std::expected<ModelLoader, std::string> openPack(const std::filesystem::path& dir, int threads = 0);

// Stem labels the AI Vocal Rebuild applies to: the lead vocal stem ("Vocals", "Vocal", "Lead Vocals", "Lead Vocal",
// any case). Backing vocals are left to the normal chain.
bool isLeadVocalLabel(const std::string& label);

} // namespace cw::neural
