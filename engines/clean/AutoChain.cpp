#include "engines/clean/AutoChain.h"

#include "engines/clean/FixedLeak.h"
#include "engines/clean/HazeFloor.h"

#include "engines/clean/HatSibilance.h"
#include "engines/clean/ResonanceFit.h"
#include "engines/clean/Sparkle.h"
#include "engines/clean/SteadyTone.h"

#include "core/numerics/Parallel.h"
#include "core/numerics/Stft.h"
#include "engines/clean/CleanStages.h"
#include "engines/declick/DeclickEngine.h"

#include <algorithm>
#include <cctype>
#include <complex>
#include <utility>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <sstream>

namespace cw::clean {

namespace {
constexpr double kEps = 1e-20;

std::size_t fftSizeFor(double fs) {
    std::size_t n = 512;
    while (static_cast<double>(n) < 2048.0 * fs / 48000.0 * 0.75) n <<= 1;
    return n; // 2048 at 44.1/48 kHz, 4096 at 88.2/96 kHz
}

double pct(std::vector<double> v, double p) {
    if (v.empty()) return -400.0;
    const std::size_t i = std::min(v.size() - 1, static_cast<std::size_t>(p * static_cast<double>(v.size() - 1)));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(i), v.end());
    return v[i];
}

std::vector<double> mono(const AudioBuffer& a) {
    std::vector<double> m(a.frames(), 0.0);
    for (int c = 0; c < a.channels(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) m[i] += a.channel(c)[i] / static_cast<double>(a.channels());
    return m;
}

struct TfCache {
    std::size_t n = 0;
    std::vector<stft::Spectrogram> spec; // per channel
    Field mag;                          // channel-linked magnitude (mean of channels)
    Hpss hp;
    CloseLook close; // short windows, for S sounds beside a hat (stage 3)
};

TfCache buildCache(const AudioBuffer& in) {
    TfCache c;
    c.n = fftSizeFor(in.sampleRate());
    for (int ch = 0; ch < in.channels(); ++ch) c.spec.push_back(stft::analyze(in.channel(ch), in.sampleRate(), c.n, c.n / 4));
    const auto& s0 = c.spec[0];
    c.mag = Field(s0.frames, s0.bins, 0.0);
    par::forEach(s0.frames, [&](std::size_t f) {
        for (const auto& s : c.spec)
            for (std::size_t i = f * s0.bins; i < (f + 1) * s0.bins; ++i) c.mag.v[i] += std::abs(s.X[i]) / static_cast<double>(c.spec.size());
    });
    par::together({[&] { c.hp = computeHpss(c.mag); }, [&] { c.close = closeLook(in, c.n); }});
    return c;
}

// Stages 2-4 at per-stage strengths (str[0..2] = stages 2, 3, 4). Returns the combined gain and per-stage gains.
double hazeFloorCutDb(const ChainSettings& s, double stageStrength) {
    return s.hazeFloorMaxCutDb * std::clamp(stageStrength * s.hazeFloorRatio, 0.0, 1.0);
}

// Stage 3, line rule: in a song with hats the S sounds are looked for in what the hats leave (HatSibilance.h); in
// anything else (a vocal stem) the rule of CleanStages.h works on the sound as it is.
Field lineRuleGains(const Field& m, const Hpss& hp, const CloseLook& close, double fs, std::size_t n, double strength, const ChainSettings& s, StageStats* st,
                    std::vector<SibilantEvent>* sibilants) {
    HatSibilance hat;
    if (s.hatSibilance)
        hat = hatSibilance(m, hp, close, fs, n, std::clamp(strength * s.sibilanceLineRatio, 0.0, 1.0), s.sibilanceLineMaxCutDb);
    if (!hat.hats) {
        std::function<bool(const SibilantEvent&)> drumHit;
        if (s.sibilanceSparesDrums && close.fullMix)
            drumHit = [&](const SibilantEvent& e) {
                const double hop = static_cast<double>(n / 4) / fs; // from the middle of its first frame to that of its last
                const double from = (static_cast<double>(e.firstFrame) - 1.0) * hop, till = (static_cast<double>(e.endFrame) - 2.0) * hop;
                return strikesLikeADrum(close.band, static_cast<double>(close.hop) / fs, from, till);
            };
        return sibilanceGains(m, hp, fs, n, strength, s.sibilanceThresholdDb, st, s.sibilanceLineRatio, s.sibilanceLineMaxCutDb, s.sibilanceShaped,
                              0.0, 0.0, 0.0, s.sibilanceLineDb, sibilants, drumHit);
    }
    if (sibilants) *sibilants = hat.events;
    Field g = hat.gains.v.empty() ? Field(m.frames, m.bins, 1.0) : std::move(hat.gains);
    if (st) {
        *st = gainStats(g, fs, n, 4000.0, 13000.0);
        st->hatHits = hat.hits;
    }
    return g;
}

// Added 2026-12-25 from the owner's Sibilance_For_Fix.zip (made from c8ebdbf), code as it came.
// New stereo hypothesis. Infer a stable vocal pan from harmonic bins and
// a different pan from bright percussion. Use separation for the detector
// only. Synthesis still uses one real, bounded mask on both channels.
std::optional<Field> stereoSibilants(const TfCache& c,const Field& mag,double fs,
        const ChainSettings& s,double strength,StageStats& stats,
        std::vector<SibilantEvent>* events) {
    if (c.spec.size()!=2 || fs<=32000 || mag.frames<16 || !(s.sibilanceLineDb>0))
        return std::nullopt;
    const auto& l=c.spec[0];
    const auto& r=c.spec[1];
    const auto T=mag.frames, B=mag.bins;
    const auto bin=[&](double f){return std::min(B,static_cast<std::size_t>(std::ceil(f*double(c.n)/fs)));};
    const auto a=bin(4000), b=bin(13000), top=bin(16000);
    const auto v0=bin(150), v1=bin(600), v2=bin(3600);
    const auto low=bin(4500), high=bin(12000);
    const double dt=double(c.n/4)/fs;
    const auto mid=[&](std::size_t i){return 0.5*(l.X[i]+r.X[i]);};
    const auto side=[&](std::size_t i){return 0.5*(l.X[i]-r.X[i]);};
    // Standard mid/side coordinates. For a single amplitude-panned
    // source S/M is real. Reject bins with a large phase residual.
    auto direction=[&](std::size_t first,std::size_t last,bool tonal)->std::optional<double>{
        std::vector<double> hist(401);
        double all=0;
        for (std::size_t t=0; t<T; ++t) for (auto k=first; k<last; ++k) {
            const auto i=t*B+k;
            const auto m=mid(i);
            const double p=std::norm(m);
            if (p<kEps || (tonal && c.hp.H.v[i]<2.0*c.hp.P.v[i])) continue;
            all+=p;
            const auto z=side(i)*std::conj(m)/p;
            if (std::abs(z.imag())>0.05 || std::abs(z.real())>0.98) continue;
            hist[static_cast<std::size_t>(std::lround((z.real()+1.0)*200))]+=p;
        }
        if (all<kEps) return std::nullopt;
        const auto peak=static_cast<std::size_t>(std::max_element(hist.begin(),hist.end())-hist.begin());
        double sum=0, moment=0;
        for (auto j=peak>4?peak-4:0; j<std::min(peak+5,hist.size()); ++j) {
            sum+=hist[j]; moment+=hist[j]*(double(j)/200.0-1.0);
        }
        if (sum<0.35*all) return std::nullopt;
        return moment/sum;
    };
    const auto voice=direction(v1,v2,true), hat=direction(b,top,false);
    if (!voice || !hat || std::abs(*voice)>0.35 || std::abs(*voice-*hat)<0.12)
        return std::nullopt;
    double total=0.0, air=0.0;
    for (std::size_t i=0; i<mag.v.size(); ++i) {
        const double p=mag.v[i]*mag.v[i];
        total+=p;
        if (i%B>=b && i%B<top) air+=p;
    }
    if (!(air>1e-8*total)) return std::nullopt;
    const auto lead=[&](std::size_t i){return (side(i)-*hat*mid(i))/(*voice-*hat);};
    const auto layer=[&](std::size_t i){return mid(i)-lead(i);};
    std::vector<double> body(T), hiss(T), upper(T), harmonic(T), backing(T);
    for (std::size_t t=0; t<T; ++t) {
        for (auto k=v0; k<a; ++k) {
            const auto i=t*B+k;
            const double power=std::norm(mid(i));
            if (std::norm(side(i)-*voice*mid(i))<=0.0025*power &&
                c.hp.H.v[i]>1.5*c.hp.P.v[i]) body[t]+=power;
        }
        for (auto k=low; k<high; ++k) {
            const auto i=t*B+k;
            const double power=std::norm(lead(i));
            hiss[t]+=power;
            backing[t]+=std::norm(layer(i));
            if (c.hp.H.v[i]>2.0*c.hp.P.v[i]) harmonic[t]+=power;
        }
        for (auto k=b; k<top; ++k) upper[t]+=std::norm(lead(t*B+k));
    }
    const double loud=pct(body,0.95);
    if (!(loud>kEps)) return std::nullopt;
    double reference=0;
    std::size_t active=0;
    for (double p:body) if (p>0.01*loud) { reference+=p; ++active; }
    if (double(active)*dt<0.5) return std::nullopt;
    reference/=double(active);
    const double line=reference*std::pow(10.0,-s.sibilanceLineDb/10.0);
    const auto span=static_cast<std::size_t>(std::ceil(0.65/dt));
    const auto reach=static_cast<std::size_t>(std::ceil(0.25/dt));
    const double trigger=std::pow(10.0,s.sibilanceThresholdDb/10.0);
    std::vector<unsigned char> candidate(T);
    for (std::size_t t=0; t<T; ++t) {
        if (hiss[t]<0.08*line || harmonic[t]>=0.4*hiss[t]) continue;
        std::vector<double> window;
        for (auto j=t>span?t-span:0; j<std::min(t+span+1,T); ++j) window.push_back(hiss[j]);
        candidate[t]=hiss[t]>trigger*pct(window,0.5);
    }
    Field g(T,B,1.0);
    stats={};
    if (events) events->clear();
    // A pan match alone cannot say whether one S is intentional.
    // Require repeated strong events before enabling this stereo mode.
    std::size_t clearEvents=0;
    // Not in the zip: a shaker, a crash or a riser in the middle of the picture shares the singer's place. The shape in short
    // windows tells them from an S (HatSibilance.h). Frame f is centred on sample (f - 1) * n / 4.
    const auto close=apartFrom(c.close,*voice,*hat);
    const double tick=static_cast<double>(c.close.hop)/fs;
    const auto when=[&](std::size_t f){return (static_cast<double>(f)-1.0)*dt;};
    for (std::size_t start=0; start<T;) {
        if (!candidate[start]) {++start; continue;}
        auto end=start;
        while (end<T && candidate[end]) ++end;
        const auto first=start;
        start=end;
        const double duration=double(end-first)*dt;
        if (duration<0.05 || duration>0.40) continue;
        bool nearby=false;
        for (auto t=first>reach?first-reach:0; t<std::min(T,end+reach); ++t)
            if (body[t]>0.10*reference) nearby=true;
        if (!nearby) continue;
        double sum=0, moment=0, peak=0, topPower=0;
        for (auto t=first; t<end; ++t) {
            sum+=hiss[t]; peak=std::max(peak,hiss[t]); topPower+=upper[t];
            moment+=(double(t-first)+0.5)*hiss[t];
        }
        const double centre=moment/(sum*double(end-first));
        if (centre<0.38 || centre>0.70 || topPower*double(high-low)>0.10*sum*double(top-b)) continue;
        std::size_t plateau=0, clear=0;
        double level=0.0;
        for (auto t=first; t<end; ++t) {
            if (hiss[t]>=0.50*peak) {level+=hiss[t]; ++plateau;}
            if (hiss[t]>=0.25*peak && backing[t]<0.4*hiss[t]) ++clear;
        }
        if (double(plateau)*dt<0.030 || double(clear)*dt<0.020) continue;
        if (!shapedLikeAnS(close,tick,when(first),when(end-1))) continue;
        const double over=10.0*std::log10(level/(double(plateau)*line));
        // A weak excess can be direction or body-estimation error.
        // Require a 1.5 dB confidence margin in the stereo branch only.
        if (!(over>1.5)) continue;
        const double cut=std::clamp(strength*s.sibilanceLineRatio,0.0,1.0)
                         *std::min(s.sibilanceLineMaxCutDb,over);
        double deepest=0.0;
        for (auto t=first; t<end; ++t) {
            const double edge=std::min(1.0,dt*double(std::min(t-first+1,end-t))/0.014);
            for (auto k=a; k<b; ++k) {
                const auto i=t*B+k;
                const double p=std::norm(lead(i)), q=std::norm(layer(i));
                const double hz=l.binHz(k);
                const double taper=std::clamp((hz-4000)/500,0.0,1.0)*std::clamp((13000-hz)/1000,0.0,1.0);
                if (p<=kEps || q>4.0*p || c.hp.H.v[i]>3.0*c.hp.P.v[i]) continue;
                const double weight=p/(p+q+kEps);
                const double d=cut*taper*weight*edge;
                g.v[i]=std::pow(10.0,-d/20.0);
                deepest=std::max(deepest,d);
            }
        }
        if (over>=3.0 && deepest>0.0) ++clearEvents;
        if (events && deepest>0.0) events->push_back({first,end,over,deepest});
    }
    if (clearEvents<3) {
        if (events) events->clear();
        std::fill(g.v.begin(),g.v.end(),1.0);
        return g;
    }
    double sum=0.0;
    std::size_t affected=0;
    for (std::size_t t=0; t<T; ++t) {
        double largest=0;
        for (auto k=a; k<b; ++k) {
            const double d=-20.0*std::log10(g.at(t,k));
            largest=std::max(largest,d); sum+=d;
        }
        stats.maxCutDb=std::max(stats.maxCutDb,largest);
        affected+=largest>1.0;
    }
    stats.activeFraction=double(affected)/double(T);
    stats.meanCutDb=sum/double(T*(b-a));
    return g;
}

// Stage 3 with the line rule on. Where the hats of a mix stand apart from the singer left to right, stereoSibilants works on
// the singer's own part. What it does not take (an S in a break of the voice, a song with fewer than three clear ones) is
// looked for among the hats as in any other mix (HatSibilance.h); no S is turned down twice. Where the two cannot be told
// apart by their place (centred hats, a mono file, a vocal stem) lineRuleGains does it alone.
Field lineGains(const TfCache& c, const Field& m, double fs, double strength, const ChainSettings& s, StageStats* st, std::vector<SibilantEvent>* sibilants) {
    std::vector<SibilantEvent> events;
    StageStats stats;
    auto g = stereoSibilants(c, m, fs, s, strength, stats, &events);
    if (!g) return lineRuleGains(m, c.hp, c.close, fs, c.n, strength, s, st, sibilants);
    if (s.hatSibilance) {
        const auto hat = hatSibilance(m, c.hp, c.close, fs, c.n, std::clamp(strength * s.sibilanceLineRatio, 0.0, 1.0), s.sibilanceLineMaxCutDb);
        const std::size_t before = events.size();
        for (const auto& e : hat.events) {
            const auto taken = events.begin() + static_cast<std::ptrdiff_t>(before);
            if (std::any_of(events.begin(), taken, [&](const SibilantEvent& o) { return e.firstFrame < o.endFrame && o.firstFrame < e.endFrame; })) continue;
            for (std::size_t f = e.firstFrame; f < e.endFrame; ++f)
                for (std::size_t k = 0; k < m.bins; ++k) g->at(f, k) = hat.gains.at(f, k);
            events.push_back(e);
        }
        if (events.size() > before) {
            stats = gainStats(*g, fs, c.n, 4000.0, 13000.0);
            if (before == 0) stats.hatHits = hat.hits; // every one of them was found and judged by the hat finder
            std::sort(events.begin(), events.end(), [](const SibilantEvent& x, const SibilantEvent& y) { return x.firstFrame < y.firstFrame; });
        }
    }
    if (st) *st = stats;
    if (sibilants) *sibilants = std::move(events);
    return std::move(*g);
}

Field tfGains(const TfCache& c, double fs, const ChainSettings& s, const double str[3], StageStats st[3], Field* each = nullptr,
              std::vector<SibilantEvent>* sibilants = nullptr, const HazeFloor* haze = nullptr) {
    if (sibilants) sibilants->clear();
    Field total(c.mag.frames, c.mag.bins, 1.0);
    Field m = c.mag;
    for (int k = 0; k < 3; ++k) {
        if (!s.enableStage[k + 2] || str[k] <= 0.0) { st[k] = {}; if (each) each[k] = Field(c.mag.frames, c.mag.bins, 1.0); continue; }
        Field g = k == 0 ? shimmerHazeGains(m, c.hp, fs, c.n, str[k], &st[k], haze, haze ? hazeFloorCutDb(s, str[k]) : 0.0)
                : k == 1 ? (s.sibilanceLineDb > 0.0
                                ? lineGains(c, m, fs, str[k], s, &st[k], sibilants)
                                : sibilanceGains(m, c.hp, fs, c.n, str[k], s.sibilanceThresholdDb, &st[k], s.sibilanceRatio,
                                                 s.sibilanceMaxCutDb, s.sibilanceShaped, s.sibilanceSongLimitDb,
                                                 s.sibilancePhraseLimitDb, s.sibilanceBurstCreditDb))
                         : resonanceGains(m, fs, c.n, str[k], s.resonanceThresholdDb, &st[k]);
        for (std::size_t i = 0; i < m.v.size(); ++i) { m.v[i] *= g.v[i]; total.v[i] *= g.v[i]; }
        if (each) each[k] = std::move(g);
    }
    return total;
}

AudioBuffer applyGains(const TfCache& c, const AudioBuffer& in, const Field& g) {
    AudioBuffer out(in.channels(), in.frames(), in.sampleRate());
    par::forEach(static_cast<std::size_t>(in.channels()), [&](std::size_t ch) {
        stft::Spectrogram s = c.spec[ch];
        for (std::size_t i = 0; i < s.X.size(); ++i) s.X[i] *= g.v[i];
        out.channel(static_cast<int>(ch)) = stft::synthesize(s);
    });
    return out;
}

std::string lower(std::string t) {
    for (auto& ch : t) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return t;
}

const char* kStageNames[6] = {"", "Stem bleed removal", "Metallic shimmer & digital haze suppression", "Adaptive sibilance control (4.5-12 kHz)",
                              "Dynamic resonance suppression", "Conservative declick / declip"};

// Stages 2-5 on one buffer (stage 1 handled by the caller).
// Ledger stage ids/names for stages 2, 3, 4, 5a, 5b.
const char* kLedgerIds[5] = {"haze_shimmer", "sibilance", "resonance", "declick", "declip"};
const char* kLedgerNames[5] = {"Metallic shimmer & digital haze suppression", "Adaptive sibilance control", "Dynamic resonance suppression",
                               "Conservative declick", "Conservative declip"};

void ledgerAdd(residual::CorrectionLedger* L, ChainReport& r, int which, residual::Provenance p,
               std::vector<std::pair<std::string, double>> params, const AudioBuffer& before, const AudioBuffer& after) {
    if (!L) return;
    auto ok = L->addStage(kLedgerIds[which], kLedgerNames[which], which < 3 ? "cw.clean" : which == 3 ? "cw.declick" : "cw.clean.declip",
                          CW_VERSION, p, std::move(params), before, after);
    if (!ok) r.notes.push_back("CounterWave ledger: " + ok.error());
}

ChainReport runStages2to5(const AudioBuffer& input, const ChainSettings& s, AudioBuffer& out, bool stemsLoaded,
                          residual::CorrectionLedger* ledger) {
    if (ledger && !(ledger->current().sameShape(input) && [&] {
            for (int c = 0; c < input.channels(); ++c)
                if (ledger->current().channel(c) != input.channel(c)) return false;
            return true;
        }()))
        ledger = nullptr; // not built from this input: recording would be wrong, so it is skipped (noted below)
    ChainReport r;
    r.preset = s.presetName;
    r.requestedStrength = s.strength;
    r.masteringBypassed = s.masteringBypassed;
    StageReport s1{1, kStageNames[1], stemsLoaded ? "applied (see stem report)" : "skipped: no stems loaded", {}};
    r.stages.push_back(s1);

    const double fs = input.sampleRate();
    const double base = std::clamp(s.strength, 0.0, 1.0);
    // Stage 2, first part: metallic shimmer as single sparkles (Sparkle.h). Each one is fitted and subtracted; everything
    // after this works on what is left ('in').
    AudioBuffer unsparkled;
    if (s.sparkles && s.enableStage[2] && base > 0.0) {
        const double share = std::clamp(base * s.stageScale[0] * s.sparkleRatio, 0.0, 1.0);
        if (share > 0.0) {
            auto f = findSparkles(input);
            if (f.found) {
                unsparkled = input;
                removeSparkles(unsparkled, f.sparkles, share);
                r.shimmer = {f.sparkles.size(), f.sure, f.provenSec, f.levelDb, share, std::make_shared<const std::vector<Sparkle>>(std::move(f.sparkles))};
                char b[240];
                std::snprintf(b, sizeof b, "Stage 2: %zu sparkles (metallic shimmer, short pure tones above 4.5 kHz, %.0f dB under the song together) were fitted and subtracted.",
                              r.shimmer.count, -r.shimmer.levelDb);
                r.notes.push_back(b);
            }
        }
    }
    const bool sparklesTaken = r.shimmer.count > 0;
    const AudioBuffer& in = sparklesTaken ? unsparkled : input;
    AudioBuffer tfOut = in;
    double str[3];
    for (int k = 0; k < 3; ++k) str[k] = std::clamp(base * s.stageScale[k], 0.0, 1.0);
    StageStats st[3];
    const bool anyTf = s.enableStage[2] || s.enableStage[3] || s.enableStage[4];
    bool tfBypassed = !(anyTf && base > 0.0);
    Field finalEach[3];
    std::vector<SibilantEvent> sibilantEvents; // stage 3, "line" rule: what the last attempt turned down
    HazeFloor hazeFloor;                       // stage 2: a haze floor found in the gaps (found = false: none)
    std::optional<TfCache> keptCache;
    if (!tfBypassed) {
        keptCache.emplace(buildCache(in));
        const TfCache& cache = *keptCache;
        // Stage 2: a haze floor in the gaps of the song, found once on the input
        if (s.hazeFloor && s.enableStage[2] && str[0] > 0.0) hazeFloor = findHazeFloor(cache.mag, fs, cache.n);
        const DifferenceProbe probe(in);
        for (int step = 0;; ++step) {
            Field each[3];
            const Field g = tfGains(cache, fs, s, str, st, each, &sibilantEvents, hazeFloor.found ? &hazeFloor : nullptr);
            tfOut = applyGains(cache, in, g);
            auto chk = probe.check(tfOut, s.vocalBodyLimitDb, s.transientLimitDb);
            r.checks.push_back(chk);
            if (chk.pass) {
                if (ledger)
                    for (int k = 0; k < 3; ++k) finalEach[k] = std::move(each[k]);
                break;
            }
            if (step >= s.maxBackoffSteps) {
                tfOut = in;
                tfBypassed = true;
                r.notes.push_back("Difference check kept failing; stages 2-4 were bypassed so the audio passes through unchanged.");
                break;
            }
            // Attribute the failure: measure each stage alone and back off every stage that fails on its own.
            // If none fails alone (the failure is a combination), back off the stage with the worst margin.
            int worst = -1;
            double worstMargin = -1e9;
            bool anyAlone = false;
            PreservationResult alone[3];
            par::forEach(3, [&](std::size_t k) {
                if (str[k] > 0.0) alone[k] = probe.check(applyGains(cache, in, each[k]), s.vocalBodyLimitDb, s.transientLimitDb);
            });
            for (int k = 0; k < 3; ++k) {
                if (str[k] <= 0.0) continue;
                const auto& c1 = alone[k];
                const double margin = std::max(c1.vocalBodyDb - s.vocalBodyLimitDb, c1.transientDb - s.transientLimitDb);
                if (margin > worstMargin) { worstMargin = margin; worst = k; }
                if (!c1.pass) {
                    anyAlone = true;
                    str[k] *= s.backoffFactor;
                    if (str[k] < 0.05) str[k] = 0.0;
                    r.notes.push_back("Back-off: stage " + std::to_string(k + 2) + " lowered (its own DIFFERENCE carried vocal body or transients).");
                }
            }
            if (!anyAlone && worst >= 0) {
                str[worst] *= s.backoffFactor;
                if (str[worst] < 0.05) str[worst] = 0.0;
                r.notes.push_back("Back-off: stage " + std::to_string(worst + 2) + " lowered (combined DIFFERENCE too high).");
            }
            ++r.backoffSteps;
            if (str[0] <= 0.0 && str[1] <= 0.0 && str[2] <= 0.0) {
                tfOut = in;
                tfBypassed = true;
                r.notes.push_back("All of stages 2-4 backed off to zero; the audio passes through them unchanged.");
                break;
            }
        }
    }
    // Stage 2: the haze floor that was found, and how far the last attempt turned it down
    if (hazeFloor.found) {
        const bool used = !tfBypassed && s.enableStage[2] && str[0] > 0.0;
        r.haze = {true, hazeFloor.loHz, hazeFloor.hiHz, hazeFloor.levelDb, hazeFloor.openShare, used ? hazeFloorCutDb(s, str[0]) : 0.0, nullptr};
        if (used) r.haze.floor = std::make_shared<const HazeFloor>(hazeFloor);
        char b[260];
        if (used)
            std::snprintf(b, sizeof b, "Stage 2: a haze floor from %.1f to %.1f kHz, %.0f dB under the song, was found in the gaps (open %.0f%% of the time) and turned down by up to %.1f dB.",
                          hazeFloor.loHz / 1000.0, hazeFloor.hiHz / 1000.0, -hazeFloor.levelDb, 100.0 * hazeFloor.openShare, r.haze.maxCutDb);
        else
            std::snprintf(b, sizeof b, "Stage 2: a haze floor from %.1f to %.1f kHz, %.0f dB under the song, was found but not treated (the stage was backed off).",
                          hazeFloor.loHz / 1000.0, hazeFloor.hiHz / 1000.0, -hazeFloor.levelDb);
        r.notes.push_back(b);
    }
    // Stage 3, line rule: the sibilants the last attempt turned down, as stretches of the song (frame f covers
    // samples [f*hop - (n - hop), f*hop + hop)).
    if (!tfBypassed && keptCache && str[1] > 0.0) {
        const double hop = static_cast<double>(keptCache->n / 4), n = static_cast<double>(keptCache->n);
        for (const auto& e : sibilantEvents) {
            const double a = std::max(0.0, static_cast<double>(e.firstFrame) * hop - (n - hop));
            const double b = std::min(static_cast<double>(in.frames()), static_cast<double>(e.endFrame) * hop);
            if (b > a) r.sibilants.push_back({a / fs, b / fs, e.overLineDb, e.cutDb});
        }
        if (!r.sibilants.empty()) {
            double largest = 0.0;
            for (const auto& e : r.sibilants) largest = std::max(largest, e.cutDb);
            char b[200];
            if (st[1].hatHits > 0)
                std::snprintf(b, sizeof b, "Stage 3: %zu S sound(s) stood over the line (%.1f dB under the level of 500 Hz to 4 kHz) and were turned down, the loudest by %.1f dB; the hats keep their level.",
                              r.sibilants.size(), kHatSibilanceLineDb, largest);
            else
                std::snprintf(b, sizeof b, "Stage 3: %zu S sound(s) stood over the line (%.1f dB under the estimated body level) and were turned down, the loudest by %.1f dB.",
                              r.sibilants.size(), s.sibilanceLineDb, largest);
            r.notes.push_back(b);
        }
        if (st[1].drumHits > 0) {
            char b[240];
            std::snprintf(b, sizeof b, "Stage 3: %zu sound(s) as loud as a harsh S were left alone: in this full mix they go like a drum hit (short, and loudest at the start).",
                          st[1].drumHits);
            r.notes.push_back(b);
        }
        if (st[1].undecidedSibilants > 0) {
            char b[240];
            std::snprintf(b, sizeof b, "Stage 3: %zu S sound(s) stood over the line but were left alone: this file has nothing above 13 kHz, so an S cannot be told from a cymbal here.",
                          st[1].undecidedSibilants);
            r.notes.push_back(b);
        }
    }
    // Stage 4, second part: a fixed resonance that is on for the whole song (ResonanceFit.h). Found on the input,
    // undone on the result of the frame-by-frame stages with its exact inverse. The stage's own strength (before any
    // back-off: the back-off belongs to the frame-by-frame gains) sets how much of the measured boost is removed.
    AudioBuffer beforeStatic; // stages 2-4 without the fixed-resonance inverse and the steady-tone cut (ledger only)
    if (s.staticResonance && s.enableStage[4] && base > 0.0) {
        const double share = std::clamp(base * s.stageScale[2], 0.0, 1.0);
        std::vector<StaticResonance> cuts;
        if (share > 0.0)
            for (const auto& f : findStaticResonances(in)) {
                r.staticResonances.push_back({f.hz, f.q, f.peakDb, share * f.peakDb});
                StaticResonance c = f;
                c.peakDb = share * f.peakDb;
                cuts.push_back(c);
            }
        if (!cuts.empty()) {
            if (ledger) beforeStatic = tfOut;
            removeStaticResonances(tfOut, cuts);
            for (const auto& f : r.staticResonances) {
                char b[200];
                std::snprintf(b, sizeof b, "Fixed resonance at %.0f Hz (%.0f Hz wide, +%.1f dB, there for the whole song): turned down %.1f dB with its exact inverse.",
                              f.hz, f.q > 0.0 ? f.hz / f.q : 0.0, f.foundDb, f.cutDb);
                r.notes.push_back(b);
            }
        }
    }
    // Stage 4, third part: a steady whistle-like tone (SteadyTone.h). Found on the input, turned down on the result
    // so far, by the stage's own strength times its height above the spectrum around it.
    // Not on a stem: in a single stem a long, pure, loud line is far more likely to be the instrument itself.
    if (s.steadyTone && !stemsLoaded && s.enableStage[4] && base > 0.0) {
        const double share = std::clamp(base * s.stageScale[2], 0.0, 1.0);
        const auto tones = share > 0.0 ? findSteadyTones(in) : std::vector<SteadyTone>{};
        if (!tones.empty()) {
            if (ledger && beforeStatic.frames() == 0) beforeStatic = tfOut;
            removeSteadyTones(tfOut, tones, share);
            for (const auto& t : tones) {
                r.steadyTones.push_back({t.hz, t.loHz, t.hiHz, t.startSec, t.endSec, t.excessDb, share * t.excessDb});
                char b[220];
                std::snprintf(b, sizeof b, "Steady tone at %.0f Hz from %.1f s to %.1f s (%.0f dB above the sound around it): turned down %.0f dB.",
                              t.hz, t.startSec, t.endSec, t.excessDb, share * t.excessDb);
                r.notes.push_back(b);
            }
        }
    }
    const bool staticApplied = !r.staticResonances.empty() || !r.steadyTones.empty();
    const double staticShare = staticApplied ? std::clamp(base * s.stageScale[2], 0.0, 1.0) : 0.0;
    if (!ledger) keptCache.reset(); // free the spectrograms before stage 5, as before the ledger existed
    r.usedStrength = std::max({tfBypassed ? 0.0 : std::max({str[0], str[1], str[2]}), staticShare, r.shimmer.share});
    for (int k = 0; k < 3; ++k) r.stageStrength[k] = tfBypassed ? 0.0 : str[k];
    for (int k = 2; k <= 4; ++k) {
        StageReport sr{k, kStageNames[k], "", {}};
        if (!s.enableStage[k]) sr.status = "skipped: disabled";
        else if (tfBypassed) sr.status = s.strength <= 0.0 ? "bypassed: strength 0" : "bypassed: difference check";
        else if (str[k - 2] <= 0.0) sr.status = "bypassed: backed off to 0 by difference check";
        else {
            sr.status = "applied";
            sr.numbers = {{"strength", str[k - 2]}, {"mean_cut_db", st[k - 2].meanCutDb}, {"max_cut_db", st[k - 2].maxCutDb},
                          {"active_frame_fraction", st[k - 2].activeFraction}};
        }
        if (k == 2 && sparklesTaken) {
            // subtracted whatever happened to the frame-by-frame gains: say so, with the numbers
            if (sr.status != "applied") sr.status = "applied (sparkles only; frame-by-frame part " + sr.status + ")";
            sr.numbers.push_back({"sparkles_subtracted", static_cast<double>(r.shimmer.count)});
            sr.numbers.push_back({"sparkles_beyond_doubt", static_cast<double>(r.shimmer.sure)});
            sr.numbers.push_back({"sparkles_level_db_re_song", r.shimmer.levelDb});
            sr.numbers.push_back({"sparkles_share_subtracted", r.shimmer.share});
        }
        if (k == 2 && sr.status == "applied" && r.haze.found) {
            sr.numbers.push_back({"haze_floor_lo_hz", r.haze.loHz});
            sr.numbers.push_back({"haze_floor_hi_hz", r.haze.hiHz});
            sr.numbers.push_back({"haze_floor_level_db_re_song", r.haze.levelDb});
            sr.numbers.push_back({"haze_floor_open_share", r.haze.openShare});
            sr.numbers.push_back({"haze_floor_max_cut_db", r.haze.maxCutDb});
        }
        if (k == 3 && sr.status == "applied" && s.sibilanceLineDb > 0.0) {
            double largest = 0.0;
            for (const auto& e : r.sibilants) largest = std::max(largest, e.cutDb);
            sr.numbers.push_back({"line_db_under_body_level", st[1].hatHits > 0 ? kHatSibilanceLineDb : s.sibilanceLineDb});
            sr.numbers.push_back({"hat_hits_tracked", static_cast<double>(st[1].hatHits)});
            sr.numbers.push_back({"sibilants_over_the_line", static_cast<double>(r.sibilants.size())});
            sr.numbers.push_back({"sibilants_left_alone_no_top_end", static_cast<double>(st[1].undecidedSibilants)});
            sr.numbers.push_back({"drum_hits_left_alone", static_cast<double>(st[1].drumHits)});
            sr.numbers.push_back({"largest_sibilant_cut_db", largest});
        }
        if (k == 4 && staticApplied) {
            // these ran whatever happened to the frame-by-frame gains: say so, with their numbers
            sr.status = sr.status == "applied" ? "applied" : "applied (fixed resonance / steady tone only; frame-by-frame part " + sr.status + ")";
            sr.numbers.push_back({"fixed_resonances_removed", static_cast<double>(r.staticResonances.size())});
            sr.numbers.push_back({"steady_tones_removed", static_cast<double>(r.steadyTones.size())});
            for (std::size_t i = 0; i < r.steadyTones.size(); ++i) {
                const std::string n = "steady_tone_" + std::to_string(i + 1);
                sr.numbers.push_back({n + "_hz", r.steadyTones[i].hz});
                sr.numbers.push_back({n + "_start_s", r.steadyTones[i].startSec});
                sr.numbers.push_back({n + "_end_s", r.steadyTones[i].endSec});
                sr.numbers.push_back({n + "_found_db", r.steadyTones[i].foundDb});
                sr.numbers.push_back({n + "_cut_db", r.steadyTones[i].cutDb});
            }
            for (std::size_t i = 0; i < r.staticResonances.size(); ++i) {
                const std::string n = "fixed_resonance_" + std::to_string(i + 1);
                sr.numbers.push_back({n + "_hz", r.staticResonances[i].hz});
                sr.numbers.push_back({n + "_q", r.staticResonances[i].q});
                sr.numbers.push_back({n + "_found_db", r.staticResonances[i].foundDb});
                sr.numbers.push_back({n + "_cut_db", r.staticResonances[i].cutDb});
            }
        }
        r.stages.push_back(sr);
    }

    // Ledger for stages 2-4: the same gain fields multiplied in the same order as tfGains, applied one more
    // stage at a time; the last applied stage ends exactly on tfOut, so the bookkeeping matches the real output.
    if (ledger) {
        int lastApplied = -1;
        if (!tfBypassed)
            for (int k = 0; k < 3; ++k)
                if (s.enableStage[k + 2] && str[k] > 0.0) lastApplied = k;
        AudioBuffer prev = input;
        Field cum(1, 1, 1.0);
        if (keptCache) cum = Field(keptCache->mag.frames, keptCache->mag.bins, 1.0);
        const AudioBuffer& gainsOut = staticApplied ? beforeStatic : tfOut; // where the frame-by-frame stages end
        for (int k = 0; k < 3; ++k) {
            const bool applied = !tfBypassed && s.enableStage[k + 2] && str[k] > 0.0;
            const bool withStatic = k == 2 && staticApplied; // the fixed-resonance inverse and the steady-tone cut are booked under stage 4
            const bool withSparkles = k == 0 && sparklesTaken; // the sparkles are booked under stage 2
            std::vector<std::pair<std::string, double>> params{{"strength", tfBypassed ? 0.0 : str[k]}};
            if (withStatic) {
                params.push_back({"fixed_resonances_removed", static_cast<double>(r.staticResonances.size())});
                params.push_back({"steady_tones_removed", static_cast<double>(r.steadyTones.size())});
            }
            if (withSparkles) params.push_back({"sparkles_subtracted", static_cast<double>(r.shimmer.count)});
            if (!applied && !withStatic && !withSparkles) { ledgerAdd(ledger, r, k, residual::Provenance::Deterministic, params, prev, prev); continue; }
            AudioBuffer next = withSparkles ? in : prev;
            if (applied) {
                for (std::size_t i = 0; i < cum.v.size(); ++i) cum.v[i] *= finalEach[k].v[i];
                next = k == lastApplied ? gainsOut : applyGains(*keptCache, in, cum);
            }
            if (withStatic) next = tfOut; // = the fixed-resonance inverse and the steady-tone cut applied to gainsOut
            ledgerAdd(ledger, r, k, residual::Provenance::Deterministic, params, prev, next);
            prev = std::move(next);
        }
    }

    // Stage 5: conservative declick (clicks only; zc-ticks are report-only) + declip.
    out = tfOut;
    StageReport s5{5, kStageNames[5], "", {}};
    if (!s.enableStage[5]) {
        s5.status = "skipped: disabled";
    } else {
        declick::DeclickEngine eng;
        (void)eng.configure(fs, in.channels());
        // Detection runs at the engine's verified default sensitivity, so roll/burst protection and the Artifact
        // Genome see every event exactly as in the analysis report (a higher threshold would hide part of a drum roll
        // and leave its loudest hits looking like isolated clicks). Only clicks whose detector peak reaches the
        // preset's conservative threshold are then repaired.
        (void)eng.setParameter("strength", 100.0);
        eng.setBypassed(false);
        auto det = eng.detect(tfOut);
        const double repairK = std::clamp(s.declickK, 3.0, 40.0);
        DetectionResult approved = det;
        approved.events.clear();
        for (const auto& e : det.events)
            if (isRepairable(e) && e.peakScore >= repairK) approved.events.push_back(e);
        AudioBuffer dc;
        auto pr = eng.process(tfOut, approved, dc);
        if (pr) out = dc;
        ledgerAdd(ledger, r, 3, residual::Provenance::Statistical, {{"repair_threshold_k", repairK}}, tfOut, out);
        const AudioBuffer afterDeclick = ledger ? out : AudioBuffer{};
        std::size_t prot = 0, zc = 0;
        for (const auto& e : det.events) { prot += e.kind == "protected-transient"; zc += e.kind == "zc-tick"; }
        std::size_t clipRuns = 0, clipFixed = 0, clipSamples = 0;
        for (int ch = 0; ch < out.channels(); ++ch) {
            auto dr = declipRuns(out.channel(ch), static_cast<std::size_t>(0.002 * fs), 1.0);
            clipRuns += dr.runsFound; clipFixed += dr.runsRepaired; clipSamples += dr.samplesChanged;
        }
        ledgerAdd(ledger, r, 4, residual::Provenance::Statistical, {{"max_run_ms", 2.0}}, afterDeclick, out);
        s5.status = "applied";
        s5.numbers = {{"clicks_repaired", pr ? static_cast<double>(pr->eventsRepaired) : 0.0},
                      {"click_samples_changed", pr ? static_cast<double>(pr->samplesModified) : 0.0},
                      {"protected_transients_left_alone", static_cast<double>(prot)},
                      {"zc_ticks_reported_not_repaired", static_cast<double>(zc)},
                      {"clip_runs_found", static_cast<double>(clipRuns)},
                      {"clip_runs_repaired", static_cast<double>(clipFixed)},
                      {"clip_samples_changed", static_cast<double>(clipSamples)}};
    }
    if (!s.enableStage[5]) {
        ledgerAdd(ledger, r, 3, residual::Provenance::Statistical, {}, out, out);
        ledgerAdd(ledger, r, 4, residual::Provenance::Statistical, {}, out, out);
    }
    r.stages.push_back(s5);
    double pk = 0.0;
    for (int ch = 0; ch < out.channels(); ++ch)
        for (double v : out.channel(ch)) pk = std::max(pk, std::fabs(v));
    r.outputPeakDbfs = 20.0 * std::log10(pk + 1e-300);
    if (pk > 1.0) r.notes.push_back("Output peaks above 0 dBFS (declip restored clipped peaks). Save as 32-bit float to keep them.");
    r.notes.push_back("Mastering is bypassed (default). No limiter, EQ or loudness change was applied.");
    if (!r.checks.empty()) {
        const auto& f = r.checks.back();
        char b[256];
        std::snprintf(b, sizeof b, "Difference check: vocal body %.1f dB (limit %.0f), drum transients %.1f dB (limit %.0f) -> %s.", f.vocalBodyDb,
                      s.vocalBodyLimitDb, f.transientDb, s.transientLimitDb, f.pass ? "PASS" : "FAIL");
        r.notes.push_back(b);
    }
    return r;
}
} // namespace

ChainSettings presetSettings(Preset p) {
    ChainSettings s;
    if (p == Preset::GentleClean) {
        s.presetName = "Gentle Clean";
        s.strength = 0.6;
        s.stageScale[0] = 0.85; // haze/shimmer is the stage most likely to dull a full mix: a little lighter
        s.stageScale[1] = 1.0;
        s.stageScale[2] = 1.0;
        s.sibilanceThresholdDb = 6.0;
        s.sibilanceRatio = 0.5;     // v1.0.1 (was 1 x excess, max 12 dB, whole band)
        s.sibilanceMaxCutDb = 6.0;
        s.sibilanceShaped = true;
        s.sibilanceBurstCreditDb = 0.0; // v1.1.1: Gentle never turns a top-end band down past the limits
        s.sibilanceLineRatio = 1.0 / 0.6; // line rule: at the preset's strength a sibilant comes down to the line
        s.sibilanceLineMaxCutDb = 6.0;    // ... by at most 6 dB
        s.hazeFloorMaxCutDb = 10.0;           // a haze floor found in the gaps comes down by at most 10 dB ...
        s.hazeFloorRatio = 1.0 / (0.6 * 0.85); // ... at the preset's stage-2 strength
        s.sparkleRatio = 1.0 / (0.6 * 0.85);   // a sparkle that was found is subtracted in full at the preset's strength
        s.resonanceThresholdDb = 8.0;
        s.declickK = 12.0;
    } else {
        s.presetName = "Deep Clean";
        s.strength = 1.0;
        s.stageScale[0] = 1.0;
        s.stageScale[1] = 1.0;
        s.stageScale[2] = 1.0;
        s.sibilanceThresholdDb = 5.0; // v1.0.1 (was 4 dB)
        s.sibilanceRatio = 0.35;    // v1.0.1 (was 1 x excess, max 12 dB, whole band)
        s.sibilanceMaxCutDb = 5.0;
        s.sibilanceShaped = true;
        s.sibilanceBurstCreditDb = 2.0; // v1.1.1: Deep may go further on a song that really is full of harsh "s" sounds
        s.sibilanceLineRatio = 1.0;     // line rule: down to the line
        s.sibilanceLineMaxCutDb = 12.0; // ... by at most 12 dB
        s.hazeFloorMaxCutDb = 12.0;     // a haze floor found in the gaps comes down by at most 12 dB
        s.hazeFloorRatio = 1.0;
        s.sparkleRatio = 1.0;
        s.resonanceThresholdDb = 7.0;
        s.declickK = 10.0;
    }
    return s;
}

std::expected<Preset, std::string> parsePreset(const std::string& name) {
    const auto t = lower(name);
    if (t == "gentle" || t == "gentle clean" || t == "gentle-clean") return Preset::GentleClean;
    if (t == "deep" || t == "deep clean" || t == "deep-clean") return Preset::DeepClean;
    return std::unexpected("unknown preset '" + name + "' (use gentle or deep)");
}

DifferenceProbe::DifferenceProbe(const AudioBuffer& in) : sampleRate_(in.sampleRate()) {
    in_ = mono(in);
    n_ = fftSizeFor(sampleRate_);
    const auto A = stft::analyze(in_, sampleRate_, n_, n_ / 4);
    frames_ = A.frames;
    bins_ = A.bins;
    v0_ = static_cast<std::size_t>(150.0 * static_cast<double>(n_) / sampleRate_);
    v1_ = static_cast<std::size_t>(2000.0 * static_cast<double>(n_) / sampleRate_);
    Field mag(A.frames, A.bins, 0.0);
    for (std::size_t i = 0; i < mag.v.size(); ++i) mag.v[i] = std::abs(A.X[i]);
    const Hpss hp = computeHpss(mag);
    // Percussive (drum transient) bins: percussive estimate at least twice the harmonic estimate, and the bin itself
    // at least 4x (12 dB) above its own steady level (time median), so steady noise/haze bins never count.
    perc_.assign(mag.v.size(), 0);
    for (std::size_t i = 0; i < mag.v.size(); ++i) perc_[i] = hp.P.v[i] >= 2.0 * hp.H.v[i] && mag.v[i] >= 4.0 * hp.H.v[i] && mag.v[i] > 0.0;
    vocalIn_.assign(frames_, 0.0);
    percIn_.assign(frames_, 0.0);
    for (std::size_t f = 0; f < frames_; ++f)
        for (std::size_t k = 0; k < bins_; ++k) {
            const double p = std::norm(A.at(f, k));
            if (k >= v0_ && k < v1_) vocalIn_[f] += p;
            if (perc_[f * bins_ + k]) percIn_[f] += p;
        }
    // Hit frames: percussive energy at least 4x (6 dB) the median of the surrounding +-8 frames, so steady noise
    // that happens to look percussive in a few bins does not count as a drum transient.
    double maxP = 0.0;
    for (double v : percIn_) maxP = std::max(maxP, v);
    hit_.assign(frames_, 0);
    std::vector<double> nb;
    for (std::size_t f = 0; f < frames_; ++f) {
        if (!(percIn_[f] > maxP * 1e-4)) continue;
        nb.clear();
        for (std::size_t g = f >= 8 ? f - 8 : 0; g < std::min(frames_, f + 9); ++g)
            if (g + 1 < f || g > f + 1) nb.push_back(percIn_[g]);
        if (percIn_[f] >= 4.0 * pct(nb, 0.5)) hit_[f] = 1;
    }
    // Onset strength of each hit: positive spectral flux over the percussive bins. A drum hit is broadband: at least
    // 20% of its onset strength lies below 4 kHz. Narrow high-only onsets (a sibilant, a metallic sparkle, which are
    // exactly what stages 2-3 remove) are not counted as drum transients.
    fluxIn_.assign(frames_, 0.0);
    const std::size_t k4 = static_cast<std::size_t>(4000.0 * static_cast<double>(n_) / sampleRate_);
    for (std::size_t f = 1; f < frames_; ++f) {
        if (!hit_[f]) continue;
        double lo = 0.0, all = 0.0;
        for (std::size_t k = 0; k < bins_; ++k)
            if (perc_[f * bins_ + k]) {
                const double v = std::max(0.0, mag.at(f, k) - mag.at(f - 1, k));
                all += v;
                if (k < k4) lo += v;
            }
        if (all > 0.0 && lo >= 0.2 * all) fluxIn_[f] = all;
        else hit_[f] = 0;
    }
}

PreservationResult DifferenceProbe::check(const AudioBuffer& out, double vocalLimitDb, double transientLimitDb) const {
    PreservationResult r;
    auto d = mono(out);
    for (std::size_t i = 0; i < d.size(); ++i) d[i] = in_[i] - d[i];
    stft::Spectrogram D, O;
    par::together({[&] { D = stft::analyze(d, sampleRate_, n_, n_ / 4); }, [&] { O = stft::analyze(mono(out), sampleRate_, n_, n_ / 4); }});
    double maxV = 0.0;
    for (std::size_t f = 0; f < frames_; ++f) maxV = std::max(maxV, vocalIn_[f]);
    std::vector<double> vr, pr;
    std::vector<std::optional<double>> vocal(frames_), hits(frames_); // per frame, gathered in order below
    par::forEach(frames_, [&](std::size_t f) {
        if (vocalIn_[f] > maxV * 1e-5) {
            double dv = 0.0;
            for (std::size_t k = 0; k < bins_; ++k)
                if (k >= v0_ && k < v1_) dv += std::norm(D.at(f, k));
            vocal[f] = 10.0 * std::log10((dv + kEps) / (vocalIn_[f] + kEps));
        }
        if (hit_[f] && f > 0 && fluxIn_[f] > 0.0) {
            double fo = 0.0;
            for (std::size_t k = 0; k < bins_; ++k)
                if (perc_[f * bins_ + k]) fo += std::max(0.0, std::abs(O.at(f, k)) - std::abs(O.at(f - 1, k)));
            const double lost = std::max(0.0, 1.0 - fo / fluxIn_[f]);
            hits[f] = 10.0 * std::log10(lost + 1e-12);
        }
    });
    for (std::size_t f = 0; f < frames_; ++f) {
        if (vocal[f]) vr.push_back(*vocal[f]);
        if (hits[f]) { pr.push_back(*hits[f]); ++r.onsetFrames; }
    }
    r.vocalBodyDb = pct(vr, 0.95);
    r.transientDb = pct(pr, 0.95);
    r.pass = r.vocalBodyDb <= vocalLimitDb && r.transientDb <= transientLimitDb;
    return r;
}

PreservationResult checkDifference(const AudioBuffer& in, const AudioBuffer& out, double vocalLimitDb, double transientLimitDb) {
    return DifferenceProbe(in).check(out, vocalLimitDb, transientLimitDb);
}

std::expected<ChainReport, std::string> runAutoChain(const AudioBuffer& inRaw, const ChainSettings& s, AudioBuffer& out,
                                                     residual::CorrectionLedger* ledger) {
    const FiniteInput finite(inRaw);
    const AudioBuffer& in = finite.get();
    if (in.channels() < 1) return std::unexpected("audio has no channels");
    if (in.frames() < 4096) {
        // v1.3.1: too short to analyse (under ~0.1 s): returned unchanged instead of failing, so a short file or
        // a short region never stops a batch (harness Gate 3). Nothing is guessed.
        out = in;
        ChainReport r;
        r.preset = s.presetName;
        for (int k = 1; k <= 5; ++k) r.stages.push_back({k, kStageNames[k], "skipped: audio too short to analyse (under 4096 frames)", {}});
        r.notes.push_back("Audio under 4096 frames: too short to analyse, output is bit-identical to the input.");
        for (int k = 0; k < 5; ++k)
            ledgerAdd(ledger, r, k, k < 3 ? residual::Provenance::Deterministic : residual::Provenance::Statistical, {}, in, in);
        return r;
    }
    if (!(in.sampleRate() >= 22050.0)) return std::unexpected("sample rate below 22.05 kHz is not supported by the auto-chain");
    if (s.strength <= 0.0) { // exact bypass
        out = in;
        ChainReport r;
        r.preset = s.presetName;
        for (int k = 1; k <= 5; ++k) r.stages.push_back({k, kStageNames[k], "bypassed: strength 0", {}});
        r.notes.push_back("Strength 0: output is bit-identical to the input.");
        for (int k = 0; k < 5; ++k)
            ledgerAdd(ledger, r, k, k < 3 ? residual::Provenance::Deterministic : residual::Provenance::Statistical, {}, in, in);
        return r;
    }
    return runStages2to5(in, s, out, false, ledger);
}

ChainReport runCleanupStages(const AudioBuffer& inRaw, const ChainSettings& s, AudioBuffer& out, bool stemsLoaded,
                             residual::CorrectionLedger* ledger) {
    const FiniteInput finite(inRaw);
    return runStages2to5(finite.get(), s, out, stemsLoaded, ledger);
}

std::expected<std::vector<std::vector<double>>, std::string> applyStemBleed(std::vector<AudioBuffer>& stems, const std::vector<bool>& use,
                                                                            const ChainSettings& s) {
    if (stems.empty()) return std::unexpected("no stems");
    if (use.size() != stems.size()) return std::unexpected("one use flag per stem is required");
    for (const auto& st : stems)
        if (!st.sameShape(stems[0]) || st.sampleRate() != stems[0].sampleRate())
            return std::unexpected("all stems must have the same length, channel count and sample rate");
    const std::size_t S = stems.size();
    std::vector<std::vector<double>> bleedDb(S);
    std::size_t active = 0;
    for (bool u : use) active += u ? 1 : 0;
    if (!s.enableStage[1] || active < 2 || !(s.strength > 0.0)) return bleedDb;
    const double fs = stems[0].sampleRate();
    const std::size_t n = fftSizeFor(fs);
    const double strength = std::clamp(s.strength, 0.0, 1.0);
    for (int ch = 0; ch < stems[0].channels(); ++ch) {
        FixedLeaks leaks;
        if (s.fixedLeak) {
            std::vector<const std::vector<double>*> x;
            for (const auto& st : stems) x.push_back(&st.channel(ch));
            leaks = findFixedLeaks(x, use, fs, n);
            // Every leak is made from the source stem as it came in, so work them all out before any stem changes.
            std::vector<std::vector<double>> take(S);
            for (std::size_t i = 0; i < leaks.into.size(); ++i)
                for (const auto& l : leaks.into[i]) {
                    auto y = leakSignal(stems[l.from].channel(ch), l, leaks.edges, fs, n);
                    if (take[i].empty()) take[i] = std::move(y);
                    else
                        for (std::size_t k = 0; k < y.size(); ++k) take[i][k] += y[k];
                }
            for (std::size_t i = 0; i < S; ++i)
                for (std::size_t k = 0; k < take[i].size(); ++k) stems[i].channel(ch)[k] -= strength * take[i][k];
        }
        // Single-precision magnitudes of every active stem (about 4 bytes x 2 per sample per stem); spectra are
        // recomputed per stem when the gain is applied, so only one complex spectrogram exists at a time.
        std::vector<FieldF> mags(S);
        for (std::size_t i = 0; i < S; ++i) {
            if (!use[i]) continue;
            const auto sp = stft::analyze(stems[i].channel(ch), fs, n, n / 4);
            FieldF m(sp.frames, sp.bins, 0.0f);
            for (std::size_t k = 0; k < m.v.size(); ++k) m.v[k] = static_cast<float>(std::abs(sp.X[k]));
            mags[i] = std::move(m);
        }
        std::vector<double> est;
        for (std::size_t i = 0; i < S; ++i) {
            if (!use[i]) continue;
            Field g = stemBleedGainFor(i, mags, use, fs, n, strength, &est);
            if (ch == 0) {
                bleedDb[i] = est;
                if (s.fixedLeak)
                    for (const auto& l : leaks.into[i]) bleedDb[i][l.from] = std::max(bleedDb[i][l.from], l.worstDb);
            }
            auto sp = stft::analyze(stems[i].channel(ch), fs, n, n / 4);
            for (std::size_t k = 0; k < sp.X.size(); ++k) sp.X[k] *= g.v[k];
            stems[i].channel(ch) = stft::synthesize(sp);
        }
    }
    return bleedDb;
}

std::expected<std::vector<ChainReport>, std::string> runAutoChainStems(const std::vector<AudioBuffer>& stems, const ChainSettings& s,
                                                                       std::vector<AudioBuffer>& out) {
    if (stems.empty()) return std::unexpected("no stems");
    std::vector<AudioBuffer> stage1 = stems;
    auto bleed = applyStemBleed(stage1, std::vector<bool>(stems.size(), true), s);
    if (!bleed) return std::unexpected(bleed.error());
    const auto& bleedDb = *bleed;
    std::vector<ChainReport> reps;
    out.clear();
    for (std::size_t i = 0; i < stems.size(); ++i) {
        AudioBuffer o;
        auto r = runStages2to5(stage1[i], s, o, true, nullptr);
        if (!bleedDb[i].empty())
            for (std::size_t j = 0; j < bleedDb[i].size(); ++j)
                if (j != i) r.stages[0].numbers.push_back({"estimated_bleed_from_stem_" + std::to_string(j + 1) + "_db", bleedDb[i][j]});
        if (stems.size() < 2) r.stages[0].status = "skipped: only one stem";
        out.push_back(std::move(o));
        reps.push_back(std::move(r));
    }
    return reps;
}

std::string toJson(const ChainReport& r) {
    std::ostringstream o;
    o.precision(8);
    auto esc = [](const std::string& t) {
        std::string u;
        for (char ch : t) { if (ch == '"' || ch == '\\') u.push_back('\\'); u.push_back(ch); }
        return u;
    };
    o << "{\n  \"preset\": \"" << esc(r.preset) << "\",\n  \"requested_strength\": " << r.requestedStrength << ",\n  \"used_strength\": "
      << r.usedStrength << ",\n  \"stage_strengths\": [" << r.stageStrength[0] << ", " << r.stageStrength[1] << ", " << r.stageStrength[2]
      << "],\n  \"backoff_steps\": " << r.backoffSteps << ",\n  \"mastering_bypassed\": " << (r.masteringBypassed ? "true" : "false")
      << ",\n  \"output_peak_dbfs\": " << r.outputPeakDbfs << ",\n  \"difference_checks\": [";
    for (std::size_t i = 0; i < r.checks.size(); ++i) {
        const auto& c = r.checks[i];
        o << (i ? ", " : "") << "{\"vocal_body_db\": " << c.vocalBodyDb << ", \"transient_db\": " << c.transientDb << ", \"onset_frames\": " << c.onsetFrames
          << ", \"pass\": " << (c.pass ? "true" : "false") << "}";
    }
    o << "],\n  \"stages\": [";
    for (std::size_t i = 0; i < r.stages.size(); ++i) {
        const auto& s = r.stages[i];
        o << (i ? ",\n    " : "\n    ") << "{\"stage\": " << s.index << ", \"name\": \"" << esc(s.name) << "\", \"status\": \"" << esc(s.status) << "\"";
        for (const auto& [k, v] : s.numbers) o << ", \"" << esc(k) << "\": " << v;
        o << "}";
    }
    o << "\n  ],\n  \"notes\": [";
    for (std::size_t i = 0; i < r.notes.size(); ++i) o << (i ? ",\n    " : "\n    ") << "\"" << esc(r.notes[i]) << "\"";
    o << "\n  ]\n}\n";
    return o.str();
}

std::string toPlainText(const ChainReport& r) {
    std::ostringstream o;
    char b[256];
    o << "HEM CONTINUUM AUTO-CHAIN: " << r.preset << "\n";
    std::snprintf(b, sizeof b, "  Strength: requested %.0f%%; after %d automatic back-off step%s: stage 2 %.0f%%, stage 3 %.0f%%, stage 4 %.0f%%\n",
                  100.0 * r.requestedStrength, r.backoffSteps, r.backoffSteps == 1 ? "" : "s", 100.0 * r.stageStrength[0],
                  100.0 * r.stageStrength[1], 100.0 * r.stageStrength[2]);
    o << b;
    for (const auto& s : r.stages) {
        o << "  [" << s.index << "] " << s.name << ": " << s.status;
        for (const auto& [k, v] : s.numbers) {
            std::snprintf(b, sizeof b, "  %s=%.2f", k.c_str(), v);
            o << b;
        }
        o << "\n";
    }
    o << "  Mastering: " << (r.masteringBypassed ? "bypassed" : "ON") << "\n";
    for (const auto& n : r.notes) o << "  " << n << "\n";
    return o.str();
}

} // namespace cw::clean
