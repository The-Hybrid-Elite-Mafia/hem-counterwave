#include "apps/studio/ListeningLabModel.h"

#include "apps/studio/Media.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace cw::studio {

namespace {

// The excerpts of a track joined into one buffer (for loudness matching).
AudioBuffer excerptsOf(const Track& t, const std::vector<listening::Excerpt>& ex) {
    std::vector<std::pair<std::size_t, std::size_t>> spans;
    std::size_t total = 0;
    for (const auto& e : ex) {
        const auto a = std::min(t.frames, static_cast<std::size_t>(std::max(0.0, e.start) * t.sampleRate));
        const auto b = std::min(t.frames, static_cast<std::size_t>(std::max(0.0, e.end) * t.sampleRate));
        if (b > a) { spans.emplace_back(a, b); total += b - a; }
    }
    AudioBuffer o(t.channels, total, t.sampleRate);
    std::size_t at = 0;
    for (const auto& [a, b] : spans)
        for (std::size_t f = a; f < b; ++f, ++at)
            for (int c = 0; c < t.channels; ++c) o.channel(c)[at] = static_cast<double>(t.sample(f, c));
    return o;
}

bool writeText(const std::filesystem::path& p, const std::string& s) {
    std::ofstream f(p, std::ios::binary);
    f << s;
    return static_cast<bool>(f);
}

} // namespace

ListeningLabModel::ListeningLabModel(StudioSession& session, PlaybackEngine& engine, RestorationModel& model)
    : session_ref_(session), engine_(engine), model_(model) {}

ListeningLabModel::~ListeningLabModel() { engine_.publish(Slot::Anchor, nullptr); }

void ListeningLabModel::update() {
    if (session_ref_.songSerial() != serial_) {
        serial_ = session_ref_.songSerial();
        // a new song: StudioSession already unpublished the anchor with the audio callback stopped
        session_.reset();
        anchor_.reset();
        lastButton_.clear();
    }
}

std::expected<Slot, std::string> ListeningLabModel::slotFor(const std::string& id) const {
    if (id == "original") return Slot::Original;
    if (id == "restored") {
        if (!model_.restoredTrack()) return std::unexpected("RESTORE first (restoration workspace)");
        return Slot::Restored;
    }
    if (id == "gentle" || id == "deep") {
        const Slot s = id == "gentle" ? Slot::Gentle : Slot::Deep;
        if (!session_ref_.track(s)) return std::unexpected("render " + std::string(id == "gentle" ? "Gentle" : "Deep") + " Clean first (Quick Clean screen)");
        return s;
    }
    if (id == "anchor_3k5") return Slot::Anchor;
    return std::unexpected("unknown stimulus '" + id + "'");
}

std::vector<std::pair<std::string, std::string>> ListeningLabModel::availability() const {
    std::vector<std::pair<std::string, std::string>> v;
    for (const char* id : {"original", "restored", "gentle", "deep"}) {
        auto s = slotFor(id);
        v.emplace_back(id, s ? std::string() : (session_ref_.song().loaded ? s.error() : std::string("open a song first")));
    }
    return v;
}

std::expected<void, std::string> ListeningLabModel::start(const ListeningSetup& setup) {
    const auto& song = session_ref_.song();
    if (!song.loaded || !session_ref_.originalAudio()) return std::unexpected("open a song first");
    if (session_ref_.stemMode()) return std::unexpected("the listening lab works on a single song, not a stem folder");
    listening::Config cfg;
    cfg.kind = setup.kind;
    cfg.repeats = setup.repeats;
    cfg.listener = setup.listener.empty() ? std::string("listener") : setup.listener;
    cfg.material = song.name;
    cfg.cleanOriginalAvailable = false; // a real song: there is no clean original
    cfg.seed = setup.seed ? setup.seed : static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    if (setup.useLoop) {
        if (!(setup.loopEnd - setup.loopStart >= 1.0)) return std::unexpected("the loop is shorter than 1 second: shift-drag a longer passage");
        cfg.excerpts = {{setup.loopStart, setup.loopEnd}};
    } else {
        cfg.excerpts = listening::autoExcerpts(song.durationSeconds, 3, 10.0);
    }
    std::vector<std::string> ids = setup.stimuli;
    if (cfg.kind == listening::Kind::Mushra) {
        if (std::find(ids.begin(), ids.end(), "original") == ids.end()) ids.insert(ids.begin(), "original");
        if (std::find(ids.begin(), ids.end(), "anchor_3k5") == ids.end()) ids.push_back("anchor_3k5");
    }
    if (static_cast<int>(ids.size()) > kListenSources) return std::unexpected("at most " + std::to_string(kListenSources) + " stimuli");
    std::vector<Slot> slots;
    for (const auto& id : ids) {
        if (id == "anchor_3k5") { slots.push_back(Slot::Anchor); continue; }
        auto s = slotFor(id);
        if (!s) return std::unexpected(id + ": " + s.error());
        slots.push_back(*s);
    }
    for (std::size_t i = 0; i < ids.size(); ++i) {
        listening::Stimulus st;
        st.id = ids[i];
        st.reference = cfg.kind == listening::Kind::Mushra ? ids[i] == "original" : i == 0;
        st.anchor = ids[i] == "anchor_3k5";
        cfg.stimuli.push_back(st);
    }
    auto test = listening::Session::create(cfg);
    if (!test) return std::unexpected(test.error());

    engine_.pause();
    // the anchor (MUSHRA): the original low-passed at 3.5 kHz, published into its own slot
    if (std::find(ids.begin(), ids.end(), "anchor_3k5") != ids.end() && !anchor_) {
        const AudioBuffer a = listening::makeAnchor(*session_ref_.originalAudio());
        anchor_ = std::make_unique<Track>(toTrack(a));
        engine_.publish(Slot::Anchor, anchor_.get()); // publishing into an empty slot is always safe
    }
    // level matching over the excerpts (BS.1770 integrated loudness), relative to the first stimulus
    std::vector<AudioBuffer> ex;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const Track* t = slots[i] == Slot::Original ? session_ref_.track(Slot::Original)
                       : slots[i] == Slot::Restored ? model_.restoredTrack()
                       : slots[i] == Slot::Anchor   ? anchor_.get()
                                                    : session_ref_.track(slots[i]);
        ex.push_back(t ? excerptsOf(*t, test->config().excerpts) : AudioBuffer{});
    }
    std::vector<const AudioBuffer*> ptrs;
    for (const auto& b : ex) ptrs.push_back(&b);
    const auto gains = listening::levelMatchGainsDb(ptrs, {});
    cfg.stimuli.clear();
    for (std::size_t i = 0; i < ids.size(); ++i) {
        listening::Stimulus st;
        st.id = ids[i];
        st.reference = cfg.kind == listening::Kind::Mushra ? ids[i] == "original" : i == 0;
        st.anchor = ids[i] == "anchor_3k5";
        st.gainDb = gains[i];
        cfg.stimuli.push_back(st);
        engine_.setListenSource(static_cast<int>(i), slots[i], gains[i]);
    }
    test = listening::Session::create(cfg); // same seed: identical hidden assignments, now with the gains recorded
    if (!test) return std::unexpected(test.error());
    session_.emplace(std::move(*test));
    enterTrial();
    return {};
}

void ListeningLabModel::abort() {
    session_.reset();
    lastButton_.clear();
    engine_.pause();
    engine_.setLoop(false, 0.0, 0.0);
    engine_.selectSource(Source::Before);
}

void ListeningLabModel::enterTrial() {
    lastButton_.clear();
    trialStart_ = std::chrono::steady_clock::now();
    if (!session_ || session_->finished()) {
        engine_.pause();
        engine_.setLoop(false, 0.0, 0.0);
        engine_.selectSource(Source::Before);
        return;
    }
    const auto& t = session_->trials()[static_cast<std::size_t>(session_->current())];
    const auto& e = session_->config().excerpts[static_cast<std::size_t>(t.excerpt)];
    engine_.pause(); // nothing plays until the listener presses a button: no unlabeled hint
    engine_.setLoop(true, e.start, e.end);
    engine_.seekSeconds(e.start);
}

std::expected<void, std::string> ListeningLabModel::play(const std::string& button) {
    if (!session_) return std::unexpected("no test running");
    auto i = session_->stimulusFor(button);
    if (!i) return std::unexpected(i.error());
    const auto& t = session_->trials()[static_cast<std::size_t>(session_->current())];
    const auto& e = session_->config().excerpts[static_cast<std::size_t>(t.excerpt)];
    const Source s = listenSource(*i);
    if (!engine_.sourceAvailable(s)) return std::unexpected("that stimulus is not available any more");
    engine_.selectSource(s);
    const double pos = engine_.positionSeconds();
    if (pos < e.start || pos >= e.end) engine_.seekSeconds(e.start);
    engine_.setLoop(true, e.start, e.end);
    engine_.play();
    lastButton_ = button;
    return {};
}

std::expected<void, std::string> ListeningLabModel::answerAbx(int choice, const std::string& note) {
    if (!session_) return std::unexpected("no test running");
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - trialStart_).count();
    if (auto r = session_->answerAbx(choice, note, secs); !r) return r;
    enterTrial();
    return {};
}

std::expected<void, std::string> ListeningLabModel::answerPreference(int choice, const std::string& note) {
    if (!session_) return std::unexpected("no test running");
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - trialStart_).count();
    if (auto r = session_->answerPreference(choice, note, secs); !r) return r;
    enterTrial();
    return {};
}

std::expected<void, std::string> ListeningLabModel::answerMushra(const std::vector<double>& scores, const std::string& note) {
    if (!session_) return std::unexpected("no test running");
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - trialStart_).count();
    if (auto r = session_->answerMushra(scores, note, secs); !r) return r;
    enterTrial();
    return {};
}

std::expected<std::vector<std::string>, std::string> ListeningLabModel::exportResults(const std::string& folderUtf8) const {
    if (!session_ || !session_->finished()) return std::unexpected("finish the test first: results are saved only for complete tests");
    namespace fs = std::filesystem;
    const fs::path songPath = pathFromUtf8(session_ref_.song().path);
    const fs::path dir = folderUtf8.empty() ? songPath.parent_path() : pathFromUtf8(folderUtf8);
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::string kind = listening::toString(session_->config().kind);
    for (char& c : kind) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    const std::string base = pathToUtf8(dir / songPath.stem()) + "_LISTENING_" + kind + "_" + std::to_string(session_->config().seed % 1000000);
    std::vector<std::string> out;
    const auto res = session_->results();
    if (!writeText(pathFromUtf8(base + ".json"), listening::toJson(*session_))) return std::unexpected("cannot write " + base + ".json");
    out.push_back(base + ".json");
    if (!writeText(pathFromUtf8(base + ".csv"), listening::trialsCsv(*session_))) return std::unexpected("cannot write " + base + ".csv");
    out.push_back(base + ".csv");
    if (!writeText(pathFromUtf8(base + ".txt"), listening::toPlainText(res, session_->config()))) return std::unexpected("cannot write " + base + ".txt");
    out.push_back(base + ".txt");
    return out;
}

} // namespace cw::studio
