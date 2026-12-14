#include "core/listening/ListeningTest.h"

#include "core/budget/CorrectionBudget.h"
#include "core/lab/SpectralDefects.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <sstream>

namespace cw::listening {

namespace {

std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
        else o += c;
    }
    return o;
}

std::string num(double v, int prec = 3) {
    if (!std::isfinite(v)) return "null";
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", prec, v);
    return b;
}

// std::mt19937_64 is fully specified by the standard, so the hidden assignments are the same on every compiler.
// The distributions are not, so draws are made here.
std::size_t draw(std::mt19937_64& g, std::size_t n) { return static_cast<std::size_t>(g() % n); }

template <class T>
void shuffle(std::vector<T>& v, std::mt19937_64& g) {
    for (std::size_t i = v.size(); i > 1; --i) std::swap(v[i - 1], v[draw(g, i)]);
}

// two-sided 95% Student t quantile for df degrees of freedom
double t975(int df) {
    static const double tab[] = {0, 12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228, 2.201, 2.179, 2.160, 2.145, 2.131,
                                 2.120, 2.110, 2.101, 2.093, 2.086, 2.080, 2.074, 2.069, 2.064, 2.060, 2.056, 2.052, 2.048, 2.045, 2.042};
    if (df <= 0) return 0.0;
    if (df <= 30) return tab[df];
    return 1.96 + 2.4 / df; // within 0.003 of the exact value above 30
}

AudioBuffer joinExcerpts(const AudioBuffer& x, const std::vector<Excerpt>& ex) {
    std::size_t total = 0;
    const double fs = x.sampleRate();
    std::vector<std::pair<std::size_t, std::size_t>> spans;
    for (const auto& e : ex) {
        const auto a = static_cast<std::size_t>(std::clamp(e.start, 0.0, x.durationSeconds()) * fs);
        const auto b = static_cast<std::size_t>(std::clamp(e.end, 0.0, x.durationSeconds()) * fs);
        if (b > a) { spans.emplace_back(a, std::min(b, x.frames())); total += std::min(b, x.frames()) - a; }
    }
    AudioBuffer o(x.channels(), total, fs);
    std::size_t at = 0;
    for (const auto& [a, b] : spans) {
        for (int c = 0; c < x.channels(); ++c) std::copy(x.channel(c).begin() + static_cast<std::ptrdiff_t>(a), x.channel(c).begin() + static_cast<std::ptrdiff_t>(b),
                                                         o.channel(c).begin() + static_cast<std::ptrdiff_t>(at));
        at += b - a;
    }
    return o;
}

} // namespace

const char* toString(Kind k) noexcept {
    switch (k) {
    case Kind::Abx: return "ABX";
    case Kind::Preference: return "preference";
    case Kind::Mushra: return "MUSHRA";
    }
    return "";
}

double binomialTailP(int k, int n) {
    if (n <= 0 || k <= 0) return 1.0;
    if (k > n) return 0.0;
    // sum_{i=k}^{n} C(n,i) / 2^n, in logs for large n
    double p = 0.0;
    for (int i = k; i <= n; ++i) {
        const double lc = std::lgamma(n + 1.0) - std::lgamma(i + 1.0) - std::lgamma(n - i + 1.0);
        p += std::exp(lc - n * std::log(2.0));
    }
    return std::min(1.0, p);
}

std::vector<double> levelMatchGainsDb(const std::vector<const AudioBuffer*>& stimuli, const std::vector<Excerpt>& excerpts) {
    std::vector<double> g(stimuli.size(), 0.0);
    if (stimuli.empty() || !stimuli[0]) return g;
    auto loud = [&](const AudioBuffer* x) {
        if (!x || x->frames() == 0) return -70.0;
        return budget::integratedLoudness(excerpts.empty() ? *x : joinExcerpts(*x, excerpts));
    };
    const double ref = loud(stimuli[0]);
    if (ref <= -69.0) return g;
    for (std::size_t i = 1; i < stimuli.size(); ++i) {
        const double l = loud(stimuli[i]);
        g[i] = l <= -69.0 ? 0.0 : ref - l;
    }
    return g;
}

AudioBuffer makeAnchor(const AudioBuffer& reference, double cutoffHz) { return lab::applyLowpass(reference, cutoffHz); }

std::vector<Excerpt> autoExcerpts(double songSeconds, int count, double len) {
    std::vector<Excerpt> v;
    if (songSeconds <= 0.0 || count <= 0 || len <= 0.0) return v;
    if (songSeconds <= len) return {{0.0, songSeconds}};
    const double a = 0.05 * songSeconds, b = std::max(a, 0.95 * songSeconds - len);
    for (int k = 0; k < count; ++k) {
        const double s = count == 1 ? 0.5 * (a + b) : a + (b - a) * k / (count - 1);
        v.push_back({s, std::min(songSeconds, s + len)});
    }
    return v;
}

std::expected<Session, std::string> Session::create(const Config& cfg) {
    const auto n = cfg.stimuli.size();
    if (cfg.kind == Kind::Abx || cfg.kind == Kind::Preference) {
        if (n != 2) return std::unexpected(std::string(toString(cfg.kind)) + " needs exactly 2 stimuli");
    } else {
        if (n < 3 || n > 12) return std::unexpected("MUSHRA needs 3-12 stimuli (reference, anchor, candidates)");
        if (std::count_if(cfg.stimuli.begin(), cfg.stimuli.end(), [](const Stimulus& s) { return s.reference; }) != 1)
            return std::unexpected("MUSHRA needs exactly one reference");
    }
    if (cfg.excerpts.empty()) return std::unexpected("no excerpts");
    for (const auto& e : cfg.excerpts)
        if (!(e.end > e.start && e.start >= 0.0)) return std::unexpected("bad excerpt");
    if (cfg.repeats < 1 || cfg.repeats > 50) return std::unexpected("repeats must be 1-50");
    for (const auto& s : cfg.stimuli)
        if (s.id.empty()) return std::unexpected("every stimulus needs an id");
    Session s;
    s.cfg_ = cfg;
    std::mt19937_64 g(cfg.seed);
    for (int e = 0; e < static_cast<int>(cfg.excerpts.size()); ++e)
        for (int r = 0; r < cfg.repeats; ++r) {
            Trial t;
            t.excerpt = e;
            t.order.resize(n);
            for (std::size_t i = 0; i < n; ++i) t.order[i] = static_cast<int>(i);
            shuffle(t.order, g);
            if (cfg.kind == Kind::Abx) t.x = static_cast<int>(draw(g, 2));
            s.trials_.push_back(std::move(t));
        }
    shuffle(s.trials_, g); // randomized presentation order across excerpts
    for (int i = 0; i < static_cast<int>(s.trials_.size()); ++i) s.trials_[static_cast<std::size_t>(i)].index = i;
    return s;
}

std::vector<std::string> Session::buttons() const {
    if (finished()) return {};
    switch (cfg_.kind) {
    case Kind::Abx: return {"A", "B", "X"};
    case Kind::Preference: return {"1", "2"};
    case Kind::Mushra: {
        std::vector<std::string> b{"REF"};
        for (std::size_t i = 0; i < cfg_.stimuli.size(); ++i) b.push_back(std::to_string(i));
        return b;
    }
    }
    return {};
}

std::expected<int, std::string> Session::stimulusFor(const std::string& button) const {
    if (finished()) return std::unexpected("the test is finished");
    const Trial& t = trials_[static_cast<std::size_t>(current_)];
    switch (cfg_.kind) {
    case Kind::Abx:
        if (button == "A") return t.order[0];
        if (button == "B") return t.order[1];
        if (button == "X") return t.x;
        break;
    case Kind::Preference:
        if (button == "1") return t.order[0];
        if (button == "2") return t.order[1];
        break;
    case Kind::Mushra: {
        if (button == "REF")
            for (std::size_t i = 0; i < cfg_.stimuli.size(); ++i)
                if (cfg_.stimuli[i].reference) return static_cast<int>(i);
        try {
            std::size_t used = 0;
            const int k = std::stoi(button, &used);
            if (used == button.size() && k >= 0 && k < static_cast<int>(t.order.size())) return t.order[static_cast<std::size_t>(k)];
        } catch (...) {
        }
        break;
    }
    }
    return std::unexpected("no such button: " + button);
}

std::expected<void, std::string> Session::answerAbx(int choice, const std::string& note, double seconds) {
    if (cfg_.kind != Kind::Abx) return std::unexpected("not an ABX test");
    if (finished()) return std::unexpected("the test is finished");
    if (choice != 0 && choice != 1) return std::unexpected("answer A or B");
    Trial& t = trials_[static_cast<std::size_t>(current_++)];
    t.answered = true;
    t.choice = choice;
    t.note = note;
    t.seconds = seconds;
    return {};
}

std::expected<void, std::string> Session::answerPreference(int choice, const std::string& note, double seconds) {
    if (cfg_.kind != Kind::Preference) return std::unexpected("not a preference test");
    if (finished()) return std::unexpected("the test is finished");
    if (choice < 0 || choice > 2) return std::unexpected("answer 1, 2 or no difference");
    Trial& t = trials_[static_cast<std::size_t>(current_++)];
    t.answered = true;
    t.choice = choice;
    t.note = note;
    t.seconds = seconds;
    return {};
}

std::expected<void, std::string> Session::answerMushra(const std::vector<double>& scores, const std::string& note, double seconds) {
    if (cfg_.kind != Kind::Mushra) return std::unexpected("not a MUSHRA test");
    if (finished()) return std::unexpected("the test is finished");
    if (scores.size() != cfg_.stimuli.size()) return std::unexpected("rate every slider");
    for (double v : scores)
        if (!(v >= 0.0 && v <= 100.0)) return std::unexpected("ratings are 0-100");
    Trial& t = trials_[static_cast<std::size_t>(current_++)];
    t.answered = true;
    t.scores = scores;
    t.note = note;
    t.seconds = seconds;
    return {};
}

Results Session::results() const {
    Results r;
    r.kind = cfg_.kind;
    r.trials = static_cast<int>(trials_.size());
    for (const auto& t : trials_) r.answered += t.answered;
    r.complete = finished();
    const auto& st = cfg_.stimuli;
    if (cfg_.kind == Kind::Abx) {
        for (const auto& t : trials_)
            if (t.answered && t.order[static_cast<std::size_t>(t.choice)] == t.x) ++r.abxCorrect;
        r.abxPValue = binomialTailP(r.abxCorrect, r.answered);
        char b[256];
        std::snprintf(b, sizeof b, "%d of %d ABX answers correct (guessing would give about half); chance of doing this well by guessing p = %.3f.",
                      r.abxCorrect, r.answered, r.abxPValue);
        r.findings.push_back(b);
        r.findings.push_back(r.answered == 0 ? "No answers yet."
                             : r.abxPValue < 0.05 ? "The listener reliably heard a difference between " + st[0].id + " and " + st[1].id + "."
                                                  : "No reliable audible difference was shown between " + st[0].id + " and " + st[1].id +
                                                        " (this does not prove there is none: more trials give a stronger test).");
    } else if (cfg_.kind == Kind::Preference) {
        for (const auto& s : st) r.preferred[s.id] = 0;
        for (const auto& t : trials_) {
            if (!t.answered) continue;
            if (t.choice == 2) ++r.noDifference;
            else ++r.preferred[st[static_cast<std::size_t>(t.order[static_cast<std::size_t>(t.choice)])].id];
        }
        const int a = r.preferred[st[0].id], b = r.preferred[st[1].id];
        r.preferencePValue = std::min(1.0, 2.0 * binomialTailP(std::max(a, b), a + b));
        char buf[256];
        std::snprintf(buf, sizeof buf, "Preferred %s %d times, %s %d times, no difference %d times; sign test p = %.3f.", st[0].id.c_str(), a, st[1].id.c_str(), b,
                      r.noDifference, r.preferencePValue);
        r.findings.push_back(buf);
        if (a + b > 0 && r.preferencePValue < 0.05) r.findings.push_back("Reliable preference for " + (a > b ? st[0].id : st[1].id) + ".");
        else if (r.answered > 0) r.findings.push_back("No reliable preference.");
    } else {
        std::vector<std::vector<double>> per(st.size());
        int refLow = 0, refTrials = 0;
        for (const auto& t : trials_) {
            if (!t.answered) continue;
            for (std::size_t pos = 0; pos < t.order.size(); ++pos) {
                const auto si = static_cast<std::size_t>(t.order[pos]);
                per[si].push_back(t.scores[pos]);
                if (st[si].reference) {
                    ++refTrials;
                    refLow += t.scores[pos] < 90.0;
                }
            }
        }
        for (std::size_t i = 0; i < st.size(); ++i) {
            MushraScore m;
            m.id = st[i].id + (st[i].reference ? " (hidden reference)" : st[i].anchor ? " (anchor)" : "");
            m.n = static_cast<int>(per[i].size());
            if (m.n > 0) {
                double s = 0.0;
                for (double v : per[i]) s += v;
                m.mean = s / m.n;
                double ss = 0.0;
                for (double v : per[i]) ss += (v - m.mean) * (v - m.mean);
                m.ci95 = m.n > 1 ? t975(m.n - 1) * std::sqrt(ss / (m.n - 1)) / std::sqrt(static_cast<double>(m.n)) : 0.0;
            }
            r.mushra.push_back(m);
        }
        // ITU-R BS.1534-3 post-screening: hidden reference rated below 90 in more than 15% of the items
        if (refTrials > 0 && refLow > 0.15 * refTrials) {
            r.listenerExcluded = true;
            r.exclusionReason = "rated the hidden reference below 90 in " + std::to_string(refLow) + " of " + std::to_string(refTrials) +
                                " trials (more than 15%, ITU-R BS.1534-3 post-screening)";
            r.findings.push_back("Listener would be excluded from a formal MUSHRA panel: " + r.exclusionReason + ".");
        }
        for (const auto& m : r.mushra) {
            char b[200];
            std::snprintf(b, sizeof b, "%s: mean %.1f +- %.1f (95%% CI, %d ratings)", m.id.c_str(), m.mean, m.ci95, m.n);
            r.findings.push_back(b);
        }
    }
    if (!cfg_.cleanOriginalAvailable)
        r.findings.push_back("No clean original exists for this song: these are preference / audibility results, not proof of restored original detail.");
    if (!r.complete) r.findings.push_back("Test not finished: " + std::to_string(r.answered) + " of " + std::to_string(r.trials) + " trials answered.");
    return r;
}

std::string toPlainText(const Results& r, const Config& cfg) {
    std::ostringstream o;
    o << "HEM CounterWave listening test (" << toString(r.kind) << ", blind, level-matched)\n";
    o << "Song: " << (cfg.material.empty() ? std::string("-") : cfg.material) << "   Listener: " << cfg.listener << "   Seed: " << cfg.seed << "\n";
    o << "Stimuli: ";
    for (std::size_t i = 0; i < cfg.stimuli.size(); ++i)
        o << (i ? ", " : "") << cfg.stimuli[i].id << " (" << num(cfg.stimuli[i].gainDb, 1) << " dB)";
    o << "\nExcerpts: ";
    for (std::size_t i = 0; i < cfg.excerpts.size(); ++i) o << (i ? ", " : "") << num(cfg.excerpts[i].start, 1) << "-" << num(cfg.excerpts[i].end, 1) << " s";
    o << "\n\n";
    for (const auto& f : r.findings) o << "- " << f << "\n";
    return o.str();
}

std::string toJson(const Session& s) {
    const auto& c = s.config();
    const auto r = s.results();
    std::ostringstream o;
    o << "{\"kind\":\"" << toString(c.kind) << "\",\"listener\":\"" << esc(c.listener) << "\",\"material\":\"" << esc(c.material) << "\",\"seed\":" << c.seed
      << ",\"cleanOriginalAvailable\":" << (c.cleanOriginalAvailable ? "true" : "false") << ",\"stimuli\":[";
    for (std::size_t i = 0; i < c.stimuli.size(); ++i)
        o << (i ? "," : "") << "{\"id\":\"" << esc(c.stimuli[i].id) << "\",\"reference\":" << (c.stimuli[i].reference ? "true" : "false")
          << ",\"anchor\":" << (c.stimuli[i].anchor ? "true" : "false") << ",\"gainDb\":" << num(c.stimuli[i].gainDb, 2) << "}";
    o << "],\"excerpts\":[";
    for (std::size_t i = 0; i < c.excerpts.size(); ++i) o << (i ? "," : "") << "[" << num(c.excerpts[i].start) << "," << num(c.excerpts[i].end) << "]";
    o << "],\"trials\":[";
    for (std::size_t i = 0; i < s.trials().size(); ++i) {
        const auto& t = s.trials()[i];
        o << (i ? "," : "") << "{\"index\":" << t.index << ",\"excerpt\":" << t.excerpt << ",\"order\":[";
        for (std::size_t k = 0; k < t.order.size(); ++k) o << (k ? "," : "") << "\"" << esc(c.stimuli[static_cast<std::size_t>(t.order[k])].id) << "\"";
        o << "]";
        if (c.kind == Kind::Abx) o << ",\"x\":\"" << esc(c.stimuli[static_cast<std::size_t>(t.x)].id) << "\"";
        o << ",\"answered\":" << (t.answered ? "true" : "false") << ",\"choice\":" << t.choice << ",\"scores\":[";
        for (std::size_t k = 0; k < t.scores.size(); ++k) o << (k ? "," : "") << num(t.scores[k], 1);
        o << "],\"note\":\"" << esc(t.note) << "\",\"seconds\":" << num(t.seconds, 1) << "}";
    }
    o << "],\"results\":{\"answered\":" << r.answered << ",\"trials\":" << r.trials << ",\"complete\":" << (r.complete ? "true" : "false");
    if (c.kind == Kind::Abx) o << ",\"abxCorrect\":" << r.abxCorrect << ",\"abxPValue\":" << num(r.abxPValue, 5);
    if (c.kind == Kind::Preference) {
        o << ",\"preferred\":{";
        bool first = true;
        for (const auto& [k, v] : r.preferred) { o << (first ? "" : ",") << "\"" << esc(k) << "\":" << v; first = false; }
        o << "},\"noDifference\":" << r.noDifference << ",\"preferencePValue\":" << num(r.preferencePValue, 5);
    }
    if (c.kind == Kind::Mushra) {
        o << ",\"mushra\":[";
        for (std::size_t i = 0; i < r.mushra.size(); ++i)
            o << (i ? "," : "") << "{\"id\":\"" << esc(r.mushra[i].id) << "\",\"mean\":" << num(r.mushra[i].mean, 2) << ",\"ci95\":" << num(r.mushra[i].ci95, 2)
              << ",\"n\":" << r.mushra[i].n << "}";
        o << "],\"listenerExcluded\":" << (r.listenerExcluded ? "true" : "false") << ",\"exclusionReason\":\"" << esc(r.exclusionReason) << "\"";
    }
    o << ",\"findings\":[";
    for (std::size_t i = 0; i < r.findings.size(); ++i) o << (i ? "," : "") << "\"" << esc(r.findings[i]) << "\"";
    o << "]}}\n";
    return o.str();
}

std::string trialsCsv(const Session& s) {
    const auto& c = s.config();
    std::ostringstream o;
    o << "trial,excerpt_start,excerpt_end,order,x,answered,choice,correct,scores,seconds,note\n";
    for (const auto& t : s.trials()) {
        const auto& e = c.excerpts[static_cast<std::size_t>(t.excerpt)];
        std::string ord, sc;
        for (std::size_t k = 0; k < t.order.size(); ++k) ord += (k ? "|" : "") + c.stimuli[static_cast<std::size_t>(t.order[k])].id;
        for (std::size_t k = 0; k < t.scores.size(); ++k) sc += (k ? "|" : "") + num(t.scores[k], 1);
        const bool abx = c.kind == Kind::Abx;
        const std::string correct = abx && t.answered ? (t.order[static_cast<std::size_t>(t.choice)] == t.x ? "1" : "0") : "";
        std::string note = t.note;
        std::replace(note.begin(), note.end(), '"', '\'');
        o << t.index << "," << num(e.start) << "," << num(e.end) << "," << ord << "," << (abx ? c.stimuli[static_cast<std::size_t>(t.x)].id : std::string()) << ","
          << (t.answered ? 1 : 0) << "," << t.choice << "," << correct << "," << sc << "," << num(t.seconds, 1) << ",\"" << note << "\"\n";
    }
    return o.str();
}

} // namespace cw::listening
