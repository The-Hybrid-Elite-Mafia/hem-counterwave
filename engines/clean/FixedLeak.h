#pragma once
// HEM CounterWave: fixed stem leaks, found and taken out (chain stage 1, first step).
// (c) Steven Reliford / Hybrid Elite Mafia. All rights reserved.
//
// Repair list, items 15 and 19 (docs/REPAIR_RESEARCH.md). The level-based bleed rule (stemBleedGains) turns a cell
// down by as much as the leak in it is thought to hold. It cannot take a leak out from under the voice, only turn the
// cell down, voice and all, so the more bleed there is the less of it goes (QA gate 7 on 1.3.1: 3.36 / 2.71 / 1.66 dB).
// Where the leak is a fixed copy of a stem that is loaded too, the copy itself can be taken out. That is the
// by-reference method: learn how the source sits in the other track, then subtract the source through that relationship.
//
// Learning. Per stem pair (into i, from j) and 1/3-octave band one complex number for the whole song,
// c = sum(own x conj(other)) / sum(|other|^2), over the frames where the other stem is loud in the band (top 30%) and
// the bins where it is strong. First from the cells where this stem is no louder than the other, then again from the
// cells where what the first estimate leaves is smaller than the leak itself (this stem is quiet there).
//
// Proof. A band is used only when all of this holds; otherwise it is left to the level-based rule that runs next:
//   1. the song is cut into 1 s blocks dealt into 4 groups, and every group gives the same c within 25%;
//   2. in those quiet cells the leak explains what is there (coherence 0.8 or more);
//   3. the leak is there wherever the other stem is loud: at most 10% of the cells hold less than half of it;
//   4. c is between -50 and -6 dB (over that it is the louder half of a shared part, not bleed);
//   5. a neighbouring band has a proven c within 50% of this one.
// And a source is used only when
//   6. its leak is heard ALONE: for a quarter of a second or more in all, in two groups or more, this stem holds
//      almost nothing but the leaks (what is left after taking them out is under a quarter of this source's leak).
//      That is how bleed is told by ear: the drums are in the vocal track while the singer is not singing. Two synth
//      layers locked an octave apart share partials exactly as a leak would, but they never give such a moment;
//   7. the stem is not simply a copy: the leaks, carried over to every band, explain less than 90% of it.
// (6 and 7 carry the proven c over to the unproven bands from the nearest proven one.)
// The bands this stem's own sound hid all song long are then read from the moments the leak is heard alone: they must
// fit there (coherence 0.9) and agree with the nearest proven band within 50%.
//
// Limits. The other stem must be loaded and sample-aligned (a delay of more than a fraction of a millisecond is not
// found), and the leak must be the same all song long. A stem that never pauses keeps its bleed. Songs under 4 s are
// left alone.
#include <complex>
#include <cstddef>
#include <vector>

namespace cw::clean {

struct FixedLeak {
    std::size_t from = 0;                   // index of the stem the leak comes from
    std::vector<std::complex<double>> band; // c per band, 0 = not proven there
    double worstDb = -400.0;                // loudest proven band
    double aloneSeconds = 0.0;              // how long the leak is heard alone
};

struct FixedLeaks {
    std::vector<std::size_t> edges;            // first bin of each 1/3-octave band, plus the end
    std::vector<std::vector<FixedLeak>> into;  // proven leaks into each stem (empty = none: leave the stem as it is)
    bool any() const {
        for (const auto& v : into)
            if (!v.empty()) return true;
        return false;
    }
};

// One channel of every stem (same length). use[j] = false leaves stem j out (silent stems). fftSize as in the chain.
// Memory: one single-precision complex spectrogram per active stem at 50% overlap (8 bytes per sample and stem).
FixedLeaks findFixedLeaks(const std::vector<const std::vector<double>*>& stems, const std::vector<bool>& use, double sampleRate,
                          std::size_t fftSize);

// The leak itself as a signal: 'source' (the stem it comes from, as it was found) through the learned relationship.
std::vector<double> leakSignal(const std::vector<double>& source, const FixedLeak& leak, const std::vector<std::size_t>& edges,
                               double sampleRate, std::size_t fftSize);

} // namespace cw::clean
