// SPDX-License-Identifier: MIT
#include "guest_session.h"
#include "guest_files.h"
#include "guest_io.h"
#include "guest_image.h"
#include "guest_memory.h"
#include "guest_sha.h"
#include "hw/console_settings.h"
#include "guest_window.h"
#include "guest_threads.h"
#include "pci_config_transfer.h"
#include "hw/console_hardware_info.h"

#include <unicorn/unicorn.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>

namespace cxbx::portable
{
namespace
{
// Xbox stdcall pops the arguments on return. DbgPrint is cdecl.
unsigned ArgumentBytes(Word ordinal)
{
    switch(ordinal)
    {
        case 1: return 0;    // AvGetSavedDataAddress
        case 2: return 16;   // AvSendTVEncoderOption
        case 3: return 24;   // AvSetDisplayMode
        case 4: return 4;    // AvSetSavedDataAddress
        case 8: return 0;    // DbgPrint
        case 24: return 20;  // ExQueryNonVolatileSetting
        case 29: return 16;  // ExSaveNonVolatileSetting
        case 44: return 8;   // HalGetInterruptVector
        case 46: return 24;  // HalReadWritePCISpace
        case 49: return 4;   // HalReturnToFirmware
        case 51: return 4;   // InterlockedCompareExchange
        case 52: return 0;   // InterlockedDecrement
        case 53: return 0;   // InterlockedIncrement
        case 54: return 0;   // InterlockedExchange
        case 55: return 0;   // InterlockedExchangeAdd
        case 67: return 8;   // IoCreateSymbolicLink
        case 69: return 4;   // IoDeleteSymbolicLink
        case 95: return 4;   // KeBugCheck
        case 98: return 4;   // KeConnectInterrupt
        case 99: return 12;  // KeDelayExecutionThread
        case 100: return 4;  // KeDisconnectInterrupt
        case 103: return 0;  // KeGetCurrentIrql
        case 104: return 0;  // KeGetCurrentThread
        case 107: return 12; // KeInitializeDpc
        case 108: return 12; // KeInitializeEvent
        case 109: return 28; // KeInitializeInterrupt
        case 112: return 12; // KeInitializeSemaphore
        case 119: return 12; // KeInsertQueueDpc
        case 124: return 4;  // KeQueryBasePriorityThread
        case 125: return 0;  // KeQueryInterruptTime
        case 126: return 0;  // KeQueryPerformanceCounter
        case 127: return 0;  // KeQueryPerformanceFrequency
        case 128: return 4;  // KeQuerySystemTime
        case 132: return 16; // KeReleaseSemaphore
        case 137: return 4;  // KeRemoveQueueDpc
        case 138: return 4;  // KeResetEvent
        case 143: return 8;  // KeSetBasePriorityThread
        case 145: return 12; // KeSetEvent
        case 151: return 4;  // KeStallExecutionProcessor
        case 158: return 32; // KeWaitForMultipleObjects
        case 159: return 20; // KeWaitForSingleObject
        case 165: return 4;  // MmAllocateContiguousMemory
        case 166: return 20; // MmAllocateContiguousMemoryEx
        case 171: return 4;  // MmFreeContiguousMemory
        case 173: return 4;  // MmGetPhysicalAddress
        case 174: return 4;  // MmIsAddressValid
        case 178: return 12; // MmPersistContiguousMemory
        case 179: return 4;  // MmQueryAddressProtect
        case 180: return 4;  // MmQueryAllocationSize
        case 184: return 20; // NtAllocateVirtualMemory
        case 186: return 4;  // NtClearEvent
        case 187: return 4;  // NtClose
        case 189: return 16; // NtCreateEvent
        case 190: return 36; // NtCreateFile
        case 192: return 12; // NtCreateMutant
        case 193: return 16; // NtCreateSemaphore
        case 197: return 12; // NtDuplicateObject
        case 199: return 12; // NtFreeVirtualMemory
        case 201: return 8;  // NtOpenDirectoryObject
        case 202: return 24; // NtOpenFile
        case 203: return 8;  // NtOpenSymbolicLinkObject
        case 205: return 8;  // NtPulseEvent
        case 206: return 20; // NtQueueApcThread
        case 207: return 40; // NtQueryDirectoryFile
        case 208: return 24; // NtQueryDirectoryObject
        case 210: return 8;  // NtQueryFullAttributesFile
        case 211: return 20; // NtQueryInformationFile
        case 217: return 8;  // NtQueryVirtualMemory
        case 218: return 20; // NtQueryVolumeInformationFile
        case 219: return 32; // NtReadFile
        case 221: return 8;  // NtReleaseMutant
        case 222: return 12; // NtReleaseSemaphore
        case 224: return 8;  // NtResumeThread
        case 225: return 8;  // NtSetEvent
        case 226: return 20; // NtSetInformationFile
        case 230: return 20; // NtSignalAndWaitForSingleObjectEx
        case 231: return 8;  // NtSuspendThread
        case 233: return 12; // NtWaitForSingleObject
        case 234: return 16; // NtWaitForSingleObjectEx
        case 235: return 24; // NtWaitForMultipleObjectsEx
        case 236: return 32; // NtWriteFile
        case 238: return 0;  // NtYieldExecution
        case 246: return 12; // ObReferenceObjectByHandle
        case 250: return 0;  // ObfDereferenceObject
        case 254: return 20; // PsCreateSystemThread
        case 255: return 40; // PsCreateSystemThreadEx
        case 258: return 4;  // PsTerminateSystemThread
        case 277: return 4;  // RtlEnterCriticalSection
        case 289: return 8;  // RtlInitAnsiString
        case 291: return 4;  // RtlInitializeCriticalSection
        case 294: return 4;  // RtlLeaveCriticalSection
        case 301: return 4;  // RtlNtStatusToDosError
        case 302: return 4;  // RtlRaiseException
        case 306: return 4;  // RtlTryEnterCriticalSection
        case 327: return 4;  // XeLoadSection
        case 328: return 4;  // XeUnloadSection
        case 335: return 4;  // XcSHAInit
        case 336: return 12; // XcSHAUpdate
        case 337: return 8;  // XcSHAFinal
        default: throw std::runtime_error("Unsupported Xbox kernel ordinal " + std::to_string(ordinal));
    }
}

Word ImportAddress(Word ordinal)
{
    switch(ordinal)
    {
        case 120: return InterruptTime;
        case 154: return SystemTime;
        case 156: return TickCount;
        case 157: return TimeIncrement;
        case 164: return LaunchDataPage;
        case 259: return ThreadType;
        case 322: return Hardware;
        case 324: return Version;
        case 326: return ImageFileName;
        default:
            ArgumentBytes(ordinal);
            return Gateway + ordinal * 4;
    }
}

struct Session : GuestCpu
{
    GuestIo& io;
    GuestWindow& window;
    const Launch& launch;
    GuestThreads& threads;
    GuestMemory& memory;
    GuestImage& image;
    pci::ConfigSpaceBus bus{};
    bool exited = false;
    Word savedDisplay{};
    Word instructions{};
    Word quantum{};
    Word interrupt{};

    // The guest is cdecl with 32-bit arguments regardless of host ABI.
    Word DebugPrint(Word format)
    {
        constexpr Word limit = 4096;
        Word stack = Reg(UC_X86_REG_ESP);
        std::string result;
        for(Word i = 0; i < limit && result.size() < limit; ++i)
        {
            char ch = Read<char>(format + i);
            if(!ch)
            {
                std::fwrite(result.data(), 1, result.size(), stdout);
                return 0;
            }
            if(ch != '%')
            {
                result += ch;
                continue;
            }
            ch = Read<char>(format + ++i);
            if(ch == '%')
            {
                result += ch;
                continue;
            }
            const char pad = ch == '0' ? '0' : ' ';
            Word width = 0;
            while(ch >= '0' && ch <= '9')
            {
                width = width * 10 + (ch - '0');
                if(width > limit || i >= limit)
                {
                    return InvalidParameter;
                }
                ch = Read<char>(format + ++i);
            }
            if(ch == 'l')
            {
                ch = Read<char>(format + ++i);
            }
            stack += 4;
            const auto arg = Read<Word>(stack);
            std::string item;
            switch(ch)
            {
                case 's':
                    if(!arg)
                    {
                        item = "(null)";
                        break;
                    }
                    for(Word j = 0; j < limit; ++j)
                    {
                        const char c = Read<char>(arg + j);
                        if(!c)
                        {
                            break;
                        }
                        item += c;
                    }
                    break;
                case 'c': item += static_cast<char>(arg); break;
                case 'd':
                case 'i': item = std::to_string(static_cast<std::int32_t>(arg)); break;
                case 'u': item = std::to_string(arg); break;
                case 'p':
                case 'X':
                case 'x':
                {
                    char hex[8];
                    const auto end = std::to_chars(hex, hex + 8, arg, 16);
                    item.assign(hex, end.ptr);
                    if(ch == 'X')
                    {
                        for(auto& c : item)
                        {
                            if(c >= 'a' && c <= 'f')
                            {
                                c = static_cast<char>(c - 'a' + 'A');
                            }
                        }
                    }
                    break;
                }
                default: return Unsupported;
            }
            if(width > item.size())
            {
                item.insert(pad == '0' && item.starts_with('-') ? 1 : 0, width - item.size(), pad);
            }
            result += item;
        }
        return InvalidParameter;
    }

    Word Dispatch(Word ordinal, const Word* args)
    {
        switch(ordinal)
        {
            case 1: return savedDisplay;
            case 2:
                if(args[3])
                {
                    Write(args[3], args[1] == 6 ? 0x00400101u : 0u);
                }
                return 0;
            case 4:
                savedDisplay = args[0];
                return 0;
            case 3:
            {
                if(args[3] != 0x12 || args[4] != GuestWindow::Width * 4)
                {
                    return Unsupported;
                }
                std::vector<unsigned char> pixels(args[4] * GuestWindow::Height);
                if(!memory.Transfer(args[5], pixels.data(), nullptr, static_cast<Word>(pixels.size())))
                {
                    Check(uc_mem_read(cpu, args[5], pixels.data(), pixels.size()));
                }
                window.Present(pixels, launch.capture);
                return 0;
            }
            case 8: return DebugPrint(args[0]);
            case 24:
            case 29:
            {
                if(args[3] > 65536)
                {
                    return InvalidParameter;
                }
                std::vector<std::uint8_t> bytes(args[3]);
                if(args[2] && !bytes.empty())
                {
                    Check(uc_mem_read(cpu, args[2], bytes.data(), bytes.size()));
                }
                if(ordinal == 29)
                {
                    const auto status = settings::ConsoleStore().Save(args[0], bytes.data(), args[3]);
                    if(status == settings::SettingStatus::Success)
                    {
                        return 0;
                    }
                    return status == settings::SettingStatus::InvalidParameter ? InvalidParameter : 0xc0000034;
                }
                Word type{}, length = UINT32_MAX;
                const auto status = settings::ConsoleStore().Query(args[0], &type, bytes.data(), args[3], &length);
                if(args[4] && length != UINT32_MAX)
                {
                    Write(args[4], length);
                }
                if(status != settings::SettingStatus::Success)
                {
                    return status == settings::SettingStatus::BufferTooSmall ? 0xc0000023 : 0xc0000034;
                }
                if(args[1])
                {
                    Write(args[1], type);
                }
                if(args[2] && !bytes.empty())
                {
                    Check(uc_mem_write(cpu, args[2], bytes.data(), bytes.size()));
                }
                return 0;
            }
            case 44:
                if(args[0] > 0x1a)
                {
                    return 0;
                }
                if(args[1])
                {
                    Write(args[1], static_cast<std::uint8_t>(0x1a - args[0]));
                }
                return 0x30 + args[0];
            case 46:
            {
                if(!args[3])
                {
                    return 0;
                }
                if(args[4] > 65536)
                {
                    return InvalidParameter;
                }
                std::vector<std::uint8_t> bytes(args[4]);
                const bool write = (args[5] & 0xff) != 0;
                if(write && !bytes.empty())
                {
                    Check(uc_mem_read(cpu, args[3], bytes.data(), bytes.size()));
                }
                hal::TransferPciConfigSpace(bus, args[0], args[1], args[2], bytes.data(), args[4], write);
                if(!write && !bytes.empty())
                {
                    Check(uc_mem_write(cpu, args[3], bytes.data(), bytes.size()));
                }
                return 0;
            }
            case 49:
                if(args[0] != 2)
                {
                    throw std::runtime_error("Unsupported firmware action");
                }
                exited = true;
                return 0;
            case 95: throw std::runtime_error("Guest bug check " + std::to_string(args[0]));
            case 51:
            case 52:
            case 53:
            case 54:
            case 55:
            {
                // These fastcall exports receive their first two operands in
                // registers. A complete call runs before the next guest slice.
                const auto address = Reg(UC_X86_REG_ECX);
                const auto value = Reg(UC_X86_REG_EDX);
                const auto old = Read<Word>(address);
                if(ordinal == 52 || ordinal == 53)
                {
                    const Word next = ordinal == 52 ? old - 1 : old + 1;
                    Write(address, next);
                    return next;
                }
                if(ordinal != 51 || old == args[0])
                {
                    Write(address, ordinal == 55 ? old + value : value);
                }
                return old;
            }
            case 165:
            case 166:
            case 171:
            case 173:
            case 174:
            case 178:
            case 179:
            case 180:
            case 184:
            case 199:
            case 217: return memory.Call(ordinal, args);
            case 67:
            case 69:
            case 187:
            case 190:
            case 197:
            case 201:
            case 202:
            case 203:
            case 207:
            case 208:
            case 210:
            case 211:
            case 218:
            case 219:
            case 226:
            case 236: return io.Call(ordinal, args);
            case 289:
            {
                Word length = 0;
                if(args[1])
                {
                    while(length < 65534 && Read<char>(args[1] + length))
                    {
                        ++length;
                    }
                }
                const Word capacity = args[1] ? length + 1 : 0;
                Write(args[0], std::array{ length | (capacity << 16), args[1] });
                return 0;
            }
            case 301:
                switch(args[0])
                {
                    case 0: return 0;
                    case 0x102: return 1460;
                    case 0x8000001a: return 18;
                    case 0xc0000008: return 6;
                    case 0xc000000d: return 87;
                    case 0xc0000011: return 38;
                    case 0xc0000017: return 8;
                    case 0xc0000022: return 5;
                    case 0xc0000023: return 122;
                    case 0xc0000034: return 2;
                    case 0xc0000035: return 183;
                    case 0xc000003a: return 3;
                    case 0xc0000043: return 32;
                    case 0xc00000bb: return 50;
                    case 0xc0000185: return 1117;
                    default: return 317;
                }
            case 302:
                threads.Raise(Read<Word>(args[0]), Reg(UC_X86_REG_EIP), args[0]);
                return 0;
            case 327:
            case 328: return memory.ChangeSection(image, args[0], ordinal == 327);
            case 335:
            case 336:
            case 337:
            {
                using namespace kernel::sha;
                auto state = Read<EmuSha1Context>(args[0]);
                if(ordinal == 335)
                {
                    Initialize(&state);
                }
                else if(ordinal == 336)
                {
                    std::array<std::uint8_t, 4096> bytes{};
                    for(std::uint64_t i = 0; i < args[2];)
                    {
                        const auto size = std::min<std::uint64_t>(args[2] - i, bytes.size());
                        Check(uc_mem_read(cpu, args[1] + i, bytes.data(), size));
                        Update(&state, bytes.data(), static_cast<Word>(size));
                        i += size;
                    }
                }
                else
                {
                    std::array<std::uint8_t, 20> digest{};
                    Final(&state, digest.data());
                    Write(args[1], digest);
                }
                Write(args[0], state);
                return 0;
            }
            default: return threads.Call(ordinal, args);
        }
    }

    void KernelCall(Word address)
    {
        if(address == ApcReturn)
        {
            const auto stack = Reg(UC_X86_REG_ESP);
            Set(UC_X86_REG_EIP, Read<Word>(stack));
            Set(UC_X86_REG_ESP, stack + 4);
            Set(UC_X86_REG_EAX, 0xc0); // STATUS_USER_APC
            return;
        }
        if(address == CallbackReturn)
        {
            threads.ReturnFromCallback();
            return;
        }
        if(address == ThreadReturn)
        {
            threads.Terminate();
            return;
        }
        if(address == HandlerReturn)
        {
            threads.ReturnFromHandler();
            return;
        }
        if(address % 4)
        {
            throw std::runtime_error("Unaligned kernel call");
        }
        const Word ordinal = (address - Gateway) / 4;
        const Word pop = ArgumentBytes(ordinal);
        const Word stack = Reg(UC_X86_REG_ESP);
        Word args[10]{};
        if(pop || ordinal == 8)
        {
            Check(uc_mem_read(cpu, std::uint64_t(stack) + 4, args, ordinal == 8 ? 4 : pop));
        }
        // Complete the return before saving the context. A resumed wait must
        // continue at its caller, even if another thread closed the handle.
        Set(UC_X86_REG_EIP, Read<Word>(stack));
        Set(UC_X86_REG_ESP, stack + 4 + pop);
        if(std::getenv("CXBX_PORTABLE_TRACE"))
        {
            std::fprintf(stderr, "call %u %x %x %x %x %x %x %x\n", ordinal, args[0], args[1], args[2], args[3], args[4], args[5], args[6]);
        }
        Set(UC_X86_REG_EAX, Dispatch(ordinal, args));
    }

    static void Step(uc_engine* engine, std::uint64_t address, Word, void* context) noexcept
    {
        auto& self = *static_cast<Session*>(context);
        if((address >= Gateway && address < Gateway + 4096) || ++self.quantum >= 50000)
        {
            uc_emu_stop(engine);
        }
    }

    static void Interrupt(uc_engine* engine, Word number, void* context) noexcept
    {
        static_cast<Session*>(context)->interrupt = number + 1;
        uc_emu_stop(engine);
    }

    void Execute()
    {
        uc_hook step{}, trap{};
        Check(uc_hook_add(cpu, &step, UC_HOOK_CODE, reinterpret_cast<void*>(Step), this, 1, 0));
        Check(uc_hook_add(cpu, &trap, UC_HOOK_INTR, reinterpret_cast<void*>(Interrupt), this, 1, 0));
        const auto limit = kernel::WaitClock::now() + std::chrono::seconds(5);
        while(!exited)
        {
            quantum = interrupt = 0;
            const auto result = uc_emu_start(cpu, Reg(UC_X86_REG_EIP), 0, 0, 0);
            instructions += quantum + 1;
            if(instructions > 50000000)
            {
                throw std::runtime_error("Guest instruction limit reached");
            }
            const auto eip = Reg(UC_X86_REG_EIP);
            if(result == UC_ERR_INSN_INVALID || interrupt == 7)
            {
                threads.Raise(0xc000001d, eip);
            }
            else if(interrupt == 4)
            {
                threads.Raise(0x80000003, eip - 1);
            }
            else if(interrupt == 1)
            {
                threads.Raise(0xc0000094, eip);
            }
            else if(interrupt)
            {
                throw std::runtime_error("Unsupported guest interrupt " + std::to_string(interrupt - 1));
            }
            else
            {
                if(result != UC_ERR_OK)
                {
                    std::fprintf(stderr, "Guest EIP 0x%08x\n", eip);
                    Check(result);
                }
                if(eip >= Gateway && eip < Gateway + 4096)
                {
                    KernelCall(eip);
                }
                else if(quantum < 50000)
                {
                    throw std::runtime_error("Guest stopped without a firmware exit");
                }
            }
            if(!exited)
            {
                threads.Schedule(limit, memory);
            }
        }
    }
};

void Boot(const Launch& launch, GuestMemory::Reboot& state, bool save)
{
    auto image = LoadImage(launch.xbe);
    uc_engine* engine = nullptr;
    Check(uc_open(UC_ARCH_X86, UC_MODE_32, &engine));
    const std::unique_ptr<uc_engine, decltype(&uc_close)> cpu(engine, uc_close);
    Check(uc_mem_map(engine, GuestImage::Base, (image.bytes.size() + 4095) & ~std::size_t(4095), UC_PROT_ALL));
    Check(uc_mem_map(engine, Gateway, 4096, UC_PROT_READ | UC_PROT_EXEC));
    // End translated blocks inside the gateway, including callback returns.
    std::array<std::uint8_t, 4096> traps;
    traps.fill(0xcc);
    Check(uc_mem_write(engine, Gateway, traps.data(), traps.size()));
    for(std::size_t i = 0; i < image.imports.size(); ++i)
    {
        const auto address = ImportAddress(image.imports[i]);
        std::memcpy(image.bytes.data() + (image.thunks - GuestImage::Base) + i * 4, &address, sizeof(address));
    }
    Check(uc_mem_write(engine, GuestImage::Base, image.bytes.data(), image.bytes.size()));
    Check(uc_mem_map(engine, KernelData, 4096, UC_PROT_READ | UC_PROT_WRITE));
    static_assert(sizeof(hw::HardwareInfo) == 8);
    GuestCpu{ engine }.Write(Hardware, hw::DefaultHardwareInfo());
    GuestCpu{ engine }.Write(Version, std::array<std::uint16_t, 4>{ 1, 0, 5838, 1 });
    const auto path = std::string("\\Device\\CdRom0\\") + launch.xbe.filename().string();
    const auto length = static_cast<Word>(path.size());
    if(length > 1023)
    {
        throw std::runtime_error("Guest image name is too long");
    }
    GuestCpu{ engine }.Write(ImageFileName, std::array{ length | ((length + 1) << 16), ImageFileName + 8 });
    Check(uc_mem_write(engine, ImageFileName + 8, path.c_str(), path.size() + 1));
    GuestFiles files(std::filesystem::absolute(launch.xbe).parent_path(), launch.data, image.title, image.version, launch.overlay);
    GuestWindow window(launch.window);
    GuestThreads threads(engine, image);
    GuestAudio output(launch.audio, launch.pcm);
    GuestMemory memory(engine, output);
    memory.InitializeSections(image);
    GuestIo io(engine, files, threads);
    Session session{ { engine }, io, window, launch, threads, memory, image };
    memory.Restore(state);
    session.savedDisplay = state.display;
    session.Execute();
    if(save)
    {
        state = memory.Save(session.savedDisplay);
    }
}
} // namespace

void Run(const Launch& launch)
{
    GuestMemory::Reboot state;
    Boot(launch, state, launch.repeat);
    if(launch.repeat)
    {
        Boot(launch, state, false);
    }
}
} // namespace cxbx::portable
