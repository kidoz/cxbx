#pragma once

#include <cstdint>

namespace cxbx::audio
{
// MCPX VP voice format and cursor fields. EBO is inclusive.
inline constexpr std::uint32_t VoiceMultipass = 1u << 21;
inline constexpr std::uint32_t VoicePersist = 1u << 23;
inline constexpr std::uint32_t VoiceStream = 1u << 24;
inline constexpr std::uint32_t VoiceLoop = 1u << 25;
inline constexpr std::uint32_t VoiceActive = 1u << 21;
inline constexpr std::uint32_t VoicePaused = 1u << 18;

struct VoiceStep
{
    std::uint32_t offset;
    bool ended;
};

[[nodiscard]] constexpr VoiceStep AdvanceVoice(std::uint32_t format, std::uint32_t current,
                                               std::uint32_t loopStart, std::uint32_t end,
                                               std::uint32_t advance) noexcept
{
    // A multipass voice reads a mix bin, not a finite sample buffer.
    // Reaching EBO must not unlink it while other voices feed that bin.
    if((format & VoiceMultipass) || advance == 0 || end < loopStart)
    {
        return { current, false };
    }
    const auto next = static_cast<std::uint64_t>(current) + advance;
    if(next <= end)
    {
        return { static_cast<std::uint32_t>(next), false };
    }
    if(format & VoiceLoop)
    {
        const auto length = static_cast<std::uint64_t>(end) - loopStart + 1;
        return { loopStart + static_cast<std::uint32_t>((next - loopStart) % length), false };
    }
    return { end, (format & (VoicePersist | VoiceStream)) == 0 };
}
} // namespace cxbx::audio
