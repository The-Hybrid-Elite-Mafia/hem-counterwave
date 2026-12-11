#pragma once
// SHA-256 (FIPS 180-4). Used to fingerprint immutable source recordings so every
// report and plan can prove which exact file it was computed from.
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cw {

class Sha256 {
public:
    Sha256();
    void update(const std::uint8_t* data, std::size_t len);
    std::array<std::uint8_t, 32> finish();
    static std::string hex(const std::vector<std::uint8_t>& data);
    static std::string hex(const std::string& text);

private:
    void block(const std::uint8_t* p);
    std::array<std::uint32_t, 8> h_;
    std::array<std::uint8_t, 64> buf_{};
    std::size_t bufLen_ = 0;
    std::uint64_t totalBits_ = 0;
};

} // namespace cw
