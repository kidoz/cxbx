#include "guest_process.h"
#include "guest_job.h"
#include "core/system_memory_arena.h"
#include "core/title_profiles.h"
#include "core/usb_options.h"
#include "shared_runtime_state.h"

#ifndef POINTER_64
#define POINTER_64 __ptr64
#endif
#include <windows.h>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <utility>
#include <vector>

namespace cxbx::frontend
{
namespace
{
struct close_handle
{
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};
using owned_handle = std::unique_ptr<void, close_handle>;

bool restricted_guest_requested()
{
    char value[2]{};
    const DWORD length = GetEnvironmentVariableA("CXBX_GUEST_RESTRICTED", value, sizeof(value));
    if(length == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND)
        return false;
    if(length != 1 || (value[0] != '0' && value[0] != '1'))
        throw std::runtime_error("CXBX_GUEST_RESTRICTED must be 0 or 1.");
    return value[0] == '1';
}

// Keep CPU access through the cached and write-combined Xbox aliases
// coherent with the low DMA window. The kernel commits pages on demand.
void map_ram_views(HANDLE process, ULONG base, ULONG size)
{
    using map_view_fn = void*(WINAPI*)(HANDLE, HANDLE, ULONG64, void*, SIZE_T, ULONG, ULONG, ULONG);
    const auto map_view = reinterpret_cast<map_view_fn>(
        GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "MapViewOfFileNuma2"));
    owned_handle ram(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_RESERVE, 0, size, nullptr));
    if(!base || !map_view || !ram || !VirtualFreeEx(process, reinterpret_cast<void*>(base), 0, MEM_RELEASE))
    {
        throw std::runtime_error("Could not prepare shared Xbox RAM.");
    }
    for(const ULONG alias : { 0u, 0x80000000u, 0xF0000000u })
    {
        void* address = reinterpret_cast<void*>(alias + base);
        if(map_view(ram.get(), process, 0, address, size, 0, PAGE_READWRITE, NUMA_NO_PREFERRED_NODE) != address)
        {
            throw std::runtime_error("Could not map Xbox RAM (Win32 error " + std::to_string(GetLastError()) + ").");
        }
    }
}

class launch_attributes final
{
  public:
    launch_attributes()
    {
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 2, 0, &bytes);
        storage_.resize(bytes);
        list_ = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage_.data());
        if(!InitializeProcThreadAttributeList(list_, 2, 0, &bytes))
        {
            throw std::runtime_error("Could not initialize guest attributes.");
        }
    }

    ~launch_attributes() { DeleteProcThreadAttributeList(list_); }
    launch_attributes(const launch_attributes&) = delete;
    launch_attributes& operator=(const launch_attributes&) = delete;

    LPPROC_THREAD_ATTRIBUTE_LIST configure(HANDLE& mapping, HANDLE& job)
    {
        if(!UpdateProcThreadAttribute(list_, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, static_cast<void*>(&mapping),
                                      sizeof(mapping), nullptr, nullptr) ||
           !UpdateProcThreadAttribute(list_, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, static_cast<void*>(&job),
                                      sizeof(job), nullptr, nullptr))
        {
            throw std::runtime_error("Could not configure guest handle and job isolation.");
        }
        return list_;
    }

  private:
    std::vector<unsigned char> storage_;
    LPPROC_THREAD_ATTRIBUTE_LIST list_ = nullptr;
};

void stage_runtime(const std::string& directory)
{
    char module[MAX_PATH]{};
    const HMODULE runtime = GetModuleHandleA("Cxbx.dll");
    const DWORD length = runtime ? GetModuleFileNameA(runtime, module, MAX_PATH) : 0;
    const auto target = directory + "\\Cxbx.dll";
    if(!length || length >= MAX_PATH || target.size() >= MAX_PATH)
    {
        throw std::runtime_error("Invalid guest runtime path.");
    }
    if(_stricmp(module, target.c_str()) == 0)
    {
        return;
    }
    // A directory cannot be replaced by a DLL. Reject it before creating
    // a temporary copy that may still be open when cleanup runs.
    const DWORD attributes = GetFileAttributesA(target.c_str());
    if(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
    {
        throw std::runtime_error("Could not install the guest runtime.");
    }
    // Stage alongside the target first so a failed copy cannot damage an
    // existing runtime or write through a link at the destination.
    const std::string staging = target + "." + std::to_string(GetCurrentProcessId()) + ".tmp";
    if(!CopyFileA(module, staging.c_str(), TRUE))
    {
        throw std::runtime_error("Could not copy the guest runtime.");
    }
    if(!MoveFileExA(staging.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
    {
        DeleteFileA(staging.c_str());
        throw std::runtime_error("Could not install the guest runtime.");
    }
}
} // namespace

struct guest_process::impl
{
    std::string executable;
    std::string data_root;
    std::string temporary;
    std::string runtime;
    owned_handle process;
    owned_handle job;

    ~impl()
    {
        job.reset();
        if(process)
        {
            WaitForSingleObject(process.get(), 3000);
        }
        if(!temporary.empty())
        {
            DeleteFileA(executable.c_str());
            DeleteFileA(runtime.c_str());
            RemoveDirectoryA(temporary.c_str());
        }
    }
};

guest_process::guest_process(const std::string& xbe, std::string output)
    : state_(std::make_unique<impl>())
{
    if(output.empty())
    {
        char root[MAX_PATH]{};
        const DWORD length = GetTempPathA(MAX_PATH, root);
        if(!length || length >= MAX_PATH)
        {
            throw std::runtime_error("Could not resolve temporary directory.");
        }
        // Keep TDATA, UDATA and caches stable across temporary launches.
        char storage[MAX_PATH]{};
        const DWORD size = GetEnvironmentVariableA("CXBX_TITLE_DATA_ROOT", storage, MAX_PATH);
        if(size >= MAX_PATH)
        {
            throw std::runtime_error("Title data path is too long.");
        }
        state_->data_root = size ? std::string(storage) : std::string(root, length - 1);
        const auto stem = std::filesystem::path(xbe).stem().string();
        for(unsigned attempt = 0; attempt < 64; ++attempt)
        {
            auto dir = std::string(root) + "cxbx-" + std::to_string(GetCurrentProcessId()) +
                       "-" + std::to_string(attempt);
            output = dir + "\\" + stem + ".exe";
            if(output.size() >= MAX_PATH)
            {
                throw std::runtime_error("Generated executable path is too long.");
            }
            if(CreateDirectoryA(dir.c_str(), nullptr))
            {
                state_->temporary = std::move(dir);
                state_->runtime = state_->temporary + "\\Cxbx.dll";
                break;
            }
            if(GetLastError() != ERROR_ALREADY_EXISTS)
            {
                break;
            }
        }
        if(state_->temporary.empty())
        {
            throw std::runtime_error("Could not create private launch directory.");
        }
    }
    else
    {
        state_->data_root = output.substr(0, output.find_last_of("\\/"));
    }
    if(output.size() >= MAX_PATH || state_->data_root.size() + sizeof("\\CxbxCacheX\\12345678\\CACHE") > MAX_PATH)
    {
        throw std::runtime_error("Guest storage path is too long.");
    }
    state_->executable = std::move(output);
}

guest_process::~guest_process() = default;

const std::string& guest_process::executable() const
{
    return state_->executable;
}

void guest_process::start(const char (&directory)[260], const char* disc, std::uint32_t title_id)
{
    const auto& exe = state_->executable;
    stage_runtime(exe.substr(0, exe.find_last_of("\\/")));
    owned_handle mapping(cxbx::platform::CreateLaunchMapping());
    state_->job.reset(CreateJobObjectW(nullptr, nullptr));
    if(!mapping || !state_->job || !ConfigureGuestJob(state_->job.get(), restricted_guest_requested()))
    {
        throw std::runtime_error("Could not establish guest process ownership.");
    }

    HANDLE inherited = mapping.get();
    HANDLE job = state_->job.get();
    launch_attributes attributes;
    STARTUPINFOEXA si{};
    si.StartupInfo.cb = sizeof(si);
    si.lpAttributeList = attributes.configure(inherited, job);
    PROCESS_INFORMATION pi{};
    std::string command = "\"" + exe + "\" --cxbx-session=" +
                          std::to_string(reinterpret_cast<uintptr_t>(inherited));
    // Attach the job at creation. Even a launcher timeout during reservation
    // closes its sole job handle and terminates this child.
    using last_status_fn = LONG(WINAPI*)();
    const auto last_status = reinterpret_cast<last_status_fn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetLastNtStatus"));
    if(!CreateProcessA(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                       CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, directory,
                       &si.StartupInfo, &pi))
    {
        const auto error = GetLastError();
        const auto status = last_status ? static_cast<DWORD>(last_status()) : 0;
        DWORD type = 0;
        const DWORD inspect = GetBinaryTypeA(exe.c_str(), &type) ? ERROR_SUCCESS : GetLastError();
        char message[192]{};
        std::snprintf(message, sizeof(message),
                      "Could not create guest process (Win32 error %lu). "
                      "Last NT status=0x%08lX binary type=%lu inspection error=%lu",
                      error, status, type, inspect);
        throw std::runtime_error(message);
    }
    owned_handle thread(pi.hThread);
    state_->process.reset(pi.hProcess);
    // Xbox RAM window for contiguous memory: below the 64 MiB line, above the
    // XBE image (which loads at 0x00010000). Reserve the largest free span in
    // 0x01000000..0x04000000 rather than assuming 0x01000000 is free: a title
    // image can itself cover the low end of that range (Samurai Shodown V's
    // .data section spans past 0x01000000). Guest contiguous memory is
    // committed from the reserved span, keeping those "physical" pointers below
    // the 64 MiB Xbox RAM line so the host pointer equals the Xbox physical
    // address in the low 28 bits.
    ULONG reserveBase = 0;
    ULONG reserveSize = 0;
    for(ULONG probe = 0x01000000; probe < 0x04000000;)
    {
        MEMORY_BASIC_INFORMATION mbi;
        memset(&mbi, 0, sizeof(mbi));
        if(VirtualQueryEx(pi.hProcess, (void*)(uintptr_t)probe, &mbi, sizeof(mbi)) == 0)
        {
            break;
        }

        const ULONG base = (ULONG)(uintptr_t)mbi.BaseAddress;
        const ULONG size = (ULONG)mbi.RegionSize;
        if(size == 0)
        {
            break;
        }

        if(mbi.State == MEM_FREE)
        {
            ULONG start = base > 0x01000000 ? base : 0x01000000;
            ULONG end = base + size;
            if(end > 0x04000000)
            {
                end = 0x04000000;
            }
            start = (start + 0xFFFF) & ~0xFFFFul; // 64 KiB granularity
            end &= ~0xFFFFul;
            if(end > start && end - start > reserveSize && end - start >= 0x00100000)
            {
                void* pReserved = VirtualAllocEx(pi.hProcess, (void*)(uintptr_t)start,
                                                 end - start, MEM_RESERVE, PAGE_READWRITE);
                if(pReserved != NULL)
                {
                    reserveBase = start;
                    reserveSize = end - start;
                }
            }
        }

        const ULONG next = base + size;
        if(next <= probe)
        {
            break;
        }
        probe = next;
    }
    printf("cxbx: child Xbox-RAM window 0x%08lX size 0x%lX (%s).\n",
           reserveBase, reserveSize, reserveSize != 0 ? "ok" : "failed");
    const auto profile = cxbx::titles::Resolve(title_id, !GetEnvironmentVariableA("CXBX_NO_TITLE_PROFILE", nullptr, 0));
    const bool sharedRam = profile.sharedRam || cxbx::usb::HidEnabled();
    if(sharedRam)
    {
        map_ram_views(pi.hProcess, reserveBase, reserveSize);
    }
    // The generated exe is large-address-aware so the emulator can back parts
    // of the Xbox physical window with real memory (EmuInit's page-0 window).
    // LAA also makes the high half allocatable by the child's own heap, which
    // must never land inside a trap-emulated aperture -- the emu range checks
    // would misclassify such host pointers. Fence the trapped windows off with
    // PAGE_NOACCESS reservations before the child runs: reserved-untouchable
    // pages still fault on guest access, so trap-and-emulate is unchanged.
    // Reserve the identity view in one piece so contiguous allocations
    // can span 16 MiB boundaries. Keep the chunk fallback for conflicts.
    {
        static const struct
        {
            ULONG Base;
            ULONG Size;
        } kFences[] = {
            { 0x80000000, 0x10000000 }, // Xbox physical identity view
            { 0xF0000000, 0x0D000000 }, // physical/AGP shadow aperture
            { 0xFD000000, 0x01000000 }, // NV2A MMIO
            { 0xFE000000, 0x01000000 }, // APU/ACI/USB/NVNET stub MMIO
            { 0xFF000000, 0x00F00000 }, // flash/BIOS aperture (see EmuFlashInit)
        };
        for(unsigned f = 0; f < sizeof(kFences) / sizeof(kFences[0]); f++)
        {
            ULONG Done = 0;
            if(sharedRam && (kFences[f].Base == 0x80000000 || kFences[f].Base == 0xF0000000))
            {
                const ULONG end = reserveBase + reserveSize;
                if(!VirtualAllocEx(pi.hProcess, reinterpret_cast<void*>(kFences[f].Base), reserveBase, MEM_RESERVE,
                                   PAGE_NOACCESS) ||
                   !VirtualAllocEx(pi.hProcess, reinterpret_cast<void*>(kFences[f].Base + end), kFences[f].Size - end,
                                   MEM_RESERVE, PAGE_NOACCESS))
                {
                    throw std::runtime_error("Could not reserve Xbox RAM guard regions.");
                }
                Done = kFences[f].Size;
            }
            else if(kFences[f].Base == 0x80000000 &&
                    VirtualAllocEx(pi.hProcess, reinterpret_cast<void*>(kFences[f].Base),
                                   kFences[f].Size, MEM_RESERVE, PAGE_NOACCESS) != nullptr)
            {
                Done = kFences[f].Size;
            }
            for(ULONG Off = Done; Off < kFences[f].Size; Off += 0x01000000)
            {
                ULONG Chunk = kFences[f].Size - Off;
                if(Chunk > 0x01000000)
                {
                    Chunk = 0x01000000;
                }
                if(VirtualAllocEx(pi.hProcess, (void*)(uintptr_t)(kFences[f].Base + Off),
                                  Chunk, MEM_RESERVE, PAGE_NOACCESS) != NULL)
                {
                    Done += Chunk;
                }
            }
            printf("cxbx: child trap fence 0x%08lX size 0x%lX reserved 0x%lX.\n",
                   kFences[f].Base, kFences[f].Size, Done);
        }
    }

    // The kernel emulation's MmAllocateSystemMemory arena (see
    // core/system_memory_arena.h). It commits lazily, at the title's first
    // call, but the reservation belongs here: the loader maps the
    // application-compatibility databases top-down below the 0xF0000000
    // fence, which is inside the arena, and the kernel emulation's own
    // lazy reservation then failed for the life of the process. One
    // reservation rather than fence chunks, so a committed block may cross
    // a 16 MiB boundary.
    bool arenaReserved = false;
    {
        const ULONG ArenaBase = cxbx::core::SystemMemoryBase;
        const ULONG ArenaSize = cxbx::core::SystemMemoryLimit - ArenaBase;
        arenaReserved =
            VirtualAllocEx(pi.hProcess, (void*)(uintptr_t)ArenaBase, ArenaSize,
                           MEM_RESERVE, PAGE_NOACCESS) != NULL;
        printf("cxbx: child system-memory arena 0x%08lX size 0x%08lX %s.\n",
               ArenaBase, ArenaSize, arenaReserved ? "reserved" : "not reserved");
    }

    if(!cxbx::platform::PublishLaunchMapping(mapping.get(), directory, state_->data_root.c_str(),
                                             reserveBase, reserveSize, disc, arenaReserved) ||
       ResumeThread(thread.get()) == static_cast<DWORD>(-1))
    {
        throw std::runtime_error("Could not initialize or resume guest process.");
    }
}

std::optional<std::uint32_t> guest_process::exit_code(bool wait)
{
    const DWORD status = WaitForSingleObject(state_->process.get(), wait ? INFINITE : 0);
    if(status == WAIT_TIMEOUT)
    {
        return std::nullopt;
    }
    DWORD code = 0;
    if(status != WAIT_OBJECT_0 || !GetExitCodeProcess(state_->process.get(), &code))
    {
        throw std::runtime_error("Could not read the guest exit code.");
    }
    state_->process.reset();
    return code;
}
} // namespace cxbx::frontend
