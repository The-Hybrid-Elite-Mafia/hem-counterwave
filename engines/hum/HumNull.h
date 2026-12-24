#pragma once
// cw.hum (HEM Hum Null): steady tonal interference (mains hum and its harmonics, whines) found and subtracted.
// Phase K.
//
// Detection: the longest analysis window that still gives about 11 of them (up to 524288 points, 10.9 s at 48 kHz,
// 0.09 Hz bins, hop 1/2; only windows wholly inside the file). There a steady tone is a sharp line while music, which
// changes note, spreads. A bin is a line in a window when it is a local maximum 6 dB over the median of the +-3 Hz
// around it (its own +-0.3 Hz excluded). A steady tone, from 20 Hz to 20 kHz:
//   - is a line in at least 50% of the windows (a loud 808 can cover it) and in at least 80% of the quietest quarter
//     (interference does not stop when the music gets quiet);
//   - wanders by less than 0.1 Hz (robust standard deviation) and its level sits within 6 dB of its median in 90%
//     of windows;
//   - v1.3.1: in a song that repeats sample for sample (an exact DAW loop, found by autocorrelation and checked to
//     -40 dB), only lines on the 50/60 Hz mains grid can be hum; the loop's other steady lines are "loop-line" (reported).
//   - stands alone: no more than one other clear line (12 dB) within +-6 Hz in the median window (loops, repeated
//     notes and periodic vibrato make combs of lines);
//   - keeps a steady phase: at a fixed frequency, its phase advances by a nearly constant angle from one 4 s window
//     to the next (mean resultant of 5 neighbouring steps >= 0.6; music about 0.4).
// When two or more steady tones are integer multiples (up to the 20th) of one 40-70 Hz fundamental they form a hum
// family; every other harmonic up to the 20th then joins it if its phase is steadier still (>= 0.9) and, where it
// shows as a line of its own, it sits within 0.1 Hz of h x f0, holds its frequency and level, and is not more than
// 6 dB louder than the family's strongest line. Lone steady tones (line whine, generator tones) are reported as
// "steady-tone", or "steady-tone-masked" (report only) when they sit more than 30 dB under the music in their
// 1/3 octave in the quieter windows.
//
// Repair list, item 8: mains hum is also searched directly. Each of the first three harmonics of 50 and 60 Hz is
// taken to complex baseband and averaged coherently over up to 24 s at a time, every moment weighted by the inverse of
// the music power around the line then (the gaps between bass notes count most). A line that stands 14 dB clear of the
// floor right around it (a fraction of a hertz either side) seeds a family; further harmonics join at 10 dB, or (once
// two lines prove the family) when the fit at exactly h x f0 finds the line: this is how the fundamental under a bass
// line or an 808, and light hum under a full mix, are found. Lines that are teeth of one drum-loop comb (the same
// spacing around each of them) are not hum. A proven family is removed by subtractFamily (below), which follows a hum
// that is steady, drifts, or drops out and comes back. Lone steady tones keep the older method.
//
// Removal of lone tones: per 8 s window (hop 4 s, Hann overlap-add) a hum family's fundamental is re-found within +-0.1 Hz (golden
// section on the summed magnitudes of its lowest three members) and every member's amplitude and phase are fitted by
// weighted least squares at exactly h x that frequency; lone tones are fitted at their measured frequency. Only the
// fitted tones are removed: no notch filter, so music at other frequencies is untouched; music sitting exactly on a
// tone's frequency for a whole window loses the part that correlates with the fit (documented limit). Measured
// 2026-12-12: subtracting a 60 Hz family from clean lab music that has no hum changes it by about -40 dB.
#include "core/engine/Engine.h"

#include <complex>
#include <cstddef>
#include <vector>

namespace cw::hum {

struct HumConfig {
    std::size_t fftSize = 524288;   // longest analysis window (10.9 s at 48 kHz); shortened for short files
    std::size_t minFftSize = 8192;
    double peakDb = 6.0;
    double floorHalfWidthHz = 3.0;  // peak test: over the median of +-3 Hz around it
    double peakHalfWidthHz = 0.3;   // ... excluding the peak's own +-0.3 Hz
    double presence = 0.50;         // share of non-silent windows where it is a line (a loud 808 can cover it)
    double quietPresence = 0.80;    // ... and in the quietest quarter of them (interference does not stop)
    double isolationHz = 6.0;       // no other lines within +-6 Hz (median over windows)...
    double maxNeighbourLines = 1.0; // ... beyond this many (loops and repeated notes make combs)
    double neighbourLineDb = 12.0;  // ... counting only clear lines (random spectral peaks reach 6 dB often)
    double combStandDb = 10.0;      // evenly spaced steady teeth within +-isolationHz, less than 10 dB under the line =
                                    // a repeating part's comb (looped kick/808/bar), not hum
    double memberCombStandDb = 3.0; // a family member on a comb must stand 3 dB clear of the teeth either side
    double mainsSeedTolHz = 0.05;   // one strict tone within 0.05 Hz of k x 50/60 Hz may seed a mains family test
    double provenMemberSteadiness = 0.8; // members of a mains family proven by 2 lines on exact mains harmonics ...
    double mainsMemberMaxAboveDb = 20.0; // ... may stand up to 20 dB over the family's lines (hum falls about 1/h)
    double steadySec = 4.0;         // phase steadiness: fixed-frequency phasors per 4 s window, hop 2 s
    std::size_t steadyGroup = 5;    // ... phase steps averaged over 5 neighbouring windows
    double minSteadiness = 0.6;     // ... music ~0.4-0.5, a steady tone up to 1 (less under loud music)
    double maxWanderHz = 0.1;       // robust standard deviation of the per-window frequency
    double maxLevelSpreadDb = 6.0;  // median minus 10th percentile of the tone's level over all frames
    double minHz = 20.0;
    double maxHz = 20000.0;         // steady tones above hearing are not searched
    double harmonicTolHz = 0.3;
    int maxHarmonic = 20;
    double memberFreqTolHz = 0.1;   // a member's own line (where visible) sits within 0.1 Hz of h x f0, ...
    double memberMaxAboveDb = 6.0;  // ... and may not be more than 6 dB above the family's strongest line
    double memberSteadiness = 0.9;  // family members without a line of their own need a steadier phase
    double minToneDbfs = -120.0;    // quieter tones (rounding lines of synthetic signals) are reported only
    double maskedBelowDb = -30.0;   // lone steady tones this far under the music in their 1/3 octave: report only
    double mainsSearchHz = 0.3;     // mains test (repair list, item 8): a fundamental within +-0.3 Hz of 50 / 60 Hz ...
    double mainsSeedDb = 14.0;      // ... whose 1st, 2nd or 3rd harmonic stands 14 dB clear of the floor right around it
                                    //     (a fraction of a hertz either side) in the noise-weighted long-term spectrum
                                    //     (the seed), and
    double mainsMemberDb = 10.0;    // ... every further line at h x that fundamental that stands 10 dB clear
    double trackMemberZ2 = 3.0;     // ... or, once two lines prove the family: the fundamental, 2nd or 3rd harmonic
                                    //     whose fitted amplitude at exactly h x f0 is there at the 95% level (|a|^2 >= 3x
                                    //     its noise variance) over a quarter of the song (the fundamental under a bass
                                    //     line or an 808). Also the level a piece of those lines needs to be subtracted.
    double trackHighMemberZ2 = 8.0; // ... and a higher harmonic whose fitted amplitude is at least 2.8x its standard error
    double trackMinZ2 = 6.0;        // removal of a line on its own: a piece is subtracted only where its fitted
                                    //     amplitude is at least 2.4x its own standard error (else nothing is removed)
    double searchHz = 0.1;          // removal: per-window fundamental search range
    double fitSec = 8.0;            // amplitude/phase fit window (hop 1/2, Hann overlap-add)
};
HumConfig configForRate(double sampleRate);

struct Tone {
    double freqHz = 0.0;
    double wanderHz = 0.0;   // standard deviation of the per-frame frequency
    double presence = 0.0;   // share of non-silent frames where it is a peak
    double quietPresence = 0.0;
    double levelDbfs = -300.0; // mean RMS of the tone (from peak power)
    int harmonic = 0;          // k when the tone is k x a 40-70 Hz family fundamental, 0 otherwise
    double toneToBandDb = -300.0; // tone power re the music in its 1/3 octave (75th percentile over windows)
    double neighbourLines = 0.0; // median count of other lines within +-isolationHz
    double steadiness = 0.0;   // phase steadiness at a fixed frequency (see HumConfig)
};

struct HumAnalysis {
    std::vector<Tone> tones;
    double familyF0 = 0.0; // 0 when no hum family
    bool familyLocked = false; // true: proven by the coherent mains test (f0 exact enough to fit every line at h x f0)
    std::size_t fftSize = 0; // analysis window actually used
};
HumAnalysis analyzeHum(const std::vector<double>& x, double sampleRate, const HumConfig& cfg);

// Mean over groups of neighbouring windows of |mean unit phase step| of the fixed-frequency phasor at f: a steady
// tone advances by a nearly constant angle from window to window (about 1); music does not (about 0.4).
double phaseSteadiness(const std::vector<double>& x, double sampleRate, double f, const HumConfig& cfg);
// true when f is one tooth of a repeating part's comb (a looped kick, 808 or bar): steady teeth within +-isolationHz
// of f, evenly spaced around it (at -s and +s, or at s and 2s on one side), less than standDb below it
bool steadyCombNeighbour(const std::vector<double>& x, double sampleRate, double f, const HumConfig& cfg, double standDb);
// Subtracts harmonics h x f1. Per 8 s window (hop 4 s, Hann overlap-add) the fundamental is re-found within
// +-searchHz (golden section on the summed magnitudes of the lowest three members), then each harmonic's amplitude
// and phase are fitted by weighted least squares at exactly h x that frequency.
// With search = false the frequency is held at exactly h x f1 (lone steady tones, measured to ~0.01 Hz).
std::vector<double> subtractLocked(const std::vector<double>& x, double sampleRate, double f1, const std::vector<int>& harmonics,
                                   const HumConfig& cfg, std::vector<double>* removed = nullptr, bool search = true);
// Repair list: mains hum lines. Each line (at its own frequency, re-measured within +-searchHz) is taken to baseband and its
// complex amplitude fitted over time by noise-weighted least squares: one value where the hum is steady, a slowly
// moving one where it drifts, separate pieces where it steps (drops out, comes back), nothing where it is not
// significant. The fitted lines are subtracted.
// refine = true re-measures each line's frequency within +-searchHz first (for frequencies known only to ~0.01 Hz).
std::vector<double> subtractTracked(const std::vector<double>& x, double sampleRate, const std::vector<double>& freqsHz, const HumConfig& cfg,
                                    std::vector<double>* removed = nullptr, bool refine = true);
// A hum family proven by the coherent mains test: lines at exactly h x f0, fitted like subtractTracked after the
// family's common phase wander (mains frequency creeping by a few hundredths of a hertz turns harmonic h by h x that
// wander) has been measured on its clearest lines and taken out of every line.
std::vector<double> subtractFamily(const std::vector<double>& x, double sampleRate, double f0, const std::vector<int>& harmonics, const HumConfig& cfg,
                                   std::vector<double>* removed = nullptr);
// Lone tones: each one fitted and subtracted on its own at its measured frequency.
std::vector<double> subtractTones(const std::vector<double>& x, double sampleRate, const std::vector<double>& freqsHz, const HumConfig& cfg,
                                  std::vector<double>* removed = nullptr);

class HumEngine final : public IEngine {
public:
    HumEngine();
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
    HumConfig config() const;

private:
    ParameterSet params_;
    bool bypassed_ = true; // zero-state rule
    double sampleRate_ = 44100.0;
    int channels_ = 0;
};

} // namespace cw::hum
