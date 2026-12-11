#pragma once
// Deep Analysis Core — first slice (spec Phase G).
// Whole-song, analysis-only pass: never modifies audio. Every number in the report
// is measured from the samples; nothing is estimated from file names or metadata.
#include "core/audio/AudioBuffer.h"
#include "core/engine/Engine.h"

#include <string>
#include <vector>

namespace cw {

struct ChannelStats {
    double peakDbfs = -400.0;
    double rmsDbfs = -400.0;
    double dcOffset = 0.0;
    std::size_t fullScaleRuns = 0;    // runs of >=3 consecutive equal samples at |x| >= 0.999 (possible hard clipping)
    std::size_t fullScaleSamples = 0; // samples inside those runs
};

struct SpectrumSummary {
    double bandwidthHz = 0.0;          // highest frequency whose long-term level is within 60 dB of the spectral peak
    double energyAbove16kHzDb = -400.0; // energy above 16 kHz relative to total, dB
    std::vector<double> octaveBandDb;   // long-term level per octave band (31.5 Hz .. 16 kHz centres), dB re total
};

struct AnalysisReport {
    std::string sourceSha256;
    double sampleRate = 0.0;
    int channels = 0;
    double durationSeconds = 0.0;
    std::vector<ChannelStats> channelStats;
    SpectrumSummary spectrum;
    DetectionResult clicks;                  // from the declick engine's detector at default sensitivity
    std::vector<double> clicksPerSecondTimeline; // 1-second bins, all channels
    std::vector<std::string> plainEnglish;   // findings, each tied to a measurement above
};

AnalysisReport analyzeSong(const AudioBuffer& audio, const std::string& sourceSha256);
std::string toJson(const AnalysisReport& r);

} // namespace cw
