#pragma once
// HEM Musical DNA Protection System (spec Section 10).
//
// An independent musical preservation framework. It measures what makes the ORIGINAL recording
// musical (its "DNA") once, and then judges any candidate correction against it:
//
//   - vocal intelligibility (STOI-style band-envelope correlation, 150-4500 Hz)
//   - fundamental frequency trajectories, voicing and natural vibrato (YIN pitch track)
//   - vocal formant envelope (normalised 1/3-octave shape, 200-5000 Hz, voiced frames)
//   - attacks: kick/bass (< 200 Hz), pick/instrument (200-4000 Hz), drum top (> 4 kHz)
//   - bass fundamentals (31-224 Hz level)
//   - rhythmic timing (block cross-correlation lag) and tempo (onset autocorrelation)
//   - harmonic relationships (chroma similarity)
//   - musical dynamics (loudness range and gain-free short-term level contour)
//   - stereo positioning (per-band level difference and correlation)
//   - intentional ambience (energy of decay tails)
//   - intentional distortion (crest factor and 1-8 kHz spectral flatness of loud frames)
//   - instrument timbre (gain-free long-term 1/3-octave shape)
//   - relative balance (low / mid / high shares; stem balance across stems)
//
// It builds a protected-region mask (time x 1/3-octave band, 0..1) from transients, voiced harmonics
// and bass fundamentals, with instrument-specific profiles and user overrides (protect / allow
// regions, disabled criteria, custom limits).
//
// Every candidate is compared against the preservation criteria. A candidate that damages
// legitimate musical content is rejected, whatever it does to the artifact it targets. The guard
// first tries the candidate as is, then with the protected regions restored, then at reduced
// strength, and finally keeps the original: doing nothing is a valid outcome.
//
// The limits are engineering starting values calibrated on the lab and on real Suno songs
// (reports/phase_P_musical_dna.md); they are not yet validated by blind listening.
#include "core/audio/AudioBuffer.h"

#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace cw::dna {

enum class Profile { FullMix, Vocals, Drums, Bass, Guitars, Keys, Synth, Orchestral };
const char* toString(Profile p) noexcept;
std::expected<Profile, std::string> parseProfile(const std::string& name); // "mix", "vocals", "drums", ...
// Stem label (Suno names: "Vocals", "Backing Vocals", "Drums", "Percussion", "Bass", "808", "Guitar",
// "Keyboard", "Piano", "Synth", "Strings", "Brass", "Woodwinds", "FX") to a protection profile.
Profile profileForLabel(const std::string& label);

// A user region. Times in seconds; frequencies in Hz (hiHz <= 0 = up to Nyquist).
struct Region {
    double startSec = 0.0, endSec = 0.0;
    double loHz = 0.0, hiHz = 0.0;
    bool protect = true; // true: never change this; false: allowed to change (mask 0, full-band allow regions are not judged)
};
// "12.5-14" or "12.5-14@2000-8000" (seconds, optional Hz range).
std::expected<Region, std::string> parseRegion(const std::string& text, bool protect);

struct Overrides {
    std::vector<Region> regions;
    std::set<std::string> disabled;        // criterion ids switched off by the user
    std::map<std::string, double> limits;  // criterion id -> custom limit (same unit as the criterion)
};

// Criterion ids, in report order.
inline constexpr const char* kCriteria[] = {
    "intelligibility", "pitch", "voicing", "vibrato", "formant",
    "attack_low", "attack_mid", "attack_high", "bass", "timing", "tempo", "harmony",
    "dynamics_range", "dynamics_contour", "stereo_level", "stereo_corr", "ambience",
    "distortion_crest", "distortion_texture", "timbre", "balance", "user_protected"};

struct ProfileLimits {
    std::map<std::string, double> limit; // criterion id -> limit; missing = not judged for this profile
    double maskTransient = 0.0, maskHarmonic = 0.0, maskBass = 0.0; // protection strength of each mask component
};
ProfileLimits defaultLimits(Profile p);

struct Settings {
    Profile profile = Profile::FullMix;
    Overrides overrides;
    int threads = 0; // 0 = hardware threads (analysis is deterministic for any thread count)
};

// Per-frame features (single precision; ~70 floats per frame).
struct Features {
    double sampleRate = 0.0;
    std::size_t signalLength = 0, fftSize = 0, hop = 0, frames = 0, bands = 0;
    int channels = 0;
    std::vector<float> bandE;      // frames x bands, mid power per 1/3-octave band
    std::vector<float> stereo;     // frames x 12: LL, RR, LR for 4 band groups (<250, 250-2k, 2k-8k, >8k Hz)
    std::vector<float> chroma;     // frames x 12
    std::vector<float> flux;       // frames x 3: positive magnitude flux, < 200 / 200-4000 / > 4000 Hz
    std::vector<float> peak, rms;  // per frame (mid, fftSize window centred on the frame)
    std::vector<float> flatness;   // per frame, 1-8 kHz, dB
    std::vector<float> f0, aperiodicity; // YIN per frame (f0 = 0 when no candidate)
};

struct Band { double loHz, centreHz, hiHz; };
std::vector<Band> thirdOctaveBands(double sampleRate);
std::size_t analysisFftSize(double sampleRate); // ~43 ms: 2048 at 44.1/48 kHz
inline std::size_t frameHop(double sampleRate) { return analysisFftSize(sampleRate) / 4; } // samples from one frame to the next
Features extractFeatures(const AudioBuffer& a, int threads = 0);

// YIN on one window (exposed for the independent reference check). Returns {f0 Hz or 0, aperiodicity}.
std::pair<double, double> yin(const double* x, std::size_t n, double sampleRate, double minHz = 60.0, double maxHz = 1000.0, double threshold = 0.15);

// Protected-region mask: frames x bands, values 0..1 (1 = fully protected).
struct Mask {
    std::size_t frames = 0, bands = 0, hop = 0, fftSize = 0;
    double sampleRate = 0.0;
    std::vector<float> p;
    double coverage() const; // mean value
    float at(std::size_t f, std::size_t b) const { return p[f * bands + b]; }
};

struct CriterionResult {
    std::string id, name, unit;
    double measured = 0.0, limit = 0.0;
    bool applicable = false; // false: not judged (not relevant to the profile, disabled, or not enough material)
    bool pass = true;
    std::string text;        // plain English
};

struct Verdict {
    std::vector<CriterionResult> criteria;
    bool pass = true;
    double worstRatio = 0.0;  // largest measured / limit over applicable criteria
    std::string worstId;
    std::string text;
};

// Summary of the original's DNA (what the guard is protecting).
struct DnaSummary {
    double seconds = 0.0;
    double voicedShare = 0.0;           // share of active frames with a clear pitch
    std::size_t onsets[3] = {0, 0, 0};  // low / mid / high attacks
    double tempoBpm = 0.0;
    double loudnessRangeDb = 0.0;
    double stereoWidthCorr = 1.0;       // mean inter-channel correlation (1 = mono)
    std::size_t vibratoRuns = 0;
    double maskCoverage = 0.0;
};

class MusicalDna {
public:
    static std::expected<MusicalDna, std::string> analyze(const AudioBuffer& original, const Settings& s);

    const Features& features() const noexcept { return fx_; }
    const Mask& mask() const noexcept { return mask_; }
    const Settings& settings() const noexcept { return s_; }
    const ProfileLimits& limits() const noexcept { return lim_; }
    const DnaSummary& summary() const noexcept { return sum_; }
    const AudioBuffer& original() const noexcept { return x_; }

    // everyCheck: also the ones the user switched off.
    Verdict evaluate(const AudioBuffer& candidate, bool everyCheck = false) const;
    Verdict evaluate(const Features& candidate, const AudioBuffer& candidateAudio, bool everyCheck = false) const;

private:
    AudioBuffer x_;
    Settings s_;
    ProfileLimits lim_;
    Features fx_;
    Mask mask_;
    DnaSummary sum_;
    std::vector<unsigned char> active_, voiced_, judged_;
    std::vector<std::size_t> onsets_[3];
    std::vector<std::pair<std::size_t, std::size_t>> vibratoRuns_; // [start, end) frames
    std::vector<double> vibratoExtent_;
    std::size_t trendHalf_ = 1;
};

// The verdict on a finished restoration, by one rule for every report (1.3.3; budget::spend does the same for the correction budget): the checks
// are for side effects, so what the repairs did on purpose (an S sound turned down, a click written over) is taken out first.
struct Judged {
    Verdict counted;  // side effects only: this one has to pass
    Verdict whole;    // everything that changed, and no check switched off (the same as 'counted' when there is nothing to add)
    std::string note; // one line: which checks do not hold with everything counted in; empty when they all do
};
// onPurpose: what the repairs were credited for (no channels = nothing).
Judged judge(const MusicalDna& song, const AudioBuffer& restored, const AudioBuffer& onPurpose);

// y = x + (1 - p) * (candidate - x), applied to the correction in the STFT domain (periodic Hann, hop fftSize/4,
// exact weighted overlap-add). A mask of all zeros returns the candidate exactly.
std::expected<AudioBuffer, std::string> applyProtection(const AudioBuffer& x, const AudioBuffer& candidate, const Mask& m);

struct GuardTry {
    std::string step;  // "as is", "protected regions restored", "70% strength", ...
    double weight = 1.0;
    bool masked = false;
    Verdict verdict;
};
struct GuardResult {
    AudioBuffer out;
    std::vector<GuardTry> tries;
    int chosenTry = -1;       // index into tries; -1 = every try failed, original kept
    bool changed = false;     // out differs from the candidate
    std::string action;       // plain English
};
// Guard one candidate correction. Tries: as is; protected regions restored; then strengths 70, 50, 35, 25, 18, 12.5%
// of the protected correction. If nothing passes, the original is returned unchanged.
std::expected<GuardResult, std::string> guard(const MusicalDna& dna, const AudioBuffer& candidate);

struct Choice {
    int chosen = -1;               // index of the chosen candidate; -1 = none passed: keep the original
    std::vector<Verdict> verdicts; // per candidate
    std::string text;
};
// Choose among candidates. artifactGain[i] = how much candidate i improves the targeted artifact (higher = better,
// e.g. dB of defect removed). Candidates that fail the preservation criteria are rejected however large their gain;
// among the passing ones the largest gain wins (ties: the smaller change). Empty artifactGain = smallest change wins.
std::expected<Choice, std::string> chooseCandidate(const MusicalDna& dna, const std::vector<AudioBuffer>& candidates,
                                                   const std::vector<std::string>& labels, const std::vector<double>& artifactGain);

// Relative balance of stems: each stem's level relative to the stem sum, before vs after (dB change per stem).
struct StemBalance {
    std::vector<std::string> labels;
    std::vector<double> changeDb;
    double worstDb = 0.0;
    bool pass = true;
};
StemBalance stemBalance(const std::vector<const AudioBuffer*>& before, const std::vector<const AudioBuffer*>& after,
                        const std::vector<std::string>& labels, double limitDb = 0.5);

// Mask as an 8-bit greyscale PGM image (time left to right, low bands at the bottom), for the forensic export.
std::string maskToPgm(const Mask& m, std::size_t maxWidth = 2000);

std::string toPlainText(const Verdict& v);
std::string toJson(const Verdict& v);
std::string toPlainText(const DnaSummary& s, Profile p);
std::string toJson(const DnaSummary& s, Profile p);
std::string toPlainText(const GuardResult& g);
std::string toJson(const GuardResult& g);

} // namespace cw::dna
