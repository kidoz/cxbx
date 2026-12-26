#include "apu_output.h"

#define POINTER_64 __ptr64
#include <windows.h>
#include <mmsystem.h>
#include "detached_thread.h"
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

constexpr unsigned Frames = 480;
using Block = std::array<short, Frames * 2>;

struct Mixer
{
    struct Playback
    {
        unsigned generation = 0;
        bool playing = false;
        double cursor = 0;
    };
    std::array<Playback, 256> voices{};

    void Render(Block& block)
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
        std::array<StereoSample, Frames> output{};
        for(unsigned i = 0; i < voices.size(); ++i)
        {
            const auto& cmd = snapshot.commands[i];
            auto& v = voices[i];
            if(v.generation != cmd.generation)
                v = { cmd.generation, cmd.enabled, 0 };
            if(v.playing)
                v.playing = MixVoice(cmd.buffer, v.cursor, output, read);
        }
        const auto sample = [](float value)
        {
            return static_cast<short>(std::clamp(value * 0.5f, -32768.0f, 32767.0f));
        };
        for(unsigned i = 0; i < Frames; ++i)
        {
            block[2 * i] = sample(output[i].left);
            block[2 * i + 1] = sample(output[i].right);
        }
    }
};

// The emulator launches each guest in its own process. This worker owns
// its device and all queued blocks for the lifetime of that guest.
DWORD WINAPI OutputThread(void*)
{
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if(!ready)
        return 1;
    WAVEFORMATEX format{ WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0 };
    HWAVEOUT device{};
    auto result = waveOutOpen(&device, WAVE_MAPPER, &format, reinterpret_cast<DWORD_PTR>(ready), 0, CALLBACK_EVENT);
    if(result != MMSYSERR_NOERROR)
    {
        printf("APU| waveOutOpen failed code=%u\n", result);
        CloseHandle(ready);
        return 1;
    }
    Mixer mixer{};
    std::array<Block, 4> blocks{};
    WAVEHDR headers[4]{};
    unsigned index = 0;
    for(auto& header : headers)
    {
        header.lpData = reinterpret_cast<char*>(blocks[index++].data());
        header.dwBufferLength = sizeof(Block);
        result = waveOutPrepareHeader(device, &header, sizeof(header));
        if(result != MMSYSERR_NOERROR)
            break;
    }
    printf("APU| host stereo output 48000 Hz\n");
    index = 0;
    while(result == MMSYSERR_NOERROR)
    {
        auto& header = headers[index];
        if(header.dwFlags & WHDR_INQUEUE)
        {
            if(WaitForSingleObject(ready, 1000) != WAIT_OBJECT_0)
                break;
            continue;
        }
        mixer.Render(blocks[index]);
        result = waveOutWrite(device, &header, sizeof(header));
        index = (index + 1) % blocks.size();
    }
    printf("APU| output stopped code=%u\n", result);
    waveOutReset(device);
    for(auto& header : headers)
        if(header.dwFlags & WHDR_PREPARED)
            waveOutUnprepareHeader(device, &header, sizeof(header));
    waveOutClose(device);
    CloseHandle(ready);
    return 0;
}
} // namespace

void StartApuOutput()
{
    if(!cxbx::platform::StartDetachedThread(OutputThread))
        printf("APU| could not start output (error %lu)\n", GetLastError());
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
