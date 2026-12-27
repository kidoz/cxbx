#include "emulation_runtime.h"
#include "file_handles.h"
#include "object_handles.h"
#include "guest_handle_table.h"
#include "guest_memory_range.h"

#include <map>
#include <mutex>

#include "win32/native_sync.h"
using cxbx::platform::NativeSync;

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
struct SyncResource : EmuSyncIdentity
{
    NativeSync native{};
    std::uint32_t traceId = 0;

    ~SyncResource()
    {
        if(native.handle)
        {
            native.Close();
        }
    }
};

using SyncTable = cxbx::kernel::GuestHandleTable<SyncResource>;
cxbx::kernel::GuestObjectNames<SyncResource> names;
SyncTable syncHandles;
// Protected by g_EmuGuestHandlesMutex. Never recycle an ID within a run.
std::uint64_t nextResource = 1;
constexpr NTSTATUS InvalidHandle = static_cast<NTSTATUS>(0xC0000008);

SyncTable::Id GuestId(HANDLE handle)
{
    return static_cast<SyncTable::Id>(reinterpret_cast<std::uintptr_t>(handle));
}

NTSTATUS PublishLocked(SyncTable::Entry entry, HANDLE* target, cxbx::kernel::SyncTrace* trace = nullptr)
{
    const auto identity = entry.resource->traceId;
    const auto id = syncHandles.Insert(std::move(entry));
    *target = reinterpret_cast<HANDLE>(id);
    if(trace && id)
    {
        trace->Operand(reinterpret_cast<HANDLE>(id), identity);
    }
    return id ? 0 : EmuStatusInsufficientResources;
}
} // namespace

std::mutex g_EmuGuestHandlesMutex;

NTSTATUS EmuCreateSyncHandle(HANDLE* handle, cxbx::kernel::SyncKind kind, std::string_view name, ULONG flags, LONG initial, LONG typeOrLimit, cxbx::kernel::SyncTrace* trace)
{
    using cxbx::kernel::SyncKind;
    constexpr NTSTATUS invalidParameter = static_cast<NTSTATUS>(0xc000000du);
    try
    {
        auto resource = std::make_shared<SyncResource>();
        resource->kind = kind;
        switch(kind)
        {
            case SyncKind::Event:
                if(typeOrLimit != 0 && typeOrLimit != 1)
                {
                    return invalidParameter;
                }
                resource->native = NativeSync::Event(typeOrLimit == 0, initial != 0);
                break;
            case SyncKind::Semaphore:
                if(!cxbx::kernel::ValidSemaphore(initial, typeOrLimit))
                {
                    return invalidParameter;
                }
                resource->native = NativeSync::Semaphore(initial, typeOrLimit);
                break;
            case SyncKind::Mutant:
                resource->native = NativeSync::Mutant(initial != 0);
                break;
        }
        if(!resource->native.handle)
        {
            return EmuStatusInsufficientResources;
        }
        const std::lock_guard lock(g_EmuGuestHandlesMutex);
        const auto status = names.InsertOrOpen(name, flags, resource);
        if(status && status != cxbx::kernel::ObjectNameExists)
        {
            return static_cast<NTSTATUS>(status);
        }
        if(!resource->traceId && nextResource <= UINT32_MAX)
        {
            resource->traceId = static_cast<std::uint32_t>(nextResource++);
        }
        const auto result = PublishLocked({ std::move(resource) }, handle, trace);
        return result ? result : static_cast<NTSTATUS>(status);
    }
    catch(const std::bad_alloc&)
    {
        return EmuStatusInsufficientResources;
    }
}

std::shared_ptr<void> EmuPinSyncHandle(HANDLE handle, cxbx::kernel::SyncKind kind, std::uint32_t* resourceId)
{
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    const auto resource = syncHandles.Pin(GuestId(handle));
    if(!resource || resource->kind != kind)
    {
        return {};
    }
    if(resourceId)
    {
        *resourceId = resource->traceId;
    }
    return { resource, resource->native.handle };
}

bool EmuSignalGuestEvent(HANDLE handle, std::uint32_t* resourceId)
{
    using namespace cxbx::kernel;
    SyncTrace trace(SyncOp::InternalSet, nullptr);
    std::uint32_t identity = 0;
    const auto event = EmuPinSyncHandle(handle, SyncKind::Event, &identity);
    trace.Operand(handle, identity);
    const auto status = event ? NativeSync{ event.get() }.Set() : InvalidHandle;
    trace.End(event ? SyncStage::Native : SyncStage::Lookup, status);
    if(resourceId)
    {
        *resourceId = identity;
    }
    return status == 0;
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

HANDLE EmuWaitSourceLocked(HANDLE handle, std::shared_ptr<void>& owner, std::uint32_t& resourceId)
{
    if(handle == GetCurrentProcess() || handle == GetCurrentThread())
        return handle;
    if(SyncTable::ContainsId(GuestId(handle)))
    {
        const auto resource = syncHandles.Pin(GuestId(handle));
        if(!resource)
        {
            return nullptr;
        }
        resourceId = resource->traceId;
        owner = std::shared_ptr<void>(resource, resource->native.handle);
        return owner.get();
    }
    const auto found = handles.find(handle);
    return found != handles.end() && found->second.published ? handle : nullptr;
}

EmuSyncIdentity* EmuRetainedSyncLocked(HANDLE source)
{
    const auto* entry = syncHandles.Find(GuestId(source), true);
    return entry && !entry->published ? entry->resource.get() : nullptr;
}

NTSTATUS EmuRetainNamedSyncLocked(std::string_view name, ULONG flags, HANDLE* retained)
{
    const auto resource = names.Find(name, flags);
    if(!resource)
    {
        return static_cast<NTSTATUS>(0xc0000034u);
    }
    return PublishLocked({ resource, nullptr, false }, retained);
}

void* EmuObjectForHandleLocked(HANDLE handle)
{
    if(const auto* entry = syncHandles.Find(GuestId(handle)))
        return entry->resource->body;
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
    const NTSTATUS status = NativeSync{ handle }.Close();
    if(status == 0)
    {
        const auto retired = handles.extract(handle);
        if(!retired.empty() && retired.mapped().object)
            EmuDropObjectHandleLocked(retired.mapped().object);
    }
    return status;
}

NTSTATUS EmuCloseHostHandle(HANDLE handle, cxbx::kernel::SyncTrace* trace)
{
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    const bool managed = SyncTable::ContainsId(GuestId(handle));
    const auto* entry = managed ? syncHandles.Find(GuestId(handle)) : nullptr;
    if(trace)
    {
        trace->Operand(handle, entry ? entry->resource->traceId : 0);
    }
    if(managed && !entry)
    {
        return InvalidHandle;
    }
    return EmuCloseHostHandleLocked(handle);
}

static NTSTATUS DuplicateLocked(HANDLE source, HANDLE* target, DWORD options, bool publish, void* object, cxbx::kernel::SyncTrace* trace = nullptr)
{
    if(SyncTable::ContainsId(GuestId(source)))
    {
        // Only an object-manager reopen may use a private retained source.
        const auto* entry = syncHandles.Find(GuestId(source), object && publish);
        if(!entry || !target)
            return InvalidHandle;
        try
        {
            const NTSTATUS status = PublishLocked({ entry->resource, object, publish }, target, trace);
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
    const NTSTATUS status = NativeSync{ source }.Duplicate(target, options);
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
        NativeSync{ *target }.Close();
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
    if(!SyncTable::ContainsId(GuestId(source)))
    {
        return DuplicateLocked(source, target, 0, true, object);
    }
    using namespace cxbx::kernel;
    SyncTrace trace(SyncOp::OpenObject, nullptr);
    const auto status = DuplicateLocked(source, target, 0, true, object, &trace);
    trace.End(SyncStage::Publish, status);
    return status;
}

NTSTATUS EmuDuplicateHostHandle(HANDLE source, HANDLE* target, DWORD options, cxbx::kernel::SyncTrace* trace)
{
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    const bool managed = SyncTable::ContainsId(GuestId(source));
    const auto* entry = managed ? syncHandles.Find(GuestId(source)) : nullptr;
    const auto identity = entry ? entry->resource->traceId : 0;
    if(trace)
    {
        trace->Operand(source, identity);
    }
    if(!managed)
    {
        return DuplicateLocked(source, target, options, true, EmuObjectForHandleLocked(source));
    }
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
        {
            EmuAddObjectHandleLocked(entry->object);
        }
        if(trace)
        {
            trace->Operand(reinterpret_cast<HANDLE>(id), identity);
        }
        return 0;
    }
    catch(const std::bad_alloc&)
    {
        *target = nullptr;
        return EmuStatusInsufficientResources;
    }
}
