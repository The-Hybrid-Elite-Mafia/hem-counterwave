#pragma once
// HEM CounterWave Studio - spectrogram image for the display (measured, never decorative).
//
// A log-frequency, time x frequency picture of a whole song: each column covers an equal slice of the song and holds,
// per row (a log-spaced frequency band), the LOUDEST short-time power found in that slice, in dB relative to a
// full-scale sine (a 0 dBFS sine reads 0 dB). Mono mix of all channels. Hann window, FFT 2048 (4096 at >= 88.2 kHz),
// hop 1/2 FFT. Computing it never changes audio.
#include "core/audio/AudioBuffer.h"

#include <cstddef>
#include <vector>

namespace cw::studio {

struct SpectrumImage {
    int cols = 0, rows = 0;
    double startSec = 0.0;     // time of the first column (0 for a whole-song picture)
    double seconds = 0.0;      // time covered: the song's length for a whole-song picture
    double colSeconds = 0.0;   // time covered by one column
    double fLo = 30.0, fHi = 0.0;
    std::vector<float> db;     // cols * rows, column-major: db[col * rows + row], row 0 = lowest band
    float at(int col, int row) const { return db[static_cast<std::size_t>(col) * static_cast<std::size_t>(rows) + static_cast<std::size_t>(row)]; }
    double rowLowHz(int row) const;  // lower edge of a row
    double rowHighHz(int row) const; // upper edge of a row
    int rowOfHz(double hz) const;    // -1 when outside [fLo, fHi)
    bool valid() const noexcept { return cols > 0 && rows > 0; }
};

inline constexpr float kSpectrumFloorDb = -120.0f;

// a: the signal; b (optional, same shape): when given, the image is of (a - b).
SpectrumImage computeSpectrum(const AudioBuffer& a, const AudioBuffer* b = nullptr, int maxCols = 2048, int rows = 160);

// The same picture of the stretch [startSec, startSec + lenSec) only, clipped to the song, at up to `cols` columns: for a zoomed-in
// view. The transform gets shorter with the stretch (512 points under 0.6 s, 1024 under 2.4 s; doubled at >= 88.2 kHz).
SpectrumImage computeSpectrumStretch(const AudioBuffer& a, const AudioBuffer* b, double startSec, double lenSec, int cols = 1500, int rows = 320);

} // namespace cw::studio
