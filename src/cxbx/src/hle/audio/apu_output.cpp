#include "apu_output.h"

#include "core/software_audio_buffer.h"
#include "core/audio_output.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>

extern "C" bool EmuCopyLockedAudioBytes(std::uint32_t physical, void* dest, std::uint32_t bytes);

namespace cxbx::audio
{
namespace
{
struct Command
{
    VoiceBuffer buffer{};
    unsigned generation = 0;
    bool enabled = false;
    bool paused = false;
    bool completed = false;
};

struct Segment
{
    unsigned physical = 0;
    unsigned length = 0;

    bool Matches(unsigned format) const
    {
        // SSL length also describes the container, samples per block
        // and stereo layout. All three must agree with the voice.
        return physical && (length & 0xFFFFu) &&
               ((length >> 16u) & 3u) == (format >> 30u) &&
               ((length >> 18u) & 31u) == ((format >> 16u) & 31u) &&
               ((length >> 23u) & 1u) == ((format >> 27u) & 1u);
    }
};

// DSOUND allocates 16 descriptors for each of the two banks per voice.
constexpr unsigned SegmentsPerBank = 16;
struct StreamList
{
    std::array<Segment, SegmentsPerBank> segments{};
    unsigned count = 0;
    unsigned revision = 0;
    bool completed = false;
};

struct MixerState
{
    VoicePages pages{};
    std::array<Command, 256> commands{};
};

std::mutex commandMutex;
MixerState state;
std::array<std::optional<std::uint32_t>, 256> loopPositions{};
std::array<std::array<StreamList, 2>, 256> streams{};
std::array<Segment, streams.size() * 2 * SegmentsPerBank> descriptors{};
std::atomic<bool> completionPending{};
std::atomic<bool> bufferCompletionPending{};

struct Mixer
{
    struct Playback
    {
        unsigned generation = 0;
        bool playing = false;
        double cursor = 0;
        unsigned bank = 0;
        unsigned segment = 0;
        unsigned revision = 0;
    };
    std::array<Playback, 256> voices{};

    void PublishLoopPosition(unsigned index, const Command& cmd) const
    {
        // The guest may refill everything behind this cursor. Publish
        // only after the mixer has finished reading the block.
        const auto& v = voices[index];
        std::optional<std::uint32_t> position;
        if(v.playing)
        {
            // MixVoice wraps at the start of the next sample, so the
            // block can finish with the cursor just beyond the end.
            const auto& buffer = cmd.buffer;
            const auto frame = static_cast<std::uint32_t>(v.cursor);
            position = AdvanceVoice(buffer.format, 0, buffer.loop, buffer.end, frame).offset;
        }
        const std::lock_guard lock(commandMutex);
        if(state.commands[index].generation == cmd.generation)
        {
            loopPositions[index] = position;
        }
    }

    void RenderStream(unsigned index, const Command& cmd, std::span<StereoSample> output)
    {
        auto& v = voices[index];
        auto source = cmd.buffer;
        source.format &= ~(VoiceStream | VoiceLoop);
        source.base = source.loop = 0;
        // Consume at most the two submitted lists. A persistent stream
        // waits at the next empty list until DSOUND supplies more data.
        for(unsigned pass = 0; pass < 2 && !output.empty(); ++pass)
        {
            StreamList list;
            {
                const std::lock_guard lock(commandMutex);
                if(state.commands[index].generation != cmd.generation)
                {
                    return;
                }
                list = streams[index][v.bank];
            }
            if(!list.count)
            {
                return;
            }
            if(v.revision && v.revision != list.revision)
            {
                v.segment = 0;
                v.cursor = 0;
            }
            v.revision = list.revision;
            for(; v.segment < list.count; ++v.segment)
            {
                const auto& segment = list.segments[v.segment];
                const unsigned frames = segment.length & 0xFFFFu;
                if(!segment.Matches(source.format))
                {
                    continue;
                }
                source.end = frames - 1;
                const auto read = [&](unsigned offset, std::span<std::uint8_t> bytes)
                {
                    return offset <= UINT32_MAX - segment.physical &&
                           EmuCopyLockedAudioBytes(segment.physical + offset, bytes.data(), static_cast<unsigned>(bytes.size()));
                };
                const auto produced = MixVoiceFrames(source, v.cursor, output, read);
                output = output.subspan(produced);
                if(v.cursor < frames)
                {
                    // A short read must not consume the next segment or
                    // report completion for an unmapped guest buffer.
                    return;
                }
                v.cursor = (std::max)(0.0, v.cursor - frames);
            }
            // Stop/restart or a list replacement can race the physical reads.
            // Never report completion against the replacement.
            const std::lock_guard lock(commandMutex);
            auto& current = streams[index][v.bank];
            if(state.commands[index].generation != cmd.generation || current.revision != list.revision)
            {
                return;
            }
            current.count = 0;
            current.completed = true;
            completionPending = true;
            v.bank ^= 1u;
            v.segment = v.revision = 0;
        }
    }

    void Render(MixBlock& block)
    {
        // MMIO updates only publish commands. Never access guest pointers
        // or call the output device while holding the command lock.
        MixerState snapshot;
        {
            const std::lock_guard lock(commandMutex);
            snapshot = state;
        }
        const auto read = [&](unsigned address, std::span<std::uint8_t> bytes)
        {
            return ReadVoiceBytes(snapshot.pages, address, bytes,
                                  [](unsigned physical, std::span<std::uint8_t> dest)
                                  {
                                      return EmuCopyLockedAudioBytes(physical, dest.data(), static_cast<std::uint32_t>(dest.size()));
                                  });
        };
        std::array<StereoSample, BlockFrames> output{};
        for(unsigned i = 0; i < voices.size(); ++i)
        {
            const auto& cmd = snapshot.commands[i];
            auto& v = voices[i];
            if(v.generation != cmd.generation)
            {
                v = { cmd.generation, cmd.enabled, 0 };
            }
            if(!v.playing || cmd.paused)
            {
                continue;
            }
            if(cmd.buffer.format & VoiceStream)
            {
                RenderStream(i, cmd, output);
            }
            else
            {
                v.playing = MixVoice(cmd.buffer, v.cursor, output, read);
                if(cmd.buffer.format & VoiceLoop)
                {
                    PublishLoopPosition(i, cmd);
                    continue;
                }
                // Check the cursor since a short read can mean a missing
                // page and the last sample can exactly fill the block.
                if(!(cmd.buffer.format & VoicePersist) && v.cursor >= cmd.buffer.end + 1.0)
                {
                    v.playing = false;
                    const std::lock_guard lock(commandMutex);
                    auto& current = state.commands[i];
                    if(current.generation == cmd.generation)
                    {
                        current.completed = true;
                        bufferCompletionPending = true;
                    }
                }
            }
        }
        // Keep the existing half-scale APU headroom in normalized float PCM.
        for(unsigned i = 0; i < BlockFrames; ++i)
        {
            block[2 * i] += output[i].left / 65536.0f;
            block[2 * i + 1] += output[i].right / 65536.0f;
        }
    }
};

void RenderApu(MixBlock& block, std::uint64_t)
{
    static Mixer mixer;
    mixer.Render(block);
}
} // namespace

void StartApuOutput()
{
    if(StartAudioOutput(SoftwareAudioBuffer::MixAll, RenderApu))
    {
        printf("APU| host stereo output 48000 Hz\n");
    }
    else
    {
        printf("APU| Host output unavailable, continuing silently\n");
    }
}

void SetVoicePage(unsigned page, unsigned physical)
{
    if(page >= state.pages.size())
    {
        return;
    }
    const std::lock_guard lock(commandMutex);
    state.pages[page] = physical & ~4095u;
}

void PlayBuffer(unsigned index, const VoiceBuffer& voice)
{
    if(index >= state.commands.size())
    {
        return;
    }
    const std::lock_guard lock(commandMutex);
    auto& cmd = state.commands[index];
    cmd = { voice, cmd.generation + 1, true };
    loopPositions[index].reset();
    if((voice.format & (VoiceLoop | VoiceStream | VoiceMultipass)) == VoiceLoop)
    {
        loopPositions[index] = 0;
    }
    for(auto& list : streams[index])
    {
        list.completed = false;
    }
}

void StopBuffer(unsigned index)
{
    if(index >= state.commands.size())
    {
        return;
    }
    const std::lock_guard lock(commandMutex);
    auto& cmd = state.commands[index];
    cmd.enabled = false;
    cmd.completed = false;
    loopPositions[index].reset();
    streams[index] = {};
    ++cmd.generation;
}

std::optional<std::uint32_t> LoopBufferPosition(unsigned index)
{
    if(index >= loopPositions.size() || !HasAudioMixer())
    {
        return std::nullopt;
    }
    const std::lock_guard lock(commandMutex);
    return loopPositions[index];
}

bool TakeBufferCompletion(unsigned& voice)
{
    if(!bufferCompletionPending)
    {
        return false;
    }
    const std::lock_guard lock(commandMutex);
    for(unsigned i = 0; i < state.commands.size(); ++i)
    {
        auto& cmd = state.commands[i];
        if(cmd.completed)
        {
            cmd.completed = false;
            voice = i;
            return true;
        }
    }
    bufferCompletionPending = false;
    return false;
}

void PauseBuffer(unsigned index, bool paused)
{
    if(index < state.commands.size())
    {
        const std::lock_guard lock(commandMutex);
        state.commands[index].paused = paused;
    }
}

void SetStreamDescriptor(unsigned index, bool length, unsigned value)
{
    if(index < descriptors.size())
    {
        const std::lock_guard lock(commandMutex);
        auto& descriptor = descriptors[index];
        (length ? descriptor.length : descriptor.physical) = value;
    }
}

void SetStreamList(unsigned voice, unsigned bank, unsigned value)
{
    if(voice >= streams.size() || bank >= 2)
    {
        return;
    }
    const unsigned base = value >> 8u;
    const unsigned count = value & 0xFFu;
    const std::lock_guard lock(commandMutex);
    auto& list = streams[voice][bank];
    list.completed = false;
    ++list.revision;
    list.count = 0;
    if(count <= list.segments.size() && base <= descriptors.size() - count)
    {
        std::copy_n(descriptors.data() + base, count, list.segments.begin());
        list.count = count;
    }
}

bool TakeStreamCompletion(unsigned& voice, unsigned& bank)
{
    if(!completionPending)
    {
        return false;
    }
    const std::lock_guard lock(commandMutex);
    for(unsigned i = 0; i < streams.size(); ++i)
    {
        for(unsigned slot = 0; slot < 2; ++slot)
        {
            auto& list = streams[i][slot];
            if(list.completed)
            {
                list.completed = false;
                voice = i;
                bank = slot;
                return true;
            }
        }
    }
    completionPending = false;
    return false;
}

void SetBufferVolume(unsigned index, unsigned volume)
{
    if(index >= state.commands.size())
    {
        return;
    }
    const std::lock_guard lock(commandMutex);
    state.commands[index].buffer.volume = volume;
}
} // namespace cxbx::audio
