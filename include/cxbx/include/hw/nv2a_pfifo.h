#pragma once

#include <cstdint>

namespace cxbx::nv2a
{

enum class PfifoPusherStepKind
{
    Method,
    Jump,
    Call,
    Return,
    Header,
    Error,
};

enum class PfifoPusherError : std::uint32_t
{
    None = 0x00000000u,
    Call = 0x20000000u,
    Return = 0x60000000u,
    Reserved = 0x80000000u,
    Protection = 0xC0000000u,
};

struct PfifoPusherState
{
    std::uint32_t get = 0;
    std::uint32_t methodState = 0;
    std::uint32_t dataCount = 0;
    std::uint32_t subroutine = 0;
};

struct PfifoPusherStep
{
    PfifoPusherStepKind kind = PfifoPusherStepKind::Header;
    PfifoPusherError error = PfifoPusherError::None;
    std::uint32_t subchannel = 0;
    std::uint32_t method = 0;
    std::uint32_t data = 0;
};

enum class PfifoInsertedCallbackPhase
{
    Idle,
    Address,
    Context,
    Notify,
};

struct PfifoInsertedCallbackState
{
    PfifoInsertedCallbackPhase phase = PfifoInsertedCallbackPhase::Idle;
    std::uint32_t address = 0;
    std::uint32_t context = 0;
};

struct PfifoInsertedCallback
{
    bool ready = false;
    std::uint32_t address = 0;
    std::uint32_t context = 0;
};

// Raw host-backed pushbuffers have no channel initialization. Anchor a
// missing or stale GET at the allocation start. PUT can already be back
// at the head while the last methods and the jump are still at the tail.
[[nodiscard]] constexpr std::uint32_t PfifoRingStart(
    std::uint32_t get, std::uint32_t base, std::uint32_t bytes,
    std::uint32_t initialPut = 0) noexcept
{
    if(get >= base && get - base < bytes)
        return get;
    // Conker places the ring inside a heap. Its first page-aligned PUT
    // after device creation or reset identifies the empty ring.
    const bool aligned = (initialPut & 0xFFFu) == 0;
    return aligned && initialPut >= base && initialPut - base < bytes ? initialPut : base;
}

// Some games submit a secondary buffer by jumping out of the ring.
// When a buffer is reused, its trailing jump may still point to the
// previous submission. Only redirect a return to the ring itself.
struct PfifoSecondaryBuffer
{
    std::uint32_t start;
    std::uint32_t size;
    std::uint32_t resume = 0;

    [[nodiscard]] constexpr std::uint32_t Jump(std::uint32_t from, std::uint32_t to) noexcept
    {
        const bool sourceInRing = from - start < size;
        const bool targetInRing = to - start < size;
        if(sourceInRing && !targetInRing)
            resume = from + 4;
        if(!sourceInRing && targetInRing && resume)
        {
            const auto next = resume;
            resume = 0;
            return next;
        }
        return to;
    }
};

[[nodiscard]] bool IsPfifoDmaWordInRange(
    std::uint32_t offset, std::uint32_t limit) noexcept;
[[nodiscard]] std::uint32_t ApplyPfifoPusherError(
    std::uint32_t methodState, PfifoPusherError error) noexcept;
[[nodiscard]] PfifoPusherStep StepPfifoPusher(
    PfifoPusherState& state, std::uint32_t word) noexcept;
// After dispatching the first word of a non-increasing packet, consume
// the remaining payload only if the entire tail fits in the caller's span.
[[nodiscard]] std::uint32_t ConsumePfifoRepeatedWords(
    PfifoPusherState& state, std::uint32_t availableWords) noexcept;
// Increasing packets also advance the method address. The caller limits
// availableWords to the remaining aliases of the same upload bank.
[[nodiscard]] std::uint32_t ConsumePfifoIncreasingWords(
    PfifoPusherState& state, std::uint32_t availableWords) noexcept;
[[nodiscard]] PfifoInsertedCallback ApplyPfifoInsertedCallbackMethod(
    PfifoInsertedCallbackState& state, std::uint32_t method,
    std::uint32_t data) noexcept;

} // namespace cxbx::nv2a
