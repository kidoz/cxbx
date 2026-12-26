// SPDX-License-Identifier: MIT
#include "guest_audio.h"

#include <stdexcept>
#ifdef CXBX_SDL_WINDOW
#include <SDL3/SDL.h>
#endif

namespace cxbx::portable
{
GuestAudio::GuestAudio(bool play, const std::filesystem::path& capture)
{
    if(!capture.empty())
    {
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.open(capture, std::ios::binary);
    }
    if(!play)
    {
        return;
    }
#ifdef CXBX_SDL_WINDOW
    if(!SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        throw std::runtime_error(SDL_GetError());
    }
    const SDL_AudioSpec format{ SDL_AUDIO_S16LE, 2, 48000 };
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, nullptr, nullptr);
    if(!stream || !SDL_ResumeAudioStreamDevice(stream))
    {
        const std::runtime_error failure(SDL_GetError());
        SDL_DestroyAudioStream(stream);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        throw failure;
    }
#else
    throw std::runtime_error("Audio playback requires SDL3");
#endif
}

GuestAudio::~GuestAudio()
{
#ifdef CXBX_SDL_WINDOW
    if(stream)
    {
        SDL_DestroyAudioStream(stream);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
#endif
}

void GuestAudio::Submit(std::span<const std::uint8_t> bytes)
{
    if(output.is_open())
    {
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        output.flush();
    }
#ifdef CXBX_SDL_WINDOW
    if(stream && !SDL_PutAudioStreamData(stream, bytes.data(), static_cast<int>(bytes.size())))
    {
        throw std::runtime_error(SDL_GetError());
    }
#endif
}
} // namespace cxbx::portable
