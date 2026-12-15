#pragma once
// cw.glue: GLUE BUS (rack module 26, MASTER & FINISH). A mix-bus compressor plus a 2-band dynamic EQ, our own
// design and code, laid out from the published control set of the console-style bus compressor Steven's engineer
// uses (SSL THE BUS+ User Guide, Revision 1.1, April 2022, downloaded from solidstatelogic.com; SSL BiG SiX guide
// v1.6 for the G-Series defaults). No hardware is cloned: every curve below is a plain textbook DSP block, and the
// names are ours. It is a mastering-style FINISH, not a repair: OFF unless switched on, never proposed by Continuum.
//
// Control set, as printed in that guide (pages 10-19) and how each is built here:
//   THRESHOLD   31 steps, -20 .. +20 dB. Dial 0 dB = -18 dBFS here (EBU R68 alignment, 0 dBu = -18 dBFS), so the
//               dial covers -38 .. +2 dBFS. Our addition: AUTO threshold (default) searches the threshold so the loud
//               half of the song gets 'target_gr_db' of reduction.
//   RATIO       11 steps: 1.3, 1.5, 2, 3, 4, 5, 10, 20, -2.5, -1.5, -0.5 (:1). Static slope above threshold = 1/ratio,
//               so the negative steps push the output BELOW the threshold (-0.4, -0.67, -2 dB per dB over).
//   ATTACK      11 steps: 0.1, 0.3, 0.6, 1, 3, 6, 10, 15, 20, 30, 40 ms (one-pole time constant in the dB domain).
//   RELEASE     11 steps: 0.05, 0.1, 0.15, 0.2, 0.3, 0.4, 0.6, 0.8, 1.2 s, AUTO (two-stage, 100 ms short / 12 s long),
//               AUTO 2 (50 ms / 6 s). Two-stage: a fast path (short release) and a slow path that charges over ~1 s
//               and releases with the long constant; the deeper of the two is applied, so short loud elements let go
//               fast and sustained compression lets go slowly.
//   MAKE-UP     -10 .. +20 dB (used only with gain_match = 0; gain match is our CounterWave safety default).
//   S/C HPF     OUT or 10 .. 300 Hz in 10 Hz steps, 2nd order (12 dB/oct, Butterworth) in the detector path only.
//   MIX         dry/wet. Classic = cross-fade (default); parallel = dry kept at 100 % and the wet added, wet only at
//               100 % ("audition"). Applies to the compressor only, never to the dynamic EQ (as the guide says).
//   LOW THD     a detector change that stops the gain following single low-frequency cycles: the side-chain level is
//               the maximum over the last 30 ms (one cycle at 33 Hz) before the ballistics. Measured effect on a
//               50 Hz tone at 10:1 / 0.1 ms / 0.1 s: see tests/integration/test_glue_bus.cpp.
//   F/B         feedback detector: the side-chain listens after the gain stage (before make-up). Static slope above
//               threshold becomes 1 / (2 - 1/ratio) (2:1 acts like 1.33:1, 4:1 like 1.75:1): the "relaxed" style.
//   COLOUR      (the guide's 4K MODE) 0 = off, 1 .. 9 levels (5 = the guide's factory level): an unbalanced-stage
//               curve on the gain stage, v + k v^2 + (k/2) v^3, k = 0.004 x level, DC removed. It adds 2nd and 3rd
//               harmonics only (no overload, no noise penalty).
//   MODE        classic stereo (one linked gain from max |L|,|R|; default), sum side-chain stereo (linked, detector
//               = (L+R)/2), dual mono, mid-side (M and S compressed separately).
//   D-EQ        2 bands, each ON/OFF, 16 frequency points, COMP/EXP amount (31 steps, -15 .. +15; each step lowers
//               the band threshold by 3 dB from 0 dBFS; the band gain moves 0.5 dB per dB over, capped by RANGE),
//               RANGE (23 values, 0.5 .. 8 dB in 0.5 dB, 9 .. 15 dB in 1 dB), static GAIN -10 .. +10 dB, and speed
//               NOMINAL / FAST / AUTO (LF 30/100 ms, 10/50 ms, 10 ms/AUTO; HF 3/50, 1/50, 10 ms/AUTO).
//               LF: 1st-order shelf 20 .. 170 Hz (default 60 Hz), G option = 2nd-order shelf with the undershoot.
//               HF: 1st-order shelf 2 .. 17 kHz (default 6 kHz) or BELL 0.7 .. 16 kHz (default 4 kHz) with
//               proportional Q (Q 1.04 at 5 dB, 1.87 at 10 dB, as printed). Band side-chain = the band itself.
//               Order: compressor then D-EQ (default) or D-EQ first (post_deq = 1).
// Not built: the input-stage 26 kHz low-pass (above Nyquist at 48 kHz), external side-chain inputs, the hidden
// transient expander.
//
// CounterWave safety on top: gain match (ITU-R BS.1770-4 integrated loudness back to the input's, default on) and
// a look-ahead peak catcher (1.5 ms, 80 ms release, linked; default on) that keeps every sample at or under
// min(input peak, -0.1 dBFS). One linked gain in the stereo modes: no delay between channels, so no comb filtering.
#include "core/engine/Engine.h"

#include <array>
#include <cstddef>
#include <utility>
#include <vector>

namespace cw::glue {

inline constexpr std::array<double, 11> kRatios = {1.3, 1.5, 2.0, 3.0, 4.0, 5.0, 10.0, 20.0, -2.5, -1.5, -0.5};
inline constexpr std::array<double, 11> kAttackMs = {0.1, 0.3, 0.6, 1.0, 3.0, 6.0, 10.0, 15.0, 20.0, 30.0, 40.0};
inline constexpr std::array<double, 9> kReleaseS = {0.05, 0.1, 0.15, 0.2, 0.3, 0.4, 0.6, 0.8, 1.2};
inline constexpr int kReleaseAuto = 9;  // 100 ms short / 12 s long
inline constexpr int kReleaseAuto2 = 10; // 50 ms short / 6 s long
inline constexpr double kKneeDb = 6.0;
inline constexpr double kDialRefDbfs = -18.0;   // threshold dial 0 dB
inline constexpr double kLowThdHoldS = 0.030;   // LOW THD detector window
inline constexpr std::array<double, 16> kLfHz = {20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120, 130, 140, 150, 160, 170};
inline constexpr std::array<double, 16> kHfHz = {2000, 3000, 4000, 5000, 6000, 7000, 8000, 9000,
                                                 10000, 11000, 12000, 13000, 14000, 15000, 16000, 17000};
inline constexpr std::array<double, 16> kBellHz = {700, 1200, 1600, 2000, 2500, 3000, 3500, 4000,
                                                   4500, 6000, 7000, 8000, 10000, 12000, 14000, 16000};
inline constexpr std::array<double, 23> kRangeDb = {0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 3.5, 4.0, 4.5, 5.0, 5.5, 6.0,
                                                    6.5, 7.0, 7.5, 8.0, 9.0, 10.0, 11.0, 12.0, 13.0, 14.0, 15.0};

enum class BusMode { ClassicStereo = 0, SumSideChain = 1, DualMono = 2, MidSide = 3 };
enum class BandSpeed { Nominal = 0, Fast = 1, Auto = 2 };

struct DeqBand {
    bool on = false;
    int freq = 4;          // index into kLfHz / kHfHz (shelf)
    int bellFreq = 7;      // index into kBellHz (HF bell only; 4 kHz)
    bool bell = false;     // HF only
    bool gSeries = false;  // LF only: 2nd-order shelf
    int amount = 0;        // -15 (comp) .. +15 (exp), 0 = no dynamic action
    int range = 11;        // index into kRangeDb (6 dB)
    double gainDb = 0.0;   // static -10 .. +10
    BandSpeed speed = BandSpeed::Nominal;
};

struct GlueSettings {
    double thresholdDb = 0.0;  // dial dB, -20 .. +20 (dial 0 = -18 dBFS)
    bool autoThreshold = true;
    double targetGrDb = 2.0;
    int ratio = 2;             // 2:1
    int attack = 9;            // 30 ms
    int release = kReleaseAuto;
    double makeupDb = 0.0;     // only when gainMatch = false
    double scHpfHz = 90.0;     // 0 = OUT
    bool lowThd = false;
    bool feedback = false;
    int colour = 0;            // 0 = off, 1 .. 9
    double mix = 1.0;          // 0 .. 1
    bool parallelMix = false;
    BusMode mode = BusMode::ClassicStereo;
    bool deqFirst = false;     // POST D-EQ: D-EQ before the compressor
    DeqBand lf{}, hf{};
    bool gainMatch = true;
    bool peakCatch = true;
};

// Static curve: gain change (dB) for a detector level (dB, dBFS) with soft knee. Negative ratios go below threshold.
double gainComputerDb(double levelDb, double thresholdDbfs, double ratio);
// Release constants for a release index: {short, long}; long = 0 for the fixed steps.
std::pair<double, double> releaseTimes(int index);
// HF bell Q for a band gain (proportional Q through the guide's two points, clamped 0.5 .. 2.2).
double bellQ(double gainDb);
// 2nd-order Butterworth high-pass magnitude (dB) of the side-chain filter at f.
double sideChainHpfDb(double cutoffHz, double f, double sampleRate);

struct GlueStats {
    double thresholdDbfs = 0.0;
    double thresholdDialDb = 0.0;
    double meanGrDb = 0.0;      // over the whole song, channel mean
    double loudGrDb = 0.0;      // median over the loud half
    double maxGrDb = 0.0;
    double lfDeqMeanDb = 0.0, hfDeqMeanDb = 0.0;   // mean dynamic gain of each band (dB, signed)
    double makeupDb = 0.0;      // gain-match correction (or manual make-up)
    double caughtDb = 0.0;      // deepest peak catch (dB, <= 0)
    double inLufs = 0.0, outLufs = 0.0;
    double inPeakDb = 0.0, outPeakDb = 0.0;
};

// Optional per-sample gain-reduction trace of channel 0 (dB), for the measurement tests.
AudioBuffer compress(const AudioBuffer& in, const GlueSettings& s, GlueStats* stats = nullptr,
                     std::vector<float>* grTrace = nullptr);

class GlueEngine final : public IEngine {
public:
    GlueEngine();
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
    GlueSettings settings() const;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::glue
