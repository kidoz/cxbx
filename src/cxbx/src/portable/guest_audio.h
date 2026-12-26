// SPDX-License-Identifier: MIT
#pragma once

#include <filesystem>
#include <fstream>
#include <span>

struct SDL_AudioStream;

namespace cxbx::portable
{
class GuestAudio
{
  public:
    GuestAudio(bool play, const std::filesystem::path& capture);
    ~GuestAudio();
    GuestAudio(const GuestAudio&) = delete;
    GuestAudio& operator=(const GuestAudio&) = delete;
    void Submit(std::span<const std::uint8_t> bytes);

  private:
    std::ofstream output;
    SDL_AudioStream* stream{};
};
} // namespace cxbx::portable
