#pragma once

#include "dsound_voice.h"

namespace XTL
{
// A guest can reuse its descriptor array or close its event handles once
// registration returns. Keep independent references across host resizes.
struct BufferNotifications
{
    std::unique_ptr<DSBPOSITIONNOTIFY[]> entries;
    DWORD count = 0;

    ~BufferNotifications()
    {
        for(DWORD i = 0; i < count; ++i)
        {
            CloseHandle(entries[i].hEventNotify);
        }
    }
};
} // namespace XTL

namespace cxbx::dsound
{
HRESULT SetHostNotifications(XTL::IDirectSoundBuffer* host, DWORD count, const XTL::DSBPOSITIONNOTIFY* entries);
HRESULT ReplaceNotifications(XTL::X_CDirectSoundBuffer& buffer, DWORD dwNotifyCount, const XTL::DSBPOSITIONNOTIFY* paNotifies);
HRESULT RestoreNotifications(XTL::IDirectSoundBuffer* host, const XTL::BufferNotifications& saved, DWORD size);
HRESULT ResumeBuffer(XTL::X_CDirectSoundBuffer& buffer);
} // namespace cxbx::dsound
