#include "emulation_runtime.h"
#include "file_handles.h"
#include "object_handles.h"
#include "guest_memory_range.h"

#include <map>
#include <mutex>

namespace NtDll
{
#include "ntdll_emulation.h"
}

namespace
{
struct GuestHandleState
{
    bool published = false;
    bool unbuffered = false;
    std::shared_ptr<EmuDirectoryCursor> cursor;
    void* object = nullptr;
};

// Publish duplicates and retire closed handle numbers under the same lock.
// Directory I/O happens after releasing this lock.
std::map<HANDLE, GuestHandleState> handles;
} // namespace

std::mutex g_EmuGuestHandlesMutex;

bool EmuIsUnbufferedFileHandle(HANDLE handle)
{
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    const auto found = handles.find(handle);
    return found != handles.end() && found->second.unbuffered;
}

void EmuRecordGuestHandle(HANDLE handle, bool unbuffered)
{
    if(!handle || handle == INVALID_HANDLE_VALUE)
    {
        return;
    }
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    handles[handle] = GuestHandleState{ true, unbuffered, nullptr };
}

ULONG EmuGuestHandleCount()
{
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    ULONG count = 0;
    for(const auto& [handle, state] : handles)
    {
        // A borrowed drive may have a directory cursor but is not a guest open.
        count += state.published;
    }
    return count;
}

std::shared_ptr<EmuDirectoryCursor> EmuDirectoryCursorForHandle(HANDLE handle)
{
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    auto& cursor = handles[handle].cursor;
    if(!cursor)
    {
        cursor = std::make_shared<EmuDirectoryCursor>();
    }
    return cursor;
}

bool EmuIsPublishedGuestHandleLocked(HANDLE handle)
{
    const auto found = handles.find(handle);
    return found != handles.end() && found->second.published;
}

void* EmuObjectForHandleLocked(HANDLE handle)
{
    const auto found = handles.find(handle);
    return found == handles.end() ? nullptr : found->second.object;
}

NTSTATUS EmuCloseHostHandleLocked(HANDLE handle)
{
    const NTSTATUS status = NtDll::NtClose(handle);
    if(status == 0)
    {
        const auto retired = handles.extract(handle);
        if(!retired.empty() && retired.mapped().object)
            EmuDropObjectHandleLocked(retired.mapped().object);
    }
    return status;
}

NTSTATUS EmuCloseHostHandle(HANDLE handle)
{
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    return EmuCloseHostHandleLocked(handle);
}

static NTSTATUS DuplicateLocked(HANDLE source, HANDLE* target, DWORD options, bool publish, void* object)
{
    // The guest supplies no desired access mask. Preserve the source rights.
    const NTSTATUS status = NtDll::NtDuplicateObject(GetCurrentProcess(), source, GetCurrentProcess(),
                                                     target, 0, 0, options | DUPLICATE_SAME_ACCESS);
    // Capture the source before writing a potentially reused handle number.
    // DUPLICATE_CLOSE_SOURCE closes it even on failure. Pseudo-handles have
    // no table entry, but a successful duplicate is an ordinary guest handle.
    auto retired = (options & DUPLICATE_CLOSE_SOURCE) ? handles.extract(source) : decltype(handles)::node_type{};
    if(status != 0 || !target || !*target)
    {
        if(!retired.empty() && retired.mapped().object)
            EmuDropObjectHandleLocked(retired.mapped().object);
        return status;
    }
    if(!retired.empty())
    {
        retired.key() = *target;
        retired.mapped().published = true;
        handles.insert(std::move(retired));
        return status;
    }

    try
    {
        GuestHandleState duplicate{};
        if(!(options & DUPLICATE_CLOSE_SOURCE) && GetFileType(*target) == FILE_TYPE_DISK)
        {
            // Duplication can precede the very first enumeration. Associate
            // both handles before either can advance the shared host cursor.
            auto& state = handles[source];
            if(!state.cursor)
            {
                state.cursor = std::make_shared<EmuDirectoryCursor>();
            }
            duplicate = state;
        }
        duplicate.published = publish;
        duplicate.object = object;
        handles[*target] = std::move(duplicate);
        if(object)
            EmuAddObjectHandleLocked(object);
    }
    catch(const std::bad_alloc&)
    {
        NtDll::NtClose(*target);
        *target = nullptr;
        return EmuStatusInsufficientResources;
    }
    return status;
}

NTSTATUS EmuRetainHostHandleLocked(HANDLE source, HANDLE* retained)
{
    // Private duplicates preserve file cursor and buffering state, but
    // neither count in PsQueryStatistics nor hold a guest object reference.
    return DuplicateLocked(source, retained, 0, false, nullptr);
}

NTSTATUS EmuOpenObjectHandleLocked(HANDLE source, HANDLE* target, void* object)
{
    return DuplicateLocked(source, target, 0, true, object);
}

NTSTATUS EmuDuplicateHostHandle(HANDLE source, HANDLE* target, DWORD options)
{
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    return DuplicateLocked(source, target, options, true, EmuObjectForHandleLocked(source));
}
