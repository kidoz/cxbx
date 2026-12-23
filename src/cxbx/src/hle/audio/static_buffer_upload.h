#pragma once

#include <cstring>

// Included after the DirectSound declarations. The narrow Lock/Unlock
// contract also lets host tests inject failures without a sound device.
namespace cxbx::audio
{
template <typename Buffer>
HRESULT UploadPcmRegion(Buffer* host, const BYTE* data, DWORD hostBytes, DWORD offset = 0)
{
    if(!host || !data || !hostBytes)
    {
        return DSERR_INVALIDPARAM;
    }
    PVOID first = NULL;
    PVOID second = NULL;
    DWORD firstBytes = 0;
    DWORD secondBytes = 0;
    HRESULT result = host->Lock(
        offset, hostBytes, &first, &firstBytes, &second, &secondBytes, 0);
    if(FAILED(result))
    {
        return result;
    }

    if(first == nullptr || firstBytes > hostBytes || secondBytes != hostBytes - firstBytes ||
       (secondBytes != 0 && second == nullptr))
    {
        host->Unlock(first, firstBytes, second, secondBytes);
        return DSERR_BUFFERLOST;
    }

    std::memcpy(first, data, firstBytes);
    if(secondBytes != 0)
    {
        std::memcpy(second, data + firstBytes, secondBytes);
    }
    return host->Unlock(first, firstBytes, second, secondBytes);
}
} // namespace cxbx::audio
