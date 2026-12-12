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
    double restoredPeak = 0.0;
};
// Returns the declipped signal (unclipped samples identical to x).
std::vector<double> spadeDeclip(const std::vector<double>& x, const ClipAnalysis& clip, const DeclipConfig& cfg,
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
