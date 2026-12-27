// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_D3D8_YUY2_TEXTURES_H
#define CXBX_D3D8_YUY2_TEXTURES_H

#include <array>
#include <cstdint>

namespace cxbx::d3d8
{
template <class Resource>
class Yuy2Textures
{
  public:
    struct Entry
    {
        Resource* pHandle;
        std::uint8_t* pPixels;
        unsigned long Width;
        unsigned long Height;
        unsigned long Pitch;
        unsigned long RefCount;
        unsigned long DataSize; // Pitch * Height (start of the canary tail)
        unsigned long ContentHash;
        bool HashValid;
        bool OwnsPixels;
    };

    Entry* Find(const Resource* handle)
    {
        for(auto& entry : entries)
        {
            if(entry.pHandle == handle)
            {
                return &entry;
            }
        }
        return nullptr;
    }

    Entry* FindOrFree(const Resource* handle)
    {
        auto* entry = Find(handle);
        return entry ? entry : Find(nullptr);
    }

  private:
    std::array<Entry, 16> entries{};
};
} // namespace cxbx::d3d8

#endif
