#ifndef TRI_ATOMIC_SWAP_TIMELOCK_SPEC_H
#define TRI_ATOMIC_SWAP_TIMELOCK_SPEC_H
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>
#include <cstddef>

// TEST ONLY. Numeric reference conditions for review, not an opcode or
// consensus implementation. Stack operand decoding is an isolated reference; activation is absent.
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
 
// Isolated signed-magnitude decoder; not connected to EvalScript.
// Minimal-encoding policy is deliberately separate from this reference.
inline std::optional<std::int64_t> DecodeOperand(const std::vector<std::uint8_t>& bytes)
{
    if (bytes.size() > 5) return std::nullopt;
    if (bytes.empty()) return 0;
    std::uint64_t magnitude = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const auto b = i + 1 == bytes.size() ? bytes[i] & 0x7fU : bytes[i];
        magnitude |= std::uint64_t(b) << (8 * i);
    }
    const auto value = static_cast<std::int64_t>(magnitude);
    return (bytes.back() & 0x80U) ? -value : value;
}

inline bool CheckOperand(const std::vector<std::vector<std::uint8_t>>& stack,
                         std::uint32_t lockTime,
                         const std::vector<std::uint32_t>& sequences,
                         std::size_t input)
{
    if (stack.empty() || input >= sequences.size()) return false;
    const auto required = DecodeOperand(stack.back());
    return required && LockTimeSatisfied(*required, lockTime, sequences[input]);
}
}
#endif
