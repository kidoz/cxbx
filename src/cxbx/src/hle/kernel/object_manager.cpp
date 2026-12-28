#define _XBOXKRNL_LOCAL_
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
}

#include "win32/native_thread.h"
#include "win32/native_sync.h"
#include "fs_emulation.h"
#include "guest_memory_range.h"
#include "guest_object_name.h"
#include "object_handles.h"
#include "object_manager.h"

#include <map>
#include <memory>
#include <new>

namespace
{
struct EmuObjectHeader
{
    LONG PointerCount;
    LONG HandleCount;
    PVOID Type;
    ULONG Flags;
};

struct EmuThreadObjectHeader
{
    EmuObjectHeader Header;
    xboxkrnl::ETHREAD Thread;
};

constexpr NTSTATUS InvalidHandle = static_cast<NTSTATUS>(0xC0000008);
constexpr NTSTATUS InvalidParameter = static_cast<NTSTATUS>(0xC000000D);
constexpr NTSTATUS TypeMismatch = static_cast<NTSTATUS>(0xC0000024);
constexpr NTSTATUS InvalidName = static_cast<NTSTATUS>(0xC0000033);
constexpr ULONG GenericMagic = 0x4F626A48;
constexpr ULONG ThreadMagic = 0x54687264;
static_assert(sizeof(EmuObjectHeader) == 16);
static_assert(offsetof(EmuThreadObjectHeader, Thread) == sizeof(EmuObjectHeader));

// Host lock and CRT temporaries must be destroyed before restoring guest FS.
struct HostScope
{
    HostScope() { EmuSwapFS(); }
    ~HostScope() { EmuSwapFS(); }
};

struct Object
{
    std::unique_ptr<BYTE[]> storage;
    std::string name;
    HANDLE source = nullptr;

    EmuObjectHeader& Header() const
    {
        return *reinterpret_cast<EmuObjectHeader*>(storage.get());
    }
};

// The guest object body follows its 16-byte header. Keep the allocation
// and private backing handle until the last pointer AND handle are gone.
std::map<void*, Object> objects;
std::map<std::string, void*> names;

bool IsThreadType(void* type)
{
    return type && (type == xboxkrnl::PsThreadObjectType || type == &xboxkrnl::PsThreadObjectType);
}

bool Matches(const EmuObjectHeader& header, void* type)
{
    return !type || type == header.Type || (header.Flags == ThreadMagic && IsThreadType(type));
}

void RemoveName(void* body, Object& object)
{
    const auto entry = names.find(object.name);
    if(entry != names.end() && entry->second == body)
        names.erase(entry);
    object.name.clear();
}

void Collect(void* body, Object& object)
{
    if(object.Header().PointerCount || object.Header().HandleCount)
        return;

    RemoveName(body, object);
    if(object.source)
    {
        if(auto* identity = EmuRetainedSyncLocked(object.source))
        {
            identity->body = nullptr;
        }
        EmuCloseHostHandleLocked(object.source);
    }
    objects.erase(body);
}

static_assert(offsetof(xboxkrnl::KTHREAD, SignalState) == 4);
static_assert(offsetof(xboxkrnl::KTHREAD, TlsData) == 0x28);
static_assert(offsetof(xboxkrnl::ETHREAD, ExitStatus) == 0x120);
static_assert(offsetof(xboxkrnl::ETHREAD, UniqueThread) == 0x12C);

// Native XAPI GetExitCodeThread reads the dispatcher state and exit
// status directly from the referenced ETHREAD. Sample the retained
// handle, which remains valid after the worker leaves the TLS registry.
void RefreshThreadStatus(Object& object)
{
    auto& thread = reinterpret_cast<EmuThreadObjectHeader*>(object.storage.get())->Thread;
    if(thread.Tcb.SignalState)
        return;

    LONGLONG poll = 0;
    DWORD status = 0;
    if(cxbx::platform::NativeSync{ object.source }.Wait(false, &poll) == STATUS_SUCCESS &&
       cxbx::platform::NativeThread{ object.source }.ExitCode(&status))
    {
        thread.ExitStatus = status;
        thread.Tcb.SignalState = 1;
    }
}

NTSTATUS Allocate(void* type, ULONG size, void** body, std::string name, HANDLE source = nullptr)
{
    const bool thread = source && IsThreadType(type);
    if(size > SIZE_MAX - sizeof(EmuObjectHeader))
        return EmuStatusInsufficientResources;
    const auto bytes = thread ? sizeof(EmuThreadObjectHeader) : sizeof(EmuObjectHeader) + (size ? size : sizeof(ULONGLONG));
    Object object{ std::make_unique<BYTE[]>(bytes), std::move(name), source };
    object.Header() = { 1, 0, type, thread ? ThreadMagic : GenericMagic };
    if(thread)
    {
        auto* entry = reinterpret_cast<EmuThreadObjectHeader*>(object.storage.get());
        entry->Thread.UniqueThread = cxbx::platform::NativeThread{ source }.Id();
        RefreshThreadStatus(object);
    }
    void* address = object.storage.get() + sizeof(EmuObjectHeader);
    objects.emplace(address, std::move(object));
    *body = address;
    return STATUS_SUCCESS;
}

NTSTATUS Reference(void* body, void* type, void** result)
{
    const auto entry = objects.find(body);
    if(entry == objects.end())
        return InvalidParameter;
    auto& header = entry->second.Header();
    if(!Matches(header, type))
        return TypeMismatch;
    if(header.Flags == ThreadMagic)
        RefreshThreadStatus(entry->second);
    ++header.PointerCount;
    if(result)
        *result = body;
    return STATUS_SUCCESS;
}

void* SyncType(cxbx::kernel::SyncKind kind)
{
    using cxbx::kernel::SyncKind;
    switch(kind)
    {
        case SyncKind::Event: return xboxkrnl::ExEventObjectType;
        case SyncKind::Mutant: return xboxkrnl::ExMutantObjectType;
        case SyncKind::Semaphore: return xboxkrnl::ExSemaphoreObjectType;
    }
    return nullptr;
}

// Consume one private source. Only a new body takes ownership of it.
NTSTATUS ReferenceSource(HANDLE source, void* type, void** result)
{
    auto* identity = EmuRetainedSyncLocked(source);
    if(identity && identity->body)
    {
        const auto status = Reference(identity->body, type, result);
        EmuCloseHostHandleLocked(source);
        return status;
    }
    const auto actual = identity ? SyncType(identity->kind) : type;
    if((type && type != actual) || (IsThreadType(actual) && !cxbx::platform::NativeThread{ source }.Id()))
    {
        EmuCloseHostHandleLocked(source);
        return TypeMismatch;
    }
    try
    {
        const auto status = Allocate(actual, 0, result, {}, source);
        if(status != STATUS_SUCCESS)
        {
            EmuCloseHostHandleLocked(source);
        }
        else if(identity)
        {
            identity->body = *result;
        }
        return status;
    }
    catch(const std::bad_alloc&)
    {
        EmuCloseHostHandleLocked(source);
        return EmuStatusInsufficientResources;
    }
}

NTSTATUS Open(void* body, Object& object, HANDLE* handle)
{
    // Only objects created without a native source need a stand-in event.
    // Always duplicate the private source, never a guest-owned handle number.
    if(!object.source)
    {
        object.source = cxbx::platform::NativeSync::Event(true, false).handle;
        if(!object.source)
            return EmuStatusInsufficientResources;
    }
    return EmuOpenObjectHandleLocked(object.source, handle, body);
}
} // namespace

void EmuAddObjectHandleLocked(void* body)
{
    ++objects.at(body).Header().HandleCount;
}

void EmuDropObjectHandleLocked(void* body)
{
    auto& object = objects.at(body);
    --object.Header().HandleCount;
    Collect(body, object);
}

HANDLE EmuReferencedThreadHandle(xboxkrnl::PKTHREAD thread)
{
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    const auto entry = objects.find(thread);
    if(entry == objects.end() || entry->second.Header().Flags != ThreadMagic)
        return nullptr;
    return entry->second.source;
}

extern "C" NTSTATUS NTAPI EmuObReferenceObjectByHandle(HANDLE handle, PVOID type, PVOID* result)
{
    if(!result)
        return InvalidHandle;
    *result = nullptr;
    if(!handle || handle == INVALID_HANDLE_VALUE || handle == reinterpret_cast<HANDLE>(100000))
        return InvalidHandle;
    if(handle == GetCurrentThread())
    {
        if(type && !IsThreadType(type))
            return TypeMismatch;
        *result = EmuGetCurrentThread();
        return STATUS_SUCCESS;
    }

    HostScope host;
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    if(void* body = EmuObjectForHandleLocked(handle))
        return Reference(body, type, result);

    HANDLE source = nullptr;
    const auto status = EmuRetainHostHandleLocked(handle, &source);
    return status == STATUS_SUCCESS ? ReferenceSource(source, type, result) : status;
}

extern "C" NTSTATUS NTAPI EmuObCreateObject(PVOID type, xboxkrnl::POBJECT_ATTRIBUTES attributes, ULONG size, PVOID* result)
{
    if(!result || !type)
        return InvalidParameter;
    *result = nullptr;
    HostScope host;
    try
    {
        std::string name;
        if(attributes)
            EmuObjectStringToStdString(attributes->ObjectName, &name);
        const std::lock_guard lock(g_EmuGuestHandlesMutex);
        return Allocate(type, size, result, std::move(name));
    }
    catch(const std::bad_alloc&)
    {
        return EmuStatusInsufficientResources;
    }
}

extern "C" NTSTATUS NTAPI EmuObInsertObject(PVOID body, xboxkrnl::POBJECT_ATTRIBUTES attributes,
                                            ULONG bias, PHANDLE handle)
{
    HostScope host;
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    const auto entry = objects.find(body);
    if(entry == objects.end() || entry->second.Header().PointerCount <= 0)
        return InvalidParameter;
    auto& object = entry->second;
    if(handle)
        *handle = INVALID_HANDLE_VALUE;
    if(bias > static_cast<ULONG>(LONG_MAX - object.Header().PointerCount))
    {
        --object.Header().PointerCount;
        Collect(body, object);
        return InvalidParameter;
    }
    NTSTATUS status = STATUS_SUCCESS;
    bool inserted = false;
    try
    {
        std::string name;
        if(!attributes || !EmuObjectStringToStdString(attributes->ObjectName, &name))
            name = object.name;
        if(!name.empty())
        {
            if(!cxbx::kernel::IsValidObjectName(name) && !cxbx::kernel::IsValidSymbolicLinkName(name))
                status = InvalidName;
            else
            {
                const auto [existing, added] = names.emplace(name, body);
                if(!added && existing->second != body)
                    status = STATUS_OBJECT_NAME_COLLISION;
                else if(added)
                {
                    if(name != object.name)
                        RemoveName(body, object);
                    object.name = std::move(name);
                    inserted = true;
                }
            }
        }
        if(status == STATUS_SUCCESS && handle)
            status = Open(body, object, handle);
    }
    catch(const std::bad_alloc&)
    {
        status = EmuStatusInsufficientResources;
    }

    // Insertion consumes the creation reference, including on failure.
    if(status == STATUS_SUCCESS)
        object.Header().PointerCount += bias;
    else if(inserted)
        RemoveName(body, object);
    --object.Header().PointerCount;
    Collect(body, object);
    return status;
}

extern "C" VOID NTAPI EmuObMakeTemporaryObject(PVOID body)
{
    HostScope host;
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    const auto entry = objects.find(body);
    if(entry != objects.end())
        RemoveName(body, entry->second);
}

extern "C" NTSTATUS NTAPI EmuObOpenObjectByPointer(PVOID body, PVOID type, PHANDLE handle)
{
    if(!handle)
        return InvalidParameter;
    *handle = INVALID_HANDLE_VALUE;
    HostScope host;
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    if(body == EmuGetCurrentThread())
        return !type || IsThreadType(type) ? EmuOpenObjectHandleLocked(GetCurrentThread(), handle, nullptr) : TypeMismatch;
    const auto entry = objects.find(body);
    if(entry == objects.end())
        return InvalidParameter;
    if(!Matches(entry->second.Header(), type))
        return TypeMismatch;
    return Open(body, entry->second, handle);
}

extern "C" VOID __fastcall EmuObfDereferenceObject(PVOID body)
{
    if(!body || body == EmuGetCurrentThread())
        return;
    HostScope host;
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    const auto entry = objects.find(body);
    if(entry == objects.end())
        return;
    auto& object = entry->second;
    if(object.Header().PointerCount > 0)
        --object.Header().PointerCount;
    Collect(body, object);
}

extern "C" NTSTATUS NTAPI EmuObReferenceObjectByPointer(PVOID body, PVOID type)
{
    if(!body)
        return InvalidParameter;
    if(body == EmuGetCurrentThread())
        return !type || IsThreadType(type) ? STATUS_SUCCESS : TypeMismatch;
    HostScope host;
    const std::lock_guard lock(g_EmuGuestHandlesMutex);
    return Reference(body, type, nullptr);
}

extern "C" VOID __fastcall EmuObfReferenceObject(PVOID body)
{
    EmuObReferenceObjectByPointer(body, nullptr);
}

extern "C" NTSTATUS NTAPI EmuObReferenceObjectByName(xboxkrnl::PSTRING objectName, ULONG flags, PVOID type, PVOID, PVOID* result)
{
    if(!result)
        return InvalidParameter;
    *result = nullptr;
    HostScope host;
    try
    {
        std::string name;
        if(!EmuObjectStringToStdString(objectName, &name))
            return InvalidName;
        const std::lock_guard lock(g_EmuGuestHandlesMutex);
        const auto entry = names.find(name);
        if(entry != names.end())
        {
            return Reference(entry->second, type, result);
        }
        HANDLE source = nullptr;
        const auto status = EmuRetainNamedSyncLocked(name, flags, &source);
        return status == STATUS_SUCCESS ? ReferenceSource(source, type, result) : status;
    }
    catch(const std::bad_alloc&)
    {
        return EmuStatusInsufficientResources;
    }
}
