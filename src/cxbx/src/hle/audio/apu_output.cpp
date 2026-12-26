#include "apu_output.h"

#define POINTER_64 __ptr64
#include <windows.h>
#include "win32/null_audio.h"
#include "../../platform/rtaudio_output.h"
#include <cstdio>

extern "C" bool EmuCopyLockedAudioBytes(ULONG physical, void* dest, ULONG bytes);

namespace cxbx::audio
{
namespace
{
struct Command
{
    VoiceBuffer buffer{};
    unsigned generation = 0;
    bool enabled = false;
};

struct MixerState
{
    VoicePages pages{};
    std::array<Command, 256> commands{};
};

SRWLOCK lock = SRWLOCK_INIT;
MixerState state;

struct Mixer
{
    struct Playback
    {
        unsigned generation = 0;
        bool playing = false;
        double cursor = 0;
    };
    std::array<Playback, 256> voices{};

    void Render(MixBlock& block)
    {
        // MMIO updates only publish commands. Never access guest pointers
        // or call the output device while holding the command lock.
        AcquireSRWLockShared(&lock);
        const auto snapshot = state;
        ReleaseSRWLockShared(&lock);
        const auto read = [&](unsigned address, std::span<std::uint8_t> bytes)
        {
            return ReadVoiceBytes(snapshot.pages, address, bytes,
                [](unsigned physical, std::span<std::uint8_t> dest)
                {
                    return EmuCopyLockedAudioBytes(physical, dest.data(), static_cast<ULONG>(dest.size()));
                });
        };
        std::array<StereoSample, BlockFrames> output{};
        for(unsigned i = 0; i < voices.size(); ++i)
        {
            const auto& cmd = snapshot.commands[i];
            auto& v = voices[i];
            if(v.generation != cmd.generation)
                v = { cmd.generation, cmd.enabled, 0 };
            if(v.playing)
                v.playing = MixVoice(cmd.buffer, v.cursor, output, read);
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
    if(StartAudioOutput(NullAudioBuffer::MixAll, RenderApu))
    {
        printf("APU| host stereo output 48000 Hz\n");
    }
    else
    {
        printf("APU| RtAudio unavailable, output disabled\n");
    }
}

void SetVoicePage(unsigned page, unsigned physical)
{
    if(page >= state.pages.size())
        return;
    AcquireSRWLockExclusive(&lock);
    state.pages[page] = physical & ~4095u;
    ReleaseSRWLockExclusive(&lock);
}

void PlayBuffer(unsigned index, const VoiceBuffer& voice)
{
    if(index >= state.commands.size())
        return;
    AcquireSRWLockExclusive(&lock);
    auto& cmd = state.commands[index];
    cmd = { voice, cmd.generation + 1, true };
    ReleaseSRWLockExclusive(&lock);
}

void StopBuffer(unsigned index)
{
    if(index >= state.commands.size())
        return;
    AcquireSRWLockExclusive(&lock);
    auto& cmd = state.commands[index];
    cmd.enabled = false;
    ++cmd.generation;
    ReleaseSRWLockExclusive(&lock);
}

void SetBufferVolume(unsigned index, unsigned volume)
{
    if(index >= state.commands.size())
        return;
    AcquireSRWLockExclusive(&lock);
    state.commands[index].buffer.volume = volume;
    ReleaseSRWLockExclusive(&lock);
}
} // namespace cxbx::audio
