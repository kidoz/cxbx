// SPDX-License-Identifier: MIT
// Test helper. Capture the runner and its children without opening a physical
// playback endpoint. The runner closes stdin to finish the PCM stream.
#include <windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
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

HRESULT Capture(DWORD pid)
{
    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams = { pid, PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE };
    PROPVARIANT variant{};
    variant.vt = VT_BLOB;
    variant.blob = { sizeof(params), reinterpret_cast<BYTE*>(&params) };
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
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                            AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,
                            0, 0, &format, nullptr);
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
    std::puts("PCM16 48000 2");
    std::fflush(stdout);
    constexpr std::array<BYTE, 4096> silence{};
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD available = 0;
    while(PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr) && available == 0)
    {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        if(hr == AUDCLNT_S_BUFFER_EMPTY)
        {
            Sleep(3);
            continue;
        }
        if(FAILED(hr))
        {
            return hr;
        }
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
    return client->Stop();
}
} // namespace

int main(int argc, char** argv)
{
    if(argc != 2)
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
    HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if(SUCCEEDED(result))
    {
        result = Capture(pid);
        CoUninitialize();
    }
    if(FAILED(result))
    {
        std::fprintf(stderr, "Process loopback failed: 0x%08lX\n", static_cast<DWORD>(result));
        return 1;
    }
    return 0;
}
