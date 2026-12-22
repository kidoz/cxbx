// SPDX-License-Identifier: MIT
// Test helper. Capture the guest and its children without opening a physical
// playback endpoint. The runner closes stdin to finish the PCM stream.
#include <windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <wrl.h>

#include <charconv>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <array>

namespace
{
using namespace Microsoft::WRL;

class Activation final : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
                                             IActivateAudioInterfaceCompletionHandler, FtmBase>
{
  public:
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HRESULT result = E_PENDING;
    ComPtr<IAudioClient> client;

    ~Activation() override
    {
        if(ready)
        {
            CloseHandle(ready);
        }
    }

    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override
    {
        ComPtr<IUnknown> object;
        HRESULT status = E_FAIL;
        result = operation->GetActivateResult(&status, &object);
        if(SUCCEEDED(result))
        {
            result = FAILED(status) ? status : object.As(&client);
        }
        SetEvent(ready);
        return S_OK;
    }
};

HRESULT Capture(DWORD pid, bool prime)
{
    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams = { pid, PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE };
    PROPVARIANT variant{};
    variant.vt = VT_BLOB;
    variant.blob = { sizeof(params), reinterpret_cast<BYTE*>(&params) };
    // Let WASAPI wake the reader for each packet. A polling sleep can
    // exceed the device period, particularly while the host is busy.
    struct Event
    {
        HANDLE handle;
        ~Event()
        {
            if(handle)
            {
                CloseHandle(handle);
            }
        }
    };
    Event packet{ CreateEventW(nullptr, FALSE, FALSE, nullptr) };
    if(!packet.handle)
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    auto callback = Make<Activation>();
    if(!callback || !callback->ready)
    {
        return E_OUTOFMEMORY;
    }
    ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    HRESULT hr = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
                                             __uuidof(IAudioClient), &variant, callback.Get(),
                                             &operation);
    if(FAILED(hr))
    {
        return hr;
    }
    if(WaitForSingleObject(callback->ready, 8000) != WAIT_OBJECT_0)
    {
        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }
    if(FAILED(callback->result))
    {
        return callback->result;
    }
    auto& client = callback->client;
    WAVEFORMATEX format{ WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0 };
    constexpr REFERENCE_TIME bufferDuration = 10'000'000; // One second, in 100 ns units.
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                            AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                            bufferDuration, 0, &format, nullptr);
    if(FAILED(hr))
    {
        return hr;
    }
    hr = client->SetEventHandle(packet.handle);
    if(FAILED(hr))
    {
        return hr;
    }
    ComPtr<IAudioCaptureClient> capture;
    hr = client->GetService(IID_PPV_ARGS(&capture));
    if(FAILED(hr))
    {
        return hr;
    }
    hr = client->Start();
    if(FAILED(hr))
    {
        return hr;
    }
    // Let the Windows multimedia scheduler service the capture thread even
    // while other host tests are busy. Capture still works without MMCSS.
    struct AudioTask
    {
        DWORD index = 0;
        HANDLE handle = AvSetMmThreadCharacteristicsW(L"Audio", &index);
        ~AudioTask()
        {
            if(handle)
            {
                AvRevertMmThreadCharacteristics(handle);
            }
        }
    } task;
    const auto opened = GetTickCount64();
    auto started = opened;
    auto announce = []
    {
        std::puts("PCM16 48000 2");
        std::fflush(stdout);
    };
    if(!prime)
    {
        announce();
    }
    UINT32 warmFrames = 0;
    auto last = started;
    ULONGLONG first = 0;
    ULONGLONG longestGap = 0;
    ULONGLONG gapStart = 0;
    auto polled = started;
    ULONGLONG longestPoll = 0;
    ULONGLONG received = 0;
    DWORD discontinuities = 0;
    constexpr std::array<BYTE, 4096> silence{};
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD available = 0;
    while(PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr) && available == 0)
    {
        const auto tick = GetTickCount64();
        if(tick - polled > longestPoll)
        {
            longestPoll = tick - polled;
        }
        polled = tick;
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        if(hr == AUDCLNT_S_BUFFER_EMPTY)
        {
            if(WaitForSingleObject(packet.handle, 100) == WAIT_FAILED)
            {
                return HRESULT_FROM_WIN32(GetLastError());
            }
            continue;
        }
        if(FAILED(hr))
        {
            return hr;
        }
        const auto now = GetTickCount64();
        // The isolated tone probe waits for the runner before playing. A
        // single initial packet can precede a multi-second startup gap.
        // Only discard the probe's explicit, bounded pre-roll.
        if(prime)
        {
            if(now - last > 100 || (flags & static_cast<DWORD>(AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)))
            {
                warmFrames = 0;
            }
            last = now;
            warmFrames += frames;
            hr = capture->ReleaseBuffer(frames);
            if(FAILED(hr))
            {
                return hr;
            }
            if(warmFrames >= format.nSamplesPerSec)
            {
                prime = false;
                started = now;
                longestPoll = 0;
                announce();
            }
            continue;
        }
        if(!received)
        {
            first = now - started;
        }
        else if(now - last > longestGap)
        {
            longestGap = now - last;
            gapStart = last - started;
        }
        last = now;
        if(received && (flags & static_cast<DWORD>(AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)))
        {
            ++discontinuities;
        }
        received += frames;
        const auto bytes = static_cast<std::size_t>(frames) * format.nBlockAlign;
        bool sent = true;
        if((flags & static_cast<DWORD>(AUDCLNT_BUFFERFLAGS_SILENT)) != 0)
        {
            for(std::size_t remaining = bytes; remaining != 0 && sent;)
            {
                const auto size = remaining < silence.size() ? remaining : silence.size();
                sent = std::fwrite(silence.data(), 1, size, stdout) == size;
                remaining -= size;
            }
        }
        else
        {
            sent = data && std::fwrite(data, 1, bytes, stdout) == bytes;
        }
        hr = capture->ReleaseBuffer(frames);
        if(!sent || FAILED(hr))
        {
            return FAILED(hr) ? hr : E_FAIL;
        }
    }
    const auto stopped = GetTickCount64();
    hr = client->Stop();
    std::fprintf(stderr, "capture_ms=%llu first_ms=%llu frames=%llu max_gap_ms=%llu gap_start_ms=%llu "
                         "max_poll_ms=%llu tail_ms=%llu discontinuities=%lu mmcss=%d prime_ms=%llu\n",
                 stopped - started, first, received, longestGap, gapStart, longestPoll,
                 stopped - last, discontinuities, task.handle != nullptr, started - opened);
    return std::fflush(stdout) == 0 ? hr : E_FAIL;
}
} // namespace

int main(int argc, char** argv)
{
    if(argc != 2 && !(argc == 3 && std::strcmp(argv[2], "--prime") == 0))
    {
        return 2;
    }
    DWORD pid = 0;
    const auto* end = argv[1] + std::strlen(argv[1]);
    const auto parsed = std::from_chars(argv[1], end, pid);
    if(parsed.ec != std::errc{} || parsed.ptr != end || !pid)
    {
        return 2;
    }
    _setmode(_fileno(stdout), _O_BINARY);
    // Keep an entire tone probe off the pipe until Stop. For longer runs,
    // bound the buffer and stream full chunks to the waiting reader.
    static std::array<char, 4 * 1024 * 1024> output{};
    if(std::setvbuf(stdout, output.data(), _IOFBF, output.size()) != 0)
    {
        return 1;
    }
    HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if(SUCCEEDED(result))
    {
        result = Capture(pid, argc == 3);
        CoUninitialize();
    }
    if(FAILED(result))
    {
        std::fprintf(stderr, "Process loopback failed: 0x%08lX\n", static_cast<DWORD>(result));
        return 1;
    }
    return 0;
}
