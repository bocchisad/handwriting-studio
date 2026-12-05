#pragma once

#include <cstdint>

namespace hw::engine {

// PCG-XSH-RR 64/32, initialized with state=seed and the fixed stream 54.
// This fixes the output sequence independently of standard-library RNG APIs.
class Pcg32 {
public:
    explicit Pcg32(std::uint64_t seed) noexcept;

    [[nodiscard]] std::uint32_t next_u32() noexcept;
    [[nodiscard]] std::uint32_t bounded(std::uint32_t bound) noexcept;
    [[nodiscard]] double unit_interval() noexcept;

private:
    std::uint64_t state_{};
    static constexpr std::uint64_t increment_ = 109;
};

} // namespace hw::engine
