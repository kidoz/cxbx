#include "emulation_runtime.h"
#include "file_handles.h"
#include "object_handles.h"
#include "guest_handle_table.h"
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
using SyncTable = cxbx::kernel::GuestHandleTable<void>;
SyncTable syncHandles;
constexpr NTSTATUS InvalidHandle = static_cast<NTSTATUS>(0xC0000008);

SyncTable::Id GuestId(HANDLE handle)
{
    return static_cast<SyncTable::Id>(reinterpret_cast<std::uintptr_t>(handle));
}

NTSTATUS PublishLocked(SyncTable::Entry entry, HANDLE* target)
{
    const auto id = syncHandles.Insert(std::move(entry));
    *target = reinterpret_cast<HANDLE>(id);
    return id ? 0 : EmuStatusInsufficientResources;
}
} // namespace

std::mutex g_EmuGuestHandlesMutex;

NTSTATUS EmuPublishSyncHandle(HANDLE* handle)
{
    if(!handle || !*handle)
        return InvalidHandle;
    const auto native = std::exchange(*handle, nullptr);
    try
    {
        std::shared_ptr<void> owner(native, CloseHandle);
        const std::lock_guard lock(g_EmuGuestHandlesMutex);
        return PublishLocked({ std::move(owner) }, handle);
    }
    catch(const std::bad_alloc&)
    {
        return EmuStatusInsufficientResources;
    }
}

std::shared_ptr<void> EmuPinSyncHandle(HANDLE handle)
{
    if(!handle)
        return {};
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    return syncHandles.Pin(GuestId(handle));
}

bool EmuSignalGuestEvent(HANDLE handle)
{
    const auto event = EmuPinSyncHandle(handle);
    return event && SetEvent(event.get());
}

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
    ULONG count = syncHandles.PublishedCount();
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

HANDLE EmuWaitSourceLocked(HANDLE handle, std::shared_ptr<void>& owner)
{
    if(handle == GetCurrentProcess() || handle == GetCurrentThread())
        return handle;
    if(SyncTable::ContainsId(GuestId(handle)))
    {
        owner = syncHandles.Pin(GuestId(handle));
        return owner.get();
    }
    const auto found = handles.find(handle);
    return found != handles.end() && found->second.published ? handle : nullptr;
}

void* EmuObjectForHandleLocked(HANDLE handle)
{
    if(const auto* entry = syncHandles.Find(GuestId(handle)))
        return entry->object;
    const auto found = handles.find(handle);
    return found == handles.end() ? nullptr : found->second.object;
}

NTSTATUS EmuCloseHostHandleLocked(HANDLE handle)
{
    if(SyncTable::ContainsId(GuestId(handle)))
    {
        const auto retired = syncHandles.Remove(GuestId(handle));
        if(retired.object)
            EmuDropObjectHandleLocked(retired.object);
        return retired.resource ? 0 : InvalidHandle;
    }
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
    if(SyncTable::ContainsId(GuestId(handle)) && !syncHandles.Find(GuestId(handle)))
        return InvalidHandle;
    return EmuCloseHostHandleLocked(handle);
}

static NTSTATUS DuplicateLocked(HANDLE source, HANDLE* target, DWORD options, bool publish, void* object)
{
    if(SyncTable::ContainsId(GuestId(source)))
    {
        // Only an object-manager reopen may use a private retained source.
        const auto* entry = syncHandles.Find(GuestId(source), object && publish);
        if(!entry || !target)
            return InvalidHandle;
        try
        {
            const NTSTATUS status = PublishLocked({ entry->resource, object, publish }, target);
            if(status == 0 && object)
                EmuAddObjectHandleLocked(object);
            return status;
        }
        catch(const std::bad_alloc&)
        {
            return EmuStatusInsufficientResources;
        }
    }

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
    if(!SyncTable::ContainsId(GuestId(source)))
        return DuplicateLocked(source, target, options, true, EmuObjectForHandleLocked(source));

    const auto* entry = syncHandles.Find(GuestId(source));
    if(!entry)
        return InvalidHandle;
    const bool transfer = (options & DUPLICATE_CLOSE_SOURCE) != 0;
    if(!target)
    {
        if(transfer)
            EmuCloseHostHandleLocked(source);
        return InvalidHandle;
    }
    try
    {
        const auto id = syncHandles.Duplicate(GuestId(source), transfer);
        *target = reinterpret_cast<HANDLE>(id);
        if(!id)
            return EmuStatusInsufficientResources;
        if(!transfer && entry->object)
            EmuAddObjectHandleLocked(entry->object);
        return 0;
    }
    catch(const std::bad_alloc&)
    {
        *target = nullptr;
        return EmuStatusInsufficientResources;
    }
}
