#pragma once

#include <windows.h>
#include <map>
#include <new>

namespace cxbx::d3d8
{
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
