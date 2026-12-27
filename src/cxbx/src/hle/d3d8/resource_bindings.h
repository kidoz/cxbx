#pragma once

#include <windows.h>
#include <map>
#include <new>
#include <vector>

namespace cxbx::d3d8
{
// Guest locks may be the only copy of a vertex buffer's contents. Keep the
// bytes (and any outstanding pointers to them) alive across other allocations.
// The caller serializes access with the surface container mutex.
class NativeBuffers
{
  public:
    struct Buffer
    {
        void* guest;
        UINT size;
        std::vector<BYTE> bytes;

        BYTE* Lock(UINT offset, UINT length)
        {
            if(offset > size || length > size - offset)
            {
                return nullptr;
            }
            return bytes.data() + offset;
        }
    };

    void Adopt(void* host, void* guest, const BYTE* data, UINT size)
    {
        // Some titles write past the nominal end of a lock. Keep the same
        // padding as the texture containers, outside the reported length.
        constexpr UINT padding = 0x4000;
        Buffer buffer{ guest, size, { data, data + size } };
        buffer.bytes.insert(buffer.bytes.end(), padding, 0xC5);
        buffers.insert_or_assign(host, std::move(buffer));
    }

    Buffer* Find(void* host)
    {
        const auto it = buffers.find(host);
        return it == buffers.end() ? nullptr : &it->second;
    }

    void Forget(void* host, void* guest)
    {
        const auto it = buffers.find(host);
        if(it != buffers.end() && it->second.guest == guest)
        {
            buffers.erase(it);
        }
    }

  private:
    std::map<void*, Buffer> buffers;
};

// Each registration borrows a title-owned span. Only the binding is owned.
struct GuestBuffer
{
    const BYTE* guestData;
    DWORD byteSize;
};

// LINEAR texture metadata serves two purposes: registered resources with guest
// backing need a fresh upload, while host-created linear textures still need
// texel-space coordinate normalization when sampled.
struct LinearTextureLayout
{
    const BYTE* pGuestData;
    DWORD dwPitch;
    DWORD dwWidth;
    DWORD dwHeight;
    DWORD dwBPP;
    bool alphaLuminance;
    bool shadowMap = false;
    bool writableMapping = false;
};

template <class Resource, class Binding>
class ResourceBindings
{
  public:
    Binding* Find(Resource* resource)
    {
        const auto it = bindings.find(resource);
        return it == bindings.end() ? nullptr : &it->second;
    }

    // True only when this is the first registration for the resource.
    bool Set(Resource* resource, Binding binding)
    {
        return bindings.insert_or_assign(resource, binding).second;
    }

    void Forget(Resource* resource)
    {
        bindings.erase(resource);
    }

  private:
    std::map<Resource*, Binding> bindings;
};

template <class Resource>
class RegisteredBuffers : public ResourceBindings<Resource, GuestBuffer>
{
  public:
    // The HLE falls back to copying the container if registration fails.
    void Register(Resource* resource, const void* data, DWORD size)
    {
        try
        {
            this->Set(resource, { static_cast<const BYTE*>(data), size });
        }
        catch(const std::bad_alloc&)
        {
            // Callers check Find before using the live span.
        }
    }
};
} // namespace cxbx::d3d8
