#pragma once
// cw.declip: hard-clipping repair with A-SPADE sparse reconstruction. Phase J.
//
// Detection: per polarity, samples within 1e-6 (relative) of that polarity's extreme value count as clipped when
// either the extreme is a plateau (at least minRuns runs of >= 3 consecutive samples sit exactly there; an unclipped
// waveform touches its own peak once) or it is a pile-up (at least 8 samples, outnumbering 2:1 all samples between
// 98% of the extreme and it; smooth peaks have more samples just under their peak than at it). Soft clipping /
// limiting is not detected by this test (documented limit).
//
// Repair: A-SPADE (Kitic, Bertin & Gribonval 2015; as revisited by Zaviska et al. 2019). The signal is cut into
// overlapping rectangular blocks (1024 at 44.1/48 kHz, hop 256); only blocks that contain clipped samples are
// processed. The analysis operator is the zero-padded DFT of twice the block length (a Parseval tight frame,
// A^H A = I), so the consistency step is an exact projection:
//     z = H_k(A x + u);  x = P_Gamma(A^H (z - u));  u = u + A x - z;  k = k + 1 each iteration
// until ||A x - z|| <= eps x ||block|| (eps 0.01) or the iteration cap. H_k keeps the k largest frequency pairs;
// k grows by max(1, k/20) per iteration (geometric after k = 20, so dense blocks converge in ~100 iterations).
// P_Gamma keeps unclipped samples exactly and keeps clipped samples at least as large as their observed value and
// at most 1.5x it (bounded overshoot; measured best of 1.5 / 2 / 3 on the lab material).
// Blocks are blended with Hann weights; every output sample therefore stays consistent with the clipped
// observation (unclipped samples are untouched bit for bit, clipped samples are >= the clip level).
// The restored peaks can exceed 0 dBFS: the report states the restored peak, and integer export needs headroom.
//
// Single peaks (repair list, item 10). A clipped run of one or two samples (0.04 ms at 48 kHz) is the tip of a drum
// hit or another sharp peak. Such a tip is not sparse in a 21 ms spectrum, and the sparse model gains little there
// (QA mix, runs of 1-2 samples: 2.0 to 2.2 dB, where the step below gets 3.3 to 3.9 dB; real Suno clips clipped on
// purpose: 5.3 to 7.3 dB against 6.2 to 13.5 dB). After A-SPADE, refineShortRuns() rebuilds those tips from an
// autoregressive model of the signal around them (Janssen, Veldhuis & Vries 1986; with the clipping bound: Mokry &
// Rajmic 2024):
//   - tips closer together than the model order are solved as one group; every longer run keeps its A-SPADE values
//     and counts as known signal;
//   - the model (Burg, order 32) is fitted to 1024 samples on each side of the group, first without the unknown
//     samples, then once more with their first estimates in place;
//   - each unknown sample is given its expected value under the model, given the samples around it AND the fact
//     that it was clipped: mean + sd x phi(a) / (1 - Phi(a)), a = (clip value - mean) / sd (the mean of a Gaussian
//     cut off at the clip value), within the same bounds as above (clip value .. 1.5x). Sample by sample, repeated
//     until nothing moves. The published least-squares form (largest of mean and clip value) leaves a peak at the
//     clip level whenever the prediction falls short of it, which it mostly does on a sharp peak: measured 1.1 to
//     2.8 dB on the QA mix against 3.2 to 4.3 dB for the expected value.
// What stays with A-SPADE, exactly as in 1.3.1:
//   - runs of three samples or more. On the synthetic QA mix the AR step also wins there, but on real music it
//     loses (real Suno clips, runs of 3-8 samples: 1.5 to 3.0 dB against 2.5 to 4.9 dB);
//   - tips in tonal music: where the model predicts 20 dB or more of the signal around the group (a held voice, a
//     ringing string) the sparse model is the right one (lab voice clipped 3 dB: 1.5 dB lost without this rule).
//     Below 20 dB (drum hits, cymbals, pluck attacks, a dense mix) there is no line spectrum to hold on to.
#include "core/engine/Engine.h"

#include <cstddef>
#include <vector>

namespace cw::declip {

struct DeclipConfig {
    std::size_t blockSize = 1024;
    std::size_t hop = 256;
    double relativeTolerance = 0.01;
    std::size_t maxIterations = 500;
    std::size_t minRuns = 3;      // plateau evidence per polarity
    double maxOvershoot = 1.5;    // a clipped sample is restored to at most this x its observed value (best of 1.5/2/3 in the lab)
    std::size_t growthDivisor = 20; // sparsity step = max(1, k / growthDivisor)
    // short runs, rebuilt from an AR model after A-SPADE (see the header comment); arMaxRun = 0 switches the step off
    // and gives the exact 1.3.1 output
    std::size_t arMaxRun = 2;     // longest clipped run (samples) the AR model takes over
    std::size_t arOrder = 32;
    std::size_t arContext = 1024; // samples of context on each side of a group of short runs
    std::size_t arPasses = 2;     // model fit + estimate, repeated
    std::size_t arSweeps = 60;    // cap on the sample-by-sample rounds per pass
    double arMaxGainDb = 20.0;    // groups whose surroundings the model predicts by this much or more stay with A-SPADE
};
DeclipConfig configForRate(double sampleRate);

struct ClipAnalysis {
    double posLevel = 0.0, negLevel = 0.0; // clip thresholds (negLevel <= 0); 0 when that polarity is not clipped
    std::size_t clippedSamples = 0, runs = 0, longestRun = 0;
    std::vector<signed char> mask; // +1 clipped high, -1 clipped low, 0 reliable
    bool clipped() const { return clippedSamples > 0; }
};
ClipAnalysis analyzeClipping(const std::vector<double>& x, const DeclipConfig& cfg);

struct DeclipStats {
    std::size_t blocks = 0, iterationsTotal = 0, blocksNotConverged = 0;
    std::size_t shortRuns = 0, shortRunSamples = 0; // clipped runs short enough for the AR model, samples it rebuilt
    double restoredPeak = 0.0;
};
// Returns the declipped signal (unclipped samples identical to x).
std::vector<double> spadeDeclip(const std::vector<double>& x, const ClipAnalysis& clip, const DeclipConfig& cfg,
                                DeclipStats* stats = nullptr);
// Rebuilds the clipped runs of at most cfg.arMaxRun samples in est (the A-SPADE result for x) from an AR model, where
// the music around them is not tonal (see the header comment). Every other sample of est is left as it is; rebuilt
// samples stay between the clip value and maxOvershoot x it.
void refineShortRuns(const std::vector<double>& x, const ClipAnalysis& clip, const DeclipConfig& cfg, std::vector<double>& est,
                     DeclipStats* stats = nullptr);

class DeclipEngine final : public IEngine {
public:
    DeclipEngine();
    EngineCapabilities capabilities() const override;
    std::expected<void, std::string> configure(double sampleRateHz, int channels) override;
    std::expected<void, std::string> setParameter(const std::string& id, double value) override;
    std::expected<double, std::string> parameter(const std::string& id) const override;
    bool bypassed() const override { return bypassed_; }
    void setBypassed(bool b) override { bypassed_ = b; }
    DetectionResult detect(const AudioBuffer& in) const override;
    std::expected<ProcessReport, std::string> process(const AudioBuffer& in, const DetectionResult& approved,
                                                      AudioBuffer& out) const override;
    std::size_t latencySamples() const override { return 0; }
    void reset() override;
    std::string serialize() const override;
    std::expected<void, std::string> deserialize(const std::string& state) override;
    DeclipConfig config() const;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::declip
