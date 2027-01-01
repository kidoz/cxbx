// Launcher-local shared-runtime access through the legacy exported storage ABI.
#include "shared_runtime_state.h"
#include <new> // IWYU pragma: keep

#include "shared_runtime_storage.h"

namespace cxbx::platform
{

void InitializeSharedRuntime()
{
    EmuShared::Init();
}

void ShutdownSharedRuntime()
{
    EmuShared::Cleanup();
}

void DisableSharedRuntimePersist()
{
    EmuShared::DisablePersist();
}

void* CreateLaunchMapping()
{
    SECURITY_ATTRIBUTES security{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    return CreateFileMappingA(INVALID_HANDLE_VALUE, &security, PAGE_READWRITE, 0,
                              sizeof(EmuShared), nullptr);
}

bool PublishLaunchMapping(void* mapping, const char (&path)[kSharedXbePathCapacity],
                          const char* dataRoot, std::uint32_t base, std::uint32_t size, const char* disc,
                          bool arenaReserved, bool heapReserved)
{
    if(!g_EmuShared || !dataRoot || strlen(dataRoot) >= kSharedXbePathCapacity ||
       !disc || strlen(disc) >= kSharedXbePathCapacity || !memchr(path, 0, sizeof(path)))
    {
        return false;
    }
    void* memory = MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(EmuShared));
    if(!memory)
    {
        return false;
    }
    auto* snapshot = new(memory) EmuShared();
    snapshot->PrepareLaunch(*g_EmuShared, path, dataRoot, base, size, disc, arenaReserved, heapReserved);
    return UnmapViewOfFile(memory) != FALSE;
}

} // namespace cxbx::platform
