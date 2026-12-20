#ifndef TRI_ATOMIC_SWAP_TIMELOCK_SPEC_H
#define TRI_ATOMIC_SWAP_TIMELOCK_SPEC_H
#include <cstdint>
#include <limits>

// TEST ONLY. Numeric reference conditions for review, not an opcode or
// consensus implementation. Script parsing and activation are deliberately absent.
namespace atomic_swap_spec {
constexpr bool LockTimeSatisfied(std::int64_t required, std::uint32_t lockTime,
                                 std::uint32_t sequence)
{
    constexpr std::uint32_t threshold = 500000000;
    return required >= 0 &&
           ((required < threshold) == (lockTime < threshold)) &&
           static_cast<std::uint64_t>(required) <= lockTime &&
           sequence != std::numeric_limits<std::uint32_t>::max();
}
}
#endif
