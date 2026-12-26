#define _XBOXKRNL_LOCAL_
#include "dsound_buffer.h"
#include "../kernel/object_handles.h"

namespace cxbx::dsound
{
HRESULT SetHostNotifications(XTL::IDirectSoundBuffer* host, DWORD count, const XTL::DSBPOSITIONNOTIFY* entries)
{
    XTL::IDirectSoundNotify* notify = nullptr;
    HRESULT result = host->QueryInterface(XTL::IID_IDirectSoundNotify, reinterpret_cast<void**>(&notify));
    if(SUCCEEDED(result))
    {
        result = notify->SetNotificationPositions(count, entries);
        notify->Release();
    }
    return result;
}

HRESULT ReplaceNotifications(XTL::X_CDirectSoundBuffer& buffer, DWORD dwNotifyCount, const XTL::DSBPOSITIONNOTIFY* paNotifies)
{
    std::unique_ptr<XTL::BufferNotifications> pending;
    if(dwNotifyCount != 0)
    {
        pending.reset(new(std::nothrow) XTL::BufferNotifications());
        if(!pending)
        {
            return E_OUTOFMEMORY;
        }
        pending->entries.reset(new(std::nothrow) XTL::DSBPOSITIONNOTIFY[dwNotifyCount]);
        if(!pending->entries)
        {
            return E_OUTOFMEMORY;
        }
        for(DWORD i = 0; i < dwNotifyCount; ++i)
        {
            auto& entry = pending->entries[i];
            entry.dwOffset = paNotifies[i].dwOffset;
            const auto event = EmuPinSyncHandle(paNotifies[i].hEventNotify);
            if(!event || !DuplicateHandle(GetCurrentProcess(), event.get(), GetCurrentProcess(),
                                          &entry.hEventNotify, 0, FALSE, DUPLICATE_SAME_ACCESS))
            {
                return DSERR_INVALIDPARAM;
            }
            ++pending->count;
        }
    }

    const HRESULT result = SetHostNotifications(buffer.EmuDirectSoundBuffer8, dwNotifyCount,
                                                pending ? pending->entries.get() : nullptr);
    if(SUCCEEDED(result))
    {
        buffer.EmuNotifications = std::move(pending);
    }
    return result;
}

HRESULT RestoreNotifications(XTL::IDirectSoundBuffer* host, const XTL::BufferNotifications& saved, DWORD size)
{
    // Marks outside a shorter region remain registered on the voice. They
    // become active again when a later region includes their offset.
    auto active = std::unique_ptr<XTL::DSBPOSITIONNOTIFY[]>(new(std::nothrow) XTL::DSBPOSITIONNOTIFY[saved.count]);
    if(!active)
    {
        return E_OUTOFMEMORY;
    }
    DWORD count = 0;
    for(DWORD i = 0; i < saved.count; ++i)
    {
        const auto& entry = saved.entries[i];
        if(entry.dwOffset == DSBPN_OFFSETSTOP || entry.dwOffset < size)
        {
            active[count++] = entry;
        }
    }
    return count == 0 ? DS_OK : SetHostNotifications(host, count, active.get());
}

HRESULT ResumeBuffer(XTL::X_CDirectSoundBuffer& buffer)
{
    if(buffer.EmuPausedStatus == 0 || !buffer.EmuDirectSoundBuffer8)
    {
        return DS_OK;
    }
    const HRESULT result = buffer.EmuDirectSoundBuffer8->Play(
        0, 0, buffer.EmuPausedStatus & DSBSTATUS_LOOPING ? DSBPLAY_LOOPING : 0);
    if(SUCCEEDED(result))
    {
        buffer.EmuPausedStatus = 0;
        buffer.EmuSynchPlayback = false;
    }
    return result;
}

// Xbox buffer memory is CPU-visible, so the guest-side IDirectSoundBuffer::
// Unlock is a call-free no-op we cannot signature (see DSound.1.0.5849.inl)
// -- the host lock from a previous EmuIDirectSoundBuffer8_Lock is therefore
// never released by the title. Mirror the surface/texture LockRect pattern:
// remember each buffer's outstanding host lock and release it on the NEXT
// Lock of that buffer (the data commits one cycle late, which host DSound
// tolerates for the ring-update pattern titles use).
struct EmuBufferLockRecord
{
    XTL::IDirectSoundBuffer* pBuffer;
    PVOID pv1;
    DWORD cb1;
    PVOID pv2;
    DWORD cb2;
};
static EmuBufferLockRecord g_EmuBufferLocks[16]{};

void EmuBufferUnlockPrevious(XTL::IDirectSoundBuffer* pBuffer)
{
    // A NULL argument would otherwise "match" every EMPTY record (their
    // pBuffer is 0) and Unlock would be called on NULL.
    if(pBuffer == NULL)
    {
        return;
    }

    for(auto& record : g_EmuBufferLocks)
    {
        if(record.pBuffer == pBuffer)
        {
            pBuffer->Unlock(record.pv1, record.cb1,
                            record.pv2, record.cb2);
            record.pBuffer = 0;
            return;
        }
    }
}

void EmuBufferRecordLock(XTL::IDirectSoundBuffer* pBuffer, PVOID pv1, DWORD cb1, PVOID pv2, DWORD cb2)
{
    for(auto& record : g_EmuBufferLocks)
    {
        if(record.pBuffer == 0)
        {
            record = { pBuffer, pv1, cb1, pv2, cb2 };
            return;
        }
    }
}
} // namespace cxbx::dsound
