#pragma once
// HEM QA harness: measurements on raw 32-bit float PCM, accumulated in double precision. Engine-agnostic.
//
// Every function here is written from the published definitions, not taken from the engines under test, and the
// Python cross-check (reference_python/verify_reference.py, QA section) recomputes them with NumPy / SciPy:
//   rmsDb            10 log10(mean of x^2 over every channel and frame), dBFS (full scale = 1.0)
//   truePeakDbtp     4x oversampled peak (polyphase windowed-sinc interpolator, ITU-R BS.1770-4 Annex 2 method)
//   integratedLufs   ITU-R BS.1770-4: K-weighting (shelf + high-pass, designed for the signal's own sample rate),
//                    400 ms blocks with 75 % overlap, -70 LUFS absolute gate, -10 LU relative gate. Channel weights 1.0
//   dcOffset         largest |mean| of any channel
//   thdnDb           THD+N of a sine of known frequency: least-squares fit of the fundamental (sine, cosine, constant)
//                    over the middle 80 %, residual power / fundamental power, dB
//   sdrDb            10 log10(sum ref^2 / sum (ref - test)^2)
//   barkErrorDb      Welch power spectra (Hann, ~85 ms frames, 50 % overlap) summed into Zwicker's 24 critical bands;
//                    max and mean |10 log10(test band / ref band)| over bands holding more than 1e-9 of ref's energy
//   correlation      Pearson correlation of channels 0 and 1 over the whole signal (+1 mono, 0 uncorrelated, -1 inverted)
//   hasNanOrInf      any non-finite sample
#include "tests/qa_harness/QaSignal.h"

#include <complex>
#include <string>
#include <vector>

namespace qa {

double rmsDb(const Signal& x);
double peakDbfs(const Signal& x);
double truePeakDbtp(const Signal& x);
double integratedLufs(const Signal& x);
double dcOffset(const Signal& x);
double thdnDb(const Signal& x, double f0Hz);
double sdrDb(const Signal& ref, const Signal& test);
double nullResidualDb(const Signal& ref, const Signal& test); // 10 log10(sum (test-ref)^2 / sum ref^2); -400 when identical
double correlation(const Signal& x);
bool hasNanOrInf(const Signal& x);
double energy(const Signal& x);
double diffEnergy(const Signal& a, const Signal& b);

struct BarkError {
    double maxDb = 0.0, meanDb = 0.0;
    int bands = 0;
    double worstBandHz = 0.0; // centre of the worst band
};
BarkError barkErrorDb(const Signal& ref, const Signal& test, double fromHz = 0.0, double toHz = 1e9);
std::vector<double> barkBandEdgesHz(); // the 25 Zwicker band edges, 20 Hz .. 15.5 kHz
std::vector<double> barkBandPower(const Signal& x);

// Loudness matching: the gain (dB) that brings test to ref's integrated loudness, and the matched copy.
// Pitch error of a held note of known pitch and vibrato, cents rms (independent of every engine; see the .cpp).
double lockInCents(const Signal& y, double f0, double vibratoCents);
double loudnessMatchGainDb(const Signal& ref, const Signal& test);
Signal withGainDb(const Signal& x, double gainDb);

// Transfer function from a Farina log-sweep: deconvolves the response with the sweep's inverse filter and returns
// magnitude deviation (dB, max |dev| over fromHz..toHz relative to the 1 kHz level) and the group-delay spread (ms).
struct TransferResult {
    double magDevDb = 0.0;
    double groupDelaySpreadMs = 0.0;
    double latencySamples = 0.0; // position of the impulse-response peak minus the reference's
};
TransferResult transferFromSweep(const Signal& sweepIn, const Signal& sweepOut, double f1, double f2, double fromHz, double toHz);

// Intermodulation of a twin-tone test: level of the strongest product (f2 - f1, 2 f1 - f2, 2 f2 - f1) relative to the
// tones, dB. Measured on channel 0 with a Blackman-Harris FFT.
double twinToneImdDb(const Signal& x, double f1, double f2);

// Lag (samples, |lag| <= maxLag) maximising the cross-correlation of channel 0 of a and b (b delayed by lag).
long bestLag(const Signal& a, const Signal& b, long maxLag);

// In-place radix-2 FFT (size a power of two). Inverse is scaled by 1/n.
void fft(std::vector<std::complex<double>>& a, bool inverse);
std::size_t nextPow2(std::size_t n);

} // namespace qa
