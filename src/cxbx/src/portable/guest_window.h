// SPDX-License-Identifier: MIT
#pragma once

#include <filesystem>
#include <span>

struct SDL_Window;

namespace cxbx::portable
{
class GuestWindow
{
  public:
    explicit GuestWindow(bool show);
    ~GuestWindow();
    GuestWindow(const GuestWindow&) = delete;
    GuestWindow& operator=(const GuestWindow&) = delete;
    void Present(std::span<unsigned char> pixels, const std::filesystem::path& capture);
    static constexpr int Width = 640, Height = 480;

  private:
    SDL_Window* window = nullptr;
};
} // namespace cxbx::portable
