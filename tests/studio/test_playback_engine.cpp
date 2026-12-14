// Phase U / F: real-time playback engine. Every claim below is checked sample by sample.
#include "apps/studio/PlaybackEngine.h"
#include "tests/TestHarness.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

using namespace cw::studio;

namespace {
constexpr double kFs = 48000.0;
constexpr int kFade = 480; // 10 ms at 48 kHz

Track sineTrack(double seconds, double hz, double amp, int channels = 2, double phase = 0.0) {
    Track t;
    t.channels = channels;
    t.sampleRate = kFs;
    t.frames = static_cast<std::size_t>(seconds * kFs);
    t.interleaved.resize(t.frames * static_cast<std::size_t>(channels));
    for (std::size_t i = 0; i < t.frames; ++i)
        for (int c = 0; c < channels; ++c)
            t.interleaved[i * channels + c] = static_cast<float>(
                amp * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) / kFs + phase + 0.3 * c));
    return t;
}

Track scaled(const Track& a, float g) {
    Track t = a;
    for (auto& v : t.interleaved) v *= g;
    return t;
}

// Renders 'frames' frames in blocks of 'block'.
std::vector<float> pull(PlaybackEngine& e, std::size_t frames, int outCh = 2, std::uint32_t block = 256) {
    std::vector<float> out(frames * outCh);
    std::size_t done = 0;
    while (done < frames) {
        const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(block, frames - done));
        e.render(out.data() + done * outCh, n, outCh);
        done += n;
    }
    return out;
}

double maxStep(const std::vector<float>& x, int ch, int c) {
    double m = 0.0;
    for (std::size_t i = 1; i < x.size() / ch; ++i) m = std::max(m, std::fabs(double(x[i * ch + c]) - x[(i - 1) * ch + c]));
    return m;
}
} // namespace

TEST(playback_silence_when_nothing_loaded) {
    PlaybackEngine e;
    e.play();
    std::vector<float> out(512 * 2, 1.0f);
    e.render(out.data(), 512, 2);
    CHECK(std::all_of(out.begin(), out.end(), [](float v) { return v == 0.0f; }));
    CHECK(!e.sourceAvailable(Source::Before));
}

TEST(playback_unity_gain_bit_exact_after_fade_in) {
    PlaybackEngine e;
    auto t = sineTrack(1.0, 220.0, 0.9);
    e.publish(Slot::Original, &t);
    e.setFadeMilliseconds(10.0);
    e.play();
    auto out = pull(e, 24000);
    std::size_t mismatches = 0;
    for (std::size_t i = kFade; i < 24000; ++i)
        for (int c = 0; c < 2; ++c) mismatches += out[i * 2 + c] != t.sample(i, c);
    INFO("samples not bit-exact after the 10 ms fade-in: %zu", mismatches);
    CHECK(mismatches == 0);
    // fade-in is a monotone ramp from silence
    CHECK(std::fabs(out[0]) <= std::fabs(t.sample(0, 0)) + 1e-9);
    CHECK_NEAR(e.positionSeconds(), 0.5, 1e-9);
    // no clip on default load: never louder than the source
    float pk = 0.f;
    for (float v : out) pk = std::max(pk, std::fabs(v));
    CHECK(pk <= 0.9f + 1e-6f);
}

TEST(playback_stopped_outputs_silence_and_holds_position) {
    PlaybackEngine e;
    auto t = sineTrack(1.0, 220.0, 0.5);
    e.publish(Slot::Original, &t);
    auto out = pull(e, 4800);
    CHECK(std::all_of(out.begin(), out.end(), [](float v) { return v == 0.0f; }));
    CHECK(e.positionSeconds() == 0.0);
    CHECK(!e.isPlaying());
}

TEST(playback_ab_switch_is_click_free_crossfade) {
    PlaybackEngine e;
    auto a = sineTrack(2.0, 100.0, 0.5);
    auto b = sineTrack(2.0, 100.0, 0.5, 2, std::numbers::pi); // phase-inverted: worst case for a hard cut
    e.publish(Slot::Original, &a);
    e.publish(Slot::Gentle, &b);
    e.setFadeMilliseconds(10.0);
    e.play();
    auto first = pull(e, 9600);
    e.selectSource(Source::Gentle);
    auto second = pull(e, 9600);
    std::vector<float> all(first);
    all.insert(all.end(), second.begin(), second.end());
    const double natural = 2.0 * std::numbers::pi * 100.0 / kFs * 0.5; // largest step of the sine itself
    const double worst = std::max(maxStep(all, 2, 0), maxStep(all, 2, 1));
    INFO("largest sample step across the switch %.5f (sine alone %.5f, hard cut would be ~1.0)", worst, natural);
    CHECK(worst < natural + 1.5 / kFade);
    CHECK(e.audibleSource() == Source::Gentle);
    // after the crossfade the output is exactly the new source
    std::size_t mismatches = 0;
    for (std::size_t i = kFade + 256; i < 9600; ++i)
        for (int c = 0; c < 2; ++c) mismatches += second[i * 2 + c] != b.sample(9600 + i, c);
    CHECK(mismatches == 0);
}

TEST(playback_unavailable_source_waits_until_published) {
    PlaybackEngine e;
    auto a = sineTrack(1.0, 300.0, 0.4);
    auto d = scaled(a, 0.5f);
    e.publish(Slot::Original, &a);
    e.play();
    e.selectSource(Source::Deep);
    (void)pull(e, 2400);
    CHECK(e.audibleSource() == Source::Before);
    CHECK(!e.sourceAvailable(Source::Deep));
    e.publish(Slot::Deep, &d); // a render finishing while playing
    (void)pull(e, 2400);
    CHECK(e.audibleSource() == Source::Deep);
    // a track of the wrong length is never played
    PlaybackEngine e2;
    auto shortTrack = sineTrack(0.5, 300.0, 0.4);
    e2.publish(Slot::Original, &a);
    e2.publish(Slot::Gentle, &shortTrack);
    CHECK(!e2.sourceAvailable(Source::Gentle));
}

TEST(playback_removed_sources_are_exact_difference_with_boost) {
    PlaybackEngine e;
    auto a = sineTrack(1.0, 440.0, 0.5);
    auto g = scaled(a, 0.75f);
    e.publish(Slot::Original, &a);
    e.publish(Slot::Gentle, &g);
    e.selectSource(Source::GentleRemoved);
    e.setRemovedBoostDb(0.0);
    e.play();
    auto out = pull(e, 9600);
    double err = 0.0;
    for (std::size_t i = kFade; i < 9600; ++i)
        for (int c = 0; c < 2; ++c) err = std::max(err, std::fabs(double(out[i * 2 + c]) - (a.sample(i, c) - g.sample(i, c))));
    CHECK(err == 0.0);
    e.setRemovedBoostDb(12.0);
    auto boosted = pull(e, 4800);
    const double k = std::pow(10.0, 12.0 / 20.0);
    double err2 = 0.0;
    for (std::size_t i = 0; i < 4800; ++i) {
        const std::size_t f = 9600 + i;
        err2 = std::max(err2, std::fabs(double(boosted[i * 2]) - k * (a.sample(f, 0) - g.sample(f, 0))));
    }
    INFO("+12 dB removed-listen boost max error %.3g", err2);
    CHECK(err2 < 1e-6);
}

TEST(playback_seek_while_playing_fades_and_lands_exactly) {
    PlaybackEngine e;
    auto a = sineTrack(3.0, 150.0, 0.6);
    e.publish(Slot::Original, &a);
    e.play();
    auto pre = pull(e, 4800);
    e.seekSeconds(2.0);
    auto post = pull(e, 4800);
    std::vector<float> all(pre);
    all.insert(all.end(), post.begin(), post.end());
    const double natural = 2.0 * std::numbers::pi * 150.0 / kFs * 0.6;
    const double worst = maxStep(all, 2, 0);
    INFO("largest step across a seek %.5f (sine alone %.5f)", worst, natural);
    CHECK(worst < natural + 2.5 / kFade);
    // after fade-out (<=480 frames) + jump, the position is 2.0 s plus what played since
    const double pos = e.positionSeconds();
    CHECK(pos > 2.0 && pos < 2.0 + 4800.0 / kFs);
}

TEST(playback_pause_fades_out_and_freezes_position) {
    PlaybackEngine e;
    auto a = sineTrack(2.0, 200.0, 0.5);
    e.publish(Slot::Original, &a);
    e.play();
    (void)pull(e, 4800);
    e.pause();
    auto out = pull(e, 4800);
    const double p1 = e.positionSeconds();
    auto out2 = pull(e, 4800);
    CHECK(e.positionSeconds() == p1);
    CHECK(std::all_of(out.begin() + 2 * (kFade + 256), out.end(), [](float v) { return v == 0.0f; }));
    CHECK(std::all_of(out2.begin(), out2.end(), [](float v) { return v == 0.0f; }));
    CHECK(!e.isPlaying());
    e.play();
    (void)pull(e, 480);
    CHECK(e.positionSeconds() > p1);
}

TEST(playback_end_of_song_stops_and_rewinds) {
    PlaybackEngine e;
    auto a = sineTrack(0.5, 200.0, 0.5);
    e.publish(Slot::Original, &a);
    e.play();
    (void)pull(e, 30000);
    CHECK(!e.isPlaying());
    CHECK(e.positionSeconds() == 0.0);
}

TEST(playback_loop_stays_inside_region) {
    PlaybackEngine e;
    auto a = sineTrack(4.0, 200.0, 0.5);
    e.publish(Slot::Original, &a);
    e.setLoop(true, 1.0, 1.5);
    e.seekSeconds(1.0);
    e.play();
    double lo = 1e9, hi = -1e9;
    for (int k = 0; k < 100; ++k) {
        (void)pull(e, 960);
        lo = std::min(lo, e.positionSeconds());
        hi = std::max(hi, e.positionSeconds());
    }
    INFO("loop 1.0-1.5 s: position stayed in %.4f-%.4f s over 2 s of playback", lo, hi);
    CHECK(lo >= 1.0 && hi <= 1.5);
    CHECK(e.isPlaying());
}

TEST(playback_mono_track_feeds_both_outputs_and_monitor_gain) {
    PlaybackEngine e;
    auto m = sineTrack(1.0, 330.0, 0.5, 1);
    e.publish(Slot::Original, &m);
    e.play();
    auto out = pull(e, 4800);
    std::size_t diff = 0;
    for (std::size_t i = 0; i < 4800; ++i) diff += out[i * 2] != out[i * 2 + 1];
    CHECK(diff == 0);
    e.setMonitorGainDb(-6.0);
    auto quiet = pull(e, 4800);
    const double g = std::pow(10.0, -6.0 / 20.0);
    double err = 0.0;
    for (std::size_t i = 0; i < 4800; ++i) err = std::max(err, std::fabs(quiet[i * 2] - g * m.sample(4800 + i, 0)));
    CHECK(err < 1e-6);
}

TEST(playback_meters_follow_output) {
    PlaybackEngine e;
    auto a = sineTrack(1.0, 1000.0, 0.5);
    e.publish(Slot::Original, &a);
    e.play();
    (void)pull(e, 4800, 2, 480);
    auto m = e.meters();
    INFO("meter peak %.4f rms %.4f (sine 0.5 -> rms 0.3536)", m.peak[0], m.rms[0]);
    CHECK_NEAR(m.peak[0], 0.5, 0.01);
    CHECK_NEAR(m.rms[0], 0.5 / std::sqrt(2.0), 0.01);
    CHECK(m.blocks == 10);
}

TEST(playback_unpublishing_listened_source_falls_back_to_before) {
    PlaybackEngine e;
    auto a = sineTrack(1.0, 200.0, 0.5);
    auto g = scaled(a, 0.5f);
    e.publish(Slot::Original, &a);
    e.publish(Slot::Gentle, &g);
    e.selectSource(Source::Gentle);
    e.play();
    (void)pull(e, 2400);
    CHECK(e.audibleSource() == Source::Gentle);
    e.publish(Slot::Gentle, nullptr);
    auto out = pull(e, 2400);
    CHECK(e.audibleSource() == Source::Before);
    CHECK(out[2399 * 2] == a.sample(4799, 0));
}

TEST(playback_input_meters_read_the_original_with_input_gain) {
    PlaybackEngine e;
    auto a = sineTrack(1.0, 1000.0, 0.25);
    auto quiet = scaled(a, 0.01f);
    e.publish(Slot::Original, &a);
    e.publish(Slot::Gentle, &quiet);
    // stopped: the input meters stay idle (spec Section 30: meters idle until there is signal)
    (void)pull(e, 960, 2, 480);
    CHECK(e.inputMeters().peak[0] == 0.0f && e.inputMeters().rms[0] == 0.0f);
    e.setInputGainDb(20.0 * std::log10(2.0)); // x2
    e.selectSource(Source::Gentle);           // listening to something else: input still shows the original
    e.play();
    (void)pull(e, 4800, 2, 480);
    const auto m = e.inputMeters();
    if (std::fabs(m.peak[0] - 0.5f) > 0.01f) INFO("input peak %.4f rms %.4f", m.peak[0], m.rms[0]);
    CHECK_NEAR(m.peak[0], 0.5, 0.01);
    CHECK_NEAR(m.rms[0], 0.5 / std::sqrt(2.0), 0.01);
    CHECK(e.meters().peak[0] < 0.01f); // the output meter shows what is heard (the quiet track, x1 output gain)
    e.pause();
    (void)pull(e, 4800, 2, 480);
    CHECK(e.inputMeters().peak[0] == 0.0f);
}
