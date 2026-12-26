#pragma once

#include <algorithm>
#include <memory>
#include <vector>
#include <windows.h>

namespace cxbx::d3d8
{
// A guest lock cookie is not a native interface. Track host identities
// independently from the guest wrappers the HLE is responsible for deleting.
template <class Resource>
class ResourceRegistry
{
  public:
    bool KnowsHost(void* host) const
    {
        return std::find(hosts.begin(), hosts.end(), host) != hosts.end();
    }

    bool Owns(const Resource* guest) const
    {
        return std::find(guests.begin(), guests.end(), guest) != guests.end();
    }

    void RememberHost(void* host)
    {
        if(host && !KnowsHost(host))
        {
            hosts.push_back(host);
        }
    }

    void RememberGuest(Resource* guest)
    {
        if(guest)
        {
            guests.push_back(guest);
        }
    }

    void ForgetHost(void* host)
    {
        std::erase(hosts, host);
    }

    bool ForgetGuest(Resource* guest)
    {
        return std::erase(guests, guest) != 0;
    }

    template <class Native, class Guest>
    HRESULT PublishTexture(HRESULT result, Native* native, Guest** output)
    {
        return Publish(result, native, output, &Guest::EmuBaseTexture8);
    }

    template <class Native, class Guest>
    HRESULT PublishSurface(HRESULT result, Native* native, Guest** output)
    {
        return Publish(result, native, output, &Guest::EmuSurface8);
    }

  private:
    // Only expose the new resource once the wrapper and both registry
    // entries are available. Roll back ownership on allocation failure.
    template <class Native, class Guest, class Member>
    HRESULT Publish(HRESULT result, Native* native, Guest** output, Member member)
    {
        *output = nullptr;
        if(FAILED(result) || !native)
        {
            return FAILED(result) ? result : E_FAIL;
        }
        try
        {
            auto wrapper = std::make_unique<Guest>();
            wrapper.get()->*member = native;
            RememberGuest(wrapper.get());
            try
            {
                RememberHost(native);
            }
            catch(...)
            {
                guests.pop_back();
                throw;
            }
            *output = wrapper.release();
            return result;
        }
        catch(...)
        {
            native->Release();
            return E_OUTOFMEMORY;
        }
    }

    std::vector<void*> hosts;
    std::vector<Resource*> guests;
};
} // namespace cxbx::d3d8
