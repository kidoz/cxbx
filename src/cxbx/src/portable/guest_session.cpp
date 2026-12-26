// SPDX-License-Identifier: MIT
#include "guest_session.h"
#include "guest_files.h"
#include "guest_image.h"
#include "guest_memory.h"
#include "guest_window.h"
#include "guest_threads.h"
#include "pci_config_transfer.h"
#include "hw/console_hardware_info.h"

#include <unicorn/unicorn.h>
#include <array>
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
        case 46: return 24;  // HalReadWritePCISpace
        case 49: return 4;   // HalReturnToFirmware
        case 51: return 4;   // InterlockedCompareExchange
        case 52: return 0;   // InterlockedDecrement
        case 53: return 0;   // InterlockedIncrement
        case 54: return 0;   // InterlockedExchange
        case 55: return 0;   // InterlockedExchangeAdd
        case 99: return 12;  // KeDelayExecutionThread
        case 103: return 0;  // KeGetCurrentIrql
        case 104: return 0;  // KeGetCurrentThread
        case 125: return 0;  // KeQueryInterruptTime
        case 126: return 0;  // KeQueryPerformanceCounter
        case 127: return 0;  // KeQueryPerformanceFrequency
        case 128: return 4;  // KeQuerySystemTime
        case 151: return 4;  // KeStallExecutionProcessor
        case 165: return 4;  // MmAllocateContiguousMemory
        case 166: return 20; // MmAllocateContiguousMemoryEx
        case 171: return 4;  // MmFreeContiguousMemory
        case 173: return 4;  // MmGetPhysicalAddress
        case 174: return 4;  // MmIsAddressValid
        case 179: return 4;  // MmQueryAddressProtect
        case 180: return 4;  // MmQueryAllocationSize
        case 184: return 20; // NtAllocateVirtualMemory
        case 186: return 4;  // NtClearEvent
        case 187: return 4;  // NtClose
        case 189: return 16; // NtCreateEvent
        case 190: return 36; // NtCreateFile
        case 193: return 16; // NtCreateSemaphore
        case 197: return 12; // NtDuplicateObject
        case 199: return 12; // NtFreeVirtualMemory
        case 202: return 24; // NtOpenFile
        case 217: return 8;  // NtQueryVirtualMemory
        case 219: return 32; // NtReadFile
        case 222: return 12; // NtReleaseSemaphore
        case 224: return 8;  // NtResumeThread
        case 225: return 8;  // NtSetEvent
        case 231: return 8;  // NtSuspendThread
        case 233: return 12; // NtWaitForSingleObject
        case 234: return 16; // NtWaitForSingleObjectEx
        case 236: return 32; // NtWriteFile
        case 238: return 0;  // NtYieldExecution
        case 254: return 20; // PsCreateSystemThread
        case 255: return 40; // PsCreateSystemThreadEx
        case 258: return 4;  // PsTerminateSystemThread
        case 289: return 8;  // RtlInitAnsiString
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
        case 322: return Hardware;
        case 324: return Version;
        default:
            ArgumentBytes(ordinal);
            return Gateway + ordinal * 4;
    }
}

struct Session : GuestCpu
{
    GuestFiles& files;
    GuestWindow& window;
    const Launch& launch;
    GuestThreads& threads;
    GuestMemory& memory;
    pci::ConfigSpaceBus bus{};
    bool exited = false;
    Word savedDisplay{};
    Word instructions{};
    Word quantum{};
    Word interrupt{};

    Word Open(const Word* args, bool create)
    {
        const auto attributes = Read<std::array<Word, 3>>(args[2]);
        if(attributes[0])
        {
            return Unsupported;
        }
        const auto name = Read<std::array<Word, 2>>(attributes[1]);
        const auto length = name[0] & 0xffff;
        if(!length || length > (name[0] >> 16) || length >= 1024)
        {
            return InvalidParameter;
        }
        std::string text(length, '\0');
        Check(uc_mem_read(cpu, name[1], text.data(), length));
        if(text.find('\0') != std::string::npos)
        {
            return InvalidParameter;
        }
        Word handle = 0;
        const auto result = files.Open(text.c_str(), args[1], create ? args[7] : 1, handle);
        Write(args[3], result);
        if(!result.status)
        {
            Write(args[0], handle);
        }
        return result.status;
    }

    Word Transfer(const Word* args, bool write)
    {
        if(args[1] || args[2] || args[3] || args[6] > 16 * 1024 * 1024)
        {
            return Unsupported;
        }
        std::optional<std::uint64_t> offset;
        if(args[7])
        {
            offset = Read<std::uint64_t>(args[7]);
            if(*offset == UINT64_MAX - 1) // FILE_USE_FILE_POINTER_POSITION
            {
                offset.reset();
            }
        }
        std::vector<char> bytes(args[6]);
        if(write && !bytes.empty())
        {
            Check(uc_mem_read(cpu, args[5], bytes.data(), bytes.size()));
        }
        const auto result = files.Transfer(args[0], bytes, write, offset);
        if(!write && result.information)
        {
            Check(uc_mem_write(cpu, args[5], bytes.data(), result.information));
        }
        Write(args[4], result);
        return result.status;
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
                Check(uc_mem_read(cpu, args[5], pixels.data(), pixels.size()));
                window.Present(pixels, launch.capture);
                return 0;
            }
            case 8:
            {
                std::string message;
                for(unsigned i = 0; i < 4096; ++i)
                {
                    const auto ch = Read<char>(args[0] + i);
                    if(!ch)
                    {
                        std::fwrite(message.data(), 1, message.size(), stdout);
                        return 0;
                    }
                    message += ch;
                }
                return InvalidParameter;
            }
            case 46:
            {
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
            case 179:
            case 180:
            case 184:
            case 199:
            case 217: return memory.Call(ordinal, args);
            case 187:
                if(threads.handles.ContainsId(args[0]))
                {
                    return threads.handles.Remove(args[0]).resource ? 0 : InvalidHandle;
                }
                return files.Close(args[0]);
            case 190: return Open(args, true);
            case 197:
            {
                const bool close = (args[2] & 1) != 0;
                const auto duplicate = threads.handles.ContainsId(args[0]) ? threads.handles.Duplicate(args[0], close) : files.Duplicate(args[0], close);
                if(!duplicate)
                {
                    return InvalidHandle;
                }
                Write(args[1], duplicate);
                return 0;
            }
            case 202: return Open(args, false);
            case 219: return Transfer(args, false);
            case 236: return Transfer(args, true);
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
            default: return threads.Call(ordinal, args);
        }
    }

    void KernelCall(Word address)
    {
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
            if(instructions > 10000000)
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
                Check(result);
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
                threads.Schedule(limit);
                memory.Tick();
            }
        }
    }
};
} // namespace

void Run(const Launch& launch)
{
    const auto image = LoadImage(launch.xbe);
    uc_engine* engine = nullptr;
    Check(uc_open(UC_ARCH_X86, UC_MODE_32, &engine));
    const std::unique_ptr<uc_engine, decltype(&uc_close)> cpu(engine, uc_close);
    Check(uc_mem_map(engine, GuestImage::Base, (image.bytes.size() + 4095) & ~std::size_t(4095), UC_PROT_ALL));
    Check(uc_mem_write(engine, GuestImage::Base, image.bytes.data(), image.bytes.size()));
    Check(uc_mem_map(engine, Gateway, 4096, UC_PROT_READ | UC_PROT_EXEC));
    // End translated blocks inside the gateway even for the last two return traps.
    std::array<std::uint8_t, 4096> traps;
    traps.fill(0xcc);
    Check(uc_mem_write(engine, Gateway, traps.data(), traps.size()));
    for(std::size_t i = 0; i < image.imports.size(); ++i)
    {
        const auto address = ImportAddress(image.imports[i]);
        Check(uc_mem_write(engine, image.thunks + i * 4, &address, sizeof(address)));
    }
    Check(uc_mem_map(engine, KernelData, 4096, UC_PROT_READ));
    static_assert(sizeof(hw::HardwareInfo) == 8);
    GuestCpu{ engine }.Write(Hardware, hw::DefaultHardwareInfo());
    GuestCpu{ engine }.Write(Version, std::array<std::uint16_t, 4>{ 1, 0, 5838, 1 });
    GuestFiles files(std::filesystem::absolute(launch.xbe).parent_path(), launch.data, image.title, image.version);
    GuestWindow window(launch.window);
    GuestThreads threads(engine, image);
    GuestAudio output(launch.audio, launch.pcm);
    GuestMemory memory(engine, output);
    Session session{ { engine }, files, window, launch, threads, memory };
    session.Execute();
}
} // namespace cxbx::portable
