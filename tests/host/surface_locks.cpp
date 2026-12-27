// SPDX-License-Identifier: MIT
#include "surface_locks.h"
#include "yuy2_textures.h"

int main()
{
    using Locks = cxbx::d3d8::SurfaceLocks<int, int>;
    Locks locks;
    Locks::Pending pending{};
    int keys[17]{};
    for(unsigned i = 0; i < pending.size(); ++i)
    {
        if(!locks.Claim(keys + i, keys + i, true))
        {
            return 1;
        }
    }
    if(locks.Snapshot(pending) != pending.size())
    {
        return 2;
    }
    pending[0]->Committing = true;
    if(!locks.Claim(keys + 8, keys + 8, false) || !locks.Served(keys) ||
       locks.Find(keys + 1) || locks.Find(keys + 8) != pending[1] || pending[1]->Writable)
    {
        return 3;
    }
    for(auto* slot : pending)
    {
        slot->Committing = true;
    }
    if(locks.Claim(keys + 9, keys + 9, true) || locks.Snapshot(pending) || !locks.Find(keys))
    {
        return 4;
    }
    *pending[5] = {};
    if(!locks.Claim(keys + 9, keys + 9, true) || locks.Snapshot(pending) != 1 ||
       pending[0] != locks.Find(keys + 9))
    {
        return 5;
    }

    cxbx::d3d8::Yuy2Textures<int> textures;
    for(unsigned i = 0; i < 16; ++i)
    {
        auto* entry = textures.FindOrFree(keys + i);
        if(!entry || entry->pHandle)
        {
            return 6;
        }
        entry->pHandle = keys + i;
    }
    if(textures.FindOrFree(keys + 16))
    {
        return 7;
    }
    *textures.Find(keys) = {};
    return textures.FindOrFree(keys + 1) == textures.Find(keys + 1) &&
                   textures.FindOrFree(keys + 16) == textures.Find(nullptr)
               ? 0
               : 8;
}
