// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_D3D8_SURFACE_LOCKS_H
#define CXBX_D3D8_SURFACE_LOCKS_H

#include <array>
#include <cstdint>

namespace cxbx::d3d8
{
// Stable slot addresses allow the caller to snapshot pending work under the
// surface mutex and copy the rows without holding it. All mutations require it.
template <class Resource, class Surface>
class SurfaceLocks
{
  public:
    struct Slot
    {
        Resource* pResource = nullptr;
        Surface* pSurface8 = nullptr;
        bool Writable = false;
        bool Committing = false;
        std::uint64_t ClaimSeq = 0;
    };

    using Pending = std::array<Slot*, 8>;

    Slot* Find(Resource* resource)
    {
        for(auto& slot : slots)
        {
            if(slot.pResource == resource)
            {
                return &slot;
            }
        }
        return nullptr;
    }

    bool Served(Surface* surface) const
    {
        for(const auto& slot : slots)
        {
            if(slot.pSurface8 == surface)
            {
                return true;
            }
        }
        return false;
    }

    bool Claim(Resource* resource, Surface* surface, bool writable)
    {
        Slot* oldest = nullptr;
        for(auto& slot : slots)
        {
            if(!slot.pResource)
            {
                oldest = &slot;
                break;
            }
            if(!slot.Committing && (!oldest || slot.ClaimSeq < oldest->ClaimSeq))
            {
                oldest = &slot;
            }
        }
        if(!oldest)
        {
            return false;
        }
        *oldest = { resource, surface, writable, false, ++sequence };
        return true;
    }

    unsigned Snapshot(Pending& pending)
    {
        unsigned count = 0;
        for(auto& slot : slots)
        {
            if(slot.pResource && !slot.Committing)
            {
                pending[count++] = &slot;
            }
        }
        return count;
    }

  private:
    std::array<Slot, std::tuple_size_v<Pending>> slots{};
    std::uint64_t sequence = 0;
};
} // namespace cxbx::d3d8

#endif
