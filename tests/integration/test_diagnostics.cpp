// Phase T: HEM plain-English diagnostic assistant (spec Section 21).
#include "core/diagnostics/Diagnostics.h"
#include "core/lab/DegradationLab.h"
#include "core/lab/SpectralDefects.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

using namespace cw;
using namespace cw::diagnostics;

namespace {

constexpr double kFs = 48000.0;

bool has(const std::vector<SymptomMatch>& v, Symptom s) {
    return std::any_of(v.begin(), v.end(), [&](const SymptomMatch& m) { return m.symptom == s; });
}

bool proposes(const Diagnosis& d, const std::string& slot) {
    return std::find(d.proposedSlots.begin(), d.proposedSlots.end(), slot) != d.proposedSlots.end();
}

const Finding* finding(const Diagnosis& d, const std::string& cause) {
    for (const auto& f : d.findings)
        if (f.hypothesis.id == cause) return &f;
    return nullptr;
}

Diagnosis run(const AudioBuffer& x, const std::string& say, continuum::Settings s = {}) {
    auto plan = continuum::analyze(x, s);
    CHECK(plan.has_value());
    if (!plan) return {};
    return diagnose(say, *plan, s);
}

} // namespace

TEST(diagnostics_interprets_the_spec_examples) {
    CHECK(has(interpret("The entire song sounds metallic."), Symptom::Metallic));
    CHECK(has(interpret("The singer sounds underwater."), Symptom::Underwater));
    CHECK(has(interpret("Something sounds like static."), Symptom::Static));
    CHECK(has(interpret("There is clicking and popping throughout the song."), Symptom::Clicks));
    CHECK(has(interpret("The cymbals sound artificial."), Symptom::ArtificialCymbals));
    CHECK(has(interpret("The vocals have too much air."), Symptom::TooMuchAir));
    CHECK(has(interpret("The music has lost its air."), Symptom::LostAir));
    CHECK(has(interpret("The voice does not sound natural."), Symptom::UnnaturalVoice));
    const auto bass = interpret("The bass sounds distorted.");
    CHECK(has(bass, Symptom::DistortedBass));
    CHECK(!has(bass, Symptom::Distortion)); // the bass explains the distortion
    CHECK(has(interpret("The stereo sounds strange."), Symptom::StrangeStereo));
    const auto unk = interpret("Something sounds wrong, but I cannot explain it.");
    CHECK(unk.size() == 1 && unk[0].symptom == Symptom::Unknown);
    CHECK(interpret("").front().symptom == Symptom::Unknown);
    // naming the voice alone is not a complaint about it
    CHECK(!has(interpret("the voice is great"), Symptom::UnnaturalVoice));
}

TEST(diagnostics_never_recommends_a_nonexistent_engine) {
    const Symptom all[] = {Symptom::Metallic, Symptom::Underwater, Symptom::Static, Symptom::Clicks, Symptom::ArtificialCymbals,
                           Symptom::TooMuchAir, Symptom::LostAir, Symptom::UnnaturalVoice, Symptom::DistortedBass,
                           Symptom::StrangeStereo, Symptom::HumBuzz, Symptom::Distortion, Symptom::Unknown};
    for (auto s : all) {
        const auto hs = hypothesesFor(s);
        CHECK(!hs.empty());
        for (const auto& h : hs) {
            const bool known = h.slot.empty() ||
                               std::any_of(std::begin(continuum::kSlots), std::end(continuum::kSlots), [&](const char* k) { return h.slot == k; });
            CHECK(known);
            CHECK(!h.cause.empty() && !h.why.empty());
        }
    }
    // the validation table only names real slots (plus the whole chain)
    for (const auto& v : validationTable()) {
        const bool known = v.slot == "continuum" ||
                           std::any_of(std::begin(continuum::kSlots), std::end(continuum::kSlots), [&](const char* k) { return v.slot == k; });
        CHECK(known);
    }
    CHECK(validationOf("declip").status == "validated (held-out)");
    CHECK(validationOf("hum").status == "experimental");
    CHECK(validationOf("warble").status == "not validated");
}

TEST(diagnostics_finds_reported_clicks_and_proposes_declick) {
    AudioBuffer x = lab::makeCleanStereo(lab::Material::Mix, kFs, 6.0, 7);
    lab::ClickSpec cs;
    cs.clicksPerSecond = 3.0;
    lab::injectClicks(x, cs, 8);
    const auto d = run(x, "there is clicking and popping all through it");
    const auto* f = finding(d, "clicks");
    CHECK(f != nullptr);
    if (!f) return;
    CHECK(f->verdict == Verdict::Found);
    CHECK(f->evidence.find("repairable event") != std::string::npos);
    CHECK(f->confidence > 0.0 && f->confidence <= 1.0);
    CHECK(proposes(d, "declick"));
    CHECK(!d.doNothing);
    CHECK(d.approveArgument.find("declick") != std::string::npos);
    const std::string t = toPlainText(d);
    for (const char* sec : {"WHAT THE SOFTWARE DETECTED", "WHAT IT SUSPECTS", "WHAT IT PROPOSES TO REPAIR", "WHAT IT WILL PRESERVE",
                            "WHAT MIGHT BE LOST", "WHAT WOULD NEED SYNTHESIS", "HAS THE PROPOSED PROCESSING BEEN VALIDATED", "HOW CONFIDENT"})
        CHECK(t.find(sec) != std::string::npos);
    CHECK(toJson(d).find("\"proposedSlots\":[") != std::string::npos);
    // the proposal can actually be approved on the plan
    auto plan = continuum::analyze(x, {});
    CHECK(plan.has_value() && continuum::approve(*plan, d.approveArgument).has_value());
}

TEST(diagnostics_does_not_take_the_description_as_a_diagnosis) {
    // clean material: complaints about hum and static must be measured, found absent, and not lead to those repairs.
    // (The lab mix, not the lab voice: phase S found the noise-floor detector reports a floor on the clean lab voice.)
    const AudioBuffer x = lab::makeCleanStereo(lab::Material::Mix, kFs, 6.0, 9);
    const auto d = run(x, "there is a hum and some hiss");
    CHECK(!proposes(d, "hum"));
    CHECK(!proposes(d, "denoise"));
    const auto* h = finding(d, "hum");
    CHECK(h != nullptr && h->verdict != Verdict::Found);
}

TEST(diagnostics_lost_air_needs_synthesis_and_permission) {
    const AudioBuffer x = lab::applyLowpass(lab::makeCleanStereo(lab::Material::Mix, kFs, 6.0, 11), 12000.0);
    const auto d = run(x, "the music has lost its air");
    const auto* f = finding(d, "band-limit");
    CHECK(f != nullptr);
    if (!f) return;
    CHECK(f->verdict == Verdict::Found);
    CHECK(f->evidence.find("cutoff") != std::string::npos);
    CHECK(!proposes(d, "air"));       // generative: never proposed without permission
    CHECK(!d.needsSynthesis.empty()); // ... but the user is told it would need synthesis
    CHECK(d.needsSynthesis.front().find("SYNTHESISING") != std::string::npos);
}

TEST(diagnostics_reports_unmeasurable_causes_honestly) {
    const AudioBuffer x = lab::makeCleanStereo(lab::Material::Mix, kFs, 4.0, 13);
    continuum::Settings s;
    s.skip = {"declick"};
    const auto d = run(x, "the bass is distorted and there are clicks", s);
    const auto* soft = finding(d, "soft-saturation");
    CHECK(soft != nullptr && soft->verdict == Verdict::CannotCheck);
    const auto* clk = finding(d, "clicks");
    CHECK(clk != nullptr && clk->verdict == Verdict::CannotCheck); // switched off by the user
    CHECK(!proposes(d, "declick"));
}

TEST(diagnostics_validation_table_covers_every_slot_and_badges_read_right) {
    // every Continuum engine slot has a row (v1.2.0 / v1.3.0 slots too), plus the whole chain
    for (const char* slot : continuum::kSlots) {
        const auto& t = validationTable();
        const bool listed = std::any_of(t.begin(), t.end(), [&](const SlotValidation& v) { return v.slot == slot; });
        if (!listed) INFO("validation table has no row for '%s'", slot);
        CHECK(listed);
        CHECK(!validationOf(slot).note.empty());
    }
    CHECK(validationTable().size() == std::size(continuum::kSlots) + 1);
    // the held-out validated engines read as validated (the studio badge is green for them)
    CHECK(tierOf(validationOf("declip").status) == ValidationTier::Validated);
    CHECK(tierOf(validationOf("denoise").status) == ValidationTier::Validated);
    CHECK(tierOf("validated") == ValidationTier::Validated);
    CHECK(tierOf(validationOf("declick").status) == ValidationTier::Restricted);
    CHECK(tierOf(validationOf("hum").status) == ValidationTier::NotValidated);
    CHECK(tierOf(validationOf("glue").status) == ValidationTier::NotValidated);
    CHECK(tierOf("not validated") == ValidationTier::NotValidated); // "not validated" must never read as validated
}

TEST(diagnostics_reverb_comb_and_smear_are_checked_by_their_modules) {
    CHECK(has(interpret("there is way too much reverb on the vocal"), Symptom::Underwater));
    auto slotOf = [](Symptom s, const std::string& id) {
        for (const auto& h : hypothesesFor(s))
            if (h.id == id) return h.slot;
        return std::string("(none)");
    };
    CHECK(slotOf(Symptom::Underwater, "reverb").empty()); // Space Reclaim is off in this version: nothing measures reverb
    for (const auto s : {Symptom::Metallic, Symptom::Underwater, Symptom::Static, Symptom::Clicks, Symptom::ArtificialCymbals, Symptom::TooMuchAir, Symptom::LostAir, Symptom::UnnaturalVoice, Symptom::DistortedBass, Symptom::StrangeStereo, Symptom::HumBuzz, Symptom::Distortion, Symptom::Unknown}) // ... and nothing sends you to a module that is off
        for (const auto& h : hypothesesFor(s)) CHECK(continuum::offModule(h.slot) == nullptr);
    CHECK(slotOf(Symptom::Underwater, "smear") == "transient");
    CHECK(slotOf(Symptom::Metallic, "comb") == "comb");
    CHECK(slotOf(Symptom::StrangeStereo, "comb") == "comb");
    CHECK(slotOf(Symptom::Metallic, "mirror") == "alias");
    CHECK(slotOf(Symptom::Clicks, "level-drops") == "dropout");
    for (const auto& h : hypothesesFor(Symptom::Underwater))
        CHECK(h.why.find("no CounterWave engine measures or removes reverb") == std::string::npos);

    const AudioBuffer x = lab::makeCleanStereo(lab::Material::Mix, kFs, 4.0, 17);
    // Space Reclaim is off in this version: the assistant must say it was not measured, never "not found"
    const auto off = run(x, "the singer sounds far away, like too much reverb");
    const auto* rv = finding(off, "reverb");
    CHECK(rv != nullptr && rv->verdict == Verdict::CannotCheck);
    CHECK(rv != nullptr && rv->evidence.find("off in this version") != std::string::npos);
    // the old opt-in setting does not bring it back; Transient Forge, switched on, is really measured
    continuum::Settings on;
    on.allowReverbReduction = true;
    on.allowTransientRepair = true;
    const auto d = run(x, "the singer sounds far away, like too much reverb", on);
    const auto* rv2 = finding(d, "reverb");
    CHECK(rv2 != nullptr && rv2->verdict == Verdict::CannotCheck);
    const auto* sm = finding(d, "smear");
    CHECK(sm != nullptr && sm->verdict != Verdict::CannotCheck);
    CHECK(!proposes(d, "dereverb"));
}
