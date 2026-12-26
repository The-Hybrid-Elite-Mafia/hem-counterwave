#include "engines/declick/DeclickEngine.h"

#include "core/numerics/Parallel.h"
#include "engines/declick/GapArbiter.h"
#include "engines/declick/OneSidedClicks.h"
#include "engines/declick/SideCheck.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <utility>

namespace cw::declick {

namespace {
std::vector<ParameterSpec> makeSpecs() {
    return {
        {"strength", "Correction strength", Unit::Percent, 0.0, 100.0, 0.0,
         "Weight w of the correction y = x + w(s_hat - x). 0% leaves audio bit-identical."},
        {"sensitivity_k", "Detection threshold", Unit::Ratio, 3.0, 40.0, 8.0,
         "Robust-sigma multiple the AR prediction error must exceed (higher = fewer detections)."},
        {"ar_order", "AR model order", Unit::Count, 8.0, 96.0, 32.0, "Order p of the autoregressive model."},
        {"max_click_ms", "Maximum click length", Unit::Milliseconds, 0.1, 10.0, 2.0,
         "Longer suspect regions are treated as musical transients and left alone."},
        {"method", "Reconstruction method", Unit::Count, 0.0, 2.0, 0.0,
         "0 = LSAR (Janssen), 1 = forward/backward AR, 2 = compete: per-gap holdout referee picks among cubic Hermite, "
         "LSAR, Janssen iterative and sparse DCT, and keeps the original when the defect is within the model's own error."},
        {"context_ms", "AR context per side", Unit::Milliseconds, 2.0, 100.0, 12.0,
         "Clean audio used on each side of a gap to estimate the AR model."},
        {"repair_zc_ticks", "Repair zero-crossing ticks (HEM-AG-0001)", Unit::Count, 0.0, 1.0, 0.0,
         "0 = report only (default; the defect is unconfirmed), 1 = also repair zc-tick events."},
    };
}
// The clicks in one channel of a stereo file (OneSidedClicks.h), at the engine's settings. None inside a zero-crossing
// tick train (HEM-AG-0001): those are reported and repaired by their own rule.
std::vector<OneSidedClick> oneSided(const AudioBuffer& in, const DetectorConfig& cfg, double fs) {
    std::vector<OneSidedClick> v;
    if (in.channels() != 2) return v;
    OneSidedConfig oc;
    oc.minScore = 1.5 * cfg.thresholdK;
    oc.arOrder = cfg.arOrder;
    oc.blockSamples = cfg.blockSamples;
    oc.minPeak = cfg.minEventPeak;
    v = findOneSidedClicks(in, oc);
    if (v.empty()) return v;
    for (int c = 0; c < 2; ++c)
        for (const auto& g : detectZeroCrossTicks(in.channel(c), c, fs).regions)
            std::erase_if(v, [&](const OneSidedClick& k) { return k.channel == c && k.start < g.end && k.start + k.shape.size() > g.start; });
    return v;
}
void subtract(AudioBuffer& y, const OneSidedClick& k, double share = 1.0) {
    auto& ch = y.channel(k.channel);
    for (std::size_t n = 0; n < k.shape.size(); ++n) ch[k.start + n] -= share * k.shape[n];
}
} // namespace

DeclickEngine::DeclickEngine() : params_(makeSpecs()) {}

EngineCapabilities DeclickEngine::capabilities() const {
    EngineCapabilities c;
    c.id = "cw.declick";
    c.name = "CounterWave Declick";
    c.version = "0.1.0";
    c.algorithm = "Burg AR(p) forward+backward prediction-error detection with robust MAD scaling, on each channel and, "
                  "for stereo, on the side signal (single-channel clicks under centre-panned music); "
                  "stereo: clicks of up to 8 samples in one channel are found with the AR model's matched filter on the side "
                  "signal and the fitted click is subtracted; "
                  "zero-crossing tick-train fingerprint (Artifact Genome HEM-AG-0001) with tone-phase locking statistics; "
                  "stereo-coincident burst protection; "
                  "LSAR (Janssen 1986) or forward/backward AR extrapolation for reconstruction, or a per-gap holdout "
                  "competition among cubic Hermite, LSAR, iterative Janssen and sparse DCT (OMP) reconstruction";
    c.modifiesAudio = true;
    c.realtimeCapable = false;
    c.generative = false;
    c.estimatesMissingData = true;
    c.parameters = params_.specs();
    return c;
}

std::expected<void, std::string> DeclickEngine::configure(double sr, int ch) {
    if (!(sr >= 8000.0 && sr <= 768000.0)) return std::unexpected("unsupported sample rate");
    if (ch < 1 || ch > 64) return std::unexpected("unsupported channel count");
    sampleRate_ = sr;
    channels_ = ch;
    return {};
}

std::expected<void, std::string> DeclickEngine::setParameter(const std::string& id, double v) {
    if ((id == "ar_order" || id == "method" || id == "repair_zc_ticks") && v != std::floor(v))
        return std::unexpected("parameter '" + id + "' must be a whole number");
    return params_.set(id, v);
}

std::expected<double, std::string> DeclickEngine::parameter(const std::string& id) const { return params_.get(id); }

void DeclickEngine::reset() {
    params_.resetToNeutral();
    bypassed_ = true;
}

DetectorConfig DeclickEngine::detectorConfig() const {
    DetectorConfig d;
    d.thresholdK = params_.at("sensitivity_k");
    d.arOrder = static_cast<std::size_t>(params_.at("ar_order"));
    // ~46 ms analysis blocks, scaled with sample rate, at least 8p.
    d.blockSamples = std::max<std::size_t>(8 * d.arOrder, toSamples(Milliseconds{46.0}, Hertz{sampleRate_}));
    d.maxClickSamples = std::max<std::size_t>(1, toSamples(Milliseconds{params_.at("max_click_ms")}, Hertz{sampleRate_}));
    d.padSamples = 2;
    d.mergeGapSamples = std::max<std::size_t>(4, d.arOrder / 4);
    return d;
}

DetectionResult DeclickEngine::detect(const AudioBuffer& inRaw) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& whole = finite.get();
    DetectionResult r;
    r.engineId = "cw.declick";
    const double fs = whole.sampleRate() > 0 ? whole.sampleRate() : sampleRate_;
    const auto cfg = [&] {
        DeclickEngine tmp = *this;
        tmp.sampleRate_ = fs;
        return tmp.detectorConfig();
    }();

    // 0. Repair list, item 11: clicks in one channel of a stereo file (OneSidedClicks.h). Everything below looks at the
    //    song without them; a file that has none goes through exactly as before.
    const auto single = oneSided(whole, cfg, fs);
    AudioBuffer without;
    if (!single.empty()) {
        without = whole;
        for (const auto& k : single) subtract(without, k);
    }

    // Steps 1 to 2b on one version of the song.
    struct Look {
        std::vector<DetectedEvent> all;
        std::vector<std::vector<std::pair<std::size_t, std::size_t>>> zcSpans;
        std::map<std::string, double> diagnostics;
        std::size_t zcRegions = 0, zcTicks = 0, replaced = 0, sideClicks = 0;
    };
    const auto look = [&](const AudioBuffer& in) {
        Look v;
        // 1. AR prediction-error click detection, per channel.
        // 2. Artifact Genome HEM-AG-0001 (zero-crossing tick train), per channel. Its ticks replace any AR
        //    events inside the same region, so the whole tick train is repaired, not only the loudest ticks.
        auto& all = v.all;
        const bool stereo = in.channels() == 2;
        std::vector<std::vector<double>> own(stereo ? 2 : 0);                           // each channel's own click statistic
        v.zcSpans.resize(static_cast<std::size_t>(in.channels()));
        struct Found { std::vector<DetectedEvent> clicks; double sigma = 0.0; ZeroCrossTickResult ticks; };
        std::vector<Found> found(static_cast<std::size_t>(in.channels()));
        par::forEach(2 * found.size(), [&](std::size_t k) { // both searches of every channel side by side
            const int c = static_cast<int>(k / 2);
            auto& f = found[k / 2];
            if (k % 2 == 0) f.clicks = detectClicks(in.channel(c), c, cfg, &f.sigma, stereo ? &own[k / 2] : nullptr);
            else f.ticks = detectZeroCrossTicks(in.channel(c), c, fs);
        });
        for (int c = 0; c < in.channels(); ++c) {
            const auto& ev = found[static_cast<std::size_t>(c)].clicks;
            const auto& zc = found[static_cast<std::size_t>(c)].ticks;
            v.diagnostics["ch" + std::to_string(c) + "_mean_residual_sigma"] = found[static_cast<std::size_t>(c)].sigma;
            for (std::size_t k = 0; k < zc.regions.size(); ++k) {
                const auto& g = zc.regions[k];
                const std::string key = "zc_region_ch" + std::to_string(c) + "_" + std::to_string(k);
                v.diagnostics[key + "_start_s"] = static_cast<double>(g.start) / fs;
                v.diagnostics[key + "_end_s"] = static_cast<double>(g.end) / fs;
                v.diagnostics[key + "_f0_hz"] = g.f0Hz;
                v.diagnostics[key + "_r1"] = g.r1;
                v.diagnostics[key + "_r2"] = g.r2;
            }
            for (const auto& e : ev) {
                bool inside = false;
                for (const auto& g : zc.regions)
                    if (e.start < g.end && e.start + e.length > g.start) { inside = true; break; }
                if (inside) { ++v.replaced; continue; }
                all.push_back(e);
            }
            for (auto e : zc.events) { e.genomeId = "HEM-AG-0001"; all.push_back(e); }
            for (const auto& g : zc.regions) v.zcSpans[static_cast<std::size_t>(c)].emplace_back(g.start, g.end);
            v.zcRegions += zc.regions.size();
            v.zcTicks += zc.events.size();
        }

        // 2b. Repair list, item 11: clicks hidden under centre-panned music. Measured on the QA mix: a quiet click
        //     7-26 ms after a drum hit stands only 2-7 times above the drum's own prediction error in its channel (the
        //     bar is 8, the app repairs from 12), so it was never found; in the side signal (L-R)/2 the drum cancels and
        //     the same click stands 9-39 times above what is left. The detector, its threshold and the repair are the
        //     same. A side event is given to the channel that shows it, and counts only if (a) that channel's own
        //     statistic reaches half the threshold there, (b) the other channel shows less than half of that (a click in
        //     ONE channel; anything in both is judged by the per-channel detector alone), (c) nothing was found there
        //     or right beside it already. Mono, dual-mono (silent side) and multichannel files are untouched by this.
        //     This second look gets a stricter bar than the first: 1.5 times the threshold (12 at the default 8), which
        //     is also the level from which the app repairs a click at all. So everything it adds is repaired by the app
        //     too, and nothing between 8 and 12 is added that only the bare engine would act on.
        DetectorConfig sideCfg = cfg;
        sideCfg.thresholdK = 1.5 * cfg.thresholdK;
        if (stereo && own[0].size() == in.frames() && own[1].size() == in.frames()) {
            std::vector<double> side(in.frames());
            const auto& L = in.channel(0);
            const auto& R = in.channel(1);
            for (std::size_t n = 0; n < side.size(); ++n) side[n] = 0.5 * (L[n] - R[n]);
            for (auto e : detectClicks(side, 0, sideCfg)) {
                if (e.kind != "click") continue;
                double m[2] = {0.0, 0.0};
                for (std::size_t c = 0; c < 2; ++c)
                    for (std::size_t k = e.start; k < std::min(side.size(), e.start + e.length); ++k) m[c] = std::max(m[c], own[c][k]);
                const int c = m[0] >= m[1] ? 0 : 1;
                if (m[c] < 0.5 * cfg.thresholdK || m[1 - c] > 0.5 * m[c]) continue;
                // (c): not on, and not within one model order of, anything already found in either channel. A click
                // disturbs the prediction error for arOrder samples on each side of itself, in its channel and so in the
                // side signal; what the side signal shows that close to a known event is that event, not a new one.
                bool taken = false;
                for (const auto& o : all)
                    if (o.start < e.start + e.length + cfg.arOrder && e.start < o.start + o.length + cfg.arOrder) { taken = true; break; }
                for (const auto& g : v.zcSpans[static_cast<std::size_t>(c)])
                    if (e.start < g.second && e.start + e.length > g.first) { taken = true; break; }
                if (taken) continue;
                e.channel = c;
                all.push_back(e);
                ++v.sideClicks;
            }
        }
        return v;
    };
    Look seen, asItCame; // asItCame: the same look at the song with the clicks of step 0 still in it (only when there are any)
    std::vector<std::function<void()>> looks{[&] { seen = look(single.empty() ? whole : without); }};
    if (!single.empty()) looks.push_back([&] { asItCame = look(whole); });
    par::together(looks);
    auto& all = seen.all;
    // What that same look sees clearly (1.5 times the threshold, the level the app repairs from) in the song as it came
    // counts too: taking the clicks of step 0 out changes the models it works with, and nothing it found before may get
    // lost by that.
    if (!single.empty())
        for (const auto& e : asItCame.all) {
            if (e.kind != "click" || e.peakScore < 1.5 * cfg.thresholdK) continue;
            const auto near = [&](int channel, std::size_t start, std::size_t length) {
                return channel == e.channel && start < e.start + e.length + cfg.arOrder && e.start < start + length + cfg.arOrder;
            };
            if (std::any_of(all.begin(), all.end(), [&](const DetectedEvent& o) { return near(o.channel, o.start, o.length); })) continue;
            if (std::any_of(single.begin(), single.end(), [&](const OneSidedClick& k) { return near(k.channel, k.start, k.shape.size()); })) continue;
            const auto& spans = seen.zcSpans[static_cast<std::size_t>(e.channel)];
            if (std::any_of(spans.begin(), spans.end(), [&](const auto& g) { return e.start < g.second && e.start + e.length > g.first; })) continue;
            all.push_back(e);
        }

    // 2c. The clicks from step 0. Where the steps above still find a click on or right beside one of them, the defect is longer
    // than the few samples of the fit (a pop): that place goes to the interpolation as a whole, as before.
    std::size_t singleKept = 0;
    for (const auto& k : single) {
        const auto rest = std::find_if(all.begin(), all.end(), [&](const DetectedEvent& e) {
            return e.channel == k.channel && e.kind == "click" && e.start < k.start + k.shape.size() + cfg.padSamples && k.start < e.start + e.length + cfg.padSamples;
        });
        if (rest != all.end()) {
            const std::size_t a = std::min(rest->start, k.start >= cfg.padSamples ? k.start - cfg.padSamples : 0);
            const std::size_t b = std::min(whole.frames(), std::max(rest->start + rest->length, k.start + k.shape.size() + cfg.padSamples));
            rest->start = a;
            rest->length = b - a;
            rest->peakScore = std::max(rest->peakScore, k.score);
            rest->confidence = std::clamp(1.0 - cfg.thresholdK / rest->peakScore, 0.0, 1.0);
            if (rest->length > cfg.maxClickSamples) rest->kind = "long-transient";
            continue;
        }
        ++singleKept;
        DetectedEvent e;
        e.channel = k.channel;
        e.start = k.start;
        e.length = k.shape.size();
        e.peakScore = k.score;
        e.confidence = std::clamp(1.0 - cfg.thresholdK / k.score, 0.0, 1.0);
        e.kind = "click";
        all.push_back(e);
    }

    // 3. Burst protection. A dense run of AR "click" events (>= 8 events, gaps <= 100 ms) that mostly
    //    happen in both channels at once and did NOT match any Artifact Genome defect is treated as
    //    music (a roll, a strum, a stutter edit) and left alone. It is still listed, as
    //    "protected-transient", so it can be checked by ear. Independent per-channel clicks are rarely
    //    stereo-coincident, so they are not protected by this rule.
    //    The clicks from step 0 count here, but they were measured to be in one channel only and are never protected.
    const auto oneChannel = [&](const DetectedEvent& e) {
        return std::any_of(single.begin(), single.end(), [&](const OneSidedClick& k) { return e.channel == k.channel && e.start == k.start && e.length == k.shape.size(); });
    };
    std::vector<std::size_t> idx;
    for (std::size_t k = 0; k < all.size(); ++k)
        if (all[k].kind == "click") idx.push_back(k);
    std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return all[a].start < all[b].start; });
    const std::size_t maxGap = static_cast<std::size_t>(0.100 * fs);
    const std::size_t coincide = std::max<std::size_t>(1, static_cast<std::size_t>(0.001 * fs));
    std::size_t protectedBursts = 0, protectedEvents = 0;
    std::size_t i = 0;
    while (i < idx.size()) {
        std::size_t j = i + 1;
        while (j < idx.size() && all[idx[j]].start <= all[idx[j - 1]].start + all[idx[j - 1]].length + maxGap) ++j;
        const std::size_t n = j - i;
        if (n >= 8) {
            std::size_t paired = 0;
            for (std::size_t a = i; a < j; ++a)
                for (std::size_t b = i; b < j; ++b) {
                    const auto& ea = all[idx[a]];
                    const auto& eb = all[idx[b]];
                    if (ea.channel != eb.channel && (ea.start > eb.start ? ea.start - eb.start : eb.start - ea.start) <= coincide) {
                        ++paired;
                        break;
                    }
                }
            if (whole.channels() >= 2 && paired * 10 >= n * 6) {
                for (std::size_t a = i; a < j; ++a)
                    if (!oneChannel(all[idx[a]])) all[idx[a]].kind = "protected-transient";
                ++protectedBursts;
                protectedEvents += n;
            }
        }
        i = j;
    }

    std::sort(all.begin(), all.end(), [](const DetectedEvent& a, const DetectedEvent& b) {
        return a.channel != b.channel ? a.channel < b.channel : a.start < b.start;
    });
    // 4. (1.3.3) A click in one channel only must be in the side signal too (SideCheck.h). If it is not, both channels carry the same there and
    //    it is the music: listed as "protected-transient", like the bursts above.
    std::size_t sharedCount = 0;
    if (whole.channels() == 2 && !all.empty()) {
        AudioBuffer tried;
        ProcessReport ignored;
        std::vector<unsigned char> shared;
        repair(whole, all, 1.0, tried, ignored, shared, &single);
        for (std::size_t k = 0; k < all.size(); ++k)
            if (shared[k]) { all[k].kind = "protected-transient"; ++sharedCount; }
    }
    std::size_t clicks = 0, longT = 0;
    for (const auto& e : all) {
        if (e.kind == "click") ++clicks;
        else if (e.kind == "long-transient") ++longT;
    }
    r.events = std::move(all);
    r.diagnostics = std::move(seen.diagnostics);
    r.diagnostics["clicks"] = static_cast<double>(clicks);
    r.diagnostics["long_transients_ignored"] = static_cast<double>(longT);
    r.diagnostics["zc_tick_regions"] = static_cast<double>(seen.zcRegions);
    r.diagnostics["zc_ticks"] = static_cast<double>(seen.zcTicks);
    r.diagnostics["zc_replaced_ar_events"] = static_cast<double>(seen.replaced);
    r.diagnostics["protected_bursts"] = static_cast<double>(protectedBursts);
    r.diagnostics["protected_events"] = static_cast<double>(protectedEvents);
    r.diagnostics["clicks_in_both_channels"] = static_cast<double>(sharedCount);
    if (whole.channels() == 2) r.diagnostics["side_signal_clicks"] = static_cast<double>(seen.sideClicks);
    if (whole.channels() == 2) r.diagnostics["one_channel_clicks"] = static_cast<double>(singleKept);
    return r;
}

std::expected<ProcessReport, std::string> DeclickEngine::process(const AudioBuffer& inRaw, const DetectionResult& approved,
                                                                 AudioBuffer& out) const {
    const FiniteInput finite(inRaw);
    const AudioBuffer& whole = finite.get();
    ProcessReport rep;
    out = whole; // exact copy: every sample not explicitly repaired stays bit-identical
    const double w = params_.at("strength") / 100.0;
    if (bypassed_ || w == 0.0) {
        rep.notes.push_back(bypassed_ ? "engine bypassed: output identical to input" : "strength 0%: output identical to input");
        return rep;
    }
    std::vector<unsigned char> shared;
    repair(whole, approved.events, w, out, rep, shared);
    return rep;
}

void DeclickEngine::repair(const AudioBuffer& whole, const std::vector<DetectedEvent>& approved, double w, AudioBuffer& out, ProcessReport& rep,
                           std::vector<unsigned char>& shared, const std::vector<OneSidedClick>* oneSidedClicks) const {
    out = whole;
    std::map<std::pair<int, std::size_t>, std::string> wonBy; // which method repaired the event at this place
    const double sr = whole.sampleRate();
    const double methodParam = params_.at("method");
    const bool compete = methodParam == 2.0;
    // Clicks in one channel of a stereo file (OneSidedClicks.h): the approved ones are subtracted, and the repairs below
    // work on the song without them.
    std::vector<OneSidedClick> single;
    if (std::any_of(approved.begin(), approved.end(), [](const DetectedEvent& e) { return isRepairable(e); })) {
        if (oneSidedClicks) {
            single = *oneSidedClicks;
        } else {
            DeclickEngine tmp = *this;
            tmp.sampleRate_ = sr;
            single = oneSided(whole, tmp.detectorConfig(), sr);
        }
        std::erase_if(single, [&](const OneSidedClick& k) {
            return std::none_of(approved.begin(), approved.end(), [&](const DetectedEvent& e) {
                return isRepairable(e) && e.channel == k.channel && e.start == k.start && e.length == k.shape.size();
            });
        });
    }
    AudioBuffer without;
    if (!single.empty()) {
        without = whole;
        for (const auto& k : single) {
            subtract(without, k);
            subtract(out, k, w);
            ++rep.eventsRepaired;
            if (compete) wonBy[{k.channel, k.start}] = "one-channel fit";
        }
        if (compete) rep.methodWins["one-channel fit"] += static_cast<int>(single.size()); // no contest: it knows what lies under the click
        rep.notes.push_back(std::to_string(single.size()) + " click(s) in one channel fitted on the side signal and subtracted");
    }
    const AudioBuffer& in = single.empty() ? whole : without;
    const auto subtracted = [&](const DetectedEvent& e) {
        return std::any_of(single.begin(), single.end(), [&](const OneSidedClick& k) { return e.channel == k.channel && e.start == k.start && e.length == k.shape.size(); });
    };
    const std::size_t maxLen = std::max<std::size_t>(1, toSamples(Milliseconds{params_.at("max_click_ms")}, Hertz{sr}));
    const Method method = methodParam == 0.0 ? Method::Lsar : Method::ForwardBackwardAr;
    const std::size_t order = static_cast<std::size_t>(params_.at("ar_order"));
    const std::size_t ctx = toSamples(Milliseconds{params_.at("context_ms")}, Hertz{sr});

    for (int c = 0; c < in.channels(); ++c) {
        std::vector<DetectedEvent> evs;
        for (const auto& e : approved)
            if (e.channel == c && !subtracted(e)) evs.push_back(e);
        std::sort(evs.begin(), evs.end(), [](auto& a, auto& b) { return a.start < b.start; });
        auto& y = out.channel(c);
        const auto& x = in.channel(c);
        // Every suspect sample is excluded from AR estimation. Estimates are always computed from
        // the ORIGINAL input, so each repair is independent of strength and of processing order.
        std::vector<unsigned char> mask(x.size(), 0);
        for (const auto& e : evs)
            for (std::size_t i = e.start; i < std::min(x.size(), e.start + e.length); ++i) mask[i] = 1;

        for (const auto& e : evs) {
            const bool allowed = isRepairable(e) || (e.kind == "zc-tick" && params_.at("repair_zc_ticks") == 1.0);
            if (!allowed || e.length > maxLen || e.start + e.length > x.size()) {
                ++rep.eventsSkipped;
                continue;
            }
            GapRequest req{e.start, e.length, order, ctx};
            GapResult g;
            if (compete) {
                auto verdict = arbitrateGap(x, mask, req);
                if (verdict.ok && verdict.abstained) {
                    ++rep.eventsSkipped;
                    rep.notes.push_back("abstained at sample " + std::to_string(e.start) + ": " + verdict.reason);
                    continue;
                }
                if (verdict.ok) {
                    g = std::move(verdict.chosen);
                    ++rep.methodWins[toString(verdict.method)];
                    wonBy[{c, e.start}] = toString(verdict.method);
                } else {
                    g.failureReason = verdict.reason;
                }
            } else {
                g = reconstructGap(x, mask, req, method);
            }
            if (!g.ok) {
                ++rep.eventsSkipped;
                rep.notes.push_back("skipped event at sample " + std::to_string(e.start) + ": " + g.failureReason);
                continue;
            }
            // Safety: abstain if the estimate is far louder than the surrounding clean audio (unstable model).
            double ctxPeak = 0.0;
            const std::size_t a0 = e.start >= ctx ? e.start - ctx : 0;
            const std::size_t a1 = std::min(x.size(), e.start + e.length + ctx);
            for (std::size_t i = a0; i < a1; ++i)
                if (!mask[i]) ctxPeak = std::max(ctxPeak, std::fabs(x[i]));
            double estPeak = 0.0;
            for (double v : g.estimate) estPeak = std::max(estPeak, std::fabs(v));
            if (estPeak > 2.0 * ctxPeak + 1e-9) {
                ++rep.eventsSkipped;
                rep.notes.push_back("abstained at sample " + std::to_string(e.start) + ": estimate exceeded 2x context peak");
                continue;
            }
            for (std::size_t i = 0; i < e.length; ++i) {
                const std::size_t n = e.start + i;
                const double corrected = x[n] + w * (g.estimate[i] - x[n]);
                y[n] = corrected;
            }
            rep.samplesEstimated += e.length;
            ++rep.eventsRepaired;
        }
    }
    shared = undoShared(whole, out, approved, w, order);
    const auto left = static_cast<std::uint64_t>(std::count(shared.begin(), shared.end(), static_cast<unsigned char>(1)));
    rep.eventsRepaired -= left;
    rep.eventsSkipped += left;
    for (std::size_t k = 0; k < shared.size(); ++k) { // a repair that was taken back is no win
        const auto won = shared[k] ? wonBy.find({approved[k].channel, approved[k].start}) : wonBy.end();
        if (won == wonBy.end()) continue;
        if (const auto m = rep.methodWins.find(won->second); --m->second == 0) rep.methodWins.erase(m);
        wonBy.erase(won);
    }
    if (left > 0) rep.notes.push_back(std::to_string(left) + " spot(s) left alone: both channels carry the same there, so it is the music");
    for (int c = 0; c < whole.channels(); ++c)
        for (std::size_t i = 0; i < whole.frames(); ++i) rep.samplesModified += out.channel(c)[i] != whole.channel(c)[i] ? 1u : 0u;
}

std::string DeclickEngine::serialize() const {
    std::ostringstream os;
    os << "# cw.declick 0.1.0\n";
    os << "bypassed=" << (bypassed_ ? 1 : 0) << '\n';
    os << params_.serialize();
    return os.str();
}

std::expected<void, std::string> DeclickEngine::deserialize(const std::string& state) {
    if (auto r = params_.deserialize(state); !r) return r;
    const auto pos = state.find("bypassed=");
    if (pos != std::string::npos) bypassed_ = state.compare(pos + 9, 1, "1") == 0;
    return {};
}

} // namespace cw::declick
