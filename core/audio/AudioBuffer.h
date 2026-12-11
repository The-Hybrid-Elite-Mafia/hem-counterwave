#pragma once
// Planar, double-precision audio buffer. All internal DSP runs in double.
#include <cstddef>
#include <stdexcept>
#include <vector>

namespace cw {

class AudioBuffer {
public:
    AudioBuffer() = default;
    AudioBuffer(int channels, std::size_t frames, double sampleRateHz)
        : sampleRate_(sampleRateHz), frames_(frames),
          data_(static_cast<std::size_t>(channels), std::vector<double>(frames, 0.0)) {
        if (channels < 0) throw std::invalid_argument("AudioBuffer: negative channel count");
    }

    int channels() const noexcept { return static_cast<int>(data_.size()); }
    std::size_t frames() const noexcept { return frames_; }
    double sampleRate() const noexcept { return sampleRate_; }
    void setSampleRate(double hz) noexcept { sampleRate_ = hz; }
    double durationSeconds() const noexcept {
        return sampleRate_ > 0.0 ? static_cast<double>(frames_) / sampleRate_ : 0.0;
    }

    std::vector<double>& channel(int c) { return data_.at(static_cast<std::size_t>(c)); }
    const std::vector<double>& channel(int c) const { return data_.at(static_cast<std::size_t>(c)); }

    double* data(int c) { return channel(c).data(); }
    const double* data(int c) const { return channel(c).data(); }

    bool sameShape(const AudioBuffer& o) const noexcept {
        return channels() == o.channels() && frames_ == o.frames_;
    }

private:
    double sampleRate_ = 0.0;
    std::size_t frames_ = 0;
    std::vector<std::vector<double>> data_;
};

} // namespace cw
