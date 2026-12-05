#include "hw/engine/random.hpp"

#include <bit>

namespace hw::engine {

Pcg32::Pcg32(const std::uint64_t seed) noexcept
{
    (void)next_u32();
    state_ += seed;
    (void)next_u32();
}

std::uint32_t Pcg32::next_u32() noexcept
{
    const std::uint64_t old_state = state_;
    state_ = old_state * 6364136223846793005ULL + increment_;
    const auto shifted = static_cast<std::uint32_t>(((old_state >> 18U) ^ old_state) >> 27U);
    const auto rotation = static_cast<unsigned int>(old_state >> 59U);
    return std::rotr(shifted, static_cast<int>(rotation));
}

std::uint32_t Pcg32::bounded(const std::uint32_t bound) noexcept
{
    if (bound == 0U) {
        return 0U;
    }
    const std::uint32_t threshold = static_cast<std::uint32_t>(-bound) % bound;
    for (;;) {
        const std::uint32_t value = next_u32();
        if (value >= threshold) {
            return value % bound;
        }
    }
}

double Pcg32::unit_interval() noexcept
{
    return static_cast<double>(next_u32()) / 4294967296.0;
}

} // namespace hw::engine
