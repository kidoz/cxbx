// SPDX-License-Identifier: MIT
#include "guest_window.h"
#include "core/framebuffer_bitmap.h"

#include <stdexcept>
#include <cstdio>
#include <cstdlib>
#ifdef CXBX_SDL_WINDOW
#include <SDL3/SDL.h>
#endif

namespace cxbx::portable
{
GuestWindow::GuestWindow(bool show)
{
    if(!show)
    {
        return;
    }
#ifdef CXBX_SDL_WINDOW
    if(!SDL_InitSubSystem(SDL_INIT_VIDEO))
    {
        throw std::runtime_error(SDL_GetError());
    }
    window = SDL_CreateWindow("CXBX", Width, Height, 0);
    if(window)
    {
        renderer = SDL_CreateRenderer(window, nullptr);
    }
    if(renderer)
    {
        if(std::getenv("CXBX_PORTABLE_TRACE"))
        {
            std::fprintf(stderr, "Portable renderer %s\n", SDL_GetRendererName(renderer));
        }
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, Width, Height);
    }
    if(!texture)
    {
        const std::runtime_error failure(SDL_GetError());
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        throw failure;
    }
#else
    throw std::runtime_error("Window output requires SDL3");
#endif
}

GuestWindow::~GuestWindow()
{
#ifdef CXBX_SDL_WINDOW
    if(window)
    {
        SDL_DestroyTexture(texture);
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
#endif
}

void GuestWindow::Present(std::span<unsigned char> pixels, const std::filesystem::path& capture)
{
    if(pixels.size() != Width * Height * 4)
    {
        throw std::runtime_error("Unsupported scanout geometry");
    }
    if(!capture.empty() && !display::WriteBitmap(capture, pixels, Width, Height, display::RowOrder::TopDown))
    {
        throw std::runtime_error("Frame capture failed");
    }
#ifdef CXBX_SDL_WINDOW
    if(window)
    {
        SDL_Event event;
        while(SDL_PollEvent(&event))
        {
            if(event.type == SDL_EVENT_QUIT)
            {
                throw std::runtime_error("Window closed");
            }
        }
        if(!SDL_UpdateTexture(texture, nullptr, pixels.data(), Width * 4) ||
           !SDL_RenderTexture(renderer, texture, nullptr, nullptr) || !SDL_RenderPresent(renderer))
        {
            throw std::runtime_error(SDL_GetError());
        }
    }
#endif
}
} // namespace cxbx::portable
