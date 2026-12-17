#pragma once
// HEM plain-English diagnostic assistant (spec Section 21, phase T).
//
// The user describes what sounds wrong in ordinary words ("the singer sounds underwater"). The assistant:
//   1. INTERPRETS the words with an offline terminology table (no language model, no network) into symptoms.
//   2. Turns each symptom into INVESTIGATIVE HYPOTHESES: possible causes that an existing engine can measure. The
//      description is never treated as a confirmed diagnosis.
//   3. INVESTIGATES each hypothesis with the real full-song scan (HEM Continuum analysis: every engine's detector).
//   4. EXPLAINS in plain English: what was detected, what is suspected, what it proposes to repair, what it will
//      preserve, what might be lost, what would need synthesis, how confident it is, and whether the proposed
//      processing has passed the independent validation (phase S).
// It never invents measurements: every number in the explanation comes from the scan. It never proposes an engine
// that does not exist; a cause no engine can measure is reported as "cannot be checked yet".
#include "core/continuum/Continuum.h"

#include <string>
#include <vector>

namespace cw::diagnostics {

enum class Symptom {
    Metallic,          // metallic, robotic, phasey, tinny, chorus-like artefacts
    Underwater,        // muffled, underwater, behind a wall, dull, washed
    Static,            // static, hiss, noise, crackling background
    Clicks,            // clicks, pops, ticks, glitches
    ArtificialCymbals, // fake / splashy / fizzy cymbals and hi-hats
    TooMuchAir,        // breathy, airy, harsh S sounds, sibilance
    LostAir,           // lost its air / sparkle / top end, dull highs
    UnnaturalVoice,    // voice does not sound natural / human, auto-tuned, wobbly
    DistortedBass,     // distorted / farting / clipping / muddy bass
    StrangeStereo,     // stereo sounds strange, one-sided, hollow, out of phase
    HumBuzz,           // hum, buzz, whine, ringing tone
    Distortion,        // distorted, crunchy, clipping (whole mix)
    Unknown,           // something is wrong but I cannot explain it
};
const char* toString(Symptom s) noexcept;
const char* plainName(Symptom s) noexcept;

struct SymptomMatch {
    Symptom symptom = Symptom::Unknown;
    std::string matchedWords; // the words in the user's description that triggered it
    double score = 0.0;       // number of matched cue words (weights), for ordering only
};

// Offline interpretation. An empty or unrecognised description gives Symptom::Unknown (investigate everything).
std::vector<SymptomMatch> interpret(const std::string& description);

// One possible cause that an existing engine slot can measure.
struct Hypothesis {
    std::string id;        // stable id, e.g. "haze"
    std::string cause;     // plain English
    std::string slot;      // Continuum slot that measures and repairs it ("" = no engine can check it yet)
    std::string why;       // why this cause produces the symptom, in plain words
};
std::vector<Hypothesis> hypothesesFor(Symptom s);

enum class Verdict { Found, Possible, NotFound, CannotCheck };
const char* toString(Verdict v) noexcept;

struct Finding {
    Symptom symptom = Symptom::Unknown;
    Hypothesis hypothesis;
    Verdict verdict = Verdict::NotFound;
    std::string evidence;      // measured numbers from the scan only
    double confidence = 0.0;   // 0..1 heuristic (detector confidences, NOT a calibrated probability); 0 when nothing found
};

// Validation status of a Continuum slot, from the phase S held-out run (criteria v1).
struct SlotValidation {
    std::string slot, status, note;
};
const std::vector<SlotValidation>& validationTable();
SlotValidation validationOf(const std::string& slot);
// How a status reads at a glance (the studio's badge colour): every "validated ..." status (also "validated (held-out)")
// is Validated; "restricted" is Restricted; anything else ("experimental", "not validated", ...) is NotValidated.
enum class ValidationTier { Validated, Restricted, NotValidated };
ValidationTier tierOf(const std::string& status) noexcept;

struct Diagnosis {
    std::string description;
    std::vector<SymptomMatch> symptoms;
    std::vector<Finding> findings;
    // Section 21 answer, all in plain English
    std::vector<std::string> detected, suspected, proposed, preserved, mayBeLost, needsSynthesis, validation;
    std::string confidence;
    std::vector<std::string> proposedSlots; // the Continuum slots to approve (only Found, only existing engines)
    std::string approveArgument;            // comma list for continuum --approve ("" = nothing to repair)
    bool doNothing = false;                 // nothing measured supports a repair: leave the song alone
};

// Investigates using an existing full-song scan (continuum::analyze). Pure: does not touch any audio.
Diagnosis diagnose(const std::string& description, const continuum::Plan& plan, const continuum::Settings& settings);

std::string toPlainText(const Diagnosis& d);
std::string toJson(const Diagnosis& d);

} // namespace cw::diagnostics
